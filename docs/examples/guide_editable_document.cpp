// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "editable_document/workbench.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <system_error>
#include <vector>

#if defined(_WIN32) && !defined(PORTALS_EDITABLE_GUIDE_NO_MAIN)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

namespace editableGuide {
namespace {
using namespace portals;
using namespace std::chrono_literals;
constexpr std::size_t REPLACEMENT_BYTES = 256;

struct BusyLease {
  std::shared_ptr<WorkbenchUi> state;

  void release() {
    if (state) {
      state->busy = false;
      state->cancellation.reset();
      state.reset();
    }
  }

  ~BusyLease() {
    release();
  }
};

const Binding *findBinding(const BindingCatalog &catalog, std::uint64_t generation) {
  const auto found =
    std::find_if(catalog.bindings.begin(), catalog.bindings.end(), [generation](const Binding &binding) {
      return binding.generation == generation;
    });

  return found == catalog.bindings.end() ? nullptr : &*found;
}

void showStatus(WorkbenchUi &state) {
  if (!state.mounted) {
    return;
  }

  std::string text = state.source == 0 ? "File" : "Custom";

  if (state.observation) {
    const auto &value = *state.observation;

    text += " | version " + std::to_string(value.version.revision) + (value.dirty ? " | dirty" : " | clean") +
            " | selection [" + std::to_string(std::min(value.selection.cursor, value.selection.anchor)) + ", " +
            std::to_string(std::max(value.selection.cursor, value.selection.anchor)) + ")";
  } else {
    text += " | version unknown";
  }

  text += state.prepared ? " | prepared" : " | not prepared";
  text += state.busy ? " | busy" : " | ready";

  if (state.needsReconcile) {
    text += " | reconciliation required";
  }

  const auto status = state.status.text().set(text).result();
  const auto failure = state.failureLabel.text().set(state.failure.empty() ? "No failure" : state.failure).result();

  if (!status || !failure) {
    state.needsReconcile = true;
  }
}

bool handleReaderDiagnostic(WorkbenchUi &state, const ManagedDiagnostic &diagnostic) {
  if (diagnostic.error.phase != ManagedPhase::PREPARE || !diagnostic.error.source) {
    return false;
  }

  // Model-changing actions report acceptance through the worker reply path.
  // PREPARE/source diagnostics here describe read-only reader preparation.
  const bool fromA = diagnostic.error.node == state.viewA.node().id();
  const bool fromB = diagnostic.error.node == state.viewB.node().id();

  if (!fromA && !fromB) {
    return true; // An unrelated source cannot change this session's acceptance state.
  }

  const auto *binding = findBinding(*state.catalog, state.boundGeneration);
  const auto source = binding ? binding->descriptor.byteSource() : nullptr;
  const auto view = fromA ? state.viewA : state.viewB;
  const auto status = view.status();

  if (!source || !status || status->revision.source != source->stamp() || !status->error ||
      status->error->code != *diagnostic.error.source) {
    return true; // A retired/foreign report must not taint the current binding.
  }

  if (state.failure.empty()) {
    state.failure = "A reader cannot display the current source. F5 retries; F6 switches; F8 recovers.";
  }

  // Keep the owning failure only. The reader already shows its error caption;
  // PREPARE observers cannot mutate labels. The next ordinary action renders it.
  // Any real reconciliation requirement raised by an action remains unchanged.

  return true;
}

Command captureCommand(const WorkbenchUi &state, Action action) {
  Command command;

  command.action = action;
  command.generation = state.generation;
  command.source = state.source;

  if (!state.observation) {
    return command;
  }

  command.expected = state.observation->version;
  command.selection = state.observation->selection;

  const auto *binding = findBinding(*state.catalog, state.generation);
  const auto byteSource = binding ? binding->descriptor.byteSource() : nullptr;
  const std::array views{state.viewA, state.viewB};

  for (std::size_t index = 0; index < views.size(); ++index) {
    auto status = views[index].status();

    if (status && byteSource && status->revision.source == byteSource->stamp() &&
        status->revision.dataRevision == state.observation->version.revision) {
      command.places[index] = ReadingPlace{state.observation->version, status->revision.source, status->byteOffset};
    }
  }

  return command;
}

std::expected<void, DocumentError> prepareRecovery(WorkbenchUi &state, Command &command, Worker &worker) {
  std::shared_ptr<ByteDocumentProvider> provider;

  if (state.source == 0) {
    auto file = FileDocumentProvider::create(state.catalog->filePath);

    if (!file) {
      return std::unexpected(file.error());
    }

    provider = *file;
  } else {
    provider = state.catalog->controlled;
  }

  auto model = EditableDocument::create(std::move(provider), state.catalog->budget);

  if (!model) {
    return std::unexpected(model.error());
  }

  if (state.catalog->nextGeneration == std::numeric_limits<std::uint64_t>::max()) {
    return std::unexpected(DocumentError{SourceError::IDENTITY_EXHAUSTED, {}, {}});
  }

  auto descriptor = coldDocument(*model, state.catalog->budget);

  if (!descriptor) {
    return std::unexpected(descriptor.error());
  }

  command.targetGeneration = state.catalog->nextGeneration++;
  state.catalog->bindings.push_back({command.targetGeneration, state.source, std::move(*descriptor)});
  worker.candidate = *model;
  state.wantedGeneration = command.targetGeneration;

  return {};
}

bool matchingRecoveryRefusal(const WorkbenchUi &state, const Command &command, const Reply &reply) {
  if (command.action != Action::RECOVER || !command.expected || !state.observation) {
    return false;
  }

  if (command.generation != state.generation || command.source != state.source ||
      command.expected->resource != state.observation->version.resource) {
    return false;
  }

  if (command.targetGeneration != state.wantedGeneration || reply.generation != command.generation ||
      reply.source != command.source) {
    return false;
  }

  return !reply.observation || reply.observation->version.resource == command.expected->resource;
}

bool applyReply(WorkbenchUi &state, const Command &command, const Reply &reply) {
  if (!state.mounted) {
    return false;
  }

  if (command.action != Action::OBSERVE && reply.generation != state.wantedGeneration) {
    // A qualified refusal belongs to this exact recovery attempt and the still
    // active origin. Retain its reason only; foreign reader state is never applied.
    if (matchingRecoveryRefusal(state, command, reply) && !reply.failure.empty()) {
      state.failure = reply.failure;
    }

    return false;
  }

  const auto *binding = findBinding(*state.catalog, reply.generation);

  if (!binding || !reply.observation) {
    state.failure = reply.failure.empty() ? "The authoritative binding could not be reconciled." : reply.failure;
    state.needsReconcile = true;

    return false;
  }

  const bool rebind = state.boundGeneration != reply.generation;
  const bool keepExistingPlaces =
    !rebind && state.observation && state.observation->version == reply.observation->version;

  // Apply both view requests only after every qualified mark is proven. The
  // session retains the marks and accepted receipt for an explicit F5 retry.
  if (!keepExistingPlaces && std::ranges::any_of(reply.unresolvedPlaces, [](bool unresolved) {
        return unresolved;
      })) {
    state.failure = "A reading place could not be mapped. F5 retries without discarding the accepted edit.";
    state.needsReconcile = true;

    return false;
  }

  const std::array views{state.viewA, state.viewB};

  for (std::size_t index = 0; index < views.size(); ++index) {
    auto refreshed = rebind ? views[index].setModel(binding->descriptor) : views[index].refresh();

    if (!refreshed) {
      state.failure = "Reader refresh failed; reconcile before editing.";
      state.needsReconcile = true;

      return false;
    }

    // An unchanged exact resource/version keeps the existing reader request
    // through refresh. A changed root needs a proven map; a new identity resets.
    if (!reply.places[index] && keepExistingPlaces) {
      continue;
    }
    auto positioned = views[index].seekByte(reply.places[index].value_or(0));

    if (!positioned) {
      state.failure = "A mapped reading place could not be applied.";
      state.needsReconcile = true;

      return false;
    }
  }

  state.generation = reply.generation;
  state.wantedGeneration = reply.generation;
  state.boundGeneration = reply.generation;
  state.source = reply.source;
  state.observation = reply.observation;
  state.prepared = reply.prepared;
  if (command.action == Action::OBSERVE && reply.failure.empty() && !state.failure.empty()) {
    if (!state.failure.ends_with("Session reconciled.")) {
      state.failure += " Session reconciled.";
    }
  } else {
    state.failure = reply.failure;
  }
  state.needsReconcile = false;
  state.recoveryAttempted = false;

  std::erase_if(state.catalog->bindings, [&](const Binding &entry) {
    return entry.source == reply.source && entry.generation != reply.generation;
  });

  return true;
}

UiTask runAction(ui::AsyncContext context, std::shared_ptr<WorkbenchUi> state, Action action, Worker worker) {
  if (!state->mounted) {
    co_return {};
  }

  if (state->busy) {
    if (action == Action::CANCEL && state->cancellation) {
      state->cancellation->request_stop();
    }

    co_return {};
  }

  if (state->needsReconcile && action != Action::OBSERVE) {
    state->failure = "Reconcile the current session before changing it.";
    showStatus(*state);

    co_return {};
  }

  state->busy = true;

  BusyLease lease{state};

  state->cancellation = std::make_shared<std::stop_source>();
  worker.cancellation = state->cancellation;
  auto command = captureCommand(*state, action);

  if (action == Action::PREPARE) {
    auto replacement = state->replacement.text().get();

    if (!replacement) {
      // Preserve the exact UI error locally. The immutable worker command still
      // retires superseded staging; it never receives a UI handle or error receipt.
      state->inputError = std::move(replacement.error());
      command.inputFailure = "Replacement input could not be read.";
    } else {
      state->inputError.reset();
      command.replacement = std::move(*replacement);
    }
  }

  if (action == Action::SWITCH_SOURCE) {
    command.source = 1 - state->source;

    const auto found =
      std::find_if(state->catalog->bindings.begin(), state->catalog->bindings.end(), [&](const Binding &binding) {
        return binding.source == command.source;
      });

    if (found == state->catalog->bindings.end()) {
      state->failure = "The alternate source is not configured.";
      lease.release();
      showStatus(*state);

      co_return {};
    }

    state->wantedGeneration = found->generation;
  }

  if (action == Action::RECOVER) {
    auto prepared = prepareRecovery(*state, command, worker);

    if (!prepared) {
      state->failure = "Cold recovery setup failed: " + std::to_string(static_cast<int>(prepared.error().code));
      lease.release();
      showStatus(*state);

      co_return {};
    }
  }

  showStatus(*state);

  // Configure runs before the automatic application pool exists. Even zero
  // delay waits for the ordinary scheduler dispatch; no second executor is needed.
  auto dispatched = co_await context.after(0ms);

  if (!dispatched) {
    co_return std::unexpected(dispatched.error());
  }

  const auto request = std::make_shared<const Command>(std::move(command));
  auto reply = co_await context.background<Reply>(request, worker);

  if (!reply) {
    state->needsReconcile = true;
    state->failure = "Delivery failed. Accepted edits remain in the session; reconciling.";
    lease.release();
    showStatus(*state);

    if (action != Action::OBSERVE && state->mounted) {
      const auto recovery = state->recover.activate().result();

      if (!recovery) {
        state->failure = "Reconciliation could not start. F5 retries.";
      }
    }

    co_return {};
  }

  if (!applyReply(*state, *request, **reply) && state->mounted) {

    state->needsReconcile = true;
    lease.release();

    if (action != Action::OBSERVE) {
      const auto recovery = state->recover.activate().result();

      if (!recovery) {
        state->failure = "Reconciliation could not start. F5 retries.";
      }
    }
  }

  lease.release();
  showStatus(*state);

  co_return {};
}
} // namespace

std::expected<portals::ui::DocumentSource, portals::DocumentError>
coldDocument(std::shared_ptr<portals::EditableDocument> model, std::shared_ptr<portals::SourceBudget> budget) {
  auto byteSource = portals::ByteDocumentSource::create(std::move(model), std::move(budget));

  if (!byteSource) {
    return std::unexpected(byteSource.error());
  }

  auto descriptor = portals::ui::document(*byteSource);

  if (!descriptor.byteSource()) {
    // The explicit-source wrapper has only its fixed descriptor credit left to
    // admit. SourceBudget::reserve refuses this fixed demand as WOULD_BLOCK.
    return std::unexpected(portals::DocumentError{portals::SourceError::WOULD_BLOCK, {}, {}});
  }

  return descriptor;
}

portals::ui::Scene makeWorkbench(std::shared_ptr<Session> session, portals::ui::DocumentSource source,
                                 std::shared_ptr<WorkbenchUi> state) {
  using namespace portals;

  if (!state->catalog) {
    state->catalog = std::make_shared<BindingCatalog>();
    state->catalog->budget = source.budget();
    state->catalog->bindings.push_back({1, 0, source});
  }

  const auto prepare = state->prepare;
  ui::Ref<Button> commit;
  ui::Ref<Button> undo;
  ui::Ref<Button> redo;
  ui::Ref<Button> cancel;
  ui::Ref<Button> switchSource;
  ui::Ref<Button> conflict;
  ui::Ref<Button> recoverBaseline;
  ui::ThemeSelectionRef themes;
  const Worker worker{std::move(session), {}, {}};
  const auto action = [state, worker](Action kind) {
    return ui::async(runAction, state, kind, worker);
  };

  // clang-format off
  auto scene = ui::scene(ui::vbox(
    ui::hbox(ui::label("Editable document workbench"), ui::spacing(1),
      ui::button("Nord", [themes] {
        auto preview = themes.preview("nord");
        return preview ? themes.commit() : preview;
      }),
      ui::button("Latte", [themes] {
        auto preview = themes.preview("latte");
        return preview ? themes.commit() : preview;
      })),
    ui::label("Two current views | edits are local | fixture files are read-only"),
    ui::hbox(
      ui::viewer(state->viewA, source).framed("rounded", "View A"),
      ui::viewer(state->viewB, source).framed("rounded", "View B")).height(10),
    ui::label(state->status, "Waiting for initial worker observation"),
    ui::label(state->failureLabel, "No failure"),
    ui::hbox(ui::label("Replace current selection:"), ui::spacing(1),
      ui::lineEdit(state->replacement, "replacement",
        {.options = {.limits = {REPLACEMENT_BYTES, REPLACEMENT_BYTES, REPLACEMENT_BYTES, REPLACEMENT_BYTES * 2},
                     .editMode = EditMode::EXPLICIT}}).width(28)),
    ui::hbox(ui::button(prepare, "Prepare F2"), ui::button(commit, "Commit F3"),
      ui::button(undo, "Undo Ctrl+Z"), ui::button(redo, "Redo Ctrl+Y"), ui::button(cancel, "Cancel F4")),
    ui::hbox(ui::button(state->recover, "Reconcile F5"), ui::button(switchSource, "File / Custom F6"),
      ui::button(conflict, "Conflict custom F7"), ui::button(recoverBaseline, "Recover baseline F8")),
    ui::label("Recover accepts the current baseline and discards this source's local history."),
    ui::button("Exit F10", [] { ui::quit(); })))
    | ui::theme(state->initialLight ? catppuccinLatteTheme() : nordTheme())
    | ui::themeSelection(themes, {{"nord", "Nord", nordTheme}, {"latte", "Latte", catppuccinLatteTheme}})
    | ui::onClick(prepare, action(Action::PREPARE))
    | ui::onClick(commit, action(Action::COMMIT))
    | ui::onClick(undo, action(Action::UNDO))
    | ui::onClick(redo, action(Action::REDO))
    | ui::onClick(cancel, action(Action::CANCEL))
    | ui::onClick(state->recover, action(Action::OBSERVE))
    | ui::onClick(switchSource, action(Action::SWITCH_SOURCE))
    | ui::onClick(conflict, action(Action::CONFLICT))
    | ui::onClick(recoverBaseline, action(Action::RECOVER))
    | ui::onKey("F2", [prepare] { return prepare.activate().result(); })
    | ui::onKey("F3", [commit] { return commit.activate().result(); })
    | ui::onKey("F4", [cancel] { return cancel.activate().result(); })
    | ui::onKey("F5", [state] { return state->recover.activate().result(); })
    | ui::onKey("F6", [switchSource] { return switchSource.activate().result(); })
    | ui::onKey("F7", [conflict] { return conflict.activate().result(); })
    | ui::onKey("F8", [recoverBaseline] { return recoverBaseline.activate().result(); })
    | ui::onKey("Ctrl+Z", [undo] { return undo.activate().result(); })
    | ui::onKey("Ctrl+Y", [redo] { return redo.activate().result(); })
    | ui::onKey("F10 | Ctrl+C", ui::quit);
  // clang-format on

  scene.configure([state, themes](ManagedScene &) -> std::expected<void, ManagedError> {
    auto palette = themes.preview(state->initialLight ? "latte" : "nord");

    if (!palette) {
      return palette;
    }

    auto committed = themes.commit();

    if (!committed) {
      return committed;
    }

    state->mounted = true;
    state->needsReconcile = true;

    auto started = state->recover.activate().result();

    if (!started) {
      return std::unexpected(ManagedError{ManagedPhase::BIND, state->recover.node().id(), started.error(), {}, {}});
    }

    return {};
  });
  scene.onStop([state] {
    state->mounted = false;
  });
  scene.onError([state](const ManagedDiagnostic &diagnostic) {
    if (!state->mounted) {
      return;
    }

    if (handleReaderDiagnostic(*state, diagnostic)) {
      return;
    }

    state->needsReconcile = true;
    state->failure = "An asynchronous operation failed. F5 reconciles accepted session state.";

    if (!state->busy && !state->recoveryAttempted) {
      state->recoveryAttempted = true;

      const auto admitted = state->recover.activate().result();

      if (!admitted) {
        state->failure = "Reconciliation admission failed. F5 retries.";
      }
    }

    showStatus(*state);
  });

  return scene;
}
} // namespace editableGuide

#ifndef PORTALS_EDITABLE_GUIDE_NO_MAIN
namespace {
/** @param argument Native argv[0] used only on platforms without a process-path query.
 * @return Executable path in the platform's native filesystem representation.
 * @throws std::system_error On native discovery failure; no user path is interpreted as UTF-8 on Windows.
 */
std::filesystem::path executablePath(const char *argument) {
#  if defined(_WIN32)
  (void)argument;

  constexpr std::size_t INITIAL_PATH_CHARACTERS = 256;
  std::vector<wchar_t> buffer(INITIAL_PATH_CHARACTERS);

  for (;;) {
    const auto length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));

    if (length == 0) {
      throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "GetModuleFileNameW");
    }

    if (length < buffer.size()) {
      return std::filesystem::path(std::wstring(buffer.data(), length));
    }

    if (buffer.size() > std::numeric_limits<DWORD>::max() / 2) {
      throw std::runtime_error("Executable path exceeds the native query capacity.");
    }

    buffer.resize(buffer.size() * 2);
  }
#  elif defined(__linux__)
  (void)argument;

  return std::filesystem::read_symlink("/proc/self/exe");
#  else
  if (!argument || *argument == '\0') {
    throw std::runtime_error("The executable path is unavailable.");
  }

  return std::filesystem::absolute(std::filesystem::path(argument));
#  endif
}
} // namespace

int main(int argc, char **argv) {
  using namespace portals;

  try {
    const auto executable = executablePath(argc > 0 ? argv[0] : nullptr);
    const auto fixture = executable.parent_path() / "editable-baseline.txt";
    auto budget = SourceBudget::create();
    auto file = FileDocumentProvider::create(fixture);

    if (!budget || !file) {
      std::fputs("Cannot create cold source budget/file adapter.\n", stderr);

      return 1;
    }

    auto custom = std::make_shared<editableGuide::ControlledProvider>(std::string(editableGuide::FIXTURE_TEXT));
    auto fileModel = EditableDocument::create(*file, *budget);
    auto customModel = EditableDocument::create(custom, *budget);

    if (!fileModel || !customModel) {
      std::fputs("Cannot create cold editable models.\n", stderr);

      return 1;
    }

    auto session = std::make_shared<editableGuide::Session>();
    auto state = std::make_shared<editableGuide::WorkbenchUi>();
    auto catalog = std::make_shared<editableGuide::BindingCatalog>();
    auto fileSource = editableGuide::coldDocument(*fileModel, *budget);
    auto customSource = editableGuide::coldDocument(*customModel, *budget);

    if (!fileSource || !customSource) {
      const auto failure = !fileSource ? fileSource.error() : customSource.error();

      std::fprintf(stderr, "Cannot admit cold document readers (source code %d).\n", static_cast<int>(failure.code));

      return 1;
    }

    session->model = *fileModel;
    session->sources = {*fileModel, *customModel};
    session->controlled = custom;
    catalog->budget = *budget;
    catalog->filePath = fixture;
    catalog->controlled = custom;
    catalog->bindings = {{1, 0, *fileSource}, {2, 1, *customSource}};
    state->catalog = std::move(catalog);

    auto scene = editableGuide::makeWorkbench(session, *fileSource, state);

    return scene | ui::runApp();
  } catch (const std::exception &error) {
    std::fprintf(stderr, "Workbench failure: %s\n", error.what());

    return 1;
  }
}
#endif
