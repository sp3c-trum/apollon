<div align="center">

# apollon

**Szybki, natywny odtwarzacz muzyki dla Windowsa, napisany w C.**
Pliki lokalne w centrum, FLAC jako format pierwszej klasy, dźwięk od razu po kliknięciu.

![C17](https://img.shields.io/badge/C-17-555?logo=c)
![GTK 4](https://img.shields.io/badge/GTK-4%20%2B%20libadwaita-4a86cf)
![Windows](https://img.shields.io/badge/Windows-MSYS2%20CLANG64-0078d4?logo=windows)
![Licencja MIT](https://img.shields.io/badge/licencja-MIT-green)

<img src="docs/mockups/albumy.png" alt="Makieta widoku Albumy" width="820">

<sub>Makieta widoku „Albumy” z <code>docs/mockups</code> — projekt wyglądu, według którego powstaje GUI.</sub>

</div>

---

> **In English:** apollon is a fast, native music player for Windows, written in C with GTK 4.
> It plays local FLAC, MP3 and Opus files gaplessly, keeps its library up to date by itself, and shows
> synced lyrics and listening stats. A background process (`apollond`) plays the music, so the
> window and the `apollonctl` command line are only remote controls. The interface is in English
> or Polish: it follows the system language, and you can change it in Settings → Appearance →
> Language. `apollonctl` follows `LANGUAGE`, `LC_ALL`, `LC_MESSAGES`, `LANG`, then the system.
> The rest of this page and the documentation are in Polish.

## Co to jest

apollon to odtwarzacz dla tych, którzy trzymają muzykę na dysku i chcą, żeby po
prostu grała — szybko, bez ekranu ładowania, także przy bibliotece z ponad
10 000 utworów. Wygląd jest nowoczesny, inspirowany Sonorą: ciemny, jasny albo
własny motyw.

- **FLAC** (do 24 bit / 192 kHz), **MP3** i **Opus** (`.opus`), odtwarzanie **bez przerw (gapless)**.
- **Biblioteka**: odświeża się sama po zmianach w folderach, tagi, okładki w trzech rozmiarach,
  historia odsłuchań, wyszukiwanie pełnotekstowe.
- **Start**: ostatnio słuchane albumy i playlisty, nowości w bibliotece, Twój tydzień,
  albumy dawno niesłuchane i ostatnio polubione utwory.
- **GUI** w GTK 4 + libadwaita: Albumy, Wykonawcy, Utwory, widok albumu,
  „Teraz odtwarzane”, pasek odtwarzania i skróty klawiszowe.
- **Motywy**: Ciemny, Jasny, Czarny OLED i Automatyczny (wg trybu Windows) oraz
  własne pliki CSS przeładowywane na żywo. Akcent, poświata i tło „Teraz
  odtwarzane” biorą kolory z okładki, z pilnowanym kontrastem tekstu.
- **Ustawienia** (Ctrl+,): wygląd, foldery biblioteki, urządzenie wyjściowe
  przełączane w trakcie grania, pamięć kolejki, powiadomienia, lista skrótów.
- **Playlisty**: mozaika okładek albo własna okładka z pliku JPEG/PNG, zmiana kolejności przeciąganiem, menu
  kontekstowe „Dodaj do playlisty” w każdym widoku, przeciąganie utworów
  i albumów na playlistę w panelu. Import i eksport **M3U/M3U8** (także stare
  .m3u w CP1250); pliki spoza biblioteki z importu też grają.
- **Polubione**: serce przy każdym utworze, w pasku i w miniodtwarzaczu, Ctrl+L dla
  grającego utworu i stała playlista „Polubione” z sortowaniem i eksportem M3U.
- **Kolejka**: panel po prawej (Ctrl+Q), „Odtwórz następne”, przestawianie,
  „Wyczyść” i usuwanie z cofnięciem. Demon pamięta kolejkę i miejsce
  w utworze po restarcie (startuje w pauzie). **Losowo** (Ctrl+S) i **Powtarzaj**
  (Ctrl+R: wszystko albo jeden utwór) bez przerw na stykach; wyłączenie Losowo
  oddaje pierwotną kolejność. Przy włączonym Losowo „Odtwórz” na albumie albo
  playliście zaczyna od losowego utworu, a dwuklik od wybranego.
- **Wyszukiwanie globalne** (Ctrl+F) z wynikami na żywo: najlepszy wynik,
  utwory, albumy, wykonawcy i playlisty, bez polskich znaków („lzy” znajduje
  „Łzy”), poniżej 50 ms na 20 000 utworów.
- **Integracja z Windowsem**: tytuł i okładka w nakładce multimediów (Win+A,
  klawisz głośności), klawisze multimedialne bez hooków, powiadomienie przy
  zmianie utworu, gdy apollon jest w tle.
- **Pasek zadań Windows**: poprzedni, odtwórz i następny pod miniaturą okna, postęp
  utworu na ikonie, a pod prawym klikiem ostatnio odtwarzane albumy i playlisty.
- **Miniodtwarzacz** (`apollon --mini`, Ctrl+M): małe okno z okładką
  i przyciskami, z opcją „zawsze na wierzchu”; startuje szybciej niż pełne okno.
- **Płynność**: przewijanie siatki 2000 albumów i tabeli 20 000 utworów
  z klatką p95 ok. 21–31 ms (cel: ≥ 45 fps), start okna z biblioteką
  w ok. 2,5 s.
- **Teksty** przewijane w rytm utworu: z pliku `.lrc` obok utworu albo z tagu,
  a gdy ich nie ma — z [LRCLIB](https://lrclib.net), pobierane same po 2 s grania
  (można wyłączyć, patrz „Prywatność”) i na życzenie zapisywane jako `.lrc` obok
  utworu. **ReplayGain** w trybie utworu i albumu.
- **Statystyki** słuchania za tydzień, miesiąc, rok albo cały czas: liczniki
  z porównaniem do poprzedniego okresu, wykres dzień po dniu, mapa godzin i dni
  tygodnia, serie dni, najczęściej słuchane utwory, albumy i wykonawcy oraz
  odkrycia. Liczone lokalnie, z historii na Twoim dysku; w terminalu
  `apollonctl stats`.
- **Pliki bez tagów**: apollon znajduje je sam i po Twojej zgodzie rozpoznaje po dźwięku
  (AcoustID, MusicBrainz, Cover Art Archive) albo z nazw plików. Propozycje przeglądasz,
  poprawiasz i zatwierdzasz, a apollon zapisuje je do plików FLAC i MP3 (albo tylko do
  biblioteki; tagi Opusa zawsze trafiają tylko tam). Ostatnie tagowanie można cofnąć.
- **apollonctl** — pełne sterowanie z terminala.

## Skróty klawiszowe

Ta sama lista jest w apollonie pod klawiszem `?` albo `F1` oraz w Ustawieniach.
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

## Prywatność

apollon łączy się z siecią w dwóch celach: po brakujący tekst utworu i, tylko gdy o to
poprosisz, żeby rozpoznać pliki bez tagów.

**Teksty.** Pobiera je z LRCLIB sam, gdy utwór bez tekstu gra dłużej niż 2 s (raz na odtworzenie). Wyłącza to
przełącznik „Automatycznie pobieraj brakujące teksty” w Ustawieniach → Odtwarzanie;
zostaje wtedy tylko przycisk „Szukaj tekstu w LRCLIB” w panelu tekstu.

Do `https://lrclib.net` trafiają: wykonawca (pierwszy z kilku), tytuł, album i czas
trwania utworu oraz nazwa i wersja programu. Serwer widzi też Twój adres IP. Nazwy
plików, foldery i historia odsłuchań nigdzie nie są wysyłane. Pobrane teksty leżą
w `%LOCALAPPDATA%\apollon\lyrics`; można je skasować w każdej chwili. Do folderów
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
Pobrane okładki są w `%LOCALAPPDATA%\apollon\tagger` i znikają, gdy nie są już potrzebne.

**Zapis tagów.** Do pliku trafia tylko to, co zatwierdzisz w oknie przeglądu, i tylko gdy plik
nadal nie ma wykonawcy ani tytułu. apollon uzupełnia puste pola, istniejących nie rusza.
Pracuje na kopii obok pliku, sprawdza, że dźwięk się nie zmienił, i dopiero wtedy podmienia
oryginał. Zapis wyłączysz w Ustawieniach → Biblioteka; tam też jest „Cofnij ostatnie
tagowanie”. Pliki, które są tylko w chmurze (OneDrive), apollon przy tym pomija.

## Jak to działa

Muzykę gra **demon `apollond`**, a programy z oknem i terminal są tylko jego
klientami. Zamknięcie okna nie przerywa muzyki, dopóki działa inny klient.
Miniodtwarzacz to drugie okno tego samego procesu `apollon`, z tym samym
połączeniem z demonem.

```
 apollon (GTK: okno + miniodtwarzacz)      apollonctl
      │   \  powiadomienia (toast)              │
      │    └── odczyt SQLite (tylko do odczytu)  │
      │                                          │
      └──────────── named pipe, JSON lines ──────┘
                            │
                        apollond ── nakładka multimediów Windows (SMTC),
                            │       klawisze multimedialne
   kolejka (z pamięcią) · playlisty · kontroler · skaner · historia · SQLite
                            │
   dekoder (FLAC / MP3 / Opus) → ring buffer → miniaudio (WASAPI)
```

- GUI uruchamia demona samo, równolegle ze startem okna, i łączy się, gdy ten
  zgłosi gotowość. Demon nie ma okna ani konsoli, a mimo to prowadzi nakładkę
  multimediów — działa ona także przy zamkniętym oknie.
- Nakładka i powiadomienia to surowe WinRT w C (nagłówki mingw-w64), bez C++
  i bez dodatkowych bibliotek.
- Wątek audio nie alokuje pamięci, nie bierze blokad i nie robi I/O — dane
  płyną przez lock-free ring buffer.
- Kod zależny od systemu siedzi wyłącznie w `platform/` (`win32/`, `posix/`),
  więc wersja na Linuksa to nowa implementacja tej warstwy, nie przepisywanie.

Protokół IPC: [docs/PROTOCOL.md](docs/PROTOCOL.md) · baza biblioteki:
[docs/DATABASE.md](docs/DATABASE.md) · wygląd: [docs/DESIGN.md](docs/DESIGN.md) ·
własne motywy: [docs/THEMES.md](docs/THEMES.md).

## Budowanie

Wymagania: Windows 10/11 i [MSYS2](https://www.msys2.org/). W terminalu
**MSYS2 CLANG64**:

```sh
pacman -S --needed mingw-w64-clang-x86_64-{toolchain,meson,ninja,pkgconf,gtk4,libadwaita,adwaita-icon-theme,hicolor-icon-theme,librsvg,gdk-pixbuf2,gettext-tools,flac,mpg123,ffmpeg,sqlite3}
```

Potem (Git Bash albo MSYS2, z `C:\msys64\clang64\bin` w `PATH`):

```sh
# build do używania
meson setup build-rel --buildtype=release -Db_ndebug=if-release
meson compile -C build-rel
./build-rel/client-gtk/apollon.exe          # albo --mini: sam miniodtwarzacz

# build deweloperski z ASan/UBSan i testy
meson setup build -Db_sanitize=address,undefined
meson compile -C build
meson test -C build --print-errorlogs
```

Testy generują pliki audio ffmpegiem przy budowaniu; bez ffmpeg są pomijane,
a nie oblane. Pomiary czasu (`--suite perf`: płynność klatek, start GUI,
zapytania biblioteki, wyszukiwanie, zapis kolejki) są poza domyślnym przebiegiem.

**Powiadomienia.** Przy pierwszym powiadomieniu apollon rejestruje swój
identyfikator aplikacji w `HKCU\Software\Classes\AppUserModelId` (tego
wymaga Windows dla programów spoza Microsoft Store). Wyłączysz je
w Ustawieniach → Powiadomienia.

**Font.** Interfejs używa kroju [Inter](https://rsms.me/inter/) zainstalowanego
w systemie (pliki w `third_party/inter`; zainstaluje go instalator w M10).
Bez niego apollon używa Segoe UI Variable.

## Z terminala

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

## Struktura

| Katalog | Zawartość |
| --- | --- |
| `daemon/` | apollond: dekodery, player, kolejka, kontroler, skaner, okładki, historia, baza |
| `client-gtk/` | apollon — GUI (GTK 4 + libadwaita), style w `data/style.css` |
| `client-cli/` | apollonctl |
| `common/` | protokół IPC, klient IPC, odczyt biblioteki i playlist, wyszukiwanie, statystyki, M3U |
| `platform/` | jedyne miejsce na kod zależny od systemu (IPC, okna, nakładka multimediów, powiadomienia) |
| `tools/` | ikona aplikacji, próby ręczne nakładki i powiadomień |
| `po/` | tłumaczenia (gettext): teksty źródłowe po polsku, `en.po` angielski, `pl.po` odmiana liczebników |
| `tests/` | testy jednostkowe, integracyjne i pomiary wydajności |
| `docs/` | specyfikacja, plan, protokół, baza, projekt wyglądu, raporty z cykli |

## Stan i plan

Gotowe: **M0–M8** — odtwarzanie, demon z IPC i kolejką, biblioteka, GUI
z albumami, wykonawcami, utworami, „Teraz odtwarzane”, płynnością i szybkim
startem, nakładka multimediów Windows, klawisze multimedialne, miniodtwarzacz,
powiadomienia, playlisty z własnymi okładkami oraz importem i eksportem M3U,
przestawialna kolejka z pamięcią po restarcie, globalne wyszukiwanie, motywy
z kolorami z okładki, okno ustawień, teksty utworów, ReplayGain, tryby losowo
i powtarzaj. Z **M11** gotowe są statystyki, mapa nawyków i odkrycia, z **M12**
polubione utwory, obserwowanie folderów, strona startowa, wyłącznik
czasowy, pasek zadań Windows i komplet skrótów.
Dalej: reszta M12 (tagowanie, wersja angielska), serwer Subsonic (M9), instalator (M10).

Szczegóły: [docs/ROADMAP.md](docs/ROADMAP.md), [docs/SPEC.md](docs/SPEC.md),
raport cyklu M6: [docs/M6 cycle.md](docs/M6%20cycle.md).

<table>
<tr>
<td><img src="docs/mockups/album.png" alt="Makieta widoku albumu"></td>
<td><img src="docs/mockups/teraz.png" alt="Makieta widoku Teraz odtwarzane"></td>
</tr>
<tr>
<td align="center"><sub>Widok albumu (makieta)</sub></td>
<td align="center"><sub>„Teraz odtwarzane” (makieta)</sub></td>
</tr>
<tr>
<td colspan="2" align="center"><img src="docs/mockups/mini.png" alt="Makieta miniodtwarzacza" width="420"></td>
</tr>
<tr>
<td colspan="2" align="center"><sub>Miniodtwarzacz (makieta)</sub></td>
</tr>
</table>

## Licencja

[MIT](LICENSE) © 2026 Mikołaj Koper. Font Inter: SIL Open Font License 1.1
([third_party/inter/OFL.txt](third_party/inter/OFL.txt)).
