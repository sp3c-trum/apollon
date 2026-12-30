# apollon — IPC protocol

**English** · [Polski](PROTOCOL.pl.md)

Protocol version: **1**. Codec implementation: `common/protocol.h`, `common/protocol.c`.
Tests: `tests/test_protocol.c` (the examples from this document are pasted there verbatim, so when you
change the document, change the test too).

The protocol connects the daemon `apollond` with its clients (`apollon`, the mini player, `apollonctl`).
It is the same on every system; only the transport differs, and that belongs to the `platform/` layer
(`platform/ipc.h`):

- Windows: the named pipe `\\.\pipe\apollon-<user name>`, available only to the user who started the
  daemon; connections from the network are rejected.
- Linux: a Unix socket (not implemented yet).

One daemon runs under a given name. A second `apollond` prints `apollond: już działa (…)`
("already running") and exits with code 3.

## 1. Framing

- One message is one JSON object on one line, in UTF-8, terminated by `\n`. A `\r` right before `\n` is
  tolerated. Empty lines are skipped.
- There is no newline character inside a message (in JSON strings it is written in its escaped form,
  `\n`).
- **Line limit: 1 MiB (1,048,576 bytes) including `\n`.** A longer line is discarded in full up to the
  nearest `\n`; the sender gets a response with the error `too_long` and `"id":null`, and the connection
  keeps working.
- **The client splits a large `queue_add` into several messages** so that none exceeds the limit. The order
  of messages on one connection is preserved, so the order of the tracks is too.
- JSON is strict: no comments, trailing commas, `NaN` or `Infinity`. Invalid UTF-8 is a `parse_error`.
- A damaged message never breaks the connection and never stops the daemon; it always ends with an error
  response.

## 2. Three kinds of messages

| Kind | Direction | Shape | Recognized by the field |
| --- | --- | --- | --- |
| command | client → daemon | `{"id":N,"cmd":"...","args":{...}}` | `cmd` |
| response | daemon → client | `{"id":N,"ok":true,"result":{...}}` or `{"id":N,"ok":false,"error":{...}}` | `ok` |
| event | daemon → client | `{"event":"...",...}` — without `id` | `event` |

- `id` is an integer from 0 to 2^53−1, chosen by the client. The response carries the same `id`. The daemon
  doesn't check whether `id`s repeat.
- `args` may be omitted when a command has no arguments. If present, it must be an object.
- `result` is omitted when a command returns nothing.
- When a command's `id` couldn't be read (damaged JSON, line too long), the response has `"id":null`.
- **Unknown fields are ignored**: that is how the protocol grows without a version change. When a key is
  repeated, its first occurrence counts.
- Every command gets exactly one response. Responses on one connection come back in the order of the
  commands; events may appear between them.

All numbers in the protocol are integers. Time is in milliseconds, volume on a scale of 0–100.

## 3. Tracks: URIs

A track is identified by a URI with a source prefix (the model from `docs/SPEC.md`, "Data model and music
sources"):

```
local:C:/Muzyka/Łąka/żółw.flac
subsonic:serwer/id            (in the future)
```

- Form: `scheme:rest`. The scheme matches `[a-z][a-z0-9+.-]*`, the rest is not empty.
- There is no percent-encoding: the rest is raw UTF-8.
- In the `local` source the rest is an absolute file path with the `/` separator. Relative paths are
  expanded by the client before it builds the URI, because the daemon has a different working directory.
- The codec checks only the shape. Whether the scheme is supported and the file exists is decided by the
  daemon (errors `bad_args`, `not_found`). Note: to the codec `c:/plik.flac` looks like a URI with the
  scheme `c`; only the daemon will reject it.

`protocol_uri_from_path()` turns a path into a `local:` URI, `protocol_uri_to_path()` extracts the path
again.

**Canonical form.** The daemon brings every `local:` URI from `queue_add`, `queue_replace`, `queue_insert`,
`queue_play_next` and `playlist_add` to the same form in which the scanner stores library tracks
(`uri_normalize()` from `common/uri.h`, the same as folder paths in `DATABASE.md`):

- an absolute path (relative → `bad_args`), the `/` separator, no `.`, `..` or double `/`, no trailing `/`
  except for the root, an upper-case drive letter;
- on a system that doesn't distinguish letter case (Windows): if the library has a track whose URI differs
  only in letter case, the daemon uses that spelling. Without such a track the spelling given by the client
  stays.

So `local:c:\Muzyka\.\a.flac` and `local:C:/muzyka/a.flac` go into the queue, history and playlist as
`local:C:/Muzyka/a.flac` if that is how the scanner stored it. Other schemes pass unchanged. Responses and
events (`queue_list`, `track_changed`) carry the canonical form, not the one from the command.

The `track` object describes a track in responses and events:

| Field | Type | Meaning |
| --- | --- | --- |
| `uri` | string | track URI |
| `duration_ms` | number | duration; −1 = unknown |
| `sample_rate` | number | Hz |
| `channels` | number | number of channels |
| `bits_per_sample` | number | 0 for lossy codecs |
| `codec` | string | `"flac"`, `"mp3"` |
| `replaygain_db` | number or `null` | the applied gain in dB, already limited by the peak level; `null` = leveling is off or the track isn't open yet |
| `replaygain_mode` | string or `null` | which tag it comes from: `"track"` or `"album"`; `null` with a number in `replaygain_db` = a file without tags |

A client treats the absence of the last two fields (an older daemon) as `null`.

The client takes the title, artist and album from the library by `uri` (`DATABASE.md`), and for queue
tracks from `queue_list`.

## 4. Greeting, roles and events

A client's first message is `hello`. Any other command before it ends with the error `hello_required`, and
a second `hello` on the same connection with the error `bad_state`.

```
{"id":1,"cmd":"hello","args":{"protocol":1,"role":"persistent","client":"apollon"}}
{"id":1,"ok":true,"result":{"protocol":1,"server":"0.1.0","events":true}}
```

| Argument | Type | Meaning |
| --- | --- | --- |
| `protocol` | number | the protocol version the client speaks |
| `role` | string | `"persistent"` or `"transient"` |
| `events` | bool, optional | whether the client wants to receive events |
| `client` | string, optional | client name, only for the logs |

**The role decides only about the daemon's lifecycle.** A `persistent` client (the GUI, the mini player)
keeps the daemon alive, a `transient` client (`apollonctl`) doesn't. The daemon exits when:

1. it received the `quit` command: always, regardless of connected clients;
2. the last `persistent` client disconnected;
3. there has never been a `persistent` client and playback stopped (end of the queue or `stop`; a pause is
   not a stop, unless the sleep timer caused it);
4. for 10 minutes there was no connection or playback (`apollond --idle-timeout <seconds>` changes this
   time).

**Startup grace period.** Until the first `persistent` client, for at most 15 s from the start
(`apollond --start-grace <seconds>`, 0 = no grace period), rule 4 doesn't end the daemon. The GUI starts the
daemon at the very beginning and connects only once GTK has started, so the daemon waits for it even with a
short `--idle-timeout`. Rule 3 needs no grace period: it applies only after playback stops, and playback is
always started by some client.

**Readiness after startup (Windows).** Once it has created the pipe, the daemon sets the named event
`Local\apollon-ready-<name>`. A client that starts the daemon opens the event before starting the process
and waits for it together with the process handle: it connects right after the signal, and a daemon that
ended before listening (exit code ≠ 3) is an immediate error.

**A library scan** (`library_scan`) is treated like playback: while it runs, the clock of rule 4 stands
still. Playback that stopped during a scan (rule 3) doesn't end the daemon at once: the daemon exits when
the scan ends, unless playback starts again before that. Thanks to this, `apollonctl scan` interrupted with
Ctrl+C leaves a scan that runs to the end. A background scan counts the same way (see the section on
settings, "Background scans"), but merely watching folders and waiting for a scheduled time doesn't keep the
daemon alive.

A client counts towards rules 2 and 3 only after a successful `hello`. Disconnecting without a goodbye (a
killed process, a broken connection) works the same as an ordinary disconnect. Before exiting, the daemon
sends the responses that already exist and closes the connections.

**Event subscription is a separate field, `events`.** When omitted, it defaults to `true` for the
`persistent` role and `false` for `transient`. So `apollonctl watch` connects like this:

```
{"id":1,"cmd":"hello","args":{"protocol":1,"role":"transient","events":true}}
```

The response gives the daemon's protocol version, the program version (`server`) and the `events` setting
actually adopted. When the daemon doesn't support the client's version, it responds with the error
`unsupported_version`.

## 5. Commands

| `cmd` | `args` | `result` |
| --- | --- | --- |
| `hello` | see above | `protocol`, `server`, `events` |
| `play` | optionally `index` (queue position, from 0) | — |
| `pause` | — | — |
| `resume` | — | — |
| `stop` | — | — |
| `next` | — | — |
| `prev` | — | — |
| `seek` | `position_ms` (≥ 0) | — |
| `set_volume` | `volume` (0–100) | — |
| `set_shuffle` | `enabled` (bool) | — |
| `set_repeat` | `mode` (`"off"`, `"all"`, `"one"`) | — |
| `sleep_set` | `mode` (`"minutes"`, `"end_of_track"`, `"end_of_album"`, `"end_of_queue"`), with `minutes` also `minutes` (5–180) | — |
| `sleep_cancel` | — | — |
| `queue_add` | `uris` (non-empty array of URIs) | `added` |
| `queue_clear` | — | — |
| `queue_replace` | `uris` (non-empty array of URIs), `play_index` (from 0), optionally `shuffle` (bool) and `random_start` (bool) | `added` |
| `queue_list` | optionally `offset` (≥ 0, default 0) and `limit` (1–500, default 100) | a page of the queue, see below |
| `queue_insert` | `uris` (non-empty array of URIs), `position` (≥ 0), optionally `next` or `mix` (bool) and `queue_version` | `added` |
| `queue_play_next` | `uris` (non-empty array of URIs) | `added` |
| `queue_remove` | `indices` (non-empty array of queue positions, from 0) or the range `from` (≥ 0) and `count` (≥ 1); optionally `queue_version` | — |
| `queue_move` | `from` (≥ 0), `count` (≥ 1), `to` (≥ 0), optionally `queue_version` | — |
| `status` | — | state, see below |
| `settings_get` | — | `settings` (object) |
| `settings_set` | `key` (string), `value` (type depends on the key) | — |
| `audio_devices` | — | `devices` (array) |
| `quit` | — | — |
| `client_handover` | — | — |
| `lyrics_get` | `uri` (track), optionally `online` (bool) | the track's lyrics, see "Lyrics" |
| `lyrics_save` | `uri` (track) | saves the lyrics from LRCLIB as `.lrc` next to the track, see "Lyrics" |
| `library_add_folder` | `path` (directory, absolute path) | `folder` |
| `library_remove_folder` | `path` | — |
| `library_folders` | — | `folders` |
| `library_scan` | — | `scan_id` |
| `library_scan_cancel` | — | — |
| `playlist_create` | `name`, optionally `description` (string or `null`) | `playlist_id` |
| `playlist_rename` | `id` (playlist), `name` | — |
| `playlist_set_description` | `id`, `description` (string or `null`; the field is required) | — |
| `playlist_set_cover` | `id`, `path` (non-empty string or `null`; the field is required) | — |
| `playlist_delete` | `id` | — |
| `playlist_add` | `id`, `uris` (non-empty array of URIs), optionally `position` (≥ 0) | `added` |
| `playlist_remove` | `id`, `item_ids` (non-empty array of item ids) | — |
| `playlist_move` | `id`, `item_ids` (non-empty array of item ids), `position` (≥ 0) | — |
| `like_add` | `uris` (non-empty array of URIs) | `added` |
| `like_remove` | `uris` (non-empty array of URIs) | — |

Playback commands run one after another, in the order in which they reached the daemon, also when they come
from several clients at once. A command that changes nothing (e.g. `pause` while paused) ends with a plain
`ok` and sends no events.

| `cmd` | Behavior | Errors |
| --- | --- | --- |
| `play` | Without `index`: resumes from a pause; when stopped, plays the current track of the queue from the beginning, or the first one if there is none; when already playing, nothing. With `index`: plays the given position from the beginning, in any state. | empty queue → `bad_state`; `index` outside the queue → `not_found` |
| `pause` | Pauses. | nothing is being played → `bad_state` |
| `resume` | Resumes from a pause. | nothing is being played → `bad_state` |
| `stop` | Stops. The current queue position stays, so the next `play` plays the same track from the beginning. | — |
| `next` | Next track. The state stays: a playing daemon keeps playing, a paused one waits at the beginning of the new track, a stopped one only changes the current position. On the last track: end of the queue, or with repeat all the first one (see "Repeat"). | empty queue → `bad_state` |
| `prev` | The threshold is the setting `prev_restart_ms` (default 3000). When the position in the current track exceeds the threshold: the same track from the beginning (without `track_changed`, with an immediate `position`). Before the threshold, with a threshold of 0 or when nothing is being played: the previous track; on the first one the same track from the beginning, or with repeat all the last one. The state stays as with `next`. | empty queue → `bad_state` |
| `seek` | Sets the position in the current track; a position beyond its length means the end of the track. Sends `position` at once. | nothing is being played or the track isn't seekable → `bad_state` |
| `set_volume` | Sets the volume; it also applies to the following tracks. After the daemon starts: 100. `volume` is perceptual: sample gain = (volume/100)³ (50 ≈ −18 dB, 0 = silence), so the client sends the slider value without converting it. | a value outside 0–100 or a fractional one → `bad_args` (nothing is clamped) |
| `set_shuffle` | Turns shuffle mode on or off; the rules are in "Shuffle". The current track keeps playing without a break. The same value: a plain `ok` without events. | `enabled` missing or not a bool → `bad_args` |
| `set_repeat` | Sets repeating; the rules are in "Repeat". The same value: a plain `ok` without events. | unknown `mode` → `bad_args` |
| `sleep_set` | Sets the sleep timer; the rules are in "Sleep timer". Replaces the previous one (the minutes start over). | unknown `mode`, `minutes` outside 5–180 or given with another mode → `bad_args`; nothing is playing (also when paused) → `bad_state` |
| `sleep_cancel` | Cancels the timer; a fade-out in progress is reversed at once. Without a timer: a plain `ok` without an event. | — |
| `queue_add` | Appends tracks to the end of the queue, doesn't start playback; `added` says how many were added. | a scheme other than `local:` or a relative path → `bad_args`; the file doesn't exist → `not_found`. On an error no track is added. |
| `queue_clear` | Stops playback and empties the queue. | — |
| `queue_replace` | Replaces the whole queue with the given tracks and at once plays position `play_index`: one command instead of `queue_clear`, `queue_add` and `play`. The current playback ends as with `queue_clear`. Two `queue_replace` commands in a row don't interleave tracks: the second replaces the result of the first entirely. `added` is the length of the new queue. Events as with `play` with `index`; `track_changed` always comes, also when `play_index` equals the previous position. In shuffle mode the chosen track goes to the front and the rest follow it in random order. `"shuffle":true` turns shuffle mode on together with the new queue (an album's "Shuffle" button); without this field, and with `false`, the mode doesn't change. `"random_start":true` is "Play" on an album or playlist, without a specific track: in shuffle mode the daemon draws the first track itself (`play_index` is then ignored but must be valid), and without shuffle mode it plays `play_index` as usual. | `play_index` outside the list → `bad_args`; a scheme other than `local:` → `bad_args`; the file doesn't exist → `not_found`. On an error the queue and playback stay untouched. |
| `queue_insert` | Inserts tracks before position `position` (0 = at the beginning, queue length = at the end), doesn't start playback. The current track stays current; if tracks were inserted before it, only its `queue_index` grows (`track_changed` with the same track). `added` as in `queue_add`. | `position` past the end → `bad_args`; addresses and files as in `queue_add`. On an error nothing changes. |
| `queue_play_next` | "Play next": inserts tracks right after the current one and after tracks added earlier with this command that haven't played yet, so several clicks play in the order of the clicks. Such tracks are marked until the current track passes them (moving to them or past them, also `play` with `index` and `next`); `queue_replace` and `queue_clear` remove the marks together with the queue. Without a current track: at the beginning of the queue. | addresses and files as in `queue_add` |
| `queue_remove` | Removes the given positions (in any order). The remaining ones keep their order. Removing the current one means moving to the first remaining track after it: a playing daemon keeps playing (from the beginning of that track), a paused one waits paused, a stopped one only changes the current position; nothing after it means the end of the queue. `track_changed` also comes when the new current track has the same `queue_index`. | a position outside the queue, a repeated position → `bad_args`; the queue is untouched |
| `queue_move` | Moves `count` consecutive positions starting at `from` so that the first of them ends up at `to` (0 … length − `count`). The current track keeps playing without a break; only its `queue_index` changes (`track_changed`). `to` equal to `from`: a plain `ok` without events. | block or target outside the queue → `bad_args`; the queue is untouched |
| `queue_list` | Returns at most `limit` queue items starting at position `offset`. A page may be shorter than `limit` even in the middle of the queue: the daemon ends it before the response gets close to the line limit (e.g. with very long titles), but it always gives at least one item when `offset` is in the queue. The client starts the next page at `offset` + the number of `items` received. An `offset` outside the queue gives an empty array. | `limit` outside 1–500, `offset` < 0 → `bad_args` |
| `status` | Returns the current state. | — |
| `quit` | Ends the daemon, regardless of connected clients. The response comes before the connection is closed. | — |
| `client_handover` | An announcement that this `persistent` client is about to disconnect and another will take its place (apollon restarts after a language change). For 15 s from the command, the disconnection of the last `persistent` client doesn't end the daemon and the music keeps playing. The next `persistent` client cancels the wait; when nobody comes, the daemon ends as usual. | a `transient` client → `bad_state` |
| `library_add_folder` | Adds a music folder to the library (without scanning). The path is normalized: `/` slashes, no `.` or `..`, no trailing `/`, an upper-case drive letter; the result gives it in that form. | relative path → `bad_args`; no such directory → `not_found`; a folder that equals one already added, lies inside it or contains it (on Windows regardless of letter case) → `conflict` with the added folder in `message` |
| `library_remove_folder` | Removes a folder from the library together with its tracks. A scan in progress is interrupted (it gets `library_scan_finished` with `cancelled`). | the folder isn't in the library → `not_found` |
| `library_folders` | The list of library folders, by path. | — |
| `library_scan` | Orders a scan of all folders and responds at once with the scan number; progress and the end come as events. The scan is incremental: a file with the same path, modification time and size isn't opened; new and changed ones are read, and missing ones are removed from the library, but only from a folder that was walked in full (a disconnected drive, a directory without access or an interrupted scan removes nothing). A scan in progress is interrupted and the new one starts from the beginning; a scan that was ordered but hasn't started isn't duplicated (the same `scan_id`). | — |
| `library_scan_cancel` | Interrupts the scan in progress (and the ordered one); the response comes when `library_scan_finished` with `cancelled: true` has already been sent. An interrupted scan does nothing from the final phase: it doesn't remove missing files, clean up thumbnails or change `scanned_at`; whatever it managed to write stays. The folders stay in the library, and the next `library_scan` is incremental. Without a scan in progress: a plain `ok`, without events. | — |

The `library_*` and `playlist_*` commands don't wait in the playback queue, and a scan runs in its own
thread: it holds up neither playback nor other commands. When the daemon couldn't open the library database,
they get `bad_state`.

**End of a track and of the queue.** When a track plays to the end, the daemon plays the next one
(`track_changed`). Without repeating, after the last track (also after `next` on the last one) playback
stops and no track is current: `track_changed` comes with `null` and −1, then `state_changed` with
`stopped`. The next `play` starts from the first track.

**Gapless.** The next track with the same sample rate and channel count is buffered before the current one
ends and plays without silence at the join, also after `next`. The transition gives only `track_changed`
(and `position` from zero), without `state_changed`; `track_changed` comes when the first sample of the new
track leaves the output. With a different format the transition looks the same to the client, but a short gap
is audible.

The next track prepared for gapless playback is always the one that stands after the current one following a
change of the queue (`queue_insert`, `queue_play_next`, `queue_remove`, `queue_move`) or of the mode
(`set_shuffle`, `set_repeat`): the daemon cancels it and prepares it again. Repeats (the same track, the
beginning of the queue after the last one) play without a gap too.

**Shuffle.** Shuffling changes the queue itself (`queue_list`, `queue_changed` with a new version), and the
daemon remembers for every item its place in the **original order**.

- Turning it on: the current track and what is before it stay in place; after the current one first come the
  items marked `next` in their own order, then the rest at random.
- Turning it off: the whole queue returns to the original order, the current track keeps playing in its own
  place, and the unplayed items marked `next` stand right after it.
- Queue changes in shuffle mode don't shuffle it again:

| Command | Queue now | Original order |
| --- | --- | --- |
| `queue_add` | at the end | at the end |
| `queue_insert`, `queue_play_next` | at the given place | right after the track they were inserted after |
| `queue_remove` | disappears | disappears |
| `queue_move` | moved | unchanged (the move is lost when shuffle is turned off) |
| `queue_replace` | the `play_index` track (with `random_start`: a random one) first, the rest after it at random | the new list in the given order |
| `queue_clear` | empty, the mode stays | — |

**`mix` in `queue_insert`.** `"mix":true` is the continuation of a list that didn't fit in one
`queue_replace`: `position` refers to the original order, and in shuffle mode the new tracks land in random
places after the current one and the items marked `next`. `random_start` therefore draws only from the first
part. With shuffle mode off it is an ordinary insertion. Together with `next` → `bad_args`.

**Repeat.**

- `one`: the track plays to the end and starts over. `next` and `prev` move on as usual (the mode stays),
  `next` on the last one ends the queue. A track that couldn't be played to the end isn't repeated: the next
  one plays.
- `all`: after the last track the first one plays, also after `next`; `prev` on the first one moves to the
  last (unless the usual threshold says to start the track over). A queue in which no track opens ends after
  one full round.
- Shuffle together with `all`: after the last track the daemon shuffles the queue again and puts at its
  beginning a track other than the one just played (if there is one). `queue_changed` comes only at the
  moment of the transition, before `track_changed`.
- Every repeat is a separate `track_changed` (with `one`, with the same `queue_index`) and a separate play in
  the history.

**Sleep timer** (`sleep_set`) pauses playback by itself:

- `minutes`: after the given time. During the last 10 s the sound gently fades, then there is a pause.
  `volume` doesn't change, and resuming plays at full volume again.
- `end_of_track`: at the track boundary, paused at the beginning of the next track; not a single sample of
  it reaches the speakers. With `repeat` `one` the "next" one is the same track.
- `end_of_album`: as above, when the next track in the queue has a different album, and at the latest at the
  end of the queue. A track from outside the library has no known album: playback stops after it.
- `end_of_queue`: at the end of the queue (`stopped`, no current track).
- `end_of_album` and `end_of_queue` ignore `repeat` `one`, and `end_of_queue` also `all`; the repeat mode
  itself doesn't change. A manual `next` repeats the queue as usual.
- When there is nothing after the current track, every mode ends with the ordinary end of the queue.
- It is cancelled by anything after which the music isn't playing: `pause`, `stop`, `queue_clear`, the end of
  the queue. `next`, `prev`, `seek`, `play`, queue changes and `queue_replace` leave it in place.
- It doesn't survive a daemon restart. The pause after it fires doesn't keep the daemon alive (section 4):
  without a `persistent` client the daemon ends, and the queue is remembered.

**The modes** live independently of the queue: `queue_clear`, `stop` and the end of the queue don't change
them, and they come back after the daemon restarts, also with `restore_queue` turned off.

**Tracks that can't be played** (a file that is damaged, in an unsupported format or deleted after it was
added) are skipped: the daemon tries the next one. When none opens until the end of the queue, the queue ends
as above, and the command that caused it (`play`, `next`, `prev`) gets `not_found`. A non-working audio
output is an `internal` error, not a skip.

Examples:

```
{"id":2,"cmd":"queue_add","args":{"uris":["local:C:/Muzyka/Łąka/żółw.flac","local:C:/Muzyka/b.mp3"]}}
{"id":2,"ok":true,"result":{"added":2}}
{"id":3,"cmd":"play"}
{"id":3,"ok":true}
{"id":4,"cmd":"play","args":{"index":1}}
{"id":5,"cmd":"seek","args":{"position_ms":61500}}
{"id":6,"cmd":"set_volume","args":{"volume":80}}
{"id":70,"cmd":"sleep_set","args":{"mode":"minutes","minutes":30}}
{"id":71,"cmd":"sleep_set","args":{"mode":"end_of_track"}}
{"id":72,"cmd":"sleep_cancel"}
{"id":7,"cmd":"pause"}
{"id":8,"cmd":"resume"}
{"id":9,"cmd":"next"}
{"id":10,"cmd":"prev"}
{"id":11,"cmd":"stop"}
{"id":12,"cmd":"queue_clear"}
{"id":15,"cmd":"queue_replace","args":{"uris":["local:C:/Muzyka/Łąka/żółw.flac","local:C:/Muzyka/b.mp3"],"play_index":0}}
{"id":15,"ok":true,"result":{"added":2}}
{"id":13,"cmd":"status"}
{"id":14,"cmd":"quit"}
{"id":16,"cmd":"queue_list","args":{"offset":0,"limit":100}}
{"id":40,"cmd":"queue_insert","args":{"uris":["local:C:/Muzyka/b.mp3"],"position":1}}
{"id":40,"ok":true,"result":{"added":1}}
{"id":41,"cmd":"queue_play_next","args":{"uris":["local:C:/Muzyka/Łąka/żółw.flac"]}}
{"id":42,"cmd":"queue_remove","args":{"indices":[3,0]}}
{"id":43,"cmd":"queue_move","args":{"from":4,"count":2,"to":0}}
{"id":43,"ok":false,"error":{"code":"bad_args","message":"blok albo cel poza kolejką"}}
{"id":44,"cmd":"queue_remove","args":{"from":1,"count":5,"queue_version":7}}
{"id":46,"cmd":"queue_insert","args":{"uris":["local:C:/Muzyka/b.mp3"],"position":1,"next":true}}
{"id":45,"cmd":"queue_move","args":{"from":4,"count":1,"to":2,"queue_version":7}}
{"id":45,"ok":false,"error":{"code":"conflict","message":"kolejka się zmieniła"}}
{"id":47,"cmd":"set_shuffle","args":{"enabled":true}}
{"id":48,"cmd":"set_repeat","args":{"mode":"all"}}
{"id":69,"cmd":"queue_replace","args":{"uris":["local:C:/Muzyka/Łąka/żółw.flac","local:C:/Muzyka/b.mp3"],"play_index":0,"random_start":true}}
{"id":49,"cmd":"queue_replace","args":{"uris":["local:C:/Muzyka/Łąka/żółw.flac","local:C:/Muzyka/b.mp3"],"play_index":1,"shuffle":true}}
{"id":50,"cmd":"queue_insert","args":{"uris":["local:C:/Muzyka/b.mp3"],"position":2,"mix":true}}
```

**Version guard.** `queue_insert`, `queue_remove` and `queue_move` accept an optional `queue_version`: the
version of the queue (`queue_list`, `queue_changed`) on which the client computed the positions. When the
queue already has another version (it changed, and the event may not have arrived yet), the command ends with
the error `conflict` and changes nothing. A move of the current position alone (`track_changed`) doesn't
change the version, so absolute indexes stay valid. Without `queue_version` the commands work as always.

**`next` in `queue_insert`.** `"next":true` marks the inserted items like `queue_play_next` (the mark from
`queue_list`), but at the given position. That is how a client restores removed items together with their
marks (in the GUI: "Undo").

**The range in `queue_remove`.** `{"from":F,"count":N}` removes positions F … F+N−1, the same as `indices`
with those numbers (including the rules for removing the current one), without a long list. Giving `indices`
together with `from`/`count` → `bad_args`; a range outside the queue → `bad_args`.

**Queue memory.** The daemon remembers the queue in the library database (`DATABASE.md`, `queue_items` and
`queue_state`): the contents about 2 s after the last change (a series of changes is one write), the current
position and the place in the track on a track change, pause and stop, every 10 s during playback and on exit.
After startup it restores the queue **paused** at the remembered place and never starts playing by itself; a
client sees it in `status` and `queue_list` like any other. Such a pause doesn't keep the daemon alive (rules
3 and 4 as when stopped) until someone resumes playback. When the remembered track can't be opened (the file
is gone), the daemon starts stopped with that position as the current one, and the whole queue stays: `play`
will skip the missing file as always. Without the library database the queue isn't remembered.

### Result of `queue_list`

| Field | Type | Meaning |
| --- | --- | --- |
| `queue_version` | number | version of the queue contents, the same as in `queue_changed` |
| `queue_length` | number | number of tracks in the whole queue |
| `queue_index` | number | position of the current track; −1 = none |
| `offset` | number | position of the first item in `items` |
| `items` | array | items from `offset`, in order |

An item: `uri`, `title`, `artist`, `album` (strings or `null`), `duration_ms` (−1 = unknown) and `next`,
which is `true` when the item was added by `queue_play_next` and the current track hasn't passed it yet (the
mark moves with the item in `queue_move`; a client that doesn't get this field assumes `false`). The tags and
duration come from the library; a file from outside it (or a daemon without a database) has `null` and −1.

```
{"id":16,"ok":true,"result":{"queue_version":3,"queue_length":2,"queue_index":0,"offset":0,"items":[{"uri":"local:C:/Muzyka/Łąka/żółw.flac","title":"Żółw","artist":"Pasmo","album":"Łąka","duration_ms":215000,"next":false},{"uri":"local:C:/Muzyka/b.mp3","title":null,"artist":null,"album":null,"duration_ms":-1,"next":true}]}}
```

**Queue version.** `queue_version` grows with every change of the queue contents (`queue_add`,
`queue_replace`, `queue_insert`, `queue_play_next`, `queue_remove`, `queue_move`, `queue_clear` of a non-empty
queue, restoring the remembered one after startup), not with a move of the current position alone. A client
that assembles the list from several pages starts over when any page or a `queue_changed` event has a different
version. The counter lives in the daemon process and starts from zero after a restart, so after every
(re)connection a client treats its remembered queue as out of date, regardless of `queue_version`.

### Result of `status`

| Field | Type | Meaning |
| --- | --- | --- |
| `state` | string | `"stopped"`, `"playing"`, `"paused"` |
| `position_ms` | number | position in the current track |
| `volume` | number | 0–100 |
| `shuffle` | bool | shuffle mode |
| `repeat` | string | `"off"`, `"all"`, `"one"` |
| `sleep` | object or `null` | sleep timer: `mode` as in `sleep_set`; with `minutes` also `minutes` (how long it was set for) and `remaining_ms` (how much is left) |
| `queue_index` | number | position of the current track in the queue; −1 = none |
| `queue_length` | number | number of tracks in the queue |
| `track` | object or `null` | current track |

```
{"id":13,"ok":true,"result":{"state":"playing","position_ms":61500,"volume":80,"shuffle":true,"repeat":"all","sleep":null,"queue_index":0,"queue_length":2,"track":{"uri":"local:C:/Muzyka/Łąka/żółw.flac","duration_ms":215000,"sample_rate":44100,"channels":2,"bits_per_sample":16,"codec":"flac","replaygain_db":-6.5,"replaygain_mode":"album"}}}
{"id":13,"ok":true,"result":{"state":"stopped","position_ms":0,"volume":100,"shuffle":false,"repeat":"off","sleep":null,"queue_index":-1,"queue_length":0,"track":null}}
```

A client treats missing `shuffle`, `repeat` and `sleep` (an older daemon) as off.

A stopped daemon gives `position_ms` equal to 0. A track that is current but hasn't been opened yet (e.g.
after `next` without playback) has only `uri` in `track`: `duration_ms` is −1, the numeric fields are 0 and
`codec` is empty. After `play` comes `track_changed` with full data.

### Library

A folder (in the result of `library_add_folder` and in the `folders` array):

| Field | Type | Meaning |
| --- | --- | --- |
| `id` | number | folder id in the database |
| `path` | string | path in normalized form |
| `scanned_at` | number or `null` | end of the last full scan (seconds since 1970-01-01 UTC); `null` = not scanned yet |
| `tracks` | number | tracks in the folder |

```
{"id":20,"cmd":"library_add_folder","args":{"path":"C:/Muzyka/Łąka"}}
{"id":20,"ok":true,"result":{"folder":{"id":1,"path":"C:/Muzyka/Łąka","scanned_at":null,"tracks":0}}}
{"id":21,"ok":false,"error":{"code":"conflict","message":"folder pokrywa się z już dodanym: C:/Muzyka/Łąka"}}
{"id":22,"cmd":"library_folders"}
{"id":22,"ok":true,"result":{"folders":[{"id":1,"path":"C:/Muzyka/Łąka","scanned_at":1765300000,"tracks":10023}]}}
{"id":23,"cmd":"library_scan"}
{"id":23,"ok":true,"result":{"scan_id":7}}
{"id":24,"cmd":"library_remove_folder","args":{"path":"C:/Muzyka/Łąka"}}
{"id":25,"cmd":"library_scan_cancel"}
{"id":87,"cmd":"client_handover"}
```

### Settings and output devices

The playback settings belong to the daemon: it holds them and writes them to the database itself. A client
changes them only with the `settings_set` command, one key at a time.

| `key` | `value` | Default | Meaning |
| --- | --- | --- | --- |
| `prev_restart_ms` | 0, 3000 or 5000 | 3000 | after how many ms of a track `prev` starts it over; 0 = never, `prev` always goes to the previous one |
| `restore_queue` | bool | `true` | whether the daemon restores the remembered queue at startup. `false`: the queue is empty after startup, but saving goes on, so turning it on works from the next start |
| `output_device` | an `id` from `audio_devices` or `null` | `null` | output device; `null` = system default, also when the user changes it during playback |
| `replaygain` | `"off"`, `"track"`, `"album"`, `"auto"` | `"auto"` | volume leveling from ReplayGain tags. `auto`: the album gain when the previous or next track in the queue is from the same album, otherwise the track gain |
| `replaygain_preamp_db` | −6…+6 | 0 | added to the gain from tags |
| `replaygain_untagged_db` | −15…+6 | 0 | gain of files without tags (without `replaygain_preamp_db`) |
| `lyrics_online` | bool | `true` | download the lyrics of the playing track from LRCLIB when the files have none; the daemon does it itself after 2 s of playback |
| `lyrics_save_lrc` | bool | `false` | save all lyrics downloaded from LRCLIB at once as `.lrc` next to the track; works only with `lyrics_online` |
| `library_watch` | `"watch"`, `"interval"`, `"manual"` | `"watch"` | how the daemon learns about changes in the library folders ("Background scans" below) |
| `library_scan_interval_min` | 15…1440 | 60 | interval of periodic scans in minutes |
| `tagger_write_files` | bool | `true` | write tags accepted with `tagger_decide` to the files; `false` = only to the library, the files stay untouched |

When a file lacks a tag of the chosen kind, the daemon uses the other one. The gain never raises the peak
level above full scale, and when the peak is unknown it doesn't exceed 0 dB, so a positive
`replaygain_untagged_db` makes nothing louder. A change applies to the playing track at once. Editing the
queue doesn't change the mode of the playing track, only of the following ones.

| `cmd` | Behavior | Errors |
| --- | --- | --- |
| `settings_get` | The current values of all keys. | — |
| `settings_set` | Changes one setting and sends `settings_changed` **before** the response. The same value: a plain `ok` without an event. `output_device` switches the sound at once: the position, state and queue stay, and at most a short silence is audible. | unknown key, wrong type, value not allowed, a device that doesn't exist → `bad_args`; the device can't be opened → `internal` (the previous one keeps playing) |
| `audio_devices` | The devices present in the system now: `id` (constant for a card), `name`, `default` (the system default at this moment). "System default" isn't an item of the list; the client adds it as the first entry (`null`). | the list can't be read → `internal` |

**Background scans.** The daemon checks the folders also without `library_scan`:

- `watch`: the system reports changes, and after 5 s of quiet (at the latest 60 s after the first one) the
  daemon checks only the changed directories. Every 6 h (or every `library_scan_interval_min` if that is
  longer) a scan of all folders runs just in case, because network and USB drives lose notifications. Such a
  scan also runs about 10 s after the daemon starts and after the mode is turned on: nobody saw the earlier
  changes.
- `interval`: only a scan of all folders, `library_scan_interval_min` after the previous one.
- `manual`: only `library_scan`.

A background scan doesn't interrupt one in progress, while `library_scan` interrupts it. A file that someone
is just writing waits for the next attempt (after 5, 10, 20… s, every 5 min at the least).

When the chosen device disappears, the daemon keeps playing on the system default, sets `output_device` to
`null` and sends `settings_changed` with `device_lost` equal to `true`. The return of the device switches
nothing. The daemon notices a disappearance during a pause or stop when resuming, when opening the next track
or on `audio_devices`.

```
{"id":50,"cmd":"settings_get"}
{"id":50,"ok":true,"result":{"settings":{"prev_restart_ms":3000,"restore_queue":true,"output_device":null,"replaygain":"auto","replaygain_preamp_db":0.0,"replaygain_untagged_db":0.0,"lyrics_online":true,"lyrics_save_lrc":false,"library_watch":"watch","library_scan_interval_min":60,"tagger_write_files":true}}}
{"id":51,"cmd":"settings_set","args":{"key":"prev_restart_ms","value":5000}}
{"id":52,"cmd":"settings_set","args":{"key":"restore_queue","value":false}}
{"id":53,"cmd":"settings_set","args":{"key":"output_device","value":"{0.0.0.00000000}.{a1}"}}
{"id":54,"cmd":"settings_set","args":{"key":"output_device","value":null}}
{"id":56,"cmd":"settings_set","args":{"key":"replaygain","value":"album"}}
{"id":57,"cmd":"settings_set","args":{"key":"replaygain_preamp_db","value":1.5}}
{"id":58,"cmd":"settings_set","args":{"key":"replaygain_untagged_db","value":-8.0}}
{"id":59,"cmd":"settings_set","args":{"key":"lyrics_online","value":false}}
{"id":68,"cmd":"settings_set","args":{"key":"lyrics_save_lrc","value":true}}
{"id":69,"cmd":"settings_set","args":{"key":"library_watch","value":"interval"}}
{"id":70,"cmd":"settings_set","args":{"key":"library_scan_interval_min","value":120}}
{"id":71,"cmd":"settings_set","args":{"key":"tagger_write_files","value":false}}
{"id":55,"cmd":"audio_devices"}
{"id":55,"ok":true,"result":{"devices":[{"id":"{0.0.0.00000000}.{a1}","name":"Słuchawki (USB)","default":false}]}}
```

### Lyrics

`lyrics_get` returns the lyrics of the track with the given `uri` (any file, also from outside the library
and the queue). The daemon reads them from disk on demand, in this order: an `.lrc` file next to the track (the
same name, extension in any letter case), then the tags `LYRICS`, `UNSYNCEDLYRICS` and USLT frames from ID3v2;
of several, the first with LRC timestamps, or without one the first that isn't empty. An `.lrc` file that is
empty, contains no text or can't be read counts as missing.

| Field | Type | Meaning |
| --- | --- | --- |
| `source` | string | `"lrc"` (file), `"tag"`, `"lrclib"` (downloaded from LRCLIB), `"none"` (there are no lyrics; this isn't an error) |
| `synced` | bool | whether the lines have times |
| `offset_ms` | number | `[offset:]` from the text, **already applied** to `time_ms`; positive = lyrics earlier |
| `pending` | bool | a search in LRCLIB is in progress; `lyrics_changed` (§6) will announce its end |
| `searchable` | bool | the files have no lyrics, but the tags are sufficient to look for them in LRCLIB |
| `lines` | array | lines: `time_ms` (ascending; −1 when `synced` is `false`) and `text` |

An empty `text` is an instrumental break (with a time) or a gap between verses (without one). Lyrics that
don't fit in the line limit (about 768 KiB of JSON) are cut from the end, with a warning in the daemon's log.
The daemon remembers recent lyrics but checks on every request whether the `.lrc` file and the audio file have
changed; there is no event for a file change.

Errors: a scheme other than `local:` or a relative path → `bad_args`; the audio file doesn't exist →
`not_found`.

**LRCLIB.** When the files have no lyrics, the daemon turns to its on-disk memory of downloaded lyrics, and
then it may ask `https://lrclib.net` for an exact match. The server receives the artist (the first of several),
title, album and duration. `lyrics_get` never waits for the network: it responds with `source` equal to
`"none"` and `pending` equal to `true`, and after a `lyrics_changed` event with `status` equal to `"found"` the
client asks once more.

- With `lyrics_online` on, the daemon looks for lyrics itself once a track has played for 2 s (a pause doesn't
  count), without a request from a client. `lyrics_get` without `online` orders the same search. It asks only
  about the current track, at most once per playback and no earlier than 2 s after a track change. It remembers
  the absence of lyrics in LRCLIB for 14 days.
- With `lyrics_save_lrc`, lyrics that were found go to the file `<track>.lrc` before the `lyrics_changed`
  event. An existing file stays, and a write error shows only in the daemon's log.
- `online` equal to `true` is an explicit wish of the user: it works with the setting turned off, for any file,
  at once and despite a remembered absence. Lyrics that are already there (in the files or downloaded) come back
  without a query. Too many such searches at once → `bad_state`.
- Moving away from the track and turning the setting off cancel the search without an event. After a 429 or 503
  response the daemon doesn't ask until the time from `Retry-After` has passed.

`lyrics_save` writes the downloaded lyrics as `<track>.lrc` in the music folder and never overwrites anything:
such a file already exists → `bad_state`, there are no lyrics from LRCLIB or no audio file → `not_found`, a
write error → `internal`. It is the only command that writes there (apart from it: the `lyrics_save_lrc`
setting).

**A separate connection for slow commands.** `lyrics_get` waits for the disk (a sleeping HDD, a network drive:
even several seconds). It doesn't hold up playback or other clients, but responses on one connection come back
in the order of the commands, so the following commands on **the same** connection wait along with it. An
interactive client should send `lyrics_get`, and in general any commands that may wait for the disk or the
network, over a separate connection with `hello` `"role":"transient","events":false`, so that pause and `next`
don't queue behind them.

```
{"id":60,"cmd":"lyrics_get","args":{"uri":"local:C:/Muzyka/Łąka/żółw.flac"}}
{"id":60,"ok":true,"result":{"source":"lrc","synced":true,"offset_ms":500,"pending":false,"searchable":false,"lines":[{"time_ms":11500,"text":"Idzie żółw"},{"time_ms":15250,"text":""}]}}
{"id":61,"ok":true,"result":{"source":"tag","synced":false,"offset_ms":0,"pending":false,"searchable":false,"lines":[{"time_ms":-1,"text":"Idzie żółw"}]}}
{"id":62,"ok":true,"result":{"source":"none","synced":false,"offset_ms":0,"pending":false,"searchable":true,"lines":[]}}
{"id":63,"cmd":"lyrics_get","args":{"uri":"local:C:/Muzyka/Łąka/żółw.flac","online":true}}
{"id":63,"ok":true,"result":{"source":"none","synced":false,"offset_ms":0,"pending":true,"searchable":true,"lines":[]}}
{"id":64,"ok":true,"result":{"source":"lrclib","synced":false,"offset_ms":0,"pending":false,"searchable":false,"lines":[{"time_ms":-1,"text":"Idzie żółw"}]}}
{"id":65,"cmd":"lyrics_save","args":{"uri":"local:C:/Muzyka/Łąka/żółw.flac"}}
```

### Playlists

Playlists live in the library database (`DATABASE.md`, `playlists` and `playlist_items`). Only the daemon
writes them, with these commands; clients **read the database themselves** (`common/playlist_read.h`) after a
`playlists_changed` event, after `library_scan_finished` (the availability of items changes) and after every
(re)connection. An item is identified by its `id` (`playlist_items.id`), not by a number: the same track may be
on a playlist many times, and the `id` doesn't change when the item is moved.

| `cmd` | Behavior | Errors |
| --- | --- | --- |
| `playlist_create` | Creates an empty playlist. Whitespace at the ends of the name is trimmed; names may repeat. The description `""` or `null` = none. | a name that is empty or only whitespace → `bad_args` |
| `playlist_rename` | Changes the name (the rules as in `playlist_create`). | as above; no such playlist → `not_found` |
| `playlist_set_description` | Sets the description; `null` or `""` removes it. | no such playlist → `not_found` |
| `playlist_set_cover` | Sets a custom cover from an image file (JPEG or PNG, at most 32 MB and 64 Mpx; an absolute path in UTF-8), which replaces the mosaic of albums; `null` removes it and the mosaic comes back. The daemon makes the thumbnails before the response (as for track covers, `DATABASE.md`), so changing or deleting the file later breaks nothing. | relative path, the file isn't JPEG or PNG, is damaged or too large → `bad_args`; the file can't be read, no such playlist → `not_found` |
| `playlist_delete` | Deletes a playlist together with its items. | no such playlist → `not_found` |
| `playlist_add` | Inserts tracks before position `position` (0 = at the beginning, number of items = at the end), without `position` at the end. URIs in canonical form (§3); the file doesn't have to exist or be in the library, but such an item is unavailable from the start. `added` is the number of new items. The client splits large lists as with `queue_add`. | `position` past the end, a `local:` URI with a relative path → `bad_args`; no such playlist → `not_found` |
| `playlist_remove` | Removes the given items; the remaining ones keep their order and get numbers without gaps. | repeated id → `bad_args`; no such playlist or an item doesn't belong to it → `not_found` |
| `playlist_move` | Moves a block of items so that the first of them ends up at `position` (0 … number of items − number of moved ones). The moved ones keep their **order from the playlist**, not from the `item_ids` array; so do the others. Without a change of order: a plain `ok` without an event. | `position` out of range, repeated id → `bad_args`; as with `playlist_remove` → `not_found` |

Every command is one transaction: on an error nothing changes and there is no event. A successful change sends
`playlists_changed` (§6) **before** the response to the command.

```
{"id":30,"cmd":"playlist_create","args":{"name":"Na lato"}}
{"id":30,"ok":true,"result":{"playlist_id":7}}
{"id":31,"cmd":"playlist_create","args":{"name":"Łąka","description":"Spokojne"}}
{"id":32,"cmd":"playlist_rename","args":{"id":7,"name":"Lato 2026"}}
{"id":33,"cmd":"playlist_set_description","args":{"id":7,"description":"Na drogę"}}
{"id":34,"cmd":"playlist_set_description","args":{"id":7,"description":null}}
{"id":35,"cmd":"playlist_add","args":{"id":7,"uris":["local:C:/Muzyka/Łąka/żółw.flac","local:C:/Muzyka/b.mp3"]}}
{"id":35,"ok":true,"result":{"added":2}}
{"id":36,"cmd":"playlist_add","args":{"id":7,"uris":["local:C:/Muzyka/b.mp3"],"position":0}}
{"id":37,"cmd":"playlist_move","args":{"id":7,"item_ids":[12,15],"position":0}}
{"id":38,"cmd":"playlist_remove","args":{"id":7,"item_ids":[13]}}
{"id":39,"cmd":"playlist_delete","args":{"id":7}}
{"id":39,"ok":false,"error":{"code":"not_found","message":"nie ma takiej playlisty albo pozycji"}}
{"id":40,"cmd":"playlist_set_cover","args":{"id":7,"path":"C:/Zdjęcia/łąka.jpg"}}
{"id":41,"cmd":"playlist_set_cover","args":{"id":7,"path":null}}
```

### Liked songs

Liked songs live in the `likes` table (`DATABASE.md`), one row per URI. Only the daemon writes it; clients read
it themselves, after `likes_changed` and after every (re)connection. A like applies to the URI, not to a library
row, so removing a file from the library doesn't affect it.

| `cmd` | Behavior | Errors |
| --- | --- | --- |
| `like_add` | Adds tracks to the liked songs, in canonical form (§3). One already liked keeps its date. `added` is the number of new ones. The file doesn't have to exist or be in the library. The client splits large lists as with `queue_add`. | a `local:` URI with a relative path → `bad_args` |
| `like_remove` | Undoes a like. A track that wasn't liked isn't an error. | as above |

Every command is one transaction. A change sends `likes_changed` (§6) **before** the response; when nothing
changed, there is no event.

```
{"id":42,"cmd":"like_add","args":{"uris":["local:C:/Muzyka/Łąka/żółw.flac","local:C:/Muzyka/b.mp3"]}}
{"id":42,"ok":true,"result":{"added":1}}
{"id":43,"cmd":"like_remove","args":{"uris":["local:C:/Muzyka/b.mp3"]}}
```

### Untagged files

An untagged file is a file in the library without an artist (or album artist) and without a title; empty and
whitespace-only values count as missing. A file that has either of them is never identified. The result is a
**suggestion** in the `tag_proposals` table (`DATABASE.md`), which clients read themselves, after
`proposals_changed`, after `library_scan_finished` and after every (re)connection. Only `tagger_decide` with
`accept` and `tagger_undo` write to music files ("Writing tags to files").

Without `tagger_identify` nothing goes out to the network. AcoustID receives the audio fingerprint and the track
length, MusicBrainz and Cover Art Archive the identifiers from the AcoustID response.

| `cmd` | Behavior | Errors |
| --- | --- | --- |
| `tagger_identify` | Identifies in the background. Without `uris`: all untagged files that don't have a suggestion or a "not identified" entry yet; with `uris` (the rules as in `queue_add`): the given ones, also repeatedly; given ones that have tags or aren't in the library drop out. `offline` = `true`: only from file names, without the network. Responds at once with the number of files `files`; 0 = there is nothing to do and there will be no events. | another identification is running, the library is unavailable → `bad_state` |
| `tagger_cancel` | Interrupts the identification, including a query in progress. Finished suggestions stay. If tags are being written instead: it finishes the current file, and the other orders drop out and their suggestions go back to undecided. When nothing is running: a plain `ok`. | — |
| `tagger_status` | `running`, `done` and `total` as in `tagger_progress`, and whether the AcoustID keys are present: the application's (`app_key`) and the user's (`user_key`). The daemon doesn't give out the keys themselves. `waiting`: accepted ones that wait to be written; `undo_files` and `undo_at` (s since the epoch): what `tagger_undo` will undo, 0 = nothing. | — |
| `tagger_decide` | Remembers decisions about suggestions: `accept`, `reject`, `none` (undo). `tags` (optional) replaces all the fields of the suggestion at once and must have every one of them; `null` = empty. `accept` requires an artist and a title and a file that hasn't changed since it was identified and still has no tags; other items are counted in `skipped`. `accept` orders a write ("Writing tags to files"); `reject` and `none` withdraw an order that is still waiting. At most 200 items; send a larger order in parts with the same `batch` (any positive number, e.g. the time in µs), so that it is undone together. It reads files, so send it over a separate connection ("A separate connection for slow commands"). | an item with a wrong shape → `bad_args` |
| `tagger_undo` | Undoes the last write order: removes from the files what apollon added, or just the values from the library. Files of that order that are still waiting drop out. Responds with the number of files `files`; 0 = there is nothing to undo. The outcome is carried by `tagger_write_finished` with `undo` = `true`. The next `tagger_undo` undoes the order before that. | the library is unavailable → `bad_state` |
| `tagger_set_user_key` | Stores the user's AcoustID key in the system's credential store (Windows: Credential Manager, entry `apollon/acoustid-user`); an empty one removes it. The key isn't in the database, in files or in the log. | spaces inside or characters not allowed → `bad_args`; a system without a store → `bad_state` |

Identification keeps the daemon alive like a scan. A server that asks for a break (429, 503) is asked again
after `Retry-After` (without it after 5 and 10 s), three times at most.

`reason` in `tagger_finished`:

| `reason` | Meaning |
| --- | --- |
| `done` | all the files were gone through |
| `cancelled` | `tagger_cancel` |
| `network` | two network failures in a row |
| `busy` | the server keeps asking for a break |
| `app_key`, `user_key` | the AcoustID key is missing or the server rejected it |
| `internal` | the database can't be written |

Files that weren't reached, and those for which the network failed, are counted in `skipped`: they don't get a
"not identified" entry, so the next `tagger_identify` takes them again.

#### Writing tags to files

Writing applies only to files that still have no artist or title and haven't changed since they were
identified. The daemon adds only the missing fields and checks the finished copy before the replacement; the
original stays untouched after any error. Files go one at a time, in the background.

Tags go to the library, without changing the file, when `tagger_write_files` is off and when the file is
read-only or there is no write permission. A file in use (for example, one being played) waits and is written
once it is released, also after the daemon restarts.

`reason` in `tagger_write_finished` is the most frequent reason among the `skipped` ones:

| `reason` | Meaning |
|---|---|
| `none` | nothing was skipped |
| `changed` | the file changed since it was identified (when undoing: since it was written) |
| `tagged` | the file already has an artist or a title |
| `cloud` | the file is only in the cloud: writing would force a download |
| `linked` | the file has hard links, which the replacement would break |
| `space` | not enough room for a copy |
| `format` | the structure of the file doesn't allow a safe write |
| `verify` | the finished copy didn't pass the check |
| `io` | a disk or database error |
| `busy`, `read_only` | only when undoing |

```
{"id":80,"cmd":"tagger_identify"}
{"id":80,"ok":true,"result":{"files":12}}
{"id":81,"cmd":"tagger_identify","args":{"uris":["local:C:/Muzyka/track1.mp3"],"offline":true}}
{"id":82,"cmd":"tagger_cancel"}
{"id":83,"cmd":"tagger_status"}
{"id":83,"ok":true,"result":{"tagger":{"running":true,"done":5,"total":12,"app_key":true,"user_key":false,"waiting":1,"undo_files":8,"undo_at":1798640000}}}
{"id":84,"cmd":"tagger_decide","args":{"items":[{"uri":"local:C:/Muzyka/track1.mp3","decision":"accept","tags":{"artist":"Zażółć","title":"Gęśl","album":null,"album_artist":null,"track_no":3,"track_total":null,"disc_no":null,"disc_total":null,"year":1997}},{"uri":"local:C:/Muzyka/b.mp3","decision":"reject"}],"batch":1798640000123456}}
{"id":84,"ok":true,"result":{"decided":2,"skipped":0}}
{"id":85,"cmd":"tagger_set_user_key","args":{"key":""}}
{"id":86,"cmd":"tagger_undo"}
{"id":86,"ok":true,"result":{"files":8}}
```

The receiver recognizes the kind of result by its fields: `server` — the result of `hello`, `state` — the result
of `status`, `added` — the result of `queue_add`, `queue_replace`, `queue_insert`, `queue_play_next`,
`playlist_add` and `like_add`, `items` — the result of `queue_list`, `folder` — `library_add_folder`,
`folders` — `library_folders`, `scan_id` — `library_scan`, `playlist_id` — `playlist_create`, `settings` —
`settings_get`, `devices` — `audio_devices`, `lines` — `lyrics_get`, `files` — `tagger_identify` and
`tagger_undo`, `tagger` — `tagger_status`, `decided` — `tagger_decide`.

## 6. Events

They go to clients with `events` equal to `true`.

| `event` | Fields | When |
| --- | --- | --- |
| `state_changed` | `state` | the playback state changed |
| `track_changed` | `queue_index`, `track` (object or `null`) | the current track or its data changed; `null` and −1 when the queue ended or was cleared |
| `position` | `position_ms`, `duration_ms` | every 250 ms in the `playing` state and right after a position jump (`seek`, a track from the beginning), also when paused |
| `volume_changed` | `volume` | the volume changed |
| `modes_changed` | `shuffle` (bool), `repeat` (as in `status`) | shuffle or repeat mode changed (`set_shuffle`, `set_repeat`, `queue_replace` with `shuffle`); before `queue_changed` and before the response |
| `sleep_changed` | `sleep` (as in `status`), `fired` (bool) | the sleep timer was set, cancelled or fired; `fired` = `true` only when the timer has just stopped the music (after `state_changed`). The client counts the time down itself from `remaining_ms` |
| `replaygain_changed` | `replaygain_db`, `replaygain_mode` (as in `track`) | the gain of the current track changed without a track change: after `settings_set` (after `settings_changed`, before the response) or when the daemon has read the tags of a file from outside the library, a moment after `track_changed` |
| `library_scan_progress` | `scan_id`, `total`, `scanned`, `changed`, `removed`, `background` | about every 250 ms during a scan |
| `library_scan_finished` | as above and `failed`, `cancelled` | the end of a scan: exactly once for every `scan_id`, also an interrupted one |
| `queue_changed` | `queue_version`, `queue_length` | the queue contents changed (`queue_add`, `queue_replace`, `queue_insert`, `queue_play_next`, `queue_remove`, `queue_move`, `queue_clear` of a non-empty one, `set_shuffle`, a new round in shuffle mode); a move of the current position is carried by `track_changed` |
| `playlists_changed` | `playlist_id` (number or `null`), `version` | a successful `playlist_*` command: `null` after `playlist_create`, `playlist_delete`, `playlist_rename`, `playlist_set_description` and `playlist_set_cover` (the list of playlists, their names, descriptions and covers); the playlist id after `playlist_add`, `playlist_remove` and `playlist_move` (its items) |
| `likes_changed` | `version` | a successful `like_add` or `like_remove` that changed something; a scan that recognized moved files |
| `settings_changed` | `settings` (as in `settings_get`), `device_lost` (bool) | a successful `settings_set` that changed something; `device_lost` = `true` when the chosen device disappeared and the daemon went back to the default one by itself |
| `lyrics_changed` | `uri`, `status`: `"found"`, `"none"` (LRCLIB has no lyrics) or `"failed"` (no network, server error, query limit) | the end of a search in LRCLIB to which `lyrics_get` responded with `pending`; it may arrive before that response when it goes over another connection |
| `untagged_found` | `count` | after a scan (also a background one), when there are more untagged files that nobody has tried to identify yet; `count` is their number. A daemon restart doesn't repeat the event |
| `tagger_progress` | `done`, `total` | after every file during identification |
| `tagger_finished` | `identified` (also from the file name), `unrecognized`, `skipped`, `cloud` (those of them skipped because they are only in the cloud), `reason` | the end of identification: exactly once for every `tagger_identify` with `files` > 0 |
| `tagger_write_progress` | `done`, `total` | after every file during writing or undoing |
| `tagger_write_finished` | `undo`, `written` (written to files; when undoing: undone), `library_only`, `waiting`, `skipped`, `reason` | the end of writing or undoing; also after a later write of a file that was waiting |
| `proposals_changed` | `version` | new suggestions (at most 50 files at a time) and a successful `tagger_decide`, before the response; after writing and undoing |

```
{"event":"state_changed","state":"paused"}
{"event":"track_changed","queue_index":1,"track":{"uri":"local:C:/Muzyka/b.mp3","duration_ms":-1,"sample_rate":48000,"channels":2,"bits_per_sample":0,"codec":"mp3","replaygain_db":0.0,"replaygain_mode":null}}
{"event":"replaygain_changed","replaygain_db":-4.25,"replaygain_mode":"track"}
{"event":"replaygain_changed","replaygain_db":null,"replaygain_mode":null}
{"event":"track_changed","queue_index":-1,"track":null}
{"event":"position","position_ms":61750,"duration_ms":215000}
{"event":"volume_changed","volume":80}
{"event":"modes_changed","shuffle":true,"repeat":"one"}
{"event":"sleep_changed","sleep":{"mode":"minutes","minutes":30,"remaining_ms":1800000},"fired":false}
{"event":"sleep_changed","sleep":{"mode":"end_of_track"},"fired":false}
{"event":"sleep_changed","sleep":null,"fired":true}
{"event":"library_scan_progress","scan_id":7,"total":10023,"scanned":4512,"changed":120,"removed":3,"background":false}
{"event":"library_scan_finished","scan_id":7,"total":10023,"scanned":10023,"changed":250,"removed":3,"background":false,"failed":2,"cancelled":false}
{"event":"queue_changed","queue_version":4,"queue_length":12}
{"event":"playlists_changed","playlist_id":null,"version":1}
{"event":"playlists_changed","playlist_id":7,"version":2}
{"event":"likes_changed","version":1}
{"event":"settings_changed","settings":{"prev_restart_ms":5000,"restore_queue":true,"output_device":null,"replaygain":"auto","replaygain_preamp_db":0.0,"replaygain_untagged_db":0.0,"lyrics_online":true,"lyrics_save_lrc":false,"library_watch":"watch","library_scan_interval_min":60,"tagger_write_files":true},"device_lost":false}
{"event":"lyrics_changed","uri":"local:C:/Muzyka/Łąka/żółw.flac","status":"found"}
{"event":"untagged_found","count":12}
{"event":"tagger_progress","done":5,"total":12}
{"event":"tagger_finished","identified":9,"unrecognized":2,"skipped":1,"cloud":0,"reason":"done"}
{"event":"tagger_write_progress","done":3,"total":8}
{"event":"tagger_write_finished","undo":false,"written":6,"library_only":0,"waiting":1,"skipped":1,"reason":"changed"}
{"event":"proposals_changed","version":3}
```

**`playlists_changed`** carries no data: the client reads the playlists from the database. `version` grows by 1
with every event (in the same order as the changes in the database), so a client may skip a read when it has
already read the state after a newer version. The counter lives in the daemon process and starts from zero after
a restart, so **after every (re)connection the client reads the playlists again, regardless of `version`** (as
with `queue_version`). A library scan doesn't send `playlists_changed`, although it changes the availability of
items: that is signalled by `library_scan_finished`. An exception: a scan that recognized moved files (below)
sends `playlists_changed` with `null` and `likes_changed`. `version` in `likes_changed` is a separate counter with
the same rules.

Scan counters: `total` — audio files found in the folders (0 while the daemon is still walking the directories),
`scanned` — files compared with the library, `changed` — new and changed ones that were written (also moved ones),
`removed` — gone from disk and removed from the library, `failed` — files that couldn't be read (a new one doesn't
get into the library, a changed one stays in its previous form; the next scan will try again). `cancelled` — the
scan was interrupted by a new scan, `library_remove_folder` or the daemon exiting; whatever it managed to write
stays.

`background` = `true`: a background scan with at most 200 files to read or remove, so the client doesn't have to
show progress. A larger background scan has `false`. A missing field means `false`. A background scan starts
sending events only when it finds changes; a scan of just the changed directories in which nothing changed for the
library sends none.

**Moved files.** When, in the same scan, one file disappeared and another with the same size, length and tags
appeared (or got into the library within the last 24 h), the daemon treats this as a move. The new `uri` goes to
the library, likes, playlists, history and queue (`queue_changed`, and for the current track `track_changed`).

Scan events go to all subscribers, not just the client that ordered the scan; a client recognizes its own scan by
`scan_id`. They may arrive before the response to `library_scan`: a client that waits for its scan keeps the
events with a `scan_id` it doesn't know yet.

A client ignores events it doesn't know.

Responses and events arrive on one connection in the order in which they were created. The response to `hello`
always comes before the first event. Events caused by a command come before the response to it, in the order
`queue_changed`, `track_changed`, `state_changed` (each only when the given thing changed).

**The client must read.** The daemon doesn't wait for a slow receiver:

- when more than 256 unsent messages are waiting for a client, new `position` events are skipped for it (the next
  position will replace them anyway); other events and responses aren't lost;
- a client that doesn't receive data for 2 seconds is disconnected.

## 7. Errors

```
{"id":5,"ok":false,"error":{"code":"bad_args","message":"position_ms musi być liczbą >= 0"}}
{"id":null,"ok":false,"error":{"code":"parse_error","message":"niepoprawny JSON"}}
```

`code` is for the program, `message` for a human (it may be empty or omitted). The daemon's messages are in
Polish; clients show their own text based on the code.

| `code` | Meaning |
| --- | --- |
| `parse_error` | the line isn't valid JSON in UTF-8 |
| `too_long` | the line exceeds the limit |
| `bad_message` | valid JSON, but not a protocol message (wrong root, `id` or `cmd` missing or of the wrong type) |
| `unknown_command` | unknown value of `cmd` |
| `bad_args` | a missing argument, wrong type or a value out of range |
| `unsupported_version` | the daemon doesn't support the protocol version from `hello` |
| `hello_required` | a command before `hello` |
| `bad_state` | the command can't be carried out in the current state (e.g. `seek` without a track) |
| `not_found` | no such track, queue position, directory, library folder, playlist or playlist item |
| `internal` | an error on the daemon's side |
| `conflict` | the folder overlaps a library folder added earlier, or the queue has changed since the version given in `queue_version` (`queue_insert`, `queue_remove`, `queue_move`) |

A client that gets an unknown `code` treats it as `internal`.

## 8. Changes to the protocol

- New commands, events, fields and error codes don't change the version number.
- The version number grows when the meaning or type of something that already exists changes.
