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

Parent, Home, the path field, and list activation navigate the chooser; Enter on a
path validates or navigates, and Enter or double-click activates an entry. Tab and
Shift+Tab move focus, Escape cancels. In directory mode, **Current folder** selects the directory being listed even when a child is highlighted; **Select** keeps selecting the highlighted child. Both choices revalidate the path on the worker. Set `homeDirectory` explicitly to enable
Home. Optional `suffixes` filter the listing case-insensitively for ASCII suffixes;
selection itself is not restricted by that filter.

**Drives** opens a virtual list of logical drive letters on Windows, so changing
drives does not require typing a path. Parent at a drive root opens the same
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

## Bounds and filesystem changes

Options limit retained entries, visited entries, native path units, and logical
retained payload bytes. The byte limit excludes allocator and container overhead.
When a limit truncates a listing, the chooser reports truncation and sorts only
the visited finite prefix, directories first. Enter a path to reach an omitted
entry. Directory symlinks are followed during metadata checks.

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
