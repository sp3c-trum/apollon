# apollon — report on the M2 cycle and current technical specification

**English** · [Polski](M2%20cycle.pl.md)

As of 2026-12-09, commit `abb536f` (branch `main`).

This document describes **what is actually in the repository** after M2 was closed: how the work went, what
APIs the modules have, what is tested and what isn't. It complements `docs/M0 cycle.md` (M0–M1): things that
haven't changed since then (decoders, ring buffer, audio output, `platform/file.h`) are described in that report;
here are only the changes and new modules. The IPC protocol is described in `docs/PROTOCOL.md`, the plan in
`docs/ROADMAP.md`, the working rules in `CLAUDE.md`.

---

## 1. State at a glance

| | |
| --- | --- |
| Done | M0 (4/4), M1 (6/6), M2 (7/7 steps) |
| Next step | M3.1 — SQLite schema with migrations (`schema_version` table) |
| Build | zero warnings with `-Wall -Wextra -Wpedantic -Werror` |
| Tests | 24/24 OK under ASan + UBSan |
| Code | 83 files in the repository, about 17,800 lines of C (with tests) |
| Branches | `main` contains everything locally; `origin/main` stands at `1aefac1` (nothing pushed) |

What the program can do today:

- **`apollond`** is a daemon without a console window. It listens on the named pipe
  `\\.\pipe\apollon-<user>`, holds the queue, plays FLAC and MP3 without gaps between tracks of the same format,
  controls the volume, broadcasts events and ends by itself according to four rules. It writes its log to
  `%LOCALAPPDATA%\apollon\logs`.
- **`apollonctl`** controls it from the command line (`play`, `add`, `pause`, `resume`, `stop`, `next`, `prev`,
  `seek`, `volume`, `status`, `watch`, `quit`) and starts the daemon when it isn't running.
- There is no library (M3) or GUI (M4) yet. The queue is a list of files (`local:` URIs), without metadata apart
  from the audio format.

The last full run:

```
$ meson test -C build --print-errorlogs
 1/24 apollon:version               OK               0.30s
 2/24 apollon:apollond-version      OK               0.29s
 3/24 apollon:logfile               OK               0.29s
 4/24 apollon:apollond-bez-konsoli  OK               0.25s
 5/24 apollon:apollonctl-konsolowy  OK               0.22s
 6/24 apollon:apollonctl-version    OK               0.20s
 7/24 apollon:lifecycle             OK               0.18s
 8/24 apollon:queue                 OK               0.11s
 9/24 apollon:gain                  OK               0.08s
10/24 apollon:protocol              OK               0.69s
11/24 apollon:ipc-transport         OK               1.38s
12/24 apollon:ipc-server            OK               2.07s
13/24 apollon:ringbuf               OK               0.13s
14/24 apollon:output-null           OK               1.52s
15/24 apollon:decoder-flac          OK               0.09s
16/24 apollon:decoder-mp3           OK               0.06s
17/24 apollon:player                OK               9.80s
18/24 apollon:gapless               OK              10.27s
19/24 apollon:apollond-sciezki-utf8 OK               2.45s
20/24 apollon:controller            OK              20.92s
21/24 apollon:apollond-ipc          OK               7.38s
22/24 apollon:apollonctl-format     OK               0.08s
23/24 apollon:apollonctl            OK               6.79s
24/24 apollon:integracja            OK               4.42s

Ok:                24
Fail:              0
```

---

## 2. How the cycle went

Every step took the same route: branch → plan → implementation → `meson test` → `/code-review` → fixes at once →
manual check by the user → commit → `git merge --ff-only` into `main` → new branch.

| Commit | Branch | Step | What was added |
| --- | --- | --- | --- |
| `b7ba4a6` | `m2-protokol-ipc` | M2.1 | `common/protocol.h/.c` (a JSON codec on yyjson, a line framer, `local:` URIs), `docs/PROTOCOL.md`, `test_protocol.c` with the examples from the documentation |
| `abab89b` | `m2-serwer-ipc` | — | merge with `origin/main` (`1aefac1`, the "Initial commit" from GitHub) |
| `c2503d4` | `m2-serwer-ipc` | M2.2 | `platform/ipc.h` (named pipe), `daemon/ipc_server.c` (sessions, two threads per client), `daemon/lifecycle.c`, daemon mode in `apollond` |
| `47f0efe` | `m2-kontroler` | M2.3 | `daemon/controller.c` (controller thread), `daemon/queue.c`, volume with a ramp (`daemon/gain.c`) |
| `f3949ba` | `m2-apollonctl` | M2.4 | `apollonctl` with commands, daemon autostart (`platform/process.h`), `watch` |
| `24a42de` | `m2-gapless` | M2.5 | the next track in the same buffer and output, `player_set_next/clear_next/skip_to_next`, a sample-by-sample test |
| `2afb81a` | `m2-bez-konsoli` | M2.6 | `win_subsystem: 'windows'`, `daemon/logfile.c` with rotation, `--console`, `--log-dir` |
| `abb536f` | `m2-test-integracyjny` | M2.7 | `tests/test_integration.c`: the daemon controlled by apollonctl, the order of events |

### Design decisions that stay for longer

- **Protocol: JSON, one message per line**, a line limit of 1 MiB, identifiers up to 2^53 − 1 (safe in
  JavaScript). Three kinds of messages: command, response, event. Tracks through URIs with an explicit scheme
  (`local:` + a UTF-8 path with slashes), so that other sources can be added in the future.
- **Client roles decide only about the daemon's lifecycle.** `persistent` (the GUI) keeps the daemon alive,
  `transient` (`apollonctl`) doesn't. Event subscription is a separate field, `events`.
- **The lifecycle is a pure state machine** (`lifecycle.c`): no threads and no clock, the caller supplies the time.
  Four rules for ending: `quit`; the last `persistent` disconnected; there never was a `persistent` and playback
  stopped; 10 minutes of inactivity.
- **The playback state has one owner**: the controller thread. There is no lock on it; commands from session
  threads reach it through a message queue (`controller_command()` waits for the result). Thanks to that, commands
  from several clients run in the order of arrival, and events caused by a command always come before the response
  to it.
- **Sending doesn't block**: every session has a queue and its own writing thread. Above 256 messages in the queue
  only `position` events are lost; a client that doesn't receive for 2 s is disconnected.
- **Gapless in the player, not in the controller**: one `player` holds two decoders and one output. The boundary
  between tracks is a frame counter in the ring buffer; the transition is settled by a CAS on `boundary_pending`
  between the audio and decoding threads and published by a seqlock (`seq`, `track_serial = seq >> 1`). The
  controller only notices the change of `track_serial` and sends `track_changed`. With a different sample rate or
  channel count the transition takes the old path: closing the player and opening a new one (a short gap).
- **Volume in the audio thread** as a multiplication with a ramp (`gain_apply_ramp`), without conversion in the
  decoder, so a change is audible at once, without the buffer's delay.
- **A daemon without a console**: everything a human should read goes through `logfile_write()`. A console only with
  `--console` or with redirected stdout/stderr (tests, a pipe).

### Code reviews

Every step of M2 went through `/code-review`; findings were fixed before the commit, in the same step. The numbers
of findings for M2.1–M2.6 weren't recorded (the conversations in which they arose were summarized). M2.7 (level
high): 2 findings, both fixed: race conditions in the integration test itself (the second track of the queue too
short on a slow machine; the position window after `resume` depending on the time of earlier commands).

Bugs found during the work rather than in a review that are worth remembering:

- M2.5: the decoding thread threw away a decoded chunk on every pending request, also one that ended without
  clearing the buffer; the gapless test showed 4096 frames lost after `skip_to_next`.

---

## 3. Environment and building

Unchanged from `docs/M0 cycle.md` (clang 21.1.5, Meson 1.12.1, GLib 2.86.1, libFLAC 1.5.0, libmpg123 1.33.3,
miniaudio 0.11.22 and yyjson 0.12.0 as wraps). Added:

| Element | Where |
| --- | --- |
| GIO (`gio-2.0` ≥ 2.70) | tests only: `GSubprocess` for running the daemon with a time limit |
| `win_subsystem: 'windows'` | the `apollond` program; `apollonctl` stays a console program |
| `add_test_setup('default')` | `tests/meson.build`: `APOLLON_LOG_DIR=build/tests/logs` for all the tests |

There were no new dependencies in M2. Installed but not used yet: GTK4, libadwaita, SQLite.

---

## 4. Repository structure

```
common/
  protocol.h/.c          protocol codec, line framer, local: URIs
platform/
  error.h                shared PLATFORM_* codes
  file.h                 64-bit file offsets (M1)
  startup.h              UTF-8 arguments, console, Ctrl+C
  ipc.h                  transport: server and connection
  process.h              path of our own program, detached launching
  win32/                 file.c, ipc.c (named pipe), process.c, startup.c
  posix/                 file.c, startup.c; ipc.c and process.c are skeletons
daemon/                  the apollond-core library + the apollond program
  decoder*.c, ringbuf.c, output.c   as in M1
  player.h/.c            player with a next track (gapless)
  gain.h/.c              volume with a ramp (audio thread)
  queue.h/.c             queue of URIs and the current position
  controller.h/.c        controller thread: queue, player, state, volume, events
  lifecycle.h/.c         rules for ending the daemon
  ipc_server.h/.c        client sessions, hello, quit, broadcast
  logfile.h/.c           log file with rotation
  main.c                 daemon mode, --play (from M1), --version
client-cli/              apollonctl-core + the apollonctl program
  ctl_client.h/.c        connection, daemon autostart, request/response
  ctl_format.h/.c        pure functions: time, volume, status, events
  main.c                 commands
client-gtk/              empty — GUI from M4
tests/                   20 test programs, 24 Meson tests
```

---

## 5. Module specification

Conventions unchanged: functions return `int`, `0` = OK, `< 0` = an error code from the module's own `enum`;
freeing functions accept `NULL`.

### 5.1 `common/protocol.h`

```c
int  protocol_parse(const char *line, size_t len, protocol_message **out, protocol_parse_info *info);
void protocol_message_free(protocol_message *msg);
int  protocol_serialize(const protocol_message *msg, char **out_line, size_t *out_len);
int  protocol_error_response(bool has_id, int64_t id, protocol_error_code code,
                             const char *message, ...);
protocol_error_code protocol_error_from_result(int result);

int  protocol_uri_from_path(const char *path, char **out_uri);
int  protocol_uri_to_path(const char *uri, char **out_path);
bool protocol_uri_is_valid(const char *uri);

int  protocol_framer_new(protocol_framer **out);
void protocol_framer_free(protocol_framer *f);
int  protocol_framer_push(protocol_framer *f, const char *data, size_t len, size_t *consumed,
                          const char **line, size_t *line_len);   /* PROTOCOL_FRAMER_MORE = 1 */
```

- `protocol_message` is a union: `protocol_command`, `protocol_response`, `protocol_event`. The strings in a parsed
  message belong to it.
- `protocol_parse_info` says whether an `id` could be read from an invalid line (the error response then has the
  proper `id`, otherwise `null`).
- Constants: `PROTOCOL_VERSION` 1, `PROTOCOL_MAX_LINE` 1 MiB, `PROTOCOL_MAX_ID` 2^53 − 1, `PROTOCOL_VOLUME_MAX` 100.
- The examples from `docs/PROTOCOL.md` are pasted into `tests/test_protocol.c`.

### 5.2 `platform/ipc.h`, `platform/process.h`, `platform/startup.h`

```c
int  platform_ipc_default_name(char **out);          /* apollon-<user> */
int  platform_ipc_describe(const char *name, char **out);   /* \\.\pipe\... */
int  platform_ipc_server_new(const char *name, platform_ipc_server **out);
int  platform_ipc_server_accept(platform_ipc_server *s, int timeout_ms, platform_ipc_conn **out);
void platform_ipc_server_shutdown(platform_ipc_server *s);
void platform_ipc_server_free(platform_ipc_server *s);
int  platform_ipc_connect(const char *name, int timeout_ms, platform_ipc_conn **out);
int  platform_ipc_conn_read(platform_ipc_conn *c, void *buf, size_t cap, size_t *n);
int  platform_ipc_conn_write(platform_ipc_conn *c, const void *buf, size_t len, int timeout_ms);
void platform_ipc_conn_shutdown(platform_ipc_conn *c);
void platform_ipc_conn_shutdown_read(platform_ipc_conn *c);
void platform_ipc_conn_free(platform_ipc_conn *c);

int  platform_self_path(char **out);
int  platform_spawn_detached(const char *const *argv);

int  platform_console_attach(bool allow_new);
void platform_on_interrupt(void (*fn)(void *user), void *user);
```

- The named pipe is only for the current user. A name in use → `PLATFORM_ERR_BUSY` (the daemon exits with code 3:
  "already running").
- `conn_read` blocks without a time limit; it is interrupted by `conn_shutdown` from another thread. `conn_write` has
  a time limit.
- `platform_spawn_detached`: a process without a shared console, without inherited handles, working directory = the
  program's directory.
- `platform_console_attach`: when stdout or stderr already leads somewhere (a pipe, a file), it does nothing; otherwise
  it attaches to the parent's console, and with `allow_new` opens a new one if needed.
- Shared codes in `platform/error.h`: `OK` 0, `INVAL` -1, `NOMEM` -2, `ENCODING` -3, `IO` -4, `BUSY` -5, `NOT_FOUND`
  -6, `CLOSED` -7, `TIMEOUT` -8, `UNSUPPORTED` -9.

### 5.3 `daemon/ipc_server.h` and `daemon/lifecycle.h`

```c
int  ipc_server_new(const ipc_server_config *config, ipc_server **out);
int  ipc_server_run(ipc_server *s);        /* accepts in the caller's thread, until the end */
void ipc_server_stop(ipc_server *s);
int  ipc_server_broadcast(ipc_server *s, const protocol_message *event);  /* doesn't block */
void ipc_server_playback_changed(ipc_server *s, bool active);
lifecycle_exit ipc_server_exit_reason(ipc_server *s);
void ipc_server_free(ipc_server *s);
```

- Every session: a reading thread (parses, calls the handler) and a writing one (empties the queue). The handler is
  called **in parallel from the threads of all clients**.
- The server handles `hello` itself (hello first, a second hello → `bad_state`) and `quit`; it passes the rest to the
  handler, i.e. `controller_command()`.
- Constants: a limit of 64 clients, 10 min of inactivity, 2 s per write, a soft queue limit of 256 messages.
- `lifecycle` has the functions `lifecycle_conn_opened/closed`, `lifecycle_client_joined/left`, `lifecycle_quit`,
  `lifecycle_playback_changed`, `lifecycle_should_exit`, `lifecycle_idle_deadline`; the caller supplies the time.

### 5.4 `daemon/controller.h`, `daemon/queue.h`, `daemon/gain.h`

```c
int  controller_new(const controller_config *config, controller **out);
int  controller_command(controller *c, const protocol_command *cmd, protocol_response *resp);
int  controller_get_listened_ms(controller *c, int64_t *ms);
int  controller_get_underruns(controller *c, uint64_t *underruns);
void controller_stop(controller *c);
void controller_free(controller *c);
```

- `controller_config`: `output_backend` and the callbacks `emit` (an event) and `playback` (stopped ↔ playing/paused),
  called from the controller thread before the response. They must not block or call `controller_*()`.
- Every 250 ms (`CONTROLLER_POSITION_INTERVAL_MS`) the controller thread reads the player's status: it sends
  `position`, detects a gapless transition (`sync_transition`, also called before every command), the end of a track
  and errors.
- `prev` after 3000 ms (`CONTROLLER_PREV_RESTART_MS`) starts the track over.
- Files that can't be opened are skipped (a „pominięty” ("skipped") entry in the log).
- `controller_get_listened_ms` counts the time of the current track actually listened to (without skipped fragments),
  the basis for the `plays` table from M3.6.
- `queue`: `queue_add`, `queue_clear`, `queue_length`, `queue_index` (−1 = no current one), `queue_current`,
  `queue_at`, `queue_jump`, `queue_next`, `queue_prev`, `queue_reset`. Pure functions, without threads.
- `gain_apply_ramp(buf, frames, channels, from, to)` — audio thread, no allocation.

### 5.5 `daemon/player.h` (changes since M1)

```c
int  player_set_volume(player *p, float gain);
int  player_set_next(player *p, const char *path);   /* PLAYER_ERR_NEXT = -8 */
int  player_clear_next(player *p);
int  player_skip_to_next(player *p);
void player_set_tap(player *p, player_tap_fn fn, void *user);   /* for tests */
const char *player_error_text(int code);
```

- `player_status` has the new fields `track_serial` (how many gapless transitions) and `previous_end_frames` (where the
  previous track ended). The format, length and position fields always describe the track that is **audible**.
- `player_set_next` opens the file in the caller's thread (an MP3 without a LAME header is sometimes scanned in full; in
  the decoding thread that would risk an underrun). `PLAYER_ERR_NEXT`: another format, the next one already set or the
  current one already fully decoded.
- `clear_next` and `skip_to_next` are carried out by the decoding thread as a request (like a seek);
  `PLAYER_ERR_NEXT` when the transition has already happened by itself.
- MP3: `MPG123_GAPLESS` turned on explicitly; no support in the library → `DECODER_ERR_UNSUPPORTED`.

### 5.6 `daemon/logfile.h`

```c
int   logfile_open(const logfile_config *config);  /* dir, name, max_bytes, keep, echo */
void  logfile_close(void);
char *logfile_path(void);
void  logfile_write(logfile_level level, const char *fmt, ...);
char *logfile_default_dir(void);   /* APOLLON_LOG_DIR or %LOCALAPPDATA%\apollon\logs */
```

- One global log under a mutex. A line: `2026-12-09 16:15:01.733 [info] tekst`; the levels `błąd` (error), `uwaga`
  (warning), `info`, `debug`.
- Rotation: 1 MiB per file, 5 files (`apollond.log`, `apollond.1.log`, …).
- It records: the start (version, channel, output), the end with its reason, `persistent` clients connecting and
  disconnecting, every track (also gapless ones), skipped files, output errors, missing samples, GLib warnings.
  `transient` clients aren't recorded.
- It does I/O and blocks: **never from the audio thread**.

### 5.7 Programs

**`apollond`**

```
apollond [--ipc-name <name>] [--idle-timeout <seconds>]
         [--output default|null] [--log-dir <directory>] [--console]
apollond --play <file> [--output default|null]
apollond --version
```

Exit codes: 0 — a normal end, 1 — error, 2 — invalid arguments, 3 — another daemon is already running under this name.
`--play` is the mode from M1 (keyboard commands), kept for tests and listening.

**`apollonctl`**

```
apollonctl [--ipc-name <name>] [--apollond <path>] <command> [arguments]
  play [files...]   add <files...>   pause   resume   stop   next   prev
  seek <time|+time|-time>   volume [0-100]   status   watch   quit
```

- Paths are checked and turned into URIs on the apollonctl side; a bad file doesn't reach the daemon. Long lists go in
  `queue_add` batches (the line limit).
- `play` with files, `add` and `watch` start the daemon when it isn't running (looked for next to apollonctl, then in
  `PATH`); the other commands end with code 3.
- Exit codes: 0 — OK, 1 — the daemon rejected the command, 2 — wrong usage, 3 — the daemon isn't running or couldn't be
  started, 4 — a communication error.

---

## 6. Tests

| Meson test | Program | What it checks |
| --- | --- | --- |
| `version`, `apollond-version`, `apollonctl-version` | — | as in M1 |
| `logfile` | `test_logfile` | line format, appending, rotation, Polish directory names, the default directory |
| `apollond-bez-konsoli`, `apollonctl-konsolowy` | `test_subsystem` | the subsystem in the PE header: GUI for the daemon, console for apollonctl |
| `protocol` | `test_protocol` | codec, framer, URIs, examples from `PROTOCOL.md` |
| `lifecycle` | `test_lifecycle` | the four rules for ending, time supplied by hand |
| `queue`, `gain` | `test_queue`, `test_gain` | pure functions |
| `ipc-transport` | `test_ipc` | the named pipe without a daemon: a name in use, time limits, interruption |
| `ipc-server` | `test_ipc_server` | the server with its own handler: hello, order, a slow client, limits |
| `ringbuf`, `output-null`, `decoder-flac`, `decoder-mp3`, `apollond-sciezki-utf8` | — | as in M1 |
| `player` | `test_player` | as in M1 plus volume |
| `gapless` | `test_gapless` | the output compared sample by sample with a continuous sine; MP3; another format; seek, `clear_next`, `skip_to_next` |
| `controller` | `test_controller` | all commands, events, skipping files, listened time, gapless transitions |
| `apollond-ipc` | `test_daemon_ipc` | the daemon as a process: rules for ending, "already running", the log and `--console` |
| `apollonctl-format` | `test_ctl_format` | parsing time and volume, formatting status and events |
| `apollonctl` | `test_apollonctl` | commands on a real daemon, usage errors, `watch`, autostart |
| `integracja` | `test_integration` | see below |

**Integration test (M2.7).** The daemon with `--output null` controlled only by apollonctl; next to it a recorder, a
`persistent` client reading events in a separate thread. The scenario: `play` of three files, `pause`/`resume`, `seek`,
`volume`, a gapless transition, `next` to a file in another format, the end of the queue, command errors when stopped,
`play` again, a gapless `next`, `quit`, log entries. Every expected event has to be the very next one (apart from
`position`). The daemon is cleaned up also on failure: the `out:` path kills the process; the recorder is `persistent`, so
the death of the test process ends the daemon (rule 2, checked by a separate case); apollonctl gets a nonexistent
`--apollond`, so that it doesn't start a daemon on a real card.

The general rules are unchanged: ffmpeg generates the audio files during the build (added: `sine_long.flac`, 5 s, and the
`gapless_*` files), without ffmpeg the tests are SKIP; tests that play in real time have `is_parallel: false`; no test uses
a real sound card or the default IPC channel name.

---

## 7. What wasn't checked, and known limitations

**Checked by hand by the user after the steps:** `apollonctl` on a real card (M2.4), gapless by ear (M2.5), no console
window (M2.6).

**Never run:**

- The whole `platform/posix/` layer: `ipc.c` and `process.c` are skeletons returning `PLATFORM_ERR_UNSUPPORTED`, and
  nothing from posix has been compiled.
- Losing the audio device while the daemon is running (the reopening code is from M1, not tested automatically).
- Log rotation in real use over many days (the test checks it with small limits).
- 64 clients at once (the server limit).

**Known limitations:**

- cmd.exe and PowerShell don't wait for programs without a console: after `apollond --console` the prompt comes back at
  once, and the log is interleaved with it. This affects `apollond --play` the most (the keyboard shared with the shell).
  A workaround: `start /wait` or Git Bash.
- Gapless only with the same sample rate and channel count. Tracks shorter than the buffer (0.5 s) may not catch the
  gapless transition, because the controller sets the next one only after the transition.
- `clear_next`, when the buffer already contains the beginning of the next track, may give a fraction of a second of
  repetition or silence (a rare case: a queue change in the last 0.5 s of a track).
- The log shows URIs (`local:C:/...`), not paths in Windows notation.
- The file format is still recognized only by extension.
- Windows has no LeakSanitizer; leaks are checked by reading the code.
- The limitation from M1 about the console code page shared by two programs still exists (it concerns `apollonctl` in
  pipelines).

---

## 8. State of git

- The `main` branch exists locally and contains all the steps of M2 (merged one by one with `--ff-only`). The step branches
  (`m2-protokol-ipc` … `m2-test-integracyjny`) stayed, all contained in `main`.
- `origin` is `github.com/sp3c-trum/apollon`; `origin/main` stands at `1aefac1` (Initial commit). **Nothing from M1–M2 has
  been pushed**; that is for the user to decide.
- Commits in Polish, `M2.x: opis` (description), with a `Co-Authored-By` footer.

---

## 9. What's next: M3 — library

The steps from `ROADMAP.md`: an SQLite schema with migrations; a scanner in a separate thread (tags and covers through
libavformat); a rescan of changed files only; cover thumbnails in `%LOCALAPPDATA%\apollon\covers\`; FTS5 and the commands
`apollonctl scan` / `search`; play history in the `plays` table.

What matters for M3 in the current code:

- **New dependencies need approval** (`CLAUDE.md`): SQLite is installed but not hooked up; libavformat (M3.2) is a new,
  large dependency, so it is necessary to ask before adding it and to settle whether FTS5 is in the SQLite package from
  MSYS2.
- **Daemon threads**: the accepting (main) one, two per client, controller, decoding, audio. The scanner will be another;
  the database can't belong to the controller thread if a scan is not to block playback commands. To be settled: a separate
  database thread with a queue (like the controller) or an SQLite connection per thread.
- **Play history (M3.6)** has a place ready: the controller counts the listened time (`listened`) and closes it on a gapless
  transition, `next`, `stop` and the end of a track; that is where the entry for `plays` will arise. Mind the rule:
  controller callbacks must not block, so the database write goes through a queue, not in the controller thread.
- **Protocol**: `scan` and `search` are new commands, so `PROTOCOL.md` and the examples in `test_protocol.c` change
  together; possibly a scan progress event. For now the queue knows only `local:` URIs; library tracks can still play by
  path, but `track_changed` will want a title and artist.
- **Data directory**: the log uses `g_get_user_state_dir()` (`%LOCALAPPDATA%`) with an override through a variable for the
  tests; the same pattern will be useful for the database and covers (tests must not write to the user's profile).
- **Paths with Polish characters**: SQLite and libavformat get UTF-8, but libavformat on Windows opens files its own way;
  this has to be checked with a test like `apollond-sciezki-utf8`.
