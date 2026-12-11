// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>
#include <portals/ui_file_dialog.hpp>

#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <string_view>

//! [file-dialog-example]
/** @brief Select one existing file or directory using two independent choosers.
 * @return Zero for help or orderly exit, one on application failure, two for invalid arguments.
 */
int main(int argc, char **argv) {
  using namespace portals;

  if (argc == 2 && std::string_view(argv[1]) == "--help") {
    std::cout << "Choose one existing file or directory.\n"
                 "Usage: guide_file_dialog [--help]\n"
                 "Without arguments opens a terminal UI; Escape closes a chooser, F10 exits the main form. Metadata is read in the background.\n"
                 "Exit codes: 0 help or orderly exit, 1 application failure, 2 invalid arguments.\n";
    return 0;
  }
  if (argc != 1) {
    std::cerr << "Usage: guide_file_dialog [--help]\n";
    return 2;
  }

  return [] {
    ui::FileDialog files;
    ui::FileDialog folders;
    ui::Ref<Label> status;
    auto selected = std::make_shared<std::optional<std::filesystem::path>>();
    auto onResult = [status, selected](FileDialogResult result) {
      if (!result.path) {
        status.text() = "Cancelled";
        return;
      }
      *selected = std::move(result.path);
      status.text() = fileDialogDisplayPath(**selected);
    };
    FileDialogOptions fileOptions;
    fileOptions.initialDirectory = ".";
    FileDialogOptions folderOptions;
    folderOptions.mode = FileDialogMode::SELECT_DIRECTORY;
    folderOptions.initialDirectory = ".";

    // clang-format off
    return ui::scene(ui::overlayHost(
      ui::vbox(
        ui::label("Select a file/folder; Esc cancels chooser, F10 exits the main form."),
        ui::label(status, "No selection"),
        ui::button("Open file", [files] { return files.open(); }),
        ui::button("Select folder", [folders] { return folders.open(); }),
        ui::button("Exit", [] { ui::quit(); })),
      ui::fileDialog(files, fileOptions, onResult),
      ui::fileDialog(folders, folderOptions, onResult)))
      | ui::onKey("F10", ui::quit);
    // clang-format on
  } | ui::runApp();
}
//! [file-dialog-example]
