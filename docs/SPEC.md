# apollon — a music player in C, project specification

**English** · [Polski](SPEC.pl.md)

Dec 8, 2026 · @Mikołaj

## Vision and goals

apollon is a fast, native player for Windows (later also Linux), written in C: clicking "play" gives sound at once, local files are at the center, and playlists work like in Spotify. The look is modern, inspired by Sonora and as polished as the best-designed websites, with interchangeable themes.

- **Instant playback.** Proposed target: under 100 ms from click to sound for a local file. The application starts without a loading screen even with a library of more than 10,000 tracks.
- **The local library as the priority.** Tags and covers read correctly. Sorting by artist, album, year, track number and date added. Fast search.
- **Playlists like in Spotify.** Adding from a context menu, dragging, reordering, a mosaic cover, a "play next" option and a queue.
- **FLAC as a first-class format**, up to 24-bit / 192 kHz. Also MP3 and Opus, and later Vorbis, AAC and ALAC.
- **Lyrics**, including synced ones (.lrc).
- **Ready for network sources.** A server with FLAC files, and in the future Spotify and YouTube Music, added without rebuilding the core.

Out of scope at first: Linux (it will come later), macOS, a tag editor, an equalizer and visualizations.

## Scope

The MVP is a player that plays a local library faster than Spotify. Version 1.0 adds everything you expect day to day, and network sources come only after that.

| Stage | Features |
| --- | --- |
| MVP (0.1) | FLAC and MP3 playback, queue, library scan, album and track views, playback bar, media keys |
| 1.0 | Playlists, search, high-quality covers, lyrics, gapless, ReplayGain, mini player, themes and a polished look, listening stats and a year in review |
| Later | Network server with FLAC (Subsonic/Navidrome), Spotify, YouTube Music, playlists that mix sources, Opus/AAC/ALAC, an optional bit-perfect mode, a Linux version |

## Architecture

The daemon plays the music and holds the state, and the clients (GUI, mini player, CLI) only control it. The mini player is simply another client, so you can close the main window and the music keeps playing. Four threads run in the daemon: the control thread (IPC, queue, system integration), the decoding thread, the audio thread (miniaudio callback) and the library scanner.

&#91;embedded content: architecture · the daemon and three clients\]

The bottom row is the audio path: from the source through the decoder and ring buffer to the audio output (WASAPI). The GUI reads the library directly from SQLite and sends only commands to the daemon.

**Lifecycle.** On startup apollon launches apollond if it isn't running yet. The daemon has no window or console of its own and exits when the last client disconnects. As long as the mini player is open, the music keeps playing.

**Platform layer.** System-dependent code sits in `platform/`, in two implementations: `win32/` and `posix/`. It covers IPC, starting the daemon and system integration (SMTC or MPRIS). The rest of the code is shared, so a Linux version means a new implementation of this layer, not a rewrite of the program.

## Technology stack

Windows first, but every library also works on Linux, so a Linux version won't require replacing them. The daemon doesn't depend on GTK, so the interface can one day be replaced without touching the core.

| Layer | Choice | Why | Alternative |
| --- | --- | --- | --- |
| Language and build | C17, Meson + Ninja, MSYS2 in the CLANG64 environment | MSYS2 is the recommended way to build GTK on Windows. Only CLANG64 (clang + libc++) supports sanitizers such as ASan | Visual Studio (MSVC) + vcpkg |
| GUI | GTK4 + libadwaita | Native C, a look controlled entirely by CSS (custom themes), virtualized lists (GtkListView, GtkGridView) that stay smooth with thousands of tracks, built-in drag and drop. Works on Windows and Linux | SDL3 + a custom UI |
| Base library | GLib (without GTK) in the daemon | Threads, user directories (%APPDATA%, XDG), UTF-8 paths with Polish characters and process launching through one API on both systems | A layer of our own |
| Audio output | miniaudio (playback only) | WASAPI on Windows, PipeWire/ALSA on Linux through one API. Supports WASAPI exclusive mode, needed later for bit-perfect | Our own WASAPI code |
| Decoding | libFLAC, libmpg123 | The reference FLAC decoder. libmpg123 reads gapless data from the LAME header | FFmpeg for everything |
| Other formats | FFmpeg (libavformat, libavcodec) as a fallback | Opus, AAC, ALAC and HTTP streams through one API | — |
| Metadata and covers | libavformat | Tags and embedded covers from all formats through one API | TagLib (C API) |
| Library database | SQLite in WAL mode + FTS5 | A single file, full-text search, reading in parallel with writing | — |
| IPC | Windows: named pipe `\\.\pipe\apollon-<user name>`; Linux: Unix socket. JSON (one message per line), yyjson | The same protocol on both systems, only the transport in the platform layer differs | — |
| System integration | Windows: media keys and SMTC (the media overlay with the cover); Linux: MPRIS | Control without opening the apollon window | — |
| Lyrics | An .lrc file next to the track, the LYRICS tag; optionally LRCLIB through libcurl (apollond only, on by default) | Synced lyrics without depending on the network | — |
| Distribution | An installer (e.g. Inno Setup) with GTK libraries from MSYS2 | apollon works on a computer without MSYS2 | A portable version (ZIP) |

Cover thumbnails are generated once and kept in `%LOCALAPPDATA%\apollon`. That way the album grid doesn't decode full images while scrolling.

**Themes and look.** There are no colors, font sizes or spacings in the C code. Everything is in CSS stylesheets loaded through GtkCssProvider. A theme is a single CSS file in `%APPDATA%\apollon\themes\`, switched without restarting the application. The default theme will feature:

- an accent color taken from the cover of the playing album, with a contrast check,
- a blurred cover as the background of the Now playing view,
- smooth transition animations (AdwAnimation),
- polished typography and spacing.

## Data model and music sources

Every track has a URI prefixed with its source, e.g. `local:C:/Muzyka/…/plik.flac` or `subsonic:serwer/id`. Playlists store URIs rather than paths, so from day one they can mix sources and no database migration will be needed.

**The source interface** is a C structure with function pointers: `browse`, `get_metadata`, `open_stream`. At first there is one source, `local`. Others are added without changes to the queue, decoders or GUI:

- **FLAC server.** Recommendation: the Subsonic/OpenSubsonic API, e.g. a Navidrome server. It serves the original FLAC files over HTTP, and the player decodes them the same way as local files.
- **Spotify.** librespot is written in Rust, so it would run as a separate helper process that passes the audio on. Requires a Premium account.
- **YouTube Music.** yt-dlp as an external process.

**SQLite tables (draft):**

- `tracks`: uri, title, artist, album artist, album, track and disc number, year, genre, duration, sample rate, bit depth, channels, codec, ReplayGain, file mtime, date added
- `albums`, `artists`: data for views and sorting, path to the cover thumbnail
- `playlists`: name, description, cover, creation date
- `playlist_items`: playlist, position, uri, date added
- `tracks_fts`: an FTS5 index of titles, artists and albums for searching

**Play history.** The `plays` table records every playback: uri, start (UTC time), the time actually listened to in ms (without pauses and skipped fragments), track length, whether the track was played to the end and whether it was skipped. The title, artist and album are stored in the row at the moment of playback. That way the stats survive moving a file, changing its tags or removing it from the library.

- **What counts as a play:** at least 30 s and at least half of the track or 4 minutes, as with Last.fm scrobbling. Shorter playbacks go into the table as skips but don't enter the rankings.
- **Who writes:** only the daemon. Only it knows exactly how much really played, also when the GUI is closed.
- **Who reads:** the GUI computes stats with SQL queries directly on the database, so the IPC protocol doesn't change.
- The data stays on the computer. Export to JSON and CSV will be available in settings (M11).

**Lyrics** are looked up in this order: an `.lrc` file next to the track, then the LYRICS tag, then the cache of lyrics downloaded from LRCLIB (`%LOCALAPPDATA%\apollon\lyrics`), and finally LRCLIB online. Looking online is on by default (the `lyrics_online` setting): it asks only about the playing track, after 2 s of playback, and only for an exact match. A file goes into the music folders on an explicit "Save as .lrc next to the track", or when `lyrics_save_lrc` is on (off by default).

## Performance and sound quality

Bit-perfect doesn't cost performance; it even saves some, because resampling goes away. You pay in convenience: software volume must stay at 100%, and in exclusive mode other applications go silent.

| Mode (Windows) | What happens | Cost |
| --- | --- | --- |
| Shared WASAPI (default) | Windows mixes the sound of all applications in the format chosen in Sound settings (e.g. 48 kHz) and resamples the file if needed | Negligible CPU usage. A 44.1 kHz file on a card set to 48 kHz isn't played bit-perfect |
| Exclusive WASAPI | apollon takes over the sound card and sends samples unchanged, at the file's sample rate | Other applications go silent. Only hardware volume or the DAC's volume works |

On Linux the equivalents will be the regular PipeWire mode and a mode with matched sample rate.

Decision: apollon plays in shared mode. WASAPI exclusive mode will come later as an option in settings. miniaudio supports it, so it will be a change of the output configuration, not a redesign.

**The cost of the daemon + client architecture is negligible.** Only commands and events (e.g. the position every 250 ms) flow through the socket, and the sound never leaves the daemon. Most of the memory will be used by GTK in the client, not by the daemon.

**The rules that make it fast:**

- The audio callback doesn't allocate memory, wait for locks or do I/O. It gets data only from a lock-free ring buffer.
- After a click the first frames are decoded at once. The next track is opened and buffered before the current one ends, which gives gapless playback.
- The GUI reads the library directly from SQLite (read-only, WAL) instead of fetching thousands of tracks over IPC.
- Lists are virtualized and thumbnails are loaded from a cache.
- The scanner works in the background, and a rescan checks only files whose mtime has changed.

## Step-by-step roadmap

Thirteen milestones, from M0 to M12 (the M12 steps and the "Later" list: docs/ROADMAP.md). Each ends with a working program. The steps inside a milestone are separate tasks for Claude Code, each with its own commit. You take every step through the same cycle, described in [Working with Claude Code](#mn1jjz5tt68.8151).

For each milestone: **Steps** is the task list, **Prompt** is a sample instruction for starting a session, **Done when** is the criterion Claude has to meet, and **Check yourself** is what no test will catch.

### M0 — Preparation and skeleton

Goal: an empty repository that compiles, has tests and all the documents.

**Before you run Claude Code (you do this yourself):**

1. Install [Git for Windows](https://git-scm.com/downloads/win). Claude Code uses its Git Bash to run commands.
2. Install Claude Code in PowerShell: `irm https://claude.ai/install.ps1 | iex`, then check `claude --version`.
3. Install [MSYS2](https://www.msys2.org/), open the **MSYS2 CLANG64** terminal and install the dependencies: `pacman -S --needed mingw-w64-clang-x86_64-{toolchain,meson,ninja,pkgconf,gtk4,libadwaita,adwaita-icon-theme,hicolor-icon-theme,librsvg,gdk-pixbuf2,gettext-tools,flac,mpg123,ffmpeg,sqlite3}` (the GUI needs the icons, SVG loaders and gettext-tools: GTK resources at run time and building `pl.mo`)
4. Add `C:\msys64\clang64\bin` to the Windows PATH variable, so that Claude Code can see the compiler, Meson and the libraries.
5. Create a repository, e.g. `C:\dev\apollon`, and run `git init` in it. Avoid paths with spaces.
6. Export this document to Markdown and save it as `docs/SPEC.md`. Save the draft from the Working with Claude Code section as `CLAUDE.md`.
7. Make the first commit: `git add . && git commit -m "Specyfikacja i CLAUDE.md"`

**Steps for Claude Code:**

1. Directory structure, `meson.build`, `.clang-format`, `.gitignore`.
2. `docs/ROADMAP.md` with a checklist of steps M0–M10 (Claude ticks off progress in it).
3. Minimal `apollond` and `apollonctl` that print their version, plus one test.
4. yyjson as a Meson subproject (wrap), so as not to depend on a system package.

**Prompt:**

```
Read docs/SPEC.md and CLAUDE.md. We are doing M0: the project skeleton.
Plan the directory structure, meson.build, .clang-format, .gitignore,
docs/ROADMAP.md with a checklist of steps M0–M10 from the specification, minimal
apollond and apollonctl programs (they print the version) and one test.
Don't write any audio code yet.
```

**Done when:** `meson setup build && meson test -C build` passes without warnings and `./build/daemon/apollond --version` works.

**Check yourself:** read `meson.build` and `docs/ROADMAP.md`. Correct the roadmap if Claude left something out or added something of its own.

### M1 — Playback from the terminal

Goal: `apollond --play file` plays a single file. No IPC or queue for now.

**Steps:**

1. Decoder interface (`decoder.h`: open, read frames, seek, format) and a FLAC decoder on libFLAC. A test that decodes a generated file.
2. MP3 decoder on libmpg123 behind the same interface.
3. Lock-free ring buffer (single producer, single consumer) with tests, including a multithreaded one.
4. Audio output on miniaudio (WASAPI) behind the `output.h` interface, and a "null" output for tests.
5. Decoding thread: decoder → ring buffer → output. Pause, resume, seek.
6. Opening files through GLib (UTF-8 paths), checked on a file with Polish characters in its name.

**Prompt (step 1):**

```
We are doing M1, step 1 from docs/ROADMAP.md: the decoder interface and the FLAC decoder.
Design the API in daemon/decoder.h so that it also fits MP3 and FFmpeg.
Add a test that decodes a test file and checks the number of samples.
Generate test files with a script (ffmpeg -f lavfi), don't commit large files.
```

**Done when:** FLAC and MP3 files play without crackling, pause and seeking work, tests pass with ASan.

**Check yourself:** listen to FLAC at 16-bit / 44.1 kHz and 24-bit / 96 kHz, and seek a few times while it plays. Play a file with Polish characters in its path, e.g. `C:\Muzyka\Łąka\żółw.flac`. If you hear crackling, check whether other players do it too. If they do, the cause is in the system (e.g. DPC latency, which LatencyMon will show), not in apollon.

### M2 — Daemon, IPC and queue

Goal: apollond runs in the background and `apollonctl` controls it.

**Steps:**

1. Protocol in `common/protocol.h` and its description in `docs/PROTOCOL.md`. Commands: play, pause, next, prev, seek, queue\_add, queue\_clear, status. Events: state\_changed, track\_changed, position.
2. IPC server in the platform layer: on Windows the named pipe `\\.\pipe\apollon-<user name>`, separate threads for each client.
3. Queue and playback state in the controller.
4. `apollonctl` with the commands `play`, `pause`, `next`, `status` and `watch` (prints events live).
5. Gapless: the next track opened and buffered before the current one ends.
6. apollond built as a program without a console window; apollonctl as an ordinary console program.
7. Integration test: starts the daemon with the "null" output and controls it through apollonctl.

**Done when:** a queue with a whole album plays without gaps, and closing apollonctl doesn't stop the music.

**Check yourself:** play an album with seamless transitions (a concert, a concept album) and listen for gaps between the tracks.

### M3 — Library

Goal: apollond knows your whole collection.

**Steps:**

1. SQLite schema with migrations (`schema_version` table).
2. Scanner in a separate thread: recursive walk of the music directory, tags and covers through libavformat.
3. A rescan covers only changed files (mtime) and removes missing ones.
4. Cover thumbnails in two sizes in `%LOCALAPPDATA%\apollon\covers\`.
5. FTS5 index and the commands `apollonctl scan` and `apollonctl search`.
6. Play history: the `plays` table, written by the controller when a track ends, is skipped or is stopped. Collecting starts now, so that there are many months of history by the time the stats view is built in M11.

**Done when:** the first scan covers the whole collection, the second takes a fraction of the first, and search returns results instantly.

**Check yourself:** albums with many artists, two-disc releases, Polish characters in tags, files without a cover.

### M4 — GUI: window, library, playback

Goal: apollon (GTK4) browses the library and controls the daemon.

**Before you start:** make mockups of the main window (I can prepare them in Design) and save the screenshots in `docs/mockups/`. Claude Code reads images, so a mockup beats even the longest description.

**Steps:**

1. AdwApplication skeleton, IPC client in the GLib loop, automatic daemon startup when it isn't running.
2. The `client-gtk/data/style.css` stylesheet from day one: only CSS classes in C, so that the themes from M7 work without rework.
3. Sidebar (Albums, Artists, Tracks, Playlists) and the album grid (GtkGridView) with thumbnails.
4. Album view and track list (GtkColumnView) with sorting by column.
5. Bottom playback bar: cover, title, buttons, position slider, volume.
6. Now playing view with a large cover.

**Prompt (step 3):**

```
We are doing M4, step 3. Mockup: @docs/mockups/main.png.
Build the sidebar and the album grid on GtkGridView, read the data
from SQLite (read-only). Styles only in style.css.
After building, run the application and list what I should check in the window.
```

**Done when:** scrolling the grid of the whole collection is smooth, double-clicking a track plays it at once, and closing the window doesn't stop the music.

**Check yourself:** a narrow and a wide window, the system's dark and light mode. Run `GTK_DEBUG=interactive ./build/client-gtk/apollon` to open the GTK inspector and view the CSS live. Paste a screenshot of whatever you don't like into Claude Code with Alt+V (that is how images are pasted in Claude Code on Windows).

### M5 — Windows integration and mini player

**Steps:**

1. Global media keys: play/pause, next, previous.
2. SMTC: apollon in the Windows media overlay, with title and cover. The WinRT API is awkward from C, so the plan has to settle it: raw COM in C or one small C++ file hidden behind a C interface.
3. Mini player as a client mode: `apollon --mini`, a small window with the cover and buttons.
4. System notification on track change (can be turned off in settings).

**Done when:** media keys work with apollon minimized and with just the mini player, and the Windows overlay shows the title and cover.

### M6 — Playlists, queue and search

**Steps:**

1. Playlists in the daemon: database tables (migration 6), IPC commands for editing them, the `playlists_changed` event, `apollonctl playlist`.
2. Queue in the daemon: inserting anywhere, "play next", removing and reordering items, and remembering the queue after a restart.
3. Playlists in the GUI, a view like in Spotify: a header with a cover mosaic, a track list, reordering by dragging.
4. Track and album context menu: add to playlist, play next, add to queue.
5. Queue panel with reordering.
6. Global search with a keyboard shortcut and live results.
7. M3U playlist import and export.

**Done when:** playlists and the queue survive a restart, and reordering by dragging is saved at once.

### M7 — Themes and a polished look

**Steps:**

1. Theme system: CSS files in `%APPDATA%\apollon\themes\`, chosen in settings, reloaded without a restart.
2. Accent color from the album cover (dominant color, with a check of text contrast).
3. Blurred cover as the background of the Now playing view.
4. Transition animations between views and hover effects.
5. A few built-in themes, e.g. dark, light and OLED black.
6. libadwaita settings window.

**Done when:** the theme changes without a restart, and text is readable in every theme and with every accent color.

**Check yourself:** take 10 albums with extreme covers (almost white, almost black, garish) and judge the accent and contrast.

### M8 — Lyrics and ReplayGain

**Steps:**

1. .lrc file parser and reading the LYRICS tag.
2. A lyrics view that scrolls in time with the track; clicking a line seeks the track to it.
3. ReplayGain from tags, in track and album mode.
4. Optional: downloading missing lyrics from LRCLIB with a cache.
5. Shuffle and Repeat modes in the daemon, CLI, Windows overlay and GUI.

**Done when:** synced lyrics keep time with the track, also after seeking.

### M9 — Network server (Subsonic)

**Steps:**

1. The source interface separated so that `local` is just one of the implementations.
2. OpenSubsonic API client: login, browsing, search, stream. New dependencies (libcurl; passwords in Windows Credential Manager) to be approved.
3. FLAC streaming with buffering, decoded the same way as local files.
4. Tracks from the server on the same playlists as local ones.
5. Server configuration in settings.

**Done when:** a track from a Navidrome server plays without interruptions on a stable connection and can be added to an ordinary playlist.

### M10 — Windows installer

Goal: apollon installs and works on a computer without MSYS2.

**Steps:**

1. A script that collects apollon.exe, apollond.exe and apollonctl.exe together with all the DLLs they need from MSYS2 (GTK, GLib, FFmpeg) and the GTK resources (icons, schemas).
2. Application icon and version information in the .exe files.
3. An installer (e.g. Inno Setup) with a Start menu shortcut and an uninstaller.
4. Optional: a portable ZIP version and file associations for .flac and .mp3.

**Done when:** the installer works on a clean virtual machine with Windows, and apollon starts and plays without MSYS2 in PATH.

**Tip:** make the first version of the script from step 1 right after M4. Missing DLLs are best caught early.

### M11 — Stats and year in review

Goal: a stats view in the style of Spotify Wrapped, computed from the `plays` table from M3.

**Steps:**

1. A module of statistical queries with tests on a generated history: total listening time, top tracks, albums and artists, in any period (week, month, year, all time).
2. "Stats" view in the GUI: period selection, counters, rankings with covers, a chart of listening time on consecutive days.
3. Habit map: on which days of the week and at what hours you listen the most.
4. Discoveries: tracks and artists played for the first time in the period, the longest streak of days with music.
5. Year in review: an animated sequence of Wrapped-style cards that can be saved as PNG images.
6. Optional: history import from Spotify (the "Extended streaming history" file from Spotify's privacy settings), matched to library tracks by title and artist; rows without a match keep just their tags.

**Done when:** stats for a year with thousands of plays are computed without a noticeable wait, and the numbers agree with a manual SQL query on the `plays` table.

**Check yourself:** listen to a few tracks in different ways (to the end, skipped after 10 s, paused in the middle, with seeking) and check whether the counters and listening time are what you expect.

### Later

Bit-perfect mode (exclusive WASAPI), a Linux version (a posix implementation of the platform layer: Unix socket, MPRIS, PipeWire through miniaudio), Spotify, YouTube Music, more formats. Each of these will get its own milestone when its time comes.

## Working with Claude Code

Every step of the roadmap goes through the same cycle: branch, plan, implementation, proof, check, review, commit and a clean context. Claude Code writes the code and tests it itself. You decide, check the result and approve the changes.

### The cycle of one step

1. **Branch.** `git switch -c m1-dekoder-flac`. If something goes wrong, `main` stays untouched.
2. **Plan.** Run `claude --permission-mode plan`, or in an ongoing session press Shift+Tab until the status bar shows "plan mode on". Paste the prompt from the roadmap. Claude reads files and proposes a plan but changes nothing.
3. **Talking about the plan.** Ask questions ("why a ring buffer and not a mutex?") and make corrections. Accept only a plan you understand. A correction in the plan costs a sentence, in the code an hour.
4. **Implementation.** Once you accept, Claude writes the code, builds, runs the tests and fixes errors by itself. Watch the first minute: Esc stops it at any point without losing work.
5. **Proof.** Ask for the command and the output of `meson test`, not just "the tests pass".
6. **Manual check.** Go through the "Check yourself" points from the roadmap: listen, click, compare with the mockup.
7. **Review.** Run `/code-review` or write: "use a subagent, check the diff against docs/SPEC.md, ignore style". Look through `git diff`, and ask about unclear fragments: "explain this function to me".
8. **Commit.** Ask Claude for a commit with a description or make it yourself. Check that the step is ticked off in `docs/ROADMAP.md`, and merge the branch into `main`.
9. **Clean context.** `/clear` before the next step. State between sessions is carried by the files SPEC.md, ROADMAP.md and CLAUDE.md, not by the conversation history.

### When something goes wrong

- **Claude strays from the plan:** Esc and one sentence of correction.
- **The same fix fails a second time:** `/clear` and a new prompt that contains what you have learned. A third fix in the same conversation rarely helps.
- **A bold attempt didn't work out:** `/rewind` (or Esc twice with an empty field) takes the code and the conversation back to an earlier prompt. It works alongside git, not instead of it.
- **A run-time error:** give the command that triggers it, the full message and the symptom ("it crackles after seeking"). Ask for a test that reproduces the bug before Claude fixes it.
- **The look of the GUI:** Claude can't see the window. Paste a screenshot with Alt+V and describe what to correct, or point to a mockup with `@docs/mockups/file.png`.
- **A step that takes several days:** `/rename m4-gui` in the session, then `claude --resume m4-gui`. `claude --continue` goes back to the last session.

### Rules

- One step is one session and at least one commit.
- You don't have to write code, but read the plans and review the diffs. In C, memory errors can take weeks to surface.
- Whatever you have corrected twice, add to `CLAUDE.md`.
- `CLAUDE.md` should be short: commands, rules and pitfalls that aren't visible in the code. The Claude Code documentation recommends fewer than 200 lines.

**Draft of `CLAUDE.md`:**

```markdown
# apollon — music player

Daemon apollond (C17) + clients: apollon (GTK4 + libadwaita) and apollonctl (CLI).
Platform: Windows (MSYS2 CLANG64), Linux later.
Specification: docs/SPEC.md. Plan: docs/ROADMAP.md — work only on
the current step and tick it off when it is done.

## Commands (Git Bash, C:\msys64\clang64\bin in PATH)
- Configure: meson setup build -Db_sanitize=address,undefined
- Build: meson compile -C build
- Tests: meson test -C build --print-errorlogs
- Single test: meson test -C build <name>
- Formatting: clang-format -i <files>

## Structure
- daemon/ — apollond (no console window), doesn't link GTK
- client-gtk/ — apollon; styles only in client-gtk/data/style.css
- client-cli/ — apollonctl
- common/ — IPC protocol, shared types
- platform/win32/, platform/posix/ — the only place for system-dependent code
- tests/ — tests; generate audio files with a script, don't commit them

## Rules
- C17, zero warnings: -Wall -Wextra -Wpedantic -Werror
- No #ifdef _WIN32 outside platform/.
- Paths always in UTF-8. Open files through GLib (g_fopen, GFile),
  never through fopen — Polish characters in names must work.
- Audio thread (miniaudio callback): zero malloc, zero locks, zero I/O.
  Data only through the lock-free ring buffer and atomics.
- GUI: no colors, font sizes or spacings in C code,
  only CSS classes — otherwise themes will stop working.
- Every *_new() has a *_free(). ASan without leaks.
- Functions return int: 0 = OK, < 0 = error code. No abort() outside assertions.
- Names: snake_case with a module prefix (queue_push, scanner_run).
- Tests use the "null" audio output, not a real sound card.
- New dependencies only after asking.

## End of a task
- Show the command and the output of meson test.
- List what has to be checked by hand (by ear or in the GUI window).
```

## Open decisions

Settled: the name, the MIT license and starting the daemon together with the GUI. Platform: Windows first, Linux later, native development on Windows. Mockups before M4.

- [x] Project name: apollon (daemon apollond, CLI apollonctl)
- [x] GUI confirmed: GTK4 + libadwaita with themes
- [x] Mockups of the main window and mini player, before M4
- [x] License: MIT
- [x] The daemon starts together with the GUI
