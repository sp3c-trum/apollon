# apollon — report on the M4 cycle and current technical specification

**English** · [Polski](M4%20cycle.pl.md)

As of 2026-12-11, commit `0150f40` (M4.6), merged into `main`.

This document describes **what is actually in the repository** after M4 was closed: how the work went, how the
GUI is built, what is tested and what isn't. It complements `docs/M0 cycle.md` (M0–M1), `docs/M2 cycle.md` (M2) and
`docs/M3 cycle.md` (M3): here are only the changes and new modules. The look is decided by `docs/DESIGN.md` with the
mockups in `docs/mockups/`, the IPC protocol by `docs/PROTOCOL.md`, the database by `docs/DATABASE.md`, the plan by
`docs/ROADMAP.md`, the working rules and pitfalls by `CLAUDE.md`.

---

## 1. State at a glance

| | |
| --- | --- |
| Done | M0 (4/4), M1 (6/6), M2 (7/7), M3 (6/6), M4 (6/6 steps) |
| Next step | M5 — Windows integration and the mini player |
| Build | zero warnings with `-Wall -Wextra -Wpedantic -Werror` |
| Tests | 45/45 OK under ASan + UBSan, separately 3/3 in the `perf` suite |
| Code | 237 files in the repository, about 50,600 lines of C (with tests); M4 is +22,400 lines of C in 128 files (+28,400 lines in 172 files including UI, CSS, translations and documents) |
| GUI | about 10,700 lines of C in `client-gtk/` |
| Database schema | version 5 (migration 5: the index `plays(counted, track_id)`) |
| Branches | `main` contains everything and is pushed to `origin/main` |

What the program can do today, beyond what was there after M3:

- **The `apollon` window** (GTK 4 + libadwaita): a sidebar (Albums, Artists, Tracks, Playlists — the last one waits for
  M6), a glow in the accent color, a playback bar and the Now playing view. One instance of the GUI per user; a second one
  only activates the first.
- **The daemon started by the GUI** when it isn't running; retries with backoff, an "apollond can't start" screen with the
  log directory after 3 failed starts in a row.
- **Albums**: a cover grid with sorting, an empty library like `start.png` (adding a folder with a dialog or by dragging),
  a scan card with progress and "Stop". An album view with DISC N sections, Play / Shuffle / Add to queue / Show in folder /
  Go to artist.
- **Tracks**: a table (GtkColumnView) with sorting by columns and a filter that folds Polish characters; the "playing now"
  state (bars, pause) in the row.
- **Artists**: a grid of avatars, sorting A–Z / Most played / Number of albums, an artist page with their albums.
- **Playback bar**: cover, title, previous / play / next, a position slider, volume with muting; the shortcuts space,
  Ctrl+← / Ctrl+→, Ctrl+F.
- **Now playing**: a 1024 px cover, "TRACK N OF M · DISC K", badges (codec, format, channels, ReplayGain), the remaining time,
  a NOW / UP NEXT queue panel with double-click.
- **A Polish interface** through gettext (3 plural forms), the Inter 4.1 font shipped with the program.

The last full run:

```
$ meson test -C build --print-errorlogs
 1/45 version               OK               0.09s
 2/45 apollonctl-version    OK               0.05s
 3/45 lifecycle             OK               0.04s
 4/45 apollonctl-konsolowy  OK               0.07s
 5/45 gain                  OK               0.05s
 6/45 apollond-bez-konsoli  OK               0.11s
 7/45 queue                 OK               0.06s
 8/45 apollond-version      OK               0.16s
 9/45 logfile               OK               0.17s
10/45 protocol              OK               1.21s
11/45 db                    OK               4.82s
12/45 ipc-transport         OK               1.31s
13/45 ipc-server            OK               2.14s
14/45 ringbuf               OK               0.15s
15/45 output-null           OK               1.49s
16/45 decoder-mp3           OK               0.10s
17/45 decoder-flac          OK               0.10s
18/45 player                OK               9.86s
19/45 gapless               OK              10.19s
20/45 apollond-sciezki-utf8 OK               2.73s
21/45 controller            OK              25.71s
22/45 history               OK              38.01s
23/45 apollond-ipc          OK              13.73s
24/45 apollonctl-format     OK               0.03s
25/45 apollonctl            OK              12.63s
26/45 ipc-client            OK               5.55s
27/45 single-instance       OK               0.49s
28/45 ui-text               OK               0.10s
29/45 gui-settings          OK               0.13s
30/45 track-logic           OK               0.09s
31/45 bar-logic             OK               0.10s
32/45 queue-fetch           OK               0.48s
33/45 gtk-css               OK               2.27s
34/45 library-model         OK               4.49s
35/45 gui-window            OK               3.47s
36/45 albums-view           OK               4.20s
37/45 library-views         OK               3.19s
38/45 player-bar            OK               4.35s
39/45 now-view              OK               3.69s
40/45 integracja            OK               6.37s
41/45 tags                  OK               0.24s
42/45 scanner               OK              27.87s
43/45 covers                OK               0.35s
44/45 library-query         OK               0.43s
45/45 search                OK              10.38s

Ok:                45
Fail:              0

$ meson test -C build --suite perf
1/3 library-views-perf OK              16.73s
2/3 now-view-perf      OK               6.63s
3/3 library-query-perf OK              19.66s
```

---

## 2. How the cycle went

The route of every step is unchanged: branch → plan (approved by the user, usually with corrections) → implementation →
`meson test` → a manual check by the user in the window → review (`/code-review`) → fixes at once → commit → a new branch
from the previous one. Before M4.1 the design was made (`docs/DESIGN.md` and the mockups). The branches form a single linear
history; they went into `main` together, fast-forward, at the end of the cycle.

| Commit | Branch | Step | What was added |
| --- | --- | --- | --- |
| `f110009` | — | — | `docs/DESIGN.md`, the mockups `docs/mockups/*.png` (start, albumy, album, utwory, wykonawcy, teraz, mini, system) |
| `ecbc812` | `m4-szkielet-gui` | M4.1 | `common/ipc_client` (from `ctl_client`) and `ipc_client_async`, AdwApplication, a single window instance, the daemon startup error screen, Inter, gettext |
| `b26d47e` | `m4-uklad-okna` | M4.2 | `style.css` with the palette as CSS variables, `theme.c`, `window.ui` with breakpoints, the glow, `gui.ini` |
| `b79df24` | `m4-albumy` | M4.3 | `common/db_read.c`, `common/library_query.c`, `library_model.c`, the album grid, `cover_cache.c`, the empty library and scan; protocol `queue_replace`, `library_scan_cancel` |
| `a95cf8c` | `m4-widok-albumu` | M4.4 | the album view, Tracks, Artists, AdwNavigationView navigation, "playing now" states, migration 5, the `perf` suite |
| `6f1f071` | `m4-pasek` | M4.5 | the playback bar, `bar_logic.c`, shortcuts, muting, the glow crossfade, the volume curve (volume/100)³ in the daemon |
| `0150f40` | `m4-teraz` | M4.6 | Now playing, `playback_controls.c`, `queue_fetch.c`; protocol `queue_list` and `queue_changed` |

### Design decisions that stay for longer

- **The GUI reads the database itself**, read-only, through `common/db_read.c` and `common/library_query.c` (one query per
  list, everything in one snapshot). The daemon is asked only about what the database doesn't know: the playback state and the
  queue.
- **The playback state comes only from the daemon.** The bar and the view set nothing optimistically; the logic of the sliders
  (holding the target after a seek, throttling volume and seeking) is in `bar_logic.c` without widgets.
- **Models merged by id, not replaced.** Refreshing the library leaves the same objects and reports notify on changed fields; the
  queue keeps the common beginning. Never a splice of the whole list or `gtk_sorter_changed`: the grid then loses its scroll
  position and focus.
- **The look only in CSS.** The palette from DESIGN.md §2 is `var(--…)` variables in `:root`; the accent and glow_2 are
  overridden by one provider with a higher priority (`theme.c`), which prepares M7. There are no colors, sizes or spacings in C.
- **Text without GTK in `ui_text.c`** (the `ui-text` test), with msgids in Polish.
- **Controls in one place**: `ApollonPlaybackControls` handles the buttons and sliders of the bar and of the Now playing view.
- **Heavy data only when shown**: the 1024 px cover, the track details and the queue in Now playing are loaded on opening, the
  queue only with the view open.
- **A single GUI instance without D-Bus**: `platform/single_instance.h` on a named pipe, `G_APPLICATION_NON_UNIQUE`.
- **The controller stays without the database**: `queue_list` gives only the URIs, `main.c` adds the titles and times
  (`library_fill_queue`), then the page is cut to 768 KiB.

### The user's corrections to the plans

- **M4.4**: tests with time thresholds in a separate `perf` suite, excluded from the default run (before, the times jumped 2× when
  running in parallel with the scanner).
- **M4.6**:
  - `queue_list` breaks a page at about 768 KiB; the client counts the next `offset` from the number of items actually returned
    (a test: 500 items with 4 KB titles, no line > 1 MiB);
  - refreshing the queue keeps the common beginning (the same objects, the scroll position unchanged);
  - `queue_fetch` fetches at most once at a time (100 events → at most 2 fetches);
  - after every connection the queue is invalidated regardless of `queue_version` (recorded in PROTOCOL.md);
  - the label "TRACK N OF M": M is the tracks on the disc, "· DISC K" only for multi-disc albums; the daemon fills in `queue_list`
    from the database.

### Bugs found during the work that are worth remembering

All of them are also in the pitfalls in `CLAUDE.md`.

- **M4.1**: Pango on Windows (DirectWrite) doesn't see fonts from `AddFontResourceExW(FR_PRIVATE)`; Inter was added by
  `pango_font_map_add_font_file` (~2 s per file) — since M4.8 the application doesn't register fonts (Inter as a system font).
- **M4.1**: libintl stops the `LANGUAGE` list at a name with an encoding (`en_US.UTF-8`).
- **M4.1**: `g_main_context_invoke` from another thread could run the callback in the connection thread; the connection thread has
  its own thread-default context, and `g_idle_add` goes to GTK.
- **M4.2**: GTK 4.18 with a GPU renderer painted the window's shadow margin black after maximizing and restoring — the window has no
  shadow margin.
- **M4.2**: GDK overrode the window position set at realize; now it is set at "map" through the HWND (`platform/window.h`).
- **M4.3**: GtkGridView/GtkListView have their own `view` class; the rule `.view > * + *` shifted the grid cards (pages have
  `.view-page`).
- **M4.4**: template children without an id stay in a GtkBoxLayout after `gtk_widget_dispose_template` ("Finalizing … still has
  children left").
- **M4.4**: "playing now" bars on `transform` in @keyframes forced the layout of all rows of a GtkColumnView: ~14.9 s of CPU per 8 s
  of playback; on `opacity` ~0.1 s.
- **M4.5**: a late response to `status` (computed by the controller, sent by the session thread) set the bar back to "Nothing is
  playing" — app.c asks again when an event came between the question and the answer (at most 5 times).
- **M4.5**: GTK 4 CSS doesn't know `cursor` (a warning = fatal in tests), and `gtk_widget_activate` on a GtkButton works with a delay
  and only on a shown one.
- **M4.6**: `gtk_slice_list_model_set_offset` reports a change of the whole list, and with a scrolled list GTK 4.18 crashed in
  `gtk_list_item_tracker_get_position` — UP NEXT is our own model, `ApollonQueueTail`.
- **M4.6**: our own class `.link` collided with an Adwaita class (a permanent underline); it is `.now-link`.

### Performance

| Measurement | Result |
| --- | --- |
| Artist list with 50,000 plays (M4.4) | subqueries ~570 ms, a CTE without an index ~350 ms, a CTE with migration 5 ~30–35 ms |
| The Tracks filter, 20,000 tracks | the filter itself tens of ms; rebuilding GtkColumnView rows about 120 ms (release), 2–4× under ASan |
| "Playing now" bars, CPU per 8 s of playback | `transform` ~14.9 s, `min-height` ~0.25 s, `opacity` ~0.1 s |
| `queue_list` of 3000 tracks, daemon (release) | 11–30 ms (6 pages of 500, with titles from the database) |
| Full loading of a queue of 3000 in the view (release) | 200–270 ms (median); GtkListView builds about 200 rows right away at ~1 ms each |
| The same under ASan | median 415 ms; appending an album ~14 ms, next track ~52 ms, the same queue ~2 ms |
| Appending an album / next track (release) | ~15 ms / 16–35 ms |

Without ASan, starting the GUI with a library takes a fraction of a second; with ASan `ASAN_OPTIONS=malloc_context_size=0` is needed,
otherwise minutes (stack unwinding at every malloc while the libadwaita stylesheet is parsed).

### GUI smoothness (M4.7, branch m4-plynnosc)

The user's goal: a steady ≥ 45 fps (frame ≤ 22.2 ms) on a 120/144 Hz monitor. Measurement: `gui-frames-perf`
(tests/test_gui_frames.c, suite perf) in `build-rel` on a library of 2000 albums / 20,000 tracks (tests/library_gen.c), a 1400×900
window, 150% scale, the GskGLRenderer renderer (the default; vulkan fails on a loader warning, cairo is 3–4× slower). Scrolling at
2500 px/s for 3 s. The numbers are the p95 of the frame interval in ms; runs differ by ±30%.

| Scenario | Before | After |
| --- | --- | --- |
| Albums down / up | 20–32 / 41–61 | ~22 / ~22–29 |
| Artists down / up | 21–35 / 27–38 | ~21 / ~24–26 |
| Tracks down / up | 21–34 / 34–57 | ~23–27 / ~21–31 |
| Wheel: movement per step | the whole step (~70 px) in 1 frame | 4–5 frames, median ~10 px |
| Album page with a playing row | 26.9% of the GTK thread | 6.2% |
| Switching views (cold) | a few frames of 40–50 ms | 1 frame of 70–80 ms, then nothing |

What the cost was (splitting a frame into the update / layout / paint phases, frame_monitor.c):
- **layout**, not drawing: when scrolling up, GtkGridView rebound ~17 cards per frame (down ~1.4) — the list anchor (`items_before =
  center × align`) jumps by a row and changes the range of live cards by 60–80. A new card with a GtkLabel computed the Pango text while
  measuring. Now there is GtkInscription (size without the text, a text change = a redraw) in album and artist cards and in table cells
  (numeric columns reserve characters: year 4, time 7, added 11).
- GtkPicture reported the size of the texture, and the placeholder toggled its visibility — every cover recalculated the layout.
  ApollonCoverImage (cover_image.c) takes its size from the parent, hides the placeholder with opacity and draws trilinear (mipmaps).
- Bars on @keyframes min-height recalculated the list layout every frame. ApollonEqBars: a tick, an allocation only when the height
  changes by a pixel.
- The wheel: GTK moves by page_size^(2/3) in a single frame. smooth_scroll.c (the curve in scroll_logic.c, the scroll-logic test): 120 ms
  ease-out, further steps are added up, touchpad and Shift unchanged, off without animations.
- The cover_cache budget: 2 × the textures of bound cards, 64–192 MB (cover_cache_hold/release), instead of a fixed 96 MB.
- The view_stack crossfade → none (DESIGN.md §10).

Checked and rejected (a measurement without a gain): `-Db_lto=true` (Albums p95 22–29 ms versus 21–25 without LTO — the frame time sits
in the GTK/GSK DLLs from MSYS2), CSS `* + *` rules (turning them off didn't change the layout), shortening the glow crossfade (it fits, p95
12–13 ms). Not done from the plan, because the measurement showed no need: the position in a hidden Now playing, hover transitions while
scrolling, smaller thumbnail textures in the table.

### The halo of the playing album (M4.8, branch m4-start-poswiata)

The „● Teraz gra” ("● Now playing") badge on the cover is gone (the information stayed in the card's accessibility description). Behind the
cover of the playing album two soft lights circle in the colors --accent and --glow-2 ("halo from the record", DESIGN.md §5): one revolution
in 8 s; when paused they stand still and dim to half.

- The first version (box-shadow in @keyframes) cost 36% of the GTK thread: GTK recalculates the style and blurs the shadow in every frame, and
  a CSS animation also runs on widgets that aren't shown (29% with Tracks visible).
- ApollonHalo (client-gtk/halo.c): two children with a fixed shadow from CSS, moved with an allocation transform (drawing only, the shadow
  from the GSK cache). The tick runs only with an active, shown halo and animations on; an allocation only on a change of ≥ 0.25 px. The radius
  of the movement is carried by the padding-left of `.halo-light` (the rule "sizes only in CSS").
- The "Albums, playing" scenario in gui-frames-perf: 141–143 fps, 3.9–4.3% of the GTK thread, p95 10.6 ms (with the badge: up to 5.7%).

### GUI startup (M4.8)

Measurement: `gui-startup-perf` (tests/test_gui_startup.c, suite perf) in `build-rel`, the same library of 2000 albums / 20,000 tracks, the
median of 5 runs. A cold start: the GUI starts the daemon. A warm one: the daemon is already running. The GUI prints the timeline with
APOLLON_STARTUP_TRACE=1 (or `exit`: quit after "ready"), to a file with APOLLON_STARTUP_TRACE_FILE (the GUI detaches from the console, so a
stdout pipe gets nothing). Times in ms from entering main.

After the changes the application doesn't register fonts at all: Inter is expected as a system font (the installer installs it, M10), and
without it Segoe UI Variable Text remains. The "After" column was measured twice: without Inter and with Inter installed by hand for the user
(a file + HKCU, removed afterwards).

| Point | Before (cold / warm) | After, without Inter | After, Inter installed |
| --- | --- | --- | --- |
| GTK, libadwaita, style.css | 1184 / 1352 | 1115 / 1111 | 1054 / 1148 |
| Inter fonts (registration) | 6642 / 7250 | — (no such step) | — (no such step) |
| present | 7123 / 7851 | 1751 / 1740 | 1674 / 1777 |
| library merged (1) | 8533 / 8895 | 1949 / 1956 | 1878 / 2012 |
| first frame with the library | 9627 / 9785 | 2502 / 2684 | 2459 / 2537 |
| ready (connected, no read in progress) | 9957 / 10154 | 2502 / 2685 | 2459 / 2537 |

An installed Inter costs nothing at startup: DirectWrite enumerates all system fonts anyway with the first Pango font map. After installation the
Windows font cache service needs a moment before a new process sees the font (the first attempt right after writing: Inter not visible, after a
dozen or so seconds — 6 faces).

What the cost was and what was done (each step measured separately):
- **Fonts, ~5.5 s.** The old code registered Inter at every start: AddFontResourceExW(FR_PRIVATE) for GDI and pango_font_map_add_font_file for
  Pango. A measurement of the variants (separate processes, Inter not installed; the first Pango font map, ~0.95–1.1 s, is separate in every
  variant):

  | Variant | Registration cost | Does Pango see Inter? |
  | --- | --- | --- |
  | AddFontResourceExW(FR_PRIVATE), 3 files (old code, the GDI part) | 1.6 ms | no — neither in a new map nor after pango_font_map_changed (~0.95 s) |
  | AddFontResourceExW(FR_PRIVATE), InterVariable.ttf | 1.4 ms | no |
  | AddFontResourceExW without FR_PRIVATE (the whole session), 3 files | ~980 ms | yes, but Bold only after reloading the map |
  | pango_font_map_add_font_file, 3 files (old code, the Pango part) | 4.9–5.4 s (~1.4–1.9 s per file) | yes |
  | pango_font_map_add_font_file, InterVariable.ttf | ~2.0 s | yes, as the family "Inter Variable Text" (18 faces) |
  | a font installed for the user (HKCU) | 0 ms | yes |

  The ~2 s per file isn't AddFontResourceExW (it was used with FR_PRIVATE, ~0.5 ms) but pango_font_map_add_font_file: every call rebuilds the
  whole collection of system fonts (pango_font_map_changed ≈ 0.95 s plus its own DirectWrite font set). DirectWrite in Pango doesn't see private
  registration. The user's decision: the application doesn't change the system and doesn't load fonts — client-gtk/fonts.c and platform/fonts.h
  were removed; the Inter files are in third_party/inter for the installer (M10). The fallback in style.css: "Segoe UI Variable Text" (that is
  the DirectWrite name of the Segoe UI Variable family; plain "Segoe UI Variable" doesn't exist), then Segoe UI. The figures of Segoe UI Variable
  Text and Segoe UI Semibold, like those of Inter, are proportional (a narrower "1") and equal with tnum — times (.caption), numeric columns and
  track numbers already have tnum.
- **Merging the library on the GTK thread, ~1.2 s → ~0.23 s.** The sort keys (search_fold + collation) and the filter text are now computed by the
  reading thread (compute_keys, with a cache of repeating strings); merging takes them over without a copy.
- **Hidden views, ~0.9 s.** Artists and Tracks get the library when first shown (window.c attach_library_lazily) — attaching the model sorts
  20,000 tracks.
- **A second merge after connecting, ~0.3 s.** On the first connection the read from startup is enough if it succeeded (app.c
  refresh_after_connect); every later connection reads again.
- **The daemon together with the GUI.** ipc_async_new runs in handle_local_options right after the single-instance lock, so starting apollond
  runs in parallel with GTK — a cold start is as fast as a warm one. The client waits for the named event `Local\apollon-ready-<nazwa>` (`<nazwa>`
  is the channel name; platform_ipc_server_new sets it) together with the handle of the daemon process: one connection attempt instead of polling
  every 50 ms, and a daemon crash is seen at once. A startup grace period of 15 s (lifecycle_set_start_grace, `--start-grace`): rule 4 won't close
  the daemon before the first persistent client. The scanner and history open the database through db_open_current (the current schema version is
  required, no migration).

What remains (the cost of GTK, outside our code): ~1.1 s of GTK initialization, of which ~0.95 s is the first Pango font map (DirectWrite
enumerates 241 system families), and ~0.6 s from present to the first frame (GL, the first layout of the window). Now playing created lazily — not
done: the whole window is built in ~60 ms.

---

## 3. Environment and building

New dependencies (approved by the user):

| Dependency | Version in MSYS2 | Required | Where |
| --- | --- | --- | --- |
| GTK 4 | 4.18.6 | ≥ 4.16 | `client-gtk/` |
| libadwaita | 1.7.8 | ≥ 1.6 | `client-gtk/` (among others AdwBreakpoint, AdwNavigationView, AdwWrapBox) |
| gettext-tools | — | — | `msgfmt`/`xgettext` from clang64, `po/` |
| Inter 4.1 (OFL) | — | — | `third_party/inter` (for the installer, M10), SHA-256 sums in the README |

At run time GTK needs the packages `adwaita-icon-theme`, `hicolor-icon-theme`, `librsvg` and `gdk-pixbuf2`. With `C:\msys64\clang64\bin` in PATH
the icons, schemas and loaders are found by themselves.

- Running from the build directory:
  `ASAN_OPTIONS=malloc_context_size=0 ./build/client-gtk/apollon.exe --apollond build/daemon/apollond.exe`.
- After changing strings: `meson compile -C build apollon-update-po`.
- Measurements: `meson test -C build --suite perf`; speed is judged in a second directory, `build-rel` (release, without sanitizers).
- The GUI tests redirect the configuration with the variable `APOLLON_CONFIG_DIR`, the database with `APOLLON_DB`, the log with
  `APOLLON_LOG_DIR`, and the daemon and GUI instance with their own `--ipc-name` and `--instance-name`.

---

## 4. Repository structure (new in M4)

```
common/
  ipc_client.h/.c          blocking client (apollonctl), daemon autostart
  ipc_client_async.h/.c    GUI client: connection thread, writing thread, inbox
  db_read.h/.c             opening the database read-only (GUI, search.c)
  library_query.h/.c       albums, tracks, artists, statistics, track details
  paths.h/.c               log and configuration directories
platform/
  dirs.h, locale.h, single_instance.h, window.h (+ win32/, posix/)
client-gtk/
  main.c, app.c            AdwApplication, daemon connection, playback, queue
  window.c + data/window.ui     window, sidebar, breakpoints, shortcuts
  theme.c, glow.c, halo.c       accent, glow, halo of the playing album
  gui_settings.c           gui.ini
  library_model.c          library models merged by id (without GTK)
  cover_cache.c            256/512/1024 covers, LRU 96 MB
  albums_view.c, album_grid.c, album_card.c, album_view.c, album_player.c
  artists_view.c, artist_card.c, artist_page.c
  tracks_view.c, track_logic.c, track_row.c
  now_playing.c            ApollonNowPlaying: what is playing (for grids and lists)
  player_bar.c, bar_logic.c, playback_controls.c
  now_view.c, queue_fetch.c     Now playing and fetching the queue
  ui_text.c                texts and formats without GTK
  data/*.ui, style.css, icons/, apollon.gresource.xml
third_party/inter/         Inter 4.1 for the installer (M10), sums in the README
po/
  pl.po, POTFILES.in, LINGUAS
tests/
  test_ipc_client.c, test_single_instance.c, test_ui_text.c, test_gtk_css.c,
  test_gui_window.c, test_gui_settings.c, test_library_query.c,
  test_library_model.c, test_albums_view.c, test_library_views.c,
  test_track_logic.c, test_bar_logic.c, test_player_bar.c,
  test_queue_fetch.c, test_now_view.c, gen_library.c
docs/
  DESIGN.md, mockups/*.png
```

`client-cli/ctl_client.*` is gone: apollonctl uses `common/ipc_client`.

---

## 5. Module specification

Conventions unchanged: functions return `int`, `0` = OK, `< 0` = an error code; freeing functions accept `NULL`. GTK widgets are GObjects
(`apollon_<moduł>_new`, where `<moduł>` is the module name; released through references).

### 5.1 IPC client (`common/ipc_client*.h`)

- `ipc_client` — blocking, for apollonctl: connection, hello, a command with a response, daemon autostart with `daemon_args`, interruption
  through a cancellable, a handle of the daemon process (a crash before it starts listening is seen at once).
- `ipc_async` — for the GUI. The connection thread reads, the writing thread has a send queue, everything goes to the GTK thread through an inbox.
  The GTK thread never waits for the pipe. States: connecting, connected, disconnected, FAILED (3 failed daemon starts in a row, a crash before
  hello or within < 10 s), left with `ipc_async_retry()`. Retries with a backoff of 0…5 s.

### 5.2 Reading the library (`common/library_query.h`)

One read-only connection per querying side; `begin`/`end` enclose a snapshot. Lists: albums (with sort keys), the tracks of an album, all artists
(with plays: a CTE over the index from migration 5), all tracks, statistics. `library_query_track_detail(q, uri, out)` gives `rg_track_gain` (NAN when
missing) and the number of tracks on the same disc; an unknown uri is OK with `found = false`. Sort keys: `search_fold()` + collation
(`g_utf8_collate_key` alone depends on the locale).

### 5.3 GUI models and views

- `ApollonLibrary` (`library_model.c`) holds the lists of albums, artists and tracks; a refresh merges by id, and a change of an album's sort key is
  `items-changed (pos,1,1)` for that object. It refreshes at: startup, connection, `library_scan_finished`, and every 3 s during a scan when
  `changed` has grown.
- `ApollonCoverCache`: `<database directory>/covers/<hash>_<256|512|1024>.jpg`, decoding in a GTask, LRU 96 MB, a request cancelled on unbind; a missing
  file isn't remembered.
- `album_player.c`: reading an album's tracks in a GTask with a request number, then a single `queue_replace`; the result of an older request is thrown
  away.
- Navigation: Albums and Artists have their own AdwNavigationView; `window.c` creates album and artist pages on push. Views report playback through the
  window's signals (`play-album`, `shuffle-album`, `enqueue-album`, `play-track`).
- The "playing now" state of a row is the class `.playing`/`.paused` on the `row` node (`apollon_track_row_state`); in Tracks only the first column sets
  it.

### 5.4 Bar, controls and Now playing

- `ApollonPlayerBar` (`player_bar.c` + `data/player_bar.ui`): the cover (the signal `open-now-playing`), title and artist (they open the album),
  buttons, sliders; the properties `compact` (breakpoints) and `volume-before-mute`.
- `ApollonPlaybackControls` (a GObject, not a widget): gets ready-made widgets, emits `play-pause`, `next`, `prev`, `seek(int64)`, `set-volume(int)`; uses
  `bar_logic` (holding the target after a seek ≤ 1 s, volume every 50 ms, keyboard seek every 100 ms, always the last value).
- `ApollonNowView` (`now_view.c` + `data/now_view.ui`): the page `now` in the window's `main_stack`; the library with the bar (`library`) isn't destroyed, so
  going back leads to the same place. API: `set_track`, `set_position`, `set_volume`, `set_state`, `set_queue(items, count)`, `set_queue_index`,
  `show_queue`; the signals like those of the controls plus `play-index(int64)`, `collapse`, `open-album`, `show-artist`. The properties `narrow` (< 1220 px:
  the queue panel replaces the middle) and `compact` (< 900 px: a 280 px cover above the description).
- `ApollonQueueTail`: our own GListModel "from `queue_index + 1`" over the GListStore of the whole queue; moving the index reports only a change at the
  beginning.
- `queue_fetch.c` (without GTK): paging by `PROTOCOL_QUEUE_LIST_MAX` (500), one fetch at a time, a restart when `queue_version` differs between pages,
  events in the meantime only mark the data as stale, `reset()` after every connection, fetches only with the view open.
- Window shortcuts (GtkShortcutController in the capture phase): space, Ctrl+← / Ctrl+→, Ctrl+F (collapses the view first), Esc (collapses the view, otherwise
  nothing); with focus in a text field the key goes to the field.

### 5.5 Protocol

Added (`docs/PROTOCOL.md`, the examples pasted into `tests/test_protocol.c`):

- `queue_replace` (M4.3) — stop, a new queue, a start from `play_index` in a single controller command; on an error the queue is untouched.
- `library_scan_cancel` (M4.3) — interrupting a scan without the final phase.
- `queue_list {offset, limit ≤ 500}` (M4.6) — `queue_version`, `queue_length`, `queue_index`, `offset`,
  `items[{uri, title, artist, album, duration_ms}]`; a page cut to `PROTOCOL_QUEUE_PAGE_BYTES` (768 KiB).
- The event `queue_changed {queue_version, queue_length}` (M4.6) — on every change of the queue's contents, before `track_changed`; not when only the index
  moves. The counter starts anew with the daemon.
- Volume: the daemon maps 0–100 to a gain of (volume/100)³ (M4.5, `daemon/gain.c`).

### 5.6 Programs

**`apollon`**

```
apollon [--apollond <path>] [--ipc-name <name>] [--instance-name <name>]
```

The window state (size, position, maximization, last view, sort orders, `volume_before_mute`) is in `%APPDATA%\apollon\gui.ini`. A second instance sends
"activate" and ends with code 0.

**`apollonctl`**: uses `common/ipc_client` (instead of `ctl_client`); `watch` prints the new event („kolejka zmieniona: długość N”, "queue changed: length N").
The commands are unchanged.

---

## 6. Tests

New and changed in M4:

| Meson test | What it checks |
| --- | --- |
| `ipc-client` | connection, autostart, retries, the FAILED state, order in the inbox, cancelling |
| `single-instance` | a second instance passes on "activate" and ends |
| `ui-text` | time formats, plurals (1/2/5/22), position on the disc, badges, ReplayGain, UP NEXT · N |
| `gui-settings` | reading and writing gui.ini, bad values |
| `gtk-css` | the stylesheet loads without warnings, `var()` variables and `color-mix()`, the dynamic accent in the next frame |
| `gui-window` | layout, breakpoints, the remembered window state |
| `library-query` | lists, the snapshot, artists with plays, track details |
| `library-model` | merging by id (the same objects, notify, a 1→1 splice) |
| `albums-view` | the grid, sorting, alignment of cards with the application's stylesheet, the empty library |
| `library-views` | the album view, Tracks (sorting, filter), Artists, navigation |
| `track-logic`, `bar-logic` | the kind of filter change; sliders, throttling, holding the target |
| `player-bar` | the bar: states, shortcuts with a given focus, muting, tooltips |
| `queue-fetch` | pages, short pages, a version change, 100 events → 2 fetches, a hidden view, reset, an error |
| `now-view` | opening and collapsing (Esc, Collapse, Ctrl+F, no track), labels and badges, the common beginning of the queue with a scrolled list, double-click → index, the narrow layout |
| `protocol`, `controller`, `apollond-ipc`, `integracja` | + `queue_replace`, `library_scan_cancel`, `queue_list` (500 × 4 KB → several pages, a line < 1 MiB), `queue_changed` in the order of events |
| `db` | + migration 5 |
| suite `perf`: `library-query-perf`, `library-views-perf`, `now-view-perf` | the times of lists with 50,000 plays, of the filter on 20,000 tracks, of a queue of 3000 in the view |

---

## 7. What wasn't checked, and known limitations

**Checked by hand by the user after the steps:** the look of every view compared with the mockups, a scan of a real library from the GUI, the bar and
shortcuts, the glow crossfade. To be checked by hand in M4.6: smoothness of opening and collapsing, the breakpoints 1220/900/640 px, appending an album with the
view open, the first opening with a queue of thousands of tracks.

**Never run:**

- The GUI and the `platform/posix/` layer on Linux (still not compiled; the window's shadow margin to be reconsidered).
- The CPU use of the GUI with Now playing open during playback (the view can't be opened without a click, and the tests don't move the user's mouse).
- A HiDPI screen > 2× and a light theme (M7).

**Known limitations:**

- Shuffle and Repeat are inactive, because the daemon has no modes yet.
- The "Lyrics" switch is inactive until M8; the ReplayGain badge only shows the value — the daemon doesn't apply it yet (M8.3).
- Showing a queue of thousands of tracks for the first time costs about 0.2 s (GtkListView builds about 200 rows at once); ordinary changes fit in a frame.
- Rebuilding the rows of Tracks for another filter query takes about 120 ms with 20,000 tracks.
- The queue has no reordering or removal of single items (M6.4).
- The accent is fixed; the color from the cover and the blurred background come in M7 (the glow layers already crossfade over 600 ms).
- Windows has no LeakSanitizer, so leaks are checked by reading the code.

---

## 8. State of git

- `main` contains the design, M4.1–M4.6 and this report, merged fast-forward from the branch `m4-teraz` (the step branches form a single linear history).
- `origin` is `github.com/sp3c-trum/apollon`; `main` is pushed. The step branches stayed local.
- Commits in Polish, `M4.x: opis` (description), with a `Co-Authored-By` footer.

---

## 9. What's next: M5 — Windows integration and the mini player

The steps from `ROADMAP.md`: global media keys, SMTC (the Windows media overlay, with a decision: raw COM in C or a small C++ file behind a C interface), the
mini player `apollon --mini` (the mockup `mini.png`), a notification on a track change. Before M5 it is also worth making the first version of the packaging
script from M10.1.

What matters for M5 in the current code:

- **System code only in `platform/`**: keys, SMTC and notifications as new `platform/*.h` headers with an implementation in `win32/` and a stub in `posix/`.
  `platform/window.h` shows the pattern of a file that needs GTK (`client-gtk` compiles it, not the daemon's library).
- **The playback state** is already in one place in `app.c` (`sync_players`, `each_player`): SMTC and the mini player should be further receivers, without their own
  connection to the daemon.
- **Controls**: `ApollonPlaybackControls` fits the mini player without changes; commands go through the same signals to `app.c`.
- **The cover for SMTC and notifications**: a 256/512 thumbnail from `cover_cache` (the path of the JPEG file is ready to hand to the system).
- **A single GUI instance**: `--mini` with the window already running has to go through `platform/single_instance` (today it passes on only "activate").
