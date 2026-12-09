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
- platform/win32/, platform/posix/ — jedyne miejsce na kod zależny od systemu;
  nagłówki wspólne w platform/*.h, dołączane jako "platform/<nazwa>.h"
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
- Wygląd GUI: docs/DESIGN.md (rozstrzyga) + docs/mockups/*.png.

## Pułapki (nie widać ich w kodzie)
- Stan projektu, API modułów i znane ograniczenia: docs/M3 cycle.md (M3:
  baza, skaner, okładki, wyszukiwanie, historia), docs/M2 cycle.md (M2)
  i docs/M0 cycle.md (M0–M1: dekodery, ring buffer, wyjście).
- Baza biblioteki: docs/DATABASE.md to kontrakt z GUI (czyta SQLite samo,
  tylko do odczytu). Zmiana schematu = nowa migracja w daemon/db.c + dokument
  + tests/test_db.c; wydanych migracji nie zmieniaj. Pisze wyłącznie apollond.
  Testy kierują bazę zmienną APOLLON_DB (add_test_setup) albo --db.
- Tagi (daemon/tags.c) czyta libavformat przez własny AVIOContext na FILE*
  z g_fopen — nigdy nie dawaj FFmpeg ścieżki do otwarcia. Pierwsze
  tags_read() wycisza dziennik FFmpeg w całym procesie (AV_LOG_QUIET).
  Metadane plików testowych są w tests/tags/*.ffmeta (UTF-8), nie na wierszu
  poleceń ffmpeg; okładkę testową wkładaj z pliku PNG, nie z lavfi (inaczej
  FLAC traci długość). avformat_find_stream_info idzie tylko, gdy nagłówek
  nie daje długości (MP3 bez Xing) — test tags to sprawdza.
- Okładki (daemon/covers.c): miniatury 256/512/1024 w <katalog bazy>/covers,
  więc baza testowa ma własny katalog miniatur. Dekoduje i skaluje FFmpeg
  (libavcodec + libswscale). albums.cover_id ustawiają wyłącznie triggery
  migracji 2 (pierwszy utwór z okładką), nie db_track_put. Przezroczysty PNG
  testowy: format=rgba w samym grafie lavfi (z -vf alfa wychodzi 255).
  g_file_set_contents zawiodło w testach w %TEMP% — w testach zapis przez g_fopen.
- Wyszukiwanie: common/search.c (tylko odczyt, dla apollonctl i GUI).
  search_fold() składa znaki i dla indeksu (db_track_put wypełnia
  tracks.search_*), i dla zapytań — zmiana jej reguł to nowa migracja
  przeliczająca search_* (funkcja SQL apollon_fold na połączeniach RW).
  SEARCH_SCHEMA_VERSION musi równać się DB_SCHEMA_VERSION (_Static_assert).
  Kolumny FTS nazywają się jak kolumny tracks (external content: 'rebuild'
  czyta z tracks). apollonctl search czyta bazę sam (--db, domyślnie jak
  demon: APOLLON_DB). FTS5 zrzuca dane przy każdym SAVEPOINT (db_track_put),
  co kosztuje ok. 0,4 ms na zapisany utwór.
- Historia (daemon/history.c, tabela plays): kontroler zgłasza koniec każdego
  odtworzenia callbackiem played (controller_play, powód z end_reason w
  controller.c); history_record tylko kolejkuje, zapis robi wątek historii
  z własnym połączeniem RW. Krótsze niż 1 s nie trafiają do bazy, więc pliki
  testowe historii muszą trwać > 1 s (gapless_b ma 752 ms). Kolejność w main:
  controller_free (oddaje ostatni wpis) przed history_free.
- Skaner (daemon/scanner.c) ma własny wątek i własne połączenie RW; polecenia
  library_* idą przez daemon/library.c, nie przez kontroler. W procesie jest
  kilka połączeń RW, więc każdy zapis w db.c to BEGIN IMMEDIATE (test db
  „dwaj pisarze”). Zniknięte pliki usuwa tylko pełny przegląd folderu.
  Kolejność blokad: komentarz na początku library.c — callbacki skanera nie
  mogą brać blokad biblioteki. Skan wstrzymuje regułę 4 i odkłada regułę 3
  (lifecycle_busy_changed). Zdarzenia skanu niosą scan_id i mogą wyprzedzić
  odpowiedź na library_scan.
- Protokół IPC: docs/PROTOCOL.md. Jego przykłady są wklejone dosłownie do
  tests/test_protocol.c — zmieniasz jedno, zmień drugie.
- apollond bez argumentów to demon na \\.\pipe\apollon-<użytkownik>; kod
  wyjścia 3 = już działa. Testy uruchamiają go z --ipc-name <losowa nazwa>
  (i --idle-timeout), nigdy pod nazwą domyślną.
- apollond to program bez okna konsoli (win_subsystem windows): printf
  dociera tylko do przekierowanego stdout/stderr (testy, potok) albo z
  --console. Komunikaty demona idą przez logfile_write() do
  %LOCALAPPDATA%\apollon\logs; testy przekierowują je zmienną APOLLON_LOG_DIR
  (add_test_setup w tests/meson.build). logfile_write robi I/O i blokuje —
  nigdy z wątku audio.
- Handler poleceń w ipc_server jest wołany równolegle z wątków wszystkich
  klientów; ipc_server_broadcast() nie blokuje (kolejka wysyłki na sesję).
- Stan odtwarzania (kolejka, player, głośność) należy do wątku kontrolera
  i nie ma blokady: z innych wątków tylko przez controller_command().
  Callbacki kontrolera (emit, playback) nie mogą wołać controller_*().
- Gapless: player trzyma następny utwór (player_set_next) i gra go w tym samym
  buforze i wyjściu. Tylko przy tej samej częstotliwości i liczbie kanałów;
  utwory krótsze niż bufor (0,5 s) mogą nie złapać się bez przerwy, bo kontroler
  ustawia następny dopiero po przejściu. Testy w tests/test_gapless.c porównują
  próbki z wyjścia (player_set_tap) ze wzorcem.
- Test integracyjny (tests/test_integration.c) sprawdza kolejność zdarzeń
  protokołu z prawdziwego demona — zmiana tego, co i kiedy rozgłasza
  kontroler, wymaga poprawki także tam. Daje apollonctl nieistniejące
  --apollond, żeby nigdy nie uruchomił demona na prawdziwej karcie.
- Testy wołają apollonctl z --ipc-name i --apollond <ścieżka> (programy leżą
  w różnych katalogach build). Demon uruchomiony przez apollonctl jest
  odłączony od konsoli i nie ma --output null: w testach startuje go tylko
  add/watch, które nie grają. Bez klienta persistent demon kończy się po stop
  (reguła 3), więc testy sterujące trzymają połączenie persistent.
- Demon w testach dostaje --output null; głośność mnoży próbki w wątku audio
  (daemon/gain.c), więc tam też zero malloc, locków i I/O.
- Każdy main() zaczyna od platform_console_init() i platform_args_utf8();
  argv i argc z main() nie nadają się do użytku (strona kodowa, inny podział).
- output_open() i output_close() muszą iść z tego samego wątku (COM).
- Pliki testowe generuje ffmpeg przy budowaniu (build/tests); bez ffmpeg
  testy są SKIP, nie FAIL. Testy grające dźwięk mają is_parallel: false.
- Windows nie ma LeakSanitizera: wycieki sprawdza się czytaniem kodu.
- Wersja posix warstwy platform/ nie była jeszcze kompilowana.
- Zależności yyjson i miniaudio to wrapy Mesona (statycznie), nie pacman.
- Gałąź na każdy krok (m2-protokol-ipc itd.), commity po polsku: "M2.1: ...".

## Koniec zadania
- Pokaż komendę i wynik meson test.
- Wypisz, co trzeba sprawdzić ręcznie (słuchem albo w oknie GUI).
