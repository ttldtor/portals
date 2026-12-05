// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui_masked_input.hpp>
#include <portals/ui_scene_pipeline.hpp>
static_assert(requires(portals::ui::Ref<portals::MaskedInput> code) {
  portals::ui::maskedInput(code, "AA-99").placeholder("AB-12").readOnly().editMode(portals::EditMode::EXPLICIT);
  code.text();
  code.undo();
  code.redo();
  code.clear();
  code.draftText();
  code.committedText();
  portals::ui::onTextEdited(code, [] {
  });
  portals::ui::onEditingFinished(code, [] {
  });
});
