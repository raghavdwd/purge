# Purge

![Purge listing installed graphical applications](docs/screenshot.png)

Purge lists the graphical applications installed on your Omarchy machine and removes the one you pick. It finds apps from their desktop launchers: native Arch packages that are explicitly installed, Flatpaks, and AppImages — both launched ones and loose files in your Applications, AppImages and Downloads folders. Nothing is uninstalled until you confirm it in the window.

Arch packages are removed with `pacman -Rns` and system Flatpaks with `flatpak uninstall`, both through `pkexec` so Polkit asks for permission. User Flatpaks are removed directly. An AppImage is removed by deleting its file, and its launcher too when that launcher is your own; when the file is not yours to delete, that also goes through `pkexec`. Packages installed only as dependencies of what you remove go too; packages other apps still need stay.

Installing works in reverse: drop an `.AppImage`, `.flatpak`, `.flatpakref`, tarball or zip onto the window, or press Ctrl+I / Install…, and Purge shows what it found and where it will go before touching anything. AppImages land in `~/Applications` with a launcher, Flatpak bundles install to the user installation, and archives are checked for unsafe paths, unpacked to `~/.local/share/purge/<name>` and given a launcher from the desktop entry inside. Apps installed from archives appear as Archive apps and remove like everything else. The install itself runs in the same popup, with a progress bar and the installer's own output live; Cancel stops it and cleans up, and a failure leaves the popup open on the log.

## Shortcuts

| Key | Action |
| --- | --- |
| Type | Search the list |
| Up / Down | Move the selection |
| Return / Delete | Confirm removal of the selected app |
| Escape | Clear the search, leave the field, or dismiss a popup |
| Ctrl+R | Refresh the list |
| Ctrl+I | Install a file (or drop one on the window) |
| F1 / Ctrl+? | Show or hide the shortcuts |
| Ctrl+Q | Quit |

## Build and test

```sh
bin/build
bin/test
```

To try it in the launcher before packaging:

```sh
cmake --install build --prefix ~/.local
```

The app follows the Omarchy theme, window rounding, and language live. English and Danish catalogs ship; an untranslated string simply appears in English.
