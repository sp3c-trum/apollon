# Releasing apollon

**English** · [Polski](RELEASE.pl.md)

The package is the folder `dist/apollon-<version>/`, which works on Windows without MSYS2. The installer
(M10.3) will take it as a whole. The version number is in one place: `project(version: …)` in
`meson.build`; from there it goes to VERSIONINFO, "About", `hello` and `--version`.

## Putting it together

Git Bash, `C:\msys64\clang64\bin` first in PATH (the script needs the Python from clang64):

```sh
meson setup build-dist --buildtype=release -Db_ndebug=true -Dstrip=true
meson compile -C build-dist
meson test -C build-dist --print-errorlogs
python tools/make_dist.py --acoustid-keys "$APPDATA/apollon/keys.ini"
```

(clang 23 also needs `-Dc_args=-Wno-error=unused-but-set-global`.)

- Without a fresh, complete test result (everything except `perf`, newer than the programs) the script
  runs `meson test` itself, and makes no package if anything fails. A test repeated separately counts by
  its latest result, and the script lists what was repeated.
- `--acoustid-keys`: a file with `[acoustid] app_key`, from outside the repository. Only that one key
  goes to `share/apollon/keys.ini`. **Anyone who receives the package can read it.** Without the argument
  the package has no key and untagged files are identified from their names only. The key in
  `%APPDATA%\apollon\keys.ini` takes precedence.
- `dlls.txt` in the package lists the DLLs with their packages. A new entry compared with the previous
  package is a warning: check where it came from and what license it has.
- `share/licenses`: license texts of the packages, the `PACKAGES.txt` list and the common texts in
  `texts/`.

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

## Checking on this computer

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
Sandbox"). **The Home edition doesn't have it**: use a virtual machine there (e.g. VirtualBox) or copy
the package folder to another computer without MSYS2.

Save this as `dist\apollon.wsb`, correct the paths and double-click it:

```xml
<Configuration>
  <MappedFolders>
    <MappedFolder>
      <HostFolder>C:\dev\apollon\dist\apollon-0.9.0</HostFolder>
      <SandboxFolder>C:\apollon</SandboxFolder>
      <ReadOnly>true</ReadOnly>
    </MappedFolder>
    <MappedFolder>
      <HostFolder>C:\Music\Sample</HostFolder>
      <SandboxFolder>C:\Music</SandboxFolder>
      <ReadOnly>true</ReadOnly>
    </MappedFolder>
  </MappedFolders>
  <LogonCommand>
    <Command>C:\apollon\bin\apollon.exe</Command>
  </LogonCommand>
</Configuration>
```

What to check:

1. The window opens without a message about a missing DLL; text is sharp (without Inter: Segoe UI).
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
