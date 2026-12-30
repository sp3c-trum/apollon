# apollon — raport z cyklu M2 i aktualna specyfikacja techniczna

[English](M2%20cycle.md) · **Polski**

Stan na 2026-12-09, commit `abb536f` (gałąź `main`).

Ten dokument opisuje, **co faktycznie jest w repozytorium** po zamknięciu M2:
jak przebiegła praca, jakie API mają moduły, co jest przetestowane, a co nie.
Uzupełnia `docs/M0 cycle.md` (M0–M1): rzeczy, które od tamtej pory się nie
zmieniły (dekodery, ring buffer, wyjście audio, `platform/file.h`), opisuje tamten
raport; tu są tylko zmiany i nowe moduły. Protokół IPC opisuje `docs/PROTOCOL.md`,
plan — `docs/ROADMAP.md`, zasady pracy — `CLAUDE.md`.

---

## 1. Stan w skrócie

| | |
| --- | --- |
| Zrobione | M0 (4/4), M1 (6/6), M2 (7/7 kroków) |
| Następny krok | M3.1 — schemat SQLite z migracjami (tabela `schema_version`) |
| Build | zero ostrzeżeń przy `-Wall -Wextra -Wpedantic -Werror` |
| Testy | 24/24 OK pod ASan + UBSan |
| Kod | 83 pliki w repozytorium, ok. 17 800 linii C (z testami) |
| Gałęzie | `main` lokalnie zawiera wszystko; `origin/main` stoi na `1aefac1` (nic nie wypchnięte) |

Co program dziś umie:

- **`apollond`** to demon bez okna konsoli. Słucha na named pipe
  `\\.\pipe\apollon-<użytkownik>`, trzyma kolejkę, gra FLAC i MP3 bez przerw
  między utworami w tym samym formacie, reguluje głośność, rozgłasza zdarzenia
  i sam kończy pracę według czterech reguł. Dziennik pisze do
  `%LOCALAPPDATA%\apollon\logs`.
- **`apollonctl`** steruje nim z wiersza poleceń (`play`, `add`, `pause`,
  `resume`, `stop`, `next`, `prev`, `seek`, `volume`, `status`, `watch`, `quit`)
  i uruchamia demona, gdy ten nie działa.
- Nie ma jeszcze biblioteki (M3) ani GUI (M4). Kolejka to lista plików
  (URI `local:`), bez metadanych poza formatem dźwięku.

Ostatni pełny przebieg:

```
$ meson test -C build --print-errorlogs
 1/24 apollon:version               OK               0.30s
 2/24 apollon:apollond-version      OK               0.29s
 3/24 apollon:logfile               OK               0.29s
 4/24 apollon:apollond-bez-konsoli  OK               0.25s
 5/24 apollon:apollonctl-konsolowy  OK               0.22s
 6/24 apollon:apollonctl-version    OK               0.20s
 7/24 apollon:lifecycle             OK               0.18s
 8/24 apollon:queue                 OK               0.11s
 9/24 apollon:gain                  OK               0.08s
10/24 apollon:protocol              OK               0.69s
11/24 apollon:ipc-transport         OK               1.38s
12/24 apollon:ipc-server            OK               2.07s
13/24 apollon:ringbuf               OK               0.13s
14/24 apollon:output-null           OK               1.52s
15/24 apollon:decoder-flac          OK               0.09s
16/24 apollon:decoder-mp3           OK               0.06s
17/24 apollon:player                OK               9.80s
18/24 apollon:gapless               OK              10.27s
19/24 apollon:apollond-sciezki-utf8 OK               2.45s
20/24 apollon:controller            OK              20.92s
21/24 apollon:apollond-ipc          OK               7.38s
22/24 apollon:apollonctl-format     OK               0.08s
23/24 apollon:apollonctl            OK               6.79s
24/24 apollon:integracja            OK               4.42s

Ok:                24
Fail:              0
```

---

## 2. Przebieg cyklu

Każdy krok szedł tym samym torem: gałąź → plan → implementacja → `meson test` →
`/code-review` → poprawki od razu → sprawdzenie ręczne przez użytkownika →
commit → `git merge --ff-only` do `main` → nowa gałąź.

| Commit | Gałąź | Krok | Co doszło |
| --- | --- | --- | --- |
| `b7ba4a6` | `m2-protokol-ipc` | M2.1 | `common/protocol.h/.c` (kodek JSON na yyjson, framer linii, URI `local:`), `docs/PROTOCOL.md`, `test_protocol.c` z przykładami z dokumentacji |
| `abab89b` | `m2-serwer-ipc` | — | scalenie z `origin/main` (`1aefac1`, „Initial commit” z GitHuba) |
| `c2503d4` | `m2-serwer-ipc` | M2.2 | `platform/ipc.h` (named pipe), `daemon/ipc_server.c` (sesje, dwa wątki na klienta), `daemon/lifecycle.c`, tryb demona w `apollond` |
| `47f0efe` | `m2-kontroler` | M2.3 | `daemon/controller.c` (wątek kontrolera), `daemon/queue.c`, głośność z rampą (`daemon/gain.c`) |
| `f3949ba` | `m2-apollonctl` | M2.4 | `apollonctl` z poleceniami, autostart demona (`platform/process.h`), `watch` |
| `24a42de` | `m2-gapless` | M2.5 | następny utwór w tym samym buforze i wyjściu, `player_set_next/clear_next/skip_to_next`, test próbka w próbkę |
| `2afb81a` | `m2-bez-konsoli` | M2.6 | `win_subsystem: 'windows'`, `daemon/logfile.c` z rotacją, `--console`, `--log-dir` |
| `abb536f` | `m2-test-integracyjny` | M2.7 | `tests/test_integration.c`: demon sterowany przez apollonctl, kolejność zdarzeń |

### Decyzje projektowe, które zostają na dłużej

- **Protokół: JSON, jedna wiadomość na linię**, limit linii 1 MiB, identyfikatory
  do 2^53 − 1 (bezpieczne w JavaScripcie). Trzy rodzaje wiadomości: polecenie,
  odpowiedź, zdarzenie. Utwory przez URI z jawnym schematem (`local:` +
  ścieżka w UTF-8 z ukośnikami), żeby w przyszłości dało się dodać inne źródła.
- **Role klientów decydują tylko o cyklu życia demona.** `persistent` (GUI)
  podtrzymuje demona, `transient` (`apollonctl`) nie. Subskrypcja zdarzeń to
  osobne pole `events`.
- **Cykl życia to czysta maszyna stanów** (`lifecycle.c`): bez wątków i zegara,
  czas podaje wołający. Cztery reguły zakończenia: `quit`; odłączył się ostatni
  `persistent`; nigdy nie było `persistent`, a odtwarzanie stanęło; 10 minut
  bezczynności.
- **Stan odtwarzania ma jednego właściciela**: wątek kontrolera. Nie ma na nim
  blokady — polecenia z wątków sesji trafiają do niego przez kolejkę komunikatów
  (`controller_command()` czeka na wynik). Dzięki temu polecenia od kilku
  klientów wykonują się w kolejności wejścia, a zdarzenia wywołane poleceniem
  zawsze wyprzedzają odpowiedź na nie.
- **Wysyłka nie blokuje**: każda sesja ma kolejkę i własny wątek piszący.
  Powyżej 256 wiadomości w kolejce giną tylko zdarzenia `position`; klient, który
  nie odbiera przez 2 s, jest rozłączany.
- **Gapless w odtwarzaczu, nie w kontrolerze**: jeden `player` trzyma dwa
  dekodery i jedno wyjście. Granica utworów to licznik ramek w ring bufferze;
  przejście rozstrzyga CAS na `boundary_pending` między wątkiem audio
  a dekodującym, a publikuje seqlock (`seq`, `track_serial = seq >> 1`).
  Kontroler tylko zauważa zmianę `track_serial` i wysyła `track_changed`.
  Przy innej częstotliwości albo liczbie kanałów przejście idzie starą ścieżką:
  zamknięcie playera i otwarcie nowego (krótka przerwa).
- **Głośność w wątku audio** jako mnożenie z rampą (`gain_apply_ramp`), bez
  przeliczania w dekoderze — zmiana słychać od razu, bez opóźnienia bufora.
- **Demon bez konsoli**: wszystko, co ma przeczytać człowiek, idzie przez
  `logfile_write()`. Konsola tylko z `--console` albo przy przekierowanym
  stdout/stderr (testy, potok).

### Przeglądy kodu

Każdy krok M2 przeszedł `/code-review`; znaleziska były poprawiane przed
commitem, w tym samym kroku. Liczby znalezisk dla M2.1–M2.6 nie zostały
zapisane (rozmowy, w których powstały, zostały streszczone). M2.7 (poziom high):
2 znaleziska, oba poprawione — wyścigi czasowe w samym teście integracyjnym
(za krótki drugi utwór kolejki na wolnej maszynie; okno pozycji po `resume`
zależne od czasu wcześniejszych poleceń).

Błędy znalezione w trakcie pracy, a nie w przeglądzie, które warto pamiętać:

- M2.5: wątek dekodujący wyrzucał zdekodowany kawałek przy każdym oczekującym
  żądaniu, także takim, które kończyło się bez czyszczenia bufora — test
  gapless wykazał zgubione 4096 ramek po `skip_to_next`.

---

## 3. Środowisko i budowanie

Bez zmian względem `docs/M0 cycle.md` (clang 21.1.5, Meson 1.12.1, GLib 2.86.1,
libFLAC 1.5.0, libmpg123 1.33.3, miniaudio 0.11.22 i yyjson 0.12.0 jako wrapy).
Doszło:

| Element | Gdzie |
| --- | --- |
| GIO (`gio-2.0` ≥ 2.70) | tylko testy: `GSubprocess` do uruchamiania demona z limitem czasu |
| `win_subsystem: 'windows'` | program `apollond`; `apollonctl` zostaje konsolowy |
| `add_test_setup('default')` | `tests/meson.build`: `APOLLON_LOG_DIR=build/tests/logs` dla wszystkich testów |

Nowych zależności w M2 nie było. Zainstalowane, ale jeszcze nieużywane: GTK4,
libadwaita, SQLite.

---

## 4. Struktura repozytorium

```
common/
  protocol.h/.c          kodek protokołu, framer linii, URI local:
platform/
  error.h                wspólne kody PLATFORM_*
  file.h                 64-bitowe przesunięcia w plikach (M1)
  startup.h              argumenty UTF-8, konsola, Ctrl+C
  ipc.h                  transport: serwer i połączenie
  process.h              ścieżka własnego programu, uruchamianie odłączone
  win32/                 file.c, ipc.c (named pipe), process.c, startup.c
  posix/                 file.c, startup.c; ipc.c i process.c to szkielety
daemon/                  biblioteka apollond-core + program apollond
  decoder*.c, ringbuf.c, output.c   jak w M1
  player.h/.c            odtwarzacz z następnym utworem (gapless)
  gain.h/.c              głośność z rampą (wątek audio)
  queue.h/.c             kolejka URI i bieżąca pozycja
  controller.h/.c        wątek kontrolera: kolejka, player, stan, głośność, zdarzenia
  lifecycle.h/.c         reguły zakończenia demona
  ipc_server.h/.c        sesje klientów, hello, quit, broadcast
  logfile.h/.c           dziennik w pliku z rotacją
  main.c                 tryb demona, --play (z M1), --version
client-cli/              apollonctl-core + program apollonctl
  ctl_client.h/.c        połączenie, autostart demona, żądanie/odpowiedź
  ctl_format.h/.c        czyste funkcje: czas, głośność, status, zdarzenia
  main.c                 polecenia
client-gtk/              pusty — GUI od M4
tests/                   20 programów testowych, 24 testy Mesona
```

---

## 5. Specyfikacja modułów

Konwencje bez zmian: funkcje zwracają `int`, `0` = OK, `< 0` = kod błędu
z własnego `enum` modułu; funkcje zwalniające przyjmują `NULL`.

### 5.1 `common/protocol.h`

```c
int  protocol_parse(const char *line, size_t len, protocol_message **out, protocol_parse_info *info);
void protocol_message_free(protocol_message *msg);
int  protocol_serialize(const protocol_message *msg, char **out_line, size_t *out_len);
int  protocol_error_response(bool has_id, int64_t id, protocol_error_code code,
                             const char *message, ...);
protocol_error_code protocol_error_from_result(int result);

int  protocol_uri_from_path(const char *path, char **out_uri);
int  protocol_uri_to_path(const char *uri, char **out_path);
bool protocol_uri_is_valid(const char *uri);

int  protocol_framer_new(protocol_framer **out);
void protocol_framer_free(protocol_framer *f);
int  protocol_framer_push(protocol_framer *f, const char *data, size_t len, size_t *consumed,
                          const char **line, size_t *line_len);   /* PROTOCOL_FRAMER_MORE = 1 */
```

- `protocol_message` to unia: `protocol_command`, `protocol_response`,
  `protocol_event`. Napisy w sparsowanej wiadomości należą do niej.
- `protocol_parse_info` mówi, czy z błędnej linii dało się odczytać `id`
  (odpowiedź na błąd ma wtedy właściwe `id`, inaczej `null`).
- Stałe: `PROTOCOL_VERSION` 1, `PROTOCOL_MAX_LINE` 1 MiB, `PROTOCOL_MAX_ID`
  2^53 − 1, `PROTOCOL_VOLUME_MAX` 100.
- Przykłady z `docs/PROTOCOL.md` są wklejone do `tests/test_protocol.c`.

### 5.2 `platform/ipc.h`, `platform/process.h`, `platform/startup.h`

```c
int  platform_ipc_default_name(char **out);          /* apollon-<użytkownik> */
int  platform_ipc_describe(const char *name, char **out);   /* \\.\pipe\... */
int  platform_ipc_server_new(const char *name, platform_ipc_server **out);
int  platform_ipc_server_accept(platform_ipc_server *s, int timeout_ms, platform_ipc_conn **out);
void platform_ipc_server_shutdown(platform_ipc_server *s);
void platform_ipc_server_free(platform_ipc_server *s);
int  platform_ipc_connect(const char *name, int timeout_ms, platform_ipc_conn **out);
int  platform_ipc_conn_read(platform_ipc_conn *c, void *buf, size_t cap, size_t *n);
int  platform_ipc_conn_write(platform_ipc_conn *c, const void *buf, size_t len, int timeout_ms);
void platform_ipc_conn_shutdown(platform_ipc_conn *c);
void platform_ipc_conn_shutdown_read(platform_ipc_conn *c);
void platform_ipc_conn_free(platform_ipc_conn *c);

int  platform_self_path(char **out);
int  platform_spawn_detached(const char *const *argv);

int  platform_console_attach(bool allow_new);
void platform_on_interrupt(void (*fn)(void *user), void *user);
```

- Named pipe tylko dla bieżącego użytkownika. Zajęta nazwa → `PLATFORM_ERR_BUSY`
  (demon wychodzi z kodem 3: „już działa”).
- `conn_read` blokuje bez limitu czasu; przerywa go `conn_shutdown` z innego
  wątku. `conn_write` ma limit czasu.
- `platform_spawn_detached`: proces bez wspólnej konsoli, bez dziedziczonych
  uchwytów, katalog roboczy = katalog programu.
- `platform_console_attach`: gdy stdout albo stderr już dokądś prowadzi (potok,
  plik), nic nie robi; inaczej podłącza się do konsoli rodzica, a z
  `allow_new` w razie potrzeby otwiera nową.
- Kody wspólne w `platform/error.h`: `OK` 0, `INVAL` -1, `NOMEM` -2,
  `ENCODING` -3, `IO` -4, `BUSY` -5, `NOT_FOUND` -6, `CLOSED` -7, `TIMEOUT` -8,
  `UNSUPPORTED` -9.

### 5.3 `daemon/ipc_server.h` i `daemon/lifecycle.h`

```c
int  ipc_server_new(const ipc_server_config *config, ipc_server **out);
int  ipc_server_run(ipc_server *s);        /* akceptuje w wątku wołającego, do końca pracy */
void ipc_server_stop(ipc_server *s);
int  ipc_server_broadcast(ipc_server *s, const protocol_message *event);  /* nie blokuje */
void ipc_server_playback_changed(ipc_server *s, bool active);
lifecycle_exit ipc_server_exit_reason(ipc_server *s);
void ipc_server_free(ipc_server *s);
```

- Każda sesja: wątek czytający (parsuje, woła handler) i piszący (opróżnia
  kolejkę). Handler jest wołany **równolegle z wątków wszystkich klientów**.
- Serwer sam obsługuje `hello` (najpierw hello, drugie hello → `bad_state`)
  i `quit`; resztę przekazuje handlerowi, czyli `controller_command()`.
- Stałe: limit 64 klientów, 10 min bezczynności, 2 s na zapis, miękki limit
  kolejki 256 wiadomości.
- `lifecycle` ma funkcje `lifecycle_conn_opened/closed`,
  `lifecycle_client_joined/left`, `lifecycle_quit`, `lifecycle_playback_changed`,
  `lifecycle_should_exit`, `lifecycle_idle_deadline`; czas podaje wołający.

### 5.4 `daemon/controller.h`, `daemon/queue.h`, `daemon/gain.h`

```c
int  controller_new(const controller_config *config, controller **out);
int  controller_command(controller *c, const protocol_command *cmd, protocol_response *resp);
int  controller_get_listened_ms(controller *c, int64_t *ms);
int  controller_get_underruns(controller *c, uint64_t *underruns);
void controller_stop(controller *c);
void controller_free(controller *c);
```

- `controller_config`: `output_backend` oraz callbacki `emit` (zdarzenie)
  i `playback` (zatrzymany ↔ gra/pauza), wołane z wątku kontrolera przed
  odpowiedzią. Nie mogą blokować ani wołać `controller_*()`.
- Wątek kontrolera co 250 ms (`CONTROLLER_POSITION_INTERVAL_MS`) czyta status
  playera: wysyła `position`, wykrywa przejście gapless (`sync_transition`,
  wołane też przed każdym poleceniem), koniec utworu i błędy.
- `prev` po 3000 ms (`CONTROLLER_PREV_RESTART_MS`) zaczyna utwór od początku.
- Pliki, których nie da się otworzyć, są pomijane (wpis „pominięty” w dzienniku).
- `controller_get_listened_ms` liczy faktycznie przesłuchany czas bieżącego
  utworu (bez przewiniętych fragmentów) — podstawa tabeli `plays` z M3.6.
- `queue`: `queue_add`, `queue_clear`, `queue_length`, `queue_index`
  (−1 = brak bieżącego), `queue_current`, `queue_at`, `queue_jump`, `queue_next`,
  `queue_prev`, `queue_reset`. Czyste funkcje, bez wątków.
- `gain_apply_ramp(buf, frames, channels, from, to)` — wątek audio, bez alokacji.

### 5.5 `daemon/player.h` (zmiany względem M1)

```c
int  player_set_volume(player *p, float gain);
int  player_set_next(player *p, const char *path);   /* PLAYER_ERR_NEXT = -8 */
int  player_clear_next(player *p);
int  player_skip_to_next(player *p);
void player_set_tap(player *p, player_tap_fn fn, void *user);   /* dla testów */
const char *player_error_text(int code);
```

- `player_status` ma nowe pola `track_serial` (ile przejść bez przerwy)
  i `previous_end_frames` (gdzie skończył się poprzedni utwór). Pola formatu,
  długości i pozycji opisują zawsze utwór, który **słychać**.
- `player_set_next` otwiera plik w wątku wołającego (MP3 bez nagłówka LAME
  bywa skanowany w całości — w wątku dekodującym groziłby underrun).
  `PLAYER_ERR_NEXT`: inny format, następny już ustawiony albo bieżący jest już
  cały zdekodowany.
- `clear_next` i `skip_to_next` wykonuje wątek dekodujący jako żądanie (jak
  seek); `PLAYER_ERR_NEXT`, gdy przejście już nastąpiło samo.
- MP3: `MPG123_GAPLESS` włączone jawnie; brak obsługi w bibliotece →
  `DECODER_ERR_UNSUPPORTED`.

### 5.6 `daemon/logfile.h`

```c
int   logfile_open(const logfile_config *config);  /* dir, name, max_bytes, keep, echo */
void  logfile_close(void);
char *logfile_path(void);
void  logfile_write(logfile_level level, const char *fmt, ...);
char *logfile_default_dir(void);   /* APOLLON_LOG_DIR albo %LOCALAPPDATA%\apollon\logs */
```

- Jeden globalny dziennik pod mutexem. Linia: `2026-12-09 16:15:01.733 [info] tekst`;
  poziomy `błąd`, `uwaga`, `info`, `debug`.
- Rotacja: 1 MiB na plik, 5 plików (`apollond.log`, `apollond.1.log`, …).
- Pisze: start (wersja, kanał, wyjście), koniec pracy z powodem, podłączenie
  i odłączenie klientów `persistent`, każdy utwór (także „bez przerwy”), pominięte
  pliki, błędy wyjścia, braki próbek, ostrzeżenia GLib. Klienci `transient`
  nie są zapisywani.
- Robi I/O i blokuje — **nigdy z wątku audio**.

### 5.7 Programy

**`apollond`**

```
apollond [--ipc-name <nazwa>] [--idle-timeout <sekundy>]
         [--output default|null] [--log-dir <katalog>] [--console]
apollond --play <plik> [--output default|null]
apollond --version
```

Kody wyjścia: 0 — normalny koniec, 1 — błąd, 2 — złe argumenty, 3 — pod tą
nazwą już działa inny demon. `--play` to tryb z M1 (polecenia z klawiatury),
zostawiony do testów i odsłuchu.

**`apollonctl`**

```
apollonctl [--ipc-name <nazwa>] [--apollond <ścieżka>] <polecenie> [argumenty]
  play [pliki...]   add <pliki...>   pause   resume   stop   next   prev
  seek <czas|+czas|-czas>   volume [0-100]   status   watch   quit
```

- Ścieżki są sprawdzane i zamieniane na URI po stronie apollonctl; zły plik
  nie trafia do demona. Długie listy idą paczkami `queue_add` (limit linii).
- `play` z plikami, `add` i `watch` uruchamiają demona, gdy nie działa (szukany obok
  apollonctl, potem w `PATH`); pozostałe polecenia kończą się kodem 3.
- Kody wyjścia: 0 — OK, 1 — demon odrzucił polecenie, 2 — złe użycie,
  3 — demon nie działa albo nie dał się uruchomić, 4 — błąd komunikacji.

---

## 6. Testy

| Test Mesona | Program | Co sprawdza |
| --- | --- | --- |
| `version`, `apollond-version`, `apollonctl-version` | — | jak w M1 |
| `logfile` | `test_logfile` | format linii, dopisywanie, rotacja, polskie nazwy katalogów, katalog domyślny |
| `apollond-bez-konsoli`, `apollonctl-konsolowy` | `test_subsystem` | podsystem w nagłówku PE: GUI dla demona, konsola dla apollonctl |
| `protocol` | `test_protocol` | kodek, framer, URI, przykłady z `PROTOCOL.md` |
| `lifecycle` | `test_lifecycle` | cztery reguły zakończenia, czas podawany ręcznie |
| `queue`, `gain` | `test_queue`, `test_gain` | czyste funkcje |
| `ipc-transport` | `test_ipc` | named pipe bez demona: zajęta nazwa, limity czasu, przerywanie |
| `ipc-server` | `test_ipc_server` | serwer z własnym handlerem: hello, kolejność, wolny klient, limity |
| `ringbuf`, `output-null`, `decoder-flac`, `decoder-mp3`, `apollond-sciezki-utf8` | — | jak w M1 |
| `player` | `test_player` | jak w M1 plus głośność |
| `gapless` | `test_gapless` | wyjście porównane próbka w próbkę z ciągłym sinusem; MP3; inny format; seek, `clear_next`, `skip_to_next` |
| `controller` | `test_controller` | wszystkie polecenia, zdarzenia, pomijanie plików, przesłuchany czas, przejścia gapless |
| `apollond-ipc` | `test_daemon_ipc` | demon jako proces: reguły zakończenia, „już działa”, dziennik i `--console` |
| `apollonctl-format` | `test_ctl_format` | parsowanie czasu i głośności, formatowanie statusu i zdarzeń |
| `apollonctl` | `test_apollonctl` | polecenia na prawdziwym demonie, błędy użycia, `watch`, autostart |
| `integracja` | `test_integration` | patrz niżej |

**Test integracyjny (M2.7).** Demon z `--output null` sterowany wyłącznie przez
apollonctl; obok rejestrator — klient `persistent` czytający zdarzenia w osobnym
wątku. Scenariusz: `play` trzech plików, `pause`/`resume`, `seek`, `volume`,
przejście bez przerwy, `next` do pliku w innym formacie, koniec kolejki, błędy
poleceń na zatrzymanym, ponowne `play`, `next` bez przerwy, `quit`, wpisy
w dzienniku. Każde oczekiwane zdarzenie musi być kolejnym (poza `position`).
Sprzątanie demona także przy porażce: ścieżka `out:` zabija proces; rejestrator
jest `persistent`, więc śmierć procesu testu kończy demona (reguła 2, sprawdzane
osobnym przypadkiem); apollonctl dostaje nieistniejące `--apollond`, żeby nie
uruchomił demona na prawdziwej karcie.

Ogólne zasady bez zmian: pliki audio generuje ffmpeg przy budowaniu (doszły
`sine_long.flac` 5 s i pliki `gapless_*`), bez ffmpeg testy są SKIP; testy
grające w czasie rzeczywistym mają `is_parallel: false`; żaden test nie używa
prawdziwej karty dźwiękowej ani domyślnej nazwy kanału IPC.

---

## 7. Czego nie sprawdzono i znane ograniczenia

**Sprawdzane ręcznie przez użytkownika po krokach:** `apollonctl` na prawdziwej
karcie (M2.4), gapless słuchem (M2.5), brak okna konsoli (M2.6).

**Nigdy nie uruchomione:**

- Cała warstwa `platform/posix/` — `ipc.c` i `process.c` to szkielety
  zwracające `PLATFORM_ERR_UNSUPPORTED`, nic z posix nie było kompilowane.
- Utrata urządzenia audio w trakcie pracy demona (kod ponownego otwarcia jest
  z M1, nietestowany automatycznie).
- Rotacja dziennika przy prawdziwym, wielodniowym użyciu (test sprawdza ją na
  małych limitach).
- 64 klientów naraz (limit serwera).

**Znane ograniczenia:**

- cmd.exe i PowerShell nie czekają na programy bez konsoli: po
  `apollond --console` znak zachęty wraca od razu, a dziennik przeplata się
  z nim. Najbardziej dotyka to `apollond --play` (klawiatura dzielona z
  powłoką). Obejście: `start /wait` albo Git Bash.
- Gapless tylko przy tej samej częstotliwości i liczbie kanałów. Utwory krótsze
  niż bufor (0,5 s) mogą nie złapać się bez przerwy, bo kontroler ustawia
  następny dopiero po przejściu.
- `clear_next`, gdy bufor zawiera już początek następnego utworu, może dać
  ułamek sekundy powtórki albo ciszy (rzadki przypadek: zmiana kolejki
  w ostatnich 0,5 s utworu).
- Dziennik pokazuje URI (`local:C:/...`), nie ścieżki w zapisie Windows.
- Format pliku nadal rozpoznawany wyłącznie po rozszerzeniu.
- Windows nie ma LeakSanitizera — wycieki sprawdzane czytaniem kodu.
- Ograniczenie z M1 o stronie kodowej konsoli dzielonej przez dwa programy
  nadal istnieje (dotyczy `apollonctl` w potokach).

---

## 8. Stan gita

- Gałąź `main` istnieje lokalnie i zawiera wszystkie kroki M2 (scalane po
  kolei przez `--ff-only`). Gałęzie kroków (`m2-protokol-ipc` …
  `m2-test-integracyjny`) zostały, wszystkie zawarte w `main`.
- `origin` to `github.com/sp3c-trum/apollon`; `origin/main` stoi na
  `1aefac1` (Initial commit). **Nic z M1–M2 nie zostało wypchnięte** — do
  decyzji użytkownika.
- Commity po polsku, `M2.x: opis`, ze stopką `Co-Authored-By`.

---

## 9. Co dalej: M3 — biblioteka

Kroki z `ROADMAP.md`: schemat SQLite z migracjami; skaner w osobnym wątku
(tagi i okładki przez libavformat); ponowny skan tylko zmienionych plików;
miniatury okładek w `%LOCALAPPDATA%\apollon\covers\`; FTS5 i polecenia
`apollonctl scan` / `search`; historia odsłuchań w tabeli `plays`.

Co z obecnego kodu ma znaczenie dla M3:

- **Nowe zależności wymagają zgody** (`CLAUDE.md`): SQLite jest zainstalowane,
  ale niepodpięte; libavformat (M3.2) to nowa, duża zależność — trzeba zapytać
  przed dodaniem i rozstrzygnąć, czy FTS5 jest w pakiecie SQLite z MSYS2.
- **Wątki demona**: akceptujący (główny), dwa na klienta, kontroler, dekodujący,
  audio. Skaner będzie kolejnym; baza nie może należeć do wątku kontrolera,
  jeśli skan ma nie blokować poleceń odtwarzania. Do ustalenia: osobny wątek
  bazy z kolejką (jak kontroler) albo połączenie SQLite na wątek.
- **Historia odsłuchań (M3.6)** ma gotowe miejsce: kontroler liczy przesłuchany
  czas (`listened`) i kończy go przy przejściu gapless, `next`, `stop` i końcu
  utworu — tam powstanie wpis do `plays`. Uwaga na zasadę: callbacki
  kontrolera nie mogą blokować, więc zapis do bazy przez kolejkę, nie w wątku
  kontrolera.
- **Protokół**: `scan` i `search` to nowe polecenia — zmiana `PROTOCOL.md`
  i przykładów w `test_protocol.c` razem; ewentualnie zdarzenie postępu skanu.
  Kolejka na razie zna tylko URI `local:`; utwory z biblioteki mogą dalej grać
  przez ścieżkę, ale `track_changed` będzie chciało tytułu i wykonawcy.
- **Katalog danych**: dziennik używa `g_get_user_state_dir()`
  (`%LOCALAPPDATA%`) z nadpisaniem przez zmienną dla testów — ten sam wzór
  przyda się dla bazy i okładek (testy nie mogą pisać do profilu użytkownika).
- **Ścieżki z polskimi znakami**: SQLite i libavformat dostają UTF-8, ale
  libavformat na Windowsie otwiera pliki po swojemu — trzeba to sprawdzić
  testem jak `apollond-sciezki-utf8`.
