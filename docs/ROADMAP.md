# apollon — roadmap

**English** · [Polski](ROADMAP.pl.md)

Checklist of the steps from `docs/SPEC.md`. Work only on the current step and tick it off when it is done.

## M0 — Preparation and skeleton

- [x] 1. Directory structure, `meson.build`, `.clang-format`, `.gitignore`.
- [x] 2. `docs/ROADMAP.md` with a checklist of steps (Claude ticks off progress in it).
- [x] 3. Minimal `apollond` and `apollonctl` that print their version, plus one test.
- [x] 4. yyjson as a Meson subproject (wrap), so as not to depend on a system package.

## M1 — Playback from the terminal

- [x] 1. Decoder interface (`decoder.h`: open, read frames, seek, format) and a FLAC decoder on libFLAC. A test that decodes a generated file.
- [x] 2. MP3 decoder on libmpg123 behind the same interface.
- [x] 3. Lock-free ring buffer (single producer, single consumer) with tests, including a multithreaded one.
- [x] 4. Audio output on miniaudio (WASAPI) behind the `output.h` interface, and a "null" output for tests.
- [x] 5. Decoding thread: decoder → ring buffer → output. Pause, resume, seek.
- [x] 6. Opening files through GLib (UTF-8 paths), checked on a file with Polish characters in its name.

## M2 — Daemon, IPC and queue

- [x] 1. Protocol in `common/protocol.h` and its description in `docs/PROTOCOL.md`. Commands: hello, play, pause, resume, stop, next, prev, seek, set_volume, queue_add, queue_clear, status, quit. Events: state_changed, track_changed, position, volume_changed.
- [x] 2. IPC server: transport in the platform layer (`platform/ipc.h`; on Windows the named pipe `\\.\pipe\apollon-<user name>`, for the current user only), sessions in `daemon/ipc_server.c` (a reading and a writing thread per client), a single instance, daemon shutdown rules in `daemon/lifecycle.c`.
- [x] 3. Queue and playback state in the controller (`daemon/controller.c`: one thread owns the state, commands arrive through a message queue; `daemon/queue.c`; volume with a ramp in `player`; a counter of the time actually listened to, for M3.6).
- [x] 4. `apollonctl` with the commands `play`, `add`, `pause`, `resume`, `stop`, `next`, `prev`, `seek` (also relative), `volume`, `status`, `quit` and `watch` (prints events live); it starts apollond by itself for `play`, `add` and `watch`.
- [x] 5. Gapless: the next track is opened and buffered before the current one ends (same sample rate and channel count; otherwise the transition reopens the output).
- [x] 6. apollond built as a program without a console window; apollonctl as an ordinary console program. Log in `%LOCALAPPDATA%\apollon\logs` with rotation, `--console` for debugging.
- [x] 7. Integration test: starts the daemon with the "null" output and controls it through apollonctl.

## M3 — Library

- [x] 1. SQLite schema with migrations (`schema_version` table).
- [x] 2. Scanner in a separate thread: recursive walk of the music directory, tags and covers through libavformat.
  - [x] Tag module `daemon/tags.c` (path → metadata, no database or threads).
  - [x] Scanner `daemon/scanner.c` (its own thread and database connection, batches in transactions, cancellation) and the `library_*` commands in the protocol (`daemon/library.c`, `apollonctl library`).
- [x] 3. A rescan covers only changed files (mtime) and removes missing ones.
- [x] 4. Covers: embedded or from a file in the album directory, deduplicated by SHA-1, 256/512/1024 thumbnails in `%LOCALAPPDATA%\apollon\covers\` (`daemon/covers.c`, FFmpeg), album cover from the first track (migration 2).
- [x] 5. FTS5 index and the commands `apollonctl scan` and `apollonctl search`.
  - [x] `apollonctl scan` (with a progress bar) — together with step 3.
- [x] 6. Play history: the `plays` table, written by the controller when a track ends, is skipped or is stopped. Collecting starts now, so that there are many months of history by the time the stats view is built in M11.

## M4 — GUI: window, library, playback

Before you start: mockups of the main window in `docs/mockups/`.

- [x] 1. AdwApplication skeleton, IPC client in the GLib loop, automatic daemon startup when it isn't running.
- [x] 2. The `client-gtk/data/style.css` stylesheet from day one: only CSS classes in C, so that the themes from M7 work without rework. (Together with the window layout, sidebar, bar skeleton, glow and gui.ini.)
- [x] 3. Sidebar (Albums, Artists, Tracks, Playlists) and the album grid (GtkGridView) with thumbnails. (The sidebar was in step 2; here: reading the library, models, a grid with covers, the empty state, adding a folder and scanning, the `queue_replace` and `library_scan_cancel` commands.)
- [x] 4. Album view and track list (GtkColumnView) with sorting by column. (Also: AdwNavigationView navigation in Albums and Artists, the Artists grid with its sort orders, the artist page, the Tracks filter, "playing now" row states, Shuffle and Add to queue.)
- [x] 5. Bottom playback bar: cover, title, buttons, position slider, volume. (Also: state only from the daemon, an offline bar when there is no connection, the shortcuts Space / Ctrl+←→ / Ctrl+F, Mute remembered in gui.ini, glow crossfade on track change, the volume curve (volume/100)³ in the daemon. Shuffle and Repeat wait disabled for modes in the daemon; the queue button — M4.6.)
- [x] 6. Now playing view with a large cover. (Also: the `queue_list` command, paginated with a byte limit per page, and the `queue_changed` event with `queue_version`; the NOW / UP NEXT queue panel with double-click → `play {index}`; controls shared with the bar (ApollonPlaybackControls); a stronger glow and scrim; Esc / Collapse / Ctrl+F. The Lyrics toggle is disabled until M8.)
- [x] 7. GUI smoothness (≥ 45 fps while scrolling and animating, at the user's request after M4.6): frame measurement (APOLLON_FRAME_STATS, gui-frames-perf), cards and table without layout recalculation while scrolling, smoothed mouse wheel, "playing now" bars without layout, automatic cover budget, the window's black frame (region), the dot between artist and year in the album view. Results: docs/M4 cycle.md "GUI smoothness".
- [x] 8. Halo of the playing album and fast GUI startup (at the user's request after M4.7): the "Now playing" badge replaced with a "halo from the record" (ApollonHalo), the daemon starts together with the GUI (handle_local_options), daemon readiness through a named event instead of polling, a 15 s startup grace period in the lifecycle, scanner and history without migrations (db_open_current), fonts without run-time registration (Inter as a system font, Segoe UI Variable as the fallback), sort keys in the reading thread, a single library merge at startup, Artists and Tracks attached when first shown. Start to the first frame with a library: ~10 s → ~2.5 s. Results: docs/M4 cycle.md "GUI startup".

## M5 — Windows integration and mini player

- [x] 1. Global media keys: play/pause, next, previous. Done together with step 2: Windows itself routes the keys to apollon through the SMTC session, without hooks or RegisterHotKey.
- [x] 2. SMTC: apollon in the Windows media overlay, with title and cover. Resolution: raw COM/WinRT in C (the mingw-w64 headers have C interfaces), in the daemon (hidden window + GetForWindow), so it works without the GUI window. Also done early from M10: VERSIONINFO and icon in apollond, apollon and apollonctl.
- [x] 3. Mini player as a client mode: `apollon --mini`, a small window with the cover and buttons. A second window in the apollon process (ApollonMiniWindow), switched with Ctrl+M and a button on the bar; `--mini` without reading the library (starts ~0.7 s faster than the main window).
- [x] 4. System notification on track change (can be turned off in settings). A toast through raw WinRT in C in the GUI (GNotification from GLib has only a stub on Windows); the AppUserModelID is registered in HKCU with the first notification. Only when no apollon window has focus, and not after a click inside apollon; `[notifications] enabled` in gui.ini (the switch in settings: M7).

## M6 — Playlists, queue and search

- [x] 1. Playlists in the daemon: database tables (migration 6), IPC commands for editing them, the `playlists_changed` event, `apollonctl playlist`. Playlists hold URIs (an item without a file in the library is unavailable and comes back by itself after a scan); the daemon brings `local:` URIs to the scanner's canonical form (`common/uri.c`), also in `queue_add`/`queue_replace`.
- [x] 2. Queue in the daemon: inserting anywhere, "play next", removing and reordering items, and remembering the queue after a restart. The commands `queue_insert`, `queue_play_next`, `queue_remove`, `queue_move` (gapless always consistent with the queue), `apollonctl queue`; the queue in the database (migration 7), paused at the remembered position after startup.
- [x] 3. Playlists in the GUI, a view like in Spotify: a header with a cover mosaic, a track list, reordering by dragging. A panel with the list of playlists and "+", the Playlists view (card grid), the playlist page (rename in place, Play/Shuffle, deletion with confirmation), unavailable items greyed out, dragging with an insertion line and auto-scroll, Alt+↑/↓, Delete.
- [x] 4. Track and album context menu: add to playlist, play next, add to queue. One menu (right-click, Shift+F10, the Menu key, "…" in a row) in the album, Tracks, playlist and queue and on the album card; multiple selection (Ctrl/Shift+click, Ctrl+A); dragging tracks and albums onto a playlist in the panel (own type `ApollonTrackDrag`); a submenu with the 10 most recently changed playlists + "New playlist…" + "All playlists…" (a dialog with search); a duplicates dialog; toasts with plural forms; long uri lists split into parts < 768 KiB (`gui_send_uris`, also "Play album").
- [x] 5. Queue panel with reordering. The right column of the window (a button on the bar, Ctrl+Q; quit is Ctrl+Shift+Q; state in gui.ini; an overlay below 1180 px), the same `ApollonQueuePanel` as in Now playing on a single `ApollonQueue`; the sections "Next in queue" / "Up next" (the `next` field in `queue_list`); dragging, Alt+↑/↓, Delete, "Remove from queue", "Clear" with "Undo"; dropping from the library = `queue_insert`; the `queue_version` guard in `queue_insert`/`queue_remove`/`queue_move` (`conflict`), `queue_remove` by a `from`/`count` range.
- [x] 6. Global search with a keyboard shortcut and live results. The field in the panel (Ctrl+F) opens the "Results" view (Esc goes back, navigation stacks untouched): the top result, 5 tracks with "Show all", a row of albums, a row of artists, playlists, and a "no results" message for the phrase. `search_all()` in `common/search.c`: one snapshot, tiers exact > start of word > middle of word (from 3 characters), tie → plays; multi-word phrases match across the whole track ("radiohead creep"). GTask with a request number, 100 ms delay, Enter plays the result of the full phrase; ↓/↑ between the field and the results, context menu and dragging from the results; refresh after a scan and playlist changes without losing focus. < 50 ms for 20,000 tracks (search-perf).
- [x] 7. M3U playlist import and export. `common/m3u.c`: M3U8 (UTF-8, BOM), old .m3u in CP1250, UTF-16 with a BOM; `#EXTINF`, `#PLAYLIST`, absolute and relative paths, with \ and /, `file:///`; http(s) addresses skipped and counted. Import from the panel and by dropping a file on the window (playlist_create + playlist_add, a toast with a summary); files from outside the library play as "outside the library" (disk check in `playlist_read`), missing ones are unavailable. Export from the playlist's "…": relative or absolute paths, `#EXTINF` from the library, a default file name without characters that Windows forbids.
- [x] 8. Custom playlist cover (at the user's request after M7): a click on the cover or "…" → "Change cover…" (JPEG, PNG), "Remove custom cover" brings the mosaic back. The `playlist_set_cover` command, `playlists.cover_id` (migration 9), thumbnails like track covers; visible in the panel, on cards, in search results and on the playlist page.

## M7 — Themes and a polished look

- [x] 1. Theme system: CSS files in `%APPDATA%\apollon\themes\`, chosen in settings, reloaded without a restart. A theme = a CSS file with a header (name, author, base, dynamic_accent) that overrides tokens; tokens split by role (play_bg, focus_ring, scrim_cover/scrim_view, glow opacities…), color literals only in the token block (audited in a test), libadwaita variables derived from tokens. The built-in Dark (`data/themes/ciemny.css`), custom themes from the directory with a GFileMonitor (reload after 300 ms, an error = a toast with the line and the previous version), `[appearance] theme` in gui.ini, `apollon --theme` and `app.set-theme`; after a change the accent from the cover is fitted to the new backgrounds without another analysis. Choosing in the settings window — M7.6. docs/THEMES.md.
- [x] 2. Accent color from the album cover (dominant color, with a check of text contrast). `client-gtk/cover_colors.c` (no GTK): a sample of the 256 thumbnail in OKLab without near-white, near-black and grey pixels, k-means with 6 clusters; accent = share × saturation, glow_2 = a cluster whose hue differs by ≥ 60° (or the accent shifted by 60°). The accent's lightness is fitted in OKLab at a constant hue to a contrast of ≥ 4.5:1 against the theme's backgrounds (read from the stylesheet, not constants), on_accent black/white; a grey cover → the theme's accent. `ApollonCoverTheme` (background thread, LRU 64 keyed by cover hash) changes the CSS provider once per color change; the glow crossfades for 600 ms with the old colors frozen (`glow > .previous`), only when the colors differ. Pause/stop keep the colors, the mini player gets the same ones. `[appearance] dynamic_accent` in gui.ini.
- [x] 3. Blurred cover as the background of Now playing. The thumbnail reduced to 48 px and blurred once (box blur 3×, CPU, in the same task as the palette), lightness toned down to the theme's background; `ApollonBackdrop` stretches it with a linear filter under a scrim, 600 ms crossfade, without the GSK blur filter.
- [x] 4. Transition animations between views and hover effects. The cover from the bar grows into the large one when Now playing opens (250 ms, `ApollonCoverFlight` + `ApollonPageFade`), 150 ms hovers (audited in the gtk-css test), one style of empty states (`ApollonEmptyState`), a focus ring on every element (the `focus` test), a review against the mockups in three themes.
- [x] 5. A few built-in themes, e.g. dark, light and OLED black. Light (`data/themes/jasny.css`, default accent dark amber #954B00) and OLED Black (`oled.css`) in the GResource, Automatic (`auto`) = Dark/Light following the Windows mode live (AdwStyleManager:dark with color-scheme DEFAULT, no platform/ code). The theme-contrast test computes the WCAG thresholds from the values in the theme files; contact sheets of screenshots come from `tests/theme_shots.c`. Table of values in DESIGN §2.
- [x] 6. libadwaita settings window. `AdwPreferencesDialog` (Ctrl+, and a button at the bottom of the sidebar): Appearance (theme thumbnails drawn from tokens, colors from the cover, animations following Windows), Library (folders, scan), Playback, Notifications, Shortcuts (from the `shortcuts.c` table, which registers them), About (licenses from docs/THIRD_PARTY.md). Daemon settings: `settings_get` / `settings_set`, `audio_devices`, `settings_changed` (migration 8) — the "Previous" threshold, queue memory, the output device switched during playback; a device that disappears = the system default.

## M8 — Lyrics and ReplayGain

- [x] 1. .lrc file parser and reading the LYRICS tag. No GUI. `common/lrc.c` (repeated timestamps, offset, word timestamps kept in the structure, encodings shared with M3U: `common/text_encoding.c`); the daemon reads the lyrics on demand, not the scanner (`daemon/lyrics.c`: an `.lrc` next to the track, then `LYRICS` / `UNSYNCEDLYRICS` / USLT, an LRU of 32 tracks invalidated when the files change); the `lyrics_get` command, `apollonctl lyrics`. ID3 SYLT skipped.
- [x] 2. A lyrics view that scrolls in time with the track; clicking a line seeks the track to it. The "Lyrics" panel in Now playing (`lyrics_view.c`, the choice kept in gui.ini) and a button on the bar; the clock between position events and line selection without GTK (`lyrics_logic.c`), fetching and memory (`lyrics_fetch.c`), a ±0.5 s correction per track (`lyrics_offsets.c`, `lyrics-offsets.tsv`). `lyrics_get` goes through the GUI's second, "slow" connection (ipc_async with the transient role, no events, opened lazily for the first lyrics, closed when the main one disconnects) — otherwise a sleeping or network disk would hold up pause and `next`; M8.4 will use the same connection.
- [x] 3. ReplayGain from tags, in track and album mode. The modes `off` / `track` / `album` / `auto` (the default: album when a neighbor in the queue is from the same one), preamp, a separate gain for untagged files and limiting by peak level (`daemon/replaygain.c`); the change between tracks exactly at the boundary, setting changes at once (`player_set_gains`); `replaygain_db` / `replaygain_mode` in `track`, the `replaygain_changed` event; migration 10 and a one-time re-read of the ReplayGain tags alone. ReplayGain in APEv2 and in the LAME header skipped.
- [x] 4. Optional: downloading missing lyrics from LRCLIB with a cache. On by default (`lyrics_online`, since the fixes after M11.3; the daemon downloads after 2 s of playback, without opening the panel; `lyrics_save_lrc` also writes an `.lrc`), and the button in the lyrics panel always works. `daemon/http.c` (libcurl, its own thread; M9 will use it too) and `daemon/lrclib.c`: only the exact `/api/get`, at most once per playback and 2 s after a track change, 429/503 with `Retry-After`, "not there" remembered for 14 days, cache in `%LOCALAPPDATA%\apollon\lyrics`. The `lyrics_changed` event, the `lyrics_save` command (never overwrites), `apollonctl lyrics --online`.
- [x] 5. Shuffle and Repeat modes (off / all / one track) in the daemon, `apollonctl` (`shuffle`, `repeat`), the Windows overlay and the GUI (bar, Now playing, mini player, Ctrl+S / Ctrl+R). Shuffling changes the queue, and the daemon remembers the original order: turning it off restores it, and "Next in queue" plays before the rest. Repeats and a new round without a gap, each as a separate play. The commands `set_shuffle` and `set_repeat`, the `modes_changed` event, `"shuffle"` in `queue_replace` (the "Shuffle" button of an album and playlist) and `"mix"` in `queue_insert`; migration 11, the modes come back after a restart.

## M9 — Network server (Subsonic)

- [ ] 1. The source interface separated so that `local` is just one of the implementations.
- [ ] 2. OpenSubsonic API client: login, browsing, search, stream. libcurl (`daemon/http.c`, M8.4) and `platform/credentials.h` for passwords (M12.7) are already there.
- [ ] 3. FLAC streaming with buffering, decoded the same way as local files.
- [ ] 4. Tracks from the server on the same playlists as local ones.
- [ ] 5. Server configuration in settings.

## M10 — Windows installer (0.9.0, done)

- [x] 1. A script that collects apollon.exe, apollond.exe and apollonctl.exe together with all the DLLs they need from MSYS2 (GTK, GLib, FFmpeg) and the GTK resources (icons, schemas). Make the first version right after M4. (M10.1: `tools/make_dist.py`, `tools/check_dist.ps1`, docs/RELEASE.md; version 0.9.0.)
- [x] 2. Application icon and version information in the .exe files. (Done in M5.1.)
- [x] 3. An installer (e.g. Inno Setup) with a Start menu shortcut and an uninstaller. The installer installs Inter (third_party/inter) for the current user: a file in %LOCALAPPDATA%\Microsoft\Windows\Fonts and an entry in HKCU\Software\Microsoft\Windows NT\CurrentVersion\Fonts; the uninstaller removes both. The application itself doesn't install fonts (docs/M4 cycle.md "GUI startup"). The Start menu shortcut must have the AppUserModelID `io.github.sp3c_trum.Apollon` (Inno Setup: `AppUserModelID` in [Icons]), otherwise the pinned icon and the window are two items on the taskbar; the uninstaller also removes the jump list (`platform_jump_list_delete`). (M10.3: `installer/apollon.iss`, `tools/make_installer.py`, `tools/check_installer.py`, `tools/test_installer.ps1`, docs/RELEASE.md. Inter only if it wasn't there; no digital signature.)
- [x] 1a. GTK 4 and libadwaita translation catalogs for Polish: `share/locale/pl/LC_MESSAGES/gtk40.mo` and `libadwaita.mo` next to `apollon.mo` (nothing for `en`: English is built in). Without them, file choosers and GTK buttons are in English even in a Polish apollon. Checked in M12.8: GTK looks for the catalog relative to its DLL and in the build loads it from MSYS2; libadwaita has `/clang64/share/locale` hard-coded, so apollon points it at GTK's directory (`platform_bind_library_catalogs`, the settings-dialog test).
- [x] 3a. AcoustID application key (M12.7): the package has it in `share/apollon/keys.ini` (`make_dist.py --acoustid-keys`, M10.1), so the installer just copies the file. The uninstaller asks whether to remove the `apollon/acoustid-user` entry from Credential Manager. (M10.3: together with the other data, in one question.)
- [x] 4. Optional: a portable ZIP version and file associations for .flac and .mp3 (the uninstaller then removes them: `installer/apollon.iss`). (M10.4: `apollon <file, folder, playlist>…`, dropping audio on the window, "Open with" without taking over the default application, `portable.ini` and `common/paths.c`, `tools/check_portable.ps1`; docs/RELEASE.md.)
- [x] 5. Release 0.9.0: `CHANGELOG.md`, the full run from docs/RELEASE.md, a README with installation and screenshots in both themes. (M10.5.)
- [x] 1b. Licenses before the public release: FFmpeg from MSYS2 stays, so the packages are as a whole subject to GPL-3.0; a complete set of license texts and source addresses in `share/licenses`. (docs/THIRD_PARTY.md.)

## M11 — Stats and year in review

- [x] 1. A module of statistical queries with tests on a generated history: total listening time, top tracks, albums and artists, in any period (week, month, year, all time). (common/stats, `apollonctl stats`, tests/gen_plays; definitions: DATABASE.md "Stats".)
- [x] 2. "Stats" view in the GUI: period selection, counters, rankings with covers, a chart of listening time on consecutive days. (client-gtk/stats_view, stats_model, stats_logic, bar_chart; DESIGN.md §7 "Stats".)
- [x] 3. Habit map: on which days of the week and at what hours you listen the most. (common/stats, client-gtk/heatmap; DESIGN.md §6 "Habit map".)
- [x] 4. Discoveries: tracks and artists played for the first time in the period, the longest streak of days with music. (Definitions: DATABASE.md "Stats".)

(Year in review, export and import from Spotify: the "After 0.9" section, M11.4–M11.6.)

## M12 — Polish and everyday comfort

- [x] 0. Fixes after M8 (from use): the daemon downloads missing lyrics by itself, `lyrics_save_lrc`, "Play" with Shuffle on starts from a random track, a fixed cover size in headers.
- [x] 1. Liked songs: the `likes` table, the `like_add` / `like_remove` commands, a heart next to tracks and in the controls, Ctrl+L, the "Liked songs" playlist.
- [x] 2. Watching music folders: new, changed and deleted files reach the library without a manual scan. Plus recognizing moved files: a file disappeared from one path and appeared at another (in the same scan or watch window) with the same size and tags/fingerprint → the URI is updated in `likes`, `playlist_items`, `queue_items` and `plays` instead of leaving an unavailable item.
- [x] 3. Home page: "Jump back in", recently added, the week, not played in a while and liked; the "Start view" setting.
- [x] 4. Sleep timer and "Stop after the current track": `sleep_set` / `sleep_cancel` in the daemon, `apollonctl sleep`, a moon in Now playing (can be turned off in settings), Ctrl+T, the "Quit apollon after the timer" setting.
- [x] 5. Windows taskbar: buttons under the thumbnail, progress on the icon (can be turned off in settings), a jump list with recently played items and tasks, `apollon --action=…`. (platform/taskbar, platform/jump_list; DESIGN.md §7.)
- [x] 6. Keyboard shortcuts: volume, mute, seeking, views, Now playing, go to the playing track (Ctrl+J), back (Alt+←), new playlist and rename, a cheat sheet (`?`, F1). Everything from the `shortcuts.c` table, the list in the README.
- [x] 7. Identifying and tagging untagged files.
  - [x] Part A: the scanner marks untagged files, the daemon identifies them after consent (Chromaprint, AcoustID, MusicBrainz, Cover Art Archive, with the file name as a fallback), and suggestions wait in `tag_proposals`. A bar, a review window with edits and the AcoustID key in settings. The files don't change. `platform/credentials.h` (Credential Manager) was created here instead of in M9.
  - [x] Part B: writing accepted suggestions to files (TagLib): copy, verification, replacement, a journal in `tag_writes`, "Undo last tagging", a file in use waits, "Write tags to files" (off or a read-only file → tags in the library).
- [x] 8. English version and language following the system: Polish source strings + `po/en.po`, Settings → Appearance → "Language" (Automatic, Polski, English) with a restart that doesn't interrupt playback (`client_handover`), number and date formats by language, daemon errors translated by code (`common/error_text.c`), `apollonctl` in both languages. (DESIGN.md §11.)
- [x] 9. Opus (`.opus`): gapless playback, scanning, tags, covers and volume from R128 tags. Identified tags go only to the library; writing to Ogg files is for later.

## After 0.9

### Ideas for 1.0

Suggestions, not decided yet:

- [ ] Subsonic and Navidrome servers (M9).
- [ ] A digital signature for the programs and the installer (`SIGN_COMMAND` is ready), so that the SmartScreen warning goes away.
- [ ] A notice about a new version, only with consent, because it is one more network connection.
- [ ] Automatic database backup and crash dumps (below) before more people use the program.
- [ ] Faster loading of a long queue: 3000 tracks take 780 ms, in M4.8 it was 172 ms (docs/RELEASE.md "Measurements").
- [ ] Our own trimmed FFmpeg (LGPL): a smaller package without GPL.
- [ ] A trial on a clean Windows 10 and 11 and with a screen reader.

### Later

In no particular order; each item will get its own step when its time comes.

- [ ] Discord Rich Presence.
- [ ] Last.fm scrobbling.
- [ ] M11.4. Year in review: an animated sequence of Wrapped-style cards that can be saved as PNG images.
- [ ] M11.5. Export of stats and history to JSON and CSV from the settings window.
- [ ] M11.6. Optional: history import from Spotify (the "Extended streaming history" file from Spotify's privacy settings), matched to library tracks by title and artist; rows without a match keep just their tags.
- [ ] Automatic database backup.
- [ ] System tray and closing to the tray.
- [ ] "Track properties" window.
- [x] Playing files dropped from Explorer. (M10.4.)
- [ ] Crash dumps.
