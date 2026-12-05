// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui_masked_input.hpp>
#include <portals/ui_mount.hpp>

int main() {
  using namespace portals;
  auto app = Application::create().value();
  auto owner = ManagedScene::create(*app).value();
  auto model = owner->state(std::string{}).value();
  ui::Ref<MaskedInput> code;
  if (!ui::mount(*owner, ui::maskedInput(code, "AA-99", model))) {
    return 1;
  }
  if (!app->router().dispatch(PasteInputEvent{"AB12"}) || model.snapshot().value()->value != "AB-12" ||
      code.text().get() != "AB-12") {
    return 2;
  }
  if (!code.undo() || code.text().get() != "" || model.snapshot().value()->value != "AB-12") {
    return 3;
  }
  if (!code.redo() || code.text().get() != "AB-12") {
    return 4;
  }
  model.set("invalid").value();
  const auto invalid = code.committedText().snapshot();
  if (invalid || !invalid.error().mask || invalid.error().mask->code != MaskError::SOURCE_NOT_ACCEPTABLE) {
    return 5;
  }
  model.set("").value();
  return owner->prepare(*app, {30, 4}) ? 0 : 6;
}
