// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once

#include <portals/file_dialog.hpp>
#include <portals/ui_dialogs.hpp>

namespace portals {
/** @brief Final user decision; recoverable errors remain visible in the open chooser. */
struct FileDialogResult {
  ~FileDialogResult() = default;             ///< Keep native path transfers inside fallible callback boundaries.
  std::optional<std::filesystem::path> path; ///< Owning selected native path; empty for user cancellation.
};
} // namespace portals

namespace portals::ui {
namespace detail {
struct FileDialogBinding;
struct FileDialogAccess;
} // namespace detail

/** @brief Copyable UI-affine weak observation of one mounted reusable chooser.
 * The scene owns the worker tickets and callbacks. Removing the layer cancels without a result callback.
 * A failed mount leaves commands unavailable. Copies do not keep the scene, view or worker job alive.
 */
class FileDialog {
public:
  FileDialog(); ///< Allocate an empty observing slot; construction may throw std::bad_alloc.
  /** @brief Open/restart the mounted modal chooser; no filesystem work executes on UI.
   * @param startDirectory Optional runtime native candidate, copied before submission; empty uses configured initial
   * path.
   * @return Success, CLOSED before/after mount, WRONG_THREAD, or exact admission/allocation failure.
   * A rejected first request leaves an open chooser with a recoverable status and permits retry/cancel.
   */
  std::expected<void, TreeError> open(const std::filesystem::path &startDirectory = {}) const;
  /** @brief Dismiss, cancel worker work and emit one empty result on UI.
   * @return Success (including already closed), WRONG_THREAD, CLOSED, or managed dismissal failure.
   */
  std::expected<void, TreeError> cancel() const;
  /** @return True while the mounted chooser is open; false for an unavailable observation. UI-only. */
  bool opened() const;

private:
  friend struct detail::FileDialogAccess;
  std::shared_ptr<detail::FileDialogBinding> binding_;
};

/** @brief Cold common chooser using the existing Dialog, focus manager and host background executor.
 * @param reference Empty weak observation; at most one live layer may use the same slot.
 * @param options Owning native paths and positive metadata resource bounds.
 * @param onResult Owning UI callback after selection/cancellation and dismissal; teardown never calls it.
 * @param dialogOptions Existing modal geometry; mode must remain MODAL and Escape cancellation is enabled.
 * @return Initially inactive Dialog recipe for overlayHost; mount and hidden views perform no filesystem I/O.
 * Parent/Home navigate, typed path+Enter navigates/validates, list Enter/double-click activates, Open/Select
 * validates the current selection/directory. Tab/Shift+Tab and Escape use the existing modal focus manager.
 * Directory symlinks are followed by metadata checks. There is no recursive scan, file read/write, or shell call.
 * Truncated lists show a finite prefix sorted directories first; typed paths remain available for omitted entries.
 */
Description<Dialog> fileDialog(FileDialog reference, FileDialogOptions options,
                               std::function<void(FileDialogResult)> onResult, DialogOptions dialogOptions = {});

/** @brief Two recipes sharing one chooser, mounted by the caller in the same root overlay host. */
struct PathPicker {
  Description<Row> field;    ///< One-line form field; put this in the ordinary form body.
  Description<Dialog> layer; ///< Matching chooser layer; put this in the top-level overlayHost.
};

/** @brief Compose a form draft and Browse button with its own chooser and callback route.
 * @param initial Native initial draft; printable representation is edited independently of actual selected paths.
 * @param options Chooser policy; empty initialDirectory starts from initial's parent (computed lexically).
 * @param onSelected UI callback after worker-validated selection; cancellation preserves the current form draft.
 * @return Owning field/layer bundle; mount field in the form and layer in its top-level overlayHost.
 * The first slice validates typed drafts by opening the same chooser on Enter or Browse; it does not
 * publish unchecked draft edits. Only worker-validated selections call onSelected.
 */
PathPicker pathPicker(std::filesystem::path initial, FileDialogOptions options,
                      std::function<void(std::filesystem::path)> onSelected);
} // namespace portals::ui
