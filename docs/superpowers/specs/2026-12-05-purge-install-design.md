# Purge install: AppImage, Flatpak bundles, archives

## Intent

Purge removes applications but cannot add them, so every downloaded
`*.AppImage`, `*.flatpak`, `*.tar.gz` or `*.zip` is installed by hand:
moving files, extracting archives, writing launchers. The downloads land
in `~/Downloads` wherever the browser puts them. Purge already knows how
to list what is installed; installing into the same list closes the loop.

The screen's question gains a second half: "Get this file onto my machine
in the place apps live, with a launcher, and show me it landed."

## Approaches considered

- **A — Drop & install, with a confirm step (chosen).** Drag a file onto
  the window or use Install (portal picker). Purge inspects the file,
  shows what it is and where it will go, installs in the background, and
  refreshes the list. AppImages and archives get generated launchers.
- **B — Files only.** Same installers, no generated launchers. Smaller,
  but installed apps would not appear in the app launcher.
- **C — Full integration.** A plus AppImage icon/name extraction via
  `--appimage-extract`, tar layout heuristics, replace detection, and a
  Flatpak scope choice. Deferred; A keeps the door open.

## Decisions

- **Formats:** `.AppImage`, `.flatpak`, and archives: `.tar`, `.tar.gz`,
  `.tgz`, `.tar.xz`, `.tar.bz2`, `.zip`. Suffix match is case-insensitive.
- **Flatpak scope:** user installation (`flatpak install --user -y`), no
  password prompt. System scope is pkexec'd later if asked for.
- **Entry points:** drag-and-drop onto the window (one file) and an
  Install button using the portal file chooser (Omacut's
  `portalfilepicker` copied behind its abstract `FilePicker`, as the
  Omarchy skill requires; tests inject a fake).
- **Confirm before touching disk.** The dialog shows the derived name,
  format, size, and destination. Escape/Cancel install nothing.

## How each format installs

### AppImage

Copied to `~/Applications/<filename>` and made executable. A launcher is
generated in `~/.local/share/applications/<slug>.desktop` (humanized
name, `Exec` the copied file, generic executable icon, `Utility`
category). If the destination file already exists it is replaced, and
the confirm sheet says so. No `--appimage-extract` in this round: the
real name/icon inside the AppImage are approach C.

### Flatpak bundle

`flatpak install --user -y <path>` as an async process. The display name
comes from the bundle after install; the confirm sheet shows the
filename. Failure output lands in the window's error line.

### Archive (tar family and zip)

1. List first (`tar -tf` / `unzip -Z1`, async). Reject the archive when
   any entry is absolute, escapes with `..`, or is a link to an absolute
   or `..` target. Nothing is extracted from a rejected archive.
2. Extract to `~/.local/share/purge/<slug>/` with `tar -xf` / `unzip -q`.
3. Find the app: the shallowest `.desktop` entry wins — name, icon and
   executable are read from it and `Exec` is rewritten to the extracted
   path when it is relative. With no `.desktop`, a single executable
   file at the top level becomes a minimal launcher. With neither, the
   files are installed but no launcher is written, and the status line
   says so plainly.
4. On extraction failure the partial directory is removed.

### Showing up afterwards (removal symmetry)

A desktop entry whose executable lives under `~/.local/share/purge/`
is a fourth source, **Archive** (value 3), like AppImage: removable by
deleting its directory and launcher (both the user's). Its confirm text
uses the "deletes from this computer" wording. Size is left blank in
this round; computing directory sizes async is a follow-up.

## Backend shape

- `Backend::prepareInstall(path)` classifies the file and fills a
  `pendingInstall` (path, type, name, size, slug, archive target
  executable/launcher facts) with NOTIFY, so QML opens the confirm
  dialog from the property, not from a getter. Archive listing is an
  async process folded into the existing scan accounting.
- `Backend::install()` runs the chosen recipe as async processes behind
  the existing `QEventLoopLocker`; success announces `Installed %1` and
  refreshes the list.
- `FilePicker` injected into Backend; `main.cpp` passes the portal
  implementation. Tests pass a fake returning a fixture path.
- `Application` gains source 3 for archive-installed apps; removal
  branches beside the AppImage one.

### Addendum: `.flatpakref`

A `.flatpakref` file rides the Flatpak path: prepare reads its `Name=`
for the confirm sheet, and install runs
`flatpak install --user -y --from <file>`, letting Flatpak resolve the
branch and origin remote itself. If the origin remote is not configured,
Flatpak's own error is what the window shows.

### Progress popup

The confirm popup stays open while installing: a progress bar (file
size copied for AppImages, extracted bytes against the tar listing
total for archives, parsed percentages for Flatpak, indeterminate
otherwise), the installer's live output, and Cancel, which kills the
process and runs the same cleanup as a failure. Success and cancel
close the popup; failure leaves it open on the log.

## Non-goals

No URLs or remote repositories (local files only). No system Flatpaks.
No AppImage icon extraction. No running anything from the archive as
root — user directories only. No multi-file installs.

## Tests

Fakes for `tar`, `unzip` and `flatpak` record argv and simulate installs
with marker files, following the existing fake-pacman pattern:

- prepare classifies each format and derives names/slugs; unknown
  suffixes are refused before any dialog.
- archive listings with `../` or absolute entries are refused and
  nothing is extracted.
- AppImage install copies, chmods, and writes the launcher; Flatpak
  install runs `flatpak install --user -y <path>`.
- archive install extracts and builds a launcher from an internal
  `.desktop`; a bare single binary gets a minimal launcher.
- the window test drives Install → confirm → installed status with the
  fake picker. Drag-and-drop shares the same backend path and is not
  driven synthetically.

## Builder's calls left open

Selecting the newly installed app after refresh (nice if cheap), exact
slug rules for archive directories, and how much of a failed tool's
stderr to show. Everything user-visible beyond that is decided above.
