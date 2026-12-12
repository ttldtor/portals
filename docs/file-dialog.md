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
cancels the active chooser. F10 exits from the main form; close a chooser first. The owning native path is retained in
`selected`; use that path for subsequent I/O, handling any opening errors.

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

**Path** accepts a native path; Enter navigates or validates it. **Back** (Alt+Left)
restores recent navigation, page and selection. **Up** (Alt+Up) opens the parent;
returning from a listed child restores that child on its former page. Home uses
explicit `homeDirectory`; an empty setting disables it. Enter or double-click on
a list row enters a directory or opens a file. Tab/Shift+Tab move focus; Escape
cancels without selecting a path. Page Up/Down move within the current page.

**Find** filters filenames across the entire directory, using Unicode case folding;
press Enter to apply and **Clear** to remove the query. **First**, **Previous** and
**Next** change bounded sorted pages; the row count describes the current page,
not an invented directory total. **Types** switches the optional suffix policy
independently of the filename query. New directory navigation clears the query.
The dialog defaults to a maximum 116×36-cell panel and shrinks to the available
terminal. Explicit `DialogOptions` caps remain authoritative.

In directory mode, **Current folder** selects the displayed directory even when
a child is highlighted; **Select** selects that child. Both choices revalidate the
native path on the worker. Optional suffixes are ASCII case-insensitive; explicit
selection itself is not restricted by that filter.

**Drives** opens a virtual list of logical drive letters on Windows, so changing
drives does not require typing a path. Up at a drive root opens the same
list. On POSIX, **Root** offers the filesystem root `/`. Enter/double-click
navigates a listed location; in file mode, **Open** also enters it. In directory
mode, **Select** validates and selects the highlighted root. **Current folder**
is disabled for the virtual list and while navigation is pending.

Drive discovery uses the worker-side
[GetLogicalDrives](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-getlogicaldrives)
bitmask. It does not query volume names or probe removable/network media before
the user chooses a drive. A listed drive can be unavailable: ordinary metadata
validation reports an error and keeps the chooser open. Drive changes after a
listing are observed on an explicit refresh/navigation; they do not rewrite an
earlier rendered row's identity. Native UNC paths can still be entered directly.

For a form field, `ui::pathPicker(initial, options, onSelected)` returns a bundle:
put `.field` in the form body and `.layer` in the same top-level overlay host.
Enter or Browse opens that chooser. Only a worker-validated selection invokes
`onSelected`; cancellation preserves the draft.

## Preserving an open chooser

Call `FileDialog::checkpoint()` on the UI thread before retiring the scene, then
call `resume(checkpoint)` on a mounted, closed replacement chooser after layout.
The owning checkpoint contains values, not widgets or worker handles. It preserves
the directory, page, native selection, scroll position, applied query, unfinished
Path/Find text and focused control. The replacement revalidates metadata with a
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
