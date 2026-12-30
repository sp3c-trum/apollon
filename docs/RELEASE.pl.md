# Wydanie apollona

[English](RELEASE.md) · **Polski**

Paczka to folder `dist/apollon-<wersja>/`, który działa na Windowsie bez MSYS2. Instalator
(M10.3) weźmie go w całości. Numer wersji jest w jednym miejscu: `project(version: …)`
w `meson.build`; stamtąd idzie do VERSIONINFO, „O programie”, `hello` i `--version`.

## Składanie

Git Bash, `C:\msys64\clang64\bin` na początku PATH (skrypt potrzebuje Pythona z clang64):

```sh
meson setup build-dist --buildtype=release -Db_ndebug=true -Dstrip=true
meson compile -C build-dist
meson test -C build-dist --print-errorlogs
python tools/make_dist.py --acoustid-keys "$APPDATA/apollon/keys.ini"
```

(clang 23 wymaga jeszcze `-Dc_args=-Wno-error=unused-but-set-global`.)

- Bez świeżego, pełnego wyniku testów (wszystkie poza `perf`, nowsze od programów) skrypt
  sam uruchamia `meson test`, a przy błędzie paczki nie robi. Test powtórzony osobno liczy
  się według ostatniego wyniku, a skrypt wypisuje, co było powtarzane.
- `--acoustid-keys`: plik z `[acoustid] app_key`, spoza repozytorium. Do
  `share/apollon/keys.ini` trafia tylko ten jeden klucz. **Każdy, kto dostanie paczkę, może
  go odczytać.** Bez argumentu paczka nie ma klucza i pliki bez tagów są rozpoznawane
  tylko z nazw. Klucz w `%APPDATA%\apollon\keys.ini` ma pierwszeństwo.
- `dlls.txt` w paczce to lista DLL z pakietami. Nowa pozycja względem poprzedniej paczki
  jest ostrzeżeniem: sprawdź, skąd się wzięła i jaką ma licencję.
- `share/licenses`: teksty licencji pakietów, spis `PACKAGES.txt` i wspólne teksty w `texts/`.

## Co jest w paczce

| Katalog | Zawartość |
| --- | --- |
| `bin` | trzy programy, `apollon.ico`, DLL z MSYS2, `gspawn-win64-helper*.exe` (GLib) |
| `lib/gdk-pixbuf-2.0` | loadery obrazów i `loaders.cache` ze ścieżkami względnymi |
| `share/glib-2.0/schemas` | schematy GTK 4 (okno wyboru plików) |
| `share/icons` | Adwaita: tylko symboliczne; hicolor: `index.theme` |
| `share/locale` | `apollon.mo` (pl, en) i polskie katalogi GTK, libadwaita, GLib |
| `share/apollon` | fonty Inter dla instalatora, `keys.ini` |
| `etc/fonts` | konfiguracja fontconfig |

Programy znajdują to względem siebie, a GTK, GLib i GdkPixbuf względem swoich DLL, więc
folder można przenieść. Celowo nie ma `gdbus.exe`: apollon nie używa D-Bus, a GIO wypisuje
tylko ostrzeżenie, którego nikt nie widzi.

## Sprawdzenie na tym komputerze

```powershell
powershell -ExecutionPolicy Bypass -File tools\check_dist.ps1
```

Skrypt kopiuje paczkę do folderu ze spacją i polskimi znakami, uruchamia ją w pustym
środowisku (PATH: `bin` paczki i Windows) i sprawdza programy, ikony, SVG, polskie napisy
GTK, okno wyboru folderu, start demona, bezgłośne granie i to, czy żadna DLL nie przyszła
z MSYS2. Danych użytkownika nie dotyka. Wynik: `dist/check_dist.txt` i zrzut okna
`dist/check_dist.png` (**obejrzyj go**). Kod wyjścia 1 = coś zawiodło.

To nie zastępuje czystego systemu: ten komputer ma np. sterowniki i biblioteki Visual C++.

## Sprawdzenie w Piaskownicy Windows

Piaskownica jest w Windows Pro, Enterprise i Education („Włącz lub wyłącz funkcje systemu
Windows” → „Piaskownica systemu Windows”). **W wersji Home jej nie ma**: tam użyj maszyny
wirtualnej (np. VirtualBox) albo skopiuj folder paczki na inny komputer bez MSYS2.

Zapisz jako `dist\apollon.wsb`, popraw ścieżki i otwórz dwuklikiem:

```xml
<Configuration>
  <MappedFolders>
    <MappedFolder>
      <HostFolder>C:\Users\Admin\Desktop\apollon-main\dist\apollon-0.9.0</HostFolder>
      <SandboxFolder>C:\apollon</SandboxFolder>
      <ReadOnly>true</ReadOnly>
    </MappedFolder>
    <MappedFolder>
      <HostFolder>C:\Muzyka\Próbka</HostFolder>
      <SandboxFolder>C:\Muzyka</SandboxFolder>
      <ReadOnly>true</ReadOnly>
    </MappedFolder>
  </MappedFolders>
  <LogonCommand>
    <Command>C:\apollon\bin\apollon.exe</Command>
  </LogonCommand>
</Configuration>
```

Do sprawdzenia:

1. Okno startuje bez komunikatu o brakującej DLL; tekst jest ostry (bez Inter: Segoe UI).
2. Wszystkie ikony są narysowane (panel, pasek, serca, tryby), nigdzie „brak obrazu”.
3. „Dodaj folder z muzyką” otwiera systemowe okno; po wyborze `C:\Muzyka` pojawiają się
   albumy z okładkami.
4. FLAC, MP3 i Opus grają (słuchem), następny utwór wchodzi bez przerwy.
5. Kursor nad wykonawcą w „Teraz odtwarzane” to dłoń, przy krawędzi okna strzałki.
6. Ustawienia: zmiana języka na English i z powrotem, motyw jasny, „O programie” pokazuje
   właściwą wersję i licencje.
7. Klawisz głośności pokazuje nakładkę multimediów z tytułem i okładką; powiadomienie
   o zmianie utworu przychodzi, gdy okno jest schowane.
8. Teksty z LRCLIB przychodzą (certyfikaty bierze się z magazynu Windows).
9. „Pokaż w folderze” w menu utworu otwiera folder.
10. Po zamknięciu okna `apollond.exe` znika z Menedżera zadań.
