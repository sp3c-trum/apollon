# apollon — report on the M0–M1 cycle and current technical specification

**English** · [Polski](M0%20cycle.pl.md)

As of 2026-12-08, commit `ee302de` (branch `m1-sciezki-utf8`).

This document describes **what is actually in the repository**: how the work went, what APIs the modules
have, what is tested and what isn't. Intentions and further steps are in `docs/SPEC.md` and
`docs/ROADMAP.md`; the working rules in `CLAUDE.md`.

Scope: the whole cycle so far, i.e. M0 (skeleton) and M1 (playback from the terminal). Both milestones are
closed; the next step is **M2.1**.

---

## 1. State at a glance

| | |
| --- | --- |
| Done | M0 (4/4 steps), M1 (6/6 steps) |
| Next step | M2.1 — the IPC protocol in `common/protocol.h` + `docs/PROTOCOL.md` |
| Build | zero warnings with `-Wall -Wextra -Wpedantic -Werror` |
| Tests | 9/9 OK under ASan + UBSan |
| Code | 40 files in the repository, about 4270 lines (including documentation) |
| Branches | a chain of branches per step; `main` **doesn't exist**, nothing has been pushed |

What the program can do today: `apollond --play <file> [--output default|null]` plays a single FLAC or MP3
file, with pause (`p`), seeking (`s <seconds>`) and quit (`q`) from the keyboard. The path may contain any
Unicode characters. `apollonctl` prints only its version. There is no IPC, queue, library or GUI yet.

The last full run:

```
$ meson setup build -Db_sanitize=address,undefined
$ meson compile -C build
$ meson test -C build --print-errorlogs
1/9 apollon:version               OK              0.52s
2/9 apollon:apollond-version      OK              0.29s
3/9 apollon:apollonctl-version    OK              0.09s
4/9 apollon:ringbuf               OK              0.21s
5/9 apollon:output-null           OK              1.64s
6/9 apollon:decoder-flac          OK              0.09s
7/9 apollon:decoder-mp3           OK              0.06s
8/9 apollon:player                OK              8.84s
9/9 apollon:apollond-sciezki-utf8 OK              2.44s

Ok:                9
Fail:              0
```

---

## 2. How the cycle went

Every step took the same route: branch → implementation → `meson test` → listening by hand →
`/code-review` → fixes → commit.

| Commit | Branch | Step | What was added |
| --- | --- | --- | --- |
| `82cf5bc` | `m0-szkielet` | — | `docs/SPEC.md`, `CLAUDE.md` |
| `c15da47` | `m0-szkielet` | M0.1–M0.4 | Meson, `.clang-format`, `.gitignore`, `ROADMAP.md`, `apollond`/`apollonctl --version`, the yyjson wrap, the `version` test |
| `4644ac4` | `m1-dekoder-flac` | M1.1 | `decoder.h`, the table of backends, the FLAC decoder, `platform/file.h` |
| `1f2ef25` | `m1-dekoder-mp3` | M1.2 | the MP3 decoder (libmpg123), gapless data from the LAME header |
| `82fd969` | `m1-ring-buffer` | M1.3 | a lock-free SPSC ring buffer, a two-thread test |
| `634aafe` | `m1-wyjscie-audio` | M1.4 | `output.h` on miniaudio (shared WASAPI) + the `null` backend |
| `530d4b5` | `m1-odtwarzacz` | M1.5 | `player.h`, the decoding thread, `apollond --play` |
| `ee302de` | `m1-sciezki-utf8` | M1.6 | `platform/startup.h`: arguments and console in UTF-8, a path test |

### M0 — preparation

- The repository was empty, and `C:\msys64\clang64\bin` didn't contain the tools. The CLANG64 packages were
  installed with pacman; the user changed `PATH`.
- A nested, empty `docs/.git` was removed (it blocked committing `docs/SPEC.md`).
- yyjson from WrapDB was built as a DLL by default, so `default_library=static` was forced.
- `SPEC.md` mentions an "M0–M9" checklist in M0 but also defines M10; `ROADMAP.md` covers M0–M10.

### M1 — design decisions that stay for longer

- **One internal format**: float32, interleaved channels, the sample rate and channel layout of the file.
  There is no resampling in apollon; the system does it (WASAPI shared).
- **The decoder is "pull"**: `decoder_read()` fills the whole buffer or reports the end. libFLAC has a "push"
  API, so the FLAC decoder keeps one block in an intermediate buffer.
- **Decoder errors are latched**: after an error every read returns the same code until `decoder_seek()`
  succeeds.
- **Three threads in the player**: control, decoding, audio. The audio thread doesn't touch any lock.
- **Seeking during playback** doesn't stop the card: the decoding thread asks the audio thread (the atomic
  `flush_req`) to clear the buffer, because a ring buffer may only be cleared from the consumer's side.
- **The decoding thread opens and closes the output**, because on Windows both operations have to come from
  the same thread (COM).
- **Program arguments don't come from `main()`**: on Windows `argv` has already been converted to the code
  page, and characters outside it are lost.

### Code reviews

Every step of M1 went through `/code-review`; findings were fixed before the commit. Exact numbers were
recorded for the last two reviews:

- **M1.5 (level xhigh): 14 remarks.** 12 fixed in the same commit, 2 (arguments outside the code page, garbled
  characters in the console) moved to M1.6 and settled there. The most important: a rejected seek during
  playback cut out up to 4096 frames of sound; a failed card start left the player in the "playing" state
  without sound; `s nan` / `s 1e30` gave undefined behavior; miniaudio's intermediate buffer lost about 10 ms on
  a pause.
- **M1.6 (level xhigh): 10 remarks.** 9 fixed, 1 stays as a described limitation (two programs in one console
  window, see chapter 7). The most important: the console stayed on code page 65001 after Ctrl+C; the tests took
  the arguments from the system but their number from `main()`, which with quotation marks on the command line
  ended in reading past the array (confirmed by ASan).

One finding from M1.1 (a `FILE*` leak when `FLAC__stream_decoder_init_FILE` fails) was judged a false alarm **from
memory of the libFLAC code, without checking the sources of version 1.5.0**.

---

## 3. Environment and building

| Element | Version / setting |
| --- | --- |
| System | Windows 11, MSYS2 in the CLANG64 environment |
| Compiler | clang 21.1.5 |
| Meson | 1.12.1 (≥ 1.7.0 required by the miniaudio wrap) |
| Standard | C17, `warning_level=3`, `werror=true`, `b_lundef=false` |
| Sanitizers | AddressSanitizer + UBSan. LeakSanitizer and TSan don't work on Windows |
| GLib | 2.86.1 (≥ 2.70 required) |
| libFLAC | 1.5.0 |
| libmpg123 | 1.33.3 (≥ 1.33.0 required — the portable 64-bit API) |
| miniaudio | 0.11.22, Meson wrap, static, playback only |
| yyjson | 0.12.0, Meson wrap, static |
| ffmpeg | 8.0 — only for generating test files |
| Installed, not used yet | GTK4 4.18.6, libadwaita 1.7.8, SQLite 3.51.0 |

`meson` and `ninja` in this installation resolve to `C:\Program Files\Meson`, not to MSYS2; the compiler and
the libraries come from `C:\msys64\clang64\bin`.

The commands are in `CLAUDE.md`. The project has version `0.1.0` and the MIT license (the field in
`meson.build`; there is no `LICENSE` file yet).

---

## 4. Repository structure

```
meson.build              project, glib_dep, list of subdirectories
common/                  version.h (generated), yyjson_dep, common_dep
platform/                file.h, startup.h + win32/ and posix/ (platform_dep)
daemon/                  the apollond-core library + the apollond program
  decoder.h/.c           decoder interface and selection
  decoder_backend.h      backend function table
  decoder_flac.c         libFLAC
  decoder_mp3.c          libmpg123
  ringbuf.h/.c           SPSC ring buffer
  output.h/.c            audio output (miniaudio)
  player.h/.c            single-file player
  main.c                 apollond --version / --play
client-cli/main.c        apollonctl --version
client-gtk/              empty (.gitkeep) — GUI from M4
tests/                   5 test programs, 9 Meson tests
subprojects/*.wrap       yyjson, miniaudio (sources downloaded, not committed)
docs/                    SPEC.md, ROADMAP.md, this file
```

All the daemon's logic is in the static library `apollond-core`, so that the tests can link it;
`daemon/main.c` is just the command line.

Meson dependencies between directories: `common_dep`, `platform_dep` (contains GLib and, on Windows,
`shell32`), `apollond_core_dep`.

---

## 5. Module specification

A common convention: functions return `int`, `0` = OK, `< 0` = error code. Every module has its own `enum`
of codes. Freeing functions accept `NULL`.

### 5.1 `daemon/decoder.h`

```c
int  decoder_open(const char *path, decoder **out);
void decoder_close(decoder *d);
const decoder_format *decoder_get_format(const decoder *d);
int  decoder_read(decoder *d, float *out, size_t frames, size_t *frames_read);
int  decoder_seek(decoder *d, int64_t frame);
```

| Code | Value | Meaning |
| --- | --- | --- |
| `DECODER_OK` | 0 | |
| `DECODER_ERR_INVAL` | -1 | invalid argument |
| `DECODER_ERR_NOMEM` | -2 | out of memory |
| `DECODER_ERR_IO` | -3 | the file can't be opened or read |
| `DECODER_ERR_UNSUPPORTED` | -4 | no decoder supports the file |
| `DECODER_ERR_FORMAT` | -5 | damaged file |
| `DECODER_ERR_SEEK` | -6 | seeking unsupported or failed |

`decoder_format`: `sample_rate`, `channels`, `bits_per_sample` (0 for lossy codecs), `total_frames` (-1 =
unknown; for a damaged file it may be too high), `seekable`, `codec` (`"flac"`, `"mp3"`).

Contract:

- The path is in UTF-8. The backend is chosen **by file extension**, regardless of letter case; the contents
  aren't probed.
- Output: interleaved float32, full scale `[-1.0, 1.0)`. Lossy codecs may exceed it; the decoder doesn't clip,
  only the output does.
- `decoder_read()` fills the whole buffer unless the stream has ended; a shorter read = end of the track, and
  further calls give 0 frames.
- On an error `*frames_read` says how many valid frames got into the buffer. The error is latched until a
  successful `decoder_seek()`.
- `decoder_seek()`: `0 <= frame <= total_frames`; out of range `ERR_INVAL` (the decoder is untouched), a stream
  without seeking `ERR_SEEK`.
- It isn't thread-safe; it must not be called from the audio thread.

A new decoder (e.g. FFmpeg) is a new `decoder_backend` structure in `decoder_backend.h` (the fields `name`,
`extensions`, `open`, `read`, `seek`, `close`) added to the list in `decoder.c`.

Backend details:

- **FLAC**: the file is opened with `g_fopen` and passed to libFLAC through `init_FILE`. Supports up to 24 bits
  without loss.
- **MP3**: our own read functions on a `FILE*` from `g_fopen` and the 64-bit `platform_file_seek/tell`. float32
  output, without resampling in mpg123. Encoder delay and padding are trimmed based on the LAME header; when
  there is none, the file is scanned to find out its length.

### 5.2 `daemon/ringbuf.h`

```c
int    ringbuf_new(size_t min_capacity, ringbuf **out);
void   ringbuf_free(ringbuf *rb);
size_t ringbuf_capacity(const ringbuf *rb);
size_t ringbuf_write(ringbuf *rb, const float *src, size_t count);   /* producer */
size_t ringbuf_read(ringbuf *rb, float *dst, size_t count);          /* consumer */
size_t ringbuf_clear(ringbuf *rb);                                   /* consumer */
size_t ringbuf_available_read(const ringbuf *rb);                    /* any thread */
size_t ringbuf_available_write(const ringbuf *rb);                   /* any thread */
```

- Exactly one thread writes and exactly one reads. The unit is a `float` sample, not a frame.
- The capacity is rounded up to a power of two. The head and tail counters are monotonic (`stdatomic.h`),
  separated by padding to a cache line.
- Apart from `new`/`free` nothing blocks, allocates or does I/O.
- A write never overwrites unread samples; it returns how many fit.
- Codes: `RINGBUF_OK` 0, `RINGBUF_ERR_INVAL` -1, `RINGBUF_ERR_NOMEM` -2.

### 5.3 `daemon/output.h`

```c
typedef void (*output_render_fn)(void *user, float *out, size_t frames);

int  output_open(const output_config *config, output **out);
void output_close(output *o);
int  output_start(output *o);
int  output_stop(output *o);
bool output_is_lost(output *o);
```

`output_config`: `backend`, `sample_rate`, `channels`, `render`, `user`.

- Backends: `"default"` or `NULL` — the system default device (WASAPI, shared mode); `"null"` — without a card,
  samples are taken at the pace of real playback and thrown away.
- Sample rate 8000–384000 Hz (`OUTPUT_MIN/MAX_SAMPLE_RATE`).
- The output opens stopped. `output_stop()` returns only when `render` is certainly not running.
- `render` gets exactly as many frames as the device wants (miniaudio without the fixed-size intermediate
  buffer); the audio thread rules apply to it.
- `output_open()` and `output_close()` from the same thread.
- A lost device can't be resumed; it has to be closed and opened again.
- Codes: `OUTPUT_OK` 0, `ERR_INVAL` -1, `ERR_NOMEM` -2, `ERR_UNSUPPORTED` -3, `ERR_DEVICE` -4.

### 5.4 `daemon/player.h`

```c
int  player_open(const char *path, const char *output_backend, player **out);
void player_close(player *p);
int  player_play(player *p);
int  player_pause(player *p);
int  player_seek(player *p, int64_t frame);
int  player_get_status(player *p, player_status *status);
```

States: `PLAYER_PAUSED` (also right after opening), `PLAYER_PLAYING`, `PLAYER_ENDED`, `PLAYER_FAILED`.

`player_status`: `state`, `error`, `position_frames`, `total_frames`, `sample_rate`, `channels`,
`bits_per_sample`, `codec`, `underruns`.

Error codes -1…-6 equal the decoder's codes (a `_Static_assert` guards this); in addition
`PLAYER_ERR_OUTPUT` = -7.

Behavior:

- The player starts paused and buffers the beginning at once, so `player_play()` gives sound without delay.
- The position is the number of frames **handed to the output**, not decoded.
- A pause keeps the buffer. Seeking while paused sets the position to the exact frame.
- An invalid seek (`< 0`, `> total_frames`, a stream without seeking) is rejected before the decoding thread is
  woken and doesn't disturb the sound.
- Seeking after the end of a track resumes playback from the new place.
- A decoder error is reported only after what had been decoded has finished playing.
- A lost output is closed and reopened every 1 s; the buffer and position stay. Meanwhile the state is
  `PLAYER_FAILED` with `PLAYER_ERR_OUTPUT`.
- One player shouldn't be controlled from several threads at once.

Internal parameters (`player.c`):

| Constant | Value | Meaning |
| --- | --- | --- |
| `PLAYER_CHUNK_FRAMES` | 4096 | how many frames one call decodes |
| buffer | 0.5 s of sound, min. 4 × 4096 frames | capacity of the ring buffer |
| `PLAYER_POLL_US` | 5 ms | how often the decoding thread checks for space |
| `PLAYER_FLUSH_TIMEOUT_US` | 500 ms | how long it waits for the audio thread after a seek |
| `PLAYER_REOPEN_INTERVAL_US` | 1 s | interval between attempts to reopen the output |

Atomics shared with the audio thread: `flush_req`, `flush_pos`, `position`, `source_done`, `ended`,
`underruns`, `refilling`. The rest of the state is under a lock and the audio thread doesn't touch it.

### 5.5 `platform/`

```c
/* platform/file.h */
int     platform_file_seek(FILE *file, int64_t offset, int whence);  /* 0 or -1 */
int64_t platform_file_tell(FILE *file);                              /* position or -1 */

/* platform/startup.h */
int  platform_args_utf8(int argc, char **argv, int *out_argc, char ***out);
void platform_console_init(void);
```

- `platform_file_*`: 64-bit file offsets (on Windows `long` has 32 bits).
- `platform_args_utf8()`: a new array of arguments in UTF-8, freed with `g_strfreev()`. On Windows it takes the
  command line in UTF-16 from the system and **ignores `argc`/`argv`**; the number of arguments may differ from
  `argc` from `main()`, so `*out_argc` has to be used from there on. Codes: `PLATFORM_OK` 0, `ERR_INVAL` -1,
  `ERR_NOMEM` -2, `ERR_ENCODING` -3.
- `platform_console_init()`: if stdout or stderr is a console, it switches it to the UTF-8 code page and restores
  the previous one on exit, also after Ctrl+C. When output goes to a file or a pipe, it does nothing.
- The posix version: the arguments are checked for being valid UTF-8 (`ERR_ENCODING` if not); the console needs no
  preparation.

Every `main()` in the project starts with these two calls.

### 5.6 Programs

**`apollond`**

```
apollond --version
apollond --play <file> [--output default|null]
```

During `--play` it reads commands from standard input (each ended with Enter): `p` — pause/resume,
`s <seconds>` — seek (fractions allowed, the value is clamped to the track length), `q` — quit. The position is
printed every 100 ms on a single, overwritten line.

Exit codes: 0 — the track finished or `q`; 1 — a file, output or playback error; 2 — invalid arguments. At the
end it prints the number of dropouts, if there were any.

This is a temporary interface for the duration of M1; in M2 it will be replaced by a daemon with IPC.

**`apollonctl`**: only `--version`.

---

## 6. Tests

| Meson test | Program | What it checks |
| --- | --- | --- |
| `version` | `test_version` | `APOLLON_VERSION` not empty; yyjson parses JSON under ASan |
| `apollond-version` | `apollond` | `--version` returns 0 |
| `apollonctl-version` | `apollonctl` | `--version` returns 0 |
| `ringbuf` | `test_ringbuf` | wrap-around, full/empty, clearing, transfer between two threads |
| `output-null` | `test_output` | start/stop, the pace of `render` calls, invalid arguments |
| `decoder-flac` | `test_decoder flac` | number of frames, formats, seeking, damaged files |
| `decoder-mp3` | `test_decoder mp3` | the same for MP3, including a file without a Xing header |
| `player` | `test_player` | playing to the end, pause, seeking while paused and during playback, errors |
| `apollond-sciezki-utf8` | `test_cli` | `apollond --play` on paths with Polish characters, Cyrillic and Japanese |

- The audio files are created during the build (`ffmpeg -f lavfi`, `custom_target` targets) in `build/tests`:
  `sine_16_44.flac`, `sine_24_96.flac`, `sine_mono_48.flac`, `sine_44.mp3`, `sine_mono_48.mp3`,
  `sine_44_noxing.mp3`. There are no sound files in the repository.
- Without ffmpeg the tests that need files end as SKIP (code 77), not FAIL. Without the `libmp3lame` encoder
  `decoder-mp3` is skipped, and `player` runs only on FLAC.
- Tests that depend on the clock (`output-null`, `player`, `apollond-sciezki-utf8`) have `is_parallel: false`.
  `player` takes about 9 s, because the `null` output keeps the pace of real playback.
- No test uses a real sound card.

---

## 7. What wasn't checked, and known limitations

**Checked only by hand by the user:** audible playback of FLAC and MP3, pause and seeking on a real card (as of
M1.5, before the fixes from the review).

**To be checked by hand after M1.6** (cmd or PowerShell, not Git Bash):

- `.\build\daemon\apollond.exe --play "C:\Muzyka\Łąka\żółw.flac"` — the file plays, and the Polish characters in
  the name and messages are correct.
- Interrupt with Ctrl+C and type `chcp` — the page from before the start should come back (usually 852), not
  65001.
- Pause and resume by ear — turning off miniaudio's intermediate buffer was tested only on the `null` output.
- From the M1 criteria in `SPEC.md`: FLAC 24 bit / 96 kHz by ear.

**Never run:**

- Losing the device and reopening the output (unplugging the card, changing the format in the system settings):
  the code exists, but there is no way to test it automatically.
- I/O errors while reading a file (e.g. a removed disk).
- A FLAC file with `max_blocksize = 0` in the header.
- The whole `platform/posix/` implementation; it has never been compiled.
- The "ffmpeg without libmp3lame" build branch.
- Restoring the console code page after Ctrl+C.

**Known limitations:**

- Two apollon programs writing to the same console window at once may restore the code page for each other too
  early (the setting belongs to the window, not the process). This will become real with `apollonctl` pipelines in
  M2. A certain solution: write to the console directly in UTF-16 with our own function instead of `printf`.
- The file format is recognized only by extension.
- Windows has no LeakSanitizer, so the "ASan without leaks" rule is checked only by reading the code.
- `apollond --play` ends with an error right after losing the output, although the player itself would try to
  reopen it.
- There is no volume control or ReplayGain yet (M4, M8).

---

## 8. State of git

- The branches form a chain, each growing out of the previous one: `m0-szkielet` → `m1-dekoder-flac` →
  `m1-dekoder-mp3` → `m1-ring-buffer` → `m1-wyjscie-audio` → `m1-odtwarzacz` → `m1-sciezki-utf8`. The last one
  contains everything.
- **The `main` branch doesn't exist** and nothing has been merged or pushed. `SPEC.md` assumes merging every step
  into `main`; that is for the user to decide. The simplest way: `git branch main m1-sciezki-utf8`.
- Commit messages are in Polish, in the form `M1.5: opis` (description).

---

## 9. What's next: M2

The next step is **M2.1**: the protocol in `common/protocol.h` and its description in `docs/PROTOCOL.md` (the
commands `play`, `pause`, `next`, `prev`, `seek`, `queue_add`, `queue_clear`, `status`; the events
`state_changed`, `track_changed`, `position`). Format: JSON, one message per line.

What matters for M2 in the current code:

- **yyjson is already hooked up** (`yyjson_dep` in `common/meson.build`), but for now only `test_version` uses it.
- **`player` plays one file.** The queue (M2.3) and gapless (M2.5) require either a player with two decoders on one
  ring buffer or a controller above it. Gapless only makes sense when the next track goes into the same ring buffer
  without stopping the output; when the sample rate or channel count changes, the output has to be reopened.
- **The `position` event** can take its data from `player_get_status()`, which is cheap and thread-safe with respect
  to the player's threads.
- **The IPC server (M2.2) goes into `platform/`**: the named pipe `\\.\pipe\apollon` on Windows. A posix version (a
  Unix socket) should be created at least as a skeleton that compiles.
- **M2.6 (apollond without a console window)** changes the meaning of `platform_console_init()` in the daemon: a
  program without a console has nothing to switch, and `--play` with keyboard commands is no longer applicable. The
  `--play` mode can then be removed or kept only for tests.
- **`test_cli.c`** shows how a test runs `apollond` as a separate process (`g_spawn_sync`), a model for the
  integration test from M2.7.
