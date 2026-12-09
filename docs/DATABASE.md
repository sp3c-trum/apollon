# apollon — baza biblioteki

Wersja schematu: **1**. Implementacja: `daemon/db.h`, `daemon/db.c` (migracje są tam
jako SQL). Testy: `tests/test_db.c`.

Ten dokument to kontrakt, tak jak `PROTOCOL.md`. GUI czyta bazę bezpośrednio z SQLite,
bez pośrednictwa demona, i opiera się na tym, co tu opisano. Zmieniasz schemat albo
znaczenie kolumny — zmień ten dokument, migrację i test jednocześnie.

## 1. Plik i dostęp

- Plik: `%LOCALAPPDATA%\apollon\library.db` na Windowsie,
  `$XDG_STATE_HOME/apollon/library.db` gdzie indziej (`g_get_user_state_dir()`).
  Obok niego SQLite trzyma `library.db-wal` i `library.db-shm`.
- Nadpisanie ścieżki: `apollond --db <plik>`, a bez tej opcji zmienna środowiska
  `APOLLON_DB`. Testy ustawiają `APOLLON_DB` w `add_test_setup`, więc żaden demon
  uruchomiony przez test nie dotyka bazy użytkownika.
- SQLite ≥ 3.35, z FTS5 (pakiet `sqlite3` z MSYS2; test `db` to sprawdza).

### Kto pisze

**Wyłącznie apollond.** Otwiera bazę do zapisu dopiero po zajęciu kanału IPC, więc
jedna instancja demona oznacza jeden proces piszący. Gdy bazy nie da się otworzyć, demon
zapisuje ostrzeżenie w dzienniku i działa dalej bez biblioteki (odtwarzanie jej nie
potrzebuje).

W samym demonie połączeń do zapisu jest kilka — polecenia biblioteki i skaner (każdy
we własnym wątku), później kolejne. Dlatego:

- **każda transakcja zapisu zaczyna się od `BEGIN IMMEDIATE`** — także pojedynczy zapis
  poza transakcją (`db.c` robi to sam). Transakcja odroczona, która najpierw czyta,
  a potem pisze, dostaje `SQLITE_BUSY` od razu, bez czekania na `busy_timeout`, gdy
  inne połączenie trzyma blokadę pisarza;
- transakcje zapisu są krótkie: skaner pisze paczkami (do 500 utworów albo co sekundę),
  a pliki czyta poza transakcją, więc pozostali czekają na blokadę najwyżej ułamek sekundy.

Ustawienia każdego połączenia do zapisu:

| Pragma | Wartość | Uwagi |
| --- | --- | --- |
| `journal_mode` | `WAL` | trwałe w pliku; czytelnicy nie blokują pisarza i odwrotnie |
| `synchronous` | `NORMAL` | bezpieczne przy WAL; utrata zasilania może cofnąć ostatnie transakcje, ale nie psuje pliku |
| `foreign_keys` | `ON` | bez tego nie działa kaskada z `folders` |
| `busy_timeout` | 5000 ms | `DB_BUSY_TIMEOUT_MS` |

### Jak czytać (GUI i inne programy)

1. Otwórz z `SQLITE_OPEN_READONLY` (bez `SQLITE_OPEN_CREATE`). Brak pliku oznacza, że
   demon jeszcze nigdy nie działał: pokaż pustą bibliotekę, nie twórz pliku.
2. Ustaw `PRAGMA query_only=1` i `busy_timeout` (np. 5000 ms).
3. Sprawdź `SELECT MAX(version) FROM schema_version`. **Inna wersja niż ta, którą znasz,
   to odmowa**, nie zgadywanie: starsza oznacza, że demon jeszcze nie zmigrował bazy,
   nowsza, że program jest starszy niż demon. Brak tabeli `schema_version` też jest odmową.
4. Transakcje odczytu krótkie. Otwarta transakcja odczytu trzyma migawkę i nie pozwala
   demonowi przewinąć pliku `-wal` (checkpoint), więc ten rośnie.
5. Nie zakładaj, że id są stałe między skanami: utwór usunięty i dodany ponownie
   dostaje nowe id. Trwałym kluczem utworu jest `uri`.

W C wszystko to robi `db_open(path, DB_READ_ONLY, &d)`.

## 2. Konwencje

- Tekst w UTF-8. Brak wartości (brak tagu, nieznany parametr) to zawsze `NULL`, nigdy
  `''` ani `0`.
- Daty (`*_at`): `INTEGER`, sekundy od epoki Unix, UTC.
- `mtime_us`: czas modyfikacji pliku w **mikrosekundach** od epoki Unix (dokładne
  porównanie przy ponownym skanie).
- `duration_ms`: milisekundy.
- Ścieżki: absolutne, w UTF-8, z ukośnikami `/` (`C:/Muzyka/Łąka/żółw.flac`).
- URI utworu: prefiks źródła i ścieżka, np. `local:C:/Muzyka/a.flac` (`SPEC.md`).
- ReplayGain: zysk w dB (`REAL`, np. `-6.5`), szczyt jako współczynnik amplitudy
  (`REAL`, 1.0 = pełna skala).

### Klucz tożsamości (`key`)

Wykonawców i albumy porównuje się bez rozróżniania wielkości liter, także liter spoza
ASCII (wbudowane w SQLite `NOCASE` zwija tylko ASCII, więc „Ł” i „ł” byłyby różne).
Dlatego demon zapisuje w kolumnie `key` napis po:

1. normalizacji Unicode NFKC (ligatury, znaki pełnej szerokości, twarde spacje),
2. `casefold` (np. „ẞ”/„ß” → „ss”, „Ł” → „ł”) i ponownym NFKC,
3. usunięciu białych znaków z brzegów i zamianie każdego ciągu białych znaków na
   jedną spację.

Klucz liczy wyłącznie demon (`db_key()`). Czytelnicy łączą tabele po `id`, nie po kluczu.

### Tożsamość albumu

Gdy utwór ma tag **MusicBrainz Album Id** (`MUSICBRAINZ_ALBUMID`, w MP3 ramka TXXX
„MusicBrainz Album Id”), to on wyznacza album. W przeciwnym razie album to para
**(wykonawca albumu, a gdy go brak — wykonawca utworu; tytuł albumu)**. W obu
przypadkach porównujemy klucze:

```
albums.key = 'mb:' || key(musicbrainz_album_id)                  -- gdy utwór ma MBID
albums.key = key(album_artist ?: artist) || U+001F || key(album)  -- gdy nie ma
```

- Dwa wydania o tym samym wykonawcy i tytule, ale różnych MBID (np. oryginał i reedycja),
  to dwa albumy. Ten sam MBID przy innej pisowni tytułu albo wykonawcy to jeden album.
- Utwór bez MBID trafia do innego albumu niż utwory z MBID, nawet gdy wykonawca i tytuł
  się zgadzają. Album otagowany tylko częściowo (część utworów z MBID, część bez) rozpada
  się więc na dwa. Naprawia się to tagami, nie w bazie.
- Utwór bez tagu album nie ma albumu, nawet gdy ma MBID.
- Składanka (różni wykonawcy utworów, wspólny `album_artist`, np. „Różni wykonawcy”)
  to jeden album.
- Ten sam tytuł u dwóch wykonawców bez wspólnego `album_artist` to dwa albumy.
- Utwór bez tagu album (albo z samymi spacjami) ma `album_id = NULL`.
- Album bez żadnego wykonawcy ma `artist_id = NULL`.
- Tytuł albumu, jego wykonawca (`artist_id`) i nazwa wykonawcy pochodzą od pierwszego
  zapisanego utworu. `year` i `cover_id` albumu pochodzą od pierwszego utworu, który je ma.

## 3. Tabele

### `schema_version`

| Kolumna | Typ | Opis |
| --- | --- | --- |
| `version` | INTEGER PK | numer wykonanej migracji |
| `applied_at` | INTEGER NOT NULL | kiedy ją wykonano |

Jeden wiersz na migrację. Bieżąca wersja to `MAX(version)`.

### `folders` — katalogi z muzyką

| Kolumna | Typ | Opis |
| --- | --- | --- |
| `id` | INTEGER PK | |
| `path` | TEXT NOT NULL UNIQUE | ścieżka katalogu w postaci znormalizowanej (niżej) |
| `added_at` | INTEGER NOT NULL | |
| `scanned_at` | INTEGER | koniec ostatniego pełnego skanu; `NULL` = jeszcze nie skanowany |

Postać ścieżki (`db_folder_normalize()`):

- absolutna i w UTF-8; ścieżka względna jest odrzucana,
- bez `.` i `..`, z ukośnikami `/`, bez podwójnych ukośników,
- bez końcowego `/`, z wyjątkiem korzenia (`C:/`, `/`),
- litera dysku wielka (`c:\muzyka\` → `C:/muzyka`); reszta liter bez zmian.

**Foldery się nie pokrywają.** Folder równy już dodanemu, leżący w nim albo go
zawierający jest odrzucany (`DB_ERR_CONFLICT`, razem z id tamtego folderu). Dzięki temu
każdy plik należy do najwyżej jednego folderu, a usunięcie folderu nie zabiera utworów
z innego. Porównanie idzie po całych członach ścieżki: `C:/Muzyka2` nie leży
w `C:/Muzyka`. Na Windowsie wielkość liter nie ma znaczenia (`C:/MUZYKA/Rock` leży
w `C:/Muzyka`), na innych systemach ma.

### `artists`

| Kolumna | Typ | Opis |
| --- | --- | --- |
| `id` | INTEGER PK | |
| `name` | TEXT NOT NULL | pisownia z pierwszego utworu |
| `key` | TEXT NOT NULL UNIQUE | klucz tożsamości |

Wykonawcą jest zarówno wykonawca utworu (`tracks.artist_id`), jak i wykonawca albumu
(`albums.artist_id`). Napis z tagu traktujemy jako całość: „A feat. B” to jeden wykonawca.

### `covers`

| Kolumna | Typ | Opis |
| --- | --- | --- |
| `id` | INTEGER PK | |
| `hash` | TEXT NOT NULL UNIQUE | skrót treści obrazka (szesnastkowo); ten sam obrazek w wielu plikach to jeden wiersz |
| `mime` | TEXT | np. `image/jpeg` |
| `width`, `height` | INTEGER | piksele oryginału |
| `added_at` | INTEGER NOT NULL | |

Miniatury i ich ścieżki dojdą w M3.4.

### `albums`

| Kolumna | Typ | Opis |
| --- | --- | --- |
| `id` | INTEGER PK | |
| `key` | TEXT NOT NULL UNIQUE | tożsamość albumu (wyżej) |
| `title` | TEXT NOT NULL | tytuł do wyświetlania |
| `artist_id` | INTEGER → `artists` | wykonawca albumu |
| `musicbrainz_album_id` | TEXT | MBID z pierwszego utworu albumu; `NULL`, gdy album nie pochodzi z MBID |
| `year` | INTEGER | |
| `cover_id` | INTEGER → `covers`, ON DELETE SET NULL | okładka albumu |
| `added_at` | INTEGER NOT NULL | |

### `tracks`

| Kolumna | Typ | Opis |
| --- | --- | --- |
| `id` | INTEGER PK | |
| `uri` | TEXT NOT NULL UNIQUE | trwały klucz utworu |
| `path` | TEXT NOT NULL | ścieżka pliku |
| `folder_id` | INTEGER → `folders`, ON DELETE CASCADE | folder, z którego pochodzi utwór |
| `mtime_us` | INTEGER | czas modyfikacji pliku (µs) |
| `size` | INTEGER | rozmiar pliku w bajtach |
| `title` | TEXT | tagi dosłownie, do wyświetlania |
| `artist` | TEXT | |
| `album_artist` | TEXT | |
| `album` | TEXT | |
| `musicbrainz_album_id` | TEXT | tag MusicBrainz Album Id, dosłownie |
| `artist_id` | INTEGER → `artists` | wykonawca utworu (z `artist`) |
| `album_id` | INTEGER → `albums` | album (tożsamość wyżej) |
| `track_no`, `track_total` | INTEGER | numer ścieżki i liczba ścieżek |
| `disc_no`, `disc_total` | INTEGER | numer dysku i liczba dysków |
| `year` | INTEGER | |
| `genre` | TEXT | |
| `duration_ms` | INTEGER | |
| `codec` | TEXT | `flac`, `mp3`, … |
| `sample_rate` | INTEGER | Hz |
| `bits_per_sample` | INTEGER | `NULL` dla formatów stratnych |
| `channels` | INTEGER | |
| `bitrate_kbps` | INTEGER | |
| `rg_track_gain`, `rg_track_peak` | REAL | ReplayGain utworu |
| `rg_album_gain`, `rg_album_peak` | REAL | ReplayGain albumu |
| `cover_id` | INTEGER → `covers`, ON DELETE SET NULL | okładka utworu |
| `added_at` | INTEGER NOT NULL | pierwsze dodanie; zostaje przy aktualizacji |
| `updated_at` | INTEGER NOT NULL | ostatni zapis tagów |

Teksty tagów (`artist`, `album` …) są zapisane dosłownie, do wyświetlania. Do grupowania
służą `artist_id` i `album_id`.

### Indeksy

`tracks(folder_id)`, `tracks(album_id, disc_no, track_no)` (lista utworów albumu
w kolejności), `tracks(artist_id)`, `tracks(cover_id)`, `albums(artist_id)`,
`albums(cover_id)`.

## 4. Niezmienniki

Pilnują ich triggery, więc obowiązują przy każdym zapisie, także przez kaskadę:

- **Nie ma albumu bez utworów.** Gdy ostatni utwór albumu zostanie usunięty albo
  przeniesiony do innego albumu (zmiana tagów), album znika.
- **Nie ma wykonawcy bez utworów i albumów.**
- **Nie ma okładki, do której nie odwołuje się żaden utwór ani album.** Wyjątek: okładka
  zapisana przez skaner tuż przed utworem, którego zapis się nie powiódł.
- **Usunięcie folderu** usuwa jego utwory (`ON DELETE CASCADE`), a triggery sprzątają
  albumy, wykonawców i okładki, które przez to straciły odwołania. Album obecny w dwóch
  folderach zostaje, dopóki ma utwory w którymkolwiek.
- Albumu ani wykonawcy, do którego coś się odwołuje, nie da się usunąć ręcznie
  (klucz obcy bez kaskady).

## 5. Migracje

- Lista numerowanych migracji w `daemon/db.c` (`db_migrations`), od 1, bez przerw.
  `DB_SCHEMA_VERSION` to numer ostatniej.
- Każda migracja idzie w osobnej transakcji `BEGIN IMMEDIATE`, razem ze swoim wpisem
  w `schema_version`. Błąd cofa tylko tę migrację, a baza zostaje w poprzedniej wersji.
- Demon migruje przy otwarciu. Baza w wersji nowszej niż znana: odmowa (`DB_ERR_VERSION`)
  bez żadnej zmiany w pliku, demon działa bez biblioteki.
- **Wydanej migracji nie wolno zmieniać**, można tylko dopisać następną.
- Przebudowa tabeli (nowa tabela, kopia, zmiana nazwy) wymaga `PRAGMA foreign_keys=OFF`
  przed transakcją i `PRAGMA foreign_key_check` przed jej zatwierdzeniem. Wewnątrz
  transakcji ta pragma nie działa.
- Test `db` sprawdza każdą migrację od pustej bazy i od każdej poprzedniej wersji: schemat
  ma wyjść identyczny jak w bazie tworzonej od zera.

| Wersja | Zmiana |
| --- | --- |
| 1 | `folders`, `artists`, `covers`, `albums`, `tracks`, indeksy i triggery sprzątające |

Zaplanowane: indeks FTS5 `tracks_fts` (M3.5), tabela `plays` (M3.6).
