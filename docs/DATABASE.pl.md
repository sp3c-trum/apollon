# apollon — baza biblioteki

[English](DATABASE.md) · **Polski**

Wersja schematu: **14**. Implementacja: `daemon/db.h`, `daemon/db.c` (migracje są tam
jako SQL). Testy: `tests/test_db.c`.

Ten dokument to kontrakt, tak jak `PROTOCOL.md`. GUI czyta bazę bezpośrednio z SQLite,
bez pośrednictwa demona, i opiera się na tym, co tu opisano. Zmieniasz schemat albo
znaczenie kolumny — zmień ten dokument, migrację i test jednocześnie.

## 1. Plik i dostęp

- Plik: `%LOCALAPPDATA%\apollon\library.db` na Windowsie,
  `$XDG_STATE_HOME/apollon/library.db` gdzie indziej (`g_get_user_state_dir()`);
  w wersji przenośnej (`portable.ini`, `common/paths.h`) `<program>\data\library.db`.
  Obok niego SQLite trzyma `library.db-wal` i `library.db-shm`.
- Nadpisanie ścieżki: `apollond --db <plik>`, a bez tej opcji zmienna środowiska
  `APOLLON_DB`. Testy ustawiają `APOLLON_DB` w `add_test_setup`, więc żaden demon
  uruchomiony przez test nie dotyka bazy użytkownika.
- SQLite ≥ 3.35, z FTS5 (pakiet `sqlite3` z MSYS2; test `db` to sprawdza).

Tekstów utworów w bazie nie ma: demon czyta je z plików na żądanie (`lyrics_get`,
`PROTOCOL.md` „Teksty utworów”).

### Kto pisze

**Wyłącznie apollond.** Otwiera bazę do zapisu dopiero po zajęciu kanału IPC, więc
jedna instancja demona oznacza jeden proces piszący. Gdy bazy nie da się otworzyć, demon
zapisuje ostrzeżenie w dzienniku i działa dalej bez biblioteki (odtwarzanie jej nie
potrzebuje).

W samym demonie połączeń do zapisu jest kilka, każde we własnym wątku: polecenia
biblioteki, skaner i historia odsłuchań (`daemon/history.c`). Dlatego:

- **każda transakcja zapisu zaczyna się od `BEGIN IMMEDIATE`** — także pojedynczy zapis
  poza transakcją (`db.c` robi to sam). Transakcja odroczona, która najpierw czyta,
  a potem pisze, dostaje `SQLITE_BUSY` od razu, bez czekania na `busy_timeout`, gdy
  inne połączenie trzyma blokadę pisarza;
- transakcje zapisu są krótkie: skaner pisze paczkami (do 500 utworów albo co sekundę),
  a pliki czyta poza transakcją, więc pozostali czekają na blokadę najwyżej ułamek sekundy.
  Historia tak samo: tagi plików spoza biblioteki czyta przed `BEGIN IMMEDIATE`.

Ustawienia każdego połączenia do zapisu:

| Pragma | Wartość | Uwagi |
| --- | --- | --- |
| `journal_mode` | `WAL` | trwałe w pliku; czytelnicy nie blokują pisarza i odwrotnie |
| `synchronous` | `NORMAL` | bezpieczne przy WAL; utrata zasilania może cofnąć ostatnie transakcje, ale nie psuje pliku |
| `foreign_keys` | `ON` | bez tego nie działa kaskada z `folders` ani z `playlists` |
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

W C wszystko to robi `db_open(path, DB_READ_ONLY, &d)` w demonie, a w klientach
`db_read_open()` z `common/db_read.h` (z niego korzystają `search_open()`,
`common/library_query.h` i `common/playlist_read.h`).

## 2. Konwencje

- Tekst w UTF-8. Brak wartości (brak tagu, nieznany parametr) to zawsze `NULL`, nigdy
  `''` ani `0`.
- Daty (`*_at`): `INTEGER`, sekundy od epoki Unix, UTC.
- `mtime_us`: czas modyfikacji pliku w **mikrosekundach** od epoki Unix (dokładne
  porównanie przy ponownym skanie).
- `duration_ms`: milisekundy.
- Ścieżki: absolutne, w UTF-8, z ukośnikami `/` (`C:/Muzyka/Łąka/żółw.flac`).
- URI utworu: prefiks źródła i ścieżka, np. `local:C:/Muzyka/a.flac` (`SPEC.md`).
  Ścieżka w `local:` ma postać kanoniczną (`uri_normalize()` z `common/uri.h`, ta sama
  reguła co dla folderów niżej); na Windowsie demon dodatkowo bierze pisownię wielkości
  liter z `tracks.uri`, gdy utwór biblioteki różni się tylko nią (`PROTOCOL.md` §3).
  Dlatego `uri` w `tracks`, `plays` i `playlist_items` porównuje się zwykłym `=`.
- W Opusie zysk pochodzi z tagów `R128_TRACK_GAIN` / `R128_ALBUM_GAIN` (przeliczony na skalę
  ReplayGain: wartość / 256 + 5 dB), a bez nich z `REPLAYGAIN_*`; szczyt zwykle jest nieznany.
- ReplayGain: zysk w dB (`REAL`, np. `-6.5`), szczyt jako współczynnik amplitudy
  (`REAL`, 1.0 = pełna skala). Wartości niepoprawne w tagach (śmieci po liczbie,
  |zysk| > 60 dB, szczyt ≤ 0 albo > 100) to `NULL`. Zastosowane wzmocnienie liczy demon
  i podaje w protokole (`replaygain_db`); klient nie wyprowadza go z tych kolumn.

### Klucz tożsamości (`key`)

Wykonawców i albumy porównuje się bez rozróżniania wielkości liter, także liter spoza
ASCII (wbudowane w SQLite `NOCASE` zwija tylko ASCII, więc „Ł” i „ł” byłyby różne).
Dlatego demon zapisuje w kolumnie `key` napis po:

1. normalizacji Unicode NFKC (ligatury, znaki pełnej szerokości, twarde spacje),
2. `casefold` (np. „ẞ”/„ß” → „ss”, „Ł” → „ł”) i ponownym NFKC,
3. usunięciu białych znaków z brzegów i zamianie każdego ciągu białych znaków na
   jedną spację.

Regułę ma jedno miejsce: `identity_key()` w `common/identity.c` (`db_key()` ją woła).
W tabelach biblioteki klucz zapisuje wyłącznie demon, a czytelnicy łączą je po `id`.
Statystyki liczą ten sam klucz z kopii tagów w `plays` (niżej, „Statystyki”).
Zmiana reguły to nowa migracja przeliczająca `artists.key` i `albums.key`.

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
- **Składanki bez wykonawcy albumu.** Wiele plików nie ma tagu `album_artist`, więc po
  każdym skanie, który coś zmienił, `db_albums_regroup()` (reguła: `daemon/album_group.c`)
  patrzy na utwory z jednego katalogu o tym samym tytule albumu; podkatalogi „CD1”,
  „Disc 2” liczą się do katalogu nad nimi:
  - jeden `album_artist` w części utworów → cały album należy do niego;
  - „A” i „A feat. B” → album A; wykonawca ponad połowy utworów → jego album;
  - poza tym składanka: `artist_id = NULL`, `key = 'va:' || katalog || U+001F || key(album)`.
    Klienci pokazują wtedy „Różni wykonawcy” (album bez wykonawcy, choć utwory go mają).
  Różni wykonawcy łączą się tylko, gdy wszystkie utwory mają numer ścieżki i żaden numer nie
  należy do dwóch wykonawców. Tytuł ucięty do 30 znaków (ID3v1) dołącza do jedynego
  dłuższego z tego katalogu, którego jest początkiem. Kolumny z tagami (`album`,
  `album_artist`…) i pliki się nie zmieniają. Utworów z MBID reguła nie dotyczy.
- Poza tym ten sam tytuł u dwóch wykonawców bez wspólnego `album_artist` to dwa albumy.
- Utwór bez tagu album (albo z samymi spacjami) ma `album_id = NULL`.
- Album bez żadnego wykonawcy ma `artist_id = NULL`.
- Tytuł albumu, jego wykonawca (`artist_id`) i nazwa wykonawcy pochodzą od pierwszego
  zapisanego utworu. `year` albumu pochodzi od pierwszego zapisanego utworu, który go ma.
- **Okładka albumu** (`albums.cover_id`) to okładka jego pierwszego utworu, który ją ma.
  „Pierwszy” w kolejności: płyta, ścieżka, ścieżka pliku; utwory bez numeru płyty albo
  ścieżki idą na koniec. Triggery (migracja 2) liczą ją od nowa przy każdym dodaniu,
  zmianie i usunięciu utworu, więc zmiana okładki pierwszego utworu albo jego usunięcie
  przenosi okładkę albumu na następny.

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
| `hash` | TEXT NOT NULL UNIQUE | SHA-1 treści obrazka, szesnastkowo, małymi literami; ten sam obrazek w wielu plikach to jeden wiersz |
| `mime` | TEXT | `image/jpeg` albo `image/png` (format oryginału) |
| `width`, `height` | INTEGER | piksele oryginału |
| `added_at` | INTEGER NOT NULL | |

Skąd skaner bierze okładkę utworu:

1. Obraz osadzony w pliku (FLAC `PICTURE`, MP3 `APIC`). Przy kilku wygrywa
   „Cover (front)”, a bez niego pierwszy.
2. Gdy go nie ma albo jest uszkodzony: plik w katalogu utworu, bez rozróżniania wielkości
   liter, w kolejności `cover`, `folder`, `front` (`.jpg`, `.jpeg`, `.png`), na końcu
   `AlbumArt_*_Large.jpg` (Windows Media Player). Pliki ukryte i systemowe też się liczą,
   bo tak zapisuje `Folder.jpg` WMP. Pomijane są tylko nazwy zaczynające się od kropki.

Obsługiwane formaty to JPEG i PNG. Obraz uszkodzony, większy niż 32 MB albo ponad 64 Mpx
jest pomijany, a utwór zapisuje się bez okładki; skan idzie dalej.

#### Miniatury

Obrazów w bazie nie ma, są tylko pliki JPEG obok niej:

```
<katalog bazy>/covers/<hash>_<rozmiar>.jpg      rozmiar: 256, 512, 1024
```

Przy domyślnej bazie to `%LOCALAPPDATA%\apollon\covers\`. Baza z `--db` albo
`APOLLON_DB` ma swój katalog `covers` obok siebie.

- `<rozmiar>` to dłuższy bok w pikselach, z zachowaniem proporcji. **Bez powiększania**:
  oryginał mniejszy niż rozmiar daje plik w rozmiarze oryginału (okładka 300×600 ma
  `_1024.jpg` 300×600). Wszystkie trzy pliki istnieją zawsze, więc GUI nie musi
  sprawdzać, który jest.
- Przeznaczenie: 256 do siatek i list, 512 do większych kafelków i ekranów HiDPI, 1024 do
  widoku „Teraz odtwarzane” i rozmytego tła.
- Przezroczystość PNG ląduje na białym tle.
- Gdy wiersz jest w `covers`, wszystkie jego miniatury już są na dysku: demon zapisuje
  je przed wierszem, przez plik tymczasowy i zmianę nazwy, więc czytelnik nie trafi na
  połowę pliku.
- Miniatury bez wiersza w `covers` (np. po usunięciu folderu) skaner usuwa na końcu
  pełnego, nieprzerwanego skanu.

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
| `tags_version` | INTEGER NOT NULL | wersja reguł, którymi czytano tagi (`TAGS_VERSION`, niżej); 0 = sprzed migracji 10 |
| `untagged` | INTEGER NOT NULL | 1 = plik bez tagów: brak wykonawcy (także wykonawcy albumu) i tytułu; puste i same spacje to brak (migracja 13). Kolumny `title`, `artist` i `album` mogą mieć wtedy wartości zgadnięte ze ścieżki |
| `tags_origin` | INTEGER NOT NULL | 0 = tagi z pliku, 1 = z rozpoznania zapisanego tylko w bibliotece (migracja 14). Taki plik nadal ma `untagged` = 1, ale nie liczy się do „bez tagów”; skan zachowuje jego wartości i okładkę, dopóki plik nie dostanie własnych tagów |
| `cover_id` | INTEGER → `covers`, ON DELETE SET NULL | okładka utworu |
| `added_at` | INTEGER NOT NULL | pierwsze dodanie; zostaje przy aktualizacji |
| `updated_at` | INTEGER NOT NULL | ostatni zapis tagów |
| `search_title` | TEXT | `title` po `search_fold()` (wyszukiwanie, niżej) |
| `search_artist` | TEXT | `artist`, a gdy `album_artist` jest inny — oba, po `search_fold()` |
| `search_album` | TEXT | `album` po `search_fold()` |

**Ponowny odczyt tagów** (migracja 10). Skan przyrostowy pomija pliki o tym samym `mtime`
i rozmiarze, więc poprawka w czytaniu tagów nie dotarłaby do nich. Gdy `tags_version`
wiersza jest niższa niż `TAGS_VERSION` (`daemon/tags.h`), skan czyta z niezmienionego pliku
sam ReplayGain i brak tagów, i poprawia tylko `rg_*`, `untagged` i `tags_version` (`db_track_retag`): id, tytuły,
okładki, indeks wyszukiwania i historia zostają. Pliku, którego nie da się przeczytać,
dotyczy to przy następnym skanie. Demon zleca taki skan sam, raz: na starcie, gdy
biblioteka ma foldery, a w `settings` nie ma `tags_version` równej bieżącej. Wiersz ten
zapisuje dopiero skończony, nieprzerwany skan.

Teksty tagów (`artist`, `album` …) są zapisane dosłownie, do wyświetlania. Do grupowania
służą `artist_id` i `album_id`.

### Indeksy

`tracks(folder_id)`, `tracks(album_id, disc_no, track_no)` (lista utworów albumu
w kolejności), `tracks(artist_id)`, `tracks(cover_id)`, `albums(artist_id)`,
`albums(cover_id)`.

### `tracks_fts` — wyszukiwanie

Tabela FTS5 typu external content nad `tracks`: tekst trzyma `tracks`, a `tracks_fts`
sam indeks. Ma kolumny `search_title`, `search_artist` i `search_album`, nazwane jak
w `tracks`, bo stamtąd `rebuild` czyta tekst. `rowid` = `tracks.id`.

```
fts5(search_title, search_artist, search_album, content='tracks', content_rowid='id',
     tokenize='unicode61 remove_diacritics 2', prefix='2 3')
```

- **Indeksowany jest tekst złożony** przez `search_fold()` z `common/search.c`. Tej samej
  funkcji używa zapytanie, więc obie strony składają znaki tak samo:
  - bez znaków diakrytycznych (NFKD, potem usunięcie znaków łączących);
  - litery, których Unicode nie rozkłada, z tabeli: ł→l, đ/ð→d, ø→o, ß→ss, æ→ae, œ→oe,
    þ→th, ı→i, ħ→h, ŧ→t;
  - małymi literami (casefold);
  - wszystko, co nie jest literą ani cyfrą, to pojedynczy odstęp.

  „Zażółć gęślą jaźń” → `zazolc gesla jazn`, „ŁÓDŹ” → `lodz`. Sam `unicode61
  remove_diacritics` nie zamienia „ł” na „l”, stąd własne składanie.
- **Aktualizację robią triggery** `tracks_fts_insert`, `tracks_fts_delete` (także przy
  kaskadzie z `folders`) i `tracks_fts_update` (zmiana `search_*`), w tej samej
  transakcji co zapis do `tracks`. Kolumny `search_*` wypełnia demon w `db_track_put`.
- **Zmiana reguł `search_fold()` wymaga nowej migracji**, która przelicza `search_*`
  (`UPDATE tracks SET search_title = apollon_fold(title), …`) i przebudowuje indeks
  (`INSERT INTO tracks_fts(tracks_fts) VALUES('rebuild')`). `apollon_fold()` to funkcja
  SQL rejestrowana na połączeniach do zapisu demona; czytelnicy jej nie mają
  i nie potrzebują.

**Jak szukać** (to robi `search_query()`):

- fraza → `search_fold()` → słowa → `"słowo"*` złączone spacjami, czyli każde słowo jako
  prefiks, wszystkie wymagane, w dowolnej kolumnie i kolejności. Po składaniu słowa mają
  same litery i cyfry, więc nic z frazy nie staje się składnią FTS5;
- trafność: `bm25(tracks_fts, 10, 5, 2)` (tytuł > wykonawca > album);
- kolejność albumowa (np. kolejka z wyników): wykonawca albumu (bez niego wykonawca),
  `albums.year`, album, płyta, ścieżka, ścieżka pliku; braki na końcu. Zbiór wyników to
  zawsze N najtrafniejszych, a kolejność tylko je układa.

**Wyszukiwanie w GUI** (`search_all()`, M6.6) czyta te same kolumny, bez migracji:

- kandydaci utworów z `tracks_fts` (jak wyżej; fraza krótsza niż 3 znaki bez `bm25`,
  najpierw trafienia w tytule) i — dla fraz od 3 znaków po złożeniu — `instr()` na
  `tracks.search_*` (dopasowanie w środku słowa, bez indeksu);
- tier liczony w C na złożonych polach: EXACT (fraza = tytuł, „wykonawca tytuł”,
  „tytuł wykonawca”), WORD_PREFIX (każde słowo frazy początkiem słowa któregoś pola),
  INFIX; kolejność: tier, odsłuchania (`plays`, `counted = 1`), nazwa, id;
- albumy (`albums.title` + wykonawca albumu) i wykonawcy (`artists.name`) porównywane
  w C ze składanych nazw trzymanych w pamięci; playlisty po `playlists.name`;
- całość w jednej transakcji odczytu; pamięć nazw i odsłuchań odświeżana, gdy zmieni
  się `PRAGMA data_version` (odsłuchania doczytywane przyrostowo po `plays.id`).

### `plays` — historia odsłuchań

Jeden wiersz to jedno odtworzenie utworu. Pisze wyłącznie demon. Kontroler zgłasza
koniec odtworzenia, a do bazy zapisuje je wątek historii (`daemon/history.c`) poza
wątkiem kontrolera i audio. Dane zostają na komputerze. Z tej tabeli liczone są
statystyki („Statystyki” niżej).

| Kolumna | Typ | Znaczenie |
| --- | --- | --- |
| `id` | INTEGER PK | kolejność zapisu |
| `uri` | TEXT NOT NULL | utwór; **trwały klucz** (jak `tracks.uri`) |
| `track_id` | INTEGER → `tracks(id)` ON DELETE SET NULL | utwór biblioteki w chwili zapisu; NULL dla plików spoza biblioteki i po usunięciu utworu |
| `started_at` | INTEGER NOT NULL | początek odtwarzania, sekundy Unix UTC; dla utworu otwartego w pauzie (kolejka odtworzona na starcie demona, `next` w pauzie) chwila wznowienia. Wpisy sprzed M11.1 mają w tych przypadkach chwilę otwarcia |
| `utc_offset_s` | INTEGER NOT NULL | przesunięcie strefy lokalnej względem UTC **w chwili początku**, w sekundach (Polska: 3600 zimą, 7200 latem) |
| `listened_ms` | INTEGER NOT NULL | faktycznie przesłuchany czas: bez pauz i fragmentów pominiętych przewijaniem; fragment odsłuchany dwa razy (np. `prev` po 3 s przewija na początek) liczy się dwa razy |
| `duration_ms` | INTEGER | długość utworu; NULL = nieznana |
| `completed` | INTEGER NOT NULL | 1: dograny do końca (koniec pliku albo przejście bez przerwy do następnego) |
| `skipped` | INTEGER NOT NULL | 1: przed końcem przejście do innego utworu (`next`, `prev`, `play` z pozycją) |
| `counted` | INTEGER NOT NULL | 1: odtworzenie liczy się do statystyk (reguła niżej) |
| `title`, `artist`, `album`, `album_artist` | TEXT | kopia tagów z chwili odtworzenia: z biblioteki, a dla pliku spoza niej z samego pliku (tytuł może być zgadnięty z nazwy) |
| `source` | TEXT NOT NULL DEFAULT `'apollon'` | skąd wpis: `'apollon'` (odtwarzanie w demonie); od M11 `'spotify'` (import historii) |

- **Kiedy powstaje wiersz.** Przy końcu pliku, przejściu bez przerwy, `next`, `prev` do
  innego utworu, `play` z pozycją, `stop`, `queue_clear`, `queue_replace` i zakończeniu
  demona. `stop`, `queue_clear`, `queue_replace`, zakończenie demona i błąd pliku w trakcie dają `completed = 0`
  i `skipped = 0`. **Odtworzenia krótsze niż 1 s nie są zapisywane wcale.**
- **`counted`** = `listened_ms ≥ 30 000` i (`listened_ms ≥ duration_ms / 2` albo
  `listened_ms ≥ 240 000`). Przy nieznanej długości zostaje sam warunek 4 minut. To
  reguła w stylu Last.fm: liczy się słuchanie, nie przewinięcie.
- **Czas lokalny** wpisu to `started_at + utc_offset_s`. Do godzin dnia i dni tygodnia
  (M11) używaj tego, a nie bieżącej strefy komputera: przesunięcie jest zapisane
  w każdym wierszu osobno, więc czas letni i podróże się zgadzają. Przykład w SQLite:
  `strftime('%H', started_at + utc_offset_s, 'unixepoch')`.
- **Grupowanie w statystykach:** „Statystyki” niżej. `track_id` bywa NULL.
- **`source`.** Wiersze z importu (`'spotify'`, M11) mogą nie mieć części pól albo mieć
  je w innym znaczeniu (np. `uri` z innym prefiksem). Opis przyjdzie razem z importem.
  Zapytania o odtwarzanie w apollonie filtrują `source = 'apollon'`.
- **Zabicie demona** w trakcie utworu gubi wpis bieżącego utworu i ewentualnie
  niezapisaną kolejkę wątku historii. Przy zwykłym zakończeniu (quit) bieżący utwór
  dostaje wpis.

Indeksy: `plays(started_at)`, `plays(uri)`, `plays(track_id)` (bez niego `ON DELETE SET
NULL` przeglądałby całą tabelę przy każdym usunięciu utworu) i `plays(counted, track_id)`
(migracja 5): liczba odsłuchań na utwór (`WHERE counted = 1 GROUP BY track_id`) idzie
po samym indeksie — GUI liczy z niej kolejność „Najczęściej słuchani” przy każdym
odczycie biblioteki.

### Statystyki (`common/stats.h`, M11.1 i M11.3)

Czytane z `plays` jednym przebiegiem **całej** tabeli w jednej migawce, bez własnych tabel
i indeksów: odkrycia i serie i tak potrzebują całej historii. Definicje:

- **Odsłuchanie** (`plays` w wynikach): wpis z `counted = 1`.
- **Czas słuchania**: suma `listened_ms` **wszystkich** wpisów, także pominiętych i za
  krótkich na odsłuchanie — to dźwięk, który naprawdę zagrał. Tak samo w podsumowaniu,
  dniach i rankingach.
- **Rankingi** i liczby różnych utworów, albumów i wykonawców: tylko pozycje z co najmniej
  jednym odsłuchaniem. Kolejność: odsłuchania, czas, nazwa (po `search_fold()`).
- **Dzień ze słuchaniem**: dzień z co najmniej jednym odsłuchaniem (`counted = 1`). Dzień
  z samymi pominiętymi utworami ma słupek na wykresie dni, ale nie liczy się ani do liczby
  dni, ani do serii. (W M11.1 wystarczał dowolny wpis.)
- **Dzień** wpisu to `(started_at + utc_offset_s) / 86400`, czyli data na zegarze w chwili
  początku. Odtworzenie przez północ należy w całości do dnia, w którym się zaczęło.
- **Okresy** są kalendarzowe: tydzień od poniedziałku do niedzieli, miesiąc, rok; „cały
  czas” od pierwszego do ostatniego dnia z wpisem. Zakres to dni `[od, do)`.
- **Poprzedni okres** ma tyle samo dni i kończy się tuż przed bieżącym (dla marca to 31 dni
  przed 1 marca, nie luty). Gdy okres trwa, po obu stronach liczą się tylko dni do
  dzisiejszego włącznie: w środę porównywane są poniedziałek–środa z obu tygodni. „Cały
  czas” nie ma porównania.
- **Godzina** (mapa nawyków, 7 dni × 24 godziny) to godzina na tym samym zegarze: strefa
  i czas letni z chwili odtworzenia, nie dzisiejsze. Cały wpis należy do godziny, w której
  się zaczął, więc suma pól = czas słuchania okresu. Przy cofnięciu zegara obie godziny 2:00
  trafiają do jednego pola, a pominięta przy zmianie na letni zostaje pusta.
- **Odkrycie**: utwór albo wykonawca, którego **pierwsze odsłuchanie w całej historii** wypada
  w okresie. Samo pominięcie wcześniej się nie liczy. Tożsamość jest ta sama co w rankingach,
  więc zmiana tagów albo przeniesienie pliku nie robi z utworu odkrycia (obie naraz — tak,
  bo nic go już nie łączy ze starymi wpisami). Wykonawca nie jest odkryciem także wtedy, gdy
  któryś jego utwór z okresu był już słuchany pod innym wykonawcą (poprawiony tag). „Cały
  czas” nie ma odkryć.
- **Seria**: kolejne dni ze słuchaniem bez przerwy; jeden dzień przerwy ją kończy. Liczą się
  daty, nie doby, więc zmiana czasu i przełom roku niczego nie zmieniają, a odtworzenie przez
  północ daje tylko dzień początku. Lot przez linię zmiany daty może pominąć datę i przerwać
  serię. Z równie długich wybierana jest późniejsza. Seria w okresie jest przycięta do
  okresu, najdłuższa w historii i bieżąca nie. **Bieżąca** kończy się dziś albo wczoraj
  (dzisiaj jeszcze można jej nie przerwać); inaczej jej nie ma.
- Wszystkie wartości `source` liczą się razem.

Tożsamość:

- **Utwór**: utwór biblioteki z `track_id`, a gdy to NULL — o tym samym `uri`; potem jedyny
  utwór o tych samych kluczach wykonawcy i tytułu (plik przeniesiony), a gdy jest ich kilka,
  jedyny z tego samego albumu. Bez dopasowania: klucz (wykonawca, tytuł). Wpis bez
  wykonawcy albo tytułu łączy tylko `uri`. Zmiana tagów nie rozdziela więc utworu.
- **Album**: klucz (wykonawca albumu, a bez niego wykonawca; tytuł albumu) z kopii tagów.
  MBID nie ma w `plays`, więc dwa wydania o tych samych tagach to w statystykach jeden
  album, a zmiana tytułu albumu w tagach rozdziela historię. Wyjątek: utwór, którego album
  biblioteka połączyła (§2, składanki), liczy się do tego połączonego albumu.
- **Wykonawca**: klucz **pierwszego** wykonawcy utworu, czyli tekstu sprzed `;`, `feat`,
  `feat.`, `ft.` albo `featuring` (`identity_primary_artist()`). „A feat. B” liczy się tylko
  A. `&`, `,` i `/` nie dzielą („AC/DC”). Biblioteka (`artists`) dalej traktuje pole jako
  całość.
- **Nazwa** to pisownia najczęstsza w okresie, a przy remisie najnowsza.
- **Okładka i id** pochodzą z bieżącej biblioteki; brak, gdy pozycji już w niej nie ma.

Kontrola ręczna (ten sam wynik co `apollonctl stats year`):

```sql
SELECT SUM(listened_ms), SUM(counted), COUNT(*),
       COUNT(DISTINCT CASE WHEN counted THEN (started_at + utc_offset_s) / 86400 END)
FROM plays WHERE strftime('%Y', started_at + utc_offset_s, 'unixepoch') = '2026';
```

**Dlaczego bez indeksu i tabeli „pierwszych odtworzeń”** (zmierzone w M11.3 na 150 000
wpisów): sam odczyt całej tabeli to ok. 35 ms, z indeksem pokrywającym ok. 19 ms. Indeksy
kosztowałyby 4,3–6,9 MB bazy i 10–40 % wolniejszy zapis odsłuchań, a tabela pomocnicza
musiałaby odtwarzać w demonie reguły tożsamości, które zależą od bieżącej biblioteki.

### Strona startowa (`common/home_query.h`, M12.3)

Wszystko z jednej migawki, bez własnych tabel. `plays` nie zapisuje, z jakiego albumu czy
playlisty grano, więc:

- **Ostatnio słuchane albumy** („Wróć do”): albumy utworów z `counted = 1`, od ostatniego
  początku (`started_at`). Wpis z pustym `track_id` szuka utworu po `uri`. Playlisty
  dokłada GUI z własnej pamięci (`[home] playlists` w gui.ini: id i czas ostatniego
  otwarcia albo zagrania, najwyżej 8), a nieistniejące pomija.
- **Ostatnio dodane**: `albums.added_at` malejąco.
- **Dawno niesłuchane**: albumy z ≥ 10 odsłuchaniami łącznie i ostatnim ≥ 90 dni temu, od
  najczęściej słuchanych. Dni są kalendarzowe (czas lokalny wpisu), 90. dzień już się liczy.
- **Polubione ostatnio**: jak playlista „Polubione”, tylko utwory obecne w `tracks`.
- **Twój tydzień**: Statystyki za bieżący tydzień kalendarzowy z `period_only`: czytane są
  tylko wiersze okresu (indeks `plays_started`), bez odkryć, serii i porównania.

### `playlists` — playlisty

| Kolumna | Typ | Opis |
| --- | --- | --- |
| `id` | INTEGER PK | |
| `name` | TEXT NOT NULL | nazwa bez białych znaków na brzegach, nigdy pusta; **duplikaty dozwolone** |
| `description` | TEXT | opis; `NULL` = brak (nigdy `''`) |
| `created_at` | INTEGER NOT NULL | |
| `updated_at` | INTEGER NOT NULL | ostatnia zmiana nazwy, opisu, okładki albo zawartości |
| `cover_id` | INTEGER → `covers`, ON DELETE SET NULL | własna okładka (`playlist_set_cover`); `NULL` = mozaika z albumów playlisty |

Własna okładka ma wiersz w `covers` i miniatury jak okładki utworów. Oryginału apollon nie
kopiuje, a skaner go nie zna: po ręcznym skasowaniu katalogu `covers` trzeba ją wybrać
jeszcze raz.

### `playlist_items` — pozycje playlist

| Kolumna | Typ | Opis |
| --- | --- | --- |
| `id` | INTEGER PK | **tożsamość pozycji**: stała przy przenoszeniu; polecenia `playlist_remove` i `playlist_move` wskazują pozycje tym id |
| `playlist_id` | INTEGER NOT NULL → `playlists`, ON DELETE CASCADE | |
| `position` | INTEGER NOT NULL | kolejność: `0 … n-1` bez dziur i bez powtórzeń w obrębie playlisty |
| `uri` | TEXT NOT NULL | utwór, postać kanoniczna; ten sam `uri` może wystąpić na playliście wiele razy |
| `added_at` | INTEGER NOT NULL | |

Indeks `playlist_items_order` na `(playlist_id, position)` — celowo bez `UNIQUE`, żeby
demon mógł przenumerować zakres w jednej transakcji bez chwilowych konfliktów.
Pozycje czyta się `ORDER BY position` (jak `common/playlist_read.c`).

- **Playlisty trzymają `uri`, nie `track_id`.** Nie ma klucza obcego do `tracks`, a żaden
  trigger ani skaner nie dotyka `playlist_items`.
- **Niedostępna pozycja**: w `tracks` nie ma wiersza o tym `uri` (plik usunięty, folder
  usunięty z biblioteki albo jeszcze nieprzeskanowany, inne źródło). Pozycja zostaje na
  playliście; GUI pokazuje ją jako niedostępną (bez tagów i okładki, nie gra jej). Gdy
  skaner znów znajdzie plik, utwór dostaje nowe `tracks.id`, a pozycja **sama wraca**
  — z tym samym `id` i miejscem. Złączenie: `LEFT JOIN tracks t ON t.uri = i.uri`,
  `t.id IS NULL` = niedostępna.
- **Poza biblioteką** (M6.7, bez zmiany schematu): pozycja bez wiersza w `tracks`, której
  plik `local:` istnieje na dysku (np. z importu M3U). `playlist_read` sprawdza to
  `g_file_test` (`outside` pozycji, `outside` playlisty, a `unavailable` liczy tylko
  pozycje bez pliku). GUI gra taką pozycję i pokazuje nazwę pliku.
- Zapis wyłącznie przez demona (polecenia `playlist_*`, `PROTOCOL.md`), każda zmiana
  w jednej transakcji `BEGIN IMMEDIATE`; po niej demon rozgłasza `playlists_changed`,
  a klient czyta bazę od nowa.

### `likes` — polubione utwory

Migracja 12 (M12.1).

| Kolumna | Typ | Opis |
| --- | --- | --- |
| `id` | INTEGER PK | tożsamość wiersza listy; w jednym poleceniu rośnie w kolejności `uris` |
| `uri` | TEXT NOT NULL UNIQUE | utwór, postać kanoniczna (jak `playlist_items.uri`) |
| `liked_at` | INTEGER NOT NULL | kiedy polubiony; ponowne `like_add` jej nie zmienia |

- **Bez klucza obcego do `tracks`** i bez triggerów: usunięcie pliku albo folderu
  z biblioteki nie cofa polubienia, a gdy plik wróci pod tę samą ścieżkę, pozycja znów
  jest dostępna (`LEFT JOIN tracks`, jak przy playlistach). Plik przeniesiony
  w obrębie obserwowanych folderów skaner rozpoznaje i zmienia tu jego uri (M12.2).
- Playlista „Polubione” to ta tabela czytana `ORDER BY liked_at DESC, id`: ostatnio
  polubione pierwsze, a album polubiony naraz w kolejności utworów.
  `playlist_read_get` zwraca ją pod umownym id −1 (`PLAYLIST_READ_LIKES_ID`); w tabeli
  `playlists` jej nie ma.
- Zapis wyłącznie przez demona (`like_add`, `like_remove`), po zmianie `likes_changed`.

### `tag_proposals` — propozycje tagów

Migracja 13 (M12.7). Wynik rozpoznawania plików bez tagów. Do plików z muzyką
i do `tracks` trafiają stąd wyłącznie przyjęte, przez `tag_writes` (niżej). Pisze
wyłącznie demon (`tagger_*` w `PROTOCOL.md`), klienci czytają `common/proposal_read.h`
po `proposals_changed`.

| Kolumna | Typ | Opis |
| --- | --- | --- |
| `id` | INTEGER PK | nowy przy każdym rozpoznaniu tego samego pliku |
| `uri` | TEXT NOT NULL UNIQUE | utwór, postać kanoniczna |
| `source` | INTEGER NOT NULL | 0 = nie rozpoznano, 1 = AcoustID, 2 = z nazwy pliku |
| `confidence` | INTEGER NOT NULL | 0 = nie rozpoznano, 1 = niska, 2 = średnia, 3 = wysoka; z nazwy pliku zawsze 1 |
| `score` | REAL | wynik AcoustID 0–1 |
| `artist`, `title`, `album`, `album_artist` | TEXT | propozycja, po poprawkach użytkownika |
| `track_no`, `track_total`, `disc_no`, `disc_total`, `year` | INTEGER | `NULL` = brak |
| `recording_mbid`, `release_mbid` | TEXT | nagranie i wydanie w MusicBrainz |
| `cover_id` | INTEGER → `covers`, ON DELETE SET NULL | miniatury okładki |
| `cover_file` | TEXT | oryginał (500 px) w `%LOCALAPPDATA%\apollon\tagger` |
| `file_mtime`, `file_size` | INTEGER NOT NULL | stan pliku z chwili rozpoznania; zgoda na zmieniony plik jest odrzucana |
| `identified_at` | INTEGER NOT NULL | |
| `decision` | INTEGER NOT NULL | 0 = bez decyzji, 1 = przyjęta, 2 = odrzucona |
| `decided_at` | INTEGER | |
| `edited` | INTEGER NOT NULL | 1 = pola poprawił użytkownik |

- Propozycja znika (triggery), gdy utwór znika z biblioteki, dostaje tagi albo zmienia się
  jego plik. Przeniesiony plik zabiera ją ze sobą.
- Okładki propozycji pilnuje `covers_keep_proposal`, jak okładki playlisty. Plik z `tagger`
  usuwa demon: po każdej zmianie propozycji, po skanie i przy starcie kasuje te, których nie
  zna żadna propozycja ani zlecenie zapisu.

### `tag_writes` — dziennik zapisu tagów

Migracja 14 (M12.7 B). Jeden wiersz na plik i kliknięcie „Zastosuj zaznaczone”. Z niego demon
zapisuje, ponawia, sprząta po awarii i cofa. Klienci czytają tylko `state` i `reason`
(`common/proposal_read.h`); resztę zna demon (`daemon/tagwriter.c`).

| Kolumna | Typ | Opis |
| --- | --- | --- |
| `id` | INTEGER PK | kolejność zleceń |
| `batch` | INTEGER NOT NULL | kliknięcie: to, co cofa się razem |
| `uri` | TEXT NOT NULL | plik; bez klucza obcego, wiersz przeżywa usunięcie utworu |
| `state` | INTEGER NOT NULL | 0 = czeka, 1 = w trakcie zapisu, 2 = zapisane, 3 = pominięte, 4 = czeka na cofnięcie, 5 = w trakcie cofania, 6 = cofnięte, 7 = cofnięcie odmówione |
| `in_library` | INTEGER NOT NULL | 1 = tagi są tylko w bibliotece, plik nietknięty |
| `reason` | INTEGER NOT NULL | powód ostatniej próby (`protocol_write_reason`, 0 = brak) |
| `fields` | INTEGER NOT NULL | maska pól, które doszły do pliku (`TAGWRITE_*`); tylko te usuwa cofnięcie |
| `source` … `cover_file` | | treść propozycji, żeby mogła wrócić po cofnięciu |
| `before_mtime`, `before_size` | INTEGER NOT NULL | stan pliku, na który jest zgoda |
| `after_mtime`, `after_size` | INTEGER | stan po zapisie; cofnięcie wymaga dokładnie takiego |
| `undo_mtime`, `undo_size` | INTEGER | stan po cofnięciu |
| `copy`, `backup` | TEXT | pliki robocze obok oryginału, tylko w stanach 1 i 5; demon usuwa wyłącznie pliki o tych nazwach |
| `requested_at`, `finished_at` | INTEGER | s od epoki |

- Wiersz przechodzi w stan 1 albo 5 i jest zatwierdzany na dysku (`synchronous=FULL`), zanim
  obok pliku powstanie kopia. Po przerwaniu demona następny start czyta te dwa stany.
- Po zapisie demon ustawia `tracks.mtime_us` = −1, żeby skan przeczytał plik od nowa.
  Trigger `tracks_proposal_update` pomija przejścia przez tę wartość.

### `queue_items` i `queue_state` — zapamiętana kolejka odtwarzania

**Wewnętrzne demona: klienci ich nie czytają.** Kolejkę dostają przez `queue_list`
(`PROTOCOL.md`), a ta w bazie bywa spóźniona o kilka sekund.

| `queue_items` | Typ | Opis |
| --- | --- | --- |
| `position` | INTEGER PK | 0 … n−1 |
| `uri` | TEXT NOT NULL | utwór w postaci kanonicznej; bez klucza obcego do `tracks` (plik może zniknąć) |
| `play_next` | INTEGER NOT NULL | 1 = dodany przez `queue_play_next` i jeszcze niegrany |
| `original_position` | INTEGER | tryb losowy: numer w pierwotnej kolejności (0 … n−1, bez powtórzeń); NULL poza nim. Niepełne albo powtórzone numery: demon bierze kolejność `position` |

| `queue_state` | Typ | Opis |
| --- | --- | --- |
| `id` | INTEGER PK | zawsze 1 (jeden wiersz) |
| `queue_index` | INTEGER NOT NULL | bieżąca pozycja; −1 = brak |
| `position_ms` | INTEGER NOT NULL | miejsce w bieżącym utworze |
| `saved_at` | INTEGER NOT NULL | czas zapisu, s od epoki |
| `shuffle` | INTEGER NOT NULL | 1 = tryb losowy |
| `repeat` | INTEGER NOT NULL | 0 = bez powtarzania, 1 = wszystko, 2 = jeden utwór |

Pisze je wątek `daemon/queue_store.c` (własne połączenie, `BEGIN IMMEDIATE`): zawartość
w całości (DELETE + INSERT w jednej transakcji, 10 000 pozycji ok. 25 ms z ASan), sam
stan jednym `INSERT OR REPLACE`. Czyta raz, przy starcie demona.

### `settings` — ustawienia demona

**Wewnętrzna demona: klienci jej nie czytają.** Ustawienia dostają przez `settings_get`
i zmieniają przez `settings_set` (`PROTOCOL.md`).

| Kolumna | Typ | Opis |
| --- | --- | --- |
| `key` | TEXT PK | nazwa ustawienia jak w protokole |
| `value` | TEXT NOT NULL | wartość tekstem: liczba, `true`/`false`, id urządzenia (pusty napis = domyślne systemu) |

Brak wiersza oznacza wartość domyślną, więc nowe ustawienie nie wymaga migracji. Pisze ją
wątek `daemon/settings_store.c` (`library_watch` i `library_scan_interval_min` też), czyta raz, przy starcie demona; wartość spoza protokołu
jest pomijana z wpisem w dzienniku.

Dwa wiersze nie są ustawieniami i nie widać ich w protokole: `tags_version`, wersja reguł
odczytu tagów, z którą biblioteka przeszła już pełny skan („Ponowny odczyt tagów” wyżej),
i `untagged_count`, ostatnio zgłoszona liczba plików bez tagów (`untagged_found` idzie
tylko przy wzroście, także po restarcie).

## 4. Niezmienniki

Pilnują ich triggery, więc obowiązują przy każdym zapisie, także przez kaskadę:

- **Nie ma albumu bez utworów.** Gdy ostatni utwór albumu zostanie usunięty albo
  przeniesiony do innego albumu (zmiana tagów), album znika.
- **Nie ma wykonawcy bez utworów i albumów.**
- **Nie ma okładki, do której nie odwołuje się żaden utwór, album, playlista ani propozycja tagów.** Wyjątek: okładka
  zapisana przez skaner tuż przed utworem, którego zapis się nie powiódł.
- **Okładka albumu to okładka jego pierwszego utworu, który ją ma** (wyżej, „Tożsamość
  albumu”). Album bez żadnego utworu z okładką ma `cover_id = NULL`.
- **Usunięcie folderu** usuwa jego utwory (`ON DELETE CASCADE`), a triggery sprzątają
  albumy, wykonawców i okładki, które przez to straciły odwołania. Album obecny w dwóch
  folderach zostaje, dopóki ma utwory w którymkolwiek.
- **`tracks_fts` odpowiada `tracks`**: każdy utwór jest w indeksie dokładnie z bieżącymi
  `search_*` (test `search` sprawdza to przez `'integrity-check'`).
- **Historia przeżywa bibliotekę.** Usunięcie utworu albo folderu i zmiana tagów nie
  usuwają ani nie zmieniają wierszy `plays`; usunięcie utworu ustawia tylko
  `track_id = NULL`. Wyjątek: przeniesiony plik (niżej) zmienia ich `uri`.
- **Playlisty przeżywają bibliotekę.** Usunięcie utworu, folderu albo pliku z dysku nie
  zmienia `playlists` ani `playlist_items`; pozycja jest wtedy tylko niedostępna.
- **Przeniesiony plik zachowuje wszystko.** Gdy skaner rozpozna, że zniknięty i nowy plik
  to ten sam (rozmiar, długość, tagi; bez tytułu, wykonawcy albo albumu w tagach także czas
  modyfikacji), `db_tracks_move` w jednej transakcji zmienia ścieżkę utworu (ten sam
  `tracks.id` i `added_at`) oraz `uri` w `likes`, `playlist_items`, `queue_items`, `plays`, `tag_proposals` i `tag_writes`.
  Gdy nowa ścieżka jest już w bibliotece (kopia dodana w ciągu 24 h przed usunięciem
  oryginału), oba utwory stają się jednym.
- **Pozycje playlisty** mają `position` 0 … n−1 bez dziur; usunięcie playlisty usuwa jej
  pozycje (kaskada — `foreign_keys=ON` na każdym połączeniu do zapisu, także skanera
  i historii).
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
| 2 | triggery okładki albumu (`tracks_album_cover_*`, `albums_cover_cleanup`); okładki istniejących albumów przeliczone według nowej reguły |
| 3 | `tracks.search_title`, `search_artist`, `search_album` (uzupełnione przez `apollon_fold()`), tabela FTS5 `tracks_fts` i jej triggery |
| 4 | tabela `plays` (historia odsłuchań) i jej indeksy |
| 5 | indeks `plays_counted_track` na `plays(counted, track_id)` |
| 6 | tabele `playlists` i `playlist_items`, indeks `playlist_items_order` |
| 7 | tabele `queue_items` i `queue_state` (zapamiętana kolejka demona) |
| 8 | tabela `settings` (ustawienia demona) |
| 9 | `playlists.cover_id` (własna okładka), indeks `playlists_cover`, triggery `covers_keep_playlist`, `playlists_cover_update`, `playlists_cover_delete` |
| 10 | `tracks.tags_version` (jakimi regułami czytano ReplayGain) |
| 11 | `queue_items.original_position`, `queue_state.shuffle` i `repeat` (tryby odtwarzania) |
| 12 | tabela `likes` (polubione utwory) |
| 13 | `tracks.untagged` z indeksem częściowym, tabela `tag_proposals` z triggerami sprzątającymi i ochroną okładek |
| 14 | `tracks.tags_origin`, tabela `tag_writes` (dziennik zapisu tagów), poprawiony trigger `tracks_proposal_update` |
