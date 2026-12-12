// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "large_model_field/workbench.hpp"

#include <iostream>

namespace largeFieldGuide {
namespace {
ModelBookmark bookmark(ModelResource resource, RowId row) {
  return checked(ModelBookmark::create(resource, {PositionKind::ITEM, row, 0, 1}));
}

std::string_view statusName(EditStatus status) {
  switch (status) {
  case EditStatus::CLEAN:
    return "Clean";
  case EditStatus::DIRTY:
    return "Draft";
  case EditStatus::PENDING:
    return "Pending";
  case EditStatus::ACCEPTED:
    return "Published";
  case EditStatus::INVALID:
    return "Invalid";
  case EditStatus::CONFLICT:
    return "Conflict - cancel to reload";
  case EditStatus::TARGET_MISSING:
    return "Missing record";
  case EditStatus::READ_ONLY:
    return "Read only";
  case EditStatus::CLOSED:
    return "Closed source";
  case EditStatus::REJECTED:
    return "Rejected (check source limits)";
  }
  return "Unknown result";
}
} // namespace

Workbench::Workbench(Limits limits)
    : backend(std::make_shared<Backend>(limits)),
      navigation(ui::navigation<Record>(backend->sources[0].resource, backend->sources[0].session,
                                        bookmark(backend->sources[0].resource, ENTRY))),
      edit(ui::edit(navigation, {.mode = EditMode::EXPLICIT})) {
  auto valid = [limit = limits.fieldBytes](const std::string &value) {
    return !value.empty() && value.size() <= limit;
  };
  name = edit.field("name", &Record::name, std::make_shared<Endpoint>(backend, "name")).validate(valid);
  note = edit.field("note", &Record::note, std::make_shared<Endpoint>(backend, "note")).validate(valid);
}

std::expected<void, ManagedError> Workbench::selectSource(std::size_t index) const {
  const auto &source = backend->sources.at(index);
  return navigation.setSource(source.resource, source.session, bookmark(source.resource, ENTRY));
}

std::expected<void, TreeError> Workbench::jump(RowId row) const {
  auto managed = navigation.managed();
  if (!managed) {
    return std::unexpected(TreeError::CLOSED);
  }
  auto channel = managed->current();
  if (!channel) {
    return std::unexpected(channel.error());
  }
  auto current = channel->snapshot();
  if (!current) {
    return std::unexpected(current.error());
  }
  return managed->setCurrent(bookmark((*current)->value.resource, row));
}

EditorCommandResult Workbench::apply() const {
  const auto command = edit.commit();
  std::string message;

  if (auto result = edit.lastResult()) {
    for (const auto &receipt : result->fields) {
      if (!message.empty()) {
        message += " | ";
      }
      message += std::string(receipt.target.field.name()) + ": " + std::string(statusName(receipt.status));
    }
  }

  if (message.empty()) {
    message = command ? "No changed fields" : "Apply was not admitted";
  }

  status.text() = message;
  return command;
}

EditorCommandResult Workbench::cancel() const {
  const auto command = edit.cancel();

  status.text() = command ? "Canceled current drafts; accepted values reloaded" : "Cancel was not admitted";
  return command;
}

std::expected<void, ManagedError> Workbench::externalUpdate() const {
  auto target = name.snapshot();
  if (!target) {
    return std::unexpected(ManagedError{ManagedPhase::INPUT, {}, target.error(), {}, {}});
  }
  const auto &where = target->target;
  auto changed = backend->publish(where.resource, where.row, "name",
                                  "External v" + std::to_string(where.baseVersion + 1), where.baseVersion);
  if (!changed) {
    return (status.text() = "External update refused; cancel to reload or check source limits").result();
  }
  return (status.text() = "Source name changed externally; Apply checks the old version").result();
}

std::expected<void, ManagedError> Workbench::toggleTheme() const {
  auto selected = themes.snapshot();
  if (!selected) {
    return std::unexpected(selected.error());
  }
  auto preview = themes.preview((*selected)->lastCommittedId == "light" ? "dark" : "light");
  return preview ? themes.commit() : preview;
}

ui::Scene makeWorkbench(std::shared_ptr<Workbench> state, bool light, ui::SceneOptions options) {
  auto valid = [limit = state->backend->limits.fieldBytes](std::string_view value) {
    return value.empty() || value.size() > limit
             ? FieldValidation{FieldStatus::INVALID, "Use 1 to " + std::to_string(limit) + " UTF-8 bytes"}
             : FieldValidation::valid();
  };
  auto caption = [backend = state->backend](const NavigationPosition &position) {
    const auto index = backend->sourceIndex(position.resource);
    return (index ? backend->sources[*index].name : std::string("No source")) + " | key " +
           (position.row ? std::to_string(position.row->value) : std::string("none"));
  };

  LinearOptions gapOptions{};

  gapOptions.gap = 1;

  ui::FormFieldConfig noteConfig{};

  noteConfig.validate = valid;

  auto nameConfig = noteConfig;

  nameConfig.help = "Required; Apply publishes to this running source";

  // clang-format off
  auto scene = ui::scene(ui::vbox(gapOptions,
    ui::label(state->navigation.current(), caption).reference(state->caption),
    ui::vbox(gapOptions,
      ui::formField("Name", state->name, nameConfig)
        .minHeight(4).reference(state->nameControl),
      ui::formField("Note", state->note, noteConfig).minHeight(3).reference(state->noteControl))
      .framed("rounded", "Current record"),
    ui::hbox(gapOptions,
      ui::button(state->applyButton, "Apply F2", [state] { return state->apply(); }),
      ui::button(state->cancelButton, "Cancel F3", [state] { return state->cancel(); }),
      ui::button("External F4", [state] { return state->externalUpdate(); })),
    ui::hbox(gapOptions,
      ui::button("Atlas F5", [state] { return state->selectSource(0); }),
      ui::button("Boreal F6", [state] { return state->selectSource(1); }),
      ui::button("Theme F9", [state] { return state->toggleTheme(); })),
    ui::hbox(gapOptions,
      ui::button("Entry F7", [state] { return state->jump(Workbench::ENTRY); }),
      ui::button("Near F8", [state] { return state->jump(Workbench::NEAR_KEY); }),
      ui::button("Distant F12", [state] { return state->jump(Workbench::DISTANT); })),
    ui::label(state->status, "Edit either field; source switches remember keys and drafts"),
    ui::label("Tab: focus | Ctrl+A: select text | F10 / Ctrl+C: quit"))
      .maxWidth(78).fitHeight().framed("rounded", "Keyed record workspace"), options)
    | ui::theme(light ? catppuccinLatteTheme() : nordTheme())
    | ui::themeSelection(state->themes, {{"dark", "Nord", nordTheme}, {"light", "Latte", catppuccinLatteTheme}})
    | ui::onKey("F2", [state] { return state->apply(); })
    | ui::onKey("F3", [state] { return state->cancel(); })
    | ui::onKey("F4", [state] { return state->externalUpdate(); })
    | ui::onKey("F5", [state] { return state->selectSource(0); })
    | ui::onKey("F6", [state] { return state->selectSource(1); })
    | ui::onKey("F7", [state] { return state->jump(Workbench::ENTRY); })
    | ui::onKey("F8", [state] { return state->jump(Workbench::NEAR_KEY); })
    | ui::onKey("F12", [state] { return state->jump(Workbench::DISTANT); })
    | ui::onKey("F9", [state] { return state->toggleTheme(); })
    | ui::onKey("F10 | Ctrl+C", ui::quit);
  // clang-format on
  scene.configure([state, light](ManagedScene &) -> std::expected<void, ManagedError> {
    auto preview = state->themes.preview(light ? "light" : "dark");
    return preview ? state->themes.commit() : preview;
  });
  return scene;
}
} // namespace largeFieldGuide

#ifndef PORTALS_LARGE_MODEL_FIELD_GUIDE_NO_MAIN
int main() {
  try {
    return largeFieldGuide::makeWorkbench(std::make_shared<largeFieldGuide::Workbench>()).runApp();
  } catch (const std::exception &error) {
    std::cerr << "Record workspace: " << error.what() << '\n';
    return 1;
  }
}
#endif
