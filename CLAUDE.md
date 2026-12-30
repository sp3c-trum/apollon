# apollon — odtwarzacz muzyczny

Demon apollond (C17) + klienci: apollon (GTK4 + libadwaita) i apollonctl (CLI).
Platforma: Windows (MSYS2 CLANG64), Linux później.
Specyfikacja: docs/SPEC.md. Plan: docs/ROADMAP.md — pracuj tylko nad
bieżącym krokiem i odhacz go po skończeniu.

## Komendy (Git Bash, C:\msys64\clang64\bin w PATH)
- Konfiguracja: meson setup build -Db_sanitize=address,undefined
- Build: meson compile -C build
- Testy: meson test -C build --print-errorlogs
- Pomiary czasu: meson test -C build --suite perf (domyślny przebieg je pomija)
- Build do używania i oceny płynności GUI (ASan jest 2–4× wolniejszy):
  meson setup build-rel --buildtype=release -Db_ndebug=if-release, potem
  ./build-rel/client-gtk/apollon.exe
- Płynność: meson test -C build-rel --suite perf gui-frames-perf albo
  ./build-rel/tests/test_gui_frames.exe [--only albums|artists|tracks|wheel|play|trans|now|lyrics|stats];
  w działającym GUI APOLLON_FRAME_STATS=1 (statystyki klatek co 5 s w dzienniku)
- Paczka wydania (docs/RELEASE.md): build-dist (release, b_ndebug=true), potem
  python tools/make_dist.py --acoustid-keys <keys.ini> i
  powershell -ExecutionPolicy Bypass -File tools/check_dist.ps1 (zrzut dist/check_dist.png obejrzyj)
- Instalator i wersja przenośna (docs/RELEASE.md): python tools/make_installer.py --acoustid-keys <keys.ini>
  (paczka + testy + ZIP + ISCC); ZIP sprawdza tools/check_portable.ps1; próba: --package-only --test-variant, potem
  powershell -ExecutionPolicy Bypass -File tools/test_installer.ps1
- Jeden test: meson test -C build <nazwa>
- Formatowanie: clang-format -i <pliki>
- GUI z katalogu build: ASAN_OPTIONS=malloc_context_size=0 ./build/client-gtk/apollon.exe
  (bez tej opcji start trwa minuty: ASan na Windowsie wolno rozwija stos przy
  każdym malloc, a libadwaita parsuje duży arkusz CSS). Zmienne GTK niepotrzebne.
- Sam miniodtwarzacz: te same komendy GUI z --mini (przy działającym apollon
  przekazuje prośbę pierwszej kopii)
- Po zmianie napisów w GUI: meson compile -C build apollon-update-po
- Nakładka multimediów bez demona (próba ręczna, nie meson test):
  ./build-rel/tools/smtc_smoke.exe [okładka.jpg] [--seconds N] — utwór „Test”
  w nakładce (Win+A albo klawisz głośności), każdy przycisk i klawisz
  multimedialny wypisany w konsoli
- Powiadomienie bez GUI (próba ręczna): ./build-rel/tools/toast_smoke.exe
  [okładka.jpg] [--seconds N] — dwa toasty z tym samym tagiem (zostaje jeden
  wpis), kliknięcie wypisuje „kliknięto”. Historia toastów apollona w
  PowerShellu: ToastNotificationManager.History.GetHistory('io.github.sp3c_trum.Apollon')
- Pasek zadań bez demona (próba ręczna): ./build-rel/tools/taskbar_smoke.exe [--seconds N]
  — okno z przyciskami i postępem, własna lista skoków („…Smoke”), usuwana na końcu
- Statystyki w terminalu: apollonctl [--db <baza>] stats [week|month|year|all].
  Wymyślona historia do podglądu: build-rel/tests/gen_library.exe <baza> 300, potem
  build-rel/tests/gen_plays.exe <baza> [--years N] [--plays N] [--seed N] [--replace]
  (odmawia bazie, która nie jest z gen_library)
- Sprzątanie rejestracji powiadomień (ręcznie, po buildzie; po instalacji robi to deinstalator):
  reg delete "HKCU\Software\Classes\AppUserModelId\io.github.sp3c_trum.Apollon" /f
  reg delete "HKCU\Software\Microsoft\Windows\CurrentVersion\Notifications\Settings\io.github.sp3c_trum.Apollon" /f
- Ikona po zmianie data/icons/apollon.svg: python tools/make_icon.py
  (rsvg-convert z clang64 w PATH; .ico jest w repozytorium)

## Struktura
- daemon/ — apollond (bez okna konsoli), nie linkuje GTK
- client-gtk/ — apollon; style tylko w client-gtk/data/style.css, zasoby
  (.ui, CSS) w GResource; teksty bez GTK w ui_text.c (test ui-text)
- po/ — tłumaczenia GUI i apollonctl (źródła po polsku, pl.po i en.po)
- client-cli/ — apollonctl
- common/ — protokół IPC, wspólne typy, klient IPC (ipc_client*)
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
  tylko klasy CSS — inaczej motywy przestaną działać. Jedyny wyjątek: biel i czerń ikon
  przycisków paska zadań (platform/win32/taskbar.c), bo rysuje je system na swoim tle.
- Każde *_new() ma *_free(). ASan bez wycieków.
- Funkcje zwracają int: 0 = OK, < 0 = kod błędu. Bez abort() poza asercjami.
- Nazwy: snake_case z prefiksem modułu (queue_push, scanner_run).
- Testy używają wyjścia audio "null", nie prawdziwej karty dźwiękowej.
- Nowe zależności tylko po zapytaniu.
- Wygląd GUI: docs/DESIGN.md (rozstrzyga) + docs/mockups/*.png.
- README i dokumenty w docs/ mają dwie wersje: X.md (angielska) i X.pl.md (polska).
  Zmieniasz jedną, zmień drugą w tym samym commicie. Wyjątek: CHANGELOG.md to jeden plik
  po polsku ze streszczeniem po angielsku.

## Pułapki (nie widać ich w kodzie)
- Stan projektu, API modułów i znane ograniczenia: docs/M6 cycle.md (M6:
  playlisty, kolejka, menu, wyszukiwanie, M3U), docs/M5 cycle.md (M5:
  SMTC, miniodtwarzacz, powiadomienia), docs/M4 cycle.md (M4: GUI), docs/M3 cycle.md (M3:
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
- Opus (daemon/decoder_opus.c, FFmpeg): st->duration z Ogg zawiera pre-skip, więc długość =
  duration − initial_padding (tak samo w tags.c); pkt_timebase dekodera musi być ustawione,
  bo z pts liczymy pozycję po przewinięciu. Zysk z nagłówka (output gain) stosuje libavcodec,
  R128_*_GAIN to tagi (tags_parse_r128, +5 dB). Pliki dla libavformat otwiera media_file.c.
  Tagów w Ogg nie zapisujemy: tagwriter kieruje je do biblioteki (tagwrite_supports). Nowy format = backend
  w decoder.c; skaner i obserwator pytają decoder_supports.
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
- PRAGMA integrity_check w testach tylko na świeżym połączeniu: SQLite 3.55 nie odświeża
  przy niej struktury FTS5 i po zapisie z innego połączenia zgłasza uszkodzenie
  poprawnej bazy (MATCH odświeża, więc wyszukiwanie jest bezpieczne).
- Album bez wykonawcy albumu: db_track_put patrzy na jeden utwór, więc składankę łączy dopiero
  db_albums_regroup po skanie (daemon/album_group.c, DATABASE.md §2). Zmiana reguły = podnieś
  ALBUM_GROUP_VERSION (demon przeliczy raz przy starcie) i test album-group. „Różni wykonawcy”
  dopisują czytelnicy (library_query, home_query, stats) — w bazie jest artist_id NULL.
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
  odpowiedź na library_scan. library_scan_cancel przerywa skan bez fazy
  końcowej (usuwanie zniknięć jest sprawdzane co partię).
- queue_replace (GUI: „Odtwórz album”) to jedno polecenie kontrolera:
  zatrzymanie, nowa kolejka, start od play_index; przy błędzie kolejka
  zostaje nietknięta (uri sprawdzane przed queue_clear).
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
  utwory krótsze niż bufor (przy 44,1 kHz 0,74 s: ringbuf zaokrągla do potęgi
  dwójki) mogą nie złapać się bez przerwy, bo kontroler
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
- Testy z progami czasu idą do suite „perf” (osobny test z argumentem --perf,
  is_parallel: false); domyślne ustawienie add_test_setup ma
  exclude_suites: ['perf'], więc zwykłe `meson test` jest deterministyczne.
  Równolegle ze skanerem czasy skakały 2× (fałszywe FAIL). Baza wydajności
  library-query ma 50 000 odsłuchań — bez nich nie widać kosztu wykonawców.
- Windows nie ma LeakSanitizera: wycieki sprawdza się czytaniem kodu.
- Wersja posix warstwy platform/ nie była jeszcze kompilowana.
- Zależności yyjson i miniaudio to wrapy Mesona (statycznie), nie pacman.
- Pakiety MSYS2 poza toolchainem: taglib (M12.7, tylko demon), gettext-tools (msgfmt/xgettext z clang64 —
  te z /usr/bin nie są w PATH builda), a dla GTK w czasie działania
  adwaita-icon-theme, hicolor-icon-theme, librsvg, gdk-pixbuf2. Z
  C:\msys64\clang64\bin w PATH GTK sam znajduje ikony, schematy GSettings
  i loadery (względem swoich DLL) — uruchamianie z build nie wymaga zmiennych.
- Klient IPC: common/ipc_client.h (blokujący; apollonctl) i
  common/ipc_client_async.h (GUI: wątek połączenia czyta, wątek piszący na
  połączenie ma kolejkę wysyłki; wszystko do wątku GTK przez kolejkę inbox +
  g_main_context_invoke). Wątek GTK nigdy nie czeka na pipe. Wątek połączenia
  ma własny thread-default GMainContext — bez niego g_main_context_invoke
  mógłby wykonać callback w nim samym. Z innych wątków do GTK: g_idle_add,
  nie g_main_context_invoke (g_application_run nie trzyma kontekstu między
  iteracjami). ipc_async ponawia z wycofaniem (0…5 s) i uruchamia demona; po
  3 nieudanych startach z rzędu (padł przed hello albo w < 10 s) stan FAILED
  do ipc_async_retry(). platform_spawn_detached oddaje uchwyt procesu, więc
  padnięcie demona przed nasłuchem widać od razu (kod wyjścia w opisie).
- CSS GUI: GTK 4.18 z MSYS2 obsługuje zmienne var(--…) i color-mix()
  (sprawdza test gtk-css). Paleta z DESIGN.md §2 to zmienne w :root w
  style.css (--window-bg, --accent, …), nie @define-color; dynamiczny akcent
  (M7) nadpisuje --accent/--glow-2 dostawcą w theme.c. style.css
  kieruje też zmienne libadwaita (--window-bg-color itd.) na paletę. Arkusz
  ładuje AdwApplication sama: zasób /io/github/sp3c_trum/Apollon/style.css
  (identyfikator aplikacji io.github.sp3c_trum.Apollon).
- Motywy (M7.1, docs/THEMES.md): literały kolorów TYLKO w bloku
  `/* tokeny: początek … koniec */` style.css — audyt w teście gtk-css (numer
  linii), a tabela dark_values tam musi znać każdy token (nowy token = wpis
  w tabeli, ciemny.css i DESIGN §2). Jedna rola = jeden token, nawet przy tej
  samej wartości. ApollonThemeManager (theme_manager.c, jeden w app.c, przed
  pierwszym oknem) wymienia dostawcę EKRANU (GUI_THEME_PRIORITY_THEME = +1;
  okładka +2) — style.css < motyw < okładka; ustawia color-scheme Adwaity
  (zastąpił stałe FORCE_DARK), odtwarza próbki teł (gui_theme_backgrounds_reset:
  niezakorzeniona etykieta nie dostaje unieważnienia) i woła
  apollon_cover_theme_refit (paleta z pamięci, bez analizy). Zmienna CSS
  przyjmuje każdą treść, więc „parsing-error” nie widzi złej wartości tokenu
  (np. brak średnika) — check_tokens parsuje próbnie wartości znanych tokenów.
  Tokeny liczbowe mają w nazwie „opacity” (opacity: var(...) działa).
  Adwaita 1.7 ma tło toastu na stałe (#505053) — stąd --toast-bg i reguła
  toast. --border-color Adwaity zostaje (liczona z currentColor). Przełączenie
  w build-rel: apply() 2–34 ms + klatka 150–350 ms (gui-frames --only theme).
  Test themes: zapis atomowy (tmp + g_rename) = jedno przeładowanie; GFileMonitor
  katalogu, 300 ms ciszy.
- Wbudowane motywy (M7.5): ciemny/jasny/oled.css w GResource zawierają WYŁĄCZNIE
  jeden blok `:root{}` ze wszystkimi tokenami (test gtk-css check_builtin_theme).
  Automatyczny (`auto`, bez pliku): color-scheme DEFAULT, libadwaita 1.7 sama czyta
  tryb Windows (AdwSettingsImplWin32) → notify::dark → set_system_dark ładuje
  ciemny/jasny; get_active = załadowany, get_selected = "auto" (to idzie do gui.ini).
  Test theme-contrast czyta wartości z plików (theme_file_token_color: #hex, rgb(),
  var(); color-mix nie) uzupełnione style.css; tokeny z alfą składa na window_bg.
  Zmiana wartości motywu = sprawdź jego tabelę (stderr testu, od najmniejszego zapasu).
- Szablon dla użytkowników: themes/_template.css (komentarze po angielsku). Nowy token albo zmiana
  wartości Ciemnego = popraw też szablon z opisem (test gtk-css porównuje go z ciemny.css).
- Arkusze zrzutów motywów (ręcznie, nie meson test; zwykle wystarczy jeden motyw):
  ./build-rel/tests/theme_shots.exe
  <katalog> [ciemny jasny oled] — PrintWindow (platform_native_capture) daje OSTATNI
  obraz DWM, więc zasłonięte okno = stary zrzut: narzędzie robi okno topmost (nie
  zasłaniaj go w trakcie). Popover to osobny HWND (zrzucany osobno, przycięty do węzła
  contents — margines cienia z GL wychodzi czarny). Bez GtkApplication ikony
  apollon-*-symbolic wymagają gtk_icon_theme_add_resource_path.
- Zrzuty w README (docs/img po polsku, docs/img/en z LANGUAGE=en): theme_shots.exe --demo <katalog> ciemny jasny — wymyślona biblioteka
  z tests/demo_library.c (nigdy biblioteka użytkownika); po większej zmianie wyglądu zrób je od nowa.
  Każdy motyw osobnym uruchomieniem: przy dwóch naraz „Tekst utworu” w drugim zostaje na „Wczytuję tekst…”.
- Jedna kopia GUI: GApplication robi to przez D-Bus, którego na Windowsie
  nie ma, więc platform/single_instance.h (pipe apollon-gui-<użytkownik>) +
  G_APPLICATION_NON_UNIQUE. Druga kopia wysyła linię z prośbą i wychodzi z kodem 0
  w handle_local_options. Testy/ręcznie: --instance-name, --ipc-name, --apollond.
- Fonty: aplikacja nie ładuje ani nie instaluje fontów. Inter jest oczekiwany
  jako font systemowy (instaluje go instalator M10: plik w
  %LOCALAPPDATA%\Microsoft\Windows\Fonts + wpis HKCU), zapas w style.css:
  „Segoe UI Variable Text” (tak nazywa ją DirectWrite), potem Segoe UI.
  Pułapki: Pango na Windowsie (DirectWrite) NIE widzi fontów z
  AddFontResourceExW(FR_PRIVATE), a pango_font_map_add_font_file kosztuje
  ~2 s na plik (każde dodanie przebudowuje całą kolekcję fontów systemu) —
  nie dodawaj fontów w czasie działania. Świeżo zainstalowany font nowy
  proces widzi dopiero po chwili (usługa pamięci fontów). Cyfry Inter
  i Segoe UI Variable są proporcjonalne: liczby, które się zmieniają, mają
  font-feature-settings: "tnum". Pliki Inter 4.1: third_party/inter (sumy
  SHA-256 w README, .gitattributes -text — bez CRLF z autocrlf).
- gettext: msgid po polsku, po/pl.po daje 3 formy liczebników (bez katalogu
  ngettext ma 2). W msgid tylko %d itp. — xgettext nie rozwija makr
  (G_GINT64_FORMAT). „z %s pliku/plików” nie idzie przez ngettext (1 →
  pliku, każda inna liczba → plików). Katalog .mo względem .exe:
  ../share/locale albo ../po
  (build/po/pl/LC_MESSAGES). Ścieżka przez wbindtextdomain
  (platform/locale.h), bo może mieć polskie znaki. Język wybiera common/language.c.
- Język (M12.8): LANGUAGE dostaje DOKŁADNIE jeden język (pl albo en) — lista „en:pl” dawałaby
  polskie napisy libadwaita w angielskim oknie, bo libadwaita nie ma katalogu en. LC_ALL=C (także
  C.UTF-8) wyłącza tłumaczenia, więc language_init go nadpisuje; pierwotne wartości oddaje
  language_restore_env (nowa kopia przy restarcie). GUI: gui.ini `[appearance] language`, przed
  gtk_init; apollonctl: LANGUAGE, LC_ALL, LC_MESSAGES, LANG, system, bez gui.ini. Domyślny
  add_test_setup ma LANGUAGE=pl; program testu uruchomiony ręcznie bierze język systemu.
- Nowy napis: `_("polski tekst")` (liczebniki: ngettext; tabele: N_ + _() przy pokazaniu; ten sam
  polski tekst o dwóch znaczeniach: C_("kontekst", …)), nowy plik z napisami dopisz do
  po/POTFILES.in, potem apollon-update-po i tłumaczenie w pl.po (= msgid) i en.po. Pilnuje test
  po-check (tests/check_po.py). Zmiana starego polskiego tekstu: python tests/check_po.py . --write-pl;
  zmiana formatów liczb i dat: test_strings --write tests/strings/{pl,en}_formats.txt
  z LANGUAGE=pl|en i przejrzany diff. Separatory i kolejność dat są w katalogu
  (C_("separator tysięcy")…), nie w C. apollonctl drukuje printf z CRT, które nie zna %2$s:
  w jego napisach zachowaj kolejność argumentów.
- Nowy język: po/<kod>.po, po/LINGUAS (i touch meson.build — meson sam tego nie zauważa), wiersz
  w tablicy LANGUAGES w common/language.c, platform_numeric_locale (lista w ustawieniach bierze się z tablicy).
- Napisy GTK i libadwaita: GTK bierze katalog względem swojej DLL, libadwaita ma na sztywno
  /clang64/share/locale — platform_bind_library_catalogs (po starcie GTK) kieruje ją tam, gdzie
  GTK. W katalogach bywają twarde spacje („O\u00a0programie”) — uwaga przy porównaniach w testach.
- Błędy demona: użytkownik widzi tylko common/error_text.c (polecenie + kod, przy settings_set także
  klucz); `message` idzie do dziennika. Nowe polecenie albo kod = wpis w tabeli, gdy ogólny tekst
  nie wystarcza. Klient IPC wpisuje polecenie w protocol_response.request.
- client_handover: przez 15 s odejście ostatniego klienta persistent nie kończy demona
  (daemon/lifecycle.c). Restart GUI: apollon_app_restart → main() uruchamia nową kopię dopiero po
  zwolnieniu nazwy pojedynczej kopii. platform/locale.h ma nazwę jak <locale.h> systemu, stąd
  implicit_include_directories: false w platform/meson.build.
- Akcent i glow_2 z okładki zmienia wyłącznie client-gtk/theme.c (gui_theme_set_dynamic:
  jeden dostawca z `* { --accent; --on-accent; --glow-2; --glow-prev-* }`,
  przeładowany tylko przy innej treści). NIE jest dostawcą ekranu: przeładowanie
  dostawcy ekranu (nawet bez zmiany wartości) przelicza style WSZYSTKICH węzłów —
  150–700 ms na klatkę w release przy siatce/tabeli; dostawca przez klasę okna
  nadal 11–370 ms. Dlatego gui_theme_attach(widget, on) przypina go
  przestarzałym gtk_style_context_add_provider (G_GNUC_BEGIN_IGNORE_DEPRECATIONS)
  tylko do małych poddrzew: poświata, pasek, now_view, mini, grający wiersz
  (track_row.c) i grająca karta (album_card/artist_card) — layout przy zmianie
  płyty 0–3 ms. Dostawca widżetu dopasowuje tylko jego własny węzeł (stąd `*`,
  nie :root), a var() rozwiązuje się w węźle, gdzie zmienną zdefiniowano —
  pochodne (--accent-tint, --accent-bg-color itd.) muszą być zdefiniowane
  na nowo w przypiętym węźle: blok `:root, .dynamic-accent` w style.css
  (attach dodaje klasę). Panel boczny i fokus celowo zostają w akcencie motywu.
  Domyślne to *-default w style.css. Istniejące widżety dostają nowy styl
  dopiero w następnej klatce — test gtk-css czeka na nią w prawdziwym oknie
  i sprawdza, że etykieta poza poddrzewem zostaje #F5A524. Przejścia 600 ms
  akcentu (suwak postępu, duży Odtwórz, .label-caps.accent) są stałe w regułach
  `.dynamic-accent …` — klasa przełączana na czas przenikania dawała samotną
  klatkę przy zdejmowaniu; same przejścia to ok. +2–3 ms layoutu p95 przez
  600 ms. Przejście CSS rusza dopiero przy zmapowanym oknie (zegar klatek).
  Kontrast akcentu liczy też accent_tint (cover_colors_tint, COVER_COLORS_TINT
  = 10 % jak color-mix w style.css — zmieniasz jedno, zmień drugie). Poświata (client-gtk/glow.c) to radial-gradient w CSS,
  bez filtra blur w każdej klatce.
- Kolory z okładki (M7.2–3): client-gtk/cover_colors.c (bez GTK, test
  cover-colors: paleta OKLab/k-means, kontrast, rozmycie 48 px, LRU) i
  ApollonCoverTheme (cover_theme.c, jeden w app.c, działa też przy samym
  --mini): uri → track_detail (hash) → cover_cache 256 → piksele pobrane
  w wątku GTK (GdkTextureDownloader R8G8B8A8) → GTask → "changed"
  (colors_changed). Tła motywu do kontrastu czyta gui_theme_backgrounds()
  z niewidocznych etykiet .theme-probe-* (niezakorzeniony widżet jest sam
  korzeniem, więc :root go obejmuje) — nie wpisuj teł w C. Przenikanie poświaty
  (apollon_glow_crossfade) tylko przy innych kolorach: warstwa gasnąca dostaje
  klasę .previous i bierze --glow-prev-*. set_track(NULL) (pauza/stop) niczego
  nie zmienia. Tło „Teraz odtwarzane”: ApollonBackdrop (backdrop.c, pierwsze
  dziecko now_view) rysuje teksturę 48 px append_scaled_texture LINEAR + scrim,
  przenikanie samym queue_draw. Okładki testowe library_gen to koło barw
  (wcześniej prawie czarne — akcent by się nie zmieniał w pomiarach).
- Okno GUI: układ i punkty przełamania (AdwBreakpoint 900/640 px) w
  client-gtk/data/window.ui. Stan okna w gui.ini w %APPDATA%\apollon
  (paths_config_dir: platform_roaming_config_dir, bo g_get_user_config_dir
  na Windowsie to %LOCALAPPDATA%; testy: APOLLON_CONFIG_DIR). Położenia
  GTK 4 nie ustawia — platform/window.h przez HWND; ustawiać przy "map"
  (przy realize GDK nadpisuje je, pokazując okno). platform/window.h używa
  GTK, więc jego pliki (platform_gui_sources) kompiluje client-gtk, nie
  biblioteka platform linkowana przez demona. gtk_window_close() na oknie
  bez powierzchni nie robi nic (nie ma close-request).
- Czarna ramka okna: GTK 4.18 dla okna CSD zawsze dokłada ≥ 12 px
  przezroczystego marginesu (uchwyty zmiany rozmiaru), niezależnie od
  `margin` w CSS. Z rendererem GL na AMD (RX 7600) alfa nie dochodzi do DWM
  i margines jest czarny od startu (z cairo przezroczysty).
  platform_window_hide_csd_margin (platform/win32/window.c) ucina margines
  regionem okna (SetWindowRgn po każdej klatce, gdy zmieni się prostokąt;
  maksymalizacja = bez regionu) i sam robi zmianę rozmiaru z pasa przy
  krawędzi (gdk_toplevel_begin_resize, kursor). Rogi kwadratowe
  (.frame-clipped), bo region jest prostokątny. Zaokrąglenia DWM nie działają
  na oknie z regionem. Sprawdzone pikselami na tle magenta.
- Płynność GUI (M4.7, docs/M4 cycle.pl.md „Płynność”): faza layout dominowała
  przewijanie. GtkGridView trzyma ok. max-columns × 30 kart i przy zmianie
  kotwicy przepina naraz do 80 — każda zmiana rozmiaru widżetu karty
  (GtkLabel z nowym tekstem, GtkPicture z nową teksturą, widoczność)
  przelicza układ. Dlatego w kartach i tabeli GtkInscription
  i ApollonCoverImage (cover_image.c, rozmiar niezależny od tekstury), a słupki
  „gra teraz” to ApollonEqBars (tick + queue_allocate tylko przy zmianie
  piksela). Kółko myszy wygładza smooth_scroll.c (krok GTK page^(2/3) na
  120 ms ease-out). Przełączanie widoków w panelu bez przenikania.
  Budżet cover_cache: automatyczny (cover_cache_hold/release w bind/unbind).
- test_gui_frames wstrzykuje kółko przez WM_MOUSEWHEEL (GDK bierze okno spod
  kursora, WindowFromPoint), więc okno testu jest topmost; zasłonięte innym
  topmost — „kółko nie dotarło” (to nie błąd kodu). Wyniki skaczą ±30 % między
  przebiegami — porównuj kilka.
- Klient szuka apollond (find_apollond w common/ipc_client.c): --apollond,
  obok siebie (instalacja), ../daemon/ (katalog build: client-gtk/ i
  client-cli/ obok daemon/), PATH. Testy zawsze podają --apollond. Stan biblioteki w panelu idzie ze statystyk
  ApollonLibrary (library_query_stats_get), nie z search_summary().
- Biblioteka w GUI: common/library_query.c (listy, jedno zapytanie na
  listę, migawka begin/end) na wspólnym common/db_read.c (reguły „Jak
  czytać” z DATABASE.md — search.c też z niego korzysta). Model
  client-gtk/library_model.c (bez GTK) scala odświeżenie po id: obiekty
  zostają, notify na zmienionych polach; zmiana klucza sortowania albumu
  = items-changed (pos,1,1) tego jednego obiektu. Nigdy splice całej
  listy ani gtk_sorter_changed (siatka traci przewinięcie i fokus).
  Klucze sortowania: search_fold() + kolacja — sama g_utf8_collate_key
  zależy od locale procesu (w testach „C”: Ą po Z). GUI czyta bazę na
  starcie, po połączeniu, po library_scan_finished i co 3 s w trakcie
  skanu, gdy `changed` urosło.
- Granie albumu: client-gtk/album_player.c — odczyt utworów w GTask
  z GCancellable i numerem zlecenia, potem jedno queue_replace; wynik
  starszego zlecenia jest wyrzucany.
- Okładki w GUI: client-gtk/cover_cache.c — <katalog bazy>/covers/
  <hash>_<256|512>.jpg (512 przy skali > 1), dekodowanie w GTask, LRU
  96 MB, brak pliku nie jest zapamiętywany. Karta odwołuje żądanie przy
  unbind. Kwadrat okładki (ApollonSquare w album_card.c) liczy wysokość
  z szerokości.
- Okładki o stałym rozmiarze (nagłówki, test cover-sizes): GtkPicture nigdy jako główne
  dziecko nakładki — jego naturalny rozmiar to tekstura (512 px) i rośnie, gdy jest miejsce.
  Główne dziecko to zastępnik, obraz jest `<child type="overlay">`, rozmiar daje CSS. Klasy
  okna .width-medium/.width-narrow (900/640 px) ustawia window.c. Okna większego niż ekran
  Windows nie da: test rozkłada wtedy treść przez gtk_widget_allocate.
- CSS: GtkGridView/GtkListView mają same z siebie klasę `view` — nie używaj
  `.view` jako własnej klasy (strony widoków mają `.view-page`); reguła
  `.view > * + *` przesuwała wszystkie karty siatki poza pierwszą (test
  albums-view sprawdza wyrównanie kart z arkuszem aplikacji).
- Ręczna próba dużej biblioteki: build/tests/gen_library.exe <baza> 2000,
  potem GUI z APOLLON_DB=<baza>, APOLLON_CONFIG_DIR i --ipc-name innym niż
  --instance-name (ta sama nazwa = GUI łączy się z własnym kanałem jednej
  kopii i widzi „połączenie zerwane”).
- Nawigacja GUI (M4.4): Albumy i Wykonawcy mają własne AdwNavigationView
  w window.ui (strona korzenia z tag "root"); strony albumu
  (album_view.c) i wykonawcy (artist_page.c) tworzy window.c przy push,
  przycisk powrotu woła akcję navigation.pop. „Przejdź do wykonawcy” =
  pop_to_tag("root") i push. Siatkę albumów (album_grid.c) dzielą Albumy
  i strona wykonawcy; jedna cover_cache i jeden ApollonNowPlaying
  (now_playing.c) tworzy app.c i podaje oknu (apollon_window_set_library).
  Granie: widoki → sygnały okna (play-album z uri, shuffle-album,
  enqueue-album, play-track) → album_player w app.c.
- Stan „gra teraz” wiersza (.playing/.paused) to klasa na węźle `row`
  GtkListView/GtkColumnView, ustawiana przez apollon_track_row_state()
  (track_row.c). W Utworach robi to wyłącznie miniatura (pierwsza kolumna)
  w bind/unbind/notify — inne komórki nie mogą jej ruszać (recykling).
  Słupki to @keyframes w style.css; GTK nie daje klasy aktywnemu nagłówkowi
  kolumny, więc tracks_view.c ustawia .sorted na dzieciach węzła `header`.
- Utwory: GtkFilterListModel(GtkSortListModel(utwory biblioteki)),
  gtk_filter_changed z rodzajem z track_logic_filter_change. Sam filtr 20 000
  utworów to kilkadziesiąt ms; zmianę „inne zapytanie” przy widocznej tabeli
  dominuje przebudowa wierszy GtkColumnView (release ok. 120 ms, ASan
  2–4×) — test library-views-perf mierzy osobno model i całość.
  incremental=TRUE i odpinanie modelu na czas filtra były wolniejsze.
- Szablony widoków z GtkBoxLayout: dzieci bez id nie znikają w
  gtk_widget_dispose_template — dispose musi je odpiąć (inaczej
  „Finalizing … still has children left” i test wisi na fatalnym ostrzeżeniu).
- Lista wykonawców liczy odsłuchania przy każdym odczycie biblioteki:
  agregacja w CTE (bez podzapytań na wiersz) po indeksie pokrywającym
  plays(counted, track_id) z migracji 5. Domyślna pamięć SQLite (2 MB)
  nie mieści agregacji po 50 000 wpisach — bez indeksu ~350 ms
  (podzapytania: ~570 ms), z nim ~30 ms. Programy sqlite3 z MSYS2 nie
  otwierają ścieżek z „ł” — w scratchpadzie używaj ścieżek względnych.
- Wykonawcy „Najczęściej słuchani”: kolejność to klucz z
  apollon_library_commit_plays(), przyjmowany przy wejściu do widoku (map)
  i po library_scan_finished (refresh_order), nigdy po track_changed.
- Pasek odtwarzania: client-gtk/player_bar.c + data/player_bar.ui (osobny
  szablon; punkty przełamania w window.ui ustawiają jego właściwość
  compact). Stan wyłącznie z danych demona (app.c: status po połączeniu,
  state/track/position/volume_changed) — bez optymistycznego ustawiania.
  Logika bez widżetów w bar_logic.c (test bar-logic): suwak pozycji nie
  słucha position w trakcie przeciągania, a po seek trzyma cel, dopóki
  position nie przyjdzie ≤ 1 s od niego albo nie minie 1 s (inaczej stare
  zdarzenie cofa suwak); set_volume najwyżej co 50 ms, seek z klawiatury
  co 100 ms, ostatnia wartość zawsze. Początek/koniec przeciągania widzi
  GtkEventControllerLegacy w fazie capture (gesty GtkRange zjadają
  sekwencję). Wycisz: [player] volume_before_mute w gui.ini, bez
  zapamiętanej → 30.
- Animacje CSS w wierszach list: `transform` w @keyframes wymusza w GTK 4
  rozmieszczenie widżetu, a GtkColumnView rozmieszcza wtedy wszystkie wiersze —
  słupki „gra teraz” na transform: ~14,9 s CPU na 8 s grania (release), na
  min-height ~0,25 s, na opacity ~0,1 s. Zmianę animacji mierz (CPU procesu
  w release, widok Utwory z grającym wierszem), nie zakładaj.
- Suwaki paska mają stały rozmiar: najechanie zmienia ramkę toru, cień
  wypełnienia i tło gałki (tylko rysowanie). Zmiana wysokości toru przesuwała
  wyśrodkowane przyciski o 1 px. Ikony w pasku 16 px (siatka ikon Adwaita).
- Odpowiedź na status liczy wątek kontrolera, a wysyła wątek sesji, więc
  nowsze zdarzenia mogą ją wyprzedzić (spóźniona odpowiedź cofała pasek
  na „Nic nie gra”). app.c: zdarzenie stanu/utworu/głośności między
  pytaniem a odpowiedzią → status jeszcze raz (najwyżej 5 razy).
- Głośność: demon mapuje volume 0–100 na wzmocnienie (volume/100)³
  (gain_from_volume w daemon/gain.c, test gain, PROTOCOL.md); GUI wysyła
  wartość suwaka bez przeliczania.
- Skróty okna (window.c): GtkShortcutController w fazie capture — spacja
  dociera do odtwarzania przed listami i przyciskami; przy fokusie
  w GtkEditable skrót zwraca FALSE i klawisz idzie do pola. GTK 4 nie
  ma API do wstrzyknięcia klawisza: test player-bar woła akcje skrótów
  (gtk_shortcut_action_activate) z danym fokusem.
- GTK 4 CSS nie zna `cursor` (ostrzeżenie = fatalne w testach): kursor
  przez gtk_widget_set_cursor_from_name. gtk_widget_activate na GtkButton
  emituje clicked z opóźnieniem i tylko na pokazanym przycisku — w testach
  g_signal_emit_by_name(…, "clicked").
- Poświata przy zmianie utworu: dwie warstwy plam i AdwTimedAnimation
  600 ms na ich kryciu (glow.c); AdwAnimation sama pomija się przy
  gtk-enable-animations = false i na niepokazanym widżecie. W M4 kolory
  warstw są te same (przenikanie niewidoczne) — M7 zamrozi kolory starej.
- Testy GUI z ASan: pętla g_main_context_iteration(…, FALSE) potrafi
  opóźnić g_timeout_add(100) do ~0,5 s — czekaj na warunek (spin_until),
  nie stały czas.
- Kolejka w protokole (M4.6): kontroler daje w queue_list same uri; tytuły
  i czas dokleja main.c (library_fill_queue pod db_lock), potem
  protocol_queue_trim tnie stronę do PROTOCOL_QUEUE_PAGE_BYTES (768 KiB) —
  klient bierze następny offset z liczby faktycznie zwróconych items.
  queue_version (daemon/queue.c) rośnie tylko przy zmianie zawartości;
  publish() rozgłasza queue_changed przed track_changed. Testy zdarzeń
  (controller, apollond-ipc, integracja) muszą ten event oczekiwać albo
  pominąć. Licznik startuje od nowa z demonem: po każdym połączeniu GUI
  unieważnia kolejkę (queue_fetch_reset).
- „Teraz odtwarzane” (client-gtk/now_view.c, data/now_view.ui): strona "now"
  w main_stack okna (biblioteka z paskiem to "library", nie jest niszczona).
  Przyciski i suwaki paska i widoku to ApollonPlaybackControls
  (playback_controls.c) — poprawki sterowania tylko tam. Okładka 1024 px
  dopiero przy pokazaniu;
  kolejkę pobiera app.c przez queue_fetch.c (jedno queue_list naraz, tylko
  przy otwartym widoku). DALEJ to własny model ApollonQueueTail, nie
  GtkSliceListModel: set_offset slice'a zgłasza items_changed całości
  (przebudowa wszystkich wierszy) i GTK 4.18 padał na tym przy przewiniętej
  liście. Odświeżenie kolejki zostawia wspólny początek (te same obiekty).
- Katalog dziennika demona: paths_log_dir() w common/paths.c — tę samą
  regułę pokazuje GUI na ekranie „apollond nie może wystartować”.
- Start GUI (M4.8, docs/M4 cycle.pl.md „Start GUI”): klient IPC (a z nim start
  demona) rusza w handle_local_options, przed GTK — callbacki przychodzą
  dopiero w pętli głównej. Klient czeka na zdarzenie Local\apollon-ready-<nazwa>
  (platform_ipc_ready_*) razem z uchwytem procesu, nie odpytuje. Demon ma
  karencję startu 15 s (reguła 4 czeka na pierwszego persistent;
  `--start-grace 0` ją wyłącza — testy bezczynności). Migruje tylko
  library_new; skaner i historia: db_open_current (inna wersja = błąd).
  Albumy, Wykonawcy i Utwory dostają bibliotekę przy pierwszym map. Oś czasu:
  APOLLON_STARTUP_TRACE=1|exit, APOLLON_STARTUP_TRACE_FILE; test
  gui-startup-perf.
- Halo grającego albumu (halo.c): animacja box-shadow w CSS kosztowała 36 %
  wątku GTK (i biegnie na ukrytych widżetach) — cienie są stałe, ruch to
  transformacja alokacji w ticku.
- Nakładka multimediów (M5.1, SMTC) należy do DEMONA, nie GUI:
  platform/media_session.h (win32: surowe COM/WinRT w C, ukryte okno
  najwyższego poziomu + ISystemMediaTransportControlsInterop::GetForWindow,
  RoInitialize MTA, własny wątek; HWND_MESSAGE nie działa). daemon/media_logic.c
  (czysta: zdarzenia → stan/utwór/pozycja, przyciski → polecenia; pozycja
  rzadko, nie co 250 ms) i daemon/media_link.c (wątek: tagi i okładka 512
  przez library_track_meta, polecenia do controller_command). Callback SMTC
  przychodzi z puli wątków i tylko dopisuje do kolejki linku — nigdy nie woła
  kontrolera. Kolejność końca w main: media_link_stop → controller_free →
  media_link_free → … library_free. Przy --output null (wszystkie testy)
  nakładki nie ma. Klawisze multimedialne Windows kieruje do sesji SMTC — bez
  hooków. GDK 4.18 nie przepuszcza WM_KEYDOWN do DefWindowProc (brak
  WM_APPCOMMAND przy fokusie w oknie apollon) — czy klawisze wtedy działają,
  sprawdzać ręcznie. Nazwę i ikonę w nakładce Windows bierze z VERSIONINFO exe
  (platform/win32/apollon.rc.in; llvm-windres potrzebuje --codepage=65001,
  #pragma code_page pomija) — demon nie ustawia AppUserModelID (GUI tak, M12.5). Sesje SMTC
  systemu da się odczytać i sterować nimi z PowerShella
  (Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager).
- Miniodtwarzacz (M5.2): client-gtk/mini_window.c + data/mini_window.ui, drugie
  okno procesu apollon. app.c trzyma słabe wskaźniki main_win i mini; akcje
  app.toggle-mini (Ctrl+M, przycisk paska; kierunek wg aktywnego okna) i
  app.show-main. Główne → mini: główne zapisuje gui.ini i się CHOWA (nie
  niszczy); zamknięcie mini przy schowanym głównym niszczy też główne (inaczej
  GtkApplication żyłaby z ukrytym oknem). Połączenie IPC należy do aplikacji:
  zamknięcie głównego przy mini go nie rusza. Biblioteka (ApollonLibrary)
  czytana dopiero przy pierwszym głównym oknie (library_loaded) — mini czyta
  opis jednego utworu sam (library_query_track_detail: tytuł, wykonawca,
  okładka utworu albo albumu). gui.ini piszą dwa okna: gui_settings_save_main
  / gui_settings_save_mini (load → swoje pola → save); samo gui_settings_save
  nadpisuje całość. AdwApplicationWindow ma domyślnie size request 360×200
  i default size 360×200 — mini zeruje oba w .ui. :focus-within nie nadaje się
  do „pokaż na fokusie”: fokus startowy okna (bez klawiatury) go włącza —
  krycie na przyciskach z :focus-visible. Druga kopia: single_instance niesie
  prośbę ("activate\n" / "mini\n" / "action <treść>\n", launch_action.h). Na Windowsie g_application_run czyta wiersz
  poleceń procesu sam (argv ignoruje), więc test mini-window daje ścieżki
  zmiennymi APOLLON_TEST_* i opcje przez apollon_app_set_options. Podgląd
  wyglądu bez zrzutu ekranu: APOLLON_TEST_MINI_PNG=<plik> meson test mini-window.
- Powiadomienia (M5.3) robi GUI: platform/notify.h (win32: surowe WinRT w C,
  własny wątek MTA, skrzynka „ostatnie wygrywa”); GNotification z GLib 2.86
  na Windowsie to zaślepka (GWin32NotificationBackend nic nie wysyła).
  Toast aplikacji bez MSIX wymaga AppUserModelID w HKCU\Software\Classes\
  AppUserModelId\io.github.sp3c_trum.Apollon (DisplayName, IconUri =
  apollon.ico obok exe — meson ją tam kopiuje); zakłada go pierwsze
  pokazanie, nie start. Windows sam dokłada klucz Notifications\Settings\<AUMID>.
  Testy GUI mają APOLLON_NOTIFICATIONS=off (gui_test_env) — bez toastów
  i bez rejestru. Kiedy pokazać: client-gtk/notify_logic.c (test
  notify-logic); polecenia z GUI mogące zmienić utwór idą przez send_local
  w app.c (licznik „w toku”: zdarzenia polecenia wyprzedzają jego odpowiedź),
  inaczej kliknięcie w apollonie dałoby toast. Treść: track_notify.c
  (opis z bazy przez track_detail.c, wspólny z mini). Decyzję widać w
  dzienniku z G_MESSAGES_DEBUG=all. Kliknięcie toastu: delegat Activated
  z puli wątków → g_idle_add → ostatnio aktywne okno; przy zamkniętym
  apollonie kliknięcie nic nie robi (bez COM activatora).
- Playlisty (M6.1): tabele playlists / playlist_items (migracja 6) trzymają URI,
  bez klucza obcego do tracks — skaner ich nie rusza, pozycja bez utworu
  w bibliotece jest „niedostępna” (LEFT JOIN tracks po uri) i wraca sama po
  skanie. Pozycję wskazuje playlist_items.id (ten sam uri może być kilka razy);
  position 0…n−1 pilnuje db.c (indeks celowo nie-UNIQUE). Pisze tylko demon:
  db_playlist_* (daemon/db.c) przez polecenia playlist_* w daemon/library.c,
  które pod db_lock wysyłają playlists_changed PRZED odpowiedzią (version to
  licznik procesu). Klienci czytają common/playlist_read.h na db_read_open.
- Kanoniczne URI: common/uri.c (uri_path_normalize — ta sama reguła co
  db_folder_normalize, który ją woła; uri_normalize dla local:) plus
  library_canonical_uris (pisownia wielkości liter z tracks.uri na Windowsie).
  Używa go playlist_add i — w main.c przed kontrolerem — queue_add/queue_replace,
  więc kolejka i plays dostają uri skanera. Import M3U (M6.7) ma iść tą samą drogą.
- Edycja kolejki (M6.2): queue_insert / queue_play_next / queue_remove /
  queue_move w daemon/queue.c (znacznik „odtwórz następne” na pozycji, kasowany,
  gdy bieżący go minie) i controller.c. Po każdej zmianie resync_next():
  przygotowany następny (gapless) porównywany po uri z tym, co stoi za bieżącym
  — inny = player_clear_next i nowy. Usunięcie bieżącego: close_track PRZED
  queue_remove (historia czyta queue_current), potem start_from nowego.
- Pamięć kolejki (M6.2): kontroler tylko planuje (persist(): zawartość 2 s po
  ostatniej zmianie, stan od razu, pozycja co 10 s) i oddaje kopię callbackiem
  save; zapis robi wątek daemon/queue_store.c (tabele queue_items/queue_state,
  migracja 7). Start: queue_store_new czyta, main.c woła controller_restore
  (bez czekania) PO open_media — restore emituje zdarzenia do nakładki.
  Odtworzona pauza jest „parked”: dla playback/lifecycle nie jest odtwarzaniem,
  dopóki coś nie zagra (inaczej demon z apollonctl żyłby wiecznie). Testy
  dzielą APOLLON_DB, więc meson.build ustawia APOLLON_QUEUE_MEMORY=off; testy
  pamięci (apollond-ipc) włączają ją na własnej bazie. Kolejność końca w main:
  controller_free (oddaje ostatni stan) przed queue_store_free.
- Playlisty w GUI (M6.3): model client-gtk/playlist_model.c (bez GTK) —
  ApollonPlaylists (lista, GTask + jedno kolejne zlecenie) i pozycje strony
  scalane po id (te same obiekty, notify::revision, jeden splice środka).
  Widoki wysyłają polecenia przez gui_sender (client-gtk/gui_send.h; app.c:
  ipc_async_request, testy: własna funkcja i ręczne odpowiedzi). Przestawienie
  (przeciąganie, Alt+↑/↓) jest optymistyczne: licznik playlist_move bez
  odpowiedzi; dopóki > 0, wynik odczytu jest odkładany (zostaje ostatni),
  błąd = odczyt od nowa. Mozaika (playlist_cover.c) rysuje tekstury
  cover_cache w snapshot — żadnych plików. GTK 4.18 zmienia zaznaczenie
  wiersza listy przy PUSZCZENIU (gtklistfactorywidget.c), a GtkDragSource
  przejmuje sekwencję — wielokrotne zaznaczenie przeżywa start przeciągania
  bez obejść. GtkListView trzyma do 200 wierszy wokół kotwicy, a wiersz 0
  zawsze (tracker „selected” staje na 0, gdy lista przestaje być pusta) —
  test recyklingu potrzebuje > 200 pozycji i innego wiersza niż pierwszy.
  adw_toast_new(NULL) to critical (fatalny w testach).
- Menu kontekstowe (M6.4): client-gtk/track_actions.c (grupa akcji `track` na
  oknie, jedna na okno) — widoki tylko opisują cel (track_target z
  track_menu_logic.h) funkcją podaną context_menu_attach; cel jest KOPIOWANY przy
  otwarciu (recykling wiersza go nie rusza), menu GMenu budowane przy każdym
  otwarciu. GtkPopoverMenu ma rodzica w oknie (pointing_to w układzie okna) i jest
  odpinany w idle po "closed"; track_actions_detach w dispose okna odpina też te
  czekające (inaczej „Finalizing ApollonWindow … still has children”). Shift+F10
  i Menu to skróty okna (context_menu_open_for_focus: potomkowie fokusu, potem
  przodkowie). W GtkColumnView fokus po scroll_to(FOCUS) dostaje komórka, nie
  wiersz — testy robią grab_focus na wierszu. Funkcje celu dostają user_data
  fabryki (now_view: setup z NULL dawało NULL-a w celu kolejki).
- Przeciąganie w GUI: tylko typ boxed ApollonTrackDrag (track_drag.h; TRACKS,
  ALBUM, REORDER) — bez G_TYPE_STRING, więc pola tekstowe i inne programy go nie
  przyjmą. Źródła przez list_drag_attach (list_drag.c: całe zaznaczenie, gdy
  łapany wiersz jest zaznaczony; zaznaczenie zostaje, bo GTK zmienia je przy
  puszczeniu). Prawdziwego przeciągania myszą test nie zrobi: GTK 4.18 na
  Windowsie prowadzi je przez OLE (DoDragDrop), które czyta fizyczny przycisk,
  a posłane WM_*BUTTON* nawet nie startują gestu — test track-menu emituje
  "prepare" źródła i "drop" celu (te same funkcje, które woła GTK).
- Długie listy uri z GUI tylko przez gui_send_uris (gui_send.c): części
  < PROTOCOL_QUEUE_PAGE_BYTES liczone protocol_uri_batch (wspólne z apollonctl),
  playlist_add z pozycją poprzednia + dodane, queue_replace = replace części
  z play_index, potem queue_insert wcześniejszych i queue_add dalszych; błąd
  w środku zatrzymuje resztę, done raz z liczbą dodanych. Widok albumu nie ma
  już sygnału "enqueue" ani akcji album.* — wszystko w track_actions.
- Panel kolejki (M6.5): jeden ApollonQueue (client-gtk/queue_model.c, bez
  widżetów: store, ogon DALEJ z GtkSectionModel, edycja, cofanie) tworzy app.c
  i podaje oknu (apollon_window_set_queue); okno ma własny dla testów. Ten sam
  ApollonQueuePanel (queue_panel.c) w panelu bocznym (queue_split w window.ui,
  akcja win.show-queue = GPropertyAction na show-sidebar) i w now_view. Edycja
  liczy pozycje BEZWZGLĘDNE (offset ogona + wiersz) i wysyła queue_version —
  demon przy innej wersji odpowiada `conflict` i nic nie zmienia. Zmiana
  utworu nie zmienia ani wersji, ani pozycji, więc przeciąganie niesie
  (wersja, from, count) z chwili startu, a queue_logic_drop decyduje przy
  upuszczeniu (move / nic / anuluj). Cofnięcie = queue_insert kawałków
  rosnąco z `next` (queue_logic_undo_plan); każde usunięcie unieważnia
  poprzednie „Cofnij”. Toast z „Cofnij” ma priorytet HIGH (zwykłe czekają
  w kolejce AdwToastOverlay). Linia wstawienia i autoprzewijanie: list_drop
  w list_drag.c (wspólne z playlistą). Elementy dodane nad kotwicą GtkListView
  nie przewijają listy — testy przewijają same. Kolejkę przy panelu z gui.ini
  app.c pobiera dopiero po pierwszej klatce (gui-startup-perf ma wariant
  z kolejką 10 000; APOLLON_STARTUP_TRACE_QUEUE: „gotowe” czeka na kolejkę).
  Ctrl+Q = panel, wyjście Ctrl+Shift+Q (apollon_app_install_accels).
- Wyszukiwanie globalne (M6.6): search_all() w common/search.c (apollonctl
  dalej używa search_query). Tiery EXACT/WORD_PREFIX/INFIX liczone w C na
  złożonych polach całego utworu (search_rank_tier); INFIX (instr) tylko dla
  fraz ≥ SEARCH_INFIX_MIN (3) znaków. Fraza < 3 znaków idzie FTS5 bez bm25
  (bm25 dla „a” to ~55 ms), najpierw trafienia w tytule. Nazwy albumów
  i wykonawców oraz odsłuchania trzyma pamięć uchwytu, odświeżana przy zmianie
  PRAGMA data_version (plays przyrostowo); search_warm() ładuje ją z góry
  (GUI robi to w tle przy set_library). Najlepszy wynik: tier, plays, remis
  wykonawca > album > utwór > playlista. GUI: ApollonSearch
  (client-gtk/search_model.c, GTask, numer zlecenia, wymienny runner dla
  testów), ApollonSearchView (search_view.c, korzeń AdwBreakpointBin — punkt
  przełamania liczy szerokość treści, nie okna), ApollonCardRow (card_row.c:
  tyle kart, ile mieści min-width z CSS; reszta child-visible FALSE).
  Okno: strona "search" w view_stack, nav_list na czas wyników NONE bez
  zaznaczenia; gui.ini nigdy nie dostaje "search" (zapisuje search_return).
  Enter przy zapytaniu w toku pamięta numer zlecenia i frazę — aktywuje
  dopiero wynik tej frazy. Esc wyników jest w skrócie okna (capture) tylko
  przy fokusie w polu, w wynikach albo nigdzie. Odświeżenie po "changed"
  biblioteki/playlist scala listy po obiektach (karty i fokus zostają).
  Karta playlisty z playlists_view.c (apollon_playlist_card_new/_bind)
  służy też wynikom. ApollonSquare w karcie najlepszego wyniku dawał
  ostrzeżenie GTK (min > nat) — okładka ma stały rozmiar z CSS.
- Własna okładka playlisty (M6.8): playlists.cover_id (migracja 9); common/playlist_read
  oddaje ją jako jedyną pozycję `mosaic` (custom_cover), więc widoki nic o niej nie
  wiedzą. Plik czyta demon (playlist_set_cover w daemon/library.c): miniatury PRZED
  wierszem w covers, całość pod scanner_covers_lock (sprzątanie po skanie), kolejność
  blokad covers_lock → db_lock. Trigger covers_keep_playlist (RAISE(IGNORE)) chroni ją
  przed triggerami sprzątającymi migracji 1–2 — nowe odwołanie do covers musi zrobić
  to samo.
- M3U (M6.7): common/m3u.c (bez GTK; test m3u) — kodowanie: BOM UTF-8/UTF-16,
  poprawny UTF-8, inaczej CP1250 przez g_convert; \ to separator na każdym
  systemie; „\Muzyka\a.flac” bierze dysk pliku .m3u; „C:plik” i http(s) są
  pomijane (liczone). strchr z gunichar > 127 obcina znak do bajtu („ż” → '|')
  — porównuj tylko ASCII. Zapis z G_DIR_SEPARATOR, względna tylko przy wspólnym
  korzeniu. GUI: client-gtk/playlist_io.c (GTask odczytu/zapisu, import =
  playlist_create + gui_send_uris); okno ma JEDEN cel upuszczania plików (foldery
  do biblioteki i .m3u/.m3u8 do importu). „Poza biblioteką” = pozycja bez
  tracks, której plik istnieje — liczy to playlist_read (I/O dysku, więc tylko
  w wątku roboczym); apollonctl playlist show pisze „(poza biblioteką)”.
  GtkFileDialog nie da się sterować w teście — test playlist-m3u woła
  apollon_window_import_playlist i apollon_playlist_view_export_to.
- Ustawienia (M7.6): client-gtk/settings_dialog.c (AdwPreferencesDialog; demon
  przez gui_sender, gui.ini scalającymi gui_settings_save_*). Ustawienia demona nie
  są optymistyczne: wartość przychodzi w settings_changed (PRZED odpowiedzią), błąd
  cofa wiersz; `updating` tłumi sygnały przy wczytywaniu. Miniatury motywów
  (theme_preview.c) biorą theme_file_colors — bez dostawcy CSS (test: get_swaps bez
  zmian). apollon_theme_manager_check liczy błąd jak apply(), pamięta wynik do
  przeglądu katalogu. Zrzuty stron: APOLLON_TEST_SETTINGS_PNG=<katalog>
  ./build-rel/tests/test_settings_dialog.exe; czas otwarcia: settings-dialog-perf.
- „Teraz odtwarzane” (M7.4): strony trzyma ApollonPageFade (page_fade.c), nie
  GtkStack — odmapowanie starej strony przelicza style (~14 ms) i GtkStack robił to
  w ostatniej klatce przenikania; tu stara strona jest parkowana i odmapowana 1 s
  po ruchu. Lot okładki: cover_flight.c (tylko snapshot).
- Fokus (M7.4): test `focus` (domyślnie jeden motyw, ciemny; po zmianie kolorów ręcznie
  test_focus ciemny jasny oled; tests/test_focus.c, szeregowo, wymaga AKTYWNEGO okna,
  inaczej SKIP; APOLLON_TEST_FOCUS_LIST=1 wypisuje przystanki) szuka pierścienia
  w pikselach. Listy i siatki mają tab-behavior=item; GtkListBox zaznacza wiersz
  przy samym wejściu Tabem, więc widok wybiera row-activated. GtkScrolledWindow bez
  fokusowalnej treści sam bierze fokus — wyłączaj can-focus, nie focusable.
- Menu z sekcjami (track_actions.c) otwieraj w g_idle_add po zbudowaniu: GTK pokazuje
  separatory dopiero w idle, a otwartego okienka już nie powiększa (ucięta ostatnia
  pozycja). GtkCenterBox: Tab idzie wg środka dzieci w pionie — pasek ma własny
  focus (bar_focus). Adwaita stylizuje `columnview > header > button > box`
  (kolor 40 %, 700), nie sam przycisk. Test z wymiarami z CSS musi wołać adw_init().
- CSS: GTK 4.18 gubi alfę text-decoration-color (transparent = czarna kreska), więc
  podkreślenia nie da się przenikać.
- Skróty: jedyna lista to tabela w client-gtk/shortcuts.c (akcele aplikacji,
  kontrolery widżetów i strona „Skróty”). Nowy skrót = wpis + funkcja w tablicy
  wywołującego; brak jednego z nich to g_critical. Skróty okna działają w fazie
  capture, więc window.c pomija je przy otwartym AdwDialog (keys_taken) — inaczej
  spacja grałaby zamiast przełączać opcję.
- Pole tekstowe (M12.6): znaki i strzałki odsiewa jedno miejsce, run_typed w shortcuts.c (wg
  wyzwalacza: `?` nie działa w polu, F1 tak) — nie sprawdzaj fokusu w funkcjach skrótów.
  GtkEditableLabel jest GtkEditable także bez edycji i bierze fokus sam, stąd wyjątek
  w gui_shortcuts_in_editable. Nowy wpis tabeli wymaga przypadku w teście shortcuts
  i wiersza w README. Kolizje: skróty okna i list (Playlista, Kolejka) działają naraz.
- Ściąga: GtkShortcutsWindow jest przestarzałe od GTK 4.18, następca (AdwShortcutsDialog)
  wymaga libadwaita 1.8. Podgląd: APOLLON_TEST_SHORTCUTS_PNG=<plik> i test_shortcuts.
- Ctrl+J: źródła grania (playlisty) nie zna demon; pamięta je okno (source_playlist), a każdy
  sygnał grania okna je zeruje. scroll_to(FOCUS) na świeżej liście nie daje fokusu wierszowi —
  potrzebne grab_focus na liście; na stronie albumu (lista w GtkViewport) przewija dopiero
  gtk_viewport_scroll_to klatkę później (show_revealed).
- Animacje: GTK 4.18 na Windowsie NIE czyta „Efektów animacji” systemu —
  platform/desktop.h + client-gtk/animations.c ustawiają gtk-enable-animations
  (na starcie i gdy okno staje się aktywne). Własny ruch w ticku pyta
  gui_animations_enabled.
- Licencje: docs/THIRD_PARTY.pl.md jest zasobem apollon.exe (legal.c czyta tabelę) —
  zmiana kolumn psuje „O programie”. FFmpeg z MSYS2 to GPL-3.0, więc paczka też;
  pakiet bez tekstu licencji zatrzymuje make_dist.py (third_party/licenses).
- Urządzenie wyjściowe (M7.6): miniaudio samo podąża za zmianą domyślnego
  urządzenia tylko bez pDeviceID. Wybrane urządzenie po zniknięciu zmienia się
  na stałe na domyślne systemu (settings_changed z device_lost), bez powrotu.
  Ustawienia demona: tabela settings (migracja 8), daemon/settings_store.c.
- Teksty (M8.1): common/lrc.c (parser, bez I/O) i daemon/lyrics.c (polecenie lyrics_get,
  w wątku sesji jak library_*, działa bez bazy). Czytane na żądanie, NIE przez skaner
  i nie do bazy: .lrc dorzucony po skanie działa od razu. Dodatni [offset:] = tekst
  WCZEŚNIEJ (czas = znacznik − offset); czasy w wyniku mają go już doliczony. LRU 32 po
  uri, ważność: istnienie, rozmiar i mtime .lrc i audio z platform_file_stat —
  g_stat ma na Windowsie pełne sekundy i przeoczyłby szybką edycję o tym samym
  rozmiarze. Powtórzone znaczniki mnożą tekst linii, więc lrc.c ma też limit sumy (plik 1 MiB urósłby do gigabajtów). USLT z ID3v2
  libavformat oddaje jako "lyrics" (język und) albo "lyrics-[opis-]<język>". ID3 SYLT
  (binarny) libavformat pomija, my też: własny parser ramek ID3v2.3/2.4 (synchsafe,
  unsync, 4 kodowania, czas w ramkach MPEG) to ~150–200 linii na niezaufanych danych.
  Wspólna detekcja kodowania .m3u i .lrc: common/text_encoding.c.
- lyrics_get czeka na dysk, a odpowiedzi na jednym połączeniu idą w kolejności, więc GUI
  NIE może wysyłać go głównym połączeniem (uśpiony HDD albo dysk sieciowy opóźniłby pauzę
  i next o sekundy). M8.2: drugie połączenie „wolne” — ipc_async z rolą transient, events
  false, otwierane leniwie, zamykane przy rozłączeniu głównego; M8.4 (sieć) też nim. Test
  w apollond-ipc udaje wolny dysk zmienną APOLLON_TEST_LYRICS_DELAY_MS. W app.c to `slow`
  (pump_lyrics, close_slow); test mini-window sprawdza pauzę w trakcie wolnego lyrics_get.
- Widok tekstu (M8.2): lyrics_logic.c (zegar i wybór linii, bez GTK), lyrics_fetch.c (co
  i kiedy pobrać: jedno zlecenie naraz z numerem, pamięć 8 tekstów, i tak odświeżana),
  lyrics_offsets.c (przesunięcia per uri), lyrics_view.c (panel). Zegar dostaje pozycję
  Z CHWILĄ ODEBRANIA (position_at w app.c): sync_windows wysyła starą position_ms jeszcze
  raz przy każdej zmianie biblioteki czy skanu i bez tego cofałaby tekst. Panel budzi się
  timerem na początek następnej linii, nie w każdej klatce.
- Wiersze GtkListBox mierzą się wszystkie naraz (270 linii = klatka ~190 ms), więc nowy
  tekst dochodzi po 20 wierszy na klatkę (on_place_tick), a do ustawienia lista ma klasę
  .placing. compute_bounds względem widżetu liczy od jego treści, bez paddingu — cel
  przewinięcia odejmuje początek pudełka listy. Test: „placed” dopiero, gdy strona ma
  rozmiar (przed pierwszym układem wszystko jest zerem i warunek przechodzi).
- ReplayGain (M8.3): daemon/replaygain.c (czysty wybór), stosuje daemon/player.c. Próbki
  źródła są mnożone przez `baked` w wątku dekodującym (stałe do końca utworu, więc granica
  utworów jest dokładna co do próbki), a callback mnoży przez głośność × `correction`.
  Zmiana ustawień rusza tylko `correction` — inaczej 0,5 s z bufora grałoby po staremu.
  Cała droga próbek to float32, bez liczb całkowitych; > 1,0 obcina miniaudio po callbacku
  (noClip = false), test gapless „+6 dB na 0 dBFS”. Nie ustawiaj noClip.
- Kontroler czyta ReplayGain tylko z bazy (własne połączenie do odczytu w main.c, nie
  db_lock). Plik spoza biblioteki czyta wątek dekodujący (player_gain.probe) przed
  pierwszą próbką: track_changed niesie wtedy „bez tagów”, a prawdziwa wartość przychodzi
  w replaygain_changed. Tryb grającego utworu nie zmienia się przy edycji kolejki, tylko
  przygotowanego następnego (refresh_next_gain).
- TAGS_VERSION (daemon/tags.h) podnieś, gdy zmieniasz czytanie ReplayGain: demon sam zleci
  raz skan, który w niezmienionych plikach czyta tylko to (tracks.tags_version, znacznik
  tags_version w settings). Zmiana innych pól wymaga rozszerzenia db_track_retag.
  av_find_best_stream bez avformat_find_stream_info nie widzi audio we FLAC z okładką.
- Sieć (M8.4): daemon/http.c to jedyne miejsce z libcurl. curl_global_init idzie tam przez
  g_once przy pierwszym zapytaniu; każdy wątek (lrclib, tagger) ma własnego http_client.
  W M9 (Subsonic) inicjalizacja zostaje w tym jednym miejscu. Certyfikaty z magazynu Windows
  (CURLSSLOPT_NATIVE_CA); ścieżka CA wkompilowana w libcurl z MSYS2 u użytkownika nie istnieje.
- LRCLIB (daemon/lrclib.c): własny wątek; kontroler i sesje nigdy nie czekają na sieć.
  lyrics_get odpowiada `pending`, koniec przychodzi w lyrics_changed — w GUI głównym
  połączeniem, więc bywa PRZED odpowiedzią z wolnego (lyrics_fetch.c to pamięta). Anulowanie
  (zmiana utworu, wyłączenie) nie wysyła zdarzenia. Adres repo w User-Agent: stała
  USER_AGENT_HOMEPAGE.
- Tekst pobiera sam DEMON (lyrics_online domyślnie true): daemon/lyrics_auto.c liczy 2 s
  grania bez pauz i we własnym wątku woła zwykłe lyrics_get() — nigdy z wątku kontrolera
  (dysk). Zdarzenia dostaje z on_event w main.c. lyrics_save_lrc: zapis .lrc w wątku lrclib
  (on_lyrics_done), przed rozgłoszeniem lyrics_changed. Kolejność końca w main:
  lyrics_auto_free → lrclib_stop → lyrics_free → lrclib_free (oba wątki wołają lyrics.h).
- Ustawienie demona bez wiersza w tabeli settings = „nie ustawiono” i bierze
  PROTOCOL_SETTINGS_DEFAULT; wiersz powstaje dopiero przy zmianie wartości. Zmiana domyślnej
  nie potrzebuje więc migracji, a jawne „false” zostaje.
- Testy nie mogą dotknąć lrclib.net: add_test_setup daje APOLLON_LRCLIB_URL na zamknięty port
  (tylko z tą zmienną wolno http) i APOLLON_LYRICS_DIR. Odpowiedzi udaje tests/fake_lrclib.c.
  Program testu uruchomiony ręcznie, bez meson, tych zmiennych nie ma — ustaw je.
- Tryby (M8.5): o tym, co gra po bieżącym, decyduje jedno miejsce — next_target()
  w controller.c (zwykły / powtórzenie / nowy obieg); nie licz `index + 1` gdzie indziej.
  Przygotowany gapless niesie rodzaj przejścia (prepared_kind), bo przy powtórzeniu
  ten sam uri znaczy co innego. go_to() ustawia track_dirty: powtórzenie na tej samej
  pozycji to osobne track_changed. Obieg samych zepsutych plików kończy
  failed_in_a_row — bez tego powtarzanie kręciłoby się w kółko.
- player_set_next() tuż po przejściu czeka (do 200 ms), aż wątek dekodujący awansuje grający
  utwór: bez tego powtórzenie i krótkie utwory czasem traciły gapless. W callbacku audio
  `refilling` czytaj PRZED buforem (po nim: fałszywy underrun przy starcie).
- Losowo zmienia kolejkę naprawdę, a queue.c trzyma obok numery pierwotnej kolejności
  (permutacja 0…n−1, tylko w trybie losowym; każda edycja musi ją zachować).
  Nowy obieg losuje się dwa razy: utwór otwierający, gdy rusza ostatni (musi być
  przygotowany do gapless), reszta w chwili przejścia. W testach stałe ziarno:
  controller_config.shuffle_seed.
- „Odtwórz” bez wskazanego utworu (album, playlista, karta, apollonctl play) idzie jako
  queue_replace z random_start (ALBUM_PLAYER_START, "play-uris" z indeksem −1): losuje demon
  i tylko w trybie losowym. Dwuklik na utworze nigdy go nie ustawia.
- Losowo/Powtarzaj w GUI: GtkToggleButton przełącza się sam, więc on_shuffle/on_repeat
  (playback_controls.c) od razu cofają go do stanu demona; zmienia go modes_changed.
- Statystyki (M11.1): common/stats.c, definicje w DATABASE.md „Statystyki” (zmieniasz
  jedno, zmień drugie i test stats). Jeden przebieg po plays: wiersze składają się w warianty
  (utwór + tagi), a klucze tożsamości, drogie dla Unicode, liczone są raz na wariant — nie
  przenoś ich do pętli po wierszach. Przebieg idzie po CAŁEJ tabeli (odkrycia i serie),
  z `plays NOT INDEXED` — bez tego planer bierze plays_counted_track i jest ~10× wolniej —
  na połączeniu NOMUTEX (db_read_open_exclusive: jeden wątek naraz) i z cache_size 32 MB.
  Dzień ze słuchaniem = ≥ 1 counted. Klucz tożsamości: common/identity.c, wspólny
  z demonem. stats-perf (release, 150 000 wpisów): tydzień ok. 50, rok ok. 95, cały czas
  ok. 105 ms; na baterii o 20–40 % wolniej (próg roku 100 ms wtedy pada).
- Widok statystyk (M11.2–M11.3): stats_logic.c (słupki, napisy dat, bez GTK; test stats-logic),
  stats_model.c (GTask, numer zlecenia, szturchnięcie z app.c po track_changed i STOPPED najwyżej
  co 30 s, tylko przy widocznym widoku), bar_chart.c, stats_view.c (test stats-view).
  Zmiana okresu wpisuje nową treść w TE SAME obiekty na pozycjach: wymiana obiektów
  przebudowuje wiersze GtkListView (+20 ms stylów, rok 160 zamiast 118 ms przy progu 150).
  Rankingi trzymają kolejność przy odświeżeniu, nowa przy map, zmianie okresu i skanie.
  bar_chart i heatmap rysują przez chart_style.c: przestarzały gtk_snapshot_render_background
  z węzłów-wzorców (child-visible FALSE), bo tylko tak kolor, promień i odstęp zostają w CSS.
  Odkrycia (dół strony) wypełnia dopiero apollon_stats_show_found klatkę po wyniku: razem
  z resztą dokładały ok. 35 ms do zmiany okresu. Testy czekają na found_pending.
  Czas zmiany okresu porównuj ze starym kodem na przemian, nie z liczbami z innego dnia.
- Polubione (M12.1): tabela likes (migracja 12), klucz = kanoniczne uri, bez klucza obcego
  jak playlist_items. Strona i eksport czytają je przez playlist_read_get z id
  PLAYLIST_READ_LIKES_ID (−1) — warunek `id > 0` gdziekolwiek w GUI odcina Polubione.
  ApollonPlaylists trzyma je POZA get_list (wybór playlisty ich nie widzi); panel i siatka
  biorą get_pinned. likes_changed idzie przed odpowiedzią i tylko, gdy coś się zmieniło.
- ApollonLikes (likes_model.c): zbiór z bazy + nakładka zmian w toku z numerem na uri.
  Nakładka po sukcesie znika dopiero po odczycie zaczętym PO odpowiedzi, inaczej starszy
  odczyt mignąłby poprzednim stanem. Serca (heart_button.c) biorą model z okna
  (apollon_heart_set_root_likes); nowe okno bez tego wywołania ma serca nieaktywne.
  Serce w wierszu po unbind (uri NULL) celowo zostawia wygląd: przełączanie aktywności przy
  każdym recyklingu przeliczało style i ruszało przejścia w trakcie przewijania.
- Odświeżanie biblioteki (M12.2): platform/folder_watch (zdarzenia) → daemon/watch_logic.c
  (czysta: cisza 5 s, najwyżej 60 s, odkładanie, terminy; zegar jako argument) →
  daemon/library_watch.c (wątek) → scanner_start_auto. APOLLON_LIBRARY_WATCH=off wyłącza
  całość (tak mają testy w add_test_setup); włączają ją scan-auto i ustawienia w apollond-ipc.
  Czekanie nie jest „pracą” skanera, więc nie trzyma demona. Skan w tle milczy, dopóki nie
  znajdzie pracy; `background` (≤ 200 plików) = GUI bez karty, tylko stopka. Pełny skan
  okresowy nie widzi okładki-pliku podmienionej, gdy demon nie działał (audio bez zmian).
- Uchwyt ReadDirectoryChangesW blokuje bezpieczne odłączenie USB, więc folder_watch zamyka go
  po powiadomieniu CM_Register_Notification. Koniec w main: library_stop PRZED
  controller_free — skaner oddaje przeniesione pliki kontrolerowi (controller_rename).
- Przeniesione pliki: scanner.c dobiera pary (rozmiar, długość, tagi), db_tracks_move zmienia
  uri wszędzie naraz. Nowa tabela z uri utworu musi trafić do db_tracks_move.
- Start (M12.3): common/home_query.c (jedna migawka; `today` podaje wywołujący), home_logic.c,
  home_model.c (ApollonHome: listy scalane po obiektach, jedno zlecenie naraz + najwyżej jedno
  kolejne), home_view.c, home_tile.c. Sekcja pod wskaźnikiem albo fokusem (`set_held`) trzyma
  kolejność do wyjścia. Playlisty w „Wróć do” zna tylko GUI ([home] playlists w gui.ini,
  note_playlist w window.c), bo plays nie zapisuje źródła grania. Tydzień: stats_options
  z period_only (tylko wiersze okresu, bez serii i odkryć — te pola są wtedy zerowe).
  Przy pierwszej treści dolne sekcje dochodzą klatkę później (lower_tick): cała strona naraz
  to ok. 85 ms układu. Testy czekają na apollon_home_view_is_lower_pending.
- Wspólne dla Wyników i Startu: album_source.c (menu i przeciąganie albumu z dowolnego
  widżetu), track_lines.c (wiersz utworu z sercem i „…”), ApollonCardRow z set_grid (kafelki
  w kilku rzędach). Nowe okno zaczyna od „home”: test, który potrzebuje siatki, sam ustawia
  widok „albums”.
- Wyłącznik czasowy (M12.4): stan w wątku kontrolera (sleep_* w controller.c), zegar
  z controller_config.clock tylko do niego. Jedna reguła anulowania: publish() widzi stan inny
  niż „gra” → wyłącznik znika (stąd pauza, stop, koniec kolejki). Pauza po zadziałaniu jest
  „parked”, więc nie trzyma demona. Zatrzymanie na granicy to player_set_hold: wątek audio nie
  czyta bufora poza granicę, choć następny jest już przygotowany; potem kontroler robi pauzę
  i player_skip_to_next. player_set_fade mnoży obok głośności i ReplayGain. Testy:
  controller-sleep (ten sam program z --sleep), gapless.
- ApollonSleep (sleep_model.c): jeden na GUI, widżety biorą go z okna (apollon_sleep_set_root,
  jak serca); „changed” przychodzi też przy zmianie napisu odliczania (jeden zegar w modelu).
  Okienko przycisku jest w CSS jego potomkiem — reguły przycisku pisz z „>”
  (sleepbutton > menubutton > button). Skróty okna działają w capture, więc przy fokusie
  w popoverze spacja i Esc muszą zostać dla niego (gui_shortcuts_in_popover).
  Podgląd: APOLLON_TEST_SLEEP_PNG=<katalog> ./build-rel/tests/test_sleep_button.exe.
- Pasek zadań (M12.5): platform/taskbar (GDK, więc platform_gui_sources) + client-gtk/taskbar.c,
  logika w taskbar_logic.c. Przyciski wolno dodać dopiero po TaskbarButtonCreated i za każdym
  razem od nowa (pokazanie schowanego okna, restart explorera); filtr GDK tylko zapisuje
  zdarzenie, COM idzie w idle. AppUserModelID ustawia sobie wyłącznie GUI, przed pierwszym oknem.
- Lista skoków: jump_model.c (GTask, najwyżej co 30 s, zapis tylko przy zmianie). Windows odrzuca
  całą kategorię, gdy jest w niej pozycja usunięta przez użytkownika od ostatniego zapisu —
  stąd [taskbar] hidden w gui.ini. APOLLON_TASKBAR=off (gui_test_env) albo --instance-name
  wyłącza to wszystko, więc build uruchomiony ręcznie bez nich przejmuje listę na swój exe.
- --action=… (launch_action.c): pierwsza kopia trzyma akcję w `pending` do stanu z demona (album
  i playlista także do odczytu biblioteki), najwyżej 30 s. Test: mini-window-action.
- Pliki bez tagów (M12.7): zasada nadrzędna użytkownika — plik z JAKIMKOLWIEK wykonawcą
  (także albumu) lub tytułem nie jest ruszany w żaden sposób (wyjątek: cofnięcie własnego
  zapisu). Czytanie tagów sprawdza też ID3v1 i APEv2 na końcu
  MP3 (tags_tail_has_names; FFmpeg ich nie zgłasza); niepewność = „ma tagi”. Warunek sprawdza skan, tagger tuż
  przed rozpoznaniem i tagger_decide. Teksty pól propozycji porównuj przez identity_key.
- daemon/tagger.c: jeden wątek, blokady `lock` i `db_lock` nigdy naraz, covers_lock przed
  db_lock; reguły bez I/O w tagger_logic.c, zapytania w musicmeta.c, odcisk w fingerprint.c.
  MusicBrainz najwyżej 1 zapytanie/1,1 s. W User-Agencie adres repo dostają MusicBrainz,
  Cover Art Archive i LRCLIB; AcoustID nie.
- Klucze AcoustID: aplikacji w `<config>/keys.ini`, użytkownika tylko w platform/credentials.h
  (nigdy keys.ini, settings, baza, dziennik). Testy podmieniają wpis zmienną
  APOLLON_ACOUSTID_USER_ENTRY, serwery (APOLLON_ACOUSTID_URL, _MUSICBRAINZ_URL, _COVERART_URL)
  i APOLLON_CONFIG_DIR; udawane odpowiedzi: tests/fake_http.c. Ręcznie uruchomiony program
  testu bez tych zmiennych trafiłby do prawdziwych serwerów.
- Zapis tagów (M12.7 B): do plików z muzyką pisze WYŁĄCZNIE daemon/tagwrite.c (TagLib), sam
  odmawia plikowi z tagami. Kolejność: dziennik (tag_writes, synchronous=FULL) → kopia
  obok → weryfikacja przez FFmpeg i porównanie bajtów dźwięku → platform_file_replace z plikiem
  zapasowym → finish → db_write_done. „done” dopiero po usunięciu zapasu: jego nazwę zna
  tylko dziennik. Nowy powód pominięcia = protocol_write_reason + reason_of w tagwriter.c.
- NIGDY nie wołaj taglib_id3v2_set_default_text_encoding: przestawia też tekst ramki APIC na
  UTF-8 i Eksplorator Windows przestaje pokazywać miniaturę. ID3v2.4 z TagLib Eksplorator
  czyta poprawnie (też polskie znaki). TagLib dokłada MP3 ID3v1 na końcu, więc ogon pliku
  od pierwszego bajtu dźwięku idzie z oryginału (audio_region.c).
- daemon/tagwriter.c: własny wątek i połączenie. Zajęty plik czeka w bazie; próby po
  track_changed/state_changed (tagger_file_released) i co minutę, bez trzymania demona.
  Zlecenia ruszają dopiero po tagger_start(). Obserwowanie folderów pomija własny zapis
  (tagger_owns_change: stan pliku równy zapamiętanemu). Koniec w main: tagger_stop PRZED
  library_stop.
- Tagi tylko w bibliotece: tracks.tags_origin = 1 przy untagged = 1; db_track_put nakłada je
  z tag_writes przy każdym skanie. mtime_us = −1 znaczy „przeczytaj od nowa” i nie kasuje propozycji.
- Pliki tylko w chmurze: platform_file_cloud_only() przed KAŻDYM otwarciem w taggerze (atrybutów
  RECALL_* zwykły program nie ustawi, test używa OFFLINE). Sam skaner nadal czyta ich tagi.
- W testach nie szukaj uri przez LIKE '%03%': losowa nazwa katalogu tymczasowego też to miewa.
- Czas zapisu jednego pliku: build-rel/tests/test_tagwrite.exe --time <plik.flac|mp3> <okładka.jpg> (na kopii).
- Plików SQLite nie usunie, więc okładki z %LOCALAPPDATA%\apollon\tagger kasuje sweep_covers
  (po zmianie propozycji, po skanie, przy starcie) — wszystkie, których nie zna żadna propozycja.
- GUI: ApollonProposals (proposals_model.c, jeden w app.c) → untagged_bar, proposals_dialog,
  identify_flow (klucz → zgoda → tagger_identify), ustawienia. Decyzje idą „wolnym” połączeniem
  (sender_send_slow w app.c: polecenie czeka jako linia protokołu, aż ono się otworzy).
  tagger_finished bywa przed odpowiedzią na tagger_identify — stąd licznik `finished`.
  Zrzuty: APOLLON_TEST_PROPOSALS_PNG=<katalog> ./build/tests/test_proposals.exe.
- „Dodano N do Polubionych” liczy `added` z odpowiedzi demona (gui_send.c), nie długość listy.
- gtk_accessible_announce na Windowsie PADA (GTK 4.18: GtkTestATContext nie ma tej funkcji,
  skok pod NULL) na widżecie z ustawioną rolą. W lyrics_view działa tylko dlatego, że
  widok ma rolę domyślną, więc wywołanie nic nie robi — nie dawaj mu roli. Zamiast tego
  aktualizuj opis dostępności.
- Test focus: Tab do wiersza przewija stronę; miejsce i obraz elementu bierz dopiero, gdy
  stanie (settled_bounds, render). Zwężanie całego okna < 900 px w teście daje fatalne
  ostrzeżenie libadwaita „measure GtkRevealer” (każdy widok) — wąski układ sprawdzaj na
  samym widoku w osobnym oknie, jak test_narrow.
- meson … apollon-update-po zapisuje po/*.po z CRLF: przed commitem zamień na LF.
- Paczka (M10.1): wersja tylko w meson.build; pliki dołączone do programu przez
  paths_program_data_dir (<exe>/../share/apollon, testy: APOLLON_DATA_DIR). loaders.cache musi
  kończyć się pustą linią, inaczej GdkPixbuf po cichu gubi ostatni loader (SVG) i ikony są
  „brakiem obrazu”. gtk_icon_theme_has_icon mówi wtedy nadal „jest” — sprawdzaj lookup.
  Nowa ikona symboliczna: check_dist.ps1 sam bierze nazwy z kodu.
- Instalator (M10.3, installer/apollon.iss): AppId stały na zawsze. Nowy wpis poświadczeń, katalog
  danych, klucz rejestru albo skojarzenie plików w programie = dopisz też w deinstalatorze.
  Usuwanie danych próbuj TYLKO wariantem --test-variant (nazwy apollon-proba): {userappdata}
  i {localappdata} nie dają się przekierować zmienną, a na tym komputerze są prawdziwe dane.
  W [Code] komentarz { … } kończy się na pierwszym „}”, więc {app} w komentarzu tylko po „//”.
  Zamykanie: najpierw okno, potem demon (okno uruchomiłoby go od nowa). Toast nieznanego AUMID też
  trafia do historii; o rejestracji świadczy dopiero klucz Notifications\Settings.
- --package-only bierze paczkę z dist/ taką, jaka leży: po zmianie kodu najpierw make_dist.py, inaczej
  próba instalatora sprawdza stary program.
- Katalogi danych: tylko common/paths.c (M10.4). portable.ini obok bin → <program>/data i osobne nazwy
  kanału oraz jednej kopii (paths_ipc_name); nie składaj ścieżek z g_get_user_*_dir gdzie indziej. Test: paths.
- Pliki z wiersza poleceń (M10.4, client-gtk/open_files.c): druga kopia wysyła „open <ścieżki %XX>”.
  Eksplorator uruchamia proces na każdy zaznaczony plik, więc app.c zbiera prośby 300 ms (queue_open).
  Nowy format audio = open_files_is_audio (test open-files porównuje z decoder_supports) + skojarzenie w .iss.
- MIN/MAX/CLAMP z GLib liczą argument dwa razy: losowania i wywołania ze skutkami poza makrem.
- ninja -C build bez celu nie generuje plików audio testów: dodaj meson-test-prereq albo
  użyj meson test bez --no-rebuild.
- Gałąź na każdy krok (m2-protokol-ipc itd.), commity po polsku: "M2.1: ...".

## Koniec zadania
- Testy: w trakcie i na końcu zadania tylko te, które dotyczą zmienionego miejsca
  (meson test -C build <nazwy>). Pełny zestaw i pomiary czasu wyłącznie na polecenie
  użytkownika; w podsumowaniu napisz, czego nie uruchamiano.
- Na końcu każdego kroku (gałąź mX.Y) sam przebuduj build-rel (meson compile -C build-rel).
  Najpierw sprawdź, czy apollon.exe albo apollond.exe nie działa: program użytkownika zostaw,
  tylko powiedz, że blokuje przebudowę.
- Pokaż komendę i wynik meson test.
- Wypisz, co trzeba sprawdzić ręcznie (słuchem albo w oknie GUI).
