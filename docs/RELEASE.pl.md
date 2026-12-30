# Wydanie apollona

[English](RELEASE.md) · **Polski**

Wydanie to dwa pliki w `dist/`, zrobione z tej samej paczki, czyli folderu `apollon-<wersja>/`,
który działa na Windowsie bez MSYS2: instalator `apollon-<wersja>-setup.exe` i wersja przenośna
`apollon-<wersja>-portable.zip`. Numer wersji jest w jednym miejscu: `project(version: …)`
w `meson.build`; stamtąd idzie do VERSIONINFO, „O programie”, `hello`, `--version`
i instalatora.

## Kroki wydania

Git Bash, `C:\msys64\clang64\bin` na początku PATH. Potrzebny
[Inno Setup](https://jrsoftware.org/isdl.php) 6.7 albo nowszy (sprawdzone na 7.1.1); skrypt
sam znajduje `ISCC.exe` w rejestrze i Program Files.

1. **Licencje.** Paczka z FFmpeg z MSYS2 podlega jako całość GPL-3.0: przed pierwszym
   publicznym wydaniem trzeba to rozstrzygnąć (ROADMAP M10.1b, [THIRD_PARTY](THIRD_PARTY.pl.md)).
2. **Wersja**: `version` w `meson.build`, commit.
3. **Build** (raz, potem katalog zostaje): `meson setup build-dist --buildtype=release
   -Db_ndebug=true -Dstrip=true` (clang 23 wymaga jeszcze
   `-Dc_args=-Wno-error=unused-but-set-global`).
4. **Testy, paczka, ZIP i instalator** jednym poleceniem:
   ```sh
   python tools/make_installer.py --acoustid-keys "$APPDATA/apollon/keys.ini"
   ```
5. **Paczka na tym komputerze**: `tools\check_dist.ps1` (niżej).
6. **Instalator i ZIP na tym komputerze**: `tools\test_installer.ps1`
   i `tools\check_portable.ps1` (niżej).
7. **Czysty system**: Piaskownica albo maszyna wirtualna (niżej).
8. **Tag**: `git tag -a v<wersja> -m "apollon <wersja>"`, `git push origin v<wersja>`.
9. **Wydanie** na GitHubie z tego taga: `apollon-<wersja>-setup.exe`,
   `apollon-<wersja>-portable.zip` i ich pliki `.sha256`. W opisie: co nowego, dla kogo instalator,
   a dla kogo ZIP (tabela w README), ostrzeżenie SmartScreen, suma
   SHA-256 i skąd wziąć źródła bibliotek (THIRD_PARTY).

Po kroku 4 nie zmieniaj już plików w `dist/apollon-<wersja>/`: instalator i ZIP mają ich kopię.

## Składanie paczki

`make_installer.py` uruchamia `make_dist.py`; samą paczkę robi się tak:

```sh
python tools/make_dist.py --acoustid-keys "$APPDATA/apollon/keys.ini"
```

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

## Instalator

`installer/apollon.iss` to cały instalator i deinstalator. Wersję, ścieżki i nazwy dostaje
z `dist/installer/version.iss`, które pisze `make_installer.py`. `tools/check_installer.py`
pilnuje, że w `[Files]` jest cała paczka i nic poza nią (porównuje też z listą plików
naprawdę spakowanych przez ISCC), a nazwy zgadzają się z kodem; bez paczki idzie
w `meson test` jako `installer-check`.

- **Dla jednego użytkownika**, bez administratora: `%LOCALAPPDATA%\Programs\apollon`. `AppId` jest
  stały: po nim Windows poznaje aktualizację, więc nigdy go nie zmieniaj.
- **Aktualizacja** podmienia pliki w miejscu i usuwa DLL, których nowa paczka już nie ma.
  Dane zostają, a bazę migruje demon przy pierwszym starcie.
- **Działający apollon** jest najpierw zamykany po dobroci (okna, potem `apollonctl quit`),
  do 15 s. Potem próbuje Restart Manager Windows.
- **Skrót w menu Start** ma AppUserModelID aplikacji. Powiadomienia działają wtedy bez klucza
  `HKCU\Software\Classes\AppUserModelId`; program zakłada go nadal, dla wersji bez instalatora.
- **Inter** jest instalowany dla użytkownika tylko, gdy nie ma go ani on, ani cały system.
  Deinstalator usuwa font tylko wtedy, gdy dodał go ten instalator (`InterInstalled` we wpisie
  deinstalatora mówi, czy tak było).
- **„Otwórz za pomocą”** (zadanie `openwith`, domyślnie włączone) dla `.flac`, `.mp3`, `.m3u`
  i `.m3u8`: ProgId `apollon.<rozszerzenie>`, `OpenWithProgids` i `Applications\apollon.exe`
  w `HKCU\Software\Classes`. Domyślnej aplikacji nie zmienia: Windows pozwala na to tylko
  użytkownikowi. Odznaczenie zadania przy aktualizacji usuwa wpisy, a klucze rozszerzeń,
  w których są też wpisy innych programów, zostają.
- **Deinstalator** usuwa program, skróty, skojarzenia, listę skoków, AUMID i Inter. O dane pyta osobno,
  domyślnie „Nie”. Po „Tak” znikają `%APPDATA%\apollon`, `%LOCALAPPDATA%\apollon`, klucz
  AcoustID z Menedżera poświadczeń i ustawienia powiadomień. Plików z muzyką i `.lrc` nie rusza.
  Po cichu (`/VERYSILENT`) dane zostają, chyba że podasz `/DELETEDATA`.

Nowy wpis w Menedżerze poświadczeń, katalog danych albo klucz rejestru w programie musi
trafić też do deinstalatora.

## Wersja przenośna

`apollon-<wersja>-portable.zip` to jeden folder `apollon-<wersja>/`: paczka i `portable.ini` obok
`bin`. Sam plik (treść nie ma znaczenia) przełącza `common/paths.c`: baza, okładki, ustawienia,
motywy, teksty i dzienniki idą do `data` obok niego. Instalator go nie zawiera; paczka
w `dist/` też nie, więc tam działa jak zainstalowana.

- Kanał demona i „jedna kopia” okna mają w nazwie odcisk katalogu, więc wersja przenośna
  i zainstalowana nie mieszają się.
- Bez skojarzeń, listy skoków i fontu Inter. AUMID w `HKCU` powstaje przy pierwszym
  powiadomieniu, a klucz AcoustID zawsze leży w Menedżerze poświadczeń (README mówi o obu).
- Nowy katalog danych w programie to nowa funkcja w `common/paths.c` i wpis w teście `paths`.

```powershell
powershell -ExecutionPolicy Bypass -File tools\check_portable.ps1
```

Pół minuty: rozpakowuje ZIP do folderu z polskimi znakami, uruchamia okno bez zmiennych
przestawiających katalogi danych i sprawdza, że dane są w `data`, a w `%APPDATA%\apollon`, `%LOCALAPPDATA%\apollon`
i rejestrze nic się nie zmieniło.

## Podpis cyfrowy i SmartScreen

Instalator **nie jest podpisany**, bo nie ma jeszcze certyfikatu. Po pobraniu z sieci Windows
pokazuje niebieskie okno „System Windows ochronił ten komputer” z nieznanym wydawcą. Dalej
idzie się przez „Więcej informacji” → „Uruchom mimo to”. Przeglądarka też może ostrzec, że
plik jest rzadko pobierany. Napisz o tym w opisie wydania i podaj sumę SHA-256 do porównania:

```powershell
Get-FileHash apollon-0.9.0-setup.exe
```

Komputer z włączoną Inteligentną kontrolą aplikacji (Windows 11) może niepodpisany program
zablokować bez możliwości ominięcia.

Miejsce na podpis jest gotowe i wyłączone: `SIGN_COMMAND` w `tools/make_installer.py`
(polecenie `signtool`). Po jego wpisaniu skrypt podpisze trzy programy w paczce, a Inno Setup
instalator i deinstalator. Sam podpis nie usuwa ostrzeżenia od razu: SmartScreen musi jeszcze
nabrać zaufania do wydawcy.

## Próba instalatora na tym komputerze

```powershell
python tools\make_installer.py --package-only --test-variant
powershell -ExecutionPolicy Bypass -File tools\test_installer.ps1
```

`--package-only` bierze paczkę z `dist/` taką, jaka jest: po zmianie kodu najpierw krok 4.

Około minuty. Instalacja, „Otwórz za pomocą”, okno i `apollonctl status`, otwarcie pliku, aktualizacja przy działającym apollonie,
deinstalacja z zachowaniem danych, ponowna instalacja, deinstalacja z usunięciem danych
i porównanie śladów na dysku i w rejestrze. Próba używa wariantu `apollon-proba`: ten sam
skrypt i paczka, ale osobne nazwy, katalogi danych i `AppId`, więc **Twoich danych nie
dotyka** (i sprawdza to na końcu). Wspólny jest tylko font Inter, który na chwilę się
pojawia. Raport: `dist/test_installer.txt`. Po przerwanej próbie dodaj `-Clean`.

## Sprawdzenie paczki na tym komputerze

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
wirtualnej (np. VirtualBox) albo innego komputera bez MSYS2.

Zapisz jako `dist\apollon.wsb`, popraw ścieżki i otwórz dwuklikiem. Instalator uruchom
w środku z `C:\wydanie`:

```xml
<Configuration>
  <MappedFolders>
    <MappedFolder>
      <HostFolder>C:\Users\Admin\Desktop\apollon-main\dist</HostFolder>
      <SandboxFolder>C:\wydanie</SandboxFolder>
      <ReadOnly>true</ReadOnly>
    </MappedFolder>
    <MappedFolder>
      <HostFolder>C:\Muzyka\Próbka</HostFolder>
      <SandboxFolder>C:\Muzyka</SandboxFolder>
      <ReadOnly>true</ReadOnly>
    </MappedFolder>
  </MappedFolders>
</Configuration>
```

Instalator:

1. Język zgodny z systemem (polski, w innych angielski), licencja MIT z polskimi znakami,
   bez pytania o administratora. Skrót na pulpicie jest odznaczony,
   „Otwórz za pomocą” zaznaczone.
2. Po instalacji „Uruchom apollon” otwiera okno. Przypnij je do paska zadań i otwórz ponownie
   z menu Start: to ma być jedna pozycja, a lista skoków działa.
3. Uruchom instalator jeszcze raz przy otwartym oknie: apollon sam się zamyka, a biblioteka
   i ustawienia zostają.
4. Deinstalacja z Ustawień Windows: pytanie o dane ma domyślne „Nie”. Po „Nie” i ponownej
   instalacji biblioteka jest na miejscu.
5. Deinstalacja z „Tak”: nie ma `%APPDATA%\apollon`, `%LOCALAPPDATA%\apollon`, Inter
   w Ustawieniach czcionek ani skrótów, a pliki w `C:\Muzyka` są nietknięte.

Program (między punktami 2 i 3):

1. Okno startuje bez komunikatu o brakującej DLL; tekst jest ostry i krojem Inter.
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
11. Prawy klik na `.flac` w Eksploratorze → „Otwórz za pomocą” → apollon gra plik; kilka
    zaznaczonych plików gra w kolejności nazw. Domyślna aplikacja jest ta sama co przedtem.

Wersja przenośna: rozpakuj ZIP, uruchom `bin\apollon.exe`, dodaj `C:\Muzyka`, zamknij. Powstaje
folder `data`, a `%APPDATA%\apollon` i `%LOCALAPPDATA%\apollon` nie istnieją.
