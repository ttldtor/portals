// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>

#include <iostream>

int main() {
  using namespace portals;

  try {
    auto app = Application::create();

    if (!app) {
      return 1;
    }

    auto scene = ManagedScene::create(**app);

    if (!scene) {
      return 2;
    }

    ui::Ref<TextArea> editor;
    auto mounted = ui::mount(**scene, ui::textArea(editor, "one\r\ntwo\n"));

    if (!mounted) {
      return 3;
    }

    auto before = editor.textSnapshot();
    auto inserted = editor.insertText("new ");
    auto after = editor.textSnapshot();

    if (!before || !inserted || !inserted->accepted || !after || before->bytes != "one\r\ntwo\n" ||
        after->bytes != "new one\r\ntwo\n" || after->version.revision <= before->version.revision) {
      return 4;
    }

    auto undone = editor.undo();
    auto restored = editor.textSnapshot();

    if (!undone || !undone->accepted || !restored || restored->bytes != before->bytes) {
      return 5;
    }

    auto readOnly = editor.setReadOnly(true);
    auto refused = editor.clear();

    if (!readOnly || !refused || refused->accepted || refused->presentationError != TreeError::WOULD_BLOCK) {
      return 6;
    }

    scene->reset();

    if (editor.status() || editor.textSnapshot() || restored->bytes != "one\r\ntwo\n") {
      return 7;
    }

    std::cout << "Installed TextArea source/Ref/history/lifetime passed\n";

    return 0;
  } catch (const std::bad_alloc &) {
    return 8;
  }
}
