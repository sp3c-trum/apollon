# apollon — raport z cyklu M3 i aktualna specyfikacja techniczna

[English](M3%20cycle.md) · **Polski**

Stan na 2026-12-09, commit `dd6f8d9` (M3.6), scalony do `main`.

Ten dokument opisuje, **co faktycznie jest w repozytorium** po zamknięciu M3:
jak przebiegła praca, jakie API mają nowe moduły, co jest przetestowane, a co nie.
Uzupełnia `docs/M0 cycle.md` (M0–M1) i `docs/M2 cycle.md` (M2): tu są tylko zmiany
i nowe moduły. Schemat bazy to kontrakt w `docs/DATABASE.md`, protokół IPC
w `docs/PROTOCOL.md`, plan w `docs/ROADMAP.md`, zasady pracy w `CLAUDE.md`.

---

## 1. Stan w skrócie

| | |
| --- | --- |
| Zrobione | M0 (4/4), M1 (6/6), M2 (7/7), M3 (6/6 kroków) |
| Następny krok | M4 — GUI; najpierw makiety głównego okna w `docs/mockups/` |
| Build | zero ostrzeżeń przy `-Wall -Wextra -Wpedantic -Werror` |
| Testy | 30/30 OK pod ASan + UBSan |
| Kod | 112 plików w repozytorium, ok. 28 400 linii C (z testami); M3 to +11 500 linii w 59 plikach |
| Schemat bazy | wersja 4 (migracje 1–4) |
| Gałęzie | `main` zawiera wszystko i jest wypchnięty na `origin/main` |

Co program dziś umie, poza tym, co było po M2:

- **Biblioteka.** `apollond` trzyma bazę SQLite (`%LOCALAPPDATA%\apollon\library.db`)
  z folderami, utworami, albumami, wykonawcami i okładkami. Skanuje foldery we
  własnym wątku, przyrostowo: plik bez zmian (ścieżka, mtime, rozmiar) nie jest
  otwierany, zniknięte pliki są usuwane po pełnym przeglądzie folderu.
- **Tagi i dane techniczne** czyta libavformat: tytuł, wykonawca, wykonawca albumu,
  album, MusicBrainz Album Id, gatunek, rok, numery ścieżki i płyty, ReplayGain,
  długość, kodek, częstotliwość, bity, kanały, bitrate. Gdy tagu brak, tytuł, album,
  wykonawca, numer ścieżki i płyty są zgadywane ze ścieżki.
- **Okładki** osadzone albo z pliku w katalogu albumu, deduplikowane po SHA-1,
  z miniaturami 256/512/1024 px (JPEG) w `<katalog bazy>\covers\`.
- **Wyszukiwanie** FTS5 z polskimi znakami składanymi w obie strony („lodz” znajduje
  „Łódź” i odwrotnie), po początkach słów, w tytule, wykonawcy i albumie.
- **Historia odsłuchań**: każde odtworzenie ≥ 1 s trafia do tabeli `plays`
  z przesłuchanym czasem, flagami i kopią tagów.
- **`apollonctl`** doszły polecenia `library add|remove|list`, `scan` (z paskiem
  postępu), `search <fraza>` (czyta bazę sam, bez demona) i `play --search <fraza>`.

Ostatni pełny przebieg:

```
$ meson test -C build --print-errorlogs
 1/30 version               OK               0.73s
 2/30 apollond-version      OK               0.71s
 3/30 logfile               OK               0.43s
 4/30 apollond-bez-konsoli  OK               0.26s
 5/30 apollonctl-konsolowy  OK               0.25s
 6/30 apollonctl-version    OK               0.23s
 7/30 lifecycle             OK               0.20s
 8/30 queue                 OK               0.12s
 9/30 gain                  OK               0.07s
10/30 protocol              OK               0.85s
11/30 db                    OK               4.39s
12/30 ipc-transport         OK               1.34s
13/30 ipc-server            OK               2.17s
14/30 ringbuf               OK               0.16s
15/30 output-null           OK               1.53s
16/30 decoder-flac          OK               0.16s
17/30 decoder-mp3           OK               0.12s
18/30 player                OK               9.80s
19/30 gapless               OK              10.27s
20/30 apollond-sciezki-utf8 OK               2.76s
21/30 controller            OK              25.43s
22/30 history               OK              38.35s
23/30 apollond-ipc          OK               9.55s
24/30 apollonctl-format     OK               0.04s
25/30 apollonctl            OK              11.08s
26/30 integracja            OK               5.64s
27/30 tags                  OK               0.24s
28/30 scanner               OK              27.88s
29/30 covers                OK               0.40s
30/30 search                OK              10.32s

Ok:                30
Fail:              0
```

---

## 2. Przebieg cyklu

Każdy krok szedł tym samym torem: gałąź → plan (zatwierdzany przez użytkownika,
często z poprawkami) → implementacja → `meson test` → przegląd → poprawki od razu →
sprawdzenie ręczne przez użytkownika → commit → nowa gałąź od poprzedniej. Gałęzie
M3 tworzą jedną liniową historię; do `main` trafiły razem, fast-forward, na końcu
cyklu.

| Commit | Gałąź | Krok | Co doszło |
| --- | --- | --- | --- |
| `e445692` | `m3-baza-biblioteki` | M3.1 | `daemon/db.c` (WAL, migracje w transakcjach, `schema_version`), tabele `folders`, `artists`, `covers`, `albums`, `tracks` z triggerami sprzątającymi, tożsamość albumu, `apollond --db`, `docs/DATABASE.md` |
| `54af45b` | `m3-tagi` | M3.2 | `daemon/tags.c`: metadane przez libavformat na własnym AVIOContext (g_fopen), zgadywanie ze ścieżki, pliki `tests/tags/*.ffmeta` |
| `4da3ce7` | `m3-skaner` | M3.3 | `daemon/scanner.c` (wątek, własne połączenie, paczki, przerywanie), `daemon/library.c`, polecenia i zdarzenia `library_*`, `apollonctl library` i `scan` |
| `0d32a02` | `m3-okladki` | M3.4 | `daemon/covers.c` (dekodowanie i skalowanie FFmpeg, miniatury 256/512/1024), migracja 2 (okładka albumu), cache obrazów w skanie |
| `0e846e9` | `m3-wyszukiwanie` | M3.5 | `common/search.c` (`search_fold`, zapytania tylko do odczytu), migracja 3 (`search_*`, `tracks_fts`), `apollonctl search` i `play --search` |
| `dd6f8d9` | `m3-historia` | M3.6 | migracja 4 (`plays`), callback `played` kontrolera, `daemon/history.c` z własnym wątkiem i połączeniem |

Krok 3 z ROADMAP („ponowny skan tylko zmienionych plików”) wszedł razem z M3.3,
a `apollonctl scan` razem z nim; numeracja commitów idzie więc o jeden przed
numeracją ROADMAP od M3.3 (commit M3.4 to okładki, czyli punkt 4).

### Decyzje projektowe, które zostają na dłużej

- **Baza czytana bezpośrednio przez klientów.** GUI (M4) i `apollonctl search`
  otwierają SQLite tylko do odczytu, bez demona. Kontraktem jest `docs/DATABASE.md`:
  inna wersja schematu niż znana to odmowa, nie zgadywanie. Pisze wyłącznie apollond.
- **Kilka połączeń RW w jednym procesie**, każde we własnym wątku: polecenia
  biblioteki, skaner, historia. Każdy zapis zaczyna się od `BEGIN IMMEDIATE`
  (transakcja odroczona przy dwóch pisarzach dostaje `SQLITE_BUSY` bez czekania).
  Pliki są czytane poza transakcją, więc blokada pisarza trwa ułamki sekundy.
- **Migracje tylko dopisywane.** Wydanej migracji nie wolno zmieniać. Test `db`
  porównuje zrzut schematu po każdej ścieżce migracji z bazą tworzoną od zera.
- **Niezmienniki w triggerach, nie w C**: nie ma albumu bez utworów, wykonawcy bez
  odwołań ani okładki bez odwołań; okładka albumu to okładka pierwszego utworu, który
  ją ma (migracja 2); `tracks_fts` odpowiada `tracks` (migracja 3). Obowiązują też
  przy kaskadzie z `folders`.
- **Tożsamość albumu**: MusicBrainz Album Id, a bez niego (wykonawca albumu albo
  wykonawca; tytuł) po kluczach NFKC + casefold. Trwałym kluczem utworu jest `uri`,
  nie `id`.
- **FFmpeg nigdy nie dostaje ścieżki**: libavformat czyta przez własny AVIOContext
  na `FILE*` z `g_fopen`, więc polskie znaki w nazwach działają. Pierwsze
  `tags_read()` wycisza dziennik FFmpeg w całym procesie.
- **Składanie znaków w jednym miejscu** (`search_fold`): ta sama funkcja wypełnia
  kolumny `search_*` przy zapisie i przetwarza zapytanie. Zmiana jej reguł wymaga
  migracji przeliczającej `search_*` (funkcja SQL `apollon_fold`).
  `SEARCH_SCHEMA_VERSION == DB_SCHEMA_VERSION` pilnuje `_Static_assert`.
- **Kontroler nie zna bazy.** Koniec odtworzenia zgłasza callbackiem `played`,
  a `history_record` tylko kolejkuje; zapis robi wątek historii. Polecenia
  odtwarzania nigdy nie czekają na bazę (test „baza zajęta”).
- **Skan nie zatrzymuje demona**: póki trwa, reguła 4 (bezczynność) jest wstrzymana,
  a reguła 3 (odtwarzanie stanęło) odłożona.

### Poprawki planów przez użytkownika

- **M3.4**:
  - cache skrót → wynik na czas skanu (12 utworów z tym samym JPEG = jedno
    dekodowanie, licznik `covers_decoded`);
  - rozmiar 1024 px bez powiększania;
  - `covers_find_folder_image` nie pomija plików ukrytych ani systemowych
    (Windows Media Player tak zapisuje `Folder.jpg`), pomija tylko nazwy od kropki;
    na końcu listy `AlbumArt_*_Large.jpg`.
- **M3.5**: `play --search` układa kolejkę w porządku albumowym, a `search`
  wyświetla wyniki według trafności (`SEARCH_ORDER_RANK` / `SEARCH_ORDER_ALBUM`).
- **M3.6**: kolumny `utc_offset_s` (strefa w chwili odtworzenia, do statystyk godzin
  w M11) i `source` (`'apollon'`, a od M11 import `'spotify'`).

### Błędy znalezione w trakcie pracy, które warto pamiętać

- **M3.4**: przezroczysty PNG testowy miał alfę 255. `-vf format=rgba` nie działa,
  `format=rgba` musi być w samym grafie lavfi.
- **M3.4**: `g_file_set_contents` zawodził w `%TEMP%` (chmod na krótkiej nazwie
  ścieżki), więc testy piszą przez `g_fopen`.
- **M3.5**: po migracji 3 indeks FTS był pusty. `'rebuild'` external content czyta
  kolumny o nazwach kolumn FTS z `tracks`, a te nazywały się `title` itd., czyli
  surowy tekst zamiast złożonego. Kolumny FTS nazywają się teraz `search_title`,
  `search_artist` i `search_album`.
- **M3.5**: `db_track_put` na bazie w wersji 1 zawodził, bo zna już kolumny
  z migracji 3. Test migracji wstawia stare dane surowym SQL-em.
- **M3.5**: Windows w trybie tekstowym zamienia w potoku `\n` na `\r\n`, więc
  testy `apollonctl` nie szukają `"\n"` w wyjściu.
- **M3.6**: utwór 752 ms nie daje wpisu w historii (próg 1 s), więc pliki testowe
  historii muszą trwać ponad 1 s.

Przeglądy kodu: znaleziska były poprawiane przed commitem, w tym samym kroku.
Liczby znalezisk nie zostały zapisane (rozmowy, w których powstały, zostały
streszczone).

### Wydajność (Windows, build z ASan + UBSan)

| Pomiar | Wynik |
| --- | --- |
| Pierwszy skan 2000 plików FLAC, przed okładkami (M3.3) | 6,8–7,2 s |
| To samo z okładkami (M3.4) | 7,66 s |
| To samo z FTS5 (M3.5) | 9,16 s; FTS5 zrzuca dane przy każdym SAVEPOINT w `db_track_put`, ok. 0,4 ms na utwór |
| Zapytanie na 10 000 utworów | średnio 4–7 ms, najdłużej 18–52 ms (zależnie od obciążenia); próg testu 500 ms |
| Bez indeksu prefiksów FTS | zapis szybszy o ok. 1,7 s na 10 000 utworów, ale najwolniejsze zapytanie 43 ms; indeks zostaje |

---

## 3. Środowisko i budowanie

Bez zmian względem M0/M2 poza nowymi zależnościami (zatwierdzonymi przez
użytkownika):

| Zależność | Wersja w MSYS2 | Wymagana | Gdzie |
| --- | --- | --- | --- |
| SQLite (`sqlite3`, z FTS5) | 3.51.0 | ≥ 3.35 | `meson.build` (wspólna: demon i `common/search.c`) |
| libavformat | 62.3.100 | ≥ 61 | demon: tagi |
| libavcodec | 62.11.100 | ≥ 61 | demon: dekodowanie i kodowanie okładek |
| libavutil | — | ≥ 59 | demon |
| libswscale | 9.1.100 | ≥ 8 | demon: skalowanie okładek |

- `sqlite_dep` jest zadeklarowane w głównym `meson.build`, bo używa go `common/`.
- Testy ustawiają `APOLLON_DB` i `APOLLON_LOG_DIR` w `add_test_setup`, więc żaden
  test nie dotyka bazy, miniatur ani dziennika użytkownika.
- Pliki testowe generuje ffmpeg przy budowaniu. W M3 doszły: pliki z tagami
  z `tests/tags/*.ffmeta`, okładki `cover_1200x600.jpg`, `cover_300x600.png`
  (przezroczysty), `cover_64.png`, `tags_cover.flac`, `tags_apic.mp3`
  i `history_long.flac` (15 s).

---

## 4. Struktura repozytorium (nowe w M3)

```
common/
  search.h/.c            search_fold, odczyt bazy i zapytania FTS (apollonctl, GUI)
platform/
  file.h                 + platform_path_case_insensitive, platform_file_set_hidden_system
daemon/
  db.h/.c, db_internal.h baza: połączenia, migracje 1–4, zapisy
  tags.h/.c              metadane pliku przez libavformat
  covers.h/.c            okładki: skrót, dekodowanie, miniatury, sprzątanie
  scanner.h/.c           wątek skanu, paczki w transakcjach
  library.h/.c           polecenia library_* (wątki klientów ↔ skaner)
  history.h/.c           wątek historii odsłuchań
client-cli/
  main.c                 + library, scan, search, play --search, --db
  ctl_format.h/.c        + postęp skanu, wiersz wyniku wyszukiwania
tests/
  test_db.c, test_tags.c, test_scanner.c, test_covers.c, test_search.c,
  test_history.c; tags/*.ffmeta
docs/
  DATABASE.md            kontrakt bazy z GUI
```

---

## 5. Specyfikacja modułów

Konwencje bez zmian: funkcje zwracają `int`, `0` = OK, `< 0` = kod błędu
z własnego `enum` modułu; funkcje zwalniające przyjmują `NULL`.

### 5.1 `daemon/db.h`

```c
int  db_open(const char *path, db_mode mode, db **out);   /* DB_READ_WRITE | DB_READ_ONLY */
void db_close(db *d);
char *db_default_path(void);              /* APOLLON_DB albo %LOCALAPPDATA%\apollon\library.db */
int  db_schema_version(db *d, int *out);
int  db_begin(db *d);  int db_commit(db *d);  int db_rollback(db *d);

char *db_folder_normalize(const char *path);
int  db_folder_add(db *d, const char *path, int64_t *id);     /* DB_ERR_CONFLICT przy pokrywaniu */
int  db_folder_remove(db *d, int64_t id);
int  db_folder_list(db *d, db_folder **out, size_t *count);
int  db_folder_find(db *d, const char *path, int64_t *id);
int  db_folder_set_scanned(db *d, int64_t id, int64_t at);
int  db_folder_tracks(db *d, int64_t folder_id, db_folder_track_fn fn, void *user);

int  db_cover_put(db *d, const char *hash, const char *mime, int w, int h, int64_t *id);
int  db_cover_hashes(db *d, void (*fn)(void *user, const char *hash), void *user);

int  db_track_put(db *d, const db_track *t, int64_t *id);     /* atomowe, także w db_begin */
int  db_track_remove(db *d, const char *uri);
int  db_track_by_uri(db *d, const char *uri, db_track_info *out);   /* id 0 = brak */
int  db_play_add(db *d, const db_play *p, int64_t *id);
char *db_key(const char *text);           /* NFKC + casefold + zwinięte odstępy */
```

- `DB_SCHEMA_VERSION` 4, `DB_BUSY_TIMEOUT_MS` 5000. Kody: `INVAL`, `NOMEM`, `IO`,
  `VERSION`, `READONLY`, `CONSTRAINT`, `SQL`, `BUSY`, `CONFLICT`.
- Połączenie RW: WAL, `synchronous=NORMAL`, `foreign_keys=ON`, funkcja SQL
  `apollon_fold`. Pojedynczy zapis poza `db_begin` to `BEGIN IMMEDIATE`, wewnątrz
  `SAVEPOINT`.
- Jeden `db` = jedno połączenie, używane z jednego wątku naraz. **Nigdy z wątku audio
  ani z callbacków kontrolera.**
- Tabele i ich znaczenie: `docs/DATABASE.md`.

### 5.2 `daemon/tags.h`

```c
int  tags_read(const char *path, const char *root, tags_info **out);
void tags_free(tags_info *t);
void tags_drop_cover(tags_info *t);
const char *tags_error_text(int rc);
```

- `tags_info`: napisy (NULL = brak), liczby (0 = brak), ReplayGain (NAN = brak),
  dane techniczne, `guessed` (`TAGS_GUESSED_TITLE|ARTIST|ALBUM|TRACK|DISC`) oraz
  bajty osadzonej okładki (`cover_data`, `cover_size`, `cover_mime`; preferowany
  „Cover (front)”).
- `root` ogranicza zgadywanie z katalogów (nie sięga do folderu biblioteki ani wyżej).
- `avformat_find_stream_info` tylko wtedy, gdy nagłówek nie daje długości (MP3 bez
  Xing).

### 5.3 `daemon/covers.h`

```c
void covers_hash(const uint8_t *data, size_t size, char hash[41]);   /* SHA-1 hex */
int  covers_prepare(const uint8_t *data, size_t size, const char *hash, const char *dir,
                    covers_info *out);        /* miniatury, gdy ich nie ma */
int  covers_image_size(const uint8_t *data, size_t size, int *w, int *h);
int  covers_find_folder_image(const char *dir, char **path);
char *covers_dir_for_db(const char *db_path);
char *covers_thumb_path(const char *dir, const char *hash, int size);
int  covers_sweep(const char *dir, bool (*keep)(void *, const char *), void *user, int *removed);
```

- Miniatury `<dir>/<sha1>_<256|512|1024>.jpg`, bez powiększania mniejszych obrazów.
  Pipeline: libavcodec (`err_recognition` EXPLODE, limit 64 Mpx i 32 MB) →
  libswscale `SWS_AREA` do RGBA → alfa na białe tło → YUVJ420P → MJPEG q 3.
  Zapis atomowy: `.tmp` + `g_rename`.
- Obraz z katalogu: `cover`, `folder`, `front` (`.jpg`/`.png`, bez rozróżniania
  wielkości liter), na końcu `AlbumArt_*_Large.jpg`; pliki ukryte i systemowe są
  brane pod uwagę, nazwy od kropki nie.
- Kody: `INVAL`, `NOMEM`, `IO`, `FORMAT`, `TOO_BIG`. Błąd okładki nie przerywa
  skanu: utwór idzie bez niej (`covers_failed`).

### 5.4 `daemon/scanner.h` i `daemon/library.h`

```c
int  scanner_new(const scanner_config *config, scanner **out);
int  scanner_start(scanner *s, int64_t *scan_id);   /* niezaczęty skan nie jest dublowany */
void scanner_cancel_and_wait(scanner *s);
void scanner_free(scanner *s);

int  library_new(const library_config *config, library **out);
bool library_handles(protocol_cmd cmd);
int  library_command(library *lib, const protocol_command *cmd, protocol_response *resp);
void library_free(library *lib);
```

- Skaner: własny wątek i połączenie RW; paczki do 500 utworów albo co 1 s; postęp
  co 250 ms (`report`), koniec dokładnie raz na `scan_id` (także przerwany).
  `scanner_stats`: `total`, `scanned`, `changed`, `removed`, `failed`, `tags_read`,
  `covers_decoded`, `covers_generated`, `covers_failed`, `cancelled`.
- Na skan: cache obrazów (skrót → wynik) i okładek katalogów; po nieprzerwanym
  skanie `covers_sweep` usuwa miniatury bez wiersza w `covers`.
- Zniknięte pliki usuwa tylko pełny przegląd folderu (odłączony dysk niczego nie
  kasuje).
- `library` łączy wątki klientów ze skanerem. Kolejność blokad opisuje komentarz na
  początku `library.c`; callbacki skanera nie mogą brać blokad biblioteki.

### 5.5 `common/search.h`

```c
char *search_fold(const char *text);
char *search_default_db_path(void);
int  search_open(const char *db_path, search **out);   /* tylko odczyt, query_only */
int  search_query(search *s, const char *phrase, size_t limit, search_order order,
                  search_hit **hits, size_t *count);
void search_hits_free(search_hit *hits, size_t count);
void search_close(search *s);
```

- `search_fold`: poprawny UTF-8 → casefold → NFKD → bez znaków łączących → tabela
  (ł→l, đ/ð→d, ø→o, ß→ss, æ→ae, œ→oe, þ→th, ı→i, ħ→h, ŧ→t) → każdy znak niebędący
  literą ani cyfrą to jedna spacja.
- Zapytanie: słowa jako `"słowo"*` złączone AND; wybór N najlepszych po
  `bm25(tracks_fts, 10, 5, 2)`, potem kolejność RANK albo ALBUM (wykonawca albumu
  albo wykonawca, rok, album, płyta, ścieżka, plik).
- Kody: `INVAL`, `NOMEM`, `NO_DB` (demon jeszcze nie działał), `VERSION`, `SQL`.

### 5.6 `daemon/history.h` i zmiany w `daemon/controller.h`

```c
typedef struct {
    const char *uri;
    int64_t started_at; int32_t utc_offset_s;
    int64_t listened_ms; int64_t duration_ms;
    bool completed, skipped;
} controller_play;
/* controller_config: + void (*played)(void *user, const controller_play *play); */

bool history_counted(int64_t listened_ms, int64_t duration_ms);
int  history_new(const char *db_path, history **out);
void history_record(history *h, const controller_play *play);   /* tylko kolejka */
void history_flush(history *h);                                  /* testy */
void history_free(history *h);                                   /* dopisuje resztę */
```

- `played` jest wołany dokładnie raz na każde otwarcie utworu: przy końcu pliku
  i przejściu gapless (`completed`), przy `next`, `prev` do innego utworu i `play`
  z pozycją (`skipped`), przy `stop`, `queue_clear`, zakończeniu i błędzie pliku
  (oba false). `prev` po 3 s przewija na początek: to dalej ten sam wpis.
- Wątek historii zbiera paczkę z kolejki, dopasowuje utwór po `uri` (track_id
  i kopia tagów), dla plików spoza biblioteki czyta tagi pliku (przed
  `BEGIN IMMEDIATE`) i zapisuje wszystko jedną transakcją.
- `HISTORY_MIN_MS` 1000 (krótsze nie są zapisywane). `counted`: ≥ 30 s i (≥ połowa
  albo ≥ 4 min).
- `main.c`: `controller_free` (oddaje ostatni wpis) → `history_free` →
  `library_free` → `ipc_server_free`. Bez biblioteki nie ma też historii.

### 5.7 Protokół

Doszły polecenia `library_add_folder`, `library_remove_folder`, `library_folders`,
`library_scan` i zdarzenia `library_scan_progress` oraz `library_scan_finished`
(`docs/PROTOCOL.md`, przykłady w `tests/test_protocol.c`). Polecenia `library_*` nie
czekają w kolejce kontrolera. Zdarzenia skanu niosą `scan_id` i mogą wyprzedzić
odpowiedź na `library_scan`. Wyszukiwanie i historia nie zmieniły protokołu.

### 5.8 Programy

**`apollond`**: doszła opcja `--db <plik>` (bez niej `APOLLON_DB`, potem ścieżka
domyślna). Baza otwiera się po zajęciu kanału IPC. Gdy się nie da, demon działa bez
biblioteki i historii (ostrzeżenie w dzienniku, polecenia `library_*` → `bad_state`).

**`apollonctl`**

```
apollonctl [--ipc-name <nazwa>] [--apollond <ścieżka>] [--db <plik>] <polecenie>
  play --search <fraza>       zastąp kolejkę wynikami (porządek albumowy, do 1000)
  library add|remove <katalog>   library list
  scan                        skan z paskiem postępu
  search <fraza>              do 50 wyników wg trafności; czyta bazę sam, bez demona
```

Wiersz wyniku: `Tytuł — Wykonawca · Album  3:45`.

---

## 6. Testy

Nowe i zmienione w M3:

| Test Mesona | Program | Co sprawdza |
| --- | --- | --- |
| `db` | `test_db` | świeża baza, każda ścieżka migracji = schemat od zera, nieudana migracja, nowsza wersja, tożsamość albumu, foldery i konflikty, kaskady i triggery, okładka albumu, migracje 2–4 na starych danych, `plays`, tylko do odczytu, polskie ścieżki, dwaj pisarze |
| `tags` | `test_tags` | FLAC/MP3 z tagami z `.ffmeta`, zgadywanie ze ścieżki, okładki osadzone (front przed back), MP3 bez Xing, polskie nazwy |
| `scanner` | `test_scanner` | pierwszy i ponowny skan (zero `tags_read` bez zmian), zmiany i zniknięcia, przerwanie, okładki (jedno dekodowanie na obraz, ukryty `Folder.jpg`, sprzątanie miniatur), indeks wyszukiwania po skanie |
| `covers` | `test_covers` | skrót, rozmiary i proporcje miniatur, brak powiększania, przezroczystość, uszkodzone i za duże obrazy, wybór pliku z katalogu |
| `search` | `test_search` | składanie znaków, prefiksy, wiele słów, obie kolejności (te same wyniki, ALBUM po płytach i ścieżkach), aktualizacja indeksu przy zmianie tagów i usunięciu (`integrity-check`), tylko do odczytu, czas na 10 000 utworach |
| `history` | `test_history` | `counted` na granicach; dograne do końca (track_id, kopia tagów, `started_at`, `utc_offset_s`, `source`); pominięte po 10 s; pauza; przewinięcie; gapless przez trzy utwory; `next` przy przygotowanym następnym; `queue_clear`; krótsze niż 1 s; quit; historia po usunięciu utworu; plik spoza biblioteki; baza zajęta (polecenie < 200 ms) |
| `controller` | `test_controller` | + powody w callbacku `played` |
| `protocol` | `test_protocol` | + przykłady `library_*` |
| `apollonctl`, `apollonctl-format` | — | + `library`, `scan`, `search`, kolejka `play --search` w porządku albumowym, formatowanie postępu i wyników |

---

## 7. Czego nie sprawdzono i znane ograniczenia

**Sprawdzane ręcznie przez użytkownika po krokach:** skan prawdziwej biblioteki
(M3.3), okładki i miniatury (M3.4), wyszukiwanie i `play --search` (M3.5).
Historia (M3.6): do sprawdzenia ręcznego zostało odsłuchanie płyty z pominięciem
i pauzą, płyta gapless i zabicie demona w trakcie utworu (lista w opisie kroku).

**Nigdy nie uruchomione:**

- Warstwa `platform/posix/` (nadal nigdy nie kompilowana; nowe
  `platform_file_set_hidden_system` zwraca tam `UNSUPPORTED`).
- Biblioteka rzędu 50 000+ utworów i skan przez sieć (udział SMB).
- Prawdziwe statystyki z `plays` (M11): `counted` przy 30 s i 4 min sprawdza tylko
  funkcja `history_counted`, bo wyjście „null” gra w czasie rzeczywistym.

**Znane ograniczenia:**

- FTS5 kosztuje ok. 0,4 ms na zapisany utwór (zrzut przy SAVEPOINT); pierwszy skan
  2000 plików trwa ok. 9 s pod ASan.
- `track_changed` i `status` nadal nie niosą tytułu ani wykonawcy, tylko URI i format
  dźwięku. GUI w M4 weźmie je z bazy po `uri` albo protokół dostanie pola metadanych.
- Pierwsze `tags_read()` wycisza dziennik FFmpeg w całym procesie.
- Zabicie demona gubi wpis historii bieżącego utworu (dopuszczone w specyfikacji).
- Historia dotyczy tylko odtwarzania w demonie (`source = 'apollon'`); import
  Spotify dopiero w M11.
- Windows nie ma LeakSanitizera, więc wycieki sprawdzane są czytaniem kodu.
- Ograniczenia z M2 (gapless tylko w jednym formacie, konsola przy `--console`)
  bez zmian.

---

## 8. Stan gita

- `main` zawiera M3.1–M3.6 i ten raport, scalone fast-forward z gałęzi
  `m3-historia` (gałęzie kroków tworzą jedną liniową historię i wszystkie są w `main`).
- `origin` to `github.com/sp3c-trum/apollon`; `main` jest wypchnięty (zawiera też
  wcześniej niewypchnięte M1–M2). Gałęzie kroków zostały tylko lokalnie.
- Commity po polsku, `M3.x: opis`, ze stopką `Co-Authored-By`.

---

## 9. Co dalej: M4 — GUI

Kroki z `ROADMAP.md`: makiety w `docs/mockups/`, szkielet AdwApplication z klientem
IPC w pętli GLib i autostartem demona, `style.css` od pierwszego dnia, pasek boczny
i siatka albumów z miniaturami, widok albumu (GtkColumnView), dolny pasek
odtwarzania, widok „Teraz odtwarzane”.

Co z obecnego kodu ma znaczenie dla M4:

- **Dane biblioteki GUI czyta samo** z SQLite, tylko do odczytu, według
  `docs/DATABASE.md` (sekcja „Jak czytać”). Wersja schematu ma być dokładnie 4.
  Przydatne: `common/search.c` jako wzór otwarcia i zapytań, indeks
  `tracks(album_id, disc_no, track_no)` do listy utworów albumu, `albums.cover_id` →
  `covers.hash` → `covers_thumb_path`.
- **Miniatury** leżą obok bazy (`<katalog bazy>\covers\<sha1>_<rozmiar>.jpg`). 256 px
  do siatki, 512 do widoku albumu, 1024 do „Teraz odtwarzane”. Mniejsze oryginały
  nie są powiększane, więc plik 1024 może mieć mniej pikseli.
- **Odświeżanie widoków po skanie**: zdarzenie `library_scan_finished` (GUI jako
  klient `persistent` z `events`). Do decyzji, czy potrzebne będzie zdarzenie
  „biblioteka zmieniona” poza skanem.
- **Metadane bieżącego utworu**: patrz ograniczenie o `track_changed` wyżej;
  decyzja w planie M4.1 albo M4.5.
- **Klient IPC w GLib**: `client-cli/ctl_client.c` działa blokująco. GUI potrzebuje
  wersji asynchronicznej (GIO/GSource na named pipe), bez wątków dotykających GTK.
- **Style tylko w CSS** (`client-gtk/data/style.css`), a w C wyłącznie klasy, inaczej
  motywy z M7 nie zadziałają.
