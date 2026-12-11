// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui_file_dialog.hpp>

#include <portals/ui.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <thread>

namespace portals::ui::detail {
struct FileDialogState;

struct FileDialogBinding {
  std::weak_ptr<FileDialogState> state;
  std::thread::id owner{std::this_thread::get_id()};
};

struct FileDialogAccess {
  static const std::shared_ptr<FileDialogBinding> &binding(const FileDialog &reference) {
    return reference.binding_;
  }
};

namespace {
TreeError treeCause(const ManagedError &error) {
  const auto *cause = std::get_if<TreeError>(&error.cause);

  return cause ? *cause : TreeError::CALLBACK_FAILED;
}

std::filesystem::path typedPath(std::string_view text) {
  return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t *>(text.data()), text.size()));
}

const char *statusText(FileDialogStatus status) {
  switch (status) {
  case FileDialogStatus::READY:
    return "Enter/double-click opens; Tab changes control";
  case FileDialogStatus::TRUNCATED:
    return "Listing truncated: narrow the path or type an omitted name";
  case FileDialogStatus::PERMISSION_DENIED:
    return "Permission denied: choose another path or retry";
  case FileDialogStatus::INVALID_PATH:
    return "Invalid path or path limit exceeded";
  case FileDialogStatus::NO_MEMORY:
    return "Not enough memory: retry or cancel";
  case FileDialogStatus::BUSY:
    return "Worker busy: retry or cancel";
  case FileDialogStatus::UNAVAILABLE:
    return "Path unavailable or object type does not match";
  case FileDialogStatus::SELECTED:
    return "Selected";
  }

  return "Path unavailable";
}
} // namespace

class FileDialogRows;

struct FileDialogState : std::enable_shared_from_this<FileDialogState> {
  FileDialogOptions options;
  std::function<void(FileDialogResult)> callback;
  Ref<Dialog> dialog;
  Ref<LineEdit> pathbar;
  Ref<Label> status;
  Ref<Button> currentFolder;
  Node<Widget> rows;
  Application *app{};
  std::weak_ptr<const void> lifetime;
  std::unique_ptr<FileDialogBrowser> browser;
  std::shared_ptr<const FileDialogListing> snapshot;
  std::shared_ptr<const FileDialogListing> selectedSnapshot;
  std::uint64_t selectedToken{};
  std::filesystem::path directory;
  std::filesystem::path displayedNative;
  std::string displayedPath;
  std::string listingPathbarText;
  bool active{};
  bool allFiles{};
  bool completing{};
  bool busy{};

  bool live() const {
    return app && !lifetime.expired();
  }

  void message(const char *text) {
    // Status failures must not convert a recoverable filesystem error into a selected result.
    try {
      (void)status.text().set(text).result();
    } catch (const std::bad_alloc &) {
    }
  }

  void dirty() {
    if (live()) {
      const bool currentDirectoryAvailable = active && !busy && snapshot && !snapshot->locations &&
                                             !snapshot->directory.empty() &&
                                             (snapshot->status == FileDialogStatus::READY ||
                                              snapshot->status == FileDialogStatus::TRUNCATED);

      (void)app->tree().setEnabled(currentFolder.node(), currentDirectoryAvailable);
      (void)app->tree().invalidate(rows, Invalidation::PAINT);
    }
  }

  std::expected<void, TreeError> ensureBrowser() {
    if (browser) {
      return {};
    }

    auto *executor = app->background();

    if (!executor) {
      message("Background service unavailable");
      return std::unexpected(TreeError::CLOSED);
    }

    const auto weak = weak_from_this();
    auto created = FileDialogBrowser::create(
      app->scheduler(), *executor, options, [weak](std::shared_ptr<const FileDialogListing> value) {
        if (const auto state = weak.lock(); state && state->live() && state->active) {
          try {
            state->receive(std::move(value));
          } catch (const std::bad_alloc &) {
            state->busy = false;
            state->message(statusText(FileDialogStatus::NO_MEMORY));
          }
        }
      });

    if (!created) {
      return std::unexpected(created.error());
    }

    browser = std::move(*created);
    return {};
  }

  std::expected<void, TreeError> request(const std::filesystem::path &path, bool select = false,
                                         std::optional<std::string_view> submittedDraft = std::nullopt,
                                         bool locations = false) {
    try {
      std::string expectedText;

      if (submittedDraft) {
        expectedText = *submittedDraft;
      } else {
        auto currentText = pathbar.text().get();

        if (!currentText) {
          return std::unexpected(treeCause(currentText.error()));
        }

        expectedText.swap(*currentText);
      }

      auto ready = ensureBrowser();

      if (!ready) {
        return ready;
      }

      const auto accepted = locations ? browser->requestLocations() : browser->request(path, select, allFiles);

      if (!accepted) {
        message(accepted.error() == TreeError::NO_MEMORY     ? statusText(FileDialogStatus::NO_MEMORY)
                : accepted.error() == TreeError::WOULD_BLOCK ? statusText(FileDialogStatus::BUSY)
                                                             : statusText(FileDialogStatus::INVALID_PATH));
        return {};
      }

      listingPathbarText.swap(expectedText);
      busy = true;
      selectedSnapshot.reset();
      selectedToken = 0;
      message(locations ? "Reading filesystem locations..." : "Reading directory metadata...");
      dirty();
      return {};
    } catch (const std::bad_alloc &) {
      message(statusText(FileDialogStatus::NO_MEMORY));
      return {};
    } catch (const std::filesystem::filesystem_error &) {
      message(statusText(FileDialogStatus::INVALID_PATH));
      return {};
    }
  }

  std::expected<void, TreeError> requestLocations() {
    return request({}, false, std::nullopt, true);
  }

  std::expected<void, TreeError> parent() {
    if ((snapshot && snapshot->locations) || directory.empty()) {
      return {};
    }

    const auto parentDirectory = directory.parent_path();

    return parentDirectory == directory ? requestLocations() : request(parentDirectory);
  }

  void receive(std::shared_ptr<const FileDialogListing> value) {
    busy = false;

    if (value->status == FileDialogStatus::SELECTED) {
      // Own the result before dismissal: callbacks may remove the opener, scene or chooser.
      FileDialogResult result{value->directory};

      struct CompletionGuard {
        bool &flag;

        ~CompletionGuard() {
          flag = false;
        }
      };

      completing = true;
      CompletionGuard guard{completing};
      auto dismissed = dialog.dismiss().result();

      completing = false;

      if (!live()) {
        return;
      }

      const auto stillOpen = dialog.opened();

      if (stillOpen && *stillOpen) {
        // Precommit refusal retains the real modal and its usable completion route.
        active = true;
        message(!dismissed && treeCause(dismissed.error()) == TreeError::NO_MEMORY
                  ? statusText(FileDialogStatus::NO_MEMORY)
                  : "Cannot close chooser: retry or cancel");
        return;
      }

      active = false;

      if (browser) {
        (void)browser->cancel();
      }

      if (stillOpen && !*stillOpen) {
        // Observer errors may follow a committed dismissal; never reopen or replay that transaction.
        callback(std::move(result));
      }

      return;
    }

    snapshot = std::move(value);
    selectedSnapshot.reset();
    selectedToken = 0;

    if (snapshot->locations || !snapshot->directory.empty()) {
      if (!snapshot->locations) {
        directory = snapshot->directory;
      }

      try {
        auto currentText = pathbar.text().get();

        if (currentText && *currentText == listingPathbarText) {
          auto native = snapshot->locations ? std::filesystem::path{} : directory;
          auto display = fileDialogDisplayPath(native);
          auto updated = pathbar.text(ProgrammaticChange::RESET_BASELINE).set(display).result();

          if (updated) {
            displayedNative.swap(native);
            displayedPath.swap(display);
          }
        }
      } catch (const std::bad_alloc &) {
        message(statusText(FileDialogStatus::NO_MEMORY));
      }
    }

    message(snapshot->locations && snapshot->status == FileDialogStatus::READY
              ? "Choose a location; Enter/double-click opens"
              : statusText(snapshot->status));
    dirty();
  }

  void dismissed() {
    const bool notify = active && !completing;

    active = false;
    busy = false;
    snapshot.reset();
    selectedSnapshot.reset();
    selectedToken = 0;

    if (browser) {
      (void)browser->cancel();
    }

    if (notify && live()) {
      callback({});
    }
  }

  std::expected<void, TreeError> open(const std::filesystem::path &start) {
    auto shown = dialog.open().result();

    if (!shown) {
      const auto actual = dialog.opened();

      if (!actual || !*actual) {
        return std::unexpected(treeCause(shown.error()));
      }

      // Focus notification can fail after opening committed. Keep the controller consistent with the modal.
      active = true;
      message("Chooser opened with a focus notification error");
    }

    active = true;
    snapshot.reset();
    selectedSnapshot.reset();
    selectedToken = 0;

    if (browser) {
      (void)browser->cancel();
    }

    const auto &candidate = start.empty() ? (directory.empty() ? options.initialDirectory : directory) : start;

    return request(candidate);
  }

  std::expected<void, TreeError> cancel() {
    auto dismissedResult = dialog.dismiss().result();

    return dismissedResult ? std::expected<void, TreeError>{} : std::unexpected(treeCause(dismissedResult.error()));
  }

  std::expected<void, TreeError> typed(bool select = false) {
    auto text = pathbar.text().get();

    if (!text) {
      return std::unexpected(treeCause(text.error()));
    }

    return requestDraft(*text, select);
  }

  std::expected<void, TreeError> requestDraft(std::string_view text, bool select = false) {
    try {
      return request(text == displayedPath ? displayedNative : typedPath(text), select, text);
    } catch (const std::filesystem::filesystem_error &) {
      message(statusText(FileDialogStatus::INVALID_PATH));
      return {};
    }
  }

  std::expected<void, TreeError> activate(const std::shared_ptr<const FileDialogListing> &prepared,
                                          std::uint64_t token) {
    if (busy || !browser) {
      return {};
    }

    auto currentText = pathbar.text().get();

    if (!currentText) {
      return std::unexpected(treeCause(currentText.error()));
    }

    auto accepted = browser->activate(prepared, token, allFiles);

    if (!accepted) {
      message(accepted.error() == TreeError::NO_MEMORY ? statusText(FileDialogStatus::NO_MEMORY)
                                                       : "Listing changed: choose a visible entry again");
      return {};
    }

    listingPathbarText.swap(*currentText);
    busy = true;
    selectedSnapshot.reset();
    selectedToken = 0;
    message("Checking selected path...");
    dirty();
    return {};
  }

  std::expected<void, TreeError> acceptCurrentDirectory() {
    if (!active || busy || options.mode != FileDialogMode::SELECT_DIRECTORY || !browser || !snapshot ||
        snapshot != browser->listing() || snapshot->locations || snapshot->directory.empty() ||
        (snapshot->status != FileDialogStatus::READY && snapshot->status != FileDialogStatus::TRUNCATED)) {
      return {};
    }

    return request(snapshot->directory, true);
  }

  std::expected<void, TreeError> accept() {
    if (busy) {
      return {};
    }

    if (selectedSnapshot && selectedToken && browser && browser->listing() == selectedSnapshot) {
      const auto found = std::ranges::find(selectedSnapshot->entries, selectedToken, &FileDialogEntry::token);

      if (found != selectedSnapshot->entries.end()) {
        if (selectedSnapshot->locations && options.mode == FileDialogMode::OPEN_FILE) {
          return activate(selectedSnapshot, selectedToken);
        }

        return request(found->path, true);
      }
    }

    return typed(options.mode == FileDialogMode::SELECT_DIRECTORY);
  }
};

class FileDialogRows final : public SizedWidget {
public:
  FileDialogRows(std::shared_ptr<FileDialogState> state, WidthPolicy policy)
      : SizedWidget({.width = {.minimum = 1, .preferred = 64, .mode = SizeMode::FLEX},
                     .height = {.minimum = 1, .preferred = 10, .mode = SizeMode::FLEX}}),
        state_(std::move(state)), policy_(policy) {
  }

  void unmount() override {
    state_->active = false;

    if (state_->browser) {
      (void)state_->browser->cancel();
      state_->browser.reset();
    }
  }

  std::expected<CellSize, TreeError> measure(CellSize) override {
    return CellSize{64, 10};
  }

  std::expected<void, TreeError> arrange(CellRect local) override {
    auto bounds = CellRect::from({}, local.size());

    if (!bounds) {
      return std::unexpected(TreeError::INVALID_GEOMETRY);
    }

    bounds_ = *bounds;
    return {};
  }

  std::expected<void, TreeError> prepare(bool focused) {
    try {
      const auto candidate = state_->snapshot;
      const bool changed = prepared_ != candidate;
      const auto count = candidate ? candidate->entries.size() : 0;
      const auto cursor = changed ? 0 : cursor_;
      auto first = changed ? 0 : first_;
      const auto height = static_cast<std::size_t>(std::max(1, bounds_.size().height));

      if (cursor < first) {
        first = cursor;
      }

      if (cursor >= first + height) {
        first = cursor - height + 1;
      }

      std::vector<PreparedRow> rows;

      rows.reserve(std::min(height, count));

      for (std::size_t index = first; index < count && rows.size() < height; ++index) {
        const auto &entry = candidate->entries[index];
        auto caption = GraphemeText::from((entry.directory ? "[+] " : "    ") + entry.label, policy_);

        if (!caption) {
          caption = GraphemeText::from("[name exceeds display limits]", policy_);
        }

        if (!caption) {
          return std::unexpected(TreeError::INVALID_ARGUMENT);
        }

        rows.push_back({entry.token, index, *caption});
      }

      // Commit one coherent presentation. Allocation failure preserves the old snapshot/token mapping.
      visible_.swap(rows);
      prepared_ = candidate;
      cursor_ = cursor;
      first_ = first;
      focused_ = focused;

      if (changed) {
        lastClickToken_ = 0;
      }

      if (count && !state_->busy) {
        state_->selectedSnapshot = prepared_;
        state_->selectedToken = prepared_->entries[cursor_].token;
      }

      return {};
    } catch (const std::bad_alloc &) {
      state_->selectedSnapshot.reset();
      state_->selectedToken = 0;
      state_->message(statusText(FileDialogStatus::NO_MEMORY));
      return {};
    }
  }

  ComputedStyle styleDefaults() const override {
    ComputedStyle result;

    result.selected = {.bold = true, .underline = true};
    return result;
  }

  std::expected<void, TreeError> paint(PaintContext &context) override {
    const auto computed = computedStyle();
    const auto normal = computed ? computed->normal : CellStyle{};
    const auto selected = computed ? computed->selected : CellStyle{.bold = true, .underline = true};
    const std::array<RenderCommand, 1> fill{FillCommand{bounds_, bounds_, normal}};
    auto result = context.submit(fill);

    if (!result) {
      return result;
    }

    for (std::size_t row = 0; row < visible_.size(); ++row) {
      const auto &entry = visible_[row];
      const auto style = entry.index == cursor_ && focused_ ? selected : normal;
      const std::array<RenderCommand, 1> text{
        TextCommand{{0, static_cast<std::int32_t>(row)}, entry.text, bounds_, style}};

      result = context.submit(text);

      if (!result) {
        return result;
      }
    }

    return {};
  }

  std::expected<EventReply, TreeError> event(const RoutedEvent &event) {
    if (const auto *action = std::get_if<ActionEvent>(&event)) {
      if (action->action == portals::Action::ACTIVATE) {
        if (prepared_ && cursor_ < prepared_->entries.size()) {
          (void)state_->activate(prepared_, prepared_->entries[cursor_].token);
        }

        return EventReply::HANDLED;
      }

      if (action->action == portals::Action::MOVE_UP || action->action == portals::Action::MOVE_DOWN ||
          action->action == portals::Action::MOVE_HOME || action->action == portals::Action::MOVE_END) {
        const auto count = prepared_ ? prepared_->entries.size() : 0;

        if (count) {
          if (action->action == portals::Action::MOVE_HOME) {
            cursor_ = 0;
          } else if (action->action == portals::Action::MOVE_END) {
            cursor_ = count - 1;
          } else if (action->action == portals::Action::MOVE_UP) {
            cursor_ -= cursor_ > 0 ? 1 : 0;
          } else {
            cursor_ = std::min(cursor_ + 1, count - 1);
          }
        }

        lastClickToken_ = 0;
        state_->dirty();
        return EventReply::HANDLED;
      }
    }

    if (const auto *mouse = std::get_if<MouseInputEvent>(&event)) {
      if (mouse->action == MouseAction::SCROLL) {
        return this->event(
          ActionEvent{mouse->button == MouseButton::WHEEL_UP ? portals::Action::MOVE_UP : portals::Action::MOVE_DOWN});
      }

      if (mouse->button == MouseButton::LEFT && mouse->action == MouseAction::PRESS) {
        const auto geometry = state_->app->tree().inspect(state_->rows);

        if (!geometry || !geometry->geometry.valid) {
          return EventReply::HANDLED;
        }

        const auto localRow = mouse->row - geometry->geometry.surface.origin().y;

        if (localRow >= 0 && static_cast<std::size_t>(localRow) < visible_.size()) {
          const auto &row = visible_[static_cast<std::size_t>(localRow)];
          const auto now = state_->app->now();
          constexpr SchedulerTime DOUBLE_CLICK_MS = 400;
          const bool doubleClick =
            row.token == lastClickToken_ && now >= lastClickTime_ && now - lastClickTime_ <= DOUBLE_CLICK_MS;

          cursor_ = row.index;
          lastClickToken_ = row.token;
          lastClickTime_ = now;
          state_->selectedSnapshot = prepared_;
          state_->selectedToken = row.token;

          if (doubleClick) {
            lastClickToken_ = 0;
            (void)state_->activate(prepared_, row.token);
          }

          state_->dirty();
        }

        return EventReply::HANDLED;
      }
    }

    return EventReply::IGNORED;
  }

private:
  struct PreparedRow {
    ~PreparedRow() = default;
    std::uint64_t token;
    std::size_t index;
    GraphemeText text;
  };

  std::shared_ptr<FileDialogState> state_;
  WidthPolicy policy_;
  std::shared_ptr<const FileDialogListing> prepared_;
  std::vector<PreparedRow> visible_;
  CellRect bounds_;
  std::size_t cursor_{};
  std::size_t first_{};
  std::uint64_t lastClickToken_{};
  SchedulerTime lastClickTime_{};
  bool focused_{};
};
} // namespace portals::ui::detail

namespace portals::ui {
FileDialog::FileDialog() : binding_(std::make_shared<detail::FileDialogBinding>()) {
}

std::expected<void, TreeError> FileDialog::open(const std::filesystem::path &startDirectory) const {
  if (!binding_) {
    return std::unexpected(TreeError::CLOSED);
  }

  if (binding_->owner != std::this_thread::get_id()) {
    return std::unexpected(TreeError::WRONG_THREAD);
  }

  const auto state = binding_->state.lock();

  return state && state->live() ? state->open(startDirectory) : std::unexpected(TreeError::CLOSED);
}

std::expected<void, TreeError> FileDialog::cancel() const {
  if (!binding_) {
    return std::unexpected(TreeError::CLOSED);
  }

  if (binding_->owner != std::this_thread::get_id()) {
    return std::unexpected(TreeError::WRONG_THREAD);
  }

  const auto state = binding_->state.lock();

  return state && state->live() ? state->cancel() : std::unexpected(TreeError::CLOSED);
}

bool FileDialog::opened() const {
  if (!binding_ || binding_->owner != std::this_thread::get_id()) {
    return false;
  }

  const auto state = binding_->state.lock();

  return state && state->live() && state->active;
}

Description<Dialog> fileDialog(FileDialog reference, FileDialogOptions options,
                               std::function<void(FileDialogResult)> onResult, DialogOptions dialogOptions) {
  auto state = std::make_shared<detail::FileDialogState>();

  state->options = std::move(options);
  state->callback = std::move(onResult);

  const auto weak = std::weak_ptr(state);
  LineEditConfig editor;

  editor.options.editMode = EditMode::EXPLICIT;
  editor.options.limits.max_input_bytes = state->options.maxPathUnits * 4;
  editor.options.limits.max_graphemes = state->options.maxPathUnits;
  editor.options.limits.max_cells = state->options.maxPathUnits * 2;
  editor.result = [weak](LineEditResult result) -> std::expected<void, TreeError> {
    if (result.status == LineEditStatus::CANCELLED && result.trigger == LineEditTrigger::INPUT) {
      if (const auto current = weak.lock()) {
        return current->cancel();
      }
    }

    if (result.status == LineEditStatus::COMMITTED && result.trigger == LineEditTrigger::INPUT && result.commit) {
      if (const auto current = weak.lock()) {
        return current->requestDraft(result.commit->snapshot->value);
      }
    }

    return {};
  };

  auto listing = detail::Access::cold<detail::FileDialogRows>(
    [state](ManagedScene &scene, Node<Widget> parent,
            detail::MountContext &) -> std::expected<Node<detail::FileDialogRows>, ManagedError> {
      auto node = scene.emplace<detail::FileDialogRows>(parent, state, scene.widthPolicy());

      if (node) {
        state->rows = *node;
      }

      return node;
    });

  auto rows = detail::Access::intrinsicStyle(std::move(listing), StyleTarget{.type = "FileDialogList", .control = true})
                .style({.type = "FileDialogList", .classes = {"file-dialog-list"}})
                .onEvent([](detail::FileDialogRows &view, const RoutedEvent &event) {
                  return view.event(event);
                })
                .onPrepare([state](detail::FileDialogRows &view, Node<Widget> focused) {
                  return view.prepare(focused == state->rows);
                });
  auto body = vbox(lineEdit(state->pathbar, "", std::move(editor)),
                   hbox(button("Parent",
                               [weak] {
                                 if (const auto current = weak.lock()) {
                                   return current->parent();
                                 }
                                 return std::expected<void, TreeError>{};
                               }),
#ifdef _WIN32
                        button("Drives",
#else
                        button("Root",
#endif
                               [weak] {
                                 if (const auto current = weak.lock()) {
                                   return current->requestLocations();
                                 }
                                 return std::expected<void, TreeError>{};
                               }),
                        button("Home",
                               [weak] {
                                 if (const auto current = weak.lock()) {
                                   return current->request(current->options.homeDirectory);
                                 }
                                 return std::expected<void, TreeError>{};
                               })
                          .enabled(!state->options.homeDirectory.empty()),
                        button("All files / Filter",
                               [weak] {
                                 if (const auto current = weak.lock()) {
                                   current->allFiles = !current->allFiles;
                                   return current->snapshot && current->snapshot->locations
                                            ? current->requestLocations()
                                            : current->request(current->directory);
                                 }
                                 return std::expected<void, TreeError>{};
                               })
                          .enabled(!state->options.suffixes.empty())),
                   std::move(rows), label(state->status, "Ready"),
                   hbox(button(state->options.mode == FileDialogMode::OPEN_FILE ? "Open" : "Select",
                               [weak] {
                                 if (const auto current = weak.lock()) {
                                   return current->accept();
                                 }
                                 return std::expected<void, TreeError>{};
                               }),
                        button(state->currentFolder, "Current folder",
                               [weak] {
                                 if (const auto current = weak.lock()) {
                                   return current->acceptCurrentDirectory();
                                 }
                                 return std::expected<void, TreeError>{};
                               })
                          .visible(state->options.mode == FileDialogMode::SELECT_DIRECTORY)
                          .enabled(false),
                        button("Cancel", [reference] {
                          return reference.cancel();
                        })));

  dialogOptions.closeOnEscape = true;

  return dialog(state->dialog, state->options.mode == FileDialogMode::OPEN_FILE ? "Open file" : "Select directory",
                std::move(body), dialogOptions)
    .onDismiss([weak](DialogDismissReason) {
      if (const auto current = weak.lock()) {
        current->dismissed();
      }
    })
    .setup(
      [state, reference, dialogOptions](ManagedScene &scene, Node<Dialog> node) -> std::expected<void, ManagedError> {
        const auto &binding = detail::FileDialogAccess::binding(reference);

        if (!validFileDialogOptions(state->options) || !binding || binding->owner != std::this_thread::get_id() ||
            !binding->state.expired() || !state->callback || dialogOptions.mode != DialogMode::MODAL ||
            state->options.initialDirectory.empty() ||
            state->options.maxPathUnits > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max()) / 4) {
          return std::unexpected(detail::error(node, TreeError::INVALID_ARGUMENT));
        }

        auto background = detail::SceneAccess::requireBackground(scene);

        if (!background) {
          return background;
        }

        state->app = &detail::SceneAccess::application(scene);
        state->lifetime = detail::Access::lifetime(scene);
        binding->state = state;
        return {};
      });
}

PathPicker pathPicker(std::filesystem::path initial, FileDialogOptions options,
                      std::function<void(std::filesystem::path)> onSelected) {
  FileDialog chooser;
  Ref<LineEdit> editor;

  if (options.initialDirectory.empty()) {
    options.initialDirectory = initial.parent_path();
  }

  struct DraftIdentity {
    std::filesystem::path native;
    std::string display;
  };

  auto identity = std::make_shared<DraftIdentity>();

  identity->native = initial;
  identity->display = fileDialogDisplayPath(initial);

  const auto browseValue = [chooser, identity, fileField = options.mode == FileDialogMode::OPEN_FILE](
                             std::string_view value, bool browseParent) -> std::expected<void, TreeError> {
    try {
      auto candidate = value == identity->display ? identity->native : detail::typedPath(value);

      // File fields browse their lexical parent; Enter still submits the literal native draft.
      if (browseParent && fileField) {
        candidate = candidate.parent_path();

        if (candidate.empty()) {
          candidate = ".";
        }
      }

      return chooser.open(candidate);
    } catch (const std::filesystem::filesystem_error &) {
      return std::unexpected(TreeError::INVALID_ARGUMENT);
    }
  };
  const auto browse = [editor, browseValue]() -> std::expected<void, TreeError> {
    auto value = editor.text().get();

    if (!value) {
      return std::unexpected(detail::treeCause(value.error()));
    }

    return browseValue(*value, true);
  };
  LineEditConfig config;

  config.options.editMode = EditMode::EXPLICIT;
  config.result = [browseValue](LineEditResult result) -> std::expected<void, TreeError> {
    return result.status == LineEditStatus::COMMITTED && result.trigger == LineEditTrigger::INPUT && result.commit
             ? browseValue(result.commit->snapshot->value, false)
             : std::expected<void, TreeError>{};
  };
  return {hbox(lineEdit(editor, identity->display, config), button("Browse", browse)),
          fileDialog(chooser, std::move(options),
                     [editor, identity, callback = std::move(onSelected)](FileDialogResult result) {
                       if (result.path) {
                         auto display = fileDialogDisplayPath(*result.path);
                         auto updated = editor.text(ProgrammaticChange::RESET_BASELINE).set(display).result();

                         if (updated && callback) {
                           identity->native = *result.path;
                           identity->display = std::move(display);
                           callback(std::move(*result.path));
                         }
                       }
                     })};
}
} // namespace portals::ui
