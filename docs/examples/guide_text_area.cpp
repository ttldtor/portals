// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>

#include <expected>
#include <format>
#include <iostream>
#include <memory>
#include <new>
#include <string>
#include <string_view>

namespace {
/** @brief Application-local plain clipboard shared by both views; no operating-system access. */
class LocalClipboard final : public portals::Clipboard {
public:
  /** @param maxBytes Whole-payload admission cap. @return Owning bytes or WOULD_BLOCK. */
  std::expected<std::string, portals::TreeError> read(std::size_t maxBytes) override {
    if (bytes_.size() > maxBytes) {
      return std::unexpected(portals::TreeError::WOULD_BLOCK);
    }

    return bytes_;
  }

  /** @param bytes Borrowed plain source copied now. @return Success after the whole copy. */
  std::expected<void, portals::TreeError> write(std::string_view bytes) override {
    bytes_.assign(bytes);

    return {};
  }

private:
  std::string bytes_;
};
} // namespace

/** @brief Edit one finite document through independent views without reading or writing files.
 * @param argc Argument count; only --help is accepted.
 * @param argv Borrowed process arguments.
 * @return Runner status, 1 for setup allocation/model failure, or 2 for invalid arguments.
 */
int main(int argc, char **argv) {
  using namespace portals;

  if (argc == 2 && std::string_view(argv[1]) == "--help") {
    std::cout << "TextArea: finite UTF-8 multiline editing with shared Undo and independent views.\n"
                 "Usage: portals_text_area_example [--help]\n"
                 "Defaults: 1 MiB source, 128 history groups / 32 MiB logical history; no file I/O.\n"
                 "Enter: newline; Tab: focus; Ctrl+Tab: literal tab; Shift+arrows: selection.\n"
                 "Home/End: line; Ctrl+Home/End: document; PgUp/PgDn and wheel: scroll.\n"
                 "Ctrl+A: select all; Ctrl+Z/Y: shared history; Ctrl+C/X/V: application-local clipboard.\n"
                 "Terminal paste is accepted. Themes switches Nord/Latte. F10 quits.\n"
                 "Both views edit the document. Source separators are preserved; new Enter uses LF.\n"
                 "Exit: 0 orderly quit/help; 1 setup/runner error; 2 invalid arguments.\n";

    return 0;
  }

  if (argc != 1) {
    std::cerr << "Unknown argument; use --help\n";

    return 2;
  }

  try {
    ui::TextAreaConfig config;
    auto created = FiniteTextDocument::create(
      "# Shared notes\n\nEdit this document. The other view keeps its own cursor.\n"
      "Unicode: cafe\xcc\x81, \xe7\x95\x8c, \xf0\x9f\x8c\x8d\n"
      "\tTabs remain tabs in the source.\n\nUndo in either view uses one document history.\n",
      config.document);

    if (!created) {
      std::cerr << "Cannot create the finite document\n";

      return 1;
    }

    auto document = std::shared_ptr<FiniteTextDocument>(std::move(*created));
    config.clipboard = std::make_shared<LocalClipboard>();

    return [document = std::move(document), config = std::move(config)] {
      ui::Ref<TextArea> editor;
      ui::Ref<Label> status;
      ui::Ref<ThemeSelector> themes;
      auto editing = config;
      editing.result = [status](const TextAreaResult &result) -> std::expected<void, TreeError> {
        status.text() = result.hasValue() ? "Ready | both views share one history"
                        : result.accepted ? "Edit accepted; view preparation failed"
                                          : "Command refused; source preserved";

        return {};
      };

      const auto inspect = [editor, status]() -> std::expected<void, ManagedError> {
        auto snapshot = editor.textSnapshot();

        if (!snapshot) {
          return std::unexpected(snapshot.error());
        }

        status.text() = std::format("{} UTF-8 bytes | revision {}", snapshot->bytes.size(), snapshot->version.revision);

        return {};
      };

      // clang-format off
      return ui::scene(
        ui::column(
          ui::label("TextArea | one document, independent views | F10: quit"),
          ui::textArea(editor, document, editing).height(9).framed("rounded", "Editor"),
          ui::textArea(document, editing).height(7).framed("rounded", "Second editor"),
          ui::row(ui::button("Themes", [themes] { return themes.requestOpen(); }),
                  ui::button("Inspect source", inspect)),
          ui::label(status, "Enter: newline | Ctrl+Z/Y: history | local clipboard: Ctrl+C/X/V"),
          ui::label("Tab: focus | Ctrl+Tab: tab | Shift+arrows: select | wheel: one line"))
          .maxWidth(98),
        ui::themeSelector(themes, {{"nord", "Nord", nordTheme}, {"latte", "Latte", catppuccinLatteTheme}}))
        | ui::onKey("F10", ui::quit);
      // clang-format on
    } | ui::runApp();
  } catch (const std::bad_alloc &) {
    std::cerr << "Cannot allocate the editor application\n";

    return 1;
  }
}
