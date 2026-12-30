# apollon — library database

**English** · [Polski](DATABASE.pl.md)

Schema version: **14**. Implementation: `daemon/db.h`, `daemon/db.c` (the migrations are there
as SQL). Tests: `tests/test_db.c`.

This document is a contract, just like `PROTOCOL.md`. The GUI reads the database directly from SQLite,
without going through the daemon, and relies on what is described here. If you change the schema or the
meaning of a column, change this document, the migration and the test at the same time.

## 1. File and access

- File: `%LOCALAPPDATA%\apollon\library.db` on Windows,
  `$XDG_STATE_HOME/apollon/library.db` elsewhere (`g_get_user_state_dir()`);
  in the portable version (`portable.ini`, `common/paths.h`) `<program>\data\library.db`.
  SQLite keeps `library.db-wal` and `library.db-shm` next to it.
- Overriding the path: `apollond --db <file>`, or without that option the environment variable
  `APOLLON_DB`. The tests set `APOLLON_DB` in `add_test_setup`, so no daemon started by a test touches
  the user's database.
- SQLite ≥ 3.35, with FTS5 (the `sqlite3` package from MSYS2; the `db` test checks this).

There are no lyrics in the database: the daemon reads them from files on demand (`lyrics_get`,
`PROTOCOL.md` "Lyrics").

### Who writes

**Only apollond.** It opens the database for writing only after taking the IPC channel, so one daemon
instance means one writing process. When the database can't be opened, the daemon writes a warning to the
log and carries on without a library (playback doesn't need it).

Within the daemon itself there are several write connections, each in its own thread: the library
commands, the scanner and the play history (`daemon/history.c`). Therefore:

- **every write transaction starts with `BEGIN IMMEDIATE`**, including a single write outside a
  transaction (`db.c` does this itself). A deferred transaction that reads first and then writes gets
  `SQLITE_BUSY` at once, without waiting for `busy_timeout`, when another connection holds the writer
  lock;
- write transactions are short: the scanner writes in batches (up to 500 tracks or every second) and
  reads files outside the transaction, so the others wait for the lock a fraction of a second at most.
  The same goes for the history: it reads the tags of files from outside the library before
  `BEGIN IMMEDIATE`.

Settings of every write connection:

| Pragma | Value | Notes |
| --- | --- | --- |
| `journal_mode` | `WAL` | persistent in the file; readers don't block the writer and vice versa |
| `synchronous` | `NORMAL` | safe with WAL; a power loss may roll back the last transactions but doesn't corrupt the file |
| `foreign_keys` | `ON` | without it, the cascades from `folders` and `playlists` don't work |
| `busy_timeout` | 5000 ms | `DB_BUSY_TIMEOUT_MS` |

### How to read (the GUI and other programs)

1. Open with `SQLITE_OPEN_READONLY` (without `SQLITE_OPEN_CREATE`). A missing file means the daemon has
   never run yet: show an empty library, don't create the file.
2. Set `PRAGMA query_only=1` and `busy_timeout` (e.g. 5000 ms).
3. Check `SELECT MAX(version) FROM schema_version`. **Any version other than the one you know means
   refusal**, not guessing: an older one means the daemon hasn't migrated the database yet, a newer one
   that the program is older than the daemon. A missing `schema_version` table also means refusal.
4. Keep read transactions short. An open read transaction holds a snapshot and keeps the daemon from
   rewinding the `-wal` file (checkpoint), so the file grows.
5. Don't assume ids are stable between scans: a track that is removed and added again gets a new id. The
   permanent key of a track is `uri`.

In C all of this is done by `db_open(path, DB_READ_ONLY, &d)` in the daemon and, in the clients, by
`db_read_open()` from `common/db_read.h` (used by `search_open()`, `common/library_query.h` and
`common/playlist_read.h`).

## 2. Conventions

- Text in UTF-8. A missing value (no tag, unknown parameter) is always `NULL`, never `''` or `0`.
- Dates (`*_at`): `INTEGER`, seconds since the Unix epoch, UTC.
- `mtime_us`: the file modification time in **microseconds** since the Unix epoch (exact comparison on a
  rescan).
- `duration_ms`: milliseconds.
- Paths: absolute, in UTF-8, with `/` slashes (`C:/Muzyka/Łąka/żółw.flac`).
- Track URI: a source prefix and a path, e.g. `local:C:/Muzyka/a.flac` (`SPEC.md`).
  The path in `local:` has the canonical form (`uri_normalize()` from `common/uri.h`, the same rule as
  for folders below); on Windows the daemon additionally takes the letter case from `tracks.uri` when a
  library track differs only in that (`PROTOCOL.md` §3).
  That is why `uri` in `tracks`, `plays` and `playlist_items` is compared with a plain `=`.
- In Opus the gain comes from the `R128_TRACK_GAIN` / `R128_ALBUM_GAIN` tags (converted to the ReplayGain
  scale: value / 256 + 5 dB), and without them from `REPLAYGAIN_*`; the peak is usually unknown.
- ReplayGain: gain in dB (`REAL`, e.g. `-6.5`), peak as an amplitude factor (`REAL`, 1.0 = full scale).
  Invalid values in tags (garbage after the number, |gain| > 60 dB, peak ≤ 0 or > 100) are `NULL`. The
  applied gain is computed by the daemon and given in the protocol (`replaygain_db`); a client doesn't
  derive it from these columns.

### Identity key (`key`)

Artists and albums are compared without regard to letter case, including letters outside ASCII (SQLite's
built-in `NOCASE` folds only ASCII, so "Ł" and "ł" would be different). That is why the daemon stores in
the `key` column the string after:

1. Unicode NFKC normalization (ligatures, full-width characters, non-breaking spaces),
2. `casefold` (e.g. "ẞ"/"ß" → "ss", "Ł" → "ł") and NFKC again,
3. removing whitespace from the ends and replacing every run of whitespace with a single space.

The rule lives in one place: `identity_key()` in `common/identity.c` (`db_key()` calls it). In the library
tables only the daemon writes the key, and readers join the tables by `id`. The stats compute the same key
from the copy of the tags in `plays` (below, "Stats"). Changing the rule means a new migration that
recomputes `artists.key` and `albums.key`.

### Album identity

When a track has a **MusicBrainz Album Id** tag (`MUSICBRAINZ_ALBUMID`; in MP3 the TXXX frame "MusicBrainz
Album Id"), that tag determines the album. Otherwise an album is the pair **(album artist, or the track
artist if there is none; album title)**. In both cases we compare keys:

```
albums.key = 'mb:' || key(musicbrainz_album_id)                  -- when the track has an MBID
albums.key = key(album_artist ?: artist) || U+001F || key(album)  -- when it doesn't
```

- Two releases with the same artist and title but different MBIDs (e.g. an original and a reissue) are
  two albums. The same MBID with a different spelling of the title or artist is one album.
- A track without an MBID goes to a different album than the tracks with one, even when the artist and
  title match. An album that is only partly tagged (some tracks with an MBID, some without) therefore
  splits into two. That is fixed in the tags, not in the database.
- A track without an album tag has no album, even when it has an MBID.
- A compilation (different track artists, a common `album_artist`, e.g. "Various Artists") is one album.
- **Compilations without an album artist.** Many files have no `album_artist` tag, so after every scan
  that changed something `db_albums_regroup()` (the rule: `daemon/album_group.c`) looks at the tracks from
  one directory with the same album title; the subdirectories "CD1", "Disc 2" count as part of the
  directory above them:
  - a single `album_artist` on some of the tracks → the whole album belongs to them;
  - "A" and "A feat. B" → an album by A; the artist of more than half of the tracks → their album;
  - otherwise a compilation: `artist_id = NULL`, `key = 'va:' || directory || U+001F || key(album)`.
    Clients then show "Various artists" (an album without an artist although its tracks have one).
  Different artists are merged only when all the tracks have a track number and no number belongs to two
  artists. A title cut to 30 characters (ID3v1) joins the only longer title in that directory that it is
  the beginning of. The tag columns (`album`, `album_artist`…) and the files don't change. The rule
  doesn't apply to tracks with an MBID.
- Apart from that, the same title by two artists without a common `album_artist` is two albums.
- A track without an album tag (or with only spaces in it) has `album_id = NULL`.
- An album without any artist has `artist_id = NULL`.
- The album's title, its artist (`artist_id`) and the artist's name come from the first track written. The
  album's `year` comes from the first track written that has one.
- **The album cover** (`albums.cover_id`) is the cover of its first track that has one. "First" in the
  order: disc, track number, file path; tracks without a disc or track number go last. Triggers
  (migration 2) recompute it whenever a track is added, changed or removed, so changing the first track's
  cover or removing that track moves the album cover to the next one.

## 3. Tables

### `schema_version`

| Column | Type | Description |
| --- | --- | --- |
| `version` | INTEGER PK | number of the migration that was run |
| `applied_at` | INTEGER NOT NULL | when it was run |

One row per migration. The current version is `MAX(version)`.

### `folders` — music directories

| Column | Type | Description |
| --- | --- | --- |
| `id` | INTEGER PK | |
| `path` | TEXT NOT NULL UNIQUE | directory path in normalized form (below) |
| `added_at` | INTEGER NOT NULL | |
| `scanned_at` | INTEGER | end of the last full scan; `NULL` = not scanned yet |

The form of the path (`db_folder_normalize()`):

- absolute and in UTF-8; a relative path is rejected,
- without `.` and `..`, with `/` slashes, without double slashes,
- without a trailing `/`, except for the root (`C:/`, `/`),
- upper-case drive letter (`c:\muzyka\` → `C:/muzyka`); other letters unchanged.

**Folders don't overlap.** A folder that equals one already added, lies inside it or contains it is
rejected (`DB_ERR_CONFLICT`, together with the id of that folder). That way every file belongs to at most
one folder, and removing a folder doesn't take tracks from another. The comparison goes by whole path
segments: `C:/Muzyka2` is not inside `C:/Muzyka`. On Windows letter case doesn't matter
(`C:/MUZYKA/Rock` is inside `C:/Muzyka`); on other systems it does.

### `artists`

| Column | Type | Description |
| --- | --- | --- |
| `id` | INTEGER PK | |
| `name` | TEXT NOT NULL | spelling from the first track |
| `key` | TEXT NOT NULL UNIQUE | identity key |

An artist is both a track artist (`tracks.artist_id`) and an album artist (`albums.artist_id`). We treat
the string from the tag as a whole: "A feat. B" is one artist.

### `covers`

| Column | Type | Description |
| --- | --- | --- |
| `id` | INTEGER PK | |
| `hash` | TEXT NOT NULL UNIQUE | SHA-1 of the image content, hexadecimal, lower case; the same image in many files is one row |
| `mime` | TEXT | `image/jpeg` or `image/png` (format of the original) |
| `width`, `height` | INTEGER | pixels of the original |
| `added_at` | INTEGER NOT NULL | |

Where the scanner gets a track's cover from:

1. The image embedded in the file (FLAC `PICTURE`, MP3 `APIC`). If there are several, "Cover (front)"
   wins, and without it the first one.
2. When there is none or it is damaged: a file in the track's directory, regardless of letter case, in the
   order `cover`, `folder`, `front` (`.jpg`, `.jpeg`, `.png`), and finally `AlbumArt_*_Large.jpg` (Windows
   Media Player). Hidden and system files count too, because that is how WMP saves `Folder.jpg`. Only
   names that start with a dot are skipped.

The supported formats are JPEG and PNG. An image that is damaged, larger than 32 MB or over 64 Mpx is
skipped and the track is stored without a cover; the scan goes on.

#### Thumbnails

There are no images in the database, only JPEG files next to it:

```
<database directory>/covers/<hash>_<size>.jpg      size: 256, 512, 1024
```

With the default database that is `%LOCALAPPDATA%\apollon\covers\`. A database given with `--db` or
`APOLLON_DB` has its own `covers` directory next to it.

- `<size>` is the longer side in pixels, with the proportions kept. **Never upscaled**: an original
  smaller than the size gives a file with the size of the original (a 300×600 cover has a 300×600
  `_1024.jpg`). All three files always exist, so the GUI doesn't have to check which one is there.
- Purpose: 256 for grids and lists, 512 for larger tiles and HiDPI screens, 1024 for the Now playing view
  and the blurred background.
- PNG transparency lands on a white background.
- Once a row is in `covers`, all its thumbnails are already on disk: the daemon writes them before the row,
  through a temporary file and a rename, so a reader never comes across half a file.
- Thumbnails without a row in `covers` (e.g. after a folder is removed) are deleted by the scanner at the
  end of a full, uninterrupted scan.

### `albums`

| Column | Type | Description |
| --- | --- | --- |
| `id` | INTEGER PK | |
| `key` | TEXT NOT NULL UNIQUE | album identity (above) |
| `title` | TEXT NOT NULL | title for display |
| `artist_id` | INTEGER → `artists` | album artist |
| `musicbrainz_album_id` | TEXT | MBID from the album's first track; `NULL` when the album doesn't come from an MBID |
| `year` | INTEGER | |
| `cover_id` | INTEGER → `covers`, ON DELETE SET NULL | album cover |
| `added_at` | INTEGER NOT NULL | |

### `tracks`

| Column | Type | Description |
| --- | --- | --- |
| `id` | INTEGER PK | |
| `uri` | TEXT NOT NULL UNIQUE | permanent key of the track |
| `path` | TEXT NOT NULL | file path |
| `folder_id` | INTEGER → `folders`, ON DELETE CASCADE | the folder the track comes from |
| `mtime_us` | INTEGER | file modification time (µs) |
| `size` | INTEGER | file size in bytes |
| `title` | TEXT | tags verbatim, for display |
| `artist` | TEXT | |
| `album_artist` | TEXT | |
| `album` | TEXT | |
| `musicbrainz_album_id` | TEXT | the MusicBrainz Album Id tag, verbatim |
| `artist_id` | INTEGER → `artists` | track artist (from `artist`) |
| `album_id` | INTEGER → `albums` | album (identity above) |
| `track_no`, `track_total` | INTEGER | track number and number of tracks |
| `disc_no`, `disc_total` | INTEGER | disc number and number of discs |
| `year` | INTEGER | |
| `genre` | TEXT | |
| `duration_ms` | INTEGER | |
| `codec` | TEXT | `flac`, `mp3`, … |
| `sample_rate` | INTEGER | Hz |
| `bits_per_sample` | INTEGER | `NULL` for lossy formats |
| `channels` | INTEGER | |
| `bitrate_kbps` | INTEGER | |
| `rg_track_gain`, `rg_track_peak` | REAL | track ReplayGain |
| `rg_album_gain`, `rg_album_peak` | REAL | album ReplayGain |
| `tags_version` | INTEGER NOT NULL | version of the rules the tags were read with (`TAGS_VERSION`, below); 0 = from before migration 10 |
| `untagged` | INTEGER NOT NULL | 1 = an untagged file: no artist (nor album artist) and no title; empty and whitespace-only values count as missing (migration 13). The columns `title`, `artist` and `album` may then hold values guessed from the path |
| `tags_origin` | INTEGER NOT NULL | 0 = tags from the file, 1 = from identification saved only in the library (migration 14). Such a file still has `untagged` = 1 but isn't counted as "untagged"; a scan keeps its values and cover until the file gets tags of its own |
| `cover_id` | INTEGER → `covers`, ON DELETE SET NULL | track cover |
| `added_at` | INTEGER NOT NULL | first added; stays on update |
| `updated_at` | INTEGER NOT NULL | last time the tags were written |
| `search_title` | TEXT | `title` after `search_fold()` (search, below) |
| `search_artist` | TEXT | `artist`, or both when `album_artist` differs, after `search_fold()` |
| `search_album` | TEXT | `album` after `search_fold()` |

**Re-reading tags** (migration 10). An incremental scan skips files with the same `mtime` and size, so a
fix in tag reading wouldn't reach them. When a row's `tags_version` is lower than `TAGS_VERSION`
(`daemon/tags.h`), the scan reads from the unchanged file only the ReplayGain and whether tags are missing,
and corrects only `rg_*`, `untagged` and `tags_version` (`db_track_retag`): ids, titles, covers, the search
index and the history stay. A file that can't be read is handled on the next scan. The daemon orders such
a scan itself, once: at startup, when the library has folders and `settings` has no `tags_version` equal to
the current one. That row is written only by a finished, uninterrupted scan.

Tag texts (`artist`, `album` …) are stored verbatim, for display. Grouping uses `artist_id` and
`album_id`.

### Indexes

`tracks(folder_id)`, `tracks(album_id, disc_no, track_no)` (an album's track list in order),
`tracks(artist_id)`, `tracks(cover_id)`, `albums(artist_id)`, `albums(cover_id)`.

### `tracks_fts` — search

An FTS5 external content table over `tracks`: `tracks` holds the text, `tracks_fts` only the index. It has
the columns `search_title`, `search_artist` and `search_album`, named as in `tracks` because that is where
`rebuild` reads the text from. `rowid` = `tracks.id`.

```
fts5(search_title, search_artist, search_album, content='tracks', content_rowid='id',
     tokenize='unicode61 remove_diacritics 2', prefix='2 3')
```

- **What is indexed is the text folded** by `search_fold()` from `common/search.c`. The query uses the same
  function, so both sides fold characters the same way:
  - without diacritics (NFKD, then removing combining marks);
  - letters that Unicode doesn't decompose, from a table: ł→l, đ/ð→d, ø→o, ß→ss, æ→ae, œ→oe,
    þ→th, ı→i, ħ→h, ŧ→t;
  - in lower case (casefold);
  - anything that isn't a letter or a digit becomes a single space.

  "Zażółć gęślą jaźń" → `zazolc gesla jazn`, "ŁÓDŹ" → `lodz`. `unicode61 remove_diacritics` alone doesn't
  turn "ł" into "l", hence our own folding.
- **Updates are done by the triggers** `tracks_fts_insert`, `tracks_fts_delete` (also on a cascade from
  `folders`) and `tracks_fts_update` (a change of `search_*`), in the same transaction as the write to
  `tracks`. The `search_*` columns are filled by the daemon in `db_track_put`.
- **Changing the rules of `search_fold()` requires a new migration** that recomputes `search_*`
  (`UPDATE tracks SET search_title = apollon_fold(title), …`) and rebuilds the index
  (`INSERT INTO tracks_fts(tracks_fts) VALUES('rebuild')`). `apollon_fold()` is an SQL function registered
  on the daemon's write connections; readers don't have it and don't need it.

**How to search** (this is what `search_query()` does):

- phrase → `search_fold()` → words → `"word"*` joined with spaces, i.e. every word as a prefix, all of them
  required, in any column and order. After folding, words contain only letters and digits, so nothing in
  the phrase becomes FTS5 syntax;
- relevance: `bm25(tracks_fts, 10, 5, 2)` (title > artist > album);
- album order (e.g. a queue made from results): album artist (or the artist without one), `albums.year`,
  album, disc, track, file path; missing values last. The result set is always the N most relevant ones,
  and the order only arranges them.

**Search in the GUI** (`search_all()`, M6.6) reads the same columns, without a migration:

- track candidates from `tracks_fts` (as above; a phrase shorter than 3 characters without `bm25`, title
  hits first) and, for phrases of 3 or more characters after folding, `instr()` on `tracks.search_*` (a
  match in the middle of a word, without an index);
- the tier is computed in C on the folded fields: EXACT (phrase = title, "artist title", "title artist"),
  WORD_PREFIX (every word of the phrase is the beginning of a word in some field), INFIX; order: tier,
  plays (`plays`, `counted = 1`), name, id;
- albums (`albums.title` + album artist) and artists (`artists.name`) are compared in C using folded names
  kept in memory; playlists by `playlists.name`;
- everything in one read transaction; the memory of names and plays is refreshed when
  `PRAGMA data_version` changes (plays are read incrementally by `plays.id`).

### `plays` — play history

One row is one playback of a track. Only the daemon writes. The controller reports the end of a playback,
and the history thread (`daemon/history.c`) writes it to the database, outside the controller and audio
threads. The data stays on the computer. The stats are computed from this table ("Stats" below).

| Column | Type | Meaning |
| --- | --- | --- |
| `id` | INTEGER PK | order of writing |
| `uri` | TEXT NOT NULL | track; **permanent key** (like `tracks.uri`) |
| `track_id` | INTEGER → `tracks(id)` ON DELETE SET NULL | the library track at the time of writing; NULL for files from outside the library and after the track is removed |
| `started_at` | INTEGER NOT NULL | start of playback, Unix seconds UTC; for a track opened while paused (a queue restored when the daemon starts, `next` while paused) the moment of resuming. Entries from before M11.1 have the moment of opening in these cases |
| `utc_offset_s` | INTEGER NOT NULL | offset of the local time zone from UTC **at the start**, in seconds (Poland: 3600 in winter, 7200 in summer) |
| `listened_ms` | INTEGER NOT NULL | the time actually listened to: without pauses and fragments skipped by seeking; a fragment heard twice (e.g. `prev` after 3 s seeks to the beginning) counts twice |
| `duration_ms` | INTEGER | track length; NULL = unknown |
| `completed` | INTEGER NOT NULL | 1: played to the end (end of file or a gapless transition to the next one) |
| `skipped` | INTEGER NOT NULL | 1: moved to another track before the end (`next`, `prev`, `play` with a position) |
| `counted` | INTEGER NOT NULL | 1: the playback counts in the stats (rule below) |
| `title`, `artist`, `album`, `album_artist` | TEXT | a copy of the tags at the time of playback: from the library, or for a file from outside it from the file itself (the title may be guessed from the name) |
| `source` | TEXT NOT NULL DEFAULT `'apollon'` | where the entry comes from: `'apollon'` (playback in the daemon); from M11 `'spotify'` (history import) |

- **When a row is created.** At the end of a file, on a gapless transition, on `next`, `prev` to another
  track, `play` with a position, `stop`, `queue_clear`, `queue_replace` and when the daemon exits. `stop`,
  `queue_clear`, `queue_replace`, daemon exit and a file error during playback give `completed = 0` and
  `skipped = 0`. **Playbacks shorter than 1 s are not recorded at all.**
- **`counted`** = `listened_ms ≥ 30 000` and (`listened_ms ≥ duration_ms / 2` or
  `listened_ms ≥ 240 000`). With an unknown length only the 4-minute condition remains. It is a
  Last.fm-style rule: what counts is listening, not seeking.
- **The local time** of an entry is `started_at + utc_offset_s`. Use this for hours of the day and days of
  the week (M11), not the computer's current time zone: the offset is stored in every row separately, so
  daylight saving time and travel come out right. An example in SQLite:
  `strftime('%H', started_at + utc_offset_s, 'unixepoch')`.
- **Grouping in the stats:** "Stats" below. `track_id` may be NULL.
- **`source`.** Imported rows (`'spotify'`, M11) may lack some fields or have them with a different meaning
  (e.g. `uri` with a different prefix). The description will come with the import. Queries about playback in
  apollon filter on `source = 'apollon'`.
- **Killing the daemon** during a track loses the entry of the current track and possibly the history
  thread's unwritten queue. On a normal exit (quit) the current track gets an entry.

Indexes: `plays(started_at)`, `plays(uri)`, `plays(track_id)` (without it `ON DELETE SET NULL` would go
through the whole table every time a track is removed) and `plays(counted, track_id)` (migration 5): the
number of plays per track (`WHERE counted = 1 GROUP BY track_id`) needs only the index, and the GUI
computes the "Most played" order from it on every library read.

### Stats (`common/stats.h`, M11.1 and M11.3)

Read from `plays` in a single pass over the **whole** table in one snapshot, without tables or indexes of
their own: discoveries and streaks need the whole history anyway. Definitions:

- **Play** (`plays` in the results): an entry with `counted = 1`.
- **Listening time**: the sum of `listened_ms` over **all** entries, including skipped ones and those too
  short to be a play: it is the sound that really played. The same applies in the summary, days and
  rankings.
- **Rankings** and the numbers of distinct tracks, albums and artists: only items with at least one play.
  Order: plays, time, name (after `search_fold()`).
- **Day with music**: a day with at least one play (`counted = 1`). A day with nothing but skipped tracks
  has a bar in the day chart but counts neither towards the number of days nor towards streaks. (In M11.1
  any entry was enough.)
- **The day** of an entry is `(started_at + utc_offset_s) / 86400`, i.e. the date on the clock at the
  start. A playback across midnight belongs entirely to the day it started.
- **Periods** follow the calendar: a week from Monday to Sunday, a month, a year; "all time" from the first
  to the last day with an entry. The range is the days `[from, to)`.
- **The previous period** has the same number of days and ends right before the current one (for March that
  is the 31 days before March 1, not February). While a period is in progress, both sides count only the
  days up to and including today: on a Wednesday, Monday–Wednesday of both weeks are compared. "All time"
  has no comparison.
- **The hour** (habit map, 7 days × 24 hours) is the hour on that same clock: the time zone and daylight
  saving time at the time of playback, not today's. The whole entry belongs to the hour it started in, so
  the sum of the cells = the listening time of the period. When the clock goes back, both 2:00 hours fall
  into one cell, and the hour skipped when summer time starts stays empty.
- **Discovery**: a track or artist whose **first play in the whole history** falls within the period. An
  earlier skip alone doesn't count. The identity is the same as in the rankings, so changing tags or moving
  a file doesn't turn a track into a discovery (both at once do, because nothing connects it with the old
  entries any more). An artist also isn't a discovery when one of their tracks from the period had already
  been played under another artist (a corrected tag). "All time" has no discoveries.
- **Streak**: consecutive days with music, with no gap; a single day off ends it. Dates count, not 24-hour
  spans, so clock changes and the turn of the year don't matter, and a playback across midnight gives only
  the day it started. A flight across the date line can skip a date and break a streak. Of equally long
  ones the later is chosen. The streak within a period is trimmed to the period; the longest ever and the
  current one are not. **The current** streak ends today or yesterday (there is still time not to break it
  today); otherwise there is none.
- All values of `source` count together.

Identity:

- **Track**: the library track from `track_id`, or when that is NULL the one with the same `uri`; then the
  only track with the same artist and title keys (a moved file), and when there are several, the only one
  from the same album. Without a match: the key (artist, title). An entry without an artist or title is
  linked only by `uri`. Changing tags therefore doesn't split a track.
- **Album**: the key (album artist, or the artist without one; album title) from the copy of the tags.
  There is no MBID in `plays`, so two releases with the same tags are one album in the stats, and changing
  the album title in the tags splits the history. An exception: a track whose album was merged by the
  library (§2, compilations) counts towards that merged album.
- **Artist**: the key of the track's **first** artist, i.e. the text before `;`, `feat`, `feat.`, `ft.` or
  `featuring` (`identity_primary_artist()`). "A feat. B" counts only for A. `&`, `,` and `/` don't split
  ("AC/DC"). The library (`artists`) still treats the field as a whole.
- **The name** is the most frequent spelling in the period, and on a tie the most recent.
- **The cover and id** come from the current library; they are missing when the item is no longer in it.

A manual check (the same result as `apollonctl stats year`):

```sql
SELECT SUM(listened_ms), SUM(counted), COUNT(*),
       COUNT(DISTINCT CASE WHEN counted THEN (started_at + utc_offset_s) / 86400 END)
FROM plays WHERE strftime('%Y', started_at + utc_offset_s, 'unixepoch') = '2026';
```

**Why there is no index and no "first plays" table** (measured in M11.3 on 150,000 entries): just reading
the whole table takes about 35 ms, with a covering index about 19 ms. The indexes would cost 4.3–6.9 MB of
the database and 10–40% slower writing of plays, and a helper table would have to reproduce in the daemon
the identity rules, which depend on the current library.

### Home page (`common/home_query.h`, M12.3)

Everything from one snapshot, without tables of its own. `plays` doesn't record which album or playlist was
being played, so:

- **Recently played albums** ("Jump back in"): albums of the tracks with `counted = 1`, starting from the
  latest start (`started_at`). An entry with an empty `track_id` looks for the track by `uri`. The GUI adds
  playlists from its own memory (`[home] playlists` in gui.ini: the id and time of the last opening or
  playing, 8 at most) and skips those that no longer exist.
- **Recently added**: `albums.added_at` descending.
- **Not played in a while**: albums with ≥ 10 plays in total and the last one ≥ 90 days ago, starting with
  the most played. Days are calendar days (the entry's local time); the 90th day already counts.
- **Recently liked**: like the "Liked songs" playlist, only tracks present in `tracks`.
- **Your week**: the stats for the current calendar week with `period_only`: only the rows of the period are
  read (the `plays_started` index), without discoveries, streaks or the comparison.

### `playlists` — playlists

| Column | Type | Description |
| --- | --- | --- |
| `id` | INTEGER PK | |
| `name` | TEXT NOT NULL | name without whitespace at the ends, never empty; **duplicates allowed** |
| `description` | TEXT | description; `NULL` = none (never `''`) |
| `created_at` | INTEGER NOT NULL | |
| `updated_at` | INTEGER NOT NULL | last change of the name, description, cover or contents |
| `cover_id` | INTEGER → `covers`, ON DELETE SET NULL | custom cover (`playlist_set_cover`); `NULL` = a mosaic of the playlist's albums |

A custom cover has a row in `covers` and thumbnails like track covers. apollon doesn't copy the original,
and the scanner doesn't know about it: if the `covers` directory is deleted by hand, the cover has to be
chosen again.

### `playlist_items` — playlist items

| Column | Type | Description |
| --- | --- | --- |
| `id` | INTEGER PK | **identity of the item**: constant when it is moved; the commands `playlist_remove` and `playlist_move` refer to items by this id |
| `playlist_id` | INTEGER NOT NULL → `playlists`, ON DELETE CASCADE | |
| `position` | INTEGER NOT NULL | order: `0 … n-1` without gaps or repeats within a playlist |
| `uri` | TEXT NOT NULL | track, canonical form; the same `uri` may appear on a playlist many times |
| `added_at` | INTEGER NOT NULL | |

The index `playlist_items_order` on `(playlist_id, position)` is deliberately not `UNIQUE`, so that the
daemon can renumber a range in one transaction without temporary conflicts. Items are read with
`ORDER BY position` (as in `common/playlist_read.c`).

- **Playlists hold `uri`, not `track_id`.** There is no foreign key to `tracks`, and no trigger or scanner
  touches `playlist_items`.
- **Unavailable item**: there is no row in `tracks` with that `uri` (the file was deleted, the folder was
  removed from the library or hasn't been scanned yet, another source). The item stays on the playlist; the
  GUI shows it as unavailable (without tags or a cover, and doesn't play it). When the scanner finds the
  file again, the track gets a new `tracks.id`, and the item **comes back by itself**, with the same `id`
  and place. The join: `LEFT JOIN tracks t ON t.uri = i.uri`, `t.id IS NULL` = unavailable.
- **Outside the library** (M6.7, no schema change): an item without a row in `tracks` whose `local:` file
  exists on disk (e.g. from an M3U import). `playlist_read` checks this with `g_file_test` (`outside` of an
  item, `outside` of a playlist, while `unavailable` counts only items without a file). The GUI plays such
  an item and shows the file name.
- Written only by the daemon (the `playlist_*` commands, `PROTOCOL.md`), every change in one
  `BEGIN IMMEDIATE` transaction; after it the daemon broadcasts `playlists_changed` and the client reads
  the database again.

### `likes` — liked songs

Migration 12 (M12.1).

| Column | Type | Description |
| --- | --- | --- |
| `id` | INTEGER PK | identity of the list row; within one command it grows in the order of `uris` |
| `uri` | TEXT NOT NULL UNIQUE | track, canonical form (like `playlist_items.uri`) |
| `liked_at` | INTEGER NOT NULL | when it was liked; another `like_add` doesn't change it |

- **No foreign key to `tracks`** and no triggers: removing a file or folder from the library doesn't undo a
  like, and when the file comes back under the same path, the item is available again (`LEFT JOIN tracks`,
  as with playlists). A file moved within the watched folders is recognized by the scanner, which changes
  its uri here (M12.2).
- The "Liked songs" playlist is this table read with `ORDER BY liked_at DESC, id`: the most recently liked
  first, and an album liked all at once in track order. `playlist_read_get` returns it under the
  conventional id −1 (`PLAYLIST_READ_LIKES_ID`); it isn't in the `playlists` table.
- Written only by the daemon (`like_add`, `like_remove`), followed by `likes_changed`.

### `tag_proposals` — suggested tags

Migration 13 (M12.7). The result of identifying untagged files. Only accepted suggestions make their way
from here to the music files and to `tracks`, through `tag_writes` (below). Only the daemon writes
(`tagger_*` in `PROTOCOL.md`); clients read `common/proposal_read.h` after `proposals_changed`.

| Column | Type | Description |
| --- | --- | --- |
| `id` | INTEGER PK | new every time the same file is identified |
| `uri` | TEXT NOT NULL UNIQUE | track, canonical form |
| `source` | INTEGER NOT NULL | 0 = not identified, 1 = AcoustID, 2 = from the file name |
| `confidence` | INTEGER NOT NULL | 0 = not identified, 1 = low, 2 = medium, 3 = high; always 1 from the file name |
| `score` | REAL | AcoustID score 0–1 |
| `artist`, `title`, `album`, `album_artist` | TEXT | the suggestion, after the user's edits |
| `track_no`, `track_total`, `disc_no`, `disc_total`, `year` | INTEGER | `NULL` = none |
| `recording_mbid`, `release_mbid` | TEXT | recording and release in MusicBrainz |
| `cover_id` | INTEGER → `covers`, ON DELETE SET NULL | cover thumbnails |
| `cover_file` | TEXT | the original (500 px) in `%LOCALAPPDATA%\apollon\tagger` |
| `file_mtime`, `file_size` | INTEGER NOT NULL | state of the file when it was identified; approval for a changed file is rejected |
| `identified_at` | INTEGER NOT NULL | |
| `decision` | INTEGER NOT NULL | 0 = undecided, 1 = accepted, 2 = rejected |
| `decided_at` | INTEGER | |
| `edited` | INTEGER NOT NULL | 1 = the user corrected the fields |

- A suggestion disappears (triggers) when the track disappears from the library, gets tags or its file
  changes. A moved file takes it along.
- `covers_keep_proposal` protects suggestion covers, like playlist covers. Files in `tagger` are deleted by
  the daemon: after every change of suggestions, after a scan and at startup it deletes those that no
  suggestion or write order refers to.

### `tag_writes` — tag writing journal

Migration 14 (M12.7 B). One row per file and click on "Apply selected". The daemon uses it to write, retry,
clean up after a crash and undo. Clients read only `state` and `reason` (`common/proposal_read.h`); the
daemon knows the rest (`daemon/tagwriter.c`).

| Column | Type | Description |
| --- | --- | --- |
| `id` | INTEGER PK | order of the orders |
| `batch` | INTEGER NOT NULL | the click: what is undone together |
| `uri` | TEXT NOT NULL | file; no foreign key, the row survives removal of the track |
| `state` | INTEGER NOT NULL | 0 = waiting, 1 = being written, 2 = written, 3 = skipped, 4 = waiting to be undone, 5 = being undone, 6 = undone, 7 = undo refused |
| `in_library` | INTEGER NOT NULL | 1 = the tags are only in the library, the file is untouched |
| `reason` | INTEGER NOT NULL | reason of the last attempt (`protocol_write_reason`, 0 = none) |
| `fields` | INTEGER NOT NULL | mask of the fields that were added to the file (`TAGWRITE_*`); undo removes only these |
| `source` … `cover_file` | | contents of the suggestion, so that it can come back after an undo |
| `before_mtime`, `before_size` | INTEGER NOT NULL | the state of the file that was approved |
| `after_mtime`, `after_size` | INTEGER | state after writing; undo requires exactly this one |
| `undo_mtime`, `undo_size` | INTEGER | state after the undo |
| `copy`, `backup` | TEXT | working files next to the original, only in states 1 and 5; the daemon deletes only files with these names |
| `requested_at`, `finished_at` | INTEGER | s since the epoch |

- A row moves to state 1 or 5 and is committed to disk (`synchronous=FULL`) before a copy appears next to
  the file. If the daemon is interrupted, the next start reads these two states.
- After writing, the daemon sets `tracks.mtime_us` = −1, so that a scan reads the file again. The trigger
  `tracks_proposal_update` ignores transitions through this value.

### `queue_items` and `queue_state` — the remembered playback queue

**Internal to the daemon: clients don't read them.** They get the queue through `queue_list`
(`PROTOCOL.md`), and the one in the database may lag by a few seconds.

| `queue_items` | Type | Description |
| --- | --- | --- |
| `position` | INTEGER PK | 0 … n−1 |
| `uri` | TEXT NOT NULL | track in canonical form; no foreign key to `tracks` (the file may disappear) |
| `play_next` | INTEGER NOT NULL | 1 = added by `queue_play_next` and not played yet |
| `original_position` | INTEGER | shuffle mode: number in the original order (0 … n−1, no repeats); NULL outside it. With incomplete or repeated numbers the daemon uses the order of `position` |

| `queue_state` | Type | Description |
| --- | --- | --- |
| `id` | INTEGER PK | always 1 (a single row) |
| `queue_index` | INTEGER NOT NULL | current position; −1 = none |
| `position_ms` | INTEGER NOT NULL | place in the current track |
| `saved_at` | INTEGER NOT NULL | time of writing, s since the epoch |
| `shuffle` | INTEGER NOT NULL | 1 = shuffle mode |
| `repeat` | INTEGER NOT NULL | 0 = no repeat, 1 = all, 2 = one track |

They are written by the `daemon/queue_store.c` thread (its own connection, `BEGIN IMMEDIATE`): the contents
as a whole (DELETE + INSERT in one transaction, 10,000 items in about 25 ms with ASan), the state alone with
a single `INSERT OR REPLACE`. They are read once, when the daemon starts.

### `settings` — daemon settings

**Internal to the daemon: clients don't read it.** They get settings through `settings_get` and change them
through `settings_set` (`PROTOCOL.md`).

| Column | Type | Description |
| --- | --- | --- |
| `key` | TEXT PK | name of the setting as in the protocol |
| `value` | TEXT NOT NULL | the value as text: a number, `true`/`false`, a device id (empty string = system default) |

A missing row means the default value, so a new setting doesn't need a migration. The table is written by
the `daemon/settings_store.c` thread (`library_watch` and `library_scan_interval_min` too) and read once,
when the daemon starts; a value from outside the protocol is skipped with a log entry.

Two rows are not settings and aren't visible in the protocol: `tags_version`, the version of the tag reading
rules with which the library has already gone through a full scan ("Re-reading tags" above), and
`untagged_count`, the last reported number of untagged files (`untagged_found` is sent only when it grows,
also after a restart).

## 4. Invariants

They are guarded by triggers, so they hold after every write, including through a cascade:

- **There is no album without tracks.** When an album's last track is removed or moved to another album (a
  tag change), the album disappears.
- **There is no artist without tracks and albums.**
- **There is no cover that no track, album, playlist or tag suggestion refers to.** An exception: a cover
  written by the scanner just before a track whose write failed.
- **An album's cover is the cover of its first track that has one** (above, "Album identity"). An album
  without any track with a cover has `cover_id = NULL`.
- **Removing a folder** removes its tracks (`ON DELETE CASCADE`), and triggers clean up the albums, artists
  and covers that lost their references as a result. An album present in two folders stays as long as it has
  tracks in either of them.
- **`tracks_fts` matches `tracks`**: every track is in the index with exactly its current `search_*` (the
  `search` test checks this with `'integrity-check'`).
- **History outlives the library.** Removing a track or folder and changing tags neither delete nor change
  `plays` rows; removing a track only sets `track_id = NULL`. An exception: a moved file (below) changes
  their `uri`.
- **Playlists outlive the library.** Removing a track, a folder or a file from disk doesn't change
  `playlists` or `playlist_items`; the item is then merely unavailable.
- **A moved file keeps everything.** When the scanner recognizes that a missing file and a new one are the
  same (size, length, tags; if the title, artist or album is missing from the tags, also the modification
  time), `db_tracks_move` in one transaction changes the track's path (the same `tracks.id` and `added_at`)
  and the `uri` in `likes`, `playlist_items`, `queue_items`, `plays`, `tag_proposals` and `tag_writes`.
  When the new path is already in the library (a copy added within 24 h before the original was deleted),
  the two tracks become one.
- **Playlist items** have `position` 0 … n−1 without gaps; deleting a playlist deletes its items (a cascade:
  `foreign_keys=ON` on every write connection, including those of the scanner and the history).
- An album or artist that something refers to can't be deleted by hand (a foreign key without a cascade).

## 5. Migrations

- A list of numbered migrations in `daemon/db.c` (`db_migrations`), from 1, without gaps.
  `DB_SCHEMA_VERSION` is the number of the last one.
- Every migration runs in a separate `BEGIN IMMEDIATE` transaction, together with its entry in
  `schema_version`. An error rolls back only that migration, and the database stays at the previous version.
- The daemon migrates on opening. A database with a version newer than the known one: refusal
  (`DB_ERR_VERSION`) without any change to the file; the daemon runs without a library.
- **A released migration must not be changed**; you can only add another one.
- Rebuilding a table (new table, copy, rename) requires `PRAGMA foreign_keys=OFF` before the transaction and
  `PRAGMA foreign_key_check` before committing it. Inside a transaction that pragma doesn't work.
- The `db` test checks every migration from an empty database and from every previous version: the schema has
  to come out identical to that of a database created from scratch.

| Version | Change |
| --- | --- |
| 1 | `folders`, `artists`, `covers`, `albums`, `tracks`, indexes and cleanup triggers |
| 2 | album cover triggers (`tracks_album_cover_*`, `albums_cover_cleanup`); covers of existing albums recomputed by the new rule |
| 3 | `tracks.search_title`, `search_artist`, `search_album` (filled in by `apollon_fold()`), the FTS5 table `tracks_fts` and its triggers |
| 4 | the `plays` table (play history) and its indexes |
| 5 | the index `plays_counted_track` on `plays(counted, track_id)` |
| 6 | the tables `playlists` and `playlist_items`, the index `playlist_items_order` |
| 7 | the tables `queue_items` and `queue_state` (the daemon's remembered queue) |
| 8 | the `settings` table (daemon settings) |
| 9 | `playlists.cover_id` (custom cover), the index `playlists_cover`, the triggers `covers_keep_playlist`, `playlists_cover_update`, `playlists_cover_delete` |
| 10 | `tracks.tags_version` (which rules ReplayGain was read with) |
| 11 | `queue_items.original_position`, `queue_state.shuffle` and `repeat` (playback modes) |
| 12 | the `likes` table (liked songs) |
| 13 | `tracks.untagged` with a partial index, the `tag_proposals` table with cleanup triggers and cover protection |
| 14 | `tracks.tags_origin`, the `tag_writes` table (tag writing journal), a corrected `tracks_proposal_update` trigger |
