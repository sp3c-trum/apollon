<div align="center">

[English](README.md) · **Polski**

<img src="data/icons/apollon.svg" alt="" width="96">

# apollon

**Twoja muzyka, z Twojego dysku. Szybko, ładnie i bez przerw między utworami.**

Natywny odtwarzacz dla Windowsa, napisany w C i GTK 4.

![Napisane z Claude](https://img.shields.io/badge/napisane%20z-Claude-d97757?logo=claude&logoColor=white)
![C17](https://img.shields.io/badge/C-17-555?logo=c)
![GTK 4](https://img.shields.io/badge/GTK-4%20%2B%20libadwaita-4a86cf)
![Windows 10/11](https://img.shields.io/badge/Windows-10%20%2F%2011-0078d4)
![Licencja MIT](https://img.shields.io/badge/licencja-MIT-green)

</div>

> [!NOTE]
> 🤖 **Ten projekt powstał z pomocą [Claude](https://claude.com/claude-code).** Kod, testy
> i dokumentację pisał Claude Code na podstawie specyfikacji, decyzji i uwag autora.

<div align="center">

<img src="docs/img/start.png" alt="Widok Start: ostatnio słuchane albumy, nowości w bibliotece i podsumowanie tygodnia" width="860">

</div>

## Dlaczego apollon

- ⚡ **Szybki.** Okno z biblioteką startuje w ok. 2,5 s, a wyszukiwanie w 20 000 utworów trwa
  poniżej 50 ms. To natywny program, bez przeglądarki w środku.
- 🎧 **Gra bez przerw.** FLAC do 24 bit / 192 kHz, MP3 i Opus. Albumy koncertowe i miksy płyną
  tak, jak je nagrano, a ReplayGain wyrównuje głośność.
- 🎨 **Bierze kolory z okładki.** Akcent, poświata i tło zmieniają się razem z muzyką.
- 📁 **Sam pilnuje biblioteki.** Wrzucasz pliki do folderu, a one pojawiają się w apollonie.
- 🔒 **Trzyma dane u Ciebie.** Bez konta, reklam i telemetrii. Historia słuchania nie opuszcza
  Twojego dysku.

## Jak wygląda

<table>
<tr>
<th width="50%">Ciemny motyw</th>
<th width="50%">Jasny motyw</th>
</tr>
<tr>
<td><img src="docs/img/teraz.png" alt="Teraz odtwarzane z tekstem utworu, ciemny motyw"></td>
<td><img src="docs/img/teraz-jasny.png" alt="Teraz odtwarzane z tekstem utworu, jasny motyw"></td>
</tr>
<tr>
<td colspan="2" align="center"><sub><b>Teraz odtwarzane</b>: tekst przewija się w rytm utworu</sub></td>
</tr>
<tr>
<td><img src="docs/img/albumy.png" alt="Siatka albumów, ciemny motyw"></td>
<td><img src="docs/img/albumy-jasny.png" alt="Siatka albumów, jasny motyw"></td>
</tr>
<tr>
<td colspan="2" align="center"><sub><b>Albumy</b>: cała kolekcja w jednej siatce</sub></td>
</tr>
<tr>
<td><img src="docs/img/album.png" alt="Widok albumu, ciemny motyw"></td>
<td><img src="docs/img/album-jasny.png" alt="Widok albumu, jasny motyw"></td>
</tr>
<tr>
<td colspan="2" align="center"><sub><b>Album</b>: akcent wzięty z okładki</sub></td>
</tr>
<tr>
<td align="center"><img src="docs/img/mini.png" alt="Miniodtwarzacz, ciemny motyw" width="380"></td>
<td align="center"><img src="docs/img/mini-jasny.png" alt="Miniodtwarzacz, jasny motyw" width="380"></td>
</tr>
<tr>
<td colspan="2" align="center"><sub><b>Miniodtwarzacz</b>: małe okno, może być zawsze na wierzchu</sub></td>
</tr>
</table>

<table>
<tr>
<td width="50%"><img src="docs/img/statystyki.png" alt="Statystyki słuchania"></td>
<td width="50%"><img src="docs/img/szukaj.png" alt="Wyniki wyszukiwania"></td>
</tr>
<tr>
<td align="center"><sub><b>Statystyki</b>: ile, kiedy i czego słuchasz</sub></td>
<td align="center"><sub><b>Wyszukiwanie</b>: wyniki na żywo, także bez polskich znaków</sub></td>
</tr>
</table>

<sub>Prawdziwe zrzuty okna apollona. Biblioteka jest przykładowa: wykonawcy, albumy i okładki
są wymyślone.</sub>

## Co potrafi

**Słuchanie**

- Kolejka z przestawianiem, „Odtwórz następne” i cofaniem usunięć. Po restarcie wraca razem
  z miejscem w utworze.
- Losowo i Powtarzaj, wyłącznik czasowy i „Zatrzymaj po bieżącym”.
- Teksty z pliku `.lrc`, z tagów albo z [LRCLIB](https://lrclib.net).

**Biblioteka**

- Obserwowanie folderów, które rozpoznaje też przeniesione pliki.
- Strona startowa z ostatnio słuchanymi, nowościami i albumami, do których dawno nie zaglądasz.
- Playlisty z mozaiką okładek albo własnym obrazem, Polubione, import i eksport M3U.
- Rozpoznawanie plików bez tagów po dźwięku. Każdą propozycję zatwierdzasz, a tagowanie
  można cofnąć.
- Statystyki za tydzień, miesiąc, rok i cały czas, z mapą godzin i odkryciami.

**Windows**

- Otwieranie plików i folderów: „Otwórz za pomocą”, upuszczenie na okno albo wiersz poleceń.
- Klawisze multimedialne, nakładka z okładką i powiadomienia o zmianie utworu.
- Przyciski i postęp utworu na pasku zadań, ostatnie albumy pod prawym klikiem.
- Motywy: Ciemny, Jasny, Czarny OLED, zgodny z systemem albo [własny plik CSS](docs/THEMES.pl.md).
  Zacznij od [szablonu z opisem](client-gtk/data/themes/_template.css), który jest w folderze motywów.
- Interfejs po polsku i angielsku, pełna obsługa z klawiatury.
- `apollonctl`, czyli sterowanie wszystkim z terminala.

## Jak to działa

Muzykę gra **`apollond`**, mały program w tle. Okno, miniodtwarzacz i terminal to tylko piloty,
które z nim rozmawiają. Dzięki temu zajęte okno nie zacina dźwięku, a zamknięcie jednego pilota
nie przerywa muzyki, dopóki działa inny.

```mermaid
flowchart LR
    GUI["🖥️ apollon<br/>okno i miniodtwarzacz"] <-->|polecenia i zdarzenia| D
    CLI["⌨️ apollonctl<br/>terminal"] <-->|polecenia i zdarzenia| D
    WIN["🪟 Windows<br/>klawisze i nakładka"] <--> D
    D["🎵 apollond<br/>kolejka, skaner, historia"] --> DEC["dekoder<br/>FLAC · MP3 · Opus"]
    DEC --> BUF["bufor bez blokad"] --> OUT["🔊 karta dźwiękowa"]
    D --> DB[("biblioteka<br/>SQLite")]
    DB -->|tylko odczyt| GUI
```

- **Dźwięk ma pierwszeństwo.** Wątek audio nie rezerwuje pamięci, nie czeka na blokady i nie
  czyta z dysku.
- **Dźwięk nie przechodzi przez okno.** Między programami idą tylko krótkie polecenia
  i zdarzenia.
- **Kod systemowy jest w jednym miejscu.** Cała część zależna od Windowsa leży w `platform/`,
  co ułatwi wersję na Linuksa.

Dla ciekawych: [protokół](docs/PROTOCOL.pl.md) · [baza](docs/DATABASE.pl.md) ·
[wygląd](docs/DESIGN.pl.md) · [specyfikacja](docs/SPEC.pl.md)

## Instalacja

**Wymagania:** Windows 10 (od wersji 1809) albo Windows 11, 64-bitowy (x64). Uprawnienia
administratora nie są potrzebne.

Pobierz jeden z plików z [wydań na GitHubie](https://github.com/sp3c-trum/apollon/releases):

- **Instalator** `apollon-0.9.0-setup.exe`: uruchom go i przejdź przez kilka okien.
- **Wersja przenośna** `apollon-0.9.0-portable.zip`: rozpakuj cały ZIP i uruchom `bin\apollon.exe`.

Potem wskaż folder z muzyką. Resztą apollon zajmie się sam. Co nowego: [CHANGELOG](CHANGELOG.md).

> [!IMPORTANT]
> apollon nie ma jeszcze podpisu cyfrowego, więc przy pierwszym uruchomieniu Windows pokaże
> „System Windows ochronił ten komputer”. Wybierz **Więcej informacji → Uruchom mimo to**.
> Komputer z włączoną Inteligentną kontrolą aplikacji (Windows 11) może go zablokować całkiem.

Czy plik jest oryginalny, sprawdzisz w PowerShellu. Wynik ma być taki sam jak w pliku `.sha256`
obok wydania:

```powershell
Get-FileHash apollon-0.9.0-setup.exe
```

| | Instalator (`setup.exe`) | Wersja przenośna (`portable.zip`) |
|---|---|---|
| Dla kogo | na własny komputer | na pendrive albo na próbę |
| Start | menu Start, lista skoków na pasku zadań | `bin\apollon.exe` z rozpakowanego folderu |
| Biblioteka i ustawienia | w profilu użytkownika | w folderze `data` obok programu |
| „Otwórz za pomocą” dla FLAC, MP3 i M3U | tak (do odznaczenia) | nie |
| Font Inter | instaluje, jeśli go nie ma | nie, zastępuje go Segoe UI |
| Aktualizacja | nowy instalator | nowy ZIP w miejsce starego, folder `data` zostaje |

<details>
<summary><b>Wersja przenośna: co zostaje w systemie</b></summary>

O tym, że wersja jest przenośna, decyduje plik `portable.ini` obok folderu `bin`. Baza, okładki,
ustawienia, motywy, teksty i dzienniki leżą wtedy w `data`. Rozpakuj ją tam, gdzie wolno Ci
zapisywać, a więc nie w `Program Files`. Poza folderem programu mogą zostać:

- identyfikator powiadomień w `HKCU\Software\Classes\AppUserModelId` i ich ustawienia Windows
  (`HKCU\Software\Microsoft\Windows\CurrentVersion\Notifications\Settings`), oba pod nazwą
  `io.github.sp3c_trum.Apollon`, dopiero od pierwszego powiadomienia;
- Twój klucz AcoustID, jeśli go wpiszesz: zawsze w Menedżerze poświadczeń Windows
  (`apollon/acoustid-user`), nigdy w folderze programu. Na innym komputerze trzeba go wpisać od nowa,
  a na tym samym ma go też wersja zainstalowana;
- drobne pliki samego Windowsa i GTK, np. ostatnio używane pliki.

Biblioteka pamięta pełne ścieżki. Gdy pendrive dostanie inną literę dysku, dodaj folder z muzyką
jeszcze raz. Wersja przenośna i zainstalowana mogą działać obok siebie, każda z własną biblioteką.

</details>

### Budowanie ze źródeł

Potrzebujesz Windowsa 10 lub 11 i [MSYS2](https://www.msys2.org/).

**1.** W terminalu **MSYS2 CLANG64** zainstaluj pakiety:

```sh
pacman -S --needed git mingw-w64-clang-x86_64-{toolchain,meson,ninja,pkgconf,gtk4,libadwaita,adwaita-icon-theme,hicolor-icon-theme,librsvg,gdk-pixbuf2,gettext-tools,flac,mpg123,ffmpeg,sqlite3,curl,chromaprint,taglib}
```

**2.** W katalogu projektu zbuduj i uruchom:

```sh
meson setup build-rel --buildtype=release -Db_ndebug=if-release
meson compile -C build-rel
./build-rel/client-gtk/apollon.exe
```

**3.** Wskaż folder z muzyką. Resztą apollon zajmie się sam.

<details>
<summary><b>Build deweloperski, testy i font</b></summary>

```sh
meson setup build -Db_sanitize=address,undefined
meson compile -C build
meson test -C build --print-errorlogs
```

Pliki audio do testów powstają przy budowaniu (ffmpeg); bez ffmpeg te testy są pomijane.
Pomiary czasu (`--suite perf`) są poza domyślnym przebiegiem. Zrzuty do tej strony:
`./build-rel/tests/theme_shots.exe --demo <katalog> ciemny jasny`.

Interfejs najlepiej wygląda z krojem [Inter](https://rsms.me/inter/) zainstalowanym w systemie
(pliki w `third_party/inter`). Bez niego używa Segoe UI.

</details>

## Skróty klawiszowe

Najważniejsze: `Spacja` odtwórz lub wstrzymaj, `Ctrl+→` następny, `Ctrl+F` szukaj, `Ctrl+P`
„Teraz odtwarzane”, `Ctrl+M` miniodtwarzacz. Ściągę w programie otwiera `?`.

<details>
<summary><b>Wszystkie skróty</b></summary>

„mini” = działa też w miniodtwarzaczu.

| Skrót | Działanie | mini |
|---|---|---|
| `Spacja` | odtwórz albo wstrzymaj | tak |
| `Ctrl+→` / `Ctrl+←` | następny / poprzedni utwór | tak |
| `Shift+→` / `Shift+←` | przewiń o 5 s | tak |
| `Ctrl+Shift+→` / `Ctrl+Shift+←` | przewiń o 30 s | tak |
| `Ctrl+↑` / `Ctrl+↓` | głośniej / ciszej o 5 | tak |
| `M` | wycisz albo przywróć dźwięk | tak |
| `Ctrl+S` | losowo | tak |
| `Ctrl+R` | powtarzaj: wszystko, jeden utwór, wyłączone | tak |
| `Ctrl+L` | grający utwór do Polubionych albo z nich | tak |
| `Ctrl+T` | wyłącznik czasowy | tak |
| `[` / `]` | tekst utworu wcześniej / później o 0,5 s | |
| `Ctrl+1` … `Ctrl+6` | Start, Albumy, Wykonawcy, Utwory, Playlisty, Statystyki | |
| `Ctrl+P` | otwórz albo zamknij „Teraz odtwarzane” | |
| `Ctrl+J` | przejdź do grającego utworu (jego playlista albo album) | |
| `Alt+←` | wstecz | |
| `Ctrl+F` | szukaj w bibliotece | |
| `Ctrl+N` | nowa playlista | |
| `F2` | zmień nazwę zaznaczonej playlisty | |
| `Ctrl+Q` | pokaż albo ukryj kolejkę | |
| `Ctrl+M` | miniodtwarzacz albo pełne okno | tak |
| `Ctrl+,` | ustawienia | tak |
| `Esc` | zamknij „Teraz odtwarzane” albo wyniki wyszukiwania | |
| `?` / `F1` | ściąga skrótów | tak |
| `Ctrl+Shift+Q` | zakończ | tak |
| `Shift+F10` / `Menu` | menu utworu z fokusem | |
| `Alt+↑` / `Alt+↓`, `Delete` | na playliście i w kolejce: przesuń, usuń | |

W polu tekstowym litery, `?`, spacja i strzałki należą do pola.

</details>

## Z terminala

```sh
apollon "D:/Muzyka/a.flac"                  # zagraj plik, kilka plików albo folder
apollon "D:/Listy/wieczór.m3u8"             # zaimportuj playlistę
apollonctl play --search "nocne tramwaje"   # zagraj wyniki wyszukiwania
apollonctl sleep 30                         # zatrzymaj za 30 minut
apollonctl stats month                      # statystyki miesiąca
```

<details>
<summary><b>Więcej poleceń</b></summary>

```sh
apollonctl library add "D:/Muzyka"   # dodaj folder do biblioteki
apollonctl scan                       # przeskanuj (tylko zmiany), z postępem
apollonctl play --search "radiohead"  # zagraj wyniki wyszukiwania
apollonctl queue next "D:/Muzyka/a.flac"   # odtwórz następne
apollonctl queue mv 5 2               # przestaw pozycję 5 na miejsce 2
apollonctl playlist create "Wieczór"  # nowa playlista; wypisuje jej id
apollonctl playlist add 1 "D:/Muzyka/b.flac"
apollonctl seek +30                   # przewiń o 30 s
apollonctl volume 40
apollonctl shuffle on                 # odtwarzanie losowe
apollonctl repeat one                 # powtarzaj: off, all albo one
apollonctl sleep 30                   # zatrzymaj za 30 min; też track, album, queue, off
apollonctl stats month                # statystyki: week, month, year albo all
apollonctl status
apollonctl watch                      # zdarzenia demona na żywo
```

Pełna lista: `apollonctl` bez argumentów. Komunikaty są po polsku albo angielsku, według
`LANGUAGE`, `LC_ALL`, `LC_MESSAGES`, `LANG`, a bez nich według systemu.

</details>

## Prywatność

apollon działa w całości bez internetu. Z siecią łączy się tylko w dwóch celach i oba są opcjonalne:

| Po co | Dokąd | Kiedy | Co wysyła |
|---|---|---|---|
| Tekst utworu | LRCLIB | sam, po 2 s grania utworu bez tekstu; **domyślnie włączone**, wyłączysz w Ustawieniach → Odtwarzanie | wykonawca, tytuł, album, czas trwania |
| Rozpoznawanie plików bez tagów | AcoustID, MusicBrainz, Cover Art Archive | **tylko** po kliknięciu „Rozpoznaj” i Twojej zgodzie | odcisk dźwięku i długość, potem identyfikatory nagrań i wydań |

Nazwy plików, foldery i historia słuchania nigdzie nie są wysyłane.

<details>
<summary><b>Dokładnie co, dokąd i co zapisujemy w plikach</b></summary>

**Teksty.** Pobiera je z LRCLIB sam, gdy utwór bez tekstu gra dłużej niż 2 s (raz na odtworzenie). Wyłącza to
przełącznik „Automatycznie pobieraj brakujące teksty” w Ustawieniach → Odtwarzanie;
zostaje wtedy tylko przycisk „Szukaj tekstu w LRCLIB” w panelu tekstu.

Do `https://lrclib.net` trafiają: wykonawca (pierwszy z kilku), tytuł, album i czas
trwania utworu oraz nazwa i wersja programu. Serwer widzi też Twój adres IP. Nazwy
plików, foldery i historia odsłuchań nigdzie nie są wysyłane. Pobrane teksty leżą
w `%LOCALAPPDATA%\apollon\lyrics` (w wersji przenośnej `data\lyrics`); można je skasować w każdej chwili. Do folderów
z muzyką apollon nic nie zapisuje, chyba że włączysz „Zapisuj pobrane teksty jako
.lrc obok utworu” albo wybierzesz to w menu panelu tekstu. Drugi wyjątek to tagi,
które sam zatwierdzisz (niżej).

**Rozpoznawanie plików bez tagów** rusza dopiero po kliknięciu „Rozpoznaj” i zgodzie.
Dotyczy wyłącznie plików, które nie mają ani wykonawcy, ani tytułu. Wysyłane są:

| Serwer | Co dostaje |
|---|---|
| `https://api.acoustid.org` | odcisk dźwięku z pierwszych 2 minut, długość utworu, klucz programu i Twój klucz AcoustID |
| `https://musicbrainz.org` | identyfikatory nagrań i wydań z odpowiedzi AcoustID, adres repozytorium apollona |
| `https://coverartarchive.org` (przekierowuje do `archive.org`) | identyfikator wydania, adres repozytorium apollona |

Każdy z nich widzi też Twój adres IP. Dźwięk, nazwy plików i foldery nie są wysyłane. Twój
klucz AcoustID leży tylko w Menedżerze poświadczeń Windows (wpis `apollon/acoustid-user`);
usuwa go przycisk w Ustawieniach → Biblioteka. Tam też wyłączysz pytanie o rozpoznawanie.
Pobrane okładki są w `%LOCALAPPDATA%\apollon\tagger` (w wersji przenośnej `data\tagger`) i znikają, gdy nie są już potrzebne.

**Zapis tagów.** Do pliku trafia tylko to, co zatwierdzisz w oknie przeglądu, i tylko gdy plik
nadal nie ma wykonawcy ani tytułu. apollon uzupełnia puste pola, istniejących nie rusza.
Pracuje na kopii obok pliku, sprawdza, że dźwięk się nie zmienił, i dopiero wtedy podmienia
oryginał. Zapis wyłączysz w Ustawieniach → Biblioteka; tam też jest „Cofnij ostatnie
tagowanie”. Pliki, które są tylko w chmurze (OneDrive), apollon przy tym pomija.

**Powiadomienia.** Przy pierwszym z nich apollon zapisuje swój identyfikator w rejestrze
(`HKCU\Software\Classes\AppUserModelId`), bo Windows wymaga tego od programów spoza
Microsoft Store. Wyłączysz je w Ustawieniach → Powiadomienia.

</details>

## Stan projektu

| | |
|---|---|
| ✅ Gotowe | odtwarzanie, biblioteka, playlisty, teksty, motywy, statystyki, tagowanie, integracja z Windowsem, wersja angielska, Opus |
| 🔜 Dalej | serwery Subsonic i Navidrome, podpis cyfrowy |
| 💭 Później | Linux, kolejne formaty |

Szczegóły w [planie](docs/ROADMAP.pl.md).

<details>
<summary><b>Co jest w którym katalogu</b></summary>

| Katalog | Zawartość |
| --- | --- |
| `daemon/` | apollond: dekodery, player, kolejka, kontroler, skaner, okładki, historia, baza |
| `client-gtk/` | apollon — GUI (GTK 4 + libadwaita), style w `data/style.css` |
| `client-cli/` | apollonctl |
| `common/` | protokół IPC, klient IPC, odczyt biblioteki i playlist, wyszukiwanie, statystyki, M3U |
| `platform/` | jedyne miejsce na kod zależny od systemu (IPC, okna, nakładka multimediów, powiadomienia) |
| `tools/` | ikona aplikacji, próby ręczne nakładki i powiadomień |
| `po/` | tłumaczenia (gettext): teksty źródłowe po polsku, `en.po` angielski |
| `tests/` | testy jednostkowe, integracyjne i pomiary wydajności |
| `docs/` | specyfikacja, plan, protokół, baza, projekt wyglądu, raporty z cykli; po angielsku (`X.md`) i po polsku (`X.pl.md`) |

</details>

## Licencja

Kod apollona: [MIT](LICENSE) © 2026 Mikołaj Koper. Font Inter: SIL Open Font License 1.1
([third_party/inter/OFL.txt](third_party/inter/OFL.txt)).

Instalator i ZIP zawierają też biblioteki innych autorów. FFmpeg jest w nich w wersji
z częściami GPL, więc gotowe paczki podlegają jako całość **GPL-3.0**. Spis bibliotek, ich licencje
i strony: [docs/THIRD_PARTY.pl.md](docs/THIRD_PARTY.pl.md); teksty licencji i adresy kodu
źródłowego bibliotek są w paczce w `share/licenses`.
