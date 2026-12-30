# apollon — odtwarzacz muzyczny w C, specyfikacja projektu

[English](SPEC.md) · **Polski**

Dec 8, 2026 · @Mikołaj

## Wizja i cele

apollon to szybki, natywny odtwarzacz na Windowsa (później także na Linuksa), napisany w C: kliknięcie „play” daje dźwięk od razu, pliki lokalne są w centrum, a playlisty działają jak w Spotify. Wygląd jest nowoczesny, inspirowany Sonorą i dopracowany jak najlepiej zaprojektowane strony internetowe, z wymiennymi motywami.

- **Natychmiastowe odtwarzanie.** Proponowany cel: poniżej 100 ms od kliknięcia do dźwięku dla pliku lokalnego. Aplikacja startuje bez ekranu ładowania także przy bibliotece z ponad 10 000 utworów.
- **Biblioteka lokalna jako priorytet.** Poprawnie odczytane tagi i okładki. Sortowanie po artyście, albumie, roku, numerze ścieżki i dacie dodania. Szybkie wyszukiwanie.
- **Playlisty jak w Spotify.** Dodawanie z menu kontekstowego, przeciąganie, zmiana kolejności, okładka-mozaika, opcja „odtwórz następne” i kolejka.
- **FLAC jako format pierwszej klasy**, do 24 bit / 192 kHz. Do tego MP3 i Opus, a później Vorbis, AAC i ALAC.
- **Teksty utworów**, w tym synchronizowane (.lrc).
- **Gotowość na źródła sieciowe.** Serwer z plikami FLAC, a w przyszłości Spotify i YouTube Music, dodawane bez przebudowy rdzenia.

Na start poza zakresem: Linux (dojdzie później), macOS, edytor tagów, equalizer i wizualizacje.

## Zakres

MVP to odtwarzacz, który gra lokalną bibliotekę szybciej niż Spotify. Wersja 1.0 dokłada wszystko, czego oczekujesz na co dzień, a źródła sieciowe przychodzą dopiero potem.

| Etap | Funkcje |
| --- | --- |
| MVP (0.1) | Odtwarzanie FLAC i MP3, kolejka, skan biblioteki, widok albumów i utworów, pasek odtwarzania, klawisze multimedialne |
| 1.0 | Playlisty, wyszukiwanie, okładki w wysokiej jakości, teksty, gapless, ReplayGain, miniodtwarzacz, motywy i dopracowany wygląd, statystyki słuchania i podsumowanie roku |
| Później | Serwer sieciowy z FLAC (Subsonic/Navidrome), Spotify, YouTube Music, playlisty łączące źródła, Opus/AAC/ALAC, tryb bit-perfect jako opcja, wersja na Linuksa |

## Architektura

Demon odtwarza muzykę i trzyma stan, a klienci (GUI, miniodtwarzacz, CLI) tylko nim sterują. Miniodtwarzacz to po prostu drugi klient, więc można zamknąć główne okno, a muzyka gra dalej. W demonie działają cztery wątki: sterujący (IPC, kolejka, integracja z systemem), dekodujący, wątek audio (callback miniaudio) i skaner biblioteki.

&#91;embedded content: architektura · demon i trzej klienci\]

Dolny rząd to ścieżka dźwięku: od źródła przez dekoder i ring buffer do wyjścia audio (WASAPI). GUI czyta bibliotekę bezpośrednio z SQLite, a do demona wysyła tylko polecenia.

**Cykl życia.** apollon przy starcie uruchamia apollond, jeśli ten jeszcze nie działa. Demon nie ma własnego okna ani konsoli i kończy pracę, gdy rozłączy się ostatni klient. Dopóki otwarty jest miniodtwarzacz, muzyka gra dalej.

**Warstwa platformowa.** Kod zależny od systemu siedzi w `platform/`, w dwóch implementacjach: `win32/` i `posix/`. Obejmuje IPC, uruchamianie demona i integrację z systemem (SMTC albo MPRIS). Reszta kodu jest wspólna, więc wersja na Linuksa to nowa implementacja tej warstwy, a nie przepisywanie programu.

## Stos technologiczny

Najpierw Windows, ale każda biblioteka działa też na Linuksie, więc wersja linuksowa nie będzie wymagała ich wymiany. Demon nie zależy od GTK, więc interfejs da się kiedyś wymienić bez ruszania rdzenia.

| Warstwa | Wybór | Dlaczego | Alternatywa |
| --- | --- | --- | --- |
| Język i budowanie | C17, Meson + Ninja, MSYS2 w środowisku CLANG64 | MSYS2 to zalecany sposób budowania GTK na Windowsie. Tylko CLANG64 (clang + libc++) obsługuje sanitizery, np. ASan | Visual Studio (MSVC) + vcpkg |
| GUI | GTK4 + libadwaita | Natywne C, wygląd w całości sterowany CSS (własne motywy), wirtualizowane listy (GtkListView, GtkGridView) płynne przy tysiącach utworów, wbudowane przeciąganie. Działa na Windowsie i Linuksie | SDL3 + własny UI |
| Biblioteka bazowa | GLib (bez GTK) w demonie | Wątki, katalogi użytkownika (%APPDATA%, XDG), ścieżki UTF-8 z polskimi znakami i uruchamianie procesów jednym API na obu systemach | Własna warstwa |
| Wyjście audio | miniaudio (tylko odtwarzanie) | WASAPI na Windowsie, PipeWire/ALSA na Linuksie jednym API. Obsługuje tryb wyłączny WASAPI potrzebny później do bit-perfect | Własny kod WASAPI |
| Dekodowanie | libFLAC, libmpg123 | Referencyjny dekoder FLAC. libmpg123 odczytuje dane gapless z nagłówka LAME | FFmpeg do wszystkiego |
| Pozostałe formaty | FFmpeg (libavformat, libavcodec) jako zapas | Opus, AAC, ALAC i strumienie HTTP jednym API | — |
| Metadane i okładki | libavformat | Tagi i osadzone okładki ze wszystkich formatów jednym API | TagLib (API C) |
| Baza biblioteki | SQLite w trybie WAL + FTS5 | Jeden plik, wyszukiwanie pełnotekstowe, odczyt równoległy z zapisem | — |
| IPC | Windows: named pipe `\\.\pipe\apollon-<nazwa użytkownika>`; Linux: gniazdo Unix. JSON (jedna wiadomość na linię), yyjson | Ten sam protokół na obu systemach, inny tylko transport w warstwie platformowej | — |
| Integracja z systemem | Windows: klawisze multimedialne i SMTC (nakładka multimediów z okładką); Linux: MPRIS | Sterowanie bez otwierania okna apollona | — |
| Teksty | Plik .lrc obok utworu, tag LYRICS; opcjonalnie LRCLIB przez libcurl (tylko apollond, domyślnie włączone) | Synchronizowane teksty bez zależności od sieci | — |
| Dystrybucja | Instalator (np. Inno Setup) z bibliotekami GTK z MSYS2 | apollon działa na komputerze bez MSYS2 | Wersja przenośna (ZIP) |

Miniatury okładek są generowane raz i trzymane w `%LOCALAPPDATA%\apollon`. Dzięki temu siatka albumów nie dekoduje pełnych obrazów przy przewijaniu.

**Motywy i wygląd.** W kodzie C nie ma kolorów, rozmiarów czcionek ani odstępów. Wszystko jest w arkuszach CSS ładowanych przez GtkCssProvider. Motyw to jeden plik CSS w `%APPDATA%\apollon\themes\`, przełączany bez restartu aplikacji. Na domyślnym motywie oprą się:

- kolor akcentu brany z okładki odtwarzanego albumu, z kontrolą kontrastu,
- rozmyta okładka jako tło widoku „Teraz odtwarzane”,
- płynne animacje przejść (AdwAnimation),
- dopracowana typografia i odstępy.

## Model danych i źródła muzyki

Każdy utwór ma URI z prefiksem źródła, np. `local:C:/Muzyka/…/plik.flac` albo `subsonic:serwer/id`. Playlisty przechowują URI, a nie ścieżki, więc od pierwszego dnia mogą mieszać źródła i nie będzie potrzebna migracja bazy.

**Interfejs źródła** to struktura C ze wskaźnikami na funkcje: `browse`, `get_metadata`, `open_stream`. Na start istnieje jedno źródło, `local`. Kolejne dochodzą bez zmian w kolejce, dekoderach i GUI:

- **Serwer FLAC.** Rekomendacja: API Subsonic/OpenSubsonic, np. serwer Navidrome. Serwuje oryginalne pliki FLAC przez HTTP, a odtwarzacz dekoduje je tak samo jak pliki lokalne.
- **Spotify.** librespot jest napisany w Ruście, więc działałby jako osobny proces pomocniczy przekazujący dźwięk. Wymaga konta Premium.
- **YouTube Music.** yt-dlp jako zewnętrzny proces.

**Tabele SQLite (szkic):**

- `tracks`: uri, tytuł, artysta, artysta albumu, album, numer ścieżki i dysku, rok, gatunek, czas trwania, częstotliwość, głębia bitowa, kanały, kodek, ReplayGain, mtime pliku, data dodania
- `albums`, `artists`: dane do widoków i sortowania, ścieżka do miniatury okładki
- `playlists`: nazwa, opis, okładka, data utworzenia
- `playlist_items`: playlista, pozycja, uri, data dodania
- `tracks_fts`: indeks FTS5 tytułów, artystów i albumów do wyszukiwania

**Historia odsłuchań.** Tabela `plays` zapisuje każde odtworzenie: uri, początek (czas UTC), faktycznie przesłuchany czas w ms (bez pauz i przewiniętych fragmentów), długość utworu, czy utwór dograno do końca i czy go pominięto. Tytuł, wykonawca i album są zapisywane w wierszu w chwili odtworzenia. Dzięki temu statystyki przetrwają przeniesienie pliku, zmianę tagów albo usunięcie go z biblioteki.

- **Co liczy się jako odsłuchanie:** co najmniej 30 s i co najmniej połowa utworu albo 4 minuty, jak przy scrobblingu Last.fm. Krótsze odtworzenia trafiają do tabeli jako pominięcia, ale nie wchodzą do rankingów.
- **Kto zapisuje:** wyłącznie demon. Tylko on wie dokładnie, ile naprawdę zagrało, także przy zamkniętym GUI.
- **Kto czyta:** GUI liczy statystyki zapytaniami SQL bezpośrednio na bazie, więc protokół IPC się nie zmienia.
- Dane zostają na komputerze. Eksport do JSON i CSV będzie dostępny w ustawieniach (M11).

**Teksty** są szukane w kolejności: plik `.lrc` obok utworu, potem tag LYRICS, potem pamięć tekstów pobranych z LRCLIB (`%LOCALAPPDATA%\apollon\lyrics`), a na końcu LRCLIB online. Szukanie w sieci jest domyślnie włączone (ustawienie `lyrics_online`): pyta tylko o grający utwór, po 2 s grania, i tylko o dokładne dopasowanie. Do folderów z muzyką plik trafia na wyraźne „Zapisz jako .lrc obok utworu” albo przy włączonym `lyrics_save_lrc` (domyślnie wyłączone).

## Wydajność i jakość dźwięku

Bit-perfect nie kosztuje wydajności, a nawet ją oszczędza, bo odpada resampling. Płaci się wygodą: głośność programowa musi stać na 100%, a w trybie wyłącznym inne aplikacje milkną.

| Tryb (Windows) | Co się dzieje | Koszt |
| --- | --- | --- |
| Współdzielony WASAPI (domyślny) | Windows miksuje dźwięk wszystkich aplikacji w formacie ustawionym w Ustawieniach dźwięku (np. 48 kHz) i w razie potrzeby resampluje plik | Śladowe zużycie CPU. Plik 44,1 kHz przy karcie ustawionej na 48 kHz nie jest odtwarzany bit-perfect |
| Wyłączny WASAPI | apollon przejmuje kartę dźwiękową i wysyła próbki bez zmian, w częstotliwości pliku | Inne aplikacje milkną. Działa tylko głośność sprzętowa albo w DAC |

Na Linuksie odpowiednikami będą zwykły tryb PipeWire i tryb z dopasowaniem częstotliwości.

Decyzja: apollon gra w trybie współdzielonym. Tryb wyłączny WASAPI dojdzie później jako opcja w ustawieniach. miniaudio go obsługuje, więc będzie to zmiana konfiguracji wyjścia, a nie przebudowa.

**Koszt architektury demon + klient jest pomijalny.** Przez gniazdo płyną wyłącznie polecenia i zdarzenia (np. pozycja co 250 ms), a dźwięk nigdy go nie opuszcza. Najwięcej pamięci zużyje GTK w kliencie, nie demon.

**Zasady, które dają szybkość:**

- Callback audio nie alokuje pamięci, nie czeka na locki i nie robi I/O. Dostaje dane tylko z lock-free ring buffera.
- Po kliknięciu dekodowane są od razu pierwsze ramki. Następny utwór jest otwierany i buforowany przed końcem bieżącego, co daje gapless.
- GUI czyta bibliotekę bezpośrednio z SQLite (tylko odczyt, WAL) zamiast pobierać tysiące utworów przez IPC.
- Listy są wirtualizowane, a miniatury ładowane z cache.
- Skaner działa w tle i przy ponownym skanie sprawdza tylko pliki o zmienionym mtime.

## Roadmapa krok po kroku

Trzynaście kamieni milowych, od M0 do M12 (kroki M12 i lista „Później”: docs/ROADMAP.md). Każdy kończy się działającym programem. Kroki wewnątrz kamienia to osobne zadania dla Claude Code, każde z własnym commitem. Każdy krok przechodzisz tym samym cyklem, opisanym w [Praca z Claude Code](#mn1jjz5tt68.8151).

Przy każdym kamieniu: **Kroki** to lista zadań, **Prompt** to przykładowe polecenie na start sesji, **Gotowe, gdy** to kryterium, które Claude ma spełnić, a **Sprawdź sam** to to, czego żaden test nie wyłapie.

### M0 — Przygotowanie i szkielet

Cel: puste repozytorium, które się kompiluje, ma testy i wszystkie dokumenty.

**Zanim uruchomisz Claude Code (robisz sam):**

1. Zainstaluj [Git for Windows](https://git-scm.com/downloads/win). Claude Code używa z niego Git Basha do uruchamiania poleceń.
2. Zainstaluj Claude Code w PowerShellu: `irm https://claude.ai/install.ps1 | iex`, potem sprawdź `claude --version`.
3. Zainstaluj [MSYS2](https://www.msys2.org/), otwórz terminal **MSYS2 CLANG64** i zainstaluj zależności: `pacman -S --needed mingw-w64-clang-x86_64-{toolchain,meson,ninja,pkgconf,gtk4,libadwaita,adwaita-icon-theme,hicolor-icon-theme,librsvg,gdk-pixbuf2,gettext-tools,flac,mpg123,ffmpeg,sqlite3}` (ikony, loadery SVG i gettext-tools potrzebuje GUI: zasoby GTK w czasie działania i budowanie `pl.mo`)
4. Dodaj `C:\msys64\clang64\bin` do zmiennej PATH w Windowsie, żeby Claude Code widział kompilator, Mesona i biblioteki.
5. Załóż repozytorium, np. `C:\dev\apollon`, i uruchom w nim `git init`. Unikaj ścieżek ze spacjami.
6. Wyeksportuj ten dokument do Markdown i zapisz jako `docs/SPEC.md`. Szkic z sekcji Praca z Claude Code zapisz jako `CLAUDE.md`.
7. Zrób pierwszy commit: `git add . && git commit -m "Specyfikacja i CLAUDE.md"`

**Kroki dla Claude Code:**

1. Struktura katalogów, `meson.build`, `.clang-format`, `.gitignore`.
2. `docs/ROADMAP.md` z checklistą kroków M0–M10 (Claude odhacza w nim postęp).
3. Minimalne `apollond` i `apollonctl`, które wypisują wersję, plus jeden test.
4. yyjson jako subprojekt Meson (wrap), żeby nie zależeć od pakietu systemowego.

**Prompt:**

```
Przeczytaj docs/SPEC.md i CLAUDE.md. Realizujemy M0: szkielet projektu.
Zaplanuj strukturę katalogów, meson.build, .clang-format, .gitignore,
docs/ROADMAP.md z checklistą kroków M0–M10 ze specyfikacji, minimalne
programy apollond i apollonctl (wypisują wersję) oraz jeden test.
Nie pisz jeszcze kodu audio.
```

**Gotowe, gdy:** `meson setup build && meson test -C build` przechodzi bez ostrzeżeń, a `./build/daemon/apollond --version` działa.

**Sprawdź sam:** przeczytaj `meson.build` i `docs/ROADMAP.md`. Popraw roadmapę, jeśli Claude coś pominął lub dodał od siebie.

### M1 — Odtwarzanie z terminala

Cel: `apollond --play plik` gra jeden plik. Na razie bez IPC i kolejki.

**Kroki:**

1. Interfejs dekodera (`decoder.h`: otwarcie, odczyt ramek, przewijanie, format) i dekoder FLAC na libFLAC. Test dekodujący wygenerowany plik.
2. Dekoder MP3 na libmpg123 za tym samym interfejsem.
3. Ring buffer lock-free (jeden producent, jeden konsument) z testami, także wielowątkowym.
4. Wyjście audio na miniaudio (WASAPI) za interfejsem `output.h` oraz wyjście „null” do testów.
5. Wątek dekodujący: dekoder → ring buffer → wyjście. Pauza, wznowienie, przewijanie.
6. Otwieranie plików przez GLib (ścieżki UTF-8), sprawdzone na pliku z polskimi znakami w nazwie.

**Prompt (krok 1):**

```
Realizujemy M1, krok 1 z docs/ROADMAP.md: interfejs dekodera i dekoder FLAC.
Zaprojektuj API w daemon/decoder.h tak, żeby pasowało też do MP3 i FFmpeg.
Dodaj test, który dekoduje plik testowy i sprawdza liczbę próbek.
Pliki testowe generuj skryptem (ffmpeg -f lavfi), nie commituj dużych plików.
```

**Gotowe, gdy:** pliki FLAC i MP3 grają bez trzasków, pauza i przewijanie działają, testy przechodzą z ASan.

**Sprawdź sam:** posłuchaj FLAC 16 bit / 44,1 kHz i 24 bit / 96 kHz, przewiń kilka razy w trakcie. Odtwórz plik z polskimi znakami w ścieżce, np. `C:\Muzyka\Łąka\żółw.flac`. Jeśli słyszysz trzaski, sprawdź, czy występują też w innych odtwarzaczach. Jeśli tak, przyczyna leży w systemie (np. opóźnienia DPC, które pokaże LatencyMon), a nie w apollonie.

### M2 — Demon, IPC i kolejka

Cel: apollond działa w tle, a `apollonctl` nim steruje.

**Kroki:**

1. Protokół w `common/protocol.h` i opis w `docs/PROTOCOL.md`. Polecenia: play, pause, next, prev, seek, queue\_add, queue\_clear, status. Zdarzenia: state\_changed, track\_changed, position.
2. Serwer IPC w warstwie platformowej: na Windowsie named pipe `\\.\pipe\apollon-<nazwa użytkownika>`, osobne wątki na każdego klienta.
3. Kolejka i stan odtwarzania w kontrolerze.
4. `apollonctl` z poleceniami `play`, `pause`, `next`, `status` oraz `watch` (wypisuje zdarzenia na żywo).
5. Gapless: następny utwór otwierany i buforowany przed końcem bieżącego.
6. apollond budowany jako program bez okna konsoli; apollonctl jako zwykły program konsolowy.
7. Test integracyjny: uruchamia demona z wyjściem „null” i steruje nim przez apollonctl.

**Gotowe, gdy:** kolejka z całego albumu gra bez przerw, a zamknięcie apollonctl nie zatrzymuje muzyki.

**Sprawdź sam:** puść album z płynnymi przejściami (koncert, album koncepcyjny) i posłuchaj, czy między utworami nie ma przerwy.

### M3 — Biblioteka

Cel: apollond zna całą twoją kolekcję.

**Kroki:**

1. Schemat SQLite z migracjami (tabela `schema_version`).
2. Skaner w osobnym wątku: rekurencyjny przegląd katalogu muzyki, tagi i okładki przez libavformat.
3. Ponowny skan obejmuje tylko zmienione pliki (mtime) i usuwa zniknięte.
4. Miniatury okładek w dwóch rozmiarach w `%LOCALAPPDATA%\apollon\covers\`.
5. Indeks FTS5 i polecenia `apollonctl scan` oraz `apollonctl search`.
6. Historia odsłuchań: tabela `plays` zapisywana przez kontroler przy końcu, pominięciu albo zatrzymaniu utworu. Zbieranie rusza już teraz, żeby przy budowie widoku statystyk w M11 była historia z wielu miesięcy.

**Gotowe, gdy:** pierwszy skan obejmuje całą kolekcję, drugi trwa ułamek pierwszego, a wyszukiwanie zwraca wyniki natychmiast.

**Sprawdź sam:** albumy z wieloma wykonawcami, wydania dwupłytowe, polskie znaki w tagach, pliki bez okładki.

### M4 — GUI: okno, biblioteka, odtwarzanie

Cel: apollon (GTK4) przegląda bibliotekę i steruje demonem.

**Zanim zaczniesz:** zrób makiety głównego okna (mogę je przygotować w Design) i zapisz zrzuty w `docs/mockups/`. Claude Code czyta obrazy, więc makieta jest lepsza niż najdłuższy opis.

**Kroki:**

1. Szkielet AdwApplication, klient IPC w pętli GLib, automatyczne uruchomienie demona, gdy nie działa.
2. Arkusz `client-gtk/data/style.css` od pierwszego dnia: w C tylko klasy CSS, żeby motywy z M7 działały bez przeróbek.
3. Pasek boczny (Albumy, Wykonawcy, Utwory, Playlisty) i siatka albumów (GtkGridView) z miniaturami.
4. Widok albumu i lista utworów (GtkColumnView) z sortowaniem po kolumnach.
5. Dolny pasek odtwarzania: okładka, tytuł, przyciski, suwak pozycji, głośność.
6. Widok „Teraz odtwarzane” z dużą okładką.

**Prompt (krok 3):**

```
Realizujemy M4, krok 3. Makieta: @docs/mockups/main.png.
Zbuduj pasek boczny i siatkę albumów na GtkGridView, dane czytaj
z SQLite (tylko odczyt). Style wyłącznie w style.css.
Po zbudowaniu uruchom aplikację i wypisz, co mam sprawdzić w oknie.
```

**Gotowe, gdy:** przewijanie siatki całej kolekcji jest płynne, dwuklik na utworze od razu go odtwarza, a zamknięcie okna nie zatrzymuje muzyki.

**Sprawdź sam:** okno wąskie i szerokie, ciemny i jasny tryb systemu. Uruchom `GTK_DEBUG=interactive ./build/client-gtk/apollon`, żeby otworzyć inspektor GTK i podglądać CSS na żywo. Zrzut ekranu z tym, co ci się nie podoba, wklej do Claude Code skrótem Alt+V (tak wkleja się obrazy w Claude Code na Windowsie).

### M5 — Integracja z Windowsem i miniodtwarzacz

**Kroki:**

1. Globalne klawisze multimedialne: odtwórz/pauza, następny, poprzedni.
2. SMTC: apollon w windowsowej nakładce multimediów, z tytułem i okładką. API WinRT jest niewygodne z poziomu C, więc plan ma rozstrzygnąć: surowe COM w C albo jeden mały plik C++ schowany za interfejsem C.
3. Miniodtwarzacz jako tryb klienta: `apollon --mini`, małe okno z okładką i przyciskami.
4. Powiadomienie systemowe przy zmianie utworu (do wyłączenia w ustawieniach).

**Gotowe, gdy:** klawisze multimedialne działają przy zminimalizowanym apollonie i przy samym miniodtwarzaczu, a nakładka Windows pokazuje tytuł i okładkę.

### M6 — Playlisty, kolejka i wyszukiwanie

**Kroki:**

1. Playlisty w demonie: tabele w bazie (migracja 6), polecenia IPC do ich edycji, zdarzenie `playlists_changed`, `apollonctl playlist`.
2. Kolejka w demonie: wstawianie w dowolne miejsce, „odtwórz następne”, usuwanie i przestawianie pozycji oraz zapamiętanie kolejki po restarcie.
3. Playlisty w GUI, widok jak w Spotify: nagłówek z mozaiką okładek, lista utworów, zmiana kolejności przeciąganiem.
4. Menu kontekstowe utworu i albumu: dodaj do playlisty, odtwórz następne, dodaj do kolejki.
5. Panel kolejki z możliwością przestawiania.
6. Globalne wyszukiwanie ze skrótem klawiszowym i wynikami na żywo.
7. Import i eksport playlist M3U.

**Gotowe, gdy:** playlisty i kolejka przetrwają restart, a zmiana kolejności przeciąganiem od razu się zapisuje.

### M7 — Motywy i dopracowany wygląd

**Kroki:**

1. System motywów: pliki CSS w `%APPDATA%\apollon\themes\`, wybór w ustawieniach, przeładowanie bez restartu.
2. Kolor akcentu z okładki albumu (kolor dominujący, z kontrolą kontrastu tekstu).
3. Rozmyta okładka jako tło widoku „Teraz odtwarzane”.
4. Animacje przejść między widokami i efekty najechania.
5. Kilka wbudowanych motywów, np. ciemny, jasny i czarny OLED.
6. Okno ustawień libadwaita.

**Gotowe, gdy:** motyw zmienia się bez restartu, a tekst jest czytelny w każdym motywie i przy każdym kolorze akcentu.

**Sprawdź sam:** weź 10 albumów o skrajnych okładkach (prawie biała, prawie czarna, jaskrawa) i oceń akcent i kontrast.

### M8 — Teksty i ReplayGain

**Kroki:**

1. Parser plików .lrc i odczyt tagu LYRICS.
2. Widok tekstu przewijany w rytm utworu; kliknięcie linii przewija utwór w to miejsce.
3. ReplayGain z tagów, w trybie utworu i albumu.
4. Opcjonalnie: pobieranie brakujących tekstów z LRCLIB z zapisem w cache.
5. Tryby Losowo i Powtarzaj w demonie, CLI, nakładce Windows i GUI.

**Gotowe, gdy:** tekst synchronizowany trzyma tempo utworu także po przewinięciu.

### M9 — Serwer sieciowy (Subsonic)

**Kroki:**

1. Interfejs źródła wydzielony tak, by `local` było tylko jedną z implementacji.
2. Klient API OpenSubsonic: logowanie, przeglądanie, wyszukiwanie, strumień. Nowe zależności (libcurl; hasła w Menedżerze poświadczeń Windows) do zatwierdzenia.
3. Strumieniowanie FLAC z buforowaniem, dekodowane tak samo jak pliki lokalne.
4. Utwory z serwera na tych samych playlistach co lokalne.
5. Konfiguracja serwerów w ustawieniach.

**Gotowe, gdy:** utwór z serwera Navidrome gra bez przerw na stabilnym łączu i można go dodać do zwykłej playlisty.

### M10 — Instalator dla Windows

Cel: apollon instaluje się i działa na komputerze bez MSYS2.

**Kroki:**

1. Skrypt, który zbiera apollon.exe, apollond.exe i apollonctl.exe razem ze wszystkimi potrzebnymi DLL z MSYS2 (GTK, GLib, FFmpeg) oraz zasobami GTK (ikony, schematy).
2. Ikona aplikacji i informacje o wersji w plikach .exe.
3. Instalator (np. Inno Setup) ze skrótem w menu Start i deinstalatorem.
4. Opcjonalnie: wersja przenośna w ZIP i skojarzenie plików .flac i .mp3.

**Gotowe, gdy:** instalator działa na czystej maszynie wirtualnej z Windowsem, a apollon startuje i gra bez MSYS2 w PATH.

**Wskazówka:** pierwszą wersję skryptu z kroku 1 zrób już po M4. Brakujące DLL lepiej wykryć wcześnie.

### M11 — Statystyki i podsumowanie roku

Cel: widok statystyk w stylu Spotify Wrapped, liczony z tabeli `plays` z M3.

**Kroki:**

1. Moduł zapytań statystycznych z testami na wygenerowanej historii: łączny czas słuchania, top utwory, albumy i wykonawcy, w dowolnym okresie (tydzień, miesiąc, rok, cały czas).
2. Widok „Statystyki” w GUI: wybór okresu, liczniki, rankingi z okładkami, wykres czasu słuchania w kolejnych dniach.
3. Mapa nawyków: w które dni tygodnia i o których godzinach słuchasz najwięcej.
4. Odkrycia: utwory i wykonawcy słuchani po raz pierwszy w danym okresie, najdłuższa seria dni ze słuchaniem.
5. Podsumowanie roku: animowany ciąg kart w stylu Wrapped, z możliwością zapisania kart jako obrazów PNG.
6. Opcjonalnie: import historii ze Spotify (plik „Extended streaming history” z ustawień prywatności Spotify), dopasowanie do utworów z biblioteki po tytule i wykonawcy; wiersze bez dopasowania zostają z samymi tagami.

**Gotowe, gdy:** statystyki dla roku z tysiącami odsłuchań liczą się bez odczuwalnego czekania, a liczby zgadzają się z ręcznym zapytaniem SQL do tabeli `plays`.

**Sprawdź sam:** posłuchaj kilku utworów na różne sposoby (do końca, z pominięciem po 10 s, z pauzą w środku, z przewinięciem) i sprawdź, czy liczniki i czas słuchania są takie, jakich się spodziewasz.

### Później

Tryb bit-perfect (wyłączny WASAPI), wersja na Linuksa (implementacja posix warstwy platformowej: gniazdo Unix, MPRIS, PipeWire przez miniaudio), Spotify, YouTube Music, kolejne formaty. Każda z tych rzeczy dostanie własny kamień milowy, gdy przyjdzie na nią czas.

## Praca z Claude Code

Każdy krok z roadmapy przechodzi ten sam cykl: gałąź, plan, implementacja, dowód, sprawdzenie, przegląd, commit i czysty kontekst. Claude Code pisze kod i sam go testuje. Ty decydujesz, sprawdzasz efekt i akceptujesz zmiany.

### Cykl jednego kroku

1. **Gałąź.** `git switch -c m1-dekoder-flac`. Gdy coś pójdzie źle, `main` zostaje nietknięty.
2. **Plan.** Uruchom `claude --permission-mode plan` albo w trwającej sesji naciskaj Shift+Tab, aż pasek stanu pokaże „plan mode on”. Wklej prompt z roadmapy. Claude czyta pliki i proponuje plan, ale niczego nie zmienia.
3. **Rozmowa o planie.** Pytaj („dlaczego ring buffer, a nie mutex?”) i poprawiaj. Akceptuj dopiero plan, który rozumiesz. Poprawka w planie kosztuje zdanie, w kodzie godzinę.
4. **Implementacja.** Po akceptacji Claude pisze kod, buduje, uruchamia testy i sam naprawia błędy. Obserwuj pierwszą minutę: Esc zatrzymuje go w dowolnym momencie bez utraty pracy.
5. **Dowód.** Proś o komendę i wynik `meson test`, a nie o samo „testy przechodzą”.
6. **Sprawdzenie ręczne.** Zrób punkty „Sprawdź sam” z roadmapy: posłuchaj, klikaj, porównaj z makietą.
7. **Przegląd.** Uruchom `/code-review` albo napisz: „użyj subagenta, sprawdź diff względem docs/SPEC.md, pomiń styl”. Przejrzyj `git diff`, a o niejasne fragmenty pytaj: „wyjaśnij mi tę funkcję”.
8. **Commit.** Poproś Claude o commit z opisem albo zrób go sam. Sprawdź, czy krok jest odhaczony w `docs/ROADMAP.md`, i scal gałąź z `main`.
9. **Czysty kontekst.** `/clear` przed następnym krokiem. Stan między sesjami przenoszą pliki SPEC.md, ROADMAP.md i CLAUDE.md, a nie historia rozmowy.

### Gdy coś idzie źle

- **Claude zbacza z planu:** Esc i jedno zdanie korekty.
- **Ta sama poprawka nie działa drugi raz:** `/clear` i nowy prompt, który zawiera to, czego się dowiedziałeś. Trzecia poprawka w tej samej rozmowie rzadko pomaga.
- **Śmiała próba nie wyszła:** `/rewind` (albo dwa razy Esc przy pustym polu) cofa kod i rozmowę do wcześniejszego promptu. Działa obok gita, nie zamiast niego.
- **Błąd w działaniu:** podaj komendę, która go wywołuje, pełny komunikat i objaw („trzeszczy po przewinięciu”). Poproś o test, który odtwarza błąd, zanim Claude go naprawi.
- **Wygląd GUI:** Claude nie widzi okna. Wklej zrzut ekranu skrótem Alt+V i opisz, co poprawić, albo wskaż makietę przez `@docs/mockups/plik.png`.
- **Krok na kilka dni:** `/rename m4-gui` w sesji, potem `claude --resume m4-gui`. `claude --continue` wraca do ostatniej sesji.

### Zasady

- Jeden krok to jedna sesja i przynajmniej jeden commit.
- Nie musisz pisać kodu, ale czytaj plany i przeglądaj diffy. W C błędy pamięci potrafią wyjść dopiero po tygodniach.
- Co poprawiałeś dwa razy, dopisz do `CLAUDE.md`.
- `CLAUDE.md` ma być krótki: komendy, zasady i pułapki, których nie widać w kodzie. Dokumentacja Claude Code zaleca mniej niż 200 linii.

**Szkic `CLAUDE.md`:**

```markdown
# apollon — odtwarzacz muzyczny

Demon apollond (C17) + klienci: apollon (GTK4 + libadwaita) i apollonctl (CLI).
Platforma: Windows (MSYS2 CLANG64), Linux później.
Specyfikacja: docs/SPEC.md. Plan: docs/ROADMAP.md — pracuj tylko nad
bieżącym krokiem i odhacz go po skończeniu.

## Komendy (Git Bash, C:\msys64\clang64\bin w PATH)
- Konfiguracja: meson setup build -Db_sanitize=address,undefined
- Build: meson compile -C build
- Testy: meson test -C build --print-errorlogs
- Jeden test: meson test -C build <nazwa>
- Formatowanie: clang-format -i <pliki>

## Struktura
- daemon/ — apollond (bez okna konsoli), nie linkuje GTK
- client-gtk/ — apollon; style tylko w client-gtk/data/style.css
- client-cli/ — apollonctl
- common/ — protokół IPC, wspólne typy
- platform/win32/, platform/posix/ — jedyne miejsce na kod zależny od systemu
- tests/ — testy; pliki audio generuj skryptem, nie commituj

## Zasady
- C17, zero ostrzeżeń: -Wall -Wextra -Wpedantic -Werror
- Żadnych #ifdef _WIN32 poza platform/.
- Ścieżki zawsze w UTF-8. Pliki otwieraj przez GLib (g_fopen, GFile),
  nigdy przez fopen — polskie znaki w nazwach muszą działać.
- Wątek audio (callback miniaudio): zero malloc, zero locków, zero I/O.
  Dane tylko przez lock-free ring buffer i atomiki.
- GUI: żadnych kolorów, rozmiarów czcionek ani odstępów w kodzie C,
  tylko klasy CSS — inaczej motywy przestaną działać.
- Każde *_new() ma *_free(). ASan bez wycieków.
- Funkcje zwracają int: 0 = OK, < 0 = kod błędu. Bez abort() poza asercjami.
- Nazwy: snake_case z prefiksem modułu (queue_push, scanner_run).
- Testy używają wyjścia audio "null", nie prawdziwej karty dźwiękowej.
- Nowe zależności tylko po zapytaniu.

## Koniec zadania
- Pokaż komendę i wynik meson test.
- Wypisz, co trzeba sprawdzić ręcznie (słuchem albo w oknie GUI).
```

## Otwarte decyzje

Ustalone: nazwa, licencja MIT i start demona razem z GUI. Platforma: najpierw Windows, Linux później, rozwój natywnie na Windowsie. Makiety przed M4.

- [x] Nazwa projektu: apollon (demon apollond, CLI apollonctl)
- [x] Potwierdzenie GUI: GTK4 + libadwaita z motywami
- [x] Makiety głównego okna i miniodtwarzacza, przed M4
- [x] Licencja: MIT
- [x] Demon startuje razem z GUI
