# Purge UI redesign

## The problem

The first window is two bordered grey boxes: fake letter tiles instead of
app icons, a detail pane repeating only the package name, a large empty
centre, and a status line duplicated in two places. It works, but it reads
as a wireframe and tells the user almost nothing before they uninstall
something.

## The question the screen answers

"What is this app, how big is it, and what happens if I remove it?" —
answered by the right pane, from real data: the app's own icon, its
description, version, installed size, source, and whether other packages
require it.

## Approach chosen

Refined master–detail (chosen over an icon grid, which scans badly with
50+ apps by keyboard, and a single-pane table, which wastes the window):

- List on the left with real icons resolved from the icon theme and
  Flatpak exports, name, source, and size. Selection is a translucent
  tone step over the background plus an accent edge, so text stays
  readable on every theme (the first build's solid selection fill made
  the selected name invisible on light selections).
- Detail on the right: large icon, name, description (pacman or the
  launcher's Comment), then spec rows — version, installed size,
  package, source/installation, and "required by" flagged in the theme's
  red when something needs the package.
- No boxed panes: flat background, one hairline separator, footer status
  line with keyboard hints. Hover, selected, busy, empty and error
  states are all drawn.
- Confirmation popup shows the app's icon, what will be removed, and
  the disk space freed when known.

## Backend changes this needs

- Desktop entries also read `Comment` and the raw `Icon` name; icons are
  resolved to files under the hicolor themes and Flatpak export dirs.
- One more async query, `pacman -Qi` for the explicitly installed
  packages, parsed for version, description, size and required-by.
- Flatpak list gains version and size columns.
- All of it stays behind the existing model roles plus new ones
  (description, version, size, requiredBy, iconUrl); tests use fakes.

## Non-goals

No change to removal commands, confirmation flow, shortcuts, or the
theme/language following. No new dependencies.
