# apollon — report on the M5 cycle and current technical specification

**English** · [Polski](M5%20cycle.pl.md)

As of 2026-12-11, commit `36d2b52` (M5.3), branch `m5-powiadomienia`
(not merged into `main` yet).

This document describes **what is actually in the repository** after M5 was closed: how the work went, how the
new parts are built, what is tested and what isn't. It complements `docs/M4 cycle.md` and the earlier reports; here
are only the changes and new modules. The look is decided by `docs/DESIGN.md`, the protocol by `docs/PROTOCOL.md`,
the database by `docs/DATABASE.md`, the plan by `docs/ROADMAP.md`, the rules and pitfalls by `CLAUDE.md`.

---

## 1. State at a glance

| | |
| --- | --- |
| Done | M0 (4/4), M1 (6/6), M2 (7/7), M3 (6/6), M4 (6/6), M5 (4/4 steps in 3 commits) |
| Next step | M6 — playlists, queue and search |
| Build | zero warnings with `-Wall -Wextra -Wpedantic -Werror` (build and build-rel) |
| Tests | 51/51 OK under ASan + UBSan; the `perf` suite has 5 tests (of M5, `gui-startup-perf` was measured) |
| Code | 288 files in the repository, about 59,900 lines of C (with tests); M5 is +5,900 lines of C in 58 files (+6,900 lines in 82 files including UI, CSS, translations and documents) |
| GUI | about 15,600 lines of C in `client-gtk/` |
| Database schema | unchanged (version 5) |
| New dependencies | none — WinRT through the headers and libraries of the mingw-w64 toolchain (`runtimeobject`, `shcore`) |

What was added in M5:

- **The Windows media overlay (SMTC)** — title, artist, album, a 512 cover and a time bar in the volume overlay (Win+A,
  a volume key). The **daemon** runs it, so it works with the window closed and with the mini player alone.
- **Media keys** (play/pause, next, previous) — Windows routes them to the SMTC session; without hooks and
  `RegisterHotKey`.
- **VERSIONINFO and an icon** in all three exes (a part of M10 moved here, because the overlay takes the name and icon
  from the exe's resources).
- **The mini player** `apollon --mini` — a second, 380×140 window of the apollon process following `mini.png`: cover,
  title, artist, previous/play/next, a progress bar, buttons on hover (always on top, full window, close). Ctrl+M and the
  bar button switch the windows; the position and "always on top" are in `gui.ini`.
- **A notification on a track change** — a Windows toast with the title, "artist · album" and the cover, only when apollon
  has no focus and the track wasn't changed by a click in apollon. Clicking the toast brings the window back.
- **The GUI from the build directory finds the daemon** without `--apollond` (`../daemon/`).

The last full run:

```
$ meson test -C build --print-errorlogs
...
42/51 apollon / player-bar            OK               3.08s
43/51 apollon / mini-window           OK               4.80s
44/51 apollon / now-view              OK               3.76s
...
Ok:                51
Fail:              0
```

---

## 2. How the cycle went

The route of a step is unchanged: branch → plan (approved by the user with corrections) → implementation →
`meson test` → manual check → `/code-review` → fixes at once → commit on request → a new branch from the previous one. The
branches form a single linear history from `main` (M4).

| Commit | Branch | ROADMAP step | What was added |
| --- | --- | --- | --- |
| `a10d46f` | `m5-smtc` | M5.1 + M5.2 | `platform/media_session.h` (SMTC through raw WinRT in C), `daemon/media_logic.c`, `daemon/media_link.c`, `library_track_meta`, VERSIONINFO and an icon (`tools/make_icon.py`), `tools/smtc_smoke`, `queue_replace` always with `track_changed` |
| `a796ce5` | `m5-mini` | M5.3 | `ApollonMiniWindow`, `--mini` and the "mini" request in the single instance, `platform_window_place_corner`, `[mini]` in `gui.ini` with merging writes, the track description in `library_query_track_detail`, `find_apollond` looks in `../daemon/` |
| `36d2b52` | `m5-powiadomienia` | M5.4 | `platform/notify.h` (a WinRT toast in C), `notify_logic.c`, `track_notify.c`, `track_detail.c`, `[notifications]` in `gui.ini`, `tools/toast_smoke` |

The commit numbering (M5.1–M5.3) is shifted by one relative to the ROADMAP, because the media keys (item 1) turned out to be
part of SMTC (item 2).

### Design decisions that stay for longer

- **WinRT in plain C.** The mingw-w64 headers (`windows.media.h`, `windows.ui.notifications.h`,
  `windows.data.xml.dom.h`, `windows.foundation.h`) have C interfaces (`lpVtbl`), so neither C++ nor new dependencies are
  needed. Event delegates (SMTC buttons, a toast click) are small COM objects in C with `IAgileObject`; they hold a
  reference to a "node" (a hub with an SRWLOCK and a `closed` flag), not to the owner, because WinRT may release a delegate
  after `*_free()`.
- **SMTC in the daemon, notifications in the GUI.** The overlay has to work without a window (the daemon also plays with
  `apollonctl` alone), while a notification is a feature of the interface and depends on window focus.
- **The process doesn't set an AppUserModelID.** The SMTC overlay takes the name and icon from the exe's VERSIONINFO. A toast
  needs the AUMID only as an argument of `CreateToastNotifierWithId`, registered in HKCU. (Since M12.5 the GUI process sets
  it for itself for the taskbar and jump list; the daemon still doesn't.)
- **The mini player is a second window of the same process**, not a separate client: a shared IPC connection, a shared
  `cover_cache`, the same control logic (`ApollonPlaybackControls`). For the daemon the GUI is one persistent client
  regardless of the number of windows.
- **`--mini` doesn't read the library.** `ApollonLibrary` is loaded with the first main window (`library_loaded`); the mini
  player reads the description of a single track itself.
- **"Whether to show a notification" without time thresholds.** PROTOCOL.md guarantees that events caused by a command come
  before the response to it, so a `track_changed` while a command from the GUI is waiting for its response is the result of a
  click.

### The user's corrections to the plans

- **M5.1:**
  - The SMTC button callback only appends to the `media_link` queue and returns. The link thread sends the command to the controller. A test: a button during `media_link_stop` without a deadlock.
  - `tools/smtc_smoke` for trying things by hand.
  - A separate VERSIONINFO description for `apollonctl` („apollon (wiersz poleceń)”, "apollon (command line)").
  - Check by hand whether the time bar in the overlay flows between the updates every 5 s.
- **M5.2:**
  - The first opening of the mini player in the bottom right corner of the work area of the monitor with the main window (`platform_window_place_corner`).
  - Progress bar: a 3 px track, but a click area ≥ 16 px; the knob only on hover.
  - The tooltip and label "Close" depend on whether the main window is visible.
  - Tooltips above an "always on top" window — onto the list for checking by hand.
- **M5.3:**
  - The choice of AUMID registration: option (a), at the first notification, out of (a), (b) the installer only and (c) a `Shell_NotifyIcon` balloon.
  - Clicking the toast brings back the most recently used window.
  - `ExpirationTime` = track length + 1 min.
  - The `reg delete` commands in CLAUDE.md.

### Bugs found during the work that are worth remembering

- **`queue_replace` without `track_changed`** (the M5.1 review). "Play album" at the same index (album A from track 1 → album
  B from track 1) gave only `queue_changed`. The overlay and the bar stayed at the old title. The controller now sends
  `track_changed` after every `queue_replace`.
- **`g_application_run` on Windows ignores argv** and reads the process's command line. The `mini-window` test gets its paths
  through `APOLLON_TEST_*` variables and its options through `apollon_app_set_options`.
- **AdwApplicationWindow has a default size request of 360×200** — the mini player zeroes it in the `.ui`, otherwise the
  window was 200 px high.
- **`:focus-within` turns on from the window's initial focus** (without the keyboard), so the mini player's buttons were
  visible right away. The opacity goes by `:focus-visible` on each button.
- **`gtk_widget_get_height` doesn't count padding** — the test measures the click area of the progress bar with
  `gtk_widget_compute_bounds`.
- **The GUI from the build directory didn't find the daemon** (`client-gtk/` and `daemon/` are different directories) —
  `find_apollond` also looks in `../daemon/`.
- **GNotification from GLib 2.86 on Windows is a stub.** `GWin32NotificationBackend` sends nothing: the DLL imports neither
  WinRT nor `Shell_NotifyIcon`.

### Performance

GUI startup (`gui-startup-perf`, build-rel, median of "ready"):

| | main window | `--mini` |
| --- | --- | --- |
| cold daemon | 2470 ms | 1764 ms |
| warm daemon | 2515 ms | 1937 ms |

`--mini` is about 0.6–0.7 s faster, because it doesn't read the library or build the views. M5 doesn't touch the other `perf`
tests (no changes in lists and views).

---

## 3. Environment and building

Unchanged from M4 apart from:

- `platform/win32/apollon.rc.in` + `apollon.ico` → the resources of every exe (`llvm-windres --codepage=65001`;
  `#pragma code_page` is ignored).
- The icon after changing `data/icons/apollon.svg`: `python tools/make_icon.py` (`rsvg-convert` from clang64).
- `apollon.ico` is copied next to `apollon.exe` (the IconUri of notifications).
- Tools for trying things by hand in `tools/`: `smtc_smoke.exe`, `toast_smoke.exe`.

---

## 4. Repository structure (new in M5)

| File | Role |
| --- | --- |
| `platform/media_session.h`, `win32/media_session.c`, `posix/media_session.c` | SMTC: a hidden top-level window + `ISystemMediaTransportControlsInterop::GetForWindow`, its own thread (MTA), a mailbox of changes |
| `platform/notify.h`, `win32/notify.c`, `posix/notify.c` | toasts: AUMID registration in HKCU, its own thread (MTA), "the last one wins", tag + group, expiry, the `Activated` delegate |
| `platform/window.h` (+`place_corner`) | window position through the HWND, "always on top", trimming the CSD margin |
| `platform/single_instance.h` | the "activate" / "mini" requests from a second instance |
| `platform/win32/apollon.rc.in`, `apollon.ico` | VERSIONINFO and the icon |
| `daemon/media_logic.c` | pure logic: events → the state/track/position of the overlay, buttons → commands |
| `daemon/media_link.c` | the thread connecting the controller with the SMTC session: tags and cover through `library_track_meta` |
| `client-gtk/mini_window.c`, `data/mini_window.ui` | the mini player |
| `client-gtk/notify_logic.c` | when to show a notification (without GTK) |
| `client-gtk/track_notify.c` | content and sending of a notification |
| `client-gtk/track_detail.c` | the description of a track from the database in a GTask, one request per slot (mini player and notifications) |
| `tools/smtc_smoke.c`, `tools/toast_smoke.c`, `tools/make_icon.py` | manual trials, the icon |

---

## 5. Module specification

### 5.1 Media overlay (daemon)

- `media_link` subscribes to the controller's events. On a track change it reads the tags and the 512 cover
  (`library_track_meta`) in its own thread and sets up the session. A file from outside the library: the title from the file
  name, no cover.
- The position goes to the overlay rarely: on a track change, a pause, a seek (a jump > 1.5 s) and every 5 s in the "playing"
  state (`MEDIA_LOGIC_TIMELINE_INTERVAL_MS`).
- A button from the overlay or a media key comes from the WinRT thread pool, goes into the link's queue, and the link thread
  calls `controller_command`.
- With `--output null` (all the tests) there is no overlay.
- The shutdown order in `main`: `media_link_stop` → `controller_free` → `media_link_free` → … `library_free`.

### 5.2 Mini player (GUI)

- `app.c` holds the weak pointers `main_win` and `mini`. Actions:
  - `app.toggle-mini` (Ctrl+M) — the direction depends on the active window;
  - `app.show-main`.
- Main → mini: the main window saves `gui.ini` and hides. Closing the mini player while the main window is hidden destroys both
  (the end of the process). Closing the main window with the mini player open doesn't touch the IPC connection.
- Two windows write `gui.ini`. `gui_settings_save_main` and `gui_settings_save_mini` do load → their own fields → save.
- The track description in the mini player: `library_query_track_detail` gives the title, artist, album and cover (of the
  track, or without one of the album).

### 5.3 Notifications (GUI)

- **`notify_logic`** — state: the last track (`queue_index`, `uri`), `pending`, a counter of local commands in progress,
  `synced`.
  - It shows a notification when the track has changed, is playing and no window has focus.
  - A change while paused or stopped waits for `state_changed → playing`.
  - The status after connecting sets the initial state without a notification.
  - The same key is a completion of the data, not a change.
- **Local commands** (play/pause/next/previous/queue position, `queue_replace`) go through `send_local` in `app.c`, which keeps
  the counter. `ipc_async` calls the response exactly once, also when the connection is broken.
- **`track_notify`**:
  - the description from the database through `track_detail`, a newer request invalidates an older one;
  - the second line from `ui_text_now_subtitle`;
  - the cover `<covers>/<hash>_256.jpg` (`cover_cache_path`), if the file exists;
  - `expire_ms` = length + 60 s (unknown: 10 min).
  - The system notifier is created at the first showing.
- **Registration (option a):**
  - the key `HKCU\Software\Classes\AppUserModelId\io.github.sp3c_trum.Apollon`, `DisplayName` = "apollon", `IconUri` =
    `apollon.ico` next to the exe;
  - the values are written only when they differ;
  - Windows itself adds `…\Notifications\Settings\<AUMID>`.
- **Clicking a toast:** the `Activated` delegate → `g_idle_add` → the window from `last_active` (mini) or `show_main`.
- **Setting:** `[notifications] enabled` in `gui.ini`; in the struct it is `notifications_off`, so zero means "on".
  `APOLLON_NOTIFICATIONS=off` turns everything off (GUI tests).

### 5.4 Protocol

No new commands or events. One change of behavior: `queue_replace` always gives `track_changed` (PROTOCOL.md, event tests).

---

## 6. Tests

New and changed in M5:

| Meson test | What it checks |
| --- | --- |
| `media-logic` | events → the state/track/position of the overlay (rare updates, jumps), buttons → commands; without the real SMTC |
| `media-link` | the link thread with an injected session: tags and cover from the database, a file from outside the library, a button during `media_link_stop` without a deadlock |
| `controller`, `db` | + `track_changed` after `queue_replace` at the same index, `cover_hash` in `db_track_info` |
| `mini-window` | the real daemon + both windows: the screen corner, labels and tooltips (also "Close" depending on the state), a bar area ≥ 16 px, one read of the description, pinning in `gui.ini`, switching, closing the main window with the mini player open (IPC stays), closing the mini player ends the process and the daemon |
| `single-instance` | + the "mini" request |
| `gui-settings` | + `[mini]` with merging writes, `[notifications] enabled` (on by default, survives writes from both windows, garbage = on) |
| `library-query` | + title, artist, album and cover (track → album) in the track description |
| `notify-logic` | focus, commands from the GUI in progress, a media key, turning off, reconnecting, completion of data, end of the queue, pause and stop, no showing after the fact |
| `player-bar` | + the "Mini player" button |
| suite `perf`: `gui-startup-perf` | + `--mini` variants (cold and warm daemon) |

`meson test` doesn't touch the real overlay and toasts. `smtc_smoke` and `toast_smoke` are for that, and PowerShell reads the
toast history (`ToastNotificationManager.History.GetHistory(...)`).

A trial of notifications as a whole (a manual script, build-rel):
- **isolation:** a daemon with `--output null`, the GUI `--mini` with a separate channel and configuration, tracks from
  `apollonctl`;
- **a window with focus:** no toasts (the `G_MESSAGES_DEBUG=all` log: „fokus 1, pokaż 0”, i.e. "focus 1, show 0");
- **a minimized window:**
  - a toast when playback starts and on an automatic transition;
  - one entry in the history with the tag `track`, expiry = length + 1 min;
  - no toast at the end of the queue.

---

## 7. What wasn't checked, and known limitations

**To be checked by hand by the user** (the lists from the steps):

- **SMTC overlay:**
  - cover, title and album;
  - whether the time bar flows between the updates every 5 s;
  - media keys with focus in the apollon window (GDK 4.18 doesn't pass `WM_KEYDOWN` on to `DefWindowProc`).
- **Mini player:**
  - the look compared with the mockup;
  - dragging;
  - tooltips above an "always on top" window;
  - the first opening on a second monitor;
  - the position after unplugging a monitor.
- **Toasts:**
  - the cover displayed from a path with "ł", the header with the icon;
  - a click that brings back the window;
  - behavior with apollon's notifications turned off in Windows Settings.

**Never run:** the `platform/posix/` layer (still not compiled; MPRIS and GNotification later), a HiDPI screen > 2×.

**Known limitations:**

- Clicking a toast when apollon is closed does nothing (no COM activator or protocol — accepted).
- The registry keys of notifications stay after the program is removed until the M10 uninstaller or `reg delete` (CLAUDE.md)
  removes them.
- A notification switch in the settings — M7 (today only `gui.ini`).
- The mini player has no volume or track length (as in the mockup).
- Shuffle and Repeat are still inactive (daemon modes — later), the queue without reordering (M6.4).

---

## 8. State of git

- The branches `m5-smtc` → `m5-mini` → `m5-powiadomienia` form a linear history from `main` (M4 + README). `main` doesn't
  contain M5 yet — merging (fast-forward) and pushing to `origin` wait for the user's decision.
- Commits in Polish, `M5.x: opis` (description), with a `Co-Authored-By` footer.

---

## 9. What's next: M6 — playlists, queue and search

The steps from `ROADMAP.md`:
1. Playlists in the database and IPC.
2. A playlist view with a cover mosaic and reordering.
3. A context menu (add to playlist, play next, add to queue).
4. A reorderable queue.
5. Global search with a shortcut.
6. M3U import and export.

What matters for M6 in the current code:

- **A schema change = a new migration** in `daemon/db.c` (version 6) + DATABASE.md + `test_db.c`. Only the daemon writes; the
  GUI reads through `common/library_query.c`. `SEARCH_SCHEMA_VERSION` has to keep up with `DB_SCHEMA_VERSION`.
- **New queue commands** (move, remove, insert after the current one) change `queue_version` and the order of events.
  PROTOCOL.md, `test_protocol.c` (examples verbatim) and the event tests (controller, apollond-ipc, integracja) need updating.
- **Commands from the GUI that change the track** have to go through `send_local` in `app.c`, otherwise they will cause a system
  notification.
- **The queue in the GUI** is `ApollonQueueTail` + `queue_fetch` (one `queue_list` at a time, only with the view open).
  Reordering by dragging should keep the common beginning of the list (without rebuilding all rows).
- **Search**: `common/search.c` (FTS5, `search_fold`) is ready on the reading side; `apollonctl search` and `play --search`
  already use it.
