<div align="center">

**English** · [Polski](README.pl.md)

<img src="data/icons/apollon.svg" alt="" width="96">

# apollon

**Your music, from your own disk. Fast, good-looking and gapless.**

A native music player for Windows, written in C and GTK 4.

![Built with Claude](https://img.shields.io/badge/built%20with-Claude-d97757?logo=claude&logoColor=white)
![C17](https://img.shields.io/badge/C-17-555?logo=c)
![GTK 4](https://img.shields.io/badge/GTK-4%20%2B%20libadwaita-4a86cf)
![Windows 10/11](https://img.shields.io/badge/Windows-10%20%2F%2011-0078d4)
![MIT license](https://img.shields.io/badge/license-MIT-green)

</div>

> [!NOTE]
> 🤖 **This project was built with the help of [Claude](https://claude.com/claude-code).** The code,
> tests and documentation were written by Claude Code from the author's specification, decisions
> and feedback.

<div align="center">

<img src="docs/img/en/home.png" alt="Home view: recently played albums, new additions to the library and a summary of the week" width="860">

</div>

## Why apollon

- ⚡ **Fast.** The window with your library opens in about 2.5 s, and searching 20,000 tracks takes
  less than 50 ms. It is a native program with no browser inside.
- 🎧 **Gapless.** FLAC up to 24-bit / 192 kHz, MP3 and Opus. Live albums and mixes flow the way they
  were recorded, and ReplayGain evens out the volume.
- 🎨 **Takes its colors from the cover.** The accent, glow and background change with the music.
- 📁 **Looks after the library by itself.** Drop files into a folder and they show up in apollon.
- 🔒 **Keeps your data with you.** No account, ads or telemetry. Your listening history never leaves
  your disk.

## What it looks like

<table>
<tr>
<th width="50%">Dark theme</th>
<th width="50%">Light theme</th>
</tr>
<tr>
<td><img src="docs/img/en/now-playing.png" alt="Now playing with lyrics, dark theme"></td>
<td><img src="docs/img/en/now-playing-light.png" alt="Now playing with lyrics, light theme"></td>
</tr>
<tr>
<td colspan="2" align="center"><sub><b>Now playing</b>: lyrics scroll in time with the track</sub></td>
</tr>
<tr>
<td><img src="docs/img/en/albums.png" alt="Album grid, dark theme"></td>
<td><img src="docs/img/en/albums-light.png" alt="Album grid, light theme"></td>
</tr>
<tr>
<td colspan="2" align="center"><sub><b>Albums</b>: the whole collection in one grid</sub></td>
</tr>
<tr>
<td><img src="docs/img/en/album.png" alt="Album view, dark theme"></td>
<td><img src="docs/img/en/album-light.png" alt="Album view, light theme"></td>
</tr>
<tr>
<td colspan="2" align="center"><sub><b>Album</b>: an accent taken from the cover</sub></td>
</tr>
<tr>
<td align="center"><img src="docs/img/en/mini.png" alt="Mini player, dark theme" width="380"></td>
<td align="center"><img src="docs/img/en/mini-light.png" alt="Mini player, light theme" width="380"></td>
</tr>
<tr>
<td colspan="2" align="center"><sub><b>Mini player</b>: a small window that can stay always on top</sub></td>
</tr>
</table>

<table>
<tr>
<td width="50%"><img src="docs/img/en/stats.png" alt="Listening stats"></td>
<td width="50%"><img src="docs/img/en/search.png" alt="Search results"></td>
</tr>
<tr>
<td align="center"><sub><b>Stats</b>: how much, when and what you listen to</sub></td>
<td align="center"><sub><b>Search</b>: live results, even if you leave out accents and diacritics</sub></td>
</tr>
</table>

<sub>Real screenshots of apollon. The library is a sample: the artists, albums and covers are
made up.</sub>

## What it can do

**Listening**

- A queue with reordering, "Play next" and undo for removals. After a restart it comes back together
  with your position in the track.
- Shuffle and Repeat, a sleep timer and "Stop after the current track".
- Lyrics from an `.lrc` file, from tags or from [LRCLIB](https://lrclib.net).

**Library**

- Folder watching that also recognizes moved files.
- A Home page with what you played recently, what is new and the albums you haven't touched in a while.
- Playlists with a cover mosaic or your own image, Liked songs, M3U import and export.
- Identifying untagged files by their sound. You approve every suggestion, and tagging can be undone.
- Stats for the week, month, year and all time, with a map of listening hours and discoveries.

**Windows**

- Opening files and folders: "Open with", dropping them on the window, or the command line.
- Media keys, the media overlay with the cover, and track change notifications.
- Buttons and track progress on the taskbar, recent albums on right-click.
- Themes: Dark, Light, OLED Black, matching the system, or [your own CSS file](docs/THEMES.md).
  Start with the [commented template](client-gtk/data/themes/_template.css), which is waiting in the
  themes folder.
- Interface in English and Polish, fully usable from the keyboard.
- `apollonctl`, which controls everything from the terminal.

## How it works

The music is played by **`apollond`**, a small background program. The window, the mini player and
the terminal are just remote controls that talk to it. That way a busy window never makes the sound
stutter, and closing one remote doesn't stop the music as long as another one is open.

```mermaid
flowchart LR
    GUI["🖥️ apollon<br/>window and mini player"] <-->|commands and events| D
    CLI["⌨️ apollonctl<br/>terminal"] <-->|commands and events| D
    WIN["🪟 Windows<br/>keys and overlay"] <--> D
    D["🎵 apollond<br/>queue, scanner, history"] --> DEC["decoder<br/>FLAC · MP3 · Opus"]
    DEC --> BUF["lock-free buffer"] --> OUT["🔊 sound card"]
    D --> DB[("library<br/>SQLite")]
    DB -->|read only| GUI
```

- **Sound comes first.** The audio thread doesn't allocate memory, wait for locks or read from disk.
- **Sound never passes through the window.** Only short commands and events travel between the programs.
- **System code lives in one place.** Everything that depends on Windows is in `platform/`, which will
  make a Linux version easier.

For the curious: [protocol](docs/PROTOCOL.md) · [database](docs/DATABASE.md) ·
[design](docs/DESIGN.md) · [specification](docs/SPEC.md)

## Installation

**Requirements:** Windows 10 (version 1809 or newer) or Windows 11, 64-bit (x64). You don't need
administrator rights.

Download one of the files from the [GitHub releases](https://github.com/sp3c-trum/apollon/releases):

- **Installer** `apollon-0.9.0-setup.exe`: run it and go through a few windows.
- **Portable version** `apollon-0.9.0-portable.zip`: unpack the whole ZIP and start `bin\apollon.exe`.

Then choose your music folder. apollon does the rest. What's new: [CHANGELOG](CHANGELOG.md#english-summary).

> [!IMPORTANT]
> apollon has no digital signature yet, so the first time you run it Windows shows "Windows protected
> your PC". Choose **More info → Run anyway**. A computer with Smart App Control turned on (Windows 11)
> may block it completely.

To check that a file is genuine, use PowerShell. The result should match the `.sha256` file next to the
release:

```powershell
Get-FileHash apollon-0.9.0-setup.exe
```

| | Installer (`setup.exe`) | Portable version (`portable.zip`) |
|---|---|---|
| Who it's for | your own computer | a USB stick, or just trying it out |
| Starting it | Start menu, jump list on the taskbar | `bin\apollon.exe` in the unpacked folder |
| Library and settings | in the user's profile | in the `data` folder next to the program |
| "Open with" for FLAC, MP3 and M3U | yes (you can untick it) | no |
| Inter font | installed if it's missing | no, Segoe UI is used instead |
| Updating | a new installer | a new ZIP over the old one, the `data` folder stays |

<details>
<summary><b>Portable version: what stays in the system</b></summary>

What makes a copy portable is the `portable.ini` file next to the `bin` folder. The database, covers,
settings, themes, lyrics and logs are then kept in `data`. Unpack it somewhere you are allowed to
write, so not in `Program Files`. These things may stay outside the program's folder:

- the notification identifier in `HKCU\Software\Classes\AppUserModelId` and Windows' settings for it
  (`HKCU\Software\Microsoft\Windows\CurrentVersion\Notifications\Settings`), both under the name
  `io.github.sp3c_trum.Apollon`, only from the first notification on;
- your AcoustID key, if you enter one: always in Windows Credential Manager
  (`apollon/acoustid-user`), never in the program's folder. On another computer you have to enter it
  again, and on the same one the installed version has it too;
- small files of Windows and GTK themselves, such as recently used files.

The library remembers full paths. If the USB stick gets a different drive letter, add the music folder
again. The portable and the installed version can run side by side, each with its own library.

</details>

### Building from source

You need Windows 10 or 11 and
[MSYS2](https://www.msys2.org/).

**1.** In the **MSYS2 CLANG64** terminal, install the packages:

```sh
pacman -S --needed git mingw-w64-clang-x86_64-{toolchain,meson,ninja,pkgconf,gtk4,libadwaita,adwaita-icon-theme,hicolor-icon-theme,librsvg,gdk-pixbuf2,gettext-tools,flac,mpg123,ffmpeg,sqlite3,curl,chromaprint,taglib}
```

**2.** In the project directory, build and run:

```sh
meson setup build-rel --buildtype=release -Db_ndebug=if-release
meson compile -C build-rel
./build-rel/client-gtk/apollon.exe
```

**3.** Point it at your music folder. apollon takes care of the rest.

<details>
<summary><b>Development build, tests and font</b></summary>

```sh
meson setup build -Db_sanitize=address,undefined
meson compile -C build
meson test -C build --print-errorlogs
```

The audio files for the tests are generated during the build (ffmpeg); without ffmpeg those tests are
skipped. Timing measurements (`--suite perf`) are not part of the default run. The screenshots on this
page come from `./build-rel/tests/theme_shots.exe --demo <directory> ciemny jasny`, run with
`LANGUAGE=en`.

The interface looks best with the [Inter](https://rsms.me/inter/) typeface installed in the system
(files in `third_party/inter`). Without it, Segoe UI is used.

</details>

## Keyboard shortcuts

The essentials: `Space` play or pause, `Ctrl+→` next, `Ctrl+F` search, `Ctrl+P` Now playing,
`Ctrl+M` mini player. Press `?` in the app for the cheat sheet.

<details>
<summary><b>All shortcuts</b></summary>

"mini" = also works in the mini player.

| Shortcut | Action | mini |
|---|---|---|
| `Space` | play or pause | yes |
| `Ctrl+→` / `Ctrl+←` | next / previous track | yes |
| `Shift+→` / `Shift+←` | skip 5 s | yes |
| `Ctrl+Shift+→` / `Ctrl+Shift+←` | skip 30 s | yes |
| `Ctrl+↑` / `Ctrl+↓` | volume up / down by 5 | yes |
| `M` | mute or unmute | yes |
| `Ctrl+S` | shuffle | yes |
| `Ctrl+R` | repeat: all, one track, off | yes |
| `Ctrl+L` | add the playing track to Liked songs or remove it | yes |
| `Ctrl+T` | sleep timer | yes |
| `[` / `]` | lyrics 0.5 s earlier / later | |
| `Ctrl+1` … `Ctrl+6` | Home, Albums, Artists, Tracks, Playlists, Stats | |
| `Ctrl+P` | open or close Now playing | |
| `Ctrl+J` | go to the playing track (its playlist or album) | |
| `Alt+←` | back | |
| `Ctrl+F` | search the library | |
| `Ctrl+N` | new playlist | |
| `F2` | rename the selected playlist | |
| `Ctrl+Q` | show or hide the queue | |
| `Ctrl+M` | mini player or full window | yes |
| `Ctrl+,` | settings | yes |
| `Esc` | close Now playing or the search results | |
| `?` / `F1` | keyboard shortcuts | yes |
| `Ctrl+Shift+Q` | quit | yes |
| `Shift+F10` / `Menu` | menu for the focused track | |
| `Alt+↑` / `Alt+↓`, `Delete` | in a playlist and in the queue: move, remove | |

In a text field, letters, `?`, space and the arrow keys belong to the field.

</details>

## From the terminal

```sh
apollon "D:/Music/a.flac"                   # play a file, several files or a folder
apollon "D:/Lists/evening.m3u8"             # import a playlist
apollonctl play --search "night trams"      # play the search results
apollonctl sleep 30                         # stop in 30 minutes
apollonctl stats month                      # stats for the month
```

<details>
<summary><b>More commands</b></summary>

```sh
apollonctl library add "D:/Music"     # add a folder to the library
apollonctl scan                       # scan (changes only), with progress
apollonctl play --search "radiohead"  # play the search results
apollonctl queue next "D:/Music/a.flac"    # play next
apollonctl queue mv 5 2               # move item 5 to position 2
apollonctl playlist create "Evening"  # new playlist; prints its id
apollonctl playlist add 1 "D:/Music/b.flac"
apollonctl seek +30                   # skip forward 30 s
apollonctl volume 40
apollonctl shuffle on                 # shuffle
apollonctl repeat one                 # repeat: off, all or one
apollonctl sleep 30                   # stop in 30 min; also track, album, queue, off
apollonctl stats month                # stats: week, month, year or all
apollonctl status
apollonctl watch                      # live daemon events
```

For the full list, run `apollonctl` without arguments. Messages are in English or Polish, depending on
`LANGUAGE`, `LC_ALL`, `LC_MESSAGES`, `LANG`, or on the system if none of them is set.

</details>

## Privacy

apollon works entirely offline. It connects to the internet for two purposes only, and both are optional:

| What for | Where | When | What it sends |
|---|---|---|---|
| Lyrics | LRCLIB | by itself, after 2 s of a track without lyrics; **on by default**, you can turn it off in Settings → Playback | artist, title, album, duration |
| Identifying untagged files | AcoustID, MusicBrainz, Cover Art Archive | **only** after you click "Identify" and agree | an audio fingerprint and the length, then recording and release identifiers |

File names, folders and your listening history are never sent anywhere.

<details>
<summary><b>Exactly what goes where, and what we write to your files</b></summary>

**Lyrics.** apollon downloads them from LRCLIB by itself when a track without lyrics has been playing
for more than 2 s (once per playback). The switch for downloading missing lyrics automatically in
Settings → Playback turns this off; only the "Look up lyrics on LRCLIB" button in the lyrics panel
remains.

`https://lrclib.net` receives the artist (the first one, if there are several), the title, album and
duration of the track, and the name and version of the program. The server also sees your IP address.
File names, folders and listening history are never sent anywhere. Downloaded lyrics are kept in
`%LOCALAPPDATA%\apollon\lyrics` (`data\lyrics` in the portable version); you can delete them at any time. apollon writes nothing to your music
folders unless you turn on saving downloaded lyrics as `.lrc` files next to the track, or choose that
in the lyrics panel menu. The other exception is tags you approve yourself (below).

**Identifying untagged files** starts only after you click "Identify" and agree. It applies only to
files that have neither an artist nor a title. This is what gets sent:

| Server | What it receives |
|---|---|
| `https://api.acoustid.org` | an audio fingerprint of the first 2 minutes, the track length, the application key and your AcoustID key |
| `https://musicbrainz.org` | recording and release identifiers from the AcoustID response, the address of the apollon repository |
| `https://coverartarchive.org` (redirects to `archive.org`) | the release identifier, the address of the apollon repository |

Each of them also sees your IP address. Audio, file names and folders are not sent. Your AcoustID key
is stored only in Windows Credential Manager (entry `apollon/acoustid-user`); a button in Settings →
Library removes it. You can also turn off the prompt about identifying files there. Downloaded covers
are in `%LOCALAPPDATA%\apollon\tagger` (`data\tagger` in the portable version) and disappear when they are no longer needed.

**Writing tags.** Only what you approve in the review window goes into a file, and only if the file
still has no artist or title. apollon fills in empty fields and leaves existing ones alone. It works on
a copy next to the file, checks that the audio hasn't changed, and only then replaces the original. You
can turn writing off in Settings → Library, where you'll also find "Undo last tagging". Files that
exist only in the cloud (OneDrive) are skipped.

**Notifications.** The first time it shows one, apollon registers its identifier in the registry
(`HKCU\Software\Classes\AppUserModelId`), because Windows requires that from programs that don't come
from the Microsoft Store. You can turn notifications off in Settings → Notifications.

</details>

## Project status

| | |
|---|---|
| ✅ Done | playback, library, playlists, lyrics, themes, stats, tagging, Windows integration, English version, Opus |
| 🔜 Next | Subsonic and Navidrome servers, a digital signature |
| 💭 Later | Linux, more formats |

Details in the [roadmap](docs/ROADMAP.md).

<details>
<summary><b>What is in which directory</b></summary>

| Directory | Contents |
| --- | --- |
| `daemon/` | apollond: decoders, player, queue, controller, scanner, covers, history, database |
| `client-gtk/` | apollon — the GUI (GTK 4 + libadwaita), styles in `data/style.css` |
| `client-cli/` | apollonctl |
| `common/` | IPC protocol, IPC client, reading the library and playlists, search, stats, M3U |
| `platform/` | the only place for system-dependent code (IPC, windows, media overlay, notifications) |
| `tools/` | application icon, release package, manual trials of the overlay and notifications |
| `po/` | translations (gettext): source strings in Polish, English in `en.po` |
| `tests/` | unit and integration tests, performance measurements |
| `docs/` | specification, roadmap, protocol, database, visual design, cycle reports |

</details>

The documentation is in English, with a Polish copy next to each file (`*.pl.md`). Comments in the code
are in Polish.

## License

apollon's code: [MIT](LICENSE) © 2026 Mikołaj Koper. The Inter font: SIL Open Font License 1.1
([third_party/inter/OFL.txt](third_party/inter/OFL.txt)).

The installer and the ZIP also contain libraries by other authors. The FFmpeg in them includes GPL parts,
so the ready-made packages are as a whole subject to **GPL-3.0**. The libraries, their licenses and
websites are listed in [docs/THIRD_PARTY.md](docs/THIRD_PARTY.md); the license texts and the
addresses of the libraries' source code are in the package in `share/licenses`.
