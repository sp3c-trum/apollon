# apollon — interface design (direction A+C 1)

**English** · [Polski](DESIGN.pl.md)

This document describes in words what the mockups in `docs/mockups/` show. When a mockup and this
document differ, **this document decides**: the mockups are illustrations (the covers are placeholders, the
icons are examples).

The direction: a dark, "studio" layout with a sidebar (like Spotify) and a gentle **glow in the colors of
the cover** of the playing track. The dark theme is the default and the most important; besides it there are
Light, OLED Black and Automatic (following the Windows mode).

The interface names below are the English ones; the mockups and the source strings are in Polish.

## 0. Overriding rules

1. **There are no colors, font sizes, spacings or radii in C code.** Widgets get CSS classes, and the values
   live only in `client-gtk/data/style.css`. Without this the themes from M7 won't work.
2. Colors are named (section 2) and used only by name.
3. The accent (`accent`) and the second glow color (`glow_2`) are **dynamic**: since M7 they are computed from
   the cover of the playing track (theme defaults: `#F5A524`, `#6D3FD1`). They go only through names, so
   replacing them means a few values in one place.
4. Click targets are at least 44×44 px. Every icon-only button has a tooltip and an accessibility label.
5. Numbers that change (times, counters) have tabular figures (`font-feature-settings: "tnum"`), so that they
   don't jump.

## 1. Mockups

| File in `docs/mockups/` | Artboard on the canvas | When to use |
| --- | --- | --- |
| `albumy.png` | A+C 1 — the CHOSEN direction | album grid, sidebar, playback bar (M4.2, M4.3, M4.5) |
| `album.png` | Album view | M4.4 |
| `utwory.png` | Tracks (table) | M4.4 |
| `wykonawcy.png` | Artists | M4.4 |
| `teraz.png` | Now playing | M4.6 |
| `start.png` | Empty library and scan | M4.3 (empty state) |
| `mini.png` | Mini player | M5 |
| `system.png` | Design system | always, together with this file |

## 2. Colors

CSS variables in the "tokeny" (tokens) block at the top of `style.css`, the only place for color literals (the
gtk-css test checks this). In CSS the name has `-` instead of `_` (`--window-bg`). A theme (M7.1,
docs/THEMES.md) overrides the same names; the accent and `glow_2` from the cover are overridden at run time by a
small `GtkCssProvider` attached to the subtrees of the playing track. Every token has one role: the same value
in two roles means two tokens (the light theme must be able to separate them). Values for the three built-in
themes (M7.5).

| Name | Dark | Light | OLED Black | Role |
| --- | --- | --- | --- | --- |
| `window_bg` | `#0E0F11` | `#F6F6F8` | `#000000` | background of the window and views; the gap in the focus ring |
| `sidebar_bg` | `#0B0C0E` 80% | `#EDEDF0` 85% | `#000000` | sidebar (the glow shows through slightly) |
| `surface` | `#141518` | `#FFFFFF` | `#0B0B0C` | cards, panels, dialogs |
| `surface_bar` | `#141518` 90% | `#FFFFFF` 90% | `#000000` 92% | playback bar |
| `field_bg` | `#17191C` | `#EEEFF2` | `#101113` | text fields, pill groups, row hover, thumbnail background |
| `raised` | `#1E2024` | `#E6E7EB` | `#16171A` | active sidebar item, secondary buttons, selected row, menus |
| `control` | `#2A2C31` | `#D5D7DC` | `#222428` | slider track, active pill, badge border |
| `queue_panel_bg` | `#141518` 60% | `#FFFFFF` 60% | `#000000` 60% | queue panel in Now playing |
| `border` | `#1D1F23` | `#DCDDE1` | `#16171A` | divider lines, panel edges |
| `border_subtle` | white 7% | black 8% | white 7% | window frame, inner outlines of cards |
| `shadow` | black 45% | black 12% | black 60% | shadows of covers and knobs |
| `shadow_strong` | black 55% | black 18% | black 70% | shadow of the large cover in Now playing |
| `shade`, `shade_strong` | `#000006` 25% / 36% | `#000006` 7% / 12% | black 40% / 55% | shadows of libadwaita widgets (popovers, cards) |
| `scrim_cover` | `#0E0F11` 35% | `#0E0F11` 35% | black 40% | darkening of a cover on hover (always dark) |
| `scrim_view` | `#0E0F11` 35% | `#F6F6F8` 55% | black 45% | background of Now playing over the glow and the blurred cover |
| `text` | `#ECECEF` | `#1A1B1F` | `#ECECEF` | main text |
| `text_strong` | `#FFFFFF` | `#000000` | `#FFFFFF` | emphasized text (titles, active items) |
| `text_2` | `#B4B6BD` | `#45484F` | `#B4B6BD` | secondary text, inactive sidebar items |
| `text_muted` | `#8B8E96` | `#686B74` | `#8B8E96` | captions, times, section headings, track numbers |
| `play_bg` / `play_bg_hover` | `#FFFFFF` / `#ECECEF` | `#1A1B1F` / `#33353B` | `#FFFFFF` / `#ECECEF` | background of the round Play button / on hover |
| `on_play` | `#0E0F11` | `#FFFFFF` | `#000000` | icon on the Play button |
| `slider_knob` | `#FFFFFF` | `#FFFFFF` | `#FFFFFF` | slider knob |
| `volume_fill` | `#ECECEF` | `#1A1B1F` | `#ECECEF` | fill of the volume slider and its outline |
| `fill_disabled` | `#8B8E96` | `#9A9DA5` | `#8B8E96` | fill of a disabled progress slider |
| `on_cover` | `#FFFFFF` | `#FFFFFF` | `#FFFFFF` | icon on a darkened cover (play on a thumbnail) |
| `focus_ring` | `#FFFFFF` | `#1A1B1F` | `#FFFFFF` | keyboard focus ring |
| `hover_mix` | `#FFFFFF` | `#000000` | `#FFFFFF` | color mixed into the accent on hover (10–12%) |
| `toast_bg` / `toast_fg` | `#505053` / `#FFFFFF` | `#2A2C31` / `#FFFFFF` | `#2A2C31` / `#FFFFFF` | in-window notification (toast) |
| `accent` (`accent_default`) | `#F5A524` | `#954B00` | `#F5A524` | main button, progress fill, playing track, icon of the active view, field focus; from the cover at run time |
| `on_accent` (`on_accent_default`) | `#0E0F11` | `#FFFFFF` | `#000000` | text and icons on the accent |
| `glow_2` (`glow_2_default`) | `#6D3FD1` | `#6D3FD1` | `#6D3FD1` | second glow color; from the cover at run time |
| `accent_tint` | accent 10% (computed) | as left | as left | background of the playing row and queue item |
| `glow_opacity`, `glow_2_opacity` | 0.22 / 0.2 | 0.12 / 0.1 | 0.14 / 0.12 | opacity of the glow spots |
| `glow_opacity_strong`, `glow_2_opacity_strong` | 0.34 / 0.3 | 0.18 / 0.16 | 0.2 / 0.18 | glow in Now playing |
| `mini_glow_opacity` | 0.3 | 0.15 | 0.18 | glow of the mini player |
| `halo_opacity`, `halo_opacity_paused` | 1 / 0.5 | 0.7 / 0.35 | 0.8 / 0.4 | halo of the playing card / when paused |
| `backdrop_opacity` | 0.6 | 0.45 | 0.4 | blurred cover in Now playing |
| `heat_1_opacity`, `heat_2_opacity`, `heat_3_opacity` | 0.22 / 0.45 / 0.7 | 0.2 / 0.42 / 0.68 | 0.24 / 0.46 / 0.7 | opacity of the accent in the habit map, levels 1–3 |

A percentage = the opacity of the color. Files: `client-gtk/data/themes/{ciemny,jasny,oled}.css` (Dark = the
values from `style.css`). The Automatic theme has no values of its own: it takes Dark or Light depending on the
app mode in Windows.

libadwaita widgets (menus, dialogs, switches, cards) take colors from their own variables
(`--window-bg-color`, `--popover-bg-color`, `--accent-bg-color`…), which `style.css` maps to the tokens above; a
theme doesn't know them. State colors (`destructive`, `success`, `warning`, `error`) stay as in Adwaita.

Contrast is guarded by the theme-contrast test (values read from the theme files): `text` and `text_2` ≥ 4.5:1,
`text_muted` ≥ 3:1 on `window_bg`, `surface`, `raised`, `field_bg`, `sidebar_bg` and `surface_bar` composited on
`window_bg`; `accent_default` ≥ 4.5:1 on the backgrounds, `raised` and `accent_tint`; `on_accent` and `on_play`
≥ 4.5:1; `focus_ring` ≥ 3:1. The accent from the cover (M7) must have a contrast of at least 4.5:1 with
`window_bg` and `surface` (text in the accent color) and with `on_accent` (text on an accent button).

The accent from the cover (M7, `client-gtk/cover_colors.c`): the 256 px thumbnail, a sample of pixels in OKLab
without near-white, near-black and near-grey ones; k-means into 6 colors. `accent` = a color with a large share
and high saturation, `glow_2` = a second color whose hue differs by at least 60° (a single-color cover: the
accent's hue shifted by 60°). The accent's lightness changes in OKLab (the hue stays) only as much as needed for
4.5:1 with the theme's backgrounds and with `accent_tint` on each of them (the title of the playing row stands on
the tint, computed for mixing both in sRGB and in linear light): in the dark theme it gets lighter, in the light
one darker. `on_accent` = black or white, whichever gives the higher contrast. A grey or black-and-white cover and
a missing cover → the theme defaults. Pause and stop keep the colors of the last track. To turn it off:
`[appearance] dynamic_accent=false` in gui.ini (Settings → Appearance → "Colors from the cover").

The accent from the cover covers only what concerns the playing track: the glow, the playback bar, Now playing,
the mini player, the playing row and the halo of the playing card. The sidebar (active view), focus rings, fields
and the rest of the window stay in the theme's accent: changing the record doesn't repaint the whole window (or
recalculate its styles).

## 3. Typography

Typeface: **Inter** (OFL license), expected as a system font: the installer installs it for the current user (M10,
files in `third_party/inter`). The application doesn't register fonts: adding a font to Pango at run time costs
~2 s per file on Windows, and Pango doesn't see `FR_PRIVATE` registration. Fallback: Segoe UI Variable (in
DirectWrite "Segoe UI Variable Text"), then `Segoe UI` and the system default. The figures of Inter and Segoe UI
Variable are proportional, so numbers that change (times, track numbers, numeric columns) have
`font-feature-settings: "tnum"`.

| CSS class | Size / weight / letter spacing | Where |
| --- | --- | --- |
| `.display` | 52 / 700 / −0.035em, line height 1.0 | title in Now playing |
| `.title-album` | 40 / 700 / −0.03em | title in the album view |
| `.title-view` | 32 / 700 / −0.02em | "Albums", "Tracks", "Artists" |
| `.heading` | 22–24 / 700 / −0.02em | section headings, "Your library is empty" (28) |
| `.body` | 15 / 400, line height 1.5 | descriptive text |
| `.item-title` | 14 / 600 | titles on cards, title on the bar |
| `.secondary` | 13 / 400, color `text_2` or `text_muted` | artist, statistics |
| `.caption` | 12 / 400, `text_muted`, tabular figures | times, dates |
| `.label-caps` | 11 / 600 / +0.08em, UPPER CASE, `text_muted` | "YOUR PLAYLISTS", "DISC 1", "UP NEXT" |

## 4. Spacing, radii, dimensions

- A 4 px grid. Values used: 4, 8, 12, 16, 20, 24, 32, 40.
- View content: 32 px top/bottom, 40 px left/right. Space between blocks: 24 px.
- Album and artist grids: columns min. 150 px, gaps 28 px vertical × 24 px horizontal.
- Sidebar: 240 px (220–240). Playback bar: min. 84 px high.
- The cover in the album and playlist header has a fixed size, independent of the space and the length of the
  list: 200 px, 160 px in a window up to 900 px, 128 px up to 640 px (the window classes `.width-medium` and
  `.width-narrow`). Also fixed: Now playing 400 px (320 with lyrics, 280 when narrow), "Top result" 96 px, bar
  56 px, mini 108 px. Only cards in grids scale, together with the column.
- Radii: 6 (thumbnails in the table), 8 (rows, thumbnail on the bar), 10 (cards, covers in the grid, sidebar
  items, fields), 12 (pill groups, cover in the album view), 14 (panels), 18 (large cover in Now playing), 999
  (pills and round buttons).

## 5. Main window layout

```
┌───────────┬──────────────────────────────────────────────┐
│ sidebar   │ view (GtkStack / AdwNavigationView)          │
│           │   glow in the top right corner (under the    │
│ 240 px    │   content)                                   │
├───────────┴──────────────────────────────────────────────┤
│ playback bar (full width of the window)                  │
└──────────────────────────────────────────────────────────┘
```

- Sidebar, from the top: the "apollon" mark (22/700), the search field, six views (Home, Albums, Artists, Tracks,
  Playlists, Stats), the "YOUR PLAYLISTS" section, at the bottom the library status
  ("C:/Muzyka · 3,104 tracks · scanned today") and to its right the "Settings" icon button (Ctrl+,), always in the
  same place, also when nothing is playing and without a connection to the daemon. A small background scan
  (copying an album) shows only here: the last line changes to "Updating library…" for at least 1.2 s, without a
  scan card and without changing the height of the footer.
- Playback bar in three zones: left (a 56 px cover with a glow in the accent color, title, "artist · album",
  click → album view), center (shuffle, previous, play/pause, next, repeat; below them the time, the slider and
  the total time), right (volume, the buttons "Mini player", "Track lyrics" and the queue). The bar doesn't show
  the file format.
- Queue panel (M6.5) on the right, 340 px, toggled with the queue button on the bar and Ctrl+Q (quitting the
  application: Ctrl+Shift+Q); state in gui.ini. Described in §7.
- Breakpoints (`AdwBreakpoint`): below 1180 px the queue panel is an overlay over the content (240 + 340 +
  content ≥ 600 px); below 900 px the sidebar hides (a button in the header slides it out); below 640 px the bar
  hides shuffle/repeat, "Track lyrics" and the volume slider.

### Sleep timer (no mockup, M12.4)

```
 Now playing:  … ♡ [☾ 28 min] 🔊 ───●──

 ┌ Sleep timer ─────────────────────────┐
 │ The music will stop in 28 minutes    │  ← only when set
 │ (15) (30) (45) (60) (90) min         │
 │ Custom time   [ 25  −  + ]  (Set)    │  5–180 min
 │ After this track                   ✓ │
 │ After this album                     │
 │ At the end of the queue              │
 │ (          Cancel timer           )  │  ← only when set
 └──────────────────────────────────────┘
```

The button (`ApollonSleepButton`) is only in Now playing, after the heart, in the size of the volume icon;
Settings → Playback → "Button in Now playing" hides it (visible by default; gui.ini `[sleep] button`). Without a
timer it is an ordinary moon icon. When set: the icon is in the accent color, and with minutes there is a number
next to it, full minutes rounded up ("28 min"), in the last minute seconds ("45 s"). For a track, album and queue
there is no number; the tooltip tells the target. The check mark in the popover comes from the daemon, and choosing
closes the popover. When nothing is playing, the options are disabled with the text "Start some music first".
Ctrl+T opens the popover in both windows: at the button, or when there is none, above the playback bar or in the
middle of the mini player. The menu of the playing track has "Stop after the current track" or "Don't stop after
the current track".

Settings → Playback → "Quit apollon after the timer" (off by default; gui.ini `[sleep] quit`). Without it, when no
window has focus, a notification "The sleep timer stopped the music" (the same conditions and channel as for a
track change, without a cover).

## 6. Components → GTK widgets

| Component | Widget | Class | States |
| --- | --- | --- | --- |
| Sidebar item | `GtkListBoxRow` / a button in a `GtkListBox` | `.sidebar-item` | normal: `text_2`; hover: background `field_bg`, text `text`; active: background `raised`, text `text_strong` 600, icon in the accent color |
| Main button | `GtkButton` | `.pill .primary` | accent background, text `on_accent` 600; hover: ~10% lighter; pressed: scale 0.97 for 80 ms; disabled: 40% opacity |
| Secondary button | `GtkButton` | `.pill .secondary` | background `raised` |
| Icon button | `GtkButton` with an icon | `.icon-button` | 44 px, round; background `raised` or transparent |
| Play/pause | `GtkButton` | `.play-button` | white circle 44 px (68 px in Now playing), icon `window_bg` |
| Toggle (shuffle, repeat) | `GtkToggleButton` | `.toggle-icon` | off: `text_muted`; on: accent; "one track" has an icon with a 1. The state shows only what the daemon has confirmed; the tooltip and the name for screen readers carry the state ("Repeat: all"), the tooltip also the shortcut (Ctrl+S, Ctrl+R) |
| Heart (Liked songs) | `ApollonHeartButton` (`GtkButton`) | `.heart`, in a row `.row-heart`, liked `.liked` | empty: outline in `text_muted`, hover `text`; liked: filled in the accent color. Described below |
| Sort pills | `GtkToggleButton` in a group (`.linked`) | `.segmented` | the group on `field_bg`, active: `control` + 600 |
| Album card | `GtkGridView` item | `.album-card` | hover: darkening `scrim_cover` + a round 44 px Play button in the accent color in the bottom right corner (150 ms); playing now: a "halo from the record", two soft lights in `accent` and `glow_2` slowly (8 s) circling behind the cover on opposite sides, as if the edge of a spinning record shone through from under the cover; when paused they stand still and dim (no badge with text); no cover: background `field_bg` + a note icon |
| Track row | `GtkColumnView` / `GtkListView` row | `.track-row` | hover: background `field_bg`, number → play icon; playing now: background `accent_tint`, title and artist in the accent color 600, three animated bars in place of the number (stopped when paused); selected: background `raised` + an inner 1 px `control` frame |
| Position/volume slider | `GtkScale` | `.progress`, `.volume` | at rest: a 4 px track without a knob; hover/dragging: a 6 px track + a white 14 px knob with a shadow |
| Format badge | `GtkLabel` | `.format-badge` | 1 px `control` border, radius 6, 11/600, e.g. "FLAC 24/96", "MP3 320" |
| Search field | `GtkSearchEntry` | `.search` | background `field_bg`; focus: a 2 px ring in the accent color |
| Section heading | `GtkLabel` | `.label-caps` | see typography |
| Scan progress bar | `GtkProgressBar` | `.scan-progress` | 6 px `control` track, accent fill |
| Playlist mosaic | `ApollonPlaylistCover` (node `playlistcover`) | `.playlist-hero-cover`, `.playlist-card-cover`, `.sidebar-playlist-cover` | covers of the first distinct albums that have one, in playlist order: ≥ 4 → 2×2 from the first four, 1–3 → the cover of the first, 0 → background `field_bg` + a list icon in `text_muted`; a playlist's custom cover replaces the mosaic everywhere; drawn from the 256/512 thumbnails, without files on disk |
| Playlist row | `GtkListView` row | `.playlist-row` | like a track row; unavailable (the file isn't in the library): text `text_muted`, thumbnail 50%, no play, tooltip "File missing"; the insertion line while dragging: 2 px in the accent color at the top (`.drop-before`) or bottom (`.drop-after`) of the row |

| "Jump back in" tile | `ApollonHomeTile` (`GtkButton`) in `ApollonCardRow` | `.home-tile` | 64 px high, background `surface`, radius 12; on the left the cover (album, mosaic or the Liked songs gradient) over the full height, the name 14/600 on one line; hover: background `raised` and a 36 px Play button in `accent` (`.home-tile-play`, also on focus); an empty playlist has no Play |

Keyboard focus on buttons: a 2 px `focus_ring` ring with a 2 px gap (a double shadow as in the design system
sheet). Focus must not disappear because of custom CSS. Cards, list rows, name fields, slider knobs and theme tiles
have the same ring; the exception is text fields (a ring in the accent color). The cover on the bar has its ring as
an `outline`, because its glow would cover a shadow.

Tab stops once at every list and grid (at an item), and the arrow keys move inside it; merely tabbing into the
sidebar doesn't change the view. The `focus` test tabs through the main screens in three themes and looks for the
ring in the pixels.

### Heart (M12.1)
One button everywhere. In rows (album, Tracks, playlist, queue, results) it stands before "…" and appears like "…":
on row hover and on a selected row, and always when liked. It takes up its space permanently, so nothing moves; it
doesn't take focus (the keyboard has the menu and Ctrl+L). On the bar it stands after the title, in the mini player
next to the title, and in Now playing before the volume and in the same size as its icon; there it takes focus;
without a track or a connection it is disabled. It changes right after a click, and a daemon error reverts it (a
toast with the text of the error). A click and Ctrl+L show no toast; the menu and dropping do. For a screen reader it
is a toggle: the "pressed" state and the name "Add to Liked songs" / "Remove from Liked songs", the same in the
tooltip.

### Bar chart (M11.2)
`ApollonBarChart` (node `barchart`): one series in the theme's accent, without a legend or animation. A bar is at most
24 px wide, with a 4 px rounded top and a gap ≥ 2 px (with 365 bars it gives way to ⅓ of a column). At most four 1 px
`border` grid lines with a round step, 12 px `text-muted` labels in fixed-width figures; labels that would overlap
disappear. Hovering highlights the whole column (`raised`) and shows a tooltip "Tue, December 23 · 2 hr 14 min".
Keyboard: Tab to the chart, ←/→, Home/End; the description of a bar replaces the text under the title and is the
accessibility description. The look is in the pattern nodes `.chart-bar`, `.chart-column`, `.chart-line`,
`.chart-axis`, `.chart-tick`.

### Habit map (M11.3)
`ApollonHeatmap` (node `heatmap`): a 7 × 24 grid, cells 20 px high, radius 4, gap 2 px, no animation. A single hue,
the theme's accent: level 0 (silence) is `raised`, 1–3 the accent with the opacity `heat_1…3_opacity`, 4 the full
accent; the level is a quarter of the strongest cell of the period. Labels 12 px `text-muted`: days on the left, every
third hour below the grid; under it the legend "less ▢▢▢▢▢ more". Hovering or the keyboard (arrows, Home/End) outlines
a cell with a 2 px `text-strong` frame; tooltip "Wednesday, 21:00–22:00 · 6 hr this year". The description of the
selected cell, or without one the conclusion from the whole, is the caption and the accessibility description. The look
is in the nodes `.heat-cell.heat-0…4`, `.heat-mark`, `.chart-axis`, `.chart-tick`; the drawing is shared with the chart
(`chart_style`).

### Context menu (M6.4)
One track menu in all lists (album view, Tracks, playlist page, the queue in Now playing) and one album menu (grid card,
"…" in the album header). It is opened by a right-click, Shift+F10, the Menu key (on the focused row) and the "…" button
(`.row-more`, 16 px icon, `view-more-symbolic`) in the last column of the row, which is invisible and appears on row
hover, on a selected row and when hovering over the button itself; it doesn't take focus (the keyboard has Shift+F10).
Items, in sections separated by a line:
1. Play next · Add to queue · Add to playlist ▸ · Add to Liked songs (or "Remove from Liked songs" when the whole target
   is liked: the selection or the album)
2. Go to album (when there is one album; not on that album's page) · Go to artist (when there is one artist) · Show in
   folder (one track or an album)
3. Remove from this playlist (only on a playlist)

The "Add to playlist" submenu: at most the 10 most recently changed playlists, then "New playlist…" and, when there are
more playlists, "All playlists…" (a dialog with a search field and a list, `.playlist-picker`). The menu acts on the
selection if the clicked row is selected, otherwise on that row alone (a right-click selects it). Ctrl+click,
Shift+click and Ctrl+A select many; double-click and Enter play as before. Duplicates when adding to a playlist: the
dialog "Add anyway?" (Add / Skip duplicates; closing = skip). After every command a toast with a count ("Added 3 tracks
to “Evening”").

## 7. Screens

### Home (no mockup, M12.3)

```
 Good evening
 ┌────┬──────────────┐ ┌────┬──────────────┐ ┌────┬──────────────┐ ┌────┬──────────────┐
 │ ♥  │ Liked songs  │ │cov.│ Album A    ▶ │ │mos.│ For summer   │ │cov.│ Album B      │
 └────┴──────────────┘ └────┴──────────────┘ └────┴──────────────┘ └────┴──────────────┘
 ┌────┬──────────────┐ ┌────┬──────────────┐ ┌────┬──────────────┐ ┌────┬──────────────┐
 │cov.│ Album C      │ │cov.│ Album D      │ │mos.│ For work     │ │cov.│ Album E      │
 └────┴──────────────┘ └────┴──────────────┘ └────┴──────────────┘ └────┴──────────────┘

 Recently added                                a row of album cards (as in the grid)

 Your week                                                             See stats
 [ LISTENING TIME ]  [ (round) ARTIST OF THE WEEK ]  [ (cover) ALBUM OF THE WEEK ]

 Not played in a while                         a row of cards, caption with the month last played

 Recently liked                                                         Show all
 thumbnail  title / artist                      time  ♥  …       5 rows
```

The first view in the sidebar (`go-home-symbolic`) and the default after startup; "Start view: Last opened" in Settings →
Appearance goes back to the view from last time (`[view] start=last` in gui.ini). It is assembled from existing parts:
cards and rows as in Results, tiles and captions as in Stats, track rows as in Results. The theme's accent, not the
cover's. An empty section disappears together with its heading. Definitions of the sections: DATABASE.md "Home page".

- **Greeting** (`.title-view`): in English "Good morning", "Good afternoon" or "Good evening"; in Polish two: "Dzień
  dobry" 5:00–17:59, "Dobry wieczór" 18:00–4:59.
- **"Jump back in"** (no heading, right below the greeting): Liked songs always first, then albums and playlists
  together, starting with the most recently used. At most 8 tiles in 4 columns; with 3 and 2 columns 6. A click opens,
  Play on hover plays.
- **Recently added**, **Not played in a while**: as many cards as fit in one row.
- **Your week**: from Monday, like the week in Stats, where the link leads. In narrow content the tiles stand one below
  another.
- **Recently liked**: five rows with a heart and "…".
- An album and an artist open on the Home stack ("back" returns), a playlist and Liked songs in the Playlists view. The
  menu and dragging of albums as in the grid; playlists, as everywhere, without a menu.
- **No jumping:** the page refreshes after a scan, a change of liked songs or playlists and after the end of a track (at
  most once every 30 s). As long as the pointer or keyboard focus is in a section, its order waits; the numbers of the
  week change at once.
- When first shown, the two bottom sections arrive one frame after the top ones.
- Empty library: the "Empty library and scan" screen instead of the page. Before the library is read, the content is
  empty (no loading screen).

### Albums (`albumy.png`)
Header: "Albums" (`.title-view`) and below it "248 albums · 3,104 tracks · 214 hours of music" (`.secondary`,
`text_muted`). On the right the sort group: Artist, Title, Year, Recently added. A grid of cards: a 1:1 cover, below it
the title (`.item-title`, one line with an ellipsis) and "artist · year". The playing album has the "halo from the
record" around its cover (§6).

### Album view (`album.png`)
The button "‹ Albums" (back). Header: a 200 px cover (smaller when narrow, §4; radius 12, shadow + a faint glow in the
accent color), next to it the label "ALBUM" in the accent color, the title (`.title-album`), the line "Artist (link) ·
year · N tracks on K discs · time", the buttons Play (main), Shuffle (secondary), "…" (icon) and the format badge. The
list: the header "# / Title / Time", with the headings "DISC 1", "DISC 2" for multi-disc albums. The track artist is
shown after the title only when it differs from the album artist (e.g. "feat. Wilga" in `text_muted`).

### Tracks (`utwory.png`)
Table: 36 px thumbnail, Title, Artist, Album, Year, Time, Added. The active sort column has its header in `text` 600
and an arrow. Rows 48 px. The filter field on the right above the table. Row states as in section 6.

### Playlists (no mockup, M6.3)
Sidebar: the "YOUR PLAYLISTS" section with a "+" button (28 px icon, round, `text_muted`, hover `field_bg`), which
creates "New playlist N" and opens it with the name being edited, and next to it an identical "Import playlist…" (the
file open icon, M6.7). A 40 px playlist row: a 28 px mosaic (radius 6), the name; the row of the open playlist like an
active sidebar item (`raised`, `text_strong` 600). The "Playlists" view (root): "Playlists" (`.title-view`),
"N playlists", "New playlist" (secondary) and a grid of cards like albums (1:1 mosaic, radius 10, name, "N tracks");
without playlists, an empty state like `start.png`.

The playlist page is like the album view: "‹ Playlists", a 200 px mosaic (smaller when narrow, §4; radius 12, shadow and
glow like an album cover), "PLAYLIST" in the accent color, the name (`.title-album`, click = rename in place, Enter
confirms, Esc reverts), the description (`.body`, `text_2`, only when there is one), "N tracks (K unavailable) · time",
Play / Shuffle / "…" (Rename, Change cover…, Remove custom cover, enabled when the playlist has one, Delete playlist with
a confirmation, Export…). The list: "# / thumbnail / Title / Artist / Album / Added / Time", rows 44 px. The order is
changed by dragging (all selected rows, if the grabbed row is selected) and Alt+↑/↓; Delete removes the selected ones.

The cover on the page is a button: a click opens a chooser for a JPEG or PNG image. Hover and keyboard focus darken it
(`scrim_cover`) and show at the bottom a "Change cover" pill with a pencil (`play_bg` / `on_play`), opacity 150 ms. A
non-square image is cropped to the center.

M3U import and export (M6.7):
- Import: the button in the sidebar (a file chooser, several files at once) or an .m3u/.m3u8 file dropped on the window
  (the same target as a folder for the library). A playlist is created with the name from `#PLAYLIST` or the file and
  opens; the toast "Imported 48 of 50 tracks (2 not found)", with web addresses added as skipped.
- An item whose file isn't in the library but is on disk: the title from the file name, "Outside the library" in the
  Album column, a tooltip with the path, plays normally (class `.outside` on the row). Without the file: unavailable as
  before.
- Export ("…" → Export…): a dialog with a "Relative paths" switch (the last choice stays until the end of the session),
  then a save dialog with the playlist's name (characters forbidden in Windows → `_`, `.m3u8`); the toast "Saved N tracks
  to “…”".

Dragging onto the sidebar (M6.4): tracks (rows of an album, Tracks, a playlist: the whole selection when the grabbed row
is selected) and an album card can be dropped on a playlist row in the sidebar. The row under the cursor: background
`accent_tint` and an inner 1 px frame in the accent color (`.drop-target`); the dragged row has 50% opacity
(`.dragging`). Dropping does the same as "Add to playlist" (duplicates, toast). Dragging stays inside apollon (its own
data type: text fields don't accept it).

### Liked songs (no mockup, M12.1)
A permanent playlist: the first item in "YOUR PLAYLISTS" and the first card in the grid, also when there is no other
playlist (the hint about creating playlists then stands under the card). The cover in every size is a 135° gradient
`accent` → `glow_2` with a filled heart in `on_accent` (≥ 3:1 in every theme), drawn from CSS, without files.
The page is like a playlist page, with these differences:
- no renaming, cover change, deletion or reordering; "…" has only "Export…";
- a "Liked" column instead of "Added"; the column headers sort, a second click reverses, the active one has an arrow.
  Every opening starts from the most recently liked. Play and double-click play in the visible order;
- Delete undoes a like; tracks and an album dropped on the page or on the sidebar row become liked (`.drop-target`);
- empty: "You haven't liked any songs yet" and a hint about the heart and Ctrl+L.

### Artists (`wykonawcy.png`)
A grid of round avatars (the cover of the artist's first album cropped to a circle), the name, "N albums · M tracks"
(mind the plural forms!). The playing artist: a 3 px ring in the accent color. Sorting: A–Z, Most played (from the
`plays` table), Number of albums.

### Now playing (`teraz.png`)
A full view without the sidebar and the playback bar (the controls are inside). Background: a stronger glow (opacity
30–35%) + `scrim_view`, over them the blurred cover (M7, §8) with its own `scrim_view`. At the top: "˅ Collapse", the
text "Now playing · from the album X", the Queue/Lyrics panel switch. The middle: a 400 px cover (the 1024 px thumbnail,
radius 18, a large shadow), next to it the title `.display`, "Artist · Album · year" (links), badges (FLAC, 24 bit /
96 kHz, Stereo, ReplayGain), a large slider with a knob, times (the remaining time with a minus sign), buttons (play
68 px), the heart and volume. On the right a 300 px queue panel on a semi-transparent background: "NOW" (a row in
`accent_tint`) and "UP NEXT · N TRACKS".
The ReplayGain badge shows the gain applied by the daemon, after limiting by the peak, and its source: "ReplayGain
−6.5 dB · album", "· track" or "· no tags". It isn't there when leveling is off and when an untagged track plays
unchanged (0 dB).

### Untagged files (no mockup, M12.7)

- **Bar** (`.untagged-bar`, below the title bar, above the views; not a toast): "Found 12 files without tags" with the
  buttons "Identify" (`.pill.primary`) and "Not now"; while running "Identifying files: 5 of 12", progress and "Cancel";
  then "Suggested tags are ready for review: 8 files" and "Review", or the reason for the interruption. "Not now" hides
  the bar until the number grows. The setting "Ask about identifying files without tags" turns it off entirely.
- **Consent**: the first "Identify" says what goes where. Without an AcoustID key the dialog offers "Open settings" or
  "From file names only" (without the network).
- **Review** (`ApollonProposalsDialog`): groups by album (44 px cover, title, artist · year · number of files), then "No
  album" and "Not identified" ("Try again"). A row: check box, file name, suggestion, confidence, source, edit.
  Confidence is dots and a word ("●●○ medium"), never color alone. Only high confidence is checked at the start. The
  check box of a heading applies to the whole group, its editing to the album's shared fields.
- **Writing**: the footer says in advance what "Apply selected" will do: "Tags will be written to 8 files." or, with
  writing turned off, that the tags of the 8 files will go only to the library and the files won't change. Then, in place
  of the identification progress, "Writing tags: 3 of 8" with "Cancel", and at the end one toast: how many were written,
  how many are only in the library, how many wait and how many were skipped and why. Written rows disappear from the list.
- The rows that stay have the reason in place of the source: "Waiting because the file is in use" (checked; unchecking
  withdraws the order) and "Skipped: the file already has tags" (unchecked).
- Settings → Library: "Write tags to files" and, when there is something to undo, "Undo last tagging" with the number of
  files and the date, and a question before undoing.

### Lyrics panel (no mockup, M8.2)
In Now playing in place of the queue panel, on the same background; the "Queue / Lyrics" switch shows at most one of
them, clicking again hides it. The choice stays (`[now] panel` in gui.ini: `queue`, `lyrics`, `none`). The "Track lyrics"
button on the playback bar, between the mini player and the queue, opens Now playing straight with the lyrics; without a
track it is disabled.
- Width 420 px (the queue 342 px with spacing); the cover gives up 80 px, 400 → 320 px, so the threshold of the narrow
  layout (1220 px) stays. When narrower, the panel replaces the middle, like the queue.
- Header: "LYRICS" (`.label-caps`) and the offset correction for the current track: "−0.5 s" (lyrics earlier), the value
  (`.caption`, only when non-zero), "+0.5 s" (later); the shortcuts `[` and `]`. Limit ±60 s. Remembered per uri in
  `lyrics-offsets.tsv` next to gui.ini; nobody changes the .lrc file. For lyrics without times there is no correction.
- Synced lyrics: `.heading` lines at 22 px / 700, 8 px spacing, wrapped. Past ones `text_muted`, the current one in the
  accent color (from the cover), future ones `text_2`; a break is "· · ·". The states differ only in color, so changing
  lines doesn't affect the layout. Hover: background `raised`. A click and Enter seek the track to the beginning of the
  line.
- The current line stands with its center at 1/3 of the panel's height. Scrolling by hand (wheel, scrollbar, arrows)
  suspends automatic scrolling and shows "Back to the current line" at the bottom; the view returns with that button, a
  click on a line or after 5 s of playback without movement. When paused it doesn't return by itself, so that you can
  read.
- Lyrics without times: `.body` in `text`, without highlighting and clicking, ordinary scrolling.
- States: "No lyrics for this track" with the name of the .lrc file that only needs to be placed next to it; "Loading
  lyrics…" only after 300 ms (usually it takes a few ms); "Can't load the lyrics" with the reason; "No connection to
  apollond".
- LRCLIB (M8.4) in the "no lyrics" state, below the description: a `.pill` button "Look up lyrics on LRCLIB" and a
  `.caption .muted` with what goes to the server. While running: "Searching LRCLIB…", a spinner, the button disabled.
  Then the lyrics, or "LRCLIB doesn't have these lyrics" ("Search again"), or a message that the download failed ("Try
  again"). A file without tags: the button disabled with an explanation.
- Downloaded lyrics have the caption "Lyrics: LRCLIB" under the list (`.caption .muted`), and in the header the
  `view-more-symbolic` menu with "Save as .lrc next to the track". For an .lrc and a tag neither is there.
- A new current line is announced to the screen reader once, when it changes, only during playback and with the panel
  visible.

### Queue panel (no mockup, M6.5)
The right column of the window (`AdwOverlaySplitView`, `sidebar-position: end`), background `raised` with a 1 px `control`
edge on the left, the heading "Queue" with "×". The same widget (`ApollonQueuePanel`) as the queue in Now playing, on one
model:
- "NOW": the current track (48 px cover, a row in `accent_tint`);
- "UP NEXT · N TRACKS" with a flat "Clear" button (enabled when the remainder is up to date and not empty), which removes
  everything after the current track, with the toast "Removed N tracks from the queue" and "Undo";
- a list with the sections "Next in queue" (added with "Play next", right after the current one) and "Up next"; the
  headings show only when the first section isn't empty;
- multiple selection, double-click/Enter = play from this position, a menu with "Remove from queue", Delete, Alt+↑/↓ (a
  contiguous block), dragging with an insertion line (2 px of accent) and auto-scroll; tracks and albums from the library
  dropped on the panel go in at the line (below the list: at the end). Removing more than one track also gives "Undo".
- A track change doesn't scroll the list (only the top row goes away); a queue change during dragging cancels the drop
  with a toast.
- Below 1180 px the panel slides over the content (an overlay) instead of squeezing it.

### Search results (no mockup, M6.6)
The "Results" page in place of the content, opened by typing in the "Search the library" field (Ctrl+F); the list of views
in the sidebar then has no selection. Esc (in the field or in the results) clears the field and returns to the previous
view; album, artist and playlist pages on the stacks stay. Clicking a view in the sidebar closes the results, the text
stays.
- Top: "Top result" (a `surface` card, radius 12, a square 96 px cover, round for an artist; the card in its natural size,
  it doesn't stretch to the height or width of the tracks; a mosaic for a playlist; title 28 px, the kind
  "Album · X"/"Track · X", with a round Play button in the accent color for a track and an album) next to "Tracks" (5 rows
  as in an album, "Show all" → the full list with "All results" to go back). Below 760 px of content width the top result
  is above the tracks.
- Albums, Artists, Playlists: one row of cards from the grids each, as many as fit; sections without results disappear.
- Empty: "No results for “…”" with a hint (the search icon).
- Keyboard: ↓ from the field to the top result, ↑ from it to the field; Enter in the field plays or opens the top result of
  the full phrase (also when the result hasn't arrived yet); focus on a card shows the Play button. The context menu and
  dragging as in grids and lists.

### Stats (no mockup, M11.2–M11.3)
```
 Stats                                     ( Week | Month | Year | All time )
 Compared with the previous 28 days            ‹   December 2026   ›
 ───────────────────────────── scrolled ───────────────────────────────────
 [ LISTENING TIME ]  [ PLAYS       ]  [ DAYS WITH MUSIC ]
 [ TRACKS         ]  [ ARTISTS     ]  [ ALBUMS          ]
 Day by day          bar chart, below the title the average and the best day
 When you listen     conclusion, habit map, legend
 Days in a row       [ LONGEST IN THIS PERIOD ] [ LONGEST EVER ] [ ONGOING ]
 Most played tracks               10 rows
 Most played albums               a row of cards
 Most played artists              a row of round cards
 Discoveries         numbers, 10 tracks, a row of round cards
```
- The header stands still, the rest scrolls. Period: `.segmented`; the arrows ‹ › change it to the previous and next one,
  back to the first entry in the history, forward to today; with "All time" both are disabled. The label: "week of
  December 21–27" (the year only when it isn't the current one), "December 2026", "2026", "since January 3, 2024".
  Changing the kind of period stays at the time being viewed. The kind of period is in gui.ini, the shift by arrows
  isn't.
- Counters: `surface` cards, radius 16, an 11 px upper-case label, a number 24 px / 700, below it the change in words and
  with a sign, without color: "+12% · was 190 hr", "−5% · was 3,267", "no change", "previously 0". A period in progress is
  compared with the same number of days of the previous one (the subtitle says how many). "All time" has no comparison.
- Chart (`ApollonBarChart`, §6): a bar per day; "All time" per week, and after two years of history per month. The average
  counts the days from the beginning of the history until today.
- "When you listen" (§6): the time of day and weekday you listen most, and the peak ("peak: Wednesday, 21:00–22:00 (6
  hr)"). The weekday is mentioned only when it clearly stands out (≥ 1.2 of the average for that time of day); for a week
  and past periods "Most listening: …".
- "Days in a row": three cards like the counters, with dates; "All time" without the first.
- "Discoveries": "12 new tracks · 3 new artists"; in a row the day of the first play instead of the time, on a card "March
  4 · 5 plays". In the period in which the history begins, the caption says that everything is new. With "All time" the
  section isn't there.
- Tracks: rank, thumbnail, title and artist, plays, time, "…". Cards as in the grids, as many as fit, with the caption
  "1 · 24 plays". A click on an album and an artist opens a page on the Stats stack; a track plays on a double-click, Enter
  or from the thumbnail.
- Outside the library (deleted file): greyed out, the tooltip "Outside the library", without actions or a menu.
- While you are looking, the numbers refresh at most every 30 s and the order of the rankings stands still; a new one comes
  when you enter the view, change the period and after a scan.
- Empty: "Not enough listening in this period". Below 760 px of content width the period is under the title, the counters
  are in two columns and the streaks one below another; below 520 px a track row has one column: plays, and in discoveries
  the day.

### Empty library and scan (`start.png`)
In the middle: an 88 px circle with a folder icon in the accent color, "Your library is empty", a description, the "Add
music folder" button, a hint about dragging a folder. After a folder is added, the scan card appears: "Scanning
C:/Muzyka…", the "Stop" button, a progress bar, "4,512 of 10,023 files · 120 new · albums appear as they are found". The
playback bar in the empty state: centered text "Nothing is playing. Pick an album to start". No glow.

### Empty states and errors (M7.4)
One widget (`ApollonEmptyState`) in the style of the empty library: an icon in a circle, a title, one sentence on what to
do, possibly a button. In the queue panel the `.compact` version, without the circle. It is used by: Albums, Artists,
Tracks (also a filter without matches), Playlists, an empty playlist, search results, the queue (empty queue; when
something is playing and nothing comes after it: "Nothing else in the queue"), Stats (a period without listening) and a
missing connection to the daemon. A view doesn't show an empty state before the library has been read.

### Mini player (`mini.png`, M5)
A 380×140 px window on `surface`: a 108 px cover with a shadow, title, artist, the buttons previous / play / next, a thin
3 px progress bar with the time. In the top right corner "Open full window". A small glow in the accent color behind the
cover.

No system title bar: the window is dragged by its whole surface. In the top right corner three 28 px buttons, "Always on
top" (a toggle, in the accent color when on), "Open full window", "Close", visible only when the window is hovered or with
keyboard focus (opacity 150 ms, no layout change); on hover they get a `surface` background that covers the end of the
title. The progress bar has a 3 px track, but a click area ≥ 16 px; the knob as on the playback bar, only on hover. First
opening: the bottom right corner of the screen's work area (above the taskbar). On the playback bar the "Mini player"
button (Ctrl+M) comes before "Queue".

Since M8.5 the row of buttons has five items (which the mockup doesn't show): shuffle, previous, play, next, repeat; 36 px
toggles at the sides, the window size unchanged.

Since M12.4 a right-click or Shift+F10 opens a menu: "Sleep timer…" and "Stop after the current track". The state of the
timer is shown in the popover.

### Track change notification (M5)
A system toast: the title, on the second line "artist · album" (like the bar's subtitle), a 256 px cover as the logo. No
sound (music is playing). Only when no apollon window has focus and the change didn't come from a click in apollon: an
automatic transition, media keys, apollonctl. A change while paused shows on resuming. A new notification replaces the
previous one (one entry in the notification center) and expires after the track length + 1 min. A click brings back the
most recently used window (mini or main). To turn it off: `[notifications] enabled=false` in gui.ini (Settings →
Notifications).

### Windows taskbar (no mockup, M12.5)
The system draws the look, we provide the content. Both windows (main and mini) have the same.

- **Under the window thumbnail** three buttons: Previous, Play or Pause, Next. Disabled without a connection to apollond
  and when nothing is loaded.
- **Progress on the icon:** green while the music plays, yellow during a pause. No progress when nothing is playing or the
  track length is unknown. Can be turned off in Settings → Appearance.
- **Jump list** (right-click on the icon): "Recently played", up to 8 albums and playlists in the "Jump back in" order (§7
  "Home"), without Liked songs; a click opens the page and plays from the beginning. Below it the tasks: Play/Pause, Next,
  Previous, Mini player. The first three don't bring the window to the front; when apollon isn't running, they start it.
  An item removed from the list comes back only after the album or playlist is used again.

### Settings (no mockup, M7.6)
An `AdwPreferencesDialog` over the main window (Ctrl+, or the button at the bottom of the sidebar), six pages in a switcher.
Every change works at once, without "Save". Colors come from the libadwaita variables set to our tokens; row text 14 px,
descriptions 13 px, group headings 16/700.

- **Appearance:** a grid of thumbnails (`.theme-tile`, node `themepreview`) drawn from the tokens of the theme file; the
  thumbnail itself loads nothing. Automatic is split in half: Dark and Light. The theme changes on a click, never on hover;
  the selected one has a 2 px frame in the accent color. A theme with an error has "Error on line N" under its name and
  can't be chosen (a toast, the previous one stays). Below the grid "Open themes folder". Next "Colors from the cover" and
  animations: same as system (Windows "Animation effects"), reduced, full. At the end "Start view": Home or last opened, and
  "Show progress on the taskbar" (on by default; Windows only).
- **Library:** folders (path, number of tracks, last scan), Add, Remove with a confirmation, "Scan now" and the same scan
  card as in the empty library. Below it "Library updates": right after files change (the default), at an interval (then the
  interval of 15–1440 minutes appears below) or only by hand.
- **Playback:** output device, the "Previous" threshold, the "Volume normalization" group (ReplayGain mode, preamp and
  untagged files in dB; both dB rows disabled when it is off), queue memory, the "Lyrics" group: "Download missing lyrics
  automatically" (on by default; the description says what goes to lrclib.net) and "Save downloaded lyrics as .lrc next to
  the track" (off by default, disabled without the first). The daemon holds the values, so without a connection the rows are
  disabled, and a rejected change reverts with a toast.
- **Notifications:** a switch and "Show a sample".
- **Shortcuts:** from the table that registers them; keys in `.keycap`. The same list is the cheat sheet under `?` and F1
  (`GtkShortcutsWindow`, also from the mini player).
- **About:** the version and an `AdwAboutDialog` with the licenses from docs/THIRD_PARTY.md.

When a dialog stands over the window, the window's shortcuts (space, Ctrl+←→, Ctrl+F, Esc) are off: space toggles the
selected option, and Esc closes the dialog.

In a text field and in an open popover, characters (`M`, `?`, `[`, space) and arrows, also with Ctrl and Shift, belong to
them; the other shortcuts work. Alt+← goes back one step from anywhere: it closes Now playing, then the search results, then
a page; in a text field it does nothing. Ctrl+J opens the playlist from which playback in this window started, or the
track's album (without an album: Tracks), selects the row and scrolls to it. F2 applies to the focused playlist (a sidebar
row, a card), and without one to the open page; Liked songs has a fixed name.

## 8. Glow from the cover

- A custom background widget (`ApollonGlow`, `glow.c`) under the window content: two soft spots (`radial-gradient` in CSS)
  in the colors `accent` and `glow_2` from the cover, in the top right corner, opacity 20–24% (30–35% in Now playing). No
  blur filter: a gradient is cheap in every frame.
- A color change (another cover): the old and new glow crossfade over 600 ms (`AdwTimedAnimation`); the fading layer keeps
  the old colors. A track from the same record (the same colors) animates nothing.
- No playing track: no glow. When the system has animations turned off (`gtk-enable-animations`), the change happens without
  a crossfade.
- The blurred cover is only the background of the Now playing view (§7, M7): the thumbnail reduced to 48 px and blurred
  **once per cover** in a background thread (box blur, CPU), lightness fitted to the theme's background, drawn stretched with
  a linear filter under `scrim_view`; a cover change is a 600 ms crossfade. No blurring while drawing.

## 9. Icons

Line icons, about 1.8 px thick, rounded ends, size 20 px (16–18 in dense places, 22–26 in the controls). First use the
symbolic icons of the Adwaita theme (they change color together with the text):
`media-playback-start/pause-symbolic`, `media-skip-backward/forward-symbolic`, `media-playlist-shuffle-symbolic`,
`media-playlist-repeat-symbolic`, `media-playlist-repeat-song-symbolic`,
`audio-volume-high-symbolic`, `system-search-symbolic`, `view-grid-symbolic`, `folder-music-symbolic`,
`view-more-symbolic`, `go-previous-symbolic`. Icons that aren't there come as our own symbolic SVGs in the GResource, in the
same style (e.g. the pair `apollon-heart-outline/filled-symbolic`). No emoji.

An exception: the icons of the buttons under the thumbnail on the taskbar (M12.5) are drawn by the system on its own
background, not on our theme. The same symbolic SVGs are white or black there, depending on the mode of the Windows taskbar,
and change along with it.

## 10. Motion

- Hover, color change: 150 ms ease-out (the `gtk-css` test guards this). An exception: the underline of links appears at
  once, because GTK doesn't fade the underline color (it draws a transparent one as black).
- Opening Now playing: the pages crossfade for 250 ms, and the cover from the bar grows into the large one
  (`ApollonCoverFlight`: scale and opacity on a snapshot node, without layout); collapsing is the reverse. Going from a view
  to an album, artist or search: no cover flight.
- Transitions between views: the `AdwNavigationView` defaults.
- Switching views in the sidebar (Albums, Artists, Tracks): no animation, at once (like in Spotify). A crossfade drew both
  full views and frames exceeded 22 ms (measured with gui-frames-perf, M4 "GUI smoothness").
- Lyrics: scrolling to the current line 300 ms ease-out, a line color change 150 ms. New lyrics are in place at once, without
  scrolling from the top.
- Glow crossfade: 600 ms. When the record changes, the accent changes the same way (a 600 ms CSS transition) on the fill of
  the progress slider, the glow of the large Play button and the "NOW PLAYING" text; hover stays at 150 ms.
- "Playing now" bars: a calm animation of about 1 s per cycle, stopped when paused.
- Halo of the playing album in the grid: one revolution in 8 s, stopped when paused.
- Everything is off when `gtk-enable-animations` = false. apollon sets it: following Windows "Animation effects" or the
  choice in settings (`[appearance] animations` = `reduced` / `full`, missing = same as system).

## 11. Text

The interface is in Polish or English. Settings → Appearance → "Language": Automatic (a Polish system → Polish, any other →
English), Polski, English; the names of the languages aren't translated. A change asks "Restart now?" ("Later" / "Restart"),
but only when the resulting language differs from the running one; the music keeps playing through the restart. The week starts
on Monday and the clock is 24-hour in both languages. English formats: `12,345`, `0.5 s`, "1 hr 12 min", "Jan 12", "December
21–27", "+12%"; the greeting has three times of day (two in Polish). Tags, file names, lyrics and names of custom themes stay
unchanged. The GUI describes daemon errors in its own words based on the command and the code, never with the `message` field.

The source strings are in Polish, through `_()`. Plural forms through `ngettext` (in Polish 1 utwór, 2–4 utwory, 5+ utworów; 1
album, 2–4 albumy, 5+ albumów). Times: `m:ss`, above an hour `h:mm:ss`; the total time of an album "47 min" or "1 hr 12 min".
Fixed Polish texts from the mockups (keep them exactly): „Twoja biblioteka jest pusta”, „Dodaj folder z muzyką”, „Możesz też
przeciągnąć folder do tego okna.”, „Skanuję …”, „Przerwij”, „Nic nie gra — wybierz album, żeby zacząć”, „Teraz gra”, „Teraz
odtwarzane”, „Zwiń”, „Kolejka”, „Tekst”, „Dalej”, „Twoje playlisty”.
