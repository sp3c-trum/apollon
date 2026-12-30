# apollon themes

**English** · [Polski](THEMES.pl.md)

A theme is a single CSS file that overrides **tokens**: named colors and opacities from the
"tokeny" (tokens) block at the top of `client-gtk/data/style.css`. The rest of the look (layout,
sizes, fonts) stays as defined in the application stylesheet.

## The quickest way: the template

Settings (Ctrl+,) → Appearance → "Open themes folder". A `_template.css` file is waiting there: all
the tokens, described in English, with step-by-step instructions. Copy it under a name of your own,
change the colors and pick the theme from the list. The template itself is not on the list. apollon
adds it when it creates the folder and when you open the folder and the file is missing; it never
overwrites an existing one. Source: `client-gtk/data/themes/_template.css`.

## Where themes live

- Built-in (in the program's resources, `client-gtk/data/themes/`): **Dark** (`ciemny`, the
  default), **Light** (`jasny`), **OLED Black** (`oled`) and **Automatic** (`auto`), which has no
  file: Dark or Light depending on the app mode in Windows (Settings → Personalization → Colors).
  It switches live when the system mode changes (libadwaita reads it by itself: color-scheme DEFAULT
  and `AdwStyleManager:dark`). The ids of built-in themes are reserved. The contrast of built-in
  themes is checked by the theme-contrast test (thresholds in docs/DESIGN.md §2).
- Custom: `%APPDATA%\apollon\themes\*.css` (apollon creates the directory at startup;
  `data\themes` next to the program in the portable version). A theme's id
  is the file name without `.css` (`My theme.css` → `My theme`); letter case doesn't matter. A file
  with the id of a built-in theme (e.g. `Ciemny.css`) is skipped with a message in the log.
- Choosing: Settings (Ctrl+,) → Appearance. The thumbnails are drawn from the tokens in the files, so
  browsing the list doesn't change the theme; a file with an error is marked with the line number, and
  new files appear right away. "Open themes folder" shows the directory. The choice is saved as
  `[appearance] theme = <id>` in `%APPDATA%\apollon\gui.ini`; `apollon --theme <id>` and the
  `app.set-theme` action do the same. Missing theme or an error at startup → Dark. `--theme` works
  when the first instance starts; if apollon is already running, the second instance only shows the
  window (the single-instance channel doesn't carry options).

## Header

The first comment in the file:

```css
/*
 * name: My theme             name in the GUI (missing = id)
 * author: Me                 (missing = empty)
 * base: dark                 dark | light — libadwaita scheme (missing/invalid value = dark)
 * dynamic_accent: yes        yes | no — accent and glow from the cover (missing = yes)
 */
```

A UTF-8 BOM and Windows line endings are allowed; unknown keys and lines without `:` are skipped.
`dynamic_accent: no` turns off colors from the cover regardless of `[appearance] dynamic_accent` in
gui.ini (they work when both allow them). The blurred cover behind Now playing stays.

## Tokens

After the header comes `:root { … }` with the tokens to change; you only need the ones that differ
from Dark. Full list with Dark's values: `client-gtk/data/themes/ciemny.css`; the role of each token:
docs/DESIGN.md §2 (table). The main groups:

| Group | Tokens |
| --- | --- |
| backgrounds | `--window-bg`, `--sidebar-bg`, `--surface`, `--surface-bar`, `--field-bg`, `--raised`, `--control`, `--queue-panel-bg` |
| borders and shadows | `--border`, `--border-subtle`, `--shadow`, `--shadow-strong`, `--shade`, `--shade-strong`, `--scrim-cover`, `--scrim-view` |
| text | `--text`, `--text-strong`, `--text-2`, `--text-muted` |
| controls | `--play-bg`, `--play-bg-hover`, `--on-play`, `--slider-knob`, `--volume-fill`, `--fill-disabled`, `--on-cover`, `--focus-ring`, `--hover-mix`, `--toast-bg`, `--toast-fg` |
| accent | `--accent-default`, `--on-accent-default`, `--glow-2-default` |
| opacities (numbers 0–1) | `--glow-opacity`, `--glow-2-opacity`, `--glow-opacity-strong`, `--glow-2-opacity-strong`, `--mini-glow-opacity`, `--halo-opacity`, `--halo-opacity-paused`, `--backdrop-opacity`, `--heat-1-opacity`, `--heat-2-opacity`, `--heat-3-opacity` |

Set the theme's accent with `--accent-default` (and `--on-accent-default`, `--glow-2-default`), not
`--accent`: `--accent` around the playing track is overridden by colors from the cover.
`--accent-tint` is computed from the accent automatically.

Values: `#RRGGBB`, `rgb(r g b / a%)`, `color-mix(…)` or `var(--another-token)`. Opacities are numbers.
You can add your own CSS rules after the tokens (with care: the application's class names may change
between versions).

**libadwaita:** libadwaita widgets (menus, dialogs, switches, toasts) take their colors from their own
variables (`--window-bg-color`, `--popover-bg-color`, `--accent-bg-color`…), which `style.css` maps to
apollon's tokens. A theme doesn't need to know or set them. The Windows system accent is not used: the
accent of the theme or the cover always applies.

**Contrast:** apollon computes the contrast of `--text` and `--text-2` on `--window-bg` (when all three
are in the file as `#hex`) and writes a warning to the log below 4.5:1. The accent from the cover adapts
to the theme's backgrounds by itself (≥ 4.5:1 against `--window-bg` and `--surface`).

## Order

`style.css` (Dark's values) < theme < colors from the cover (only the subtrees of the playing track:
the glow, the bar, Now playing, the mini player, the playing row and card). Technically: CSS providers
with priorities APPLICATION, APPLICATION + 1 (display) and APPLICATION + 2 (subtrees) —
`client-gtk/theme.h`.

## Live editing

apollon watches the themes directory. Saving the active file reloads the theme after 300 ms of quiet
(also when the editor saves through a temporary file and a rename: one reload). An error in the file,
whether in the CSS syntax or a bad value of a known token (e.g. a missing semicolon), shows a toast with
the theme's name and the line number, and the previous valid version stays. Deleting the active file
doesn't change the look until the next restart (then: Dark).

Switching a theme is a single provider swap and a style recalculation of the whole window: in build-rel
a few hundred ms with a visible grid or table (a rare operation).

## Example

`client-gtk/data/themes/przyklad.css` — copy it to the themes directory:

```
copy client-gtk\data\themes\przyklad.css "%APPDATA%\apollon\themes\przyklad.css"
apollon --theme przyklad
```
