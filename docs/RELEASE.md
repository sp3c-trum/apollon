# Releasing apollon

**English** · [Polski](RELEASE.pl.md)

A release is two files in `dist/`, made from the same package, a folder `apollon-<version>/` that works
on Windows without MSYS2: the installer `apollon-<version>-setup.exe` and the portable version
`apollon-<version>-portable.zip`. The version number is in one place: `project(version: …)` in `meson.build`; from there
it goes to VERSIONINFO, "About", `hello`, `--version` and the installer.

## Release steps

Git Bash, `C:\msys64\clang64\bin` first in PATH. You need [Inno Setup](https://jrsoftware.org/isdl.php)
6.7 or newer (checked with 7.1.1); the script finds `ISCC.exe` in the registry and Program Files itself.

1. **Licenses.** A package with FFmpeg from MSYS2 is as a whole subject to GPL-3.0
   ([THIRD_PARTY](THIRD_PARTY.md)). A new library without a license text stops `make_dist.py`: add the text
   to `third_party/licenses/<package>`. Check that the source addresses in `PACKAGES.txt` work.
2. **Version**: `version` in `meson.build` and a new section in `CHANGELOG.md` (in Polish, with a short
   summary in English). File names and screenshots in the README.
3. **Build** (once, the directory then stays): `meson setup build-dist --buildtype=release
   -Db_ndebug=true -Dstrip=true` (clang 23 also needs `-Dc_args=-Wno-error=unused-but-set-global`).
4. **Tests, package, ZIP and installer** with one command:
   ```sh
   python tools/make_installer.py --acoustid-keys "$APPDATA/apollon/keys.ini"
   ```
   Also `meson test -C build` (ASan) and the measurements `meson test -C build-rel --suite perf`, with
   nothing else running. Compare the results with "Measurements" below only on the same computer.
5. **The package on this computer**: `tools\check_dist.ps1` (below).
6. **The installer and the ZIP on this computer**: `tools\test_installer.ps1` and
   `tools\check_portable.ps1` (below).
7. **A clean system**: Sandbox or a virtual machine (below).
8. **Tag** on `main`, after merging: `git tag -a v<version> -F <description> --cleanup=whitespace`,
   `git push origin v<version>`. The description is the section from `CHANGELOG.md`.
9. **Release** on GitHub from that tag (the website or `gh release create v<version> <files>
   --verify-tag --notes-file <description>`): `apollon-<version>-setup.exe`,
   `apollon-<version>-portable.zip` and their `.sha256` files. In the description: what's new, who the
   installer is for and who the ZIP is for (the table in the README), the SmartScreen warning, the
   SHA-256 sum and where to get the libraries' sources (THIRD_PARTY).

After step 4 don't change files in `dist/apollon-<version>/` any more: the installer and the ZIP have a copy of them.

## Measurements

The `perf` suite, build-rel, medians. Both versions were measured on the same day on the same laptop
(Ryzen 3 5300U, 8 GB, 60 Hz screen). The numbers in `M4 cycle` come from another computer (144 Hz) and
can't be compared with these.

| Measurement | M4.8 | 0.9.0 |
| --- | --- | --- |
| GUI startup, cold (window with the library) | 1779 ms | 1571 ms |
| GUI startup, warm | 1727 ms | 1544 ms |
| Mini player startup, cold | — | 1208 ms |
| **Loading a queue of 3000 tracks** | 172 ms | **780 ms** |
| Attaching and sorting 20,000 tracks | 263 ms | 386 ms |
| Track filter, a completely different query | 154 ms | 225 ms |
| Reading the library from the database | 70.7 ms | 69.9 ms |
| Scrolling Albums down / up (p95 interval) | 24.4 / 23.6 ms | 24.7 / 23.9 ms |
| Scrolling Tracks down / up (p95 interval) | 19.1 / 18.1 ms | 19.5 / 18.4 ms |
| Searching 20,000 tracks, slowest phrase | — | 18.3 ms |
| Stats: year / all time (150,000 plays) | — | 80.2 / 95.7 ms |

The long queue, sorting and the filter got slower (repeated three times, alternating). On this laptop
`gui-frames-perf` also fails with the M4.8 code: at 60 Hz (16.7 ms per frame) little is left before the
22.2 ms threshold.

## Putting the package together

`make_installer.py` runs `make_dist.py`; the package alone is made like this:

```sh
python tools/make_dist.py --acoustid-keys "$APPDATA/apollon/keys.ini"
```

- Without a fresh, complete test result (everything except `perf`, newer than the programs) the script
  runs `meson test` itself, and makes no package if anything fails. A test repeated separately counts by
  its latest result, and the script lists what was repeated.
- `--acoustid-keys`: a file with `[acoustid] app_key`, from outside the repository. Only that one key
  goes to `share/apollon/keys.ini`. **Anyone who receives the package can read it.** Without the argument
  the package has no key and untagged files are identified from their names only. The key in
  `%APPDATA%\apollon\keys.ini` takes precedence.
- `dlls.txt` in the package lists the DLLs with their packages. A new entry compared with the previous
  package is a warning: check where it came from and what license it has.
- `share/licenses`: license texts of the packages, the `PACKAGES.txt` list with source addresses, `SOURCES.txt` and
  the common texts in `texts/`.

## What is in the package

| Directory | Contents |
| --- | --- |
| `bin` | the three programs, `apollon.ico`, DLLs from MSYS2, `gspawn-win64-helper*.exe` (GLib) |
| `lib/gdk-pixbuf-2.0` | image loaders and `loaders.cache` with relative paths |
| `share/glib-2.0/schemas` | GTK 4 schemas (file chooser) |
| `share/icons` | Adwaita: symbolic icons only; hicolor: `index.theme` |
| `share/locale` | `apollon.mo` (pl, en) and the Polish catalogs of GTK, libadwaita and GLib |
| `share/apollon` | Inter fonts for the installer, `keys.ini` |
| `etc/fonts` | fontconfig configuration |

The programs find these relative to themselves, and GTK, GLib and GdkPixbuf relative to their DLLs, so
the folder can be moved. `gdbus.exe` is left out on purpose: apollon doesn't use D-Bus, and GIO only
prints a warning that nobody sees.

## The installer

`installer/apollon.iss` is the whole installer and uninstaller. It gets the version, paths and names from
`dist/installer/version.iss`, which `make_installer.py` writes. `tools/check_installer.py` makes sure that
`[Files]` has the whole package and nothing else (it also compares it with the list of files ISCC really
packed) and that the names match the code; without a package it runs in `meson test` as `installer-check`.

- **For one user**, without an administrator: `%LOCALAPPDATA%\Programs\apollon`. `AppId` is fixed: Windows
  recognizes an update by it, so never change it.
- **An update** replaces the files in place and removes DLLs that the new package no longer has. The data
  stays, and the daemon migrates the database at first start.
- **A running apollon** is first closed politely (windows, then `apollonctl quit`), for up to 15 s. After
  that the Windows Restart Manager tries.
- **The Start menu shortcut** has the application's AppUserModelID. Notifications then work without the
  `HKCU\Software\Classes\AppUserModelId` key; the program still creates it, for use without the installer.
- **Inter** is installed for the user only if neither they nor the whole system has it. The uninstaller
  removes the font only if this installer added it (`InterInstalled` in the uninstall entry says whether
  it did).
- **"Open with"** (the `openwith` task, on by default) for `.flac`, `.mp3`, `.m3u` and `.m3u8`: a ProgId
  `apollon.<extension>`, `OpenWithProgids` and `Applications\apollon.exe` in `HKCU\Software\Classes`. It
  doesn't change the default application: Windows lets only the user do that. Unticking the task during
  an update removes the entries, and extension keys that also hold entries of other programs stay.
- **The uninstaller** removes the program, shortcuts, associations, jump list, AUMID and Inter. It asks about the data
  separately, with "No" as the default. After "Yes", `%APPDATA%\apollon`, `%LOCALAPPDATA%\apollon`, the
  AcoustID key in Credential Manager and the notification settings are gone. It never touches music files
  or `.lrc` files. In silent mode (`/VERYSILENT`) the data stays unless you pass `/DELETEDATA`.

A new Credential Manager entry, data directory or registry key in the program has to be added to the
uninstaller too.

## Portable version

`apollon-<version>-portable.zip` is one folder `apollon-<version>/`: the package and `portable.ini` next to
`bin`. The file alone (its contents don't matter) switches `common/paths.c`: the database, covers,
settings, themes, lyrics and logs go to `data` next to it. The installer doesn't contain it, and neither
does the package in `dist/`, so there it behaves like an installed one.

- The daemon's channel and the window's "single instance" have a hash of the directory in their names, so
  the portable and the installed version don't get mixed up.
- No associations, jump list or Inter font. The AUMID in `HKCU` is created with the first notification,
  and the AcoustID key is always in Credential Manager (the README mentions both).
- A new data directory in the program means a new function in `common/paths.c` and an entry in the
  `paths` test.

```powershell
powershell -ExecutionPolicy Bypass -File tools\check_portable.ps1
```

Half a minute: it unpacks the ZIP into a folder with Polish characters, starts the window without the
variables that move the data directories, and checks that the data is in `data` and that nothing changed in
`%APPDATA%\apollon`, `%LOCALAPPDATA%\apollon` and the registry.

## Digital signature and SmartScreen

The installer is **not signed**, because there is no certificate yet. When it was downloaded from the
internet, Windows shows a blue "Windows protected your PC" window with an unknown publisher. The way on is
"More info" → "Run anyway". The browser may also warn that the file isn't commonly downloaded. Say so in the
release description and give the SHA-256 sum to compare:

```powershell
Get-FileHash apollon-0.9.0-setup.exe
```

A computer with Smart App Control turned on (Windows 11) may block an unsigned program with no way around it.

The place for signing is ready and turned off: `SIGN_COMMAND` in `tools/make_installer.py` (a `signtool`
command). Once it is filled in, the script signs the three programs in the package, and Inno Setup signs
the installer and uninstaller. A signature alone doesn't remove the warning at once: SmartScreen still has
to build up trust in the publisher.

## Trying the installer on this computer

```powershell
python tools\make_installer.py --package-only --test-variant
powershell -ExecutionPolicy Bypass -File tools\test_installer.ps1
```

`--package-only` takes the package from `dist/` as it is: after a code change do step 4 first.

About a minute. Installation, "Open with", the window and `apollonctl status`, opening a file, an update while apollon is running,
uninstalling with the data kept, installing again, uninstalling with the data deleted, and a comparison of
traces on disk and in the registry. The test uses the `apollon-proba` variant: the same script and package,
but separate names, data directories and `AppId`, so it **doesn't touch your data** (and checks that at the
end). Only the Inter font is shared; it appears for a moment. Report: `dist/test_installer.txt`. After an
interrupted run add `-Clean`.

## Checking the package on this computer

```powershell
powershell -ExecutionPolicy Bypass -File tools\check_dist.ps1
```

The script copies the package to a folder with a space and Polish characters in its name, runs it in an
empty environment (PATH: the package's `bin` and Windows) and checks the programs, icons, SVG, GTK's
Polish strings, the folder chooser, daemon startup, silent playback and that no DLL came from MSYS2. It
doesn't touch user data. The result: `dist/check_dist.txt` and a screenshot of the window,
`dist/check_dist.png` (**look at it**). Exit code 1 = something failed.

This doesn't replace a clean system: this computer has, for example, drivers and Visual C++ libraries.

## Checking in Windows Sandbox

Sandbox is part of Windows Pro, Enterprise and Education ("Turn Windows features on or off" → "Windows
Sandbox"). **The Home edition doesn't have it**: use a virtual machine there (e.g. VirtualBox) or
another computer without MSYS2.

Save this as `dist\apollon.wsb`, correct the paths and double-click it. Inside, run the installer from
`C:\release`:

```xml
<Configuration>
  <MappedFolders>
    <MappedFolder>
      <HostFolder>C:\dev\apollon\dist</HostFolder>
      <SandboxFolder>C:\release</SandboxFolder>
      <ReadOnly>true</ReadOnly>
    </MappedFolder>
    <MappedFolder>
      <HostFolder>C:\Music\Sample</HostFolder>
      <SandboxFolder>C:\Music</SandboxFolder>
      <ReadOnly>true</ReadOnly>
    </MappedFolder>
  </MappedFolders>
</Configuration>
```

The installer:

1. The language follows the system (Polish, English elsewhere), the MIT license shows Polish characters
   correctly, and nothing asks for an administrator. The desktop shortcut is unchecked
   and "Open with" is checked.
2. After installation "Launch apollon" opens the window. Pin it to the taskbar and open it again from the
   Start menu: there should be one item, and the jump list works.
3. Run the installer again with the window open: apollon closes by itself, and the library and settings stay.
4. Uninstalling from Windows Settings: the question about data has "No" as the default. After "No" and
   installing again, the library is there.
5. Uninstalling with "Yes": there is no `%APPDATA%\apollon`, `%LOCALAPPDATA%\apollon`, Inter in the font
   settings or shortcuts, and the files in `C:\Music` are untouched.

The program (between points 2 and 3):

1. The window opens without a message about a missing DLL; text is sharp and set in Inter.
2. All icons are drawn (sidebar, bar, hearts, modes), with no "missing image" anywhere.
3. "Add music folder" opens the system dialog; after choosing `C:\Music`, albums appear with covers.
4. FLAC, MP3 and Opus play (by ear), and the next track follows without a gap.
5. The cursor over the artist in Now playing is a hand, and arrows at the edge of the window.
6. Settings: changing the language to English and back, the light theme, and "About" showing the right
   version and the licenses.
7. A volume key shows the media overlay with the title and cover; the track change notification arrives
   when the window is hidden.
8. Lyrics arrive from LRCLIB (certificates come from the Windows store).
9. "Show in folder" in the track menu opens the folder.
10. After the window is closed, `apollond.exe` disappears from Task Manager.
11. Right-click a `.flac` in Explorer → "Open with" → apollon plays the file; several selected files play
    in the order of their names. The default application is the same as before.

The portable version: unpack the ZIP, start `bin\apollon.exe`, add `C:\Music`, close it. A `data` folder
appears, and `%APPDATA%\apollon` and `%LOCALAPPDATA%\apollon` don't exist.
