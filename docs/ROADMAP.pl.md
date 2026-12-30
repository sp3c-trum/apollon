# apollon — roadmapa

[English](ROADMAP.md) · **Polski**

Checklista kroków ze `docs/SPEC.md`. Pracuj tylko nad bieżącym krokiem i odhacz go po skończeniu.

## M0 — Przygotowanie i szkielet

- [x] 1. Struktura katalogów, `meson.build`, `.clang-format`, `.gitignore`.
- [x] 2. `docs/ROADMAP.md` z checklistą kroków (Claude odhacza w nim postęp).
- [x] 3. Minimalne `apollond` i `apollonctl`, które wypisują wersję, plus jeden test.
- [x] 4. yyjson jako subprojekt Meson (wrap), żeby nie zależeć od pakietu systemowego.

## M1 — Odtwarzanie z terminala

- [x] 1. Interfejs dekodera (`decoder.h`: otwarcie, odczyt ramek, przewijanie, format) i dekoder FLAC na libFLAC. Test dekodujący wygenerowany plik.
- [x] 2. Dekoder MP3 na libmpg123 za tym samym interfejsem.
- [x] 3. Ring buffer lock-free (jeden producent, jeden konsument) z testami, także wielowątkowym.
- [x] 4. Wyjście audio na miniaudio (WASAPI) za interfejsem `output.h` oraz wyjście „null” do testów.
- [x] 5. Wątek dekodujący: dekoder → ring buffer → wyjście. Pauza, wznowienie, przewijanie.
- [x] 6. Otwieranie plików przez GLib (ścieżki UTF-8), sprawdzone na pliku z polskimi znakami w nazwie.

## M2 — Demon, IPC i kolejka

- [x] 1. Protokół w `common/protocol.h` i opis w `docs/PROTOCOL.md`. Polecenia: hello, play, pause, resume, stop, next, prev, seek, set_volume, queue_add, queue_clear, status, quit. Zdarzenia: state_changed, track_changed, position, volume_changed.
- [x] 2. Serwer IPC: transport w warstwie platformowej (`platform/ipc.h`; na Windowsie named pipe `\\.\pipe\apollon-<nazwa użytkownika>`, tylko dla bieżącego użytkownika), sesje w `daemon/ipc_server.c` (wątek czytający i piszący na każdego klienta), jedna instancja, reguły zakończenia demona w `daemon/lifecycle.c`.
- [x] 3. Kolejka i stan odtwarzania w kontrolerze (`daemon/controller.c`: jeden wątek-właściciel stanu, polecenia przez kolejkę komunikatów; `daemon/queue.c`; głośność z rampą w `player`; licznik przesłuchanego czasu utworu dla M3.6).
- [x] 4. `apollonctl` z poleceniami `play`, `add`, `pause`, `resume`, `stop`, `next`, `prev`, `seek` (także względny), `volume`, `status`, `quit` oraz `watch` (wypisuje zdarzenia na żywo); sam uruchamia apollond przy `play`, `add` i `watch`.
- [x] 5. Gapless: następny utwór otwierany i buforowany przed końcem bieżącego (ta sama częstotliwość i liczba kanałów; inaczej przejście z ponownym otwarciem wyjścia).
- [x] 6. apollond budowany jako program bez okna konsoli; apollonctl jako zwykły program konsolowy. Dziennik w `%LOCALAPPDATA%\apollon\logs` z rotacją, `--console` do debugowania.
- [x] 7. Test integracyjny: uruchamia demona z wyjściem „null” i steruje nim przez apollonctl.

## M3 — Biblioteka

- [x] 1. Schemat SQLite z migracjami (tabela `schema_version`).
- [x] 2. Skaner w osobnym wątku: rekurencyjny przegląd katalogu muzyki, tagi i okładki przez libavformat.
  - [x] Moduł tagów `daemon/tags.c` (ścieżka → metadane, bez bazy i wątków).
  - [x] Skaner `daemon/scanner.c` (własny wątek i połączenie z bazą, paczki w transakcjach, przerywanie) i polecenia `library_*` w protokole (`daemon/library.c`, `apollonctl library`).
- [x] 3. Ponowny skan obejmuje tylko zmienione pliki (mtime) i usuwa zniknięte.
- [x] 4. Okładki: osadzone albo z pliku w katalogu albumu, deduplikacja po SHA-1, miniatury 256/512/1024 w `%LOCALAPPDATA%\apollon\covers\` (`daemon/covers.c`, FFmpeg), okładka albumu z pierwszego utworu (migracja 2).
- [x] 5. Indeks FTS5 i polecenia `apollonctl scan` oraz `apollonctl search`.
  - [x] `apollonctl scan` (z paskiem postępu) — razem z krokiem 3.
- [x] 6. Historia odsłuchań: tabela `plays` zapisywana przez kontroler przy końcu, pominięciu albo zatrzymaniu utworu. Zbieranie rusza już teraz, żeby przy budowie widoku statystyk w M11 była historia z wielu miesięcy.

## M4 — GUI: okno, biblioteka, odtwarzanie

Zanim zaczniesz: makiety głównego okna w `docs/mockups/`.

- [x] 1. Szkielet AdwApplication, klient IPC w pętli GLib, automatyczne uruchomienie demona, gdy nie działa.
- [x] 2. Arkusz `client-gtk/data/style.css` od pierwszego dnia: w C tylko klasy CSS, żeby motywy z M7 działały bez przeróbek. (Razem z układem okna, panelem bocznym, szkieletem paska, poświatą i gui.ini.)
- [x] 3. Pasek boczny (Albumy, Wykonawcy, Utwory, Playlisty) i siatka albumów (GtkGridView) z miniaturami. (Pasek boczny był w kroku 2; tu: odczyt biblioteki, modele, siatka z okładkami, stan pusty, dodawanie folderu i skan, polecenia `queue_replace` i `library_scan_cancel`.)
- [x] 4. Widok albumu i lista utworów (GtkColumnView) z sortowaniem po kolumnach. (Także: nawigacja AdwNavigationView w Albumach i Wykonawcach, siatka Wykonawców z sortowaniami, strona wykonawcy, filtr Utworów, stany wiersza „gra teraz”, Losowo i Dodaj do kolejki.)
- [x] 5. Dolny pasek odtwarzania: okładka, tytuł, przyciski, suwak pozycji, głośność. (Także: stan wyłącznie z demona, pasek offline bez połączenia, skróty spacja / Ctrl+←→ / Ctrl+F, Wycisz z zapamiętaniem w gui.ini, przenikanie poświaty przy zmianie utworu, krzywa głośności (volume/100)³ w demonie. Losowo i Powtarzaj czekają nieaktywne na tryby w demonie; przycisk kolejki — M4.6.)
- [x] 6. Widok „Teraz odtwarzane” z dużą okładką. (Także: polecenie `queue_list` stronicowane z limitem bajtów strony i zdarzenie `queue_changed` z `queue_version`; panel kolejki TERAZ / DALEJ z dwuklikiem → `play {index}`; sterowanie wspólne z paskiem (ApollonPlaybackControls); mocniejsza poświata i scrim; Esc / Zwiń / Ctrl+F. Przełącznik Tekst nieaktywny do M8.)
- [x] 7. Płynność GUI (≥ 45 fps przy przewijaniu i animacjach, na prośbę użytkownika po M4.6): pomiar klatek (APOLLON_FRAME_STATS, gui-frames-perf), karty i tabela bez przeliczania układu przy przewijaniu, wygładzone kółko myszy, słupki „gra teraz” bez layoutu, automatyczny budżet okładek, czarna ramka okna (region), kropka między wykonawcą a rokiem w widoku albumu. Wyniki: docs/M4 cycle.md „Płynność GUI”.
- [x] 8. Halo grającego albumu i szybki start GUI (na prośbę użytkownika po M4.7): plakietka „Teraz gra” zastąpiona „halo z płyty” (ApollonHalo), demon startuje razem z GUI (handle_local_options), gotowość demona przez nazwane zdarzenie zamiast odpytywania, karencja startu 15 s w cyklu życia, skaner i historia bez migracji (db_open_current), fonty bez rejestracji w czasie działania (Inter jako font systemowy, zapas Segoe UI Variable), klucze sortowania w wątku odczytu, jedno scalenie biblioteki na start, Wykonawcy i Utwory podpinane przy pierwszym pokazaniu. Start do pierwszej klatki z biblioteką: ~10 s → ~2,5 s. Wyniki: docs/M4 cycle.md „Start GUI”.

## M5 — Integracja z Windowsem i miniodtwarzacz

- [x] 1. Globalne klawisze multimedialne: odtwórz/pauza, następny, poprzedni. Zrobione razem z krokiem 2: klawisze kieruje do apollona sam Windows przez sesję SMTC, bez hooków i RegisterHotKey.
- [x] 2. SMTC: apollon w windowsowej nakładce multimediów, z tytułem i okładką. Rozstrzygnięcie: surowe COM/WinRT w C (nagłówki mingw-w64 mają interfejsy C), w demonie (ukryte okno + GetForWindow), więc działa bez okna GUI. Przy okazji z M10: VERSIONINFO i ikona w apollond, apollon i apollonctl.
- [x] 3. Miniodtwarzacz jako tryb klienta: `apollon --mini`, małe okno z okładką i przyciskami. Drugie okno w procesie apollon (ApollonMiniWindow), przełączanie Ctrl+M i przyciskiem paska; `--mini` bez odczytu biblioteki (start ~0,7 s szybszy niż główne okno).
- [x] 4. Powiadomienie systemowe przy zmianie utworu (do wyłączenia w ustawieniach). Toast przez surowe WinRT w C w GUI (GNotification z GLib ma na Windowsie tylko zaślepkę); AppUserModelID rejestrowany w HKCU przy pierwszym powiadomieniu. Tylko bez fokusu na oknach apollona i nie po kliknięciu w apollonie; `[notifications] enabled` w gui.ini (przełącznik w ustawieniach: M7).

## M6 — Playlisty, kolejka i wyszukiwanie

- [x] 1. Playlisty w demonie: tabele w bazie (migracja 6), polecenia IPC do ich edycji, zdarzenie `playlists_changed`, `apollonctl playlist`. Playlisty trzymają URI (pozycja bez pliku w bibliotece jest niedostępna i wraca sama po skanie); demon sprowadza URI `local:` do postaci kanonicznej skanera (`common/uri.c`), także w `queue_add`/`queue_replace`.
- [x] 2. Kolejka w demonie: wstawianie w dowolne miejsce, „odtwórz następne”, usuwanie i przestawianie pozycji oraz zapamiętanie kolejki po restarcie. Polecenia `queue_insert`, `queue_play_next`, `queue_remove`, `queue_move` (gapless zawsze zgodny z kolejką), `apollonctl queue`; kolejka w bazie (migracja 7), po starcie w pauzie na zapamiętanym miejscu.
- [x] 3. Playlisty w GUI, widok jak w Spotify: nagłówek z mozaiką okładek, lista utworów, zmiana kolejności przeciąganiem. Panel z listą playlist i „+”, widok Playlisty (siatka kart), strona playlisty (zmiana nazwy w miejscu, Odtwórz/Losowo, usuwanie z potwierdzeniem), niedostępne pozycje wyszarzone, przeciąganie z linią wstawienia i autoprzewijaniem, Alt+↑/↓, Delete.
- [x] 4. Menu kontekstowe utworu i albumu: dodaj do playlisty, odtwórz następne, dodaj do kolejki. Jedno menu (prawy klik, Shift+F10, klawisz Menu, „…” w wierszu) w albumie, Utworach, playliście, kolejce i na karcie albumu; zaznaczanie wielu (Ctrl/Shift+klik, Ctrl+A); przeciąganie utworów i albumów na playlistę w panelu (własny typ `ApollonTrackDrag`); podmenu 10 ostatnio zmienianych playlist + „Nowa playlista…” + „Wszystkie playlisty…” (dialog z szukaniem); dialog duplikatów; toasty z liczebnikami; długie listy uri dzielone na części < 768 KiB (`gui_send_uris`, także „Odtwórz album”).
- [x] 5. Panel kolejki z możliwością przestawiania. Prawa kolumna okna (przycisk w pasku, Ctrl+Q; wyjście Ctrl+Shift+Q; stan w gui.ini; < 1180 px nakładka), ten sam `ApollonQueuePanel` co w „Teraz odtwarzane” na jednym `ApollonQueue`; sekcje „Następne w kolejce” / „Dalej” (pole `next` w `queue_list`); przeciąganie, Alt+↑/↓, Delete, „Usuń z kolejki”, „Wyczyść” z „Cofnij”; upuszczanie z biblioteki = `queue_insert`; strażnik `queue_version` w `queue_insert`/`queue_remove`/`queue_move` (`conflict`), `queue_remove` zakresem `from`/`count`.
- [x] 6. Globalne wyszukiwanie ze skrótem klawiszowym i wynikami na żywo. Pole w panelu (Ctrl+F) otwiera widok „Wyniki” (Esc wraca, stosy nawigacji nietknięte): najlepszy wynik, 5 utworów z „Pokaż wszystkie”, rząd albumów, rząd wykonawców, playlisty, „Brak wyników dla „…””. `search_all()` w `common/search.c`: jedna migawka, tiery dokładne > początek słowa > środek słowa (od 3 znaków), remis → odsłuchania; wielowyrazowe na całym utworze („radiohead creep”). GTask z numerem zlecenia, opóźnienie 100 ms, Enter gra wynik pełnej frazy; ↓/↑ między polem a wynikami, menu kontekstowe i przeciąganie z wyników; odświeżenie po skanie i zmianie playlist bez utraty fokusu. < 50 ms na 20 000 utworów (search-perf).
- [x] 7. Import i eksport playlist M3U. `common/m3u.c`: M3U8 (UTF-8, BOM), stare .m3u w CP1250, UTF-16 z BOM; `#EXTINF`, `#PLAYLIST`, ścieżki bezwzględne, względne, z \ i /, `file:///`; adresy http(s) pominięte i policzone. Import z panelu i przez upuszczenie pliku na okno (playlist_create + playlist_add, toast z podsumowaniem); pliki spoza biblioteki grają jako „poza biblioteką” (sprawdzenie dysku w `playlist_read`), brakujące są niedostępne. Eksport z „…” playlisty: ścieżki względne albo bezwzględne, `#EXTINF` z biblioteki, domyślna nazwa pliku bez znaków zabronionych w Windowsie.
- [x] 8. Własna okładka playlisty (na prośbę użytkownika po M7): klik w okładkę albo „…” → „Zmień okładkę…” (JPEG, PNG), „Usuń własną okładkę” przywraca mozaikę. Polecenie `playlist_set_cover`, `playlists.cover_id` (migracja 9), miniatury jak okładki utworów; widać ją w panelu, na kartach, w wynikach wyszukiwania i na stronie playlisty.

## M7 — Motywy i dopracowany wygląd

- [x] 1. System motywów: pliki CSS w `%APPDATA%\apollon\themes\`, wybór w ustawieniach, przeładowanie bez restartu. Motyw = plik CSS z nagłówkiem (name, author, base, dynamic_accent) nadpisujący tokeny; tokeny rozdzielone na role (play_bg, focus_ring, scrim_cover/scrim_view, krycia poświaty…), literały kolorów tylko w bloku tokenów (audyt w teście), zmienne libadwaita z tokenów. Wbudowany Ciemny (`data/themes/ciemny.css`), własne z katalogu z GFileMonitor (przeładowanie po 300 ms, błąd = toast z linią i poprzednia wersja), `[appearance] theme` w gui.ini, `apollon --theme` i `app.set-theme`; po zmianie akcent z okładki dopasowany do nowych teł bez ponownej analizy. Wybór w oknie ustawień — M7.6. docs/THEMES.md.
- [x] 2. Kolor akcentu z okładki albumu (kolor dominujący, z kontrolą kontrastu tekstu). `client-gtk/cover_colors.c` (bez GTK): próbka miniatury 256 w OKLab bez prawie białych, prawie czarnych i szarych pikseli, k-means na 6 klastrów; akcent = udział × nasycenie, glow_2 = klaster o odcieniu innym o ≥ 60° (albo akcent przesunięty o 60°). Jasność akcentu dopasowana w OKLab przy stałym odcieniu do kontrastu ≥ 4,5:1 z tłami motywu (odczytanymi z arkusza, nie stałymi), on_accent czarny/biały; okładka szara → akcent motywu. `ApollonCoverTheme` (wątek tła, LRU 64 po hashu okładki) zmienia dostawcę CSS raz na zmianę kolorów; poświata przenika 600 ms z zamrożonymi starymi kolorami (`glow > .previous`), tylko gdy kolory się różnią. Pauza/stop zostawiają kolory, mini dostaje te same. `[appearance] dynamic_accent` w gui.ini.
- [x] 3. Rozmyta okładka jako tło widoku „Teraz odtwarzane”. Miniatura zmniejszona do 48 px i rozmyta raz (box blur 3×, CPU, w tym samym zadaniu co paleta), jasność stonowana do tła motywu; `ApollonBackdrop` rozciąga ją z filtrem liniowym pod scrimem, przenikanie 600 ms, bez filtra blur GSK.
- [x] 4. Animacje przejść między widokami i efekty najechania. Okładka z paska rośnie do dużej przy otwarciu „Teraz odtwarzane” (250 ms, `ApollonCoverFlight` + `ApollonPageFade`), najechania 150 ms (audyt w teście gtk-css), jeden styl stanów pustych (`ApollonEmptyState`), pierścień fokusu na każdym elemencie (test `focus`), przegląd zgodności z makietami w trzech motywach.
- [x] 5. Kilka wbudowanych motywów, np. ciemny, jasny i czarny OLED. Jasny (`data/themes/jasny.css`, akcent domyślny ciemny bursztyn #954B00) i Czarny OLED (`oled.css`) w GResource, Automatyczny (`auto`) = Ciemny/Jasny wg trybu Windows na żywo (AdwStyleManager:dark przy color-scheme DEFAULT, bez kodu platform/). Test theme-contrast liczy progi WCAG z wartości w plikach motywów; arkusze zrzutów robi `tests/theme_shots.c`. Tabela wartości w DESIGN §2.
- [x] 6. Okno ustawień libadwaita. `AdwPreferencesDialog` (Ctrl+, i przycisk na dole panelu bocznego): Wygląd (miniatury motywów z tokenów, kolory z okładki, animacje wg Windows), Biblioteka (foldery, skan), Odtwarzanie, Powiadomienia, Skróty (z tabeli `shortcuts.c`, która je rejestruje), O programie (licencje z docs/THIRD_PARTY.md). Ustawienia demona: `settings_get` / `settings_set`, `audio_devices`, `settings_changed` (migracja 8) — próg „Poprzedni”, pamięć kolejki, urządzenie wyjściowe przełączane w trakcie grania; zniknięcie urządzenia = domyślne systemu.

## M8 — Teksty i ReplayGain

- [x] 1. Parser plików .lrc i odczyt tagu LYRICS. Bez GUI. `common/lrc.c` (powtórzone znaczniki, offset, znaczniki słów zachowane w strukturze, kodowania wspólne z M3U: `common/text_encoding.c`); demon czyta tekst na żądanie, nie skaner (`daemon/lyrics.c`: `.lrc` obok utworu, potem `LYRICS` / `UNSYNCEDLYRICS` / USLT, LRU 32 utworów unieważniane zmianą plików); polecenie `lyrics_get`, `apollonctl lyrics`. ID3 SYLT pominięte.
- [x] 2. Widok tekstu przewijany w rytm utworu; kliknięcie linii przewija utwór w to miejsce. Panel „Tekst” w „Teraz odtwarzane” (`lyrics_view.c`, wybór w gui.ini) i przycisk na pasku; zegar między zdarzeniami position i wybór linii bez GTK (`lyrics_logic.c`), pobieranie i pamięć (`lyrics_fetch.c`), korekta ±0,5 s per utwór (`lyrics_offsets.c`, `lyrics-offsets.tsv`). `lyrics_get` idzie drugim, „wolnym” połączeniem GUI (ipc_async z rolą transient, bez zdarzeń, otwierane leniwie przy pierwszym tekście, zamykane przy rozłączeniu głównego) — inaczej uśpiony albo sieciowy dysk wstrzymałby pauzę i `next`; z tego samego połączenia skorzysta M8.4.
- [x] 3. ReplayGain z tagów, w trybie utworu i albumu. Tryby `off` / `track` / `album` / `auto` (domyślny: album, gdy sąsiad w kolejce jest z tego samego), przedwzmocnienie, osobne wzmocnienie plików bez tagów i ograniczenie poziomem szczytowym (`daemon/replaygain.c`); zmiana między utworami dokładnie na granicy, zmiana ustawień od razu (`player_set_gains`); `replaygain_db` / `replaygain_mode` w `track`, zdarzenie `replaygain_changed`; migracja 10 i jednorazowy ponowny odczyt samych tagów ReplayGain. ReplayGain w APEv2 i nagłówku LAME pominięty.
- [x] 4. Opcjonalnie: pobieranie brakujących tekstów z LRCLIB z zapisem w cache. Domyślnie włączone (`lyrics_online`, od poprawek po M11.3; demon pobiera po 2 s grania, bez otwierania panelu; `lyrics_save_lrc` zapisuje też `.lrc`), a przycisk w panelu tekstu działa zawsze. `daemon/http.c` (libcurl, własny wątek; użyje go też M9) i `daemon/lrclib.c`: samo dokładne `/api/get`, najwyżej raz na odtworzenie i 2 s po zmianie utworu, 429/503 z `Retry-After`, „nie ma” pamiętane 14 dni, pamięć w `%LOCALAPPDATA%\apollon\lyrics`. Zdarzenie `lyrics_changed`, polecenie `lyrics_save` (nigdy nie nadpisuje), `apollonctl lyrics --online`.
- [x] 5. Tryby Losowo i Powtarzaj (wyłączone / wszystko / jeden utwór) w demonie, `apollonctl` (`shuffle`, `repeat`), nakładce Windows i GUI (pasek, „Teraz odtwarzane”, miniodtwarzacz, Ctrl+S / Ctrl+R). Tasowanie zmienia kolejkę, a demon pamięta pierwotną kolejność: wyłączenie ją oddaje, „Następne w kolejce” gra przed resztą. Powtórzenia i nowy obieg bez przerwy, każde jako osobne odsłuchanie. Polecenia `set_shuffle` i `set_repeat`, zdarzenie `modes_changed`, `"shuffle"` w `queue_replace` (przycisk „Losowo” albumu i playlisty) i `"mix"` w `queue_insert`; migracja 11, tryby wracają po restarcie.

## M9 — Serwer sieciowy (Subsonic)

- [ ] 1. Interfejs źródła wydzielony tak, by `local` było tylko jedną z implementacji.
- [ ] 2. Klient API OpenSubsonic: logowanie, przeglądanie, wyszukiwanie, strumień. libcurl (`daemon/http.c`, M8.4) i `platform/credentials.h` na hasła (M12.7) już są.
- [ ] 3. Strumieniowanie FLAC z buforowaniem, dekodowane tak samo jak pliki lokalne.
- [ ] 4. Utwory z serwera na tych samych playlistach co lokalne.
- [ ] 5. Konfiguracja serwerów w ustawieniach.

## M10 — Instalator dla Windows (0.9.0, zrobione)

- [x] 1. Skrypt, który zbiera apollon.exe, apollond.exe i apollonctl.exe razem ze wszystkimi potrzebnymi DLL z MSYS2 (GTK, GLib, FFmpeg) oraz zasobami GTK (ikony, schematy). Pierwszą wersję zrób już po M4. (M10.1: `tools/make_dist.py`, `tools/check_dist.ps1`, docs/RELEASE.md; wersja 0.9.0.)
- [x] 2. Ikona aplikacji i informacje o wersji w plikach .exe. (Zrobione w M5.1.)
- [x] 3. Instalator (np. Inno Setup) ze skrótem w menu Start i deinstalatorem. Instalator instaluje Inter (third_party/inter) dla bieżącego użytkownika: plik w %LOCALAPPDATA%\Microsoft\Windows\Fonts i wpis w HKCU\Software\Microsoft\Windows NT\CurrentVersion\Fonts; deinstalator usuwa oba. Aplikacja sama fontów nie instaluje (docs/M4 cycle.md „Start GUI”). Skrót w menu Start musi mieć AppUserModelID `io.github.sp3c_trum.Apollon` (Inno Setup: `AppUserModelID` w [Icons]), inaczej przypięta ikona i okno to dwie pozycje na pasku zadań; deinstalator usuwa też listę skoków (`platform_jump_list_delete`). (M10.3: `installer/apollon.iss`, `tools/make_installer.py`, `tools/check_installer.py`, `tools/test_installer.ps1`, docs/RELEASE.md. Inter tylko, gdy go nie było; bez podpisu cyfrowego.)
- [x] 1a. Katalogi tłumaczeń GTK 4 i libadwaita dla polskiego: `share/locale/pl/LC_MESSAGES/gtk40.mo` i `libadwaita.mo` obok `apollon.mo` (dla `en` nic: angielski jest wbudowany). Bez nich okna wyboru plików i przyciski GTK są po angielsku także w polskim apollonie. Sprawdzone w M12.8: GTK szuka katalogu względem swojej DLL i w buildzie wczytuje go z MSYS2; libadwaita ma na sztywno `/clang64/share/locale`, więc apollon kieruje ją do katalogu GTK (`platform_bind_library_catalogs`, test settings-dialog).
- [x] 3a. Klucz aplikacji AcoustID (M12.7): paczka ma go w `share/apollon/keys.ini` (`make_dist.py --acoustid-keys`, M10.1), więc instalator tylko kopiuje plik. Deinstalator pyta o usunięcie wpisu `apollon/acoustid-user` z Menedżera poświadczeń. (M10.3: razem z resztą danych, jednym pytaniem.)
- [x] 4. Opcjonalnie: wersja przenośna w ZIP i skojarzenie plików .flac i .mp3 (usuwa je potem deinstalator: `installer/apollon.iss`). (M10.4: `apollon <plik, folder, playlista>…`, upuszczanie audio na okno, „Otwórz za pomocą” bez przejmowania domyślnej aplikacji, `portable.ini` i `common/paths.c`, `tools/check_portable.ps1`; docs/RELEASE.md.)
- [x] 5. Wydanie 0.9.0: `CHANGELOG.md`, pełny przebieg z docs/RELEASE.md, README z instalacją i zrzutami w obu motywach. (M10.5.)
- [x] 1b. Licencje przed publicznym wydaniem: FFmpeg z MSYS2 zostaje, więc paczki podlegają jako całość GPL-3.0; komplet tekstów licencji i adresy źródeł w `share/licenses`. (docs/THIRD_PARTY.pl.md.)

## M11 — Statystyki i podsumowanie roku

- [x] 1. Moduł zapytań statystycznych z testami na wygenerowanej historii: łączny czas słuchania, top utwory, albumy i wykonawcy, w dowolnym okresie (tydzień, miesiąc, rok, cały czas). (common/stats, `apollonctl stats`, tests/gen_plays; definicje: DATABASE.md „Statystyki”.)
- [x] 2. Widok „Statystyki” w GUI: wybór okresu, liczniki, rankingi z okładkami, wykres czasu słuchania w kolejnych dniach. (client-gtk/stats_view, stats_model, stats_logic, bar_chart; DESIGN.md §7 „Statystyki”.)
- [x] 3. Mapa nawyków: w które dni tygodnia i o których godzinach słuchasz najwięcej. (common/stats, client-gtk/heatmap; DESIGN.md §6 „Mapa nawyków”.)
- [x] 4. Odkrycia: utwory i wykonawcy słuchani po raz pierwszy w danym okresie, najdłuższa seria dni ze słuchaniem. (Definicje: DATABASE.md „Statystyki”.)

(Podsumowanie roku, eksport i import ze Spotify: sekcja „Po 0.9”, M11.4–M11.6.)

## M12 — Szlif i codzienna wygoda

- [x] 0. Poprawki po M8 (po używaniu): demon sam pobiera brakujący tekst, `lyrics_save_lrc`, „Odtwórz” przy włączonym Losowo od losowego utworu, stały rozmiar okładek w nagłówkach.
- [x] 1. Polubione utwory: tabela `likes`, polecenia `like_add` / `like_remove`, serce przy utworach i w sterowaniu, Ctrl+L, playlista „Polubione”.
- [x] 2. Obserwowanie folderów z muzyką: nowe, zmienione i usunięte pliki trafiają do biblioteki bez ręcznego skanu. Do tego rozpoznawanie przeniesionych plików: plik zniknął z jednej ścieżki i pojawił się w innej (w tym samym skanie albo oknie obserwowania) z tym samym rozmiarem i tagami/odciskiem → aktualizacja URI w `likes`, `playlist_items` i `queue_items` i `plays` zamiast niedostępnej pozycji.
- [x] 3. Strona startowa: „Wróć do”, ostatnio dodane, tydzień, dawno niesłuchane i polubione; ustawienie „Widok startowy”.
- [x] 4. Wyłącznik czasowy i „Zatrzymaj po bieżącym”: `sleep_set` / `sleep_cancel` w demonie, `apollonctl sleep`, księżyc w „Teraz odtwarzane” (do wyłączenia w ustawieniach), Ctrl+T, ustawienie „Po wyłączniku zamknij apollona”.
- [x] 5. Pasek zadań Windows: przyciski pod miniaturą, postęp na ikonie (do wyłączenia w ustawieniach), lista skoków z ostatnio odtwarzanymi i zadaniami, `apollon --action=…`. (platform/taskbar, platform/jump_list; DESIGN.md §7.)
- [x] 6. Skróty klawiszowe: głośność, wyciszenie, przewijanie, widoki, „Teraz odtwarzane”, przejście do grającego (Ctrl+J), wstecz (Alt+←), nowa playlista i zmiana nazwy, ściąga (`?`, F1). Wszystko z tabeli `shortcuts.c`, lista w README.
- [x] 7. Rozpoznawanie i tagowanie plików bez tagów.
  - [x] Część A: skaner oznacza pliki bez tagów, demon rozpoznaje je po zgodzie (Chromaprint, AcoustID, MusicBrainz, Cover Art Archive, zapas z nazwy pliku), a propozycje czekają w `tag_proposals`. Pasek, okno przeglądu z poprawkami i klucz AcoustID w ustawieniach. Pliki się nie zmieniają. `platform/credentials.h` (Menedżer poświadczeń) powstał tu zamiast w M9.
  - [x] Część B: zapis przyjętych propozycji do plików (TagLib): kopia, sprawdzenie, podmiana, dziennik w `tag_writes`, „Cofnij ostatnie tagowanie”, zajęty plik czeka, „Zapisuj tagi do plików” (wyłączone albo plik tylko do odczytu → tagi w bibliotece).
- [x] 8. Wersja angielska i język wg systemu: polskie teksty źródłowe + `po/en.po`, Ustawienia → Wygląd → „Język” (Automatyczny, Polski, English) z ponownym uruchomieniem bez przerwy w graniu (`client_handover`), formaty liczb i dat według języka, błędy demona tłumaczone po kodzie (`common/error_text.c`), `apollonctl` w obu językach. (DESIGN.md §11.)
- [x] 9. Opus (`.opus`): odtwarzanie bez przerw, skanowanie, tagi, okładki i głośność z tagów R128. Rozpoznane tagi trafiają tylko do biblioteki; zapis do plików Ogg na później.

## Po 0.9

### Pomysły na 1.0

Propozycje, jeszcze bez decyzji:

- [ ] Serwery Subsonic i Navidrome (M9).
- [ ] Podpis cyfrowy programów i instalatora (`SIGN_COMMAND` jest gotowe), żeby zniknęło ostrzeżenie SmartScreen.
- [ ] Informacja o nowej wersji, tylko za zgodą, bo to kolejne połączenie z siecią.
- [ ] Automatyczna kopia bazy i zrzuty pamięci przy awarii (niżej), zanim z programu skorzysta więcej osób.
- [ ] Szybsze wczytanie długiej kolejki: 3000 utworów to 780 ms, w M4.8 było 172 ms (docs/RELEASE.pl.md „Pomiary”).
- [ ] Okrojony własny FFmpeg (LGPL): mniejsza paczka i bez GPL.
- [ ] Próba na czystym Windowsie 10 i 11 oraz z czytnikiem ekranu.

### Później

Bez ustalonej kolejności; każdy punkt dostanie własny krok, gdy przyjdzie jego pora.

- [ ] Discord Rich Presence.
- [ ] Scrobbling Last.fm.
- [ ] M11.4. Podsumowanie roku: animowany ciąg kart w stylu Wrapped, z możliwością zapisania kart jako obrazów PNG.
- [ ] M11.5. Eksport statystyk i historii do JSON i CSV z okna ustawień.
- [ ] M11.6. Opcjonalnie: import historii ze Spotify (plik „Extended streaming history” z ustawień prywatności Spotify), dopasowanie do utworów z biblioteki po tytule i wykonawcy; wiersze bez dopasowania zostają z samymi tagami.
- [ ] Automatyczna kopia bazy.
- [ ] Zasobnik systemowy i zamykanie do zasobnika.
- [ ] Okno „Właściwości utworu”.
- [x] Granie plików upuszczonych z Eksploratora. (M10.4.)
- [ ] Zrzuty pamięci przy awarii.
