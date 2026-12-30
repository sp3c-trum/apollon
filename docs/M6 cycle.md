# apollon — report on the M6 cycle and current technical specification

**English** · [Polski](M6%20cycle.pl.md)

As of 2026-12-12, commit `8072b8b` (M6.7), branch `m6-m3u`.

This document describes **what is actually in the repository** after M6 was closed: how the work went, how the
new parts are built, what is tested and what isn't. It complements `docs/M5 cycle.md` and the earlier reports; here
are only the changes and new modules. The look is decided by `docs/DESIGN.md`, the protocol by `docs/PROTOCOL.md`,
the database by `docs/DATABASE.md`, the plan by `docs/ROADMAP.md`, the rules and pitfalls by `CLAUDE.md`.

---

## 1. State at a glance

| | |
| --- | --- |
| Done | M0 (4/4), M1 (6/6), M2 (7/7), M3 (6/6), M4 (6/6), M5 (4/4), M6 (7/7) |
| Next step | M7 — themes with colors from the cover, and settings |
| Build | zero warnings with `-Wall -Wextra -Wpedantic -Werror` (build and build-rel) |
| Tests | 64/64 OK under ASan + UBSan; the `perf` suite has 7 tests (new: `queue-store-perf`, `search-perf`) |
| Code | 356 files in the repository, about 84,200 lines of C (with tests); M6 is +24,300 lines of C net in 114 files (+27,200 in 138 files including UI, CSS, translations and documents) |
| GUI | about 25,750 lines of C in `client-gtk/` (+10,150 in M6) |
| Database schema | version 7 (migration 6: playlists, migration 7: queue memory) |
| New dependencies | none |

What was added in M6:

- **Playlists in the daemon** — the tables `playlists` / `playlist_items` (items by URI, without a foreign key to `tracks`), the
  `playlist_*` commands, the `playlists_changed` event, `apollonctl playlist`. Canonical `local:` URIs in `common/uri.c` — the
  same rule as the scanner.
- **The queue in the daemon** — `queue_insert`, `queue_play_next` (the "play next" marker), `queue_remove`, `queue_move`, gapless
  always consistent with the queue, the `queue_version` guard (`conflict`). The queue, the current position and the place in the
  track survive a daemon restart (it starts paused and never plays by itself).
- **Playlists in the GUI** — a section in the sidebar, the "Playlists" view (a grid of cards), a playlist page with a 2×2 mosaic,
  renaming in place, reordering by dragging and Alt+↑/↓, Delete, deletion with a confirmation.
- **Context menu** — one track and album menu (right-click, Shift+F10, the Menu key, "…") in an album, Tracks, on a playlist, in
  the queue, in the grid and in search results; selecting many; dragging tracks and albums onto playlists and into the queue;
  toasts with counts.
- **A queue panel** on the right (Ctrl+Q), the same widget as in Now playing: the sections "Next in queue" / "Up next",
  reordering, "Clear" and removal with "Undo".
- **Global search** (Ctrl+F) — the "Results" view with the top result, tracks, albums, artists and playlists; ranking exact >
  beginning of a word > middle of a word, a tie → plays; < 50 ms on 20,000 tracks.
- **M3U/M3U8 import and export** — also old .m3u files in CP1250; files from outside the library play as "outside the library".

The last full run:

```
$ meson test -C build --print-errorlogs
...
62/64 apollon / covers                OK               0.37s
63/64 apollon / library-query         OK               1.00s
64/64 apollon / search                OK              12.08s

Ok:                64
Fail:              0
```

---

## 2. How the cycle went

The route of a step is unchanged: branch → plan (approved by the user with corrections) → implementation → `meson test` →
manual check → fixes → commit on request → a new branch from the previous one. The branches form a single linear history from M5.

| Commit | Branch | ROADMAP step | What was added |
| --- | --- | --- | --- |
| `e7baaeb` | `m6-playlisty` | M6.1 | migration 6, `db_playlist_*`, the `playlist_*` commands, `playlists_changed`, `common/playlist_read.c`, `common/uri.c`, `apollonctl playlist`; ROADMAP/SPEC: M6 in 7 steps |
| `a493e4d` | `m6-kolejka` | M6.2 | `queue_insert` / `queue_play_next` / `queue_remove` / `queue_move`, `resync_next()`, migration 7 and the `daemon/queue_store.c` thread, `controller_restore` ("parked"), `apollonctl queue` |
| `ba2ffff` | `m6-playlisty-gui` | M6.3 | `playlist_model.c`, `playlists_view.c`, `playlist_view.c`, `playlist_row.c`, `playlist_cover.c` (the mosaic in a snapshot), `gui_send.h` |
| `a8862bb` | `m6-menu-kontekstowe` | M6.4 | `track_actions.c`, `context_menu.c`, `track_menu_logic.c`, `list_drag.c`, `track_drag.c` (`ApollonTrackDrag`), `gui_send_uris` + `protocol_uri_batch`, a small toast |
| `26bdfef` | `m6-panel-kolejki` | M6.5 | `queue_model.c` (`ApollonQueue`), `queue_panel.c`, `queue_logic.c`, the `queue_version` guard, `queue_remove` by range, `next` in `queue_list` |
| `8910b8c` | `m6-wyszukiwanie` | M6.6 | `search_all()` and tiers in `common/search.c`, `search_model.c`, `search_view.c`, `card_row.c`, the playlist card split out of `playlists_view.c` |
| `8072b8b` | `m6-m3u` | M6.7 | `common/m3u.c`, `client-gtk/playlist_io.c`, "outside the library" in `playlist_read`, export in `playlist_view.c` |

### Design decisions that stay for longer

- **Playlists hold URIs, not `track_id`.** Without a foreign key to `tracks`: the scanner doesn't touch them, an item without a
  track is unavailable and comes back by itself after a scan (with the same `playlist_items.id`). The identity of an item is
  `playlist_items.id` — the same track can be on a playlist several times.
- **One rule for canonical URIs** (`common/uri.c`) for folders, the scanner, `playlist_add`, `queue_add` / `queue_replace` and M3U
  import; the daemon adds the library's spelling of letter case (`library_canonical_uris`).
- **The controller plans the queue write, it doesn't write.** `persist()` hands over a copy through the `save` callback; the
  `queue_store` thread writes it with its own RW connection (contents 2 s after the last change, state at once, position every
  10 s).
- **A restored queue is "parked"** — for the daemon's lifecycle rules that isn't playback until something plays (otherwise a daemon
  started by `apollonctl` would live forever).
- **Queue editing from the GUI counts absolute positions and sends `queue_version`.** With a different version the daemon answers
  `conflict` and changes nothing. A track change alters neither the version nor the positions, so a drag carries (version, from,
  count) from the moment it started, and `queue_logic_drop` decides on dropping.
- **One menu, the target copied on opening.** Views only describe the target (`track_target`); the actions are in a single `track`
  group on the window (`track_actions.c`); row recycling doesn't affect an open menu.
- **Dragging only with our own type** `ApollonTrackDrag` (without text) — text fields and other programs don't accept it.
- **Long URI lists in parts** < 768 KiB (`gui_send_uris`, `protocol_uri_batch` shared with apollonctl); the order of the result is
  as with a single command.
- **Search in the GUI reads the database itself** (`search_all`, one snapshot), with the tiers in C on the folded fields of the
  whole track; the memory of names and plays is refreshed by `PRAGMA data_version`. The results screen is a `view_stack` page, not a
  filter.
- **"Outside the library" without a schema change** — `playlist_read` recognizes an item that isn't in `tracks` but whose file
  exists (a disk check in a worker thread). The title from the file name (the user's decision: no `#EXTINF` in the database).

### The user's corrections to the plans

- **M6.3:** after the first manual trial, neither dragging nor Shift/Ctrl selection worked; the cause was GTK 4.18 selecting on
  release of the button (CLAUDE.md, „Playlisty w GUI”).
- **M6.4:** toasts about adding to the queue/playlist should be clearly smaller (a small toast: title 13 px).
- **M6.5:**
  - two side panels at once: below ~1180 px (content ≥ 600 px) the queue is an overlay, a second breakpoint in `window.ui`, a test
    in `queue-panel`;
  - with the panel opened from `gui.ini` the queue is fetched only after the first frame; `gui-startup-perf` with a queue of 10,000
    without a slower startup;
  - a small toast, but "Undo" with a click area ≥ 32 px;
  - "Undo" also after removing more than one track.
- **M6.6:**
  - Enter in the field with a query in progress: the query at once, and the result of the full phrase plays (a request number);
  - the tier of multi-word queries computed on the whole track ("radiohead creep", "creep radiohead", "pink floyd" → the artist);
  - matching in the middle of a word only from 3 characters;
  - open results refresh after a scan and a playlist change without losing the scroll position and focus.
- **M6.7:** an item from outside the library with the title from the file name (without a migration for `#EXTINF`).

### Bugs found during the work that are worth remembering

- **GTK 4.18 changes a row's selection on RELEASE** of the button, and `GtkDragSource` takes over the sequence — hence the shared
  `list_drag.c` (the selection survives the start of a drag).
- **`GtkSliceListModel::set_offset` reports a change of the whole** — all rows are rebuilt, and GTK 4.18 crashed on a scrolled list.
  The tail of the queue is our own `ApollonQueueTail`.
- **A `GtkPopoverMenu` with its parent in a row** disappeared with recycling — the menu has its parent in the window and is detached
  in idle after "closed"; `track_actions_detach` in the window's dispose (otherwise "Finalizing … still has children").
- **`bm25` for a single letter** cost about 55 ms on 20,000 tracks — short phrases go through FTS5 without ranking, matches in the
  title first.
- **`ApollonSquare` in the top result card** gave a GTK warning (min > natural size; fatal in tests) — the cover has a fixed size
  from CSS.
- **`g_signal_handlers_block_by_func` with a function pointer** breaks `-Wpedantic`; we use remembered handler ids.
- **`strchr` with a code point > 127** truncates the character to a byte ("ż" U+017C → `|`) — the export file name turned Polish
  letters into `_`.
- **The window already had a drop target for files** (a folder for the library) — M3U import uses the same target instead of adding a
  second one.

### Performance

| Measurement (build-rel) | Result | Threshold |
| --- | --- | --- |
| `queue-store-perf`: writing 10,000 items (the worst of 5) | 51.7 ms | 100 ms |
| `queue-store-perf`: startup with 10,000 items (read / until the first status) | 3.2 ms / 6.9 ms | — |
| `search-perf`: `search_all`, 20,000 tracks, 50,000 plays, the worst median | 27.2 ms („wykonawca morze 12”) | 50 ms |
| `search-perf`: „a” / „łódź” / „rze” | 15.3 / 10.8 / 2.3 ms | 50 ms |
| `search-perf`: `search_warm` (memory of names and plays) | 87.5 ms (once, in the background) | — |

`gui-startup-perf` got a variant with the queue panel opened from `gui.ini` and a queue of 10,000
(`APOLLON_STARTUP_TRACE_QUEUE`) — "ready" isn't worse than in M4.8, because the queue arrives after the first frame.

---

## 3. Environment and building

Unchanged from M5. New test variables: `APOLLON_QUEUE_MEMORY=off` (meson.build — the tests share `APOLLON_DB`; only the
`apollond-ipc` tests turn the queue memory on, on their own database).

---

## 4. Repository structure (new in M6)

| File | Role |
| --- | --- |
| `common/uri.c` | canonical paths and `local:` URIs |
| `common/playlist_read.c` | reading playlists for the GUI and apollonctl (mosaic, unavailable, outside the library) |
| `common/m3u.c` | reading and writing M3U/M3U8 (encodings, `#EXTINF`, paths, file name) |
| `common/search.c` (+`search_all`) | global search with tiers and a memory of names/plays |
| `daemon/queue_store.c` | the thread that writes and reads the queue (migration 7) |
| `daemon/queue.c`, `controller.c` (+editing) | inserting, "play next", removing, moving, `resync_next()`, `controller_restore` |
| `client-gtk/playlist_model.c` | `ApollonPlaylists` and page items, merging by id |
| `client-gtk/playlists_view.c`, `playlist_view.c`, `playlist_row.c`, `playlist_cover.c` | the Playlists view, playlist page, row, mosaic |
| `client-gtk/gui_send.c` | sending commands from views (`gui_sender`), `gui_send_uris` in parts |
| `client-gtk/track_actions.c`, `context_menu.c`, `track_menu_logic.c` | the track and album context menu |
| `client-gtk/list_drag.c`, `track_drag.c` | dragging (`ApollonTrackDrag`), insertion line, auto-scroll |
| `client-gtk/queue_model.c`, `queue_panel.c`, `queue_logic.c` | the queue panel, editing with `queue_version`, undo |
| `client-gtk/search_model.c`, `search_view.c`, `card_row.c` | search: the model (GTask, request number), the "Results" view, a row of cards |
| `client-gtk/playlist_io.c` | M3U import/export in a GTask, import = `playlist_create` + `gui_send_uris` |

---

## 5. Module specification

### 5.1 Playlists

- Only the daemon writes: `db_playlist_*` in `daemon/db.c` through the `playlist_*` commands (`daemon/library.c`), each in a
  `BEGIN IMMEDIATE`; under `db_lock`, `playlists_changed` goes out **before** the response (version = a counter of the process).
- `db.c` takes care of `position` 0…n−1 (the index is deliberately without `UNIQUE`).
- GUI: `ApollonPlaylists` (the list in a GTask, one following request) and page items merged by id (the same objects,
  `notify::revision`). Reordering is optimistic; as long as there are `playlist_move` commands without a response, the result of a
  read is put aside, and an error = reading again.
- An unavailable item (not in `tracks` and no file) — greyed out, doesn't play. An item outside the library (not in `tracks`, the
  file is there) — the title from the file name, "Outside the library", plays.

### 5.2 Queue

- Editing in `daemon/queue.c` and `controller.c`; after every change `resync_next()` compares the prepared next track (gapless) with
  what stands after the current one. Removing the current one: `close_track` before `queue_remove`, then the next one starts.
- `queue_version` grows only when the contents change; `queue_insert`, `queue_remove` (the range `from`/`count`) and `queue_move`
  accept the version as a guard (`conflict`).
- Memory: at startup the daemon reads the queue (`queue_store_new`) and calls `controller_restore` after opening the overlay; the
  shutdown order: `controller_free` before `queue_store_free`.
- GUI: one `ApollonQueue` (app.c) for the panel and Now playing; undoing a removal = `queue_insert` of the pieces in ascending order
  from `next` (`queue_logic_undo_plan`).

### 5.3 Search

- `search_all(s, phrase, limits, out)` — one read transaction; candidate tracks from FTS5 (a phrase < 3 characters without `bm25`)
  and `instr()` (from 3 characters); albums and artists from the memory of folded names; playlists by name.
- Tier: EXACT (phrase = title, "artist title", "title artist"), WORD_PREFIX (every word of the phrase is the beginning of a word in
  some field), INFIX. Order: tier, plays, name, id. Top result: tier, plays, with a tie artist > album > track > playlist.
- GUI: `ApollonSearch` (GTask, request number, a runner replaceable in tests), a delay of 100 ms in `GtkSearchEntry`. Window: the
  "search" page, the list of views without a selection, Esc returns to the remembered view, `gui.ini` never stores "search".

### 5.4 M3U

- Reading: a UTF-8 / UTF-16 BOM, valid UTF-8, otherwise CP1250; `#EXTINF`, `#PLAYLIST`; `\` is a separator on every system;
  „\Muzyka\a.flac” takes the drive of the .m3u file; http(s) and „C:plik” are skipped and counted.
- Import: `m3u_import_file` → `playlist_create` (the name from `#PLAYLIST` or the file) → `playlist_add` in parts; a toast with a
  summary. Entry points: the button in the sidebar and a file dropped on the window (the same target as folders).
- Export: a "Relative paths" dialog (the choice is remembered until the end of the session) → a save dialog with the name from
  `m3u_file_name` → writing in a GTask; `#EXTINF` only for tracks from the library; a relative path only with a common root.

### 5.5 Protocol

New commands: `playlist_create`, `playlist_rename`, `playlist_set_description`, `playlist_delete`, `playlist_add`,
`playlist_remove`, `playlist_move`, `queue_insert`, `queue_play_next`, `queue_remove`, `queue_move`; the event
`playlists_changed`; the field `next` in `queue_list`; the error `conflict`. The examples in PROTOCOL.md are pasted into
`tests/test_protocol.c`.

---

## 6. Tests

New and changed in M6:

| Meson test | What it checks |
| --- | --- |
| `playlists` | `db_playlist_*`, reading, the mosaic, canonical URIs, "outside the library" items |
| `db`, `scanner` | migrations 6 and 7; unavailable items and their return after a scan |
| `protocol`, `apollond-ipc`, `integracja`, `controller` | the new commands, the order of events, `conflict`, queue memory after a daemon restart |
| `queue-store` (+`queue-store-perf`) | writing and reading the queue, write delays, 10,000 items |
| `gapless` | gapless after `queue_move` / `queue_remove` |
| `apollonctl` | `playlist`, `queue insert/next/rm/mv`, "outside the library" |
| `playlist-model`, `playlist-view` | merging by id, the mosaic with 0/1/4 albums, unavailable ones don't play, dragging → `playlist_move`, Alt+↑/↓, row recycling |
| `gui-send`, `track-menu-logic`, `track-menu` | parts < 768 KiB, menu items in every place, multiple selection, duplicates, dragging onto a playlist |
| `queue-logic`, `queue-panel` | toggling, width/overlay, indexes after a track change during dragging, Clear + Undo |
| `search` (+`search-perf`) | ranking, Polish characters both ways, multi-word phrases, limits |
| `search-view` | Esc returns with the stack untouched, fast typing, Enter at once, ↓/↑, the menu, no results, refreshing without losing focus |
| `m3u` | encodings (UTF-8, BOM, CP1250 with „ąęł”, UTF-16), paths, http, missing files, writing, an export → import round trip, file names |
| `playlist-m3u` | import in the window, the toast, a row outside the library plays, dropping files, the export dialog, an export → import round trip |
| `ui-text` | new texts with counts |

The tests can't do real dragging with the mouse or `GtkFileDialog` windows (OLE `DoDragDrop` reads the physical button); they emit
"prepare" / "drop" and call the functions that run after a file has been chosen.

---

## 7. What wasn't checked, and known limitations

**To be checked by hand by the user** (the lists from the steps):

- dragging with the mouse in a playlist, in the queue panel and from search results (also onto a playlist in the sidebar and into the
  queue);
- an .m3u file dragged from Explorer (OLE), real old .m3u files from Winamp/foobar2000 in CP1250, opening an export in another
  player;
- the look: the "Top result" card, rows of cards when narrowing, the small toast with "Undo", an "Outside the library" row;
- the queue after a daemon restart with a real sound card (paused at the remembered place).

**Never run:** the `platform/posix/` layer (still not compiled), a HiDPI screen > 2×.

**Known limitations:**

- http(s) addresses from M3U aren't imported (streams — together with M9).
- UNC paths (`\\serwer\udział`) don't work: `uri_path_normalize` collapses the double slash (the same rule as library folders).
- `apollonctl` has no M3U import or export.
- The "Relative paths" choice isn't saved in `gui.ini`.
- Shuffle and Repeat are still inactive (daemon modes — later).

---

## 8. State of git

- The branches `m6-playlisty` → `m6-kolejka` → `m6-playlisty-gui` → `m6-menu-kontekstowe` → `m6-panel-kolejki` →
  `m6-wyszukiwanie` → `m6-m3u` form a linear history from M5. After the cycle was closed, `main` was moved (fast-forward) to the end
  of M6 and pushed to `origin`.
- Commits in Polish, `M6.x: opis` (description), with a `Co-Authored-By` footer.

---

## 9. What's next: M7 — themes and a polished look

The steps from `ROADMAP.md`:
1. A theme system: CSS files in `%APPDATA%\apollon\themes\`, a choice in the settings, reloading without a restart.
2. The accent color from the album cover (dominant color, contrast check).
3. The blurred cover as the background of Now playing.
4. Transition animations between views and hover effects.
5. Built-in themes: dark, light, OLED black.
6. A libadwaita settings window.

What matters for M7 in the current code:

- **Only `client-gtk/theme.c` changes the accent** (`gui_theme_set_dynamic`, an APPLICATION+1 provider with
  `:root { --accent; --glow-2 }`). The new M6 widgets (result cards, the small toast, the insertion line, `.drop-target`, "outside the
  library" rows) take their colors from the palette variables, so they will follow the theme and the accent, provided the themes
  override the same `:root` variables.
- **The glow** (`glow.c`) already has two layers and a 600 ms crossfade — M7 will freeze the colors of the old layer. Compute the
  blurred cover once per track, not with a filter in every frame (CLAUDE.md, „Płynność GUI”).
- **Measure animations, don't assume:** `transform` in `@keyframes` forces layout (in a `GtkColumnView` — of all rows); switching views
  in the sidebar is deliberately without a crossfade today. `gui-frames-perf` before and after.
- **Settings** are in `gui.ini` today (`[window]`, `[player]`, `[mini]`, `[notifications]`, the queue panel). The settings window
  writes through `gui_settings_*` with merging writes (load → its own fields → save), as the two windows do today. A good candidate for
  the settings: the "Relative paths" choice of M3U export.
