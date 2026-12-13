# Choose a file or directory {#file-dialog}

[Русская версия](ru/file-dialog.md)

Include `<portals/ui_file_dialog.hpp>` explicitly to add a common modal chooser to
an existing scene. It selects one existing regular file (`OPEN_FILE`, the default)
or one existing directory (`SELECT_DIRECTORY`). Save and multiple selection are
not supported. The chooser reads filesystem metadata; it does not open file
contents, write files, scan recursively, or invoke a shell.

## Run the example

The example mounts two independent chooser layers in one root overlay host. Choose
**Open file** or **Select folder**; the label displays the selected path. Escape
cancels the active chooser. F10 exits from the main form; close a chooser first. The owning native path is
retained in `selected`; use that path for subsequent I/O, handling any opening errors.

\include guide_file_dialog.cpp

Build the example against `portals::core` with C++23; see [using the installed
package](package.md). Run it without arguments in a supported terminal. `--help`
prints usage without opening the terminal UI or reading directory metadata. Exit
status is 0 for help or orderly exit, 1 for an application failure and 2 for an
invalid argument.

## Mount and operate

Create a `ui::FileDialog` for each live layer and pass it to `ui::fileDialog` with
owning `FileDialogOptions` and a UI result callback. Mount each layer in the root
`ui::overlayHost`; a handle observes the mounted layer weakly and does not extend
its lifetime. Call `open()` on the UI thread after mounting, optionally supplying a
native start path. Return or otherwise handle its `std::expected` error. A rejected
initial metadata request can leave the chooser open with a recoverable status;
retry or cancel it. `cancel()` is also a checked UI-thread operation. User
cancellation yields one result with an empty `path`; destroying the layer cancels
work without invoking the result callback. A selected result owns its native path
and is delivered after dismissal. Avoid reopening or mutating the chooser from
within a cancellation callback without accounting for synchronous completion.

### Navigate and find

**Path** is the location field. Ctrl+L focuses it; Enter navigates or validates
its native path. **Back** (Alt+Left) restores recent navigation, page and selection.
**Up** (Alt+Up) opens the parent; returning from a listed child restores that child
on its former page. In the list, arrow keys move the highlight, Page Up/Down move
within the current page, and Enter or double-click enters a directory or opens a
file. Tab/Shift+Tab move focus; Escape cancels without selecting a path.

**Places** provides **Home** and **Drives** on Windows, or **Home** and **Root** on
POSIX. Home uses explicit `homeDirectory`; an empty setting disables it. Drives
opens the virtual list of logical drive letters, and Up at a drive root opens the
same list. Root offers `/`. Enter/double-click navigates a listed location. Native
UNC paths can also be entered directly in Path.

**Find** matches a substring in names across the entire current directory, using
Unicode case folding for both folders and files. Press Enter to apply the query
and **Clear** to remove it. In file mode with configured suffixes, one button
shows the active policy: **File types: Supported** applies the configured suffix list;
**File types: All** bypasses it. Activate the button to switch policies without
changing the applied name query or submitting its unfinished editor draft.
New directory navigation clears the query.

**First**, **Previous** and **Next** appear only when paging is needed. A count or
row range describes the retained page, rather than a directory total; `+` in a
multi-page position means another page is available.

### Choose an existing path

The editable **Name** field in file mode accepts a filename or path. Relative
names resolve against the displayed directory. Enter or **Open** submits the
candidate for worker validation: a regular file selects it, while a directory
opens that directory. An empty Name uses the highlighted row. Highlighting a file
supplies its name, but changing the highlight does not replace a newer typed
draft. Generated names retain their associated original native path; sanitized
display text is not used to reconstruct that identity.

In directory mode, the field is **Folder** and the primary action is **Select
folder**. Folder accepts relative or absolute paths in the same way. Enter in
Folder or Select folder validates and selects the directory candidate.
Enter/double-click on a list row still navigates into that directory.
The separate **Current folder** action selects the displayed directory regardless
of the highlighted child or typed candidate. It is unavailable for the virtual
location list and while navigation is pending. All selections revalidate the
required object type on the worker.

**Cancel** and the primary **Open** or **Select folder** action form a group at the
right of the footer. Actions use individual ASCII bracket contours; the surrounding
rows keep the dialog background. The file-type/current-folder action and paging
controls have separate rows so their captions and the position remain visible
in a narrow terminal. The optional suffix policy is ASCII case-insensitive;
explicit selection itself is not restricted by that filter.

The message line sits below the action buttons. It reports loading, recoverable
errors or **No matching items**. A normal ready listing has no status message;
the file-type policy remains visible in its button.

### Adapt to the terminal

Wide panels place Places beside a list with **Name** and **Type** columns. Type
shows `Folder`, a file extension, or `File` when no extension is present. In the
compact 48-column layout, Places moves into the toolbar with the same destinations
and Type is hidden to leave room for names. Long displayed names use an ellipsis;
their native identity remains intact.

The list adapts from one to eighteen rows according to the retained entries and
available space. A short list does not reserve a tall empty area, and a single-page
listing hides the page actions while retaining its position. The panel defaults
to a maximum 116×36 cells and shrinks to the available terminal.
Explicit `DialogOptions` caps remain authoritative.

Drive discovery uses the worker-side
[GetLogicalDrives](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-getlogicaldrives)
bitmask. It does not query volume names or probe removable/network media before
the user chooses a drive. A listed drive can be unavailable: ordinary metadata
validation reports an error and keeps the chooser open. Drive changes after a
listing are observed on an explicit refresh/navigation; they do not rewrite an
earlier rendered row's identity.

For a form field, `ui::pathPicker(initial, options, onSelected)` returns a bundle:
put `.field` in the form body and `.layer` in the same top-level overlay host.
Enter or Browse opens that chooser. Only a worker-validated selection invokes
`onSelected`; cancellation preserves the draft.

## Preserving an open chooser

Call `FileDialog::checkpoint()` on the UI thread before retiring the scene, then
call `resume(checkpoint)` on a mounted, closed replacement chooser after layout.
The owning checkpoint contains values, not widgets or worker handles. It preserves
the directory, page, native selection, scroll position, applied query, unfinished
Path/Find/Name (or Folder) text and focused control. The generated Name/Folder
value and its original native path remain paired independently of a newer draft.
The replacement revalidates metadata with a
fresh request; an already accepted explicit selection can finish after resuming.
The mode, suffix policy and resource limits must match. A failed admission leaves
the checkpoint reusable; check the returned error and whether the dialog opened.

Folder history retains 16 locations and Previous retains 32 page positions.
Forward paging remains available beyond that window; First restarts traversal.
These are navigation bounds, not a limit on the directory's accessible entries.

## Bounds and filesystem changes

The common chooser uses `FileDialogBrowser::requestPage()` and
`readFileDialogPage()`. Each request scans the directory on the worker and keeps
one directories-first, native-path-ordered page. `maxEntries` and
`maxRetainedBytes` bound retained rows and the owning continuation cursor.
`maxVisitedEntries` remains the limit for the legacy finite-prefix `request()` /
`readFileDialog()` API; it does not truncate paged traversal. Following **Next**
reaches later names instead of requiring a remembered full path. A single path or
row that cannot fit the configured path/payload limits produces an explicit
failure; it is not silently skipped.

Pages rescan the directory and are not a transactional filesystem snapshot.
Adding, renaming or deleting files between requests can change subsequent pages;
restart with **First** to rescan from the beginning. No filesystem iterator is
retained across requests or captured by the UI. Directory symlinks are followed
only during ordinary metadata checks, without recursive scanning.

The existing host background executor performs metadata work. Cancellation is
cooperative between system calls: one filesystem call has no hard deadline. The
worker rechecks the selected object type, but returns a path rather than an open
handle; the object may change or disappear before the application opens it.
Display text sanitizes terminal controls and invalid encodings separately from the
owning native path. Use the returned path, not its displayed label, as identity.

Host-owned consumers can call `FileDialogBrowser::requestLocations()` to schedule
the same bounded location discovery. `readFileDialogLocations()` is the matching
worker operation. Its immutable `locations` listing has no current `directory`;
its entries are candidate native roots validated on activation. Entry, visited,
path and logical byte limits apply to these snapshots as well.
