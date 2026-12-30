# apollon — report on the M3 cycle and current technical specification

**English** · [Polski](M3%20cycle.pl.md)

As of 2026-12-09, commit `dd6f8d9` (M3.6), merged into `main`.

This document describes **what is actually in the repository** after M3 was closed: how the work went, what APIs
the new modules have, what is tested and what isn't. It complements `docs/M0 cycle.md` (M0–M1) and
`docs/M2 cycle.md` (M2): here are only the changes and new modules. The database schema is a contract in
`docs/DATABASE.md`, the IPC protocol is in `docs/PROTOCOL.md`, the plan in `docs/ROADMAP.md`, the working rules in
`CLAUDE.md`.

---

## 1. State at a glance

| | |
| --- | --- |
| Done | M0 (4/4), M1 (6/6), M2 (7/7), M3 (6/6 steps) |
| Next step | M4 — GUI; first the mockups of the main window in `docs/mockups/` |
| Build | zero warnings with `-Wall -Wextra -Wpedantic -Werror` |
| Tests | 30/30 OK under ASan + UBSan |
| Code | 112 files in the repository, about 28,400 lines of C (with tests); M3 is +11,500 lines in 59 files |
| Database schema | version 4 (migrations 1–4) |
| Branches | `main` contains everything and is pushed to `origin/main` |

What the program can do today, beyond what was there after M2:

- **Library.** `apollond` keeps an SQLite database (`%LOCALAPPDATA%\apollon\library.db`) with folders, tracks,
  albums, artists and covers. It scans folders in its own thread, incrementally: an unchanged file (path, mtime,
  size) isn't opened, and missing files are removed after a full walk of the folder.
- **Tags and technical data** are read by libavformat: title, artist, album artist, album, MusicBrainz Album Id,
  genre, year, track and disc numbers, ReplayGain, length, codec, sample rate, bits, channels, bitrate. When a tag is
  missing, the title, album, artist, track number and disc number are guessed from the path.
- **Covers**, embedded or from a file in the album directory, deduplicated by SHA-1, with 256/512/1024 px thumbnails
  (JPEG) in `<database directory>\covers\`.
- **FTS5 search** with Polish characters folded both ways ("lodz" finds "Łódź" and vice versa), by beginnings of words,
  in the title, artist and album.
- **Play history**: every playback ≥ 1 s goes into the `plays` table with the listened time, flags and a copy of the
  tags.
- **`apollonctl`** gained the commands `library add|remove|list`, `scan` (with a progress bar), `search <phrase>`
  (reads the database itself, without the daemon) and `play --search <phrase>`.

The last full run:

```
$ meson test -C build --print-errorlogs
 1/30 version               OK               0.73s
 2/30 apollond-version      OK               0.71s
 3/30 logfile               OK               0.43s
 4/30 apollond-bez-konsoli  OK               0.26s
 5/30 apollonctl-konsolowy  OK               0.25s
 6/30 apollonctl-version    OK               0.23s
 7/30 lifecycle             OK               0.20s
 8/30 queue                 OK               0.12s
 9/30 gain                  OK               0.07s
10/30 protocol              OK               0.85s
11/30 db                    OK               4.39s
12/30 ipc-transport         OK               1.34s
13/30 ipc-server            OK               2.17s
14/30 ringbuf               OK               0.16s
15/30 output-null           OK               1.53s
16/30 decoder-flac          OK               0.16s
17/30 decoder-mp3           OK               0.12s
18/30 player                OK               9.80s
19/30 gapless               OK              10.27s
20/30 apollond-sciezki-utf8 OK               2.76s
21/30 controller            OK              25.43s
22/30 history               OK              38.35s
23/30 apollond-ipc          OK               9.55s
24/30 apollonctl-format     OK               0.04s
25/30 apollonctl            OK              11.08s
26/30 integracja            OK               5.64s
27/30 tags                  OK               0.24s
28/30 scanner               OK              27.88s
29/30 covers                OK               0.40s
30/30 search                OK              10.32s

Ok:                30
Fail:              0
```

---

## 2. How the cycle went

Every step took the same route: branch → plan (approved by the user, often with corrections) → implementation →
`meson test` → review → fixes at once → manual check by the user → commit → a new branch from the previous one. The M3
branches form a single linear history; they went into `main` together, fast-forward, at the end of the cycle.

| Commit | Branch | Step | What was added |
| --- | --- | --- | --- |
| `e445692` | `m3-baza-biblioteki` | M3.1 | `daemon/db.c` (WAL, migrations in transactions, `schema_version`), the tables `folders`, `artists`, `covers`, `albums`, `tracks` with cleanup triggers, album identity, `apollond --db`, `docs/DATABASE.md` |
| `54af45b` | `m3-tagi` | M3.2 | `daemon/tags.c`: metadata through libavformat on our own AVIOContext (g_fopen), guessing from the path, the files `tests/tags/*.ffmeta` |
| `4da3ce7` | `m3-skaner` | M3.3 | `daemon/scanner.c` (thread, own connection, batches, interruption), `daemon/library.c`, the `library_*` commands and events, `apollonctl library` and `scan` |
| `0d32a02` | `m3-okladki` | M3.4 | `daemon/covers.c` (decoding and scaling with FFmpeg, 256/512/1024 thumbnails), migration 2 (album cover), image cache during a scan |
| `0e846e9` | `m3-wyszukiwanie` | M3.5 | `common/search.c` (`search_fold`, read-only queries), migration 3 (`search_*`, `tracks_fts`), `apollonctl search` and `play --search` |
| `dd6f8d9` | `m3-historia` | M3.6 | migration 4 (`plays`), the controller's `played` callback, `daemon/history.c` with its own thread and connection |

Step 3 of the ROADMAP ("a rescan covers only changed files") came together with M3.3, and `apollonctl scan` with it;
the commit numbering is therefore one ahead of the ROADMAP numbering from M3.3 on (commit M3.4 is the covers, i.e. item 4).

### Design decisions that stay for longer

- **The database is read directly by clients.** The GUI (M4) and `apollonctl search` open SQLite read-only, without the
  daemon. The contract is `docs/DATABASE.md`: a schema version other than the known one means refusal, not guessing. Only
  apollond writes.
- **Several RW connections in one process**, each in its own thread: library commands, scanner, history. Every write starts
  with `BEGIN IMMEDIATE` (with two writers a deferred transaction gets `SQLITE_BUSY` without waiting). Files are read
  outside the transaction, so the writer lock lasts fractions of a second.
- **Migrations are only appended.** A released migration must not be changed. The `db` test compares a dump of the schema
  after every migration path with a database created from scratch.
- **Invariants in triggers, not in C**: there is no album without tracks, artist without references or cover without
  references; the album cover is the cover of the first track that has one (migration 2); `tracks_fts` matches `tracks`
  (migration 3). They also hold on a cascade from `folders`.
- **Album identity**: MusicBrainz Album Id, and without it (album artist or artist; title) by NFKC + casefold keys. The
  permanent key of a track is `uri`, not `id`.
- **FFmpeg never gets a path**: libavformat reads through our own AVIOContext on a `FILE*` from `g_fopen`, so Polish
  characters in names work. The first `tags_read()` silences the FFmpeg log in the whole process.
- **Character folding in one place** (`search_fold`): the same function fills the `search_*` columns on writing and
  processes the query. Changing its rules requires a migration that recomputes `search_*` (the SQL function
  `apollon_fold`). A `_Static_assert` guards `SEARCH_SCHEMA_VERSION == DB_SCHEMA_VERSION`.
- **The controller doesn't know the database.** It reports the end of a playback with the `played` callback, and
  `history_record` only queues it; the history thread does the writing. Playback commands never wait for the database (the
  "database busy" test).
- **A scan doesn't let the daemon end**: while it runs, rule 4 (inactivity) is suspended and rule 3 (playback stopped) is
  postponed.

### The user's corrections to the plans

- **M3.4**:
  - a hash → result cache for the duration of a scan (12 tracks with the same JPEG = one decoding, the counter
    `covers_decoded`);
  - the 1024 px size without upscaling;
  - `covers_find_folder_image` doesn't skip hidden or system files (Windows Media Player saves `Folder.jpg` that way), only
    names starting with a dot; `AlbumArt_*_Large.jpg` at the end of the list.
- **M3.5**: `play --search` arranges the queue in album order, and `search` displays results by relevance
  (`SEARCH_ORDER_RANK` / `SEARCH_ORDER_ALBUM`).
- **M3.6**: the columns `utc_offset_s` (the time zone at the time of playback, for the hourly stats in M11) and `source`
  (`'apollon'`, and from M11 the `'spotify'` import).

### Bugs found during the work that are worth remembering

- **M3.4**: the transparent test PNG had an alpha of 255. `-vf format=rgba` doesn't work; `format=rgba` has to be in the
  lavfi graph itself.
- **M3.4**: `g_file_set_contents` failed in `%TEMP%` (chmod on a short path name), so the tests write through `g_fopen`.
- **M3.5**: after migration 3 the FTS index was empty. The external content `'rebuild'` reads columns with the names of the
  FTS columns from `tracks`, and those were called `title` etc., i.e. the raw text instead of the folded one. The FTS
  columns are now called `search_title`, `search_artist` and `search_album`.
- **M3.5**: `db_track_put` failed on a version 1 database because it already knows the columns from migration 3. The
  migration test inserts old data with raw SQL.
- **M3.5**: in text mode Windows turns `\n` into `\r\n` in a pipe, so the `apollonctl` tests don't look for `"\n"` in the
  output.
- **M3.6**: a 752 ms track gives no history entry (the 1 s threshold), so the history test files have to last over 1 s.

Code reviews: findings were fixed before the commit, in the same step. The numbers of findings weren't recorded (the
conversations in which they arose were summarized).

### Performance (Windows, a build with ASan + UBSan)

| Measurement | Result |
| --- | --- |
| First scan of 2000 FLAC files, before covers (M3.3) | 6.8–7.2 s |
| The same with covers (M3.4) | 7.66 s |
| The same with FTS5 (M3.5) | 9.16 s; FTS5 flushes data on every SAVEPOINT in `db_track_put`, about 0.4 ms per track |
| A query on 10,000 tracks | 4–7 ms on average, 18–52 ms at the longest (depending on load); test threshold 500 ms |
| Without the FTS prefix index | writing faster by about 1.7 s per 10,000 tracks, but the slowest query 43 ms; the index stays |

---

## 3. Environment and building

Unchanged from M0/M2 apart from new dependencies (approved by the user):

| Dependency | Version in MSYS2 | Required | Where |
| --- | --- | --- | --- |
| SQLite (`sqlite3`, with FTS5) | 3.51.0 | ≥ 3.35 | `meson.build` (shared: the daemon and `common/search.c`) |
| libavformat | 62.3.100 | ≥ 61 | daemon: tags |
| libavcodec | 62.11.100 | ≥ 61 | daemon: decoding and encoding covers |
| libavutil | — | ≥ 59 | daemon |
| libswscale | 9.1.100 | ≥ 8 | daemon: scaling covers |

- `sqlite_dep` is declared in the main `meson.build`, because `common/` uses it.
- The tests set `APOLLON_DB` and `APOLLON_LOG_DIR` in `add_test_setup`, so no test touches the user's database, thumbnails
  or log.
- ffmpeg generates the test files during the build. M3 added: files with tags from `tests/tags/*.ffmeta`, the covers
  `cover_1200x600.jpg`, `cover_300x600.png` (transparent), `cover_64.png`, `tags_cover.flac`, `tags_apic.mp3` and
  `history_long.flac` (15 s).

---

## 4. Repository structure (new in M3)

```
common/
  search.h/.c            search_fold, reading the database and FTS queries (apollonctl, GUI)
platform/
  file.h                 + platform_path_case_insensitive, platform_file_set_hidden_system
daemon/
  db.h/.c, db_internal.h database: connections, migrations 1–4, writes
  tags.h/.c              file metadata through libavformat
  covers.h/.c            covers: hash, decoding, thumbnails, cleanup
  scanner.h/.c           scan thread, batches in transactions
  library.h/.c           library_* commands (client threads ↔ scanner)
  history.h/.c           play history thread
client-cli/
  main.c                 + library, scan, search, play --search, --db
  ctl_format.h/.c        + scan progress, search result line
tests/
  test_db.c, test_tags.c, test_scanner.c, test_covers.c, test_search.c,
  test_history.c; tags/*.ffmeta
docs/
  DATABASE.md            database contract with the GUI
```

---

## 5. Module specification

Conventions unchanged: functions return `int`, `0` = OK, `< 0` = an error code from the module's own `enum`; freeing
functions accept `NULL`.

### 5.1 `daemon/db.h`

```c
int  db_open(const char *path, db_mode mode, db **out);   /* DB_READ_WRITE | DB_READ_ONLY */
void db_close(db *d);
char *db_default_path(void);              /* APOLLON_DB or %LOCALAPPDATA%\apollon\library.db */
int  db_schema_version(db *d, int *out);
int  db_begin(db *d);  int db_commit(db *d);  int db_rollback(db *d);

char *db_folder_normalize(const char *path);
int  db_folder_add(db *d, const char *path, int64_t *id);     /* DB_ERR_CONFLICT on overlap */
int  db_folder_remove(db *d, int64_t id);
int  db_folder_list(db *d, db_folder **out, size_t *count);
int  db_folder_find(db *d, const char *path, int64_t *id);
int  db_folder_set_scanned(db *d, int64_t id, int64_t at);
int  db_folder_tracks(db *d, int64_t folder_id, db_folder_track_fn fn, void *user);

int  db_cover_put(db *d, const char *hash, const char *mime, int w, int h, int64_t *id);
int  db_cover_hashes(db *d, void (*fn)(void *user, const char *hash), void *user);

int  db_track_put(db *d, const db_track *t, int64_t *id);     /* atomic, also inside db_begin */
int  db_track_remove(db *d, const char *uri);
int  db_track_by_uri(db *d, const char *uri, db_track_info *out);   /* id 0 = none */
int  db_play_add(db *d, const db_play *p, int64_t *id);
char *db_key(const char *text);           /* NFKC + casefold + collapsed spaces */
```

- `DB_SCHEMA_VERSION` 4, `DB_BUSY_TIMEOUT_MS` 5000. Codes: `INVAL`, `NOMEM`, `IO`, `VERSION`, `READONLY`, `CONSTRAINT`,
  `SQL`, `BUSY`, `CONFLICT`.
- An RW connection: WAL, `synchronous=NORMAL`, `foreign_keys=ON`, the SQL function `apollon_fold`. A single write outside
  `db_begin` is a `BEGIN IMMEDIATE`, inside it a `SAVEPOINT`.
- One `db` = one connection, used from one thread at a time. **Never from the audio thread or from controller callbacks.**
- The tables and their meaning: `docs/DATABASE.md`.

### 5.2 `daemon/tags.h`

```c
int  tags_read(const char *path, const char *root, tags_info **out);
void tags_free(tags_info *t);
void tags_drop_cover(tags_info *t);
const char *tags_error_text(int rc);
```

- `tags_info`: strings (NULL = missing), numbers (0 = missing), ReplayGain (NAN = missing), technical data, `guessed`
  (`TAGS_GUESSED_TITLE|ARTIST|ALBUM|TRACK|DISC`) and the bytes of the embedded cover (`cover_data`, `cover_size`,
  `cover_mime`; "Cover (front)" preferred).
- `root` limits guessing from directories (it doesn't reach the library folder or above).
- `avformat_find_stream_info` only when the header doesn't give the length (MP3 without Xing).

### 5.3 `daemon/covers.h`

```c
void covers_hash(const uint8_t *data, size_t size, char hash[41]);   /* SHA-1 hex */
int  covers_prepare(const uint8_t *data, size_t size, const char *hash, const char *dir,
                    covers_info *out);        /* thumbnails, when there are none */
int  covers_image_size(const uint8_t *data, size_t size, int *w, int *h);
int  covers_find_folder_image(const char *dir, char **path);
char *covers_dir_for_db(const char *db_path);
char *covers_thumb_path(const char *dir, const char *hash, int size);
int  covers_sweep(const char *dir, bool (*keep)(void *, const char *), void *user, int *removed);
```

- Thumbnails `<dir>/<sha1>_<256|512|1024>.jpg`, without upscaling smaller images. The pipeline: libavcodec
  (`err_recognition` EXPLODE, limits of 64 Mpx and 32 MB) → libswscale `SWS_AREA` to RGBA → alpha onto a white background →
  YUVJ420P → MJPEG q 3. Atomic write: `.tmp` + `g_rename`.
- An image from the directory: `cover`, `folder`, `front` (`.jpg`/`.png`, regardless of letter case), and at the end
  `AlbumArt_*_Large.jpg`; hidden and system files are considered, names starting with a dot aren't.
- Codes: `INVAL`, `NOMEM`, `IO`, `FORMAT`, `TOO_BIG`. A cover error doesn't interrupt the scan: the track goes in without it
  (`covers_failed`).

### 5.4 `daemon/scanner.h` and `daemon/library.h`

```c
int  scanner_new(const scanner_config *config, scanner **out);
int  scanner_start(scanner *s, int64_t *scan_id);   /* a scan not yet started isn't duplicated */
void scanner_cancel_and_wait(scanner *s);
void scanner_free(scanner *s);

int  library_new(const library_config *config, library **out);
bool library_handles(protocol_cmd cmd);
int  library_command(library *lib, const protocol_command *cmd, protocol_response *resp);
void library_free(library *lib);
```

- The scanner: its own thread and RW connection; batches of up to 500 tracks or every 1 s; progress every 250 ms (`report`),
  the end exactly once per `scan_id` (also when interrupted). `scanner_stats`: `total`, `scanned`, `changed`, `removed`,
  `failed`, `tags_read`, `covers_decoded`, `covers_generated`, `covers_failed`, `cancelled`.
- Per scan: a cache of images (hash → result) and of directory covers; after an uninterrupted scan `covers_sweep` deletes
  thumbnails without a row in `covers`.
- Missing files are removed only by a full walk of a folder (a disconnected drive deletes nothing).
- `library` connects client threads with the scanner. The lock order is described by the comment at the beginning of
  `library.c`; scanner callbacks must not take library locks.

### 5.5 `common/search.h`

```c
char *search_fold(const char *text);
char *search_default_db_path(void);
int  search_open(const char *db_path, search **out);   /* read-only, query_only */
int  search_query(search *s, const char *phrase, size_t limit, search_order order,
                  search_hit **hits, size_t *count);
void search_hits_free(search_hit *hits, size_t count);
void search_close(search *s);
```

- `search_fold`: valid UTF-8 → casefold → NFKD → without combining marks → a table (ł→l, đ/ð→d, ø→o, ß→ss, æ→ae, œ→oe, þ→th,
  ı→i, ħ→h, ŧ→t) → every character that isn't a letter or digit becomes a single space.
- The query: words as `"word"*` joined with AND; choosing the N best by `bm25(tracks_fts, 10, 5, 2)`, then the order RANK or
  ALBUM (album artist or artist, year, album, disc, track, file).
- Codes: `INVAL`, `NOMEM`, `NO_DB` (the daemon hasn't run yet), `VERSION`, `SQL`.

### 5.6 `daemon/history.h` and changes in `daemon/controller.h`

```c
typedef struct {
    const char *uri;
    int64_t started_at; int32_t utc_offset_s;
    int64_t listened_ms; int64_t duration_ms;
    bool completed, skipped;
} controller_play;
/* controller_config: + void (*played)(void *user, const controller_play *play); */

bool history_counted(int64_t listened_ms, int64_t duration_ms);
int  history_new(const char *db_path, history **out);
void history_record(history *h, const controller_play *play);   /* only queues */
void history_flush(history *h);                                  /* tests */
void history_free(history *h);                                   /* writes the rest */
```

- `played` is called exactly once for every opening of a track: at the end of the file and on a gapless transition
  (`completed`), on `next`, `prev` to another track and `play` with a position (`skipped`), on `stop`, `queue_clear`, exit and
  a file error (both false). `prev` after 3 s seeks to the beginning: that is still the same entry.
- The history thread collects a batch from the queue, matches the track by `uri` (track_id and a copy of the tags), reads the
  file's tags for files from outside the library (before `BEGIN IMMEDIATE`) and writes everything in one transaction.
- `HISTORY_MIN_MS` 1000 (shorter ones aren't recorded). `counted`: ≥ 30 s and (≥ half or ≥ 4 min).
- `main.c`: `controller_free` (hands over the last entry) → `history_free` → `library_free` → `ipc_server_free`. Without a
  library there is no history either.

### 5.7 Protocol

Added: the commands `library_add_folder`, `library_remove_folder`, `library_folders`, `library_scan` and the events
`library_scan_progress` and `library_scan_finished` (`docs/PROTOCOL.md`, examples in `tests/test_protocol.c`). The `library_*`
commands don't wait in the controller's queue. Scan events carry a `scan_id` and may arrive before the response to
`library_scan`. Search and history didn't change the protocol.

### 5.8 Programs

**`apollond`**: added the option `--db <file>` (without it `APOLLON_DB`, then the default path). The database is opened after
taking the IPC channel. When that fails, the daemon runs without a library and history (a warning in the log, `library_*`
commands → `bad_state`).

**`apollonctl`**

```
apollonctl [--ipc-name <name>] [--apollond <path>] [--db <file>] <command>
  play --search <phrase>      replace the queue with the results (album order, up to 1000)
  library add|remove <directory>   library list
  scan                        scan with a progress bar
  search <phrase>             up to 50 results by relevance; reads the database itself, without the daemon
```

A result line: `Title — Artist · Album  3:45`.

---

## 6. Tests

New and changed in M3:

| Meson test | Program | What it checks |
| --- | --- | --- |
| `db` | `test_db` | a fresh database, every migration path = the schema from scratch, a failed migration, a newer version, album identity, folders and conflicts, cascades and triggers, album cover, migrations 2–4 on old data, `plays`, read-only, Polish paths, two writers |
| `tags` | `test_tags` | FLAC/MP3 with tags from `.ffmeta`, guessing from the path, embedded covers (front before back), MP3 without Xing, Polish names |
| `scanner` | `test_scanner` | the first scan and a rescan (zero `tags_read` without changes), changes and disappearances, interruption, covers (one decoding per image, a hidden `Folder.jpg`, thumbnail cleanup), the search index after a scan |
| `covers` | `test_covers` | hash, sizes and proportions of thumbnails, no upscaling, transparency, damaged and too large images, choosing a file from the directory |
| `search` | `test_search` | character folding, prefixes, many words, both orders (the same results, ALBUM by discs and tracks), index updates on a tag change and removal (`integrity-check`), read-only, time on 10,000 tracks |
| `history` | `test_history` | `counted` at the boundaries; played to the end (track_id, a copy of the tags, `started_at`, `utc_offset_s`, `source`); skipped after 10 s; pause; seeking; gapless through three tracks; `next` with a prepared next track; `queue_clear`; shorter than 1 s; quit; history after a track is removed; a file from outside the library; database busy (a command < 200 ms) |
| `controller` | `test_controller` | + the reasons in the `played` callback |
| `protocol` | `test_protocol` | + the `library_*` examples |
| `apollonctl`, `apollonctl-format` | — | + `library`, `scan`, `search`, the `play --search` queue in album order, formatting progress and results |

---

## 7. What wasn't checked, and known limitations

**Checked by hand by the user after the steps:** a scan of a real library (M3.3), covers and thumbnails (M3.4), search and
`play --search` (M3.5). History (M3.6): still to be checked by hand are listening to a record with a skip and a pause, a gapless
record and killing the daemon during a track (the list is in the description of the step).

**Never run:**

- The `platform/posix/` layer (still never compiled; the new `platform_file_set_hidden_system` returns `UNSUPPORTED` there).
- A library of 50,000+ tracks and a scan over the network (an SMB share).
- Real stats from `plays` (M11): `counted` at 30 s and 4 min is checked only by the function `history_counted`, because the
  "null" output plays in real time.

**Known limitations:**

- FTS5 costs about 0.4 ms per track written (a flush at the SAVEPOINT); the first scan of 2000 files takes about 9 s under
  ASan.
- `track_changed` and `status` still don't carry a title or artist, only the URI and audio format. The GUI in M4 will take them
  from the database by `uri`, or the protocol will get metadata fields.
- The first `tags_read()` silences the FFmpeg log in the whole process.
- Killing the daemon loses the history entry of the current track (allowed by the specification).
- The history covers only playback in the daemon (`source = 'apollon'`); the Spotify import comes only in M11.
- Windows has no LeakSanitizer, so leaks are checked by reading the code.
- The limitations from M2 (gapless only within one format, the console with `--console`) are unchanged.

---

## 8. State of git

- `main` contains M3.1–M3.6 and this report, merged fast-forward from the branch `m3-historia` (the step branches form a single
  linear history and all are in `main`).
- `origin` is `github.com/sp3c-trum/apollon`; `main` is pushed (it also contains M1–M2, which hadn't been pushed before). The
  step branches stayed local.
- Commits in Polish, `M3.x: opis` (description), with a `Co-Authored-By` footer.

---

## 9. What's next: M4 — GUI

The steps from `ROADMAP.md`: mockups in `docs/mockups/`, an AdwApplication skeleton with an IPC client in the GLib loop and daemon
autostart, `style.css` from day one, a sidebar and an album grid with thumbnails, an album view (GtkColumnView), a bottom playback
bar, a Now playing view.

What matters for M4 in the current code:

- **The GUI reads the library data itself** from SQLite, read-only, according to `docs/DATABASE.md` (the section "How to read").
  The schema version has to be exactly 4. Useful: `common/search.c` as a model for opening and queries, the index
  `tracks(album_id, disc_no, track_no)` for an album's track list, `albums.cover_id` → `covers.hash` → `covers_thumb_path`.
- **Thumbnails** lie next to the database (`<database directory>\covers\<sha1>_<size>.jpg`). 256 px for the grid, 512 for the album
  view, 1024 for Now playing. Smaller originals aren't upscaled, so a 1024 file may have fewer pixels.
- **Refreshing views after a scan**: the `library_scan_finished` event (the GUI as a `persistent` client with `events`). To be
  decided whether a "library changed" event outside a scan will be needed.
- **Metadata of the current track**: see the limitation about `track_changed` above; a decision in the plan of M4.1 or M4.5.
- **An IPC client in GLib**: `client-cli/ctl_client.c` works in a blocking way. The GUI needs an asynchronous version (GIO/GSource
  on the named pipe), without threads touching GTK.
- **Styles only in CSS** (`client-gtk/data/style.css`), and in C only classes, otherwise the themes from M7 won't work.
