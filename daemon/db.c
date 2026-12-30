#include "db.h"

#include "album_group.h"

#include <math.h>
#include <stdbool.h>
#include <string.h>

#include <glib.h>
#include <sqlite3.h>

#include "db_internal.h"
#include "identity.h"
#include "platform/file.h"
#include "search.h"
#include "tags.h"
#include "uri.h"

_Static_assert(DB_SCHEMA_VERSION == SEARCH_SCHEMA_VERSION,
               "common/search.h musi znać bieżącą wersję schematu");

/*
 * Migracje. Wydanej migracji nie wolno zmieniać — tylko dopisywać kolejne.
 * Opis kolumn i niezmienników: docs/DATABASE.md (zmieniasz jedno, zmień drugie).
 */
static const char migration_1[] =
    "CREATE TABLE folders ("
    "  id INTEGER PRIMARY KEY,"
    "  path TEXT NOT NULL UNIQUE,"
    "  added_at INTEGER NOT NULL,"
    "  scanned_at INTEGER"
    ");"
    "CREATE TABLE artists ("
    "  id INTEGER PRIMARY KEY,"
    "  name TEXT NOT NULL,"
    "  key TEXT NOT NULL UNIQUE"
    ");"
    "CREATE TABLE covers ("
    "  id INTEGER PRIMARY KEY,"
    "  hash TEXT NOT NULL UNIQUE,"
    "  mime TEXT,"
    "  width INTEGER,"
    "  height INTEGER,"
    "  added_at INTEGER NOT NULL"
    ");"
    "CREATE TABLE albums ("
    "  id INTEGER PRIMARY KEY,"
    "  key TEXT NOT NULL UNIQUE,"
    "  title TEXT NOT NULL,"
    "  artist_id INTEGER REFERENCES artists(id),"
    "  musicbrainz_album_id TEXT,"
    "  year INTEGER,"
    "  cover_id INTEGER REFERENCES covers(id) ON DELETE SET NULL,"
    "  added_at INTEGER NOT NULL"
    ");"
    "CREATE TABLE tracks ("
    "  id INTEGER PRIMARY KEY,"
    "  uri TEXT NOT NULL UNIQUE,"
    "  path TEXT NOT NULL,"
    "  folder_id INTEGER REFERENCES folders(id) ON DELETE CASCADE,"
    "  mtime_us INTEGER,"
    "  size INTEGER,"
    "  title TEXT,"
    "  artist TEXT,"
    "  album_artist TEXT,"
    "  album TEXT,"
    "  musicbrainz_album_id TEXT,"
    "  artist_id INTEGER REFERENCES artists(id),"
    "  album_id INTEGER REFERENCES albums(id),"
    "  track_no INTEGER,"
    "  track_total INTEGER,"
    "  disc_no INTEGER,"
    "  disc_total INTEGER,"
    "  year INTEGER,"
    "  genre TEXT,"
    "  duration_ms INTEGER,"
    "  codec TEXT,"
    "  sample_rate INTEGER,"
    "  bits_per_sample INTEGER,"
    "  channels INTEGER,"
    "  bitrate_kbps INTEGER,"
    "  rg_track_gain REAL,"
    "  rg_track_peak REAL,"
    "  rg_album_gain REAL,"
    "  rg_album_peak REAL,"
    "  cover_id INTEGER REFERENCES covers(id) ON DELETE SET NULL,"
    "  added_at INTEGER NOT NULL,"
    "  updated_at INTEGER NOT NULL"
    ");"
    "CREATE INDEX tracks_folder ON tracks(folder_id);"
    "CREATE INDEX tracks_album ON tracks(album_id, disc_no, track_no);"
    "CREATE INDEX tracks_artist ON tracks(artist_id);"
    "CREATE INDEX tracks_cover ON tracks(cover_id);"
    "CREATE INDEX albums_artist ON albums(artist_id);"
    "CREATE INDEX albums_cover ON albums(cover_id);"
    /* Niezmiennik: nie ma albumów bez utworów ani wykonawców i okładek bez odwołań. */
    "CREATE TRIGGER tracks_cleanup_delete AFTER DELETE ON tracks BEGIN"
    "  DELETE FROM albums WHERE id = OLD.album_id"
    "    AND NOT EXISTS (SELECT 1 FROM tracks WHERE album_id = OLD.album_id);"
    "  DELETE FROM artists WHERE id = OLD.artist_id"
    "    AND NOT EXISTS (SELECT 1 FROM tracks WHERE artist_id = OLD.artist_id)"
    "    AND NOT EXISTS (SELECT 1 FROM albums WHERE artist_id = OLD.artist_id);"
    "  DELETE FROM covers WHERE id = OLD.cover_id"
    "    AND NOT EXISTS (SELECT 1 FROM tracks WHERE cover_id = OLD.cover_id)"
    "    AND NOT EXISTS (SELECT 1 FROM albums WHERE cover_id = OLD.cover_id);"
    "END;"
    "CREATE TRIGGER tracks_cleanup_update AFTER UPDATE OF album_id, artist_id, cover_id ON tracks"
    " BEGIN"
    "  DELETE FROM albums WHERE id = OLD.album_id"
    "    AND NOT EXISTS (SELECT 1 FROM tracks WHERE album_id = OLD.album_id);"
    "  DELETE FROM artists WHERE id = OLD.artist_id"
    "    AND NOT EXISTS (SELECT 1 FROM tracks WHERE artist_id = OLD.artist_id)"
    "    AND NOT EXISTS (SELECT 1 FROM albums WHERE artist_id = OLD.artist_id);"
    "  DELETE FROM covers WHERE id = OLD.cover_id"
    "    AND NOT EXISTS (SELECT 1 FROM tracks WHERE cover_id = OLD.cover_id)"
    "    AND NOT EXISTS (SELECT 1 FROM albums WHERE cover_id = OLD.cover_id);"
    "END;"
    "CREATE TRIGGER albums_cleanup_delete AFTER DELETE ON albums BEGIN"
    "  DELETE FROM artists WHERE id = OLD.artist_id"
    "    AND NOT EXISTS (SELECT 1 FROM tracks WHERE artist_id = OLD.artist_id)"
    "    AND NOT EXISTS (SELECT 1 FROM albums WHERE artist_id = OLD.artist_id);"
    "  DELETE FROM covers WHERE id = OLD.cover_id"
    "    AND NOT EXISTS (SELECT 1 FROM tracks WHERE cover_id = OLD.cover_id)"
    "    AND NOT EXISTS (SELECT 1 FROM albums WHERE cover_id = OLD.cover_id);"
    "END;";

/*
 * Okładka albumu = okładka jego pierwszego utworu, który ją ma (płyta, ścieżka,
 * ścieżka pliku; brak numeru na końcu). Liczona od nowa przy każdej zmianie,
 * więc usunięcie albo zmiana pierwszego utworu przenosi ją na następny.
 */
#define ALBUM_COVER(album)                                                                         \
    "(SELECT cover_id FROM tracks WHERE album_id = " album " AND cover_id IS NOT NULL"             \
    " ORDER BY disc_no IS NULL, disc_no, track_no IS NULL, track_no, path LIMIT 1)"
#define SET_ALBUM_COVER(album)                                                                     \
    "  UPDATE albums SET cover_id = " ALBUM_COVER(                                                 \
        album) " WHERE id = " album "    AND cover_id IS NOT " ALBUM_COVER(album) ";"

static const char migration_2[] =
    "CREATE TRIGGER tracks_album_cover_insert AFTER INSERT ON tracks"
    " WHEN NEW.album_id IS NOT NULL BEGIN" SET_ALBUM_COVER(
        "NEW.album_id") "END;"
                        "CREATE TRIGGER tracks_album_cover_update"
                        " AFTER UPDATE OF album_id, cover_id, disc_no, track_no, path ON tracks "
                        "BEGIN" SET_ALBUM_COVER("NEW.album_id") SET_ALBUM_COVER(
                            "OLD.album_id") "END;"
                                            "CREATE TRIGGER tracks_album_cover_delete AFTER "
                                            "DELETE "
                                            "ON tracks"
                                            " WHEN OLD.album_id IS NOT NULL "
                                            "BEGIN" SET_ALBUM_COVER(
                                                "OLD.album_id") "END;"
                                                                /* Okładka, z której zszedł
                                                                   ostatni album, znika jak w
                                                                   triggerach migracji 1. */
                                                                "CREATE TRIGGER "
                                                                "albums_cover_cleanup AFTER "
                                                                "UPDATE "
                                                                "OF cover_id ON albums"
                                                                " WHEN OLD.cover_id IS NOT "
                                                                "NULL "
                                                                "AND OLD.cover_id IS NOT "
                                                                "NEW.cover_id BEGIN"
                                                                "  DELETE FROM covers WHERE id "
                                                                "= "
                                                                "OLD.cover_id"
                                                                "    AND NOT EXISTS (SELECT 1 "
                                                                "FROM "
                                                                "tracks WHERE cover_id = "
                                                                "OLD.cover_id)"
                                                                "    AND NOT EXISTS (SELECT 1 "
                                                                "FROM "
                                                                "albums WHERE cover_id = "
                                                                "OLD.cover_id);"
                                                                "END;"
                                                                /* Dane sprzed migracji: dotąd
                                                                   album brał okładkę pierwszego
                                                                   zapisanego utworu. */
                                                                "UPDATE albums SET cover_id "
                                                                "= " ALBUM_COVER(
                                                                    "albums.id") " WHERE "
                                                                                 "cover_id "
                                                                                 "IS "
                                                                                 "NOT"
                                                                                 " " ALBUM_COVER(
                                                                                     "albums."
                                                                                     "id") ";";

/*
 * Wyszukiwanie: tracks.search_* to tekst po search_fold() (common/search.c),
 * tracks_fts indeksuje je jako external content. Kolumny FTS nazywają się
 * jak kolumny tracks, bo stamtąd 'rebuild' czyta tekst. Triggery trzymają indeks
 * w tej samej transakcji co tracks. Istniejące wiersze uzupełnia
 * apollon_fold() — funkcja SQL rejestrowana na każdym połączeniu do zapisu.
 */
static const char migration_3[] =
    "ALTER TABLE tracks ADD COLUMN search_title TEXT;"
    "ALTER TABLE tracks ADD COLUMN search_artist TEXT;"
    "ALTER TABLE tracks ADD COLUMN search_album TEXT;"
    "UPDATE tracks SET search_title = apollon_fold(title),"
    "  search_artist = apollon_fold(CASE WHEN album_artist IS NOT NULL"
    "    AND album_artist IS NOT artist THEN COALESCE(artist, '') || ' ' || album_artist"
    "    ELSE artist END),"
    "  search_album = apollon_fold(album);"
    "CREATE VIRTUAL TABLE tracks_fts USING fts5(search_title, search_artist, search_album,"
    "  content='tracks', content_rowid='id', tokenize='unicode61 remove_diacritics 2', prefix='2 "
    "3');"
    "INSERT INTO tracks_fts(tracks_fts) VALUES('rebuild');"
    "CREATE TRIGGER tracks_fts_insert AFTER INSERT ON tracks BEGIN"
    "  INSERT INTO tracks_fts(rowid, search_title, search_artist, search_album)"
    "    VALUES(NEW.id, NEW.search_title, NEW.search_artist, NEW.search_album);"
    "END;"
    "CREATE TRIGGER tracks_fts_delete AFTER DELETE ON tracks BEGIN"
    "  INSERT INTO tracks_fts(tracks_fts, rowid, search_title, search_artist, search_album)"
    "    VALUES('delete', OLD.id, OLD.search_title, OLD.search_artist, OLD.search_album);"
    "END;"
    "CREATE TRIGGER tracks_fts_update"
    " AFTER UPDATE OF search_title, search_artist, search_album ON tracks BEGIN"
    "  INSERT INTO tracks_fts(tracks_fts, rowid, search_title, search_artist, search_album)"
    "    VALUES('delete', OLD.id, OLD.search_title, OLD.search_artist, OLD.search_album);"
    "  INSERT INTO tracks_fts(rowid, search_title, search_artist, search_album)"
    "    VALUES(NEW.id, NEW.search_title, NEW.search_artist, NEW.search_album);"
    "END;";

/*
 * Historia odsłuchań. Trwałym kluczem jest uri; track_id to wygoda dla bieżącej
 * biblioteki (NULL po usunięciu utworu i dla plików spoza niej). Kopia tagów
 * z chwili odtworzenia, bo biblioteka się zmienia. Żaden trigger tracks nie
 * usuwa wierszy plays.
 */
static const char migration_4[] = "CREATE TABLE plays ("
                                  "  id INTEGER PRIMARY KEY,"
                                  "  uri TEXT NOT NULL,"
                                  "  track_id INTEGER REFERENCES tracks(id) ON DELETE SET NULL,"
                                  "  started_at INTEGER NOT NULL,"
                                  "  utc_offset_s INTEGER NOT NULL,"
                                  "  listened_ms INTEGER NOT NULL,"
                                  "  duration_ms INTEGER,"
                                  "  completed INTEGER NOT NULL,"
                                  "  skipped INTEGER NOT NULL,"
                                  "  counted INTEGER NOT NULL,"
                                  "  title TEXT,"
                                  "  artist TEXT,"
                                  "  album TEXT,"
                                  "  album_artist TEXT,"
                                  "  source TEXT NOT NULL DEFAULT 'apollon'"
                                  ");"
                                  "CREATE INDEX plays_started ON plays(started_at);"
                                  "CREATE INDEX plays_uri ON plays(uri);"
                                  "CREATE INDEX plays_track ON plays(track_id);";

/*
 * Liczba odsłuchań na utwór (sortowanie wykonawców „Najczęściej słuchani”):
 * indeks pokrywający, więc GROUP BY track_id idzie po indeksie bez sięgania
 * do wierszy i bez tymczasowego B-drzewa (50 000 wpisów: ~350 ms → ~30 ms).
 */
static const char migration_5[] = "CREATE INDEX plays_counted_track ON plays(counted, track_id);";

/*
 * Playlisty (M6). Pozycja wskazuje utwór przez uri, bez klucza obcego do
 * tracks: skaner, który usuwa utwór, nie rusza pozycji — ta jest
 * „niedostępna”, dopóki utwór o tym uri nie wróci do biblioteki. Ten sam uri
 * może być na playliście wiele razy (każda pozycja ma własne id). position
 * to 0 … n-1 bez dziur; pilnuje tego db.c, nie indeks (nie-UNIQUE, żeby
 * przenumerowanie w miejscu nie trafiało na chwilowe duplikaty).
 */
static const char migration_6[] =
    "CREATE TABLE playlists ("
    "  id INTEGER PRIMARY KEY,"
    "  name TEXT NOT NULL,"
    "  description TEXT,"
    "  created_at INTEGER NOT NULL,"
    "  updated_at INTEGER NOT NULL"
    ");"
    "CREATE TABLE playlist_items ("
    "  id INTEGER PRIMARY KEY,"
    "  playlist_id INTEGER NOT NULL REFERENCES playlists(id) ON DELETE CASCADE,"
    "  position INTEGER NOT NULL,"
    "  uri TEXT NOT NULL,"
    "  added_at INTEGER NOT NULL"
    ");"
    "CREATE INDEX playlist_items_order ON playlist_items(playlist_id, position);";

/*
 * Kolejka odtwarzania zapamiętana przez demona (M6). Wewnętrzna: klienci jej
 * nie czytają, kolejkę dostają przez queue_list. queue_state ma jeden wiersz.
 */
static const char migration_7[] = "CREATE TABLE queue_items ("
                                  "  position INTEGER PRIMARY KEY,"
                                  "  uri TEXT NOT NULL,"
                                  "  play_next INTEGER NOT NULL DEFAULT 0"
                                  ");"
                                  "CREATE TABLE queue_state ("
                                  "  id INTEGER PRIMARY KEY CHECK (id = 1),"
                                  "  queue_index INTEGER NOT NULL,"
                                  "  position_ms INTEGER NOT NULL,"
                                  "  saved_at INTEGER NOT NULL"
                                  ");";

/*
 * Ustawienia demona (M7). Klucze i wartości jak w settings_get (PROTOCOL.md),
 * wartość zapisana tekstem. Brak wiersza = wartość domyślna z kodu, więc nowe
 * ustawienie nie wymaga migracji.
 */
static const char migration_8[] = "CREATE TABLE settings ("
                                  "  key TEXT PRIMARY KEY,"
                                  "  value TEXT NOT NULL"
                                  ");";

/*
 * Własna okładka playlisty (M6.8). Triggery migracji 1 i 2 kasują okładkę bez
 * utworów i albumów, nie wiedząc o playlistach: covers_keep_playlist zatrzymuje
 * samo to kasowanie (RAISE(IGNORE) w zagnieżdżonym triggerze pomija jeden krok,
 * reszta idzie dalej). Okładka zdjęta z playlisty znika, gdy nic jej nie używa.
 */
#define DROP_OLD_PLAYLIST_COVER                                                                    \
    "  DELETE FROM covers WHERE id = OLD.cover_id"                                                 \
    "    AND NOT EXISTS (SELECT 1 FROM tracks WHERE cover_id = OLD.cover_id)"                      \
    "    AND NOT EXISTS (SELECT 1 FROM albums WHERE cover_id = OLD.cover_id);"

static const char migration_9[] =
    "ALTER TABLE playlists ADD COLUMN cover_id INTEGER REFERENCES covers(id) ON DELETE SET NULL;"
    "CREATE INDEX playlists_cover ON playlists(cover_id);"
    "CREATE TRIGGER covers_keep_playlist BEFORE DELETE ON covers"
    " WHEN EXISTS (SELECT 1 FROM playlists WHERE cover_id = OLD.id)"
    " BEGIN SELECT RAISE(IGNORE); END;"
    "CREATE TRIGGER playlists_cover_update AFTER UPDATE OF cover_id ON playlists"
    " WHEN OLD.cover_id IS NOT NULL AND OLD.cover_id IS NOT NEW.cover_id"
    " BEGIN" DROP_OLD_PLAYLIST_COVER "END;"
    "CREATE TRIGGER playlists_cover_delete AFTER DELETE ON playlists"
    " WHEN OLD.cover_id IS NOT NULL"
    " BEGIN" DROP_OLD_PLAYLIST_COVER "END;";

/*
 * Wersja reguł, którymi czytano tagi utworu (TAGS_VERSION w tags.h). Niższa niż
 * bieżąca: skaner czyta ReplayGain pliku jeszcze raz mimo tego samego mtime.
 */
static const char migration_10[] =
    "ALTER TABLE tracks ADD COLUMN tags_version INTEGER NOT NULL DEFAULT 0;";

/*
 * Tryby odtwarzania (M8.5). original_position: numer w pierwotnej kolejności,
 * NULL poza trybem losowym. repeat: 0 wyłączone, 1 wszystko, 2 jeden utwór.
 */
static const char migration_11[] =
    "ALTER TABLE queue_items ADD COLUMN original_position INTEGER;"
    "ALTER TABLE queue_state ADD COLUMN shuffle INTEGER NOT NULL DEFAULT 0;"
    "ALTER TABLE queue_state ADD COLUMN repeat INTEGER NOT NULL DEFAULT 0;";

/*
 * Polubione (M12). Po uri, bez klucza obcego do tracks: jak playlisty, polubienie
 * przeżywa usunięcie pliku z biblioteki. id: stała tożsamość wiersza dla list GUI
 * i kolejność utworów polubionych w tej samej sekundzie (cały album naraz).
 */
static const char migration_12[] = "CREATE TABLE likes ("
                                   "  id INTEGER PRIMARY KEY,"
                                   "  uri TEXT NOT NULL UNIQUE,"
                                   "  liked_at INTEGER NOT NULL"
                                   ");";

/*
 * Pliki bez tagów i propozycje dla nich (M12.7). tracks.untagged ustawia skaner. Propozycja
 * stoi obok utworu, nigdy w tracks; znika razem z nim, a także gdy plik dostał tagi
 * albo się zmienił (rozpoznano inną treść). Okładki propozycji pilnuje covers_keep_proposal
 * tak, jak covers_keep_playlist pilnuje okładek playlist.
 */
static const char migration_13[] =
    "ALTER TABLE tracks ADD COLUMN untagged INTEGER NOT NULL DEFAULT 0;"
    "CREATE INDEX tracks_untagged ON tracks(uri) WHERE untagged = 1;"
    "CREATE TABLE tag_proposals ("
    "  id INTEGER PRIMARY KEY,"
    "  uri TEXT NOT NULL UNIQUE,"
    "  source INTEGER NOT NULL,"
    "  confidence INTEGER NOT NULL,"
    "  score REAL,"
    "  artist TEXT,"
    "  title TEXT,"
    "  album TEXT,"
    "  album_artist TEXT,"
    "  track_no INTEGER,"
    "  track_total INTEGER,"
    "  disc_no INTEGER,"
    "  disc_total INTEGER,"
    "  year INTEGER,"
    "  recording_mbid TEXT,"
    "  release_mbid TEXT,"
    "  cover_id INTEGER REFERENCES covers(id) ON DELETE SET NULL,"
    "  cover_file TEXT,"
    "  file_mtime INTEGER NOT NULL,"
    "  file_size INTEGER NOT NULL,"
    "  identified_at INTEGER NOT NULL,"
    "  decision INTEGER NOT NULL DEFAULT 0,"
    "  decided_at INTEGER,"
    "  edited INTEGER NOT NULL DEFAULT 0"
    ");"
    "CREATE INDEX tag_proposals_cover ON tag_proposals(cover_id);"
    "CREATE TRIGGER tracks_proposal_delete AFTER DELETE ON tracks"
    " BEGIN DELETE FROM tag_proposals WHERE uri = OLD.uri; END;"
    "CREATE TRIGGER tracks_proposal_update AFTER UPDATE OF untagged, mtime_us, size ON tracks"
    " WHEN NEW.untagged = 0 OR NEW.mtime_us IS NOT OLD.mtime_us OR NEW.size IS NOT OLD.size"
    " BEGIN DELETE FROM tag_proposals WHERE uri = NEW.uri; END;"
    "CREATE TRIGGER covers_keep_proposal BEFORE DELETE ON covers"
    " WHEN EXISTS (SELECT 1 FROM tag_proposals WHERE cover_id = OLD.id)"
    " BEGIN SELECT RAISE(IGNORE); END;"
    "CREATE TRIGGER proposals_cover_update AFTER UPDATE OF cover_id ON tag_proposals"
    " WHEN OLD.cover_id IS NOT NULL AND OLD.cover_id IS NOT NEW.cover_id"
    " BEGIN" DROP_OLD_PLAYLIST_COVER "END;"
    "CREATE TRIGGER proposals_cover_delete AFTER DELETE ON tag_proposals"
    " WHEN OLD.cover_id IS NOT NULL"
    " BEGIN" DROP_OLD_PLAYLIST_COVER "END;";

/*
 * Zapis tagów (M12.7 B). tag_writes to dziennik: jeden wiersz na plik i kliknięcie
 * „Zastosuj”; zostaje po usunięciu utworu, bo opisuje zmiany w plikach. Wartości są kopią
 * propozycji, która po zapisie znika. tracks.tags_origin = 1: tagi są tylko w bibliotece.
 *
 * tracks.mtime_us = −1 każe skanerowi odczytać plik jeszcze raz, więc przejście przez −1
 * nie znaczy, że plik się zmienił: propozycja po cofnięciu zapisu ma przeżyć ten skan.
 */
static const char migration_14[] =
    "ALTER TABLE tracks ADD COLUMN tags_origin INTEGER NOT NULL DEFAULT 0;"
    "CREATE TABLE tag_writes ("
    "  id INTEGER PRIMARY KEY,"
    "  batch INTEGER NOT NULL,"
    "  uri TEXT NOT NULL,"
    "  state INTEGER NOT NULL DEFAULT 0,"
    "  in_library INTEGER NOT NULL DEFAULT 0,"
    "  reason INTEGER NOT NULL DEFAULT 0,"
    "  fields INTEGER NOT NULL DEFAULT 0,"
    "  source INTEGER NOT NULL,"
    "  confidence INTEGER NOT NULL,"
    "  score REAL,"
    "  artist TEXT,"
    "  title TEXT,"
    "  album TEXT,"
    "  album_artist TEXT,"
    "  track_no INTEGER,"
    "  track_total INTEGER,"
    "  disc_no INTEGER,"
    "  disc_total INTEGER,"
    "  year INTEGER,"
    "  recording_mbid TEXT,"
    "  release_mbid TEXT,"
    "  cover_file TEXT,"
    "  before_mtime INTEGER NOT NULL,"
    "  before_size INTEGER NOT NULL,"
    "  after_mtime INTEGER,"
    "  after_size INTEGER,"
    "  undo_mtime INTEGER,"
    "  undo_size INTEGER,"
    "  copy TEXT,"
    "  backup TEXT,"
    "  requested_at INTEGER NOT NULL,"
    "  finished_at INTEGER"
    ");"
    "CREATE INDEX tag_writes_uri ON tag_writes(uri);"
    "CREATE INDEX tag_writes_state ON tag_writes(state);"
    "DROP TRIGGER tracks_proposal_update;"
    "CREATE TRIGGER tracks_proposal_update AFTER UPDATE OF untagged, mtime_us, size ON tracks"
    " WHEN NEW.untagged = 0 OR (OLD.mtime_us >= 0 AND NEW.mtime_us >= 0"
    "  AND (NEW.mtime_us IS NOT OLD.mtime_us OR NEW.size IS NOT OLD.size))"
    " BEGIN DELETE FROM tag_proposals WHERE uri = NEW.uri; END;";

const db_migration db_migrations[] = {
    {1, migration_1},   {2, migration_2},   {3, migration_3},   {4, migration_4},
    {5, migration_5},   {6, migration_6},   {7, migration_7},   {8, migration_8},
    {9, migration_9},   {10, migration_10}, {11, migration_11}, {12, migration_12},
    {13, migration_13}, {14, migration_14},
};
const size_t db_migration_count = G_N_ELEMENTS(db_migrations);

_Static_assert(G_N_ELEMENTS(db_migrations) == DB_SCHEMA_VERSION,
               "DB_SCHEMA_VERSION musi być numerem ostatniej migracji");

/* Instrukcje przygotowywane raz na połączenie. */
typedef enum {
    STMT_FOLDER_ADD,
    STMT_FOLDER_LIST,
    STMT_FOLDER_REMOVE,
    STMT_COVER_PUT,
    STMT_ARTIST_PUT,
    STMT_ALBUM_PUT,
    STMT_ALBUM_TRACKS,
    STMT_TRACK_SET_ALBUM,
    STMT_TRACK_PUT,
    STMT_TRACK_RETAG,
    STMT_TRACK_REPLAYGAIN,
    STMT_TRACK_REMOVE,
    STMT_FOLDER_LIST_FULL,
    STMT_FOLDER_SCANNED,
    STMT_FOLDER_TRACKS,
    STMT_COVER_HASHES,
    STMT_PLAY_ADD,
    STMT_TRACK_BY_URI,
    STMT_TRACK_URIS,
    STMT_PLAYLIST_CREATE,
    STMT_PLAYLIST_RENAME,
    STMT_PLAYLIST_DESCRIBE,
    STMT_PLAYLIST_COVER,
    STMT_PLAYLIST_DELETE,
    STMT_PLAYLIST_EXISTS,
    STMT_PLAYLIST_TOUCH,
    STMT_PLAYLIST_ITEM_IDS,
    STMT_PLAYLIST_ITEM_ADD,
    STMT_PLAYLIST_ITEM_REMOVE,
    STMT_PLAYLIST_ITEM_POSITION,
    STMT_PLAYLIST_SHIFT,
    STMT_QUEUE_CLEAR,
    STMT_QUEUE_ITEM_ADD,
    STMT_QUEUE_STATE_SET,
    STMT_QUEUE_MODES_SET,
    STMT_QUEUE_ITEMS,
    STMT_QUEUE_STATE,
    STMT_SETTING_SET,
    STMT_SETTING_GET,
    STMT_LIKE_ADD,
    STMT_LIKE_REMOVE,
    STMT_TRACKS_RECENT,
    STMT_PROPOSAL_PUT,
    STMT_PROPOSAL_DECIDE,
    STMT_PROPOSAL_EDIT,
    STMT_PROPOSAL_FILE,
    STMT_PROPOSAL_REMOVE,
    STMT_PROPOSAL_COVER_FILES,
    STMT_UNTAGGED_COUNT,
    STMT_UNTAGGED_ONE,
    STMT_UNTAGGED_NEW,
    STMT_WRITE_FORGET,
    STMT_WRITE_UNDECIDE,
    STMT_WRITE_REQUEST,
    STMT_WRITE_LOAD,
    STMT_WRITE_COUNT,
    STMT_WRITE_BEGIN,
    STMT_WRITE_PREPARED,
    STMT_WRITE_UNDO_PREPARED,
    STMT_WRITE_STATE,
    STMT_WRITE_TRACK,
    STMT_WRITE_LAST,
    STMT_WRITE_UNDO,
    STMT_WRITE_BATCH_WAITING,
    STMT_RECOGNIZED,
    STMT_COUNT,
} stmt_id;

/* "DO UPDATE SET x = x" zamiast DO NOTHING, żeby RETURNING oddało id także istniejącego wiersza. */
static const char *const stmt_sql[STMT_COUNT] = {
    [STMT_FOLDER_ADD] = "INSERT INTO folders(path, added_at) VALUES(?1, ?2) RETURNING id",
    [STMT_FOLDER_LIST] = "SELECT id, path FROM folders",
    [STMT_FOLDER_REMOVE] = "DELETE FROM folders WHERE id = ?1",
    [STMT_COVER_PUT] = "INSERT INTO covers(hash, mime, width, height, added_at)"
                       " VALUES(?1, ?2, ?3, ?4, ?5)"
                       " ON CONFLICT(hash) DO UPDATE SET hash = covers.hash RETURNING id",
    [STMT_ARTIST_PUT] = "INSERT INTO artists(name, key) VALUES(?1, ?2)"
                        " ON CONFLICT(key) DO UPDATE SET key = artists.key RETURNING id",
    /* cover_id albumu ustawiają triggery migracji 2. */
    [STMT_ALBUM_PUT] = "INSERT INTO albums(key, title, artist_id, year, added_at,"
                       "  musicbrainz_album_id)"
                       " VALUES(?1, ?2, ?3, ?4, ?5, ?6)"
                       " ON CONFLICT(key) DO UPDATE SET"
                       "   year = COALESCE(albums.year, excluded.year)"
                       " RETURNING id",
    [STMT_ALBUM_TRACKS] =
        "SELECT t.id, t.path, t.artist, t.album_artist, t.album, t.disc_no, t.track_no,"
        " t.year, t.added_at, a.key FROM tracks t JOIN albums a ON a.id = t.album_id"
        " WHERE substr(a.key, 1, 3) <> 'mb:' ORDER BY t.path",
    [STMT_TRACK_SET_ALBUM] = "UPDATE tracks SET album_id = ?2 WHERE id = ?1",
    [STMT_TRACK_PUT] =
        "INSERT INTO tracks(uri, path, folder_id, mtime_us, size, title, artist, album_artist,"
        "  album, artist_id, album_id, track_no, track_total, disc_no, disc_total, year, genre,"
        "  duration_ms, codec, sample_rate, bits_per_sample, channels, bitrate_kbps,"
        "  rg_track_gain, rg_track_peak, rg_album_gain, rg_album_peak, cover_id,"
        "  added_at, updated_at, musicbrainz_album_id, search_title, search_artist, search_album,"
        "  tags_version, untagged, tags_origin)"
        " VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14, ?15, ?16, ?17,"
        "  ?18, ?19, ?20, ?21, ?22, ?23, ?24, ?25, ?26, ?27, ?28, ?29, ?29, ?30, ?31, ?32, ?33,"
        "  ?34, ?35, ?36)"
        " ON CONFLICT(uri) DO UPDATE SET"
        "  path = excluded.path, folder_id = excluded.folder_id,"
        "  mtime_us = excluded.mtime_us, size = excluded.size,"
        "  title = excluded.title, artist = excluded.artist,"
        "  album_artist = excluded.album_artist, album = excluded.album,"
        "  artist_id = excluded.artist_id, album_id = excluded.album_id,"
        "  track_no = excluded.track_no, track_total = excluded.track_total,"
        "  disc_no = excluded.disc_no, disc_total = excluded.disc_total,"
        "  year = excluded.year, genre = excluded.genre,"
        "  duration_ms = excluded.duration_ms, codec = excluded.codec,"
        "  sample_rate = excluded.sample_rate, bits_per_sample = excluded.bits_per_sample,"
        "  channels = excluded.channels, bitrate_kbps = excluded.bitrate_kbps,"
        "  rg_track_gain = excluded.rg_track_gain, rg_track_peak = excluded.rg_track_peak,"
        "  rg_album_gain = excluded.rg_album_gain, rg_album_peak = excluded.rg_album_peak,"
        "  cover_id = excluded.cover_id, updated_at = excluded.updated_at,"
        "  musicbrainz_album_id = excluded.musicbrainz_album_id,"
        "  search_title = excluded.search_title, search_artist = excluded.search_artist,"
        "  search_album = excluded.search_album, tags_version = excluded.tags_version,"
        "  untagged = excluded.untagged, tags_origin = excluded.tags_origin"
        " RETURNING id",
    [STMT_TRACK_RETAG] = "UPDATE tracks SET rg_track_gain = ?2, rg_track_peak = ?3,"
                         " rg_album_gain = ?4, rg_album_peak = ?5, tags_version = ?6,"
                         " untagged = ?7"
                         " WHERE uri = ?1",
    [STMT_TRACK_REPLAYGAIN] = "SELECT rg_track_gain, rg_track_peak, rg_album_gain, rg_album_peak,"
                              " album_id FROM tracks WHERE uri = ?1",
    [STMT_TRACK_REMOVE] = "DELETE FROM tracks WHERE uri = ?1",
    [STMT_FOLDER_LIST_FULL] = "SELECT f.id, f.path, f.scanned_at,"
                              " (SELECT count(*) FROM tracks t WHERE t.folder_id = f.id)"
                              " FROM folders f ORDER BY f.path",
    [STMT_FOLDER_SCANNED] = "UPDATE folders SET scanned_at = ?2 WHERE id = ?1",
    [STMT_FOLDER_TRACKS] = "SELECT uri, path, mtime_us, size, tags_version FROM tracks"
                           " WHERE folder_id = ?1",
    [STMT_COVER_HASHES] = "SELECT hash FROM covers",
    [STMT_PLAY_ADD] =
        "INSERT INTO plays(uri, track_id, started_at, utc_offset_s, listened_ms,"
        " duration_ms, completed, skipped, counted, title, artist, album,"
        " album_artist)"
        " VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13) RETURNING id",
    /* Okładka: utworu, a gdy jej nie ma — albumu (jak w GUI). */
    [STMT_TRACK_BY_URI] = "SELECT t.id, t.title, t.artist, t.album, t.album_artist, t.duration_ms,"
                          " COALESCE(tc.hash, ac.hash) FROM tracks t"
                          " LEFT JOIN covers tc ON tc.id = t.cover_id"
                          " LEFT JOIN albums a ON a.id = t.album_id"
                          " LEFT JOIN covers ac ON ac.id = a.cover_id"
                          " WHERE t.uri = ?1",
    [STMT_TRACK_URIS] = "SELECT uri FROM tracks",
    [STMT_PLAYLIST_CREATE] = "INSERT INTO playlists(name, description, created_at, updated_at)"
                             " VALUES(?1, ?2, ?3, ?3) RETURNING id",
    [STMT_PLAYLIST_RENAME] = "UPDATE playlists SET name = ?2, updated_at = ?3 WHERE id = ?1",
    [STMT_PLAYLIST_DESCRIBE] =
        "UPDATE playlists SET description = ?2, updated_at = ?3 WHERE id = ?1",
    [STMT_PLAYLIST_COVER] = "UPDATE playlists SET cover_id = ?2, updated_at = ?3 WHERE id = ?1",
    [STMT_PLAYLIST_DELETE] = "DELETE FROM playlists WHERE id = ?1",
    [STMT_PLAYLIST_EXISTS] = "SELECT id FROM playlists WHERE id = ?1",
    [STMT_PLAYLIST_TOUCH] = "UPDATE playlists SET updated_at = ?2 WHERE id = ?1",
    [STMT_PLAYLIST_ITEM_IDS] =
        "SELECT id FROM playlist_items WHERE playlist_id = ?1 ORDER BY position, id",
    [STMT_PLAYLIST_ITEM_ADD] = "INSERT INTO playlist_items(playlist_id, position, uri, added_at)"
                               " VALUES(?1, ?2, ?3, ?4)",
    [STMT_PLAYLIST_ITEM_REMOVE] = "DELETE FROM playlist_items WHERE id = ?1",
    [STMT_PLAYLIST_ITEM_POSITION] = "UPDATE playlist_items SET position = ?2 WHERE id = ?1",
    [STMT_PLAYLIST_SHIFT] = "UPDATE playlist_items SET position = position + ?3"
                            " WHERE playlist_id = ?1 AND position >= ?2",
    [STMT_QUEUE_CLEAR] = "DELETE FROM queue_items",
    [STMT_QUEUE_ITEM_ADD] = "INSERT INTO queue_items(position, uri, play_next, original_position)"
                            " VALUES(?1, ?2, ?3, ?4)",
    [STMT_QUEUE_STATE_SET] = "INSERT OR REPLACE INTO queue_state(id, saved_at, shuffle, repeat,"
                             " queue_index, position_ms) VALUES(1, ?1, ?2, ?3, ?4, ?5)",
    [STMT_QUEUE_MODES_SET] = "INSERT INTO queue_state(id, saved_at, shuffle, repeat,"
                             " queue_index, position_ms) VALUES(1, ?1, ?2, ?3, -1, 0)"
                             " ON CONFLICT(id) DO UPDATE SET shuffle = excluded.shuffle,"
                             " repeat = excluded.repeat",
    [STMT_QUEUE_ITEMS] = "SELECT uri, play_next, original_position FROM queue_items"
                         " ORDER BY position",
    [STMT_QUEUE_STATE] = "SELECT queue_index, position_ms, shuffle, repeat FROM queue_state"
                         " WHERE id = 1",
    [STMT_SETTING_SET] = "INSERT OR REPLACE INTO settings(key, value) VALUES(?1, ?2)",
    [STMT_SETTING_GET] = "SELECT value FROM settings WHERE key = ?1",
    [STMT_LIKE_ADD] = "INSERT INTO likes(uri, liked_at) VALUES(?1, ?2) ON CONFLICT(uri) DO NOTHING",
    [STMT_LIKE_REMOVE] = "DELETE FROM likes WHERE uri = ?1",
    [STMT_TRACKS_RECENT] = "SELECT uri, path, size FROM tracks WHERE added_at >= ?1",
    /* INSERT … SELECT: bez utworu „bez tagów” o tym uri nie powstaje nic. */
    [STMT_PROPOSAL_PUT] =
        "INSERT INTO tag_proposals(uri, source, confidence, score, artist, title,"
        " album, album_artist, track_no, track_total, disc_no, disc_total, year,"
        " recording_mbid, release_mbid, cover_id, cover_file, file_mtime, file_size, identified_at)"
        " SELECT uri, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14, ?15, ?16, ?17,"
        " ?18, ?19, ?20 FROM tracks WHERE uri = ?1 AND untagged = 1 RETURNING id",
    [STMT_PROPOSAL_DECIDE] =
        "UPDATE tag_proposals SET decision = ?2,"
        " decided_at = CASE ?2 WHEN 0 THEN NULL ELSE ?3 END"
        " WHERE uri = ?1 AND (?2 <> 1 OR (artist IS NOT NULL AND title IS NOT NULL))"
        " RETURNING id",
    [STMT_PROPOSAL_EDIT] =
        "UPDATE tag_proposals SET artist = ?2, title = ?3, album = ?4, album_artist = ?5,"
        " track_no = ?6, track_total = ?7, disc_no = ?8, disc_total = ?9, year = ?10, edited = 1"
        " WHERE uri = ?1 RETURNING id",
    [STMT_PROPOSAL_FILE] = "SELECT file_mtime, file_size FROM tag_proposals WHERE uri = ?1",
    [STMT_PROPOSAL_REMOVE] = "DELETE FROM tag_proposals WHERE uri = ?1",
    [STMT_PROPOSAL_COVER_FILES] =
        /* Oryginał okładki jest potrzebny także zleceniu i tagom bez zapisu w pliku. */
    "SELECT cover_file FROM tag_proposals WHERE cover_file IS NOT NULL"
    " UNION SELECT cover_file FROM tag_writes WHERE cover_file IS NOT NULL"
    "  AND (state IN (0, 1, 4, 5) OR (in_library = 1 AND state = 2))",
    [STMT_UNTAGGED_COUNT] = "SELECT count(*) FROM tracks t WHERE t.untagged = 1"
                            " AND t.tags_origin = 0"
                            " AND NOT EXISTS (SELECT 1 FROM tag_proposals p WHERE p.uri = t.uri)",
    [STMT_UNTAGGED_ONE] = "SELECT t.uri, t.path, f.path FROM tracks t"
                          " JOIN folders f ON f.id = t.folder_id"
                          " WHERE t.untagged = 1 AND t.tags_origin = 0 AND t.uri = ?1",
    [STMT_UNTAGGED_NEW] = "SELECT t.uri, t.path, f.path FROM tracks t"
                          " JOIN folders f ON f.id = t.folder_id WHERE t.untagged = 1"
                          " AND t.tags_origin = 0"
                          " AND NOT EXISTS (SELECT 1 FROM tag_proposals p WHERE p.uri = t.uri)"
                          " ORDER BY t.path",
    /* Zapisy tagów; numery stanów: db_write_state. */
    [STMT_WRITE_FORGET] =
        "DELETE FROM tag_writes WHERE state IN (0, 3) AND (?1 IS NULL OR uri = ?1)",
    [STMT_WRITE_UNDECIDE] =
        "UPDATE tag_proposals SET decision = 0, decided_at = NULL WHERE decision = 1"
        " AND uri IN (SELECT uri FROM tag_writes WHERE state = 0 AND (?1 IS NULL OR uri = ?1))",
    [STMT_WRITE_REQUEST] =
        "INSERT INTO tag_writes(batch, uri, source, confidence, score, artist, title, album,"
        " album_artist, track_no, track_total, disc_no, disc_total, year, recording_mbid,"
        " release_mbid, cover_file, before_mtime, before_size, requested_at)"
        " SELECT ?2, uri, source, confidence, score, artist, title, album, album_artist,"
        " track_no, track_total, disc_no, disc_total, year, recording_mbid, release_mbid,"
        " cover_file, file_mtime, file_size, ?3 FROM tag_proposals"
        " WHERE uri = ?1 AND decision = 1 RETURNING id",
    [STMT_WRITE_LOAD] =
        "SELECT id, uri, state, in_library, reason, fields, source, confidence, score, artist,"
        " title, album, album_artist, track_no, track_total, disc_no, disc_total, year,"
        " recording_mbid, release_mbid, cover_file, before_mtime, before_size, after_mtime,"
        " after_size, undo_mtime, undo_size, copy, backup FROM tag_writes WHERE state = ?1"
        " ORDER BY id",
    [STMT_WRITE_COUNT] = "SELECT count(*) FROM tag_writes WHERE state = ?1",
    [STMT_WRITE_BEGIN] =
        "UPDATE tag_writes SET state = ?2, copy = ?3, backup = ?4, undo_mtime = NULL,"
        " undo_size = NULL, after_mtime = CASE ?2 WHEN 1 THEN NULL ELSE after_mtime END,"
        " after_size = CASE ?2 WHEN 1 THEN NULL ELSE after_size END"
        " WHERE id = ?1 AND state = CASE ?2 WHEN 1 THEN 0 ELSE 4 END RETURNING id",
    [STMT_WRITE_PREPARED] =
        "UPDATE tag_writes SET after_mtime = ?2, after_size = ?3, fields = ?4 WHERE id = ?1",
    [STMT_WRITE_UNDO_PREPARED] =
        "UPDATE tag_writes SET undo_mtime = ?2, undo_size = ?3 WHERE id = ?1",
    [STMT_WRITE_STATE] =
        "UPDATE tag_writes SET state = ?2, reason = ?3, in_library = COALESCE(?4, in_library),"
        " finished_at = COALESCE(?5, finished_at), copy = NULL, backup = NULL WHERE id = ?1",
    [STMT_WRITE_TRACK] = "UPDATE tracks SET mtime_us = -1, untagged = ?2, tags_origin = ?3,"
                         " cover_id = COALESCE(cover_id, ?4) WHERE uri = ?1",
    [STMT_WRITE_LAST] =
        "SELECT batch, count(*), max(COALESCE(finished_at, requested_at)) FROM tag_writes"
        " WHERE state IN (0, 2) AND batch ="
        "  (SELECT batch FROM tag_writes WHERE state IN (0, 2) ORDER BY id DESC LIMIT 1)"
        " GROUP BY batch",
    [STMT_WRITE_UNDO] = "UPDATE tag_writes SET state = 4 WHERE batch = ?1 AND state = 2",
    [STMT_WRITE_BATCH_WAITING] = "SELECT uri FROM tag_writes WHERE batch = ?1 AND state = 0",
    /* Tagi zapisane tylko w bibliotece: póki wiersz utworu je ma albo plik jest ten sam. */
    [STMT_RECOGNIZED] =
        "SELECT w.artist, w.title, w.album, w.album_artist, w.track_no, w.track_total,"
        " w.disc_no, w.disc_total, w.year, t.cover_id"
        " FROM tag_writes w LEFT JOIN tracks t ON t.uri = w.uri AND t.tags_origin = 1"
        " WHERE w.uri = ?1 AND w.in_library = 1 AND w.state IN (2, 4)"
        "  AND (t.id IS NOT NULL OR (w.before_mtime = ?2 AND w.before_size = ?3))"
        " ORDER BY w.id DESC LIMIT 1",
};

struct db {
    sqlite3 *conn;
    db_mode mode;
    sqlite3_stmt *stmts[STMT_COUNT];
};

static int map_rc(int rc)
{
    switch (rc & 0xff) {
    case SQLITE_OK:
    case SQLITE_ROW:
    case SQLITE_DONE:
        return DB_OK;
    case SQLITE_NOMEM:
        return DB_ERR_NOMEM;
    case SQLITE_READONLY:
        return DB_ERR_READONLY;
    case SQLITE_CONSTRAINT:
        return DB_ERR_CONSTRAINT;
    case SQLITE_BUSY:
    case SQLITE_LOCKED:
        return DB_ERR_BUSY;
    case SQLITE_CANTOPEN:
    case SQLITE_IOERR:
    case SQLITE_FULL:
    case SQLITE_PERM:
        return DB_ERR_IO;
    default:
        return DB_ERR_SQL;
    }
}

const char *db_error_text(int rc)
{
    switch (rc) {
    case DB_OK:
        return "bez błędu";
    case DB_ERR_INVAL:
        return "błędny argument";
    case DB_ERR_NOMEM:
        return "brak pamięci";
    case DB_ERR_IO:
        return "nie da się otworzyć ani zapisać pliku bazy";
    case DB_ERR_VERSION:
        return "nieobsługiwana wersja schematu bazy";
    case DB_ERR_READONLY:
        return "baza otwarta tylko do odczytu";
    case DB_ERR_CONSTRAINT:
        return "naruszone ograniczenie bazy";
    case DB_ERR_BUSY:
        return "baza zablokowana przez inny proces";
    case DB_ERR_CONFLICT:
        return "folder pokrywa się z folderem już dodanym";
    case DB_ERR_NOT_FOUND:
        return "nie ma takiej playlisty albo pozycji";
    default:
        return "błąd SQLite";
    }
}

const char *db_last_error(db *d)
{
    return d != NULL && d->conn != NULL ? sqlite3_errmsg(d->conn) : "brak połączenia";
}

sqlite3 *db_handle(db *d)
{
    return d != NULL ? d->conn : NULL;
}

static int exec(db *d, const char *sql)
{
    return map_rc(sqlite3_exec(d->conn, sql, NULL, NULL, NULL));
}

static int64_t now_seconds(void)
{
    return g_get_real_time() / G_USEC_PER_SEC;
}

void db_close(db *d)
{
    if (d == NULL)
        return;
    for (int i = 0; i < STMT_COUNT; i++)
        sqlite3_finalize(d->stmts[i]);
    sqlite3_close(d->conn);
    g_free(d);
}

/* Otwiera samo połączenie; RW tworzy katalog i plik. */
static int open_connection(const char *path, db_mode mode, db **out)
{
    if (path == NULL || path[0] == '\0' || out == NULL ||
        (mode != DB_READ_WRITE && mode != DB_READ_ONLY))
        return DB_ERR_INVAL;
    *out = NULL;

    if (mode == DB_READ_WRITE) {
        char *dir = g_path_get_dirname(path);
        const int made = g_mkdir_with_parents(dir, 0700);
        g_free(dir);
        if (made != 0)
            return DB_ERR_IO;
    }

    db *d = g_new0(db, 1);
    d->mode = mode;
    /*
     * Wyjątek od zasady „pliki przez GLib”: SQLite robi własne I/O. Ścieżkę
     * bierze w UTF-8 i na Windowsie sam otwiera ją przez API szerokich znaków,
     * więc polskie znaki działają (sprawdza to tests/test_db.c).
     * NOMUTEX: jedno połączenie używane naraz tylko z jednego wątku (db.h).
     */
    const int flags = (mode == DB_READ_WRITE ? SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE
                                             : SQLITE_OPEN_READONLY) |
                      SQLITE_OPEN_NOMUTEX;
    const int rc = sqlite3_open_v2(path, &d->conn, flags, NULL);
    if (rc != SQLITE_OK) {
        const int mapped = rc == SQLITE_NOMEM ? DB_ERR_NOMEM : DB_ERR_IO;
        db_close(d);
        return mapped;
    }
    sqlite3_extended_result_codes(d->conn, 1);
    sqlite3_busy_timeout(d->conn, DB_BUSY_TIMEOUT_MS);
    *out = d;
    return DB_OK;
}

/* apollon_fold(tekst): search_fold() dla SQL (migracje); NULL → NULL. */
static void sql_fold(sqlite3_context *ctx, int argc, sqlite3_value **argv)
{
    (void)argc;
    const unsigned char *text = sqlite3_value_text(argv[0]);
    if (text == NULL) {
        sqlite3_result_null(ctx);
        return;
    }
    sqlite3_result_text(ctx, search_fold((const char *)text), -1, g_free);
}

/* Pragmy pisarza. journal_mode=WAL zapisuje się w pliku, reszta dotyczy połączenia. */
static int configure_writer(db *d)
{
    const int frc = sqlite3_create_function(
        d->conn, "apollon_fold", 1, SQLITE_UTF8 | SQLITE_DETERMINISTIC, NULL, sql_fold, NULL, NULL);
    if (frc != SQLITE_OK)
        return map_rc(frc);

    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(d->conn, "PRAGMA journal_mode=WAL", -1, &stmt, NULL);
    if (rc == SQLITE_OK)
        rc = sqlite3_step(stmt);
    const char *mode = rc == SQLITE_ROW ? (const char *)sqlite3_column_text(stmt, 0) : NULL;
    const bool wal = mode != NULL && g_ascii_strcasecmp(mode, "wal") == 0;
    sqlite3_finalize(stmt);
    if (rc != SQLITE_ROW)
        return map_rc(rc);
    if (!wal)
        return DB_ERR_IO;

    rc = exec(d, "PRAGMA synchronous=NORMAL");
    if (rc == DB_OK)
        rc = exec(d, "PRAGMA foreign_keys=ON");
    return rc;
}

int db_schema_version(db *d, int *out)
{
    if (d == NULL || out == NULL)
        return DB_ERR_INVAL;

    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(
        d->conn, "SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = 'schema_version'", -1,
        &stmt, NULL);
    if (rc == SQLITE_OK)
        rc = sqlite3_step(stmt);
    const bool exists = rc == SQLITE_ROW;
    sqlite3_finalize(stmt);
    if (rc != SQLITE_ROW && rc != SQLITE_DONE)
        return map_rc(rc);
    if (!exists) {
        *out = 0;
        return DB_OK;
    }

    stmt = NULL;
    rc = sqlite3_prepare_v2(d->conn, "SELECT COALESCE(MAX(version), 0) FROM schema_version", -1,
                            &stmt, NULL);
    if (rc == SQLITE_OK)
        rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW)
        *out = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return rc == SQLITE_ROW ? DB_OK : map_rc(rc);
}

/* Jedna migracja w otwartej transakcji: tabela wersji, SQL migracji, wpis o wersji. */
static int apply_migration(db *d, const db_migration *m)
{
    int rc = exec(d, "CREATE TABLE IF NOT EXISTS schema_version ("
                     "  version INTEGER PRIMARY KEY,"
                     "  applied_at INTEGER NOT NULL"
                     ")");
    if (rc == DB_OK)
        rc = exec(d, m->sql);
    if (rc != DB_OK)
        return rc;

    sqlite3_stmt *stmt = NULL;
    int src = sqlite3_prepare_v2(
        d->conn, "INSERT INTO schema_version(version, applied_at) VALUES(?1, ?2)", -1, &stmt, NULL);
    if (src == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, m->version);
        sqlite3_bind_int64(stmt, 2, now_seconds());
        src = sqlite3_step(stmt);
    }
    sqlite3_finalize(stmt);
    return map_rc(src);
}

int db_migrate(db *d, const db_migration *list, size_t count, int target)
{
    if (d == NULL || (count > 0 && list == NULL))
        return DB_ERR_INVAL;
    if (d->mode != DB_READ_WRITE)
        return DB_ERR_READONLY;

    const int known = count > 0 ? list[count - 1].version : 0;
    int current = 0;
    int rc = db_schema_version(d, &current);
    if (rc != DB_OK)
        return rc;
    if (current > known)
        return DB_ERR_VERSION;

    for (size_t i = 0; i < count && list[i].version <= target; i++) {
        if (list[i].version <= current)
            continue;

        rc = exec(d, "BEGIN IMMEDIATE");
        if (rc != DB_OK)
            return rc;
        /* Inny proces mógł zmigrować bazę, zanim dostaliśmy blokadę zapisu. */
        rc = db_schema_version(d, &current);
        if (rc == DB_OK && current < list[i].version)
            rc = apply_migration(d, &list[i]);
        if (rc == DB_OK)
            rc = exec(d, "COMMIT");
        if (rc != DB_OK) {
            exec(d, "ROLLBACK");
            return rc;
        }
        if (current < list[i].version)
            current = list[i].version;
    }
    return DB_OK;
}

int db_open_unmigrated(const char *path, db **out)
{
    db *d = NULL;
    int rc = open_connection(path, DB_READ_WRITE, &d);
    if (rc == DB_OK)
        rc = configure_writer(d);
    if (rc != DB_OK) {
        db_close(d);
        return rc;
    }
    *out = d;
    return DB_OK;
}

int db_open_current(const char *path, db **out)
{
    if (out == NULL)
        return DB_ERR_INVAL;
    *out = NULL;
    db *d = NULL;
    int rc = open_connection(path, DB_READ_WRITE, &d);
    if (rc != DB_OK)
        return rc;
    int version = 0;
    rc = db_schema_version(d, &version);
    if (rc == DB_OK && version != DB_SCHEMA_VERSION)
        rc = DB_ERR_VERSION;
    if (rc == DB_OK)
        rc = configure_writer(d);
    if (rc != DB_OK) {
        db_close(d);
        return rc;
    }
    *out = d;
    return DB_OK;
}

int db_open(const char *path, db_mode mode, db **out)
{
    db *d = NULL;
    int rc = open_connection(path, mode, &d);
    if (rc != DB_OK)
        return rc;

    int version = 0;
    rc = db_schema_version(d, &version);
    if (mode == DB_READ_ONLY) {
        if (rc == DB_OK && version != DB_SCHEMA_VERSION)
            rc = DB_ERR_VERSION;
        if (rc == DB_OK)
            rc = exec(d, "PRAGMA query_only=1");
    } else {
        /* Nowszego schematu nie dotykamy, nawet pragmami. */
        if (rc == DB_OK && version > DB_SCHEMA_VERSION)
            rc = DB_ERR_VERSION;
        if (rc == DB_OK)
            rc = configure_writer(d);
        if (rc == DB_OK)
            rc = db_migrate(d, db_migrations, db_migration_count, DB_SCHEMA_VERSION);
    }

    if (rc != DB_OK) {
        db_close(d);
        return rc;
    }
    *out = d;
    return DB_OK;
}

char *db_default_path(void)
{
    /* Jedno źródło dla demona i klientów (apollonctl search). */
    return search_default_db_path();
}

int db_begin(db *d)
{
    return d != NULL ? exec(d, "BEGIN IMMEDIATE") : DB_ERR_INVAL;
}

int db_commit(db *d)
{
    return d != NULL ? exec(d, "COMMIT") : DB_ERR_INVAL;
}

int db_rollback(db *d)
{
    return d != NULL ? exec(d, "ROLLBACK") : DB_ERR_INVAL;
}

char *db_key(const char *text)
{
    return identity_key(text);
}

/* Przygotowana instrukcja połączenia, gotowa do wiązania; NULL przy błędzie. */
static sqlite3_stmt *stmt_get(db *d, stmt_id id)
{
    if (d->stmts[id] == NULL &&
        sqlite3_prepare_v3(d->conn, stmt_sql[id], -1, SQLITE_PREPARE_PERSISTENT, &d->stmts[id],
                           NULL) != SQLITE_OK)
        return NULL;
    return d->stmts[id];
}

/* Wykonuje instrukcję do końca; z RETURNING pierwsza kolumna trafia do *id. */
static int stmt_run(db *d, sqlite3_stmt *stmt, int64_t *id)
{
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW && id != NULL)
        *id = sqlite3_column_int64(stmt, 0);
    while (rc == SQLITE_ROW)
        rc = sqlite3_step(stmt);
    /* Kod błędu zostaje odczytany przed reset, który by go nadpisał. */
    const int result = rc == SQLITE_DONE ? DB_OK : map_rc(sqlite3_extended_errcode(d->conn));
    sqlite3_reset(stmt);
    sqlite3_clear_bindings(stmt);
    return result;
}

/* Napis; pusty i NULL to brak (NULL w bazie). */
static void bind_text(sqlite3_stmt *stmt, int index, const char *text)
{
    if (text != NULL && text[0] != '\0')
        sqlite3_bind_text(stmt, index, text, -1, SQLITE_STATIC);
}

/* Liczba dodatnia; 0 i mniej to brak. */
static void bind_positive(sqlite3_stmt *stmt, int index, int64_t value)
{
    if (value > 0)
        sqlite3_bind_int64(stmt, index, value);
}

static void bind_real(sqlite3_stmt *stmt, int index, double value)
{
    if (!isnan(value))
        sqlite3_bind_double(stmt, index, value);
}

static int writable(db *d)
{
    if (d == NULL)
        return DB_ERR_INVAL;
    return d->mode == DB_READ_WRITE ? DB_OK : DB_ERR_READONLY;
}

/*
 * Początek pojedynczego zapisu. Poza transakcją: BEGIN IMMEDIATE — blokada
 * pisarza od razu, więc przy kilku połączeniach RW czekamy na busy_timeout,
 * zamiast dostać SQLITE_BUSY_SNAPSHOT przy przejściu z odczytu w zapis
 * (tak kończy się SAVEPOINT w trybie autocommit, który jest DEFERRED).
 * Wewnątrz db_begin(): SAVEPOINT, żeby błąd cofnął tylko ten zapis.
 * *own = true, gdy transakcję zaczęliśmy tutaj.
 */
static int write_begin(db *d, bool *own)
{
    *own = sqlite3_get_autocommit(d->conn) != 0;
    return exec(d, *own ? "BEGIN IMMEDIATE" : "SAVEPOINT db_write");
}

/* Koniec zapisu z write_begin(): zatwierdza przy rc == DB_OK, inaczej cofa. Zwraca wynik. */
static int write_end(db *d, bool own, int rc)
{
    if (own) {
        if (rc == DB_OK) {
            rc = exec(d, "COMMIT");
            if (rc == DB_OK)
                return DB_OK;
        }
        if (sqlite3_get_autocommit(d->conn) == 0)
            exec(d, "ROLLBACK");
        return rc;
    }
    if (rc != DB_OK)
        exec(d, "ROLLBACK TO db_write");
    const int released = exec(d, "RELEASE db_write");
    return rc != DB_OK ? rc : released;
}

/* Jedna instrukcja zapisu z parametrami ?1 i ?2 (liczby), w write_begin/write_end. */
static int write_stmt(db *d, stmt_id id, int64_t a, int64_t b)
{
    sqlite3_stmt *stmt = stmt_get(d, id);
    if (stmt == NULL)
        return DB_ERR_SQL;
    bool own = false;
    int rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    sqlite3_bind_int64(stmt, 1, a);
    if (sqlite3_bind_parameter_count(stmt) >= 2)
        sqlite3_bind_int64(stmt, 2, b);
    return write_end(d, own, stmt_run(d, stmt, NULL));
}

char *db_folder_normalize(const char *path)
{
    return uri_path_normalize(path);
}

/* Postać do porównań: na systemach bez rozróżniania wielkości liter casefold. g_free(). */
static char *folder_compare_key(const char *normalized)
{
    return platform_path_case_insensitive() ? g_utf8_casefold(normalized, -1)
                                            : g_strdup(normalized);
}

/* Czy `inner` to `outer` albo katalog w nim (po całych komponentach ścieżki). */
static bool path_within(const char *outer, const char *inner)
{
    const size_t len = strlen(outer);
    if (strncmp(outer, inner, len) != 0)
        return false;
    return inner[len] == '\0' || inner[len] == '/' || (len > 0 && outer[len - 1] == '/');
}

/* Szuka folderu równego, nadrzędnego albo zagnieżdżonego; *conflict = 0, gdy brak. */
static int folder_find_conflict(db *d, const char *key, int64_t *conflict)
{
    *conflict = 0;
    sqlite3_stmt *stmt = stmt_get(d, STMT_FOLDER_LIST);
    if (stmt == NULL)
        return DB_ERR_SQL;
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        char *other = folder_compare_key((const char *)sqlite3_column_text(stmt, 1));
        const bool clash = path_within(other, key) || path_within(key, other);
        g_free(other);
        if (clash) {
            *conflict = sqlite3_column_int64(stmt, 0);
            break;
        }
    }
    const int result =
        rc == SQLITE_ROW || rc == SQLITE_DONE ? DB_OK : map_rc(sqlite3_extended_errcode(d->conn));
    sqlite3_reset(stmt);
    return result;
}

static int folder_add(db *d, const char *normalized, int64_t *id)
{
    char *key = folder_compare_key(normalized);
    int64_t conflict = 0;
    int rc = folder_find_conflict(d, key, &conflict);
    g_free(key);
    if (rc != DB_OK)
        return rc;
    if (conflict != 0) {
        *id = conflict;
        return DB_ERR_CONFLICT;
    }

    sqlite3_stmt *stmt = stmt_get(d, STMT_FOLDER_ADD);
    if (stmt == NULL)
        return DB_ERR_SQL;
    sqlite3_bind_text(stmt, 1, normalized, -1, SQLITE_STATIC);
    sqlite3_bind_int64(stmt, 2, now_seconds());
    return stmt_run(d, stmt, id);
}

int db_folder_add(db *d, const char *path, int64_t *id)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    if (id == NULL)
        return DB_ERR_INVAL;
    char *normalized = db_folder_normalize(path);
    if (normalized == NULL)
        return DB_ERR_INVAL;

    /* Sprawdzenie i wstawienie razem: drugi pisarz nie wciśnie się pomiędzy. */
    bool own = false;
    rc = write_begin(d, &own);
    if (rc == DB_OK)
        rc = write_end(d, own, folder_add(d, normalized, id));
    g_free(normalized);
    return rc;
}

int db_folder_remove(db *d, int64_t id)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    return write_stmt(d, STMT_FOLDER_REMOVE, id, 0);
}

int db_folder_set_scanned(db *d, int64_t id, int64_t at)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    return write_stmt(d, STMT_FOLDER_SCANNED, id, at);
}

int db_folder_find(db *d, const char *path, int64_t *id)
{
    if (d == NULL || id == NULL)
        return DB_ERR_INVAL;
    *id = 0;
    char *normalized = db_folder_normalize(path);
    if (normalized == NULL)
        return DB_ERR_INVAL;
    char *key = folder_compare_key(normalized);
    g_free(normalized);

    sqlite3_stmt *stmt = stmt_get(d, STMT_FOLDER_LIST);
    if (stmt == NULL) {
        g_free(key);
        return DB_ERR_SQL;
    }
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        char *other = folder_compare_key((const char *)sqlite3_column_text(stmt, 1));
        const bool same = strcmp(other, key) == 0;
        g_free(other);
        if (same) {
            *id = sqlite3_column_int64(stmt, 0);
            break;
        }
    }
    const int result =
        rc == SQLITE_ROW || rc == SQLITE_DONE ? DB_OK : map_rc(sqlite3_extended_errcode(d->conn));
    sqlite3_reset(stmt);
    g_free(key);
    return result;
}

int db_folder_list(db *d, db_folder **out, size_t *count)
{
    if (d == NULL || out == NULL || count == NULL)
        return DB_ERR_INVAL;
    *out = NULL;
    *count = 0;
    sqlite3_stmt *stmt = stmt_get(d, STMT_FOLDER_LIST_FULL);
    if (stmt == NULL)
        return DB_ERR_SQL;

    GArray *list = g_array_new(FALSE, TRUE, sizeof(db_folder));
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        db_folder f = {
            .id = sqlite3_column_int64(stmt, 0),
            .path = g_strdup((const char *)sqlite3_column_text(stmt, 1)),
            .scanned_at = sqlite3_column_int64(stmt, 2), /* NULL daje 0 */
            .tracks = sqlite3_column_int64(stmt, 3),
        };
        g_array_append_val(list, f);
    }
    const int result = rc == SQLITE_DONE ? DB_OK : map_rc(sqlite3_extended_errcode(d->conn));
    sqlite3_reset(stmt);
    *count = list->len;
    db_folder *items = (db_folder *)(void *)g_array_free(list, FALSE);
    if (result != DB_OK) {
        db_folder_list_free(items, *count);
        *count = 0;
        return result;
    }
    *out = items;
    return DB_OK;
}

void db_folder_list_free(db_folder *folders, size_t count)
{
    if (folders == NULL)
        return;
    for (size_t i = 0; i < count; i++)
        g_free(folders[i].path);
    g_free(folders);
}

int db_folder_tracks(db *d, int64_t folder_id, db_folder_track_fn fn, void *user)
{
    if (d == NULL || fn == NULL)
        return DB_ERR_INVAL;
    sqlite3_stmt *stmt = stmt_get(d, STMT_FOLDER_TRACKS);
    if (stmt == NULL)
        return DB_ERR_SQL;
    sqlite3_bind_int64(stmt, 1, folder_id);
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW)
        fn(user, (const char *)sqlite3_column_text(stmt, 0),
           (const char *)sqlite3_column_text(stmt, 1), sqlite3_column_int64(stmt, 2),
           sqlite3_column_int64(stmt, 3), sqlite3_column_int(stmt, 4));
    const int result = rc == SQLITE_DONE ? DB_OK : map_rc(sqlite3_extended_errcode(d->conn));
    sqlite3_reset(stmt);
    sqlite3_clear_bindings(stmt);
    return result;
}

int db_cover_hashes(db *d, void (*fn)(void *user, const char *hash), void *user)
{
    if (d == NULL || fn == NULL)
        return DB_ERR_INVAL;
    sqlite3_stmt *stmt = stmt_get(d, STMT_COVER_HASHES);
    if (stmt == NULL)
        return DB_ERR_SQL;
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW)
        fn(user, (const char *)sqlite3_column_text(stmt, 0));
    const int result = rc == SQLITE_DONE ? DB_OK : map_rc(sqlite3_extended_errcode(d->conn));
    sqlite3_reset(stmt);
    return result;
}

int db_cover_put(db *d, const char *hash, const char *mime, int width, int height, int64_t *id)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    if (hash == NULL || hash[0] == '\0' || id == NULL)
        return DB_ERR_INVAL;
    sqlite3_stmt *stmt = stmt_get(d, STMT_COVER_PUT);
    if (stmt == NULL)
        return DB_ERR_SQL;
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    bind_text(stmt, 1, hash);
    bind_text(stmt, 2, mime);
    bind_positive(stmt, 3, width);
    bind_positive(stmt, 4, height);
    sqlite3_bind_int64(stmt, 5, now_seconds());
    return write_end(d, own, stmt_run(d, stmt, id));
}

/*
 * Wykonawca o nazwie `name`; *id = 0, gdy nazwy brak. *key dostaje klucz
 * (pusty, gdy brak nazwy) do złożenia klucza albumu. g_free(*key).
 */
static int artist_put(db *d, const char *name, int64_t *id, char **key)
{
    *id = 0;
    *key = name != NULL ? db_key(name) : g_strdup("");
    if ((*key)[0] == '\0')
        return DB_OK;
    sqlite3_stmt *stmt = stmt_get(d, STMT_ARTIST_PUT);
    if (stmt == NULL)
        return DB_ERR_SQL;
    sqlite3_bind_text(stmt, 1, name, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 2, *key, -1, SQLITE_STATIC);
    return stmt_run(d, stmt, id);
}

/* Czy napis ma treść (niepusty klucz). */
/* Kończy odczyt: kod z ostatniego sqlite3_step, instrukcja gotowa do następnego użycia. */
static int read_done(db *d, sqlite3_stmt *stmt, int step)
{
    const int rc = step == SQLITE_ROW || step == SQLITE_DONE
                       ? DB_OK
                       : map_rc(sqlite3_extended_errcode(d->conn));
    sqlite3_reset(stmt);
    sqlite3_clear_bindings(stmt);
    return rc;
}

static bool has_text(const char *text)
{
    if (text == NULL)
        return false;
    char *key = db_key(text);
    const bool ok = key[0] != '\0';
    g_free(key);
    return ok;
}

static int album_upsert(db *d, const char *key, const char *title, int64_t artist_id, int year,
                        int64_t added_at, const char *mbid, int64_t *id)
{
    sqlite3_stmt *stmt = stmt_get(d, STMT_ALBUM_PUT);
    if (stmt == NULL)
        return DB_ERR_SQL;
    sqlite3_bind_text(stmt, 1, key, -1, SQLITE_STATIC);
    bind_text(stmt, 2, title);
    bind_positive(stmt, 3, artist_id);
    bind_positive(stmt, 4, year);
    sqlite3_bind_int64(stmt, 5, added_at);
    bind_text(stmt, 6, mbid);
    return stmt_run(d, stmt, id);
}

/*
 * Album utworu. Tożsamość (docs/DATABASE.md): gdy utwór ma MusicBrainz Album Id —
 * "mb:" + klucz MBID; inaczej (wykonawca albumu, a gdy go brak — wykonawca;
 * tytuł albumu), oba jako klucze db_key(). *id = 0, gdy utwór nie ma albumu.
 */
static int album_put(db *d, const db_track *t, int64_t now, int64_t *id)
{
    *id = 0;
    char *title_key = t->album != NULL ? db_key(t->album) : NULL;
    if (title_key == NULL || title_key[0] == '\0') {
        g_free(title_key);
        return DB_OK;
    }

    const char *owner = has_text(t->album_artist) ? t->album_artist : t->artist;
    int64_t artist_id = 0;
    char *artist_key = NULL;
    int rc = artist_put(d, owner, &artist_id, &artist_key);

    char *key = NULL;
    if (has_text(t->musicbrainz_album_id)) {
        char *mbid_key = db_key(t->musicbrainz_album_id);
        key = g_strconcat("mb:", mbid_key, NULL);
        g_free(mbid_key);
    } else {
        key = identity_album_key(artist_key, title_key);
    }
    if (rc == DB_OK)
        rc = album_upsert(d, key, t->album, artist_id, t->year, now, t->musicbrainz_album_id, id);
    g_free(key);
    g_free(artist_key);
    g_free(title_key);
    return rc;
}

static int put_track(db *d, const db_track *t, bool recognized, int64_t *id)
{
    const int64_t now = now_seconds();
    int64_t artist_id = 0;
    char *artist_key = NULL;
    int rc = artist_put(d, t->artist, &artist_id, &artist_key);
    g_free(artist_key);
    int64_t album_id = 0;
    if (rc == DB_OK)
        rc = album_put(d, t, now, &album_id);
    if (rc != DB_OK)
        return rc;

    sqlite3_stmt *stmt = stmt_get(d, STMT_TRACK_PUT);
    if (stmt == NULL)
        return DB_ERR_SQL;
    bind_text(stmt, 1, t->uri);
    bind_text(stmt, 2, t->path);
    bind_positive(stmt, 3, t->folder_id);
    sqlite3_bind_int64(stmt, 4, t->mtime_us);
    sqlite3_bind_int64(stmt, 5, t->size);
    bind_text(stmt, 6, t->title);
    bind_text(stmt, 7, t->artist);
    bind_text(stmt, 8, t->album_artist);
    bind_text(stmt, 9, t->album);
    bind_positive(stmt, 10, artist_id);
    bind_positive(stmt, 11, album_id);
    bind_positive(stmt, 12, t->track_no);
    bind_positive(stmt, 13, t->track_total);
    bind_positive(stmt, 14, t->disc_no);
    bind_positive(stmt, 15, t->disc_total);
    bind_positive(stmt, 16, t->year);
    bind_text(stmt, 17, t->genre);
    bind_positive(stmt, 18, t->duration_ms);
    bind_text(stmt, 19, t->codec);
    bind_positive(stmt, 20, t->sample_rate);
    bind_positive(stmt, 21, t->bits_per_sample);
    bind_positive(stmt, 22, t->channels);
    bind_positive(stmt, 23, t->bitrate_kbps);
    bind_real(stmt, 24, t->rg_track_gain);
    bind_real(stmt, 25, t->rg_track_peak);
    bind_real(stmt, 26, t->rg_album_gain);
    bind_real(stmt, 27, t->rg_album_peak);
    bind_positive(stmt, 28, t->cover_id);
    sqlite3_bind_int64(stmt, 29, now);
    bind_text(stmt, 30, t->musicbrainz_album_id);
    /* Jak w migracji 3: wykonawca albumu dochodzi, gdy różni się od wykonawcy. */
    char *artists =
        t->album_artist != NULL && (t->artist == NULL || strcmp(t->album_artist, t->artist) != 0)
            ? g_strconcat(t->artist != NULL ? t->artist : "", " ", t->album_artist, NULL)
            : g_strdup(t->artist);
    char *search_title = search_fold(t->title);
    char *search_artist = search_fold(artists);
    char *search_album = search_fold(t->album);
    g_free(artists);
    sqlite3_bind_text(stmt, 31, search_title, -1, g_free);
    sqlite3_bind_text(stmt, 32, search_artist, -1, g_free);
    sqlite3_bind_text(stmt, 33, search_album, -1, g_free);
    sqlite3_bind_int(stmt, 34, t->tags_version);
    sqlite3_bind_int(stmt, 35, t->untagged ? 1 : 0);
    sqlite3_bind_int(stmt, 36, recognized ? 1 : 0);
    int64_t track_id = 0;
    rc = stmt_run(d, stmt, &track_id);
    if (rc == DB_OK && id != NULL)
        *id = track_id;
    return rc;
}

static const char *own_text(const char *file, bool guessed, const unsigned char *known)
{
    return has_text(file) && !guessed ? file : known != NULL ? (const char *)known : file;
}

/*
 * Plik nadal bez tagów, a apollon zna je z rozpoznania zapisanego tylko w bibliotece:
 * w wierszu mają zostać one. Pola, które plik ma sam, wygrywają, jak przy zapisie.
 */
static int track_put(db *d, const db_track *t, int64_t *id)
{
    if (!t->untagged)
        return put_track(d, t, false, id);
    sqlite3_stmt *st = stmt_get(d, STMT_RECOGNIZED);
    if (st == NULL)
        return DB_ERR_SQL;
    bind_text(st, 1, t->uri);
    sqlite3_bind_int64(st, 2, t->mtime_us);
    sqlite3_bind_int64(st, 3, t->size);
    const int step = sqlite3_step(st);
    if (step != SQLITE_ROW) {
        const int rc = read_done(d, st, step);
        return rc == DB_OK ? put_track(d, t, false, id) : rc;
    }
    db_track known = *t;
    known.artist = (const char *)sqlite3_column_text(st, 0);
    known.title = (const char *)sqlite3_column_text(st, 1);
    known.album = own_text(t->album, t->guessed & TAGS_GUESSED_ALBUM, sqlite3_column_text(st, 2));
    known.album_artist = own_text(t->album_artist, false, sqlite3_column_text(st, 3));
    if ((t->track_no == 0 || (t->guessed & TAGS_GUESSED_TRACK)) && sqlite3_column_int(st, 4) > 0) {
        known.track_no = sqlite3_column_int(st, 4);
        known.track_total = t->track_total > 0 ? t->track_total : sqlite3_column_int(st, 5);
    }
    if ((t->disc_no == 0 || (t->guessed & TAGS_GUESSED_DISC)) && sqlite3_column_int(st, 6) > 0) {
        known.disc_no = sqlite3_column_int(st, 6);
        known.disc_total = t->disc_total > 0 ? t->disc_total : sqlite3_column_int(st, 7);
    }
    if (t->year == 0)
        known.year = sqlite3_column_int(st, 8);
    if (t->cover_id == 0)
        known.cover_id = sqlite3_column_int64(st, 9);
    /* `st` trzyma napisy, więc zwalnia się dopiero po zapisie. */
    const int rc = put_track(d, &known, true, id);
    sqlite3_reset(st);
    sqlite3_clear_bindings(st);
    return rc;
}

int db_track_put(db *d, const db_track *t, int64_t *id)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    if (t == NULL || t->uri == NULL || t->uri[0] == '\0' || t->path == NULL || t->path[0] == '\0')
        return DB_ERR_INVAL;

    /* Całość albo nic: błąd w połowie nie zostawia wykonawcy ani albumu bez utworu. */
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    return write_end(d, own, track_put(d, t, id));
}

int db_track_retag(db *d, const char *uri, const replaygain_tags *rg, bool untagged,
                   int tags_version)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    if (uri == NULL || uri[0] == '\0' || rg == NULL)
        return DB_ERR_INVAL;
    sqlite3_stmt *stmt = stmt_get(d, STMT_TRACK_RETAG);
    if (stmt == NULL)
        return DB_ERR_SQL;
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    bind_text(stmt, 1, uri);
    bind_real(stmt, 2, rg->track_gain);
    bind_real(stmt, 3, rg->track_peak);
    bind_real(stmt, 4, rg->album_gain);
    bind_real(stmt, 5, rg->album_peak);
    sqlite3_bind_int(stmt, 6, tags_version);
    sqlite3_bind_int(stmt, 7, untagged ? 1 : 0);
    return write_end(d, own, stmt_run(d, stmt, NULL));
}

static double column_real(sqlite3_stmt *stmt, int i)
{
    return sqlite3_column_type(stmt, i) == SQLITE_NULL ? NAN : sqlite3_column_double(stmt, i);
}

int db_track_replaygain(db *d, const char *uri, replaygain_track *out, bool *found)
{
    if (out == NULL || found == NULL)
        return DB_ERR_INVAL;
    *out = (replaygain_track){.tags = REPLAYGAIN_TAGS_NONE};
    *found = false;
    if (d == NULL || uri == NULL)
        return DB_ERR_INVAL;
    sqlite3_stmt *stmt = stmt_get(d, STMT_TRACK_REPLAYGAIN);
    if (stmt == NULL)
        return DB_ERR_SQL;
    bind_text(stmt, 1, uri);
    const int step = sqlite3_step(stmt);
    if (step == SQLITE_ROW) {
        *found = true;
        out->tags.track_gain = column_real(stmt, 0);
        out->tags.track_peak = column_real(stmt, 1);
        out->tags.album_gain = column_real(stmt, 2);
        out->tags.album_peak = column_real(stmt, 3);
        out->album_id = sqlite3_column_int64(stmt, 4);
    }
    const int rc = step == SQLITE_ROW || step == SQLITE_DONE
                       ? DB_OK
                       : map_rc(sqlite3_extended_errcode(d->conn));
    sqlite3_reset(stmt);
    sqlite3_clear_bindings(stmt);
    return rc;
}

void db_set_busy_timeout(db *d, int ms)
{
    if (d != NULL)
        sqlite3_busy_timeout(d->conn, ms);
}

int db_track_remove(db *d, const char *uri)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    if (uri == NULL || uri[0] == '\0')
        return DB_ERR_INVAL;
    sqlite3_stmt *stmt = stmt_get(d, STMT_TRACK_REMOVE);
    if (stmt == NULL)
        return DB_ERR_SQL;
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    bind_text(stmt, 1, uri);
    return write_end(d, own, stmt_run(d, stmt, NULL));
}

/* Przeniesienia w tabeli tymczasowej: każda tabela dostaje jedno przejście, nie `count`. */
static int moves_fill(db *d, const db_move *moves, size_t count)
{
    int rc = exec(d, "CREATE TEMP TABLE IF NOT EXISTS moves("
                     "  old TEXT PRIMARY KEY, new TEXT NOT NULL, path TEXT NOT NULL) WITHOUT ROWID;"
                     "DELETE FROM temp.moves;");
    sqlite3_stmt *add = NULL;
    if (rc == DB_OK)
        rc = map_rc(sqlite3_prepare_v2(
            d->conn, "INSERT OR IGNORE INTO temp.moves(old, new, path) VALUES(?1, ?2, ?3)", -1,
            &add, NULL));
    for (size_t i = 0; i < count && rc == DB_OK; i++) {
        bind_text(add, 1, moves[i].from);
        bind_text(add, 2, moves[i].to);
        bind_text(add, 3, moves[i].to_path);
        rc = stmt_run(d, add, NULL);
    }
    sqlite3_finalize(add);
    return rc;
}

#define MOVED_URI(table)                                                                           \
    " SET uri = (SELECT new FROM temp.moves WHERE old = " table ".uri)"                            \
    " WHERE uri IN (SELECT old FROM temp.moves);"

static const char moves_sql[] =
    /* Nowy adres już w bibliotece: odsłuchania na jego wiersz, stary wiersz znika. */
    "UPDATE plays SET track_id = (SELECT n.id FROM tracks o JOIN temp.moves m ON m.old = o.uri"
    "  JOIN tracks n ON n.uri = m.new WHERE o.id = plays.track_id)"
    " WHERE track_id IN (SELECT o.id FROM temp.moves m JOIN tracks o ON o.uri = m.old"
    "  JOIN tracks n ON n.uri = m.new);"
    "DELETE FROM tracks WHERE uri IN"
    " (SELECT old FROM temp.moves WHERE new IN (SELECT uri FROM tracks));"
    "UPDATE tracks SET path = (SELECT path FROM temp.moves WHERE old = tracks.uri),"
    " uri = (SELECT new FROM temp.moves WHERE old = tracks.uri)"
    " WHERE uri IN (SELECT old FROM temp.moves);"
    /* Oba polubione: zostaje polubienie nowego. */
    /* Zmiana tracks.uri nie rusza triggerów propozycji: ta idzie za plikiem. */
    "UPDATE tag_writes" MOVED_URI("tag_writes") "UPDATE tag_proposals" MOVED_URI("tag_proposals") "UPDATE OR IGNORE likes" MOVED_URI(
        "likes") "DELETE FROM likes WHERE uri IN (SELECT old FROM temp.moves);"
                 "UPDATE playlist_items" MOVED_URI("playlist_items") "UPDATE queue_items" MOVED_URI(
                     "queue_items") "UPDATE plays" MOVED_URI("plays") "DELETE FROM temp.moves;";

int db_tracks_move(db *d, const db_move *moves, size_t count)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    if (moves == NULL && count > 0)
        return DB_ERR_INVAL;
    for (size_t i = 0; i < count; i++) {
        if (moves[i].from == NULL || moves[i].to == NULL || moves[i].to_path == NULL)
            return DB_ERR_INVAL;
    }
    if (count == 0)
        return DB_OK;
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    rc = moves_fill(d, moves, count);
    if (rc == DB_OK)
        rc = exec(d, moves_sql);
    return write_end(d, own, rc);
}

int db_recent_tracks(db *d, int64_t since, db_recent_track_fn fn, void *user)
{
    if (d == NULL || fn == NULL)
        return DB_ERR_INVAL;
    sqlite3_stmt *stmt = stmt_get(d, STMT_TRACKS_RECENT);
    if (stmt == NULL)
        return DB_ERR_SQL;
    sqlite3_bind_int64(stmt, 1, since);
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW)
        fn(user, (const char *)sqlite3_column_text(stmt, 0),
           (const char *)sqlite3_column_text(stmt, 1), sqlite3_column_int64(stmt, 2));
    const int result = rc == SQLITE_DONE ? DB_OK : map_rc(sqlite3_extended_errcode(d->conn));
    sqlite3_reset(stmt);
    return result;
}

static char *column_dup(sqlite3_stmt *stmt, int col)
{
    const unsigned char *text = sqlite3_column_text(stmt, col);
    return text != NULL ? g_strdup((const char *)text) : NULL;
}

int db_track_by_uri(db *d, const char *uri, db_track_info *out)
{
    if (out != NULL)
        memset(out, 0, sizeof(*out));
    if (d == NULL || uri == NULL || out == NULL)
        return DB_ERR_INVAL;
    sqlite3_stmt *stmt = stmt_get(d, STMT_TRACK_BY_URI);
    if (stmt == NULL)
        return DB_ERR_SQL;
    sqlite3_bind_text(stmt, 1, uri, -1, SQLITE_STATIC);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        out->id = sqlite3_column_int64(stmt, 0);
        out->title = column_dup(stmt, 1);
        out->artist = column_dup(stmt, 2);
        out->album = column_dup(stmt, 3);
        out->album_artist = column_dup(stmt, 4);
        out->duration_ms =
            sqlite3_column_type(stmt, 5) == SQLITE_NULL ? -1 : sqlite3_column_int64(stmt, 5);
        out->cover_hash = column_dup(stmt, 6);
        rc = SQLITE_DONE;
    }
    const int result = rc == SQLITE_DONE ? DB_OK : map_rc(sqlite3_extended_errcode(d->conn));
    sqlite3_reset(stmt);
    sqlite3_clear_bindings(stmt);
    return result;
}

void db_track_info_clear(db_track_info *info)
{
    if (info == NULL)
        return;
    g_free(info->title);
    g_free(info->artist);
    g_free(info->album);
    g_free(info->album_artist);
    g_free(info->cover_hash);
    memset(info, 0, sizeof(*info));
}

int db_play_add(db *d, const db_play *p, int64_t *id)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    if (p == NULL || p->uri == NULL || p->uri[0] == '\0' || p->listened_ms < 0)
        return DB_ERR_INVAL;
    sqlite3_stmt *stmt = stmt_get(d, STMT_PLAY_ADD);
    if (stmt == NULL)
        return DB_ERR_SQL;
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    sqlite3_bind_text(stmt, 1, p->uri, -1, SQLITE_STATIC);
    bind_positive(stmt, 2, p->track_id);
    sqlite3_bind_int64(stmt, 3, p->started_at);
    sqlite3_bind_int64(stmt, 4, p->utc_offset_s);
    sqlite3_bind_int64(stmt, 5, p->listened_ms);
    if (p->duration_ms >= 0)
        sqlite3_bind_int64(stmt, 6, p->duration_ms);
    sqlite3_bind_int(stmt, 7, p->completed ? 1 : 0);
    sqlite3_bind_int(stmt, 8, p->skipped ? 1 : 0);
    sqlite3_bind_int(stmt, 9, p->counted ? 1 : 0);
    bind_text(stmt, 10, p->title);
    bind_text(stmt, 11, p->artist);
    bind_text(stmt, 12, p->album);
    bind_text(stmt, 13, p->album_artist);
    return write_end(d, own, stmt_run(d, stmt, id));
}

int db_track_uris(db *d, void (*fn)(void *user, const char *uri), void *user)
{
    if (d == NULL || fn == NULL)
        return DB_ERR_INVAL;
    sqlite3_stmt *stmt = stmt_get(d, STMT_TRACK_URIS);
    if (stmt == NULL)
        return DB_ERR_SQL;
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW)
        fn(user, (const char *)sqlite3_column_text(stmt, 0));
    const int result = rc == SQLITE_DONE ? DB_OK : map_rc(sqlite3_extended_errcode(d->conn));
    sqlite3_reset(stmt);
    return result;
}

/* ---- playlisty --------------------------------------------------------- */

/* Nazwa bez białych znaków (Unicode) z brzegów; NULL, gdy nic nie zostaje. g_free(). */
static char *playlist_name_clean(const char *name)
{
    if (name == NULL || !g_utf8_validate(name, -1, NULL))
        return NULL;
    const char *start = name;
    while (*start != '\0' && g_unichar_isspace(g_utf8_get_char(start)))
        start = g_utf8_next_char(start);
    const char *end = start;
    for (const char *p = start; *p != '\0'; p = g_utf8_next_char(p)) {
        if (!g_unichar_isspace(g_utf8_get_char(p)))
            end = g_utf8_next_char(p);
    }
    return end > start ? g_strndup(start, (gsize)(end - start)) : NULL;
}

/* Instrukcja z ?1 = id playlisty; DB_ERR_NOT_FOUND, gdy nic nie zmieniła. Pod write_begin. */
static int run_changes(db *d, sqlite3_stmt *stmt)
{
    int rc = stmt_run(d, stmt, NULL);
    if (rc == DB_OK && sqlite3_changes(d->conn) == 0)
        rc = DB_ERR_NOT_FOUND;
    return rc;
}

static int playlist_exists(db *d, int64_t id)
{
    sqlite3_stmt *stmt = stmt_get(d, STMT_PLAYLIST_EXISTS);
    if (stmt == NULL)
        return DB_ERR_SQL;
    sqlite3_bind_int64(stmt, 1, id);
    int64_t found = 0;
    const int rc = stmt_run(d, stmt, &found);
    return rc != DB_OK ? rc : found == id ? DB_OK : DB_ERR_NOT_FOUND;
}

static int playlist_touch(db *d, int64_t id)
{
    sqlite3_stmt *stmt = stmt_get(d, STMT_PLAYLIST_TOUCH);
    if (stmt == NULL)
        return DB_ERR_SQL;
    sqlite3_bind_int64(stmt, 1, id);
    sqlite3_bind_int64(stmt, 2, now_seconds());
    return stmt_run(d, stmt, NULL);
}

/* Id pozycji playlisty w kolejności (indeks = position). g_array_unref(). */
static int playlist_item_ids(db *d, int64_t id, GArray **out)
{
    *out = NULL;
    sqlite3_stmt *stmt = stmt_get(d, STMT_PLAYLIST_ITEM_IDS);
    if (stmt == NULL)
        return DB_ERR_SQL;
    sqlite3_bind_int64(stmt, 1, id);
    GArray *ids = g_array_new(FALSE, FALSE, sizeof(int64_t));
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        const int64_t item = sqlite3_column_int64(stmt, 0);
        g_array_append_val(ids, item);
    }
    const int result = rc == SQLITE_DONE ? DB_OK : map_rc(sqlite3_extended_errcode(d->conn));
    sqlite3_reset(stmt);
    sqlite3_clear_bindings(stmt);
    if (result != DB_OK) {
        g_array_unref(ids);
        return result;
    }
    *out = ids;
    return DB_OK;
}

/* Zapisuje position = indeks dla elementów `order`, które go zmieniły względem `old`. */
static int playlist_renumber(db *d, const GArray *old, const GArray *order, bool *changed)
{
    sqlite3_stmt *stmt = stmt_get(d, STMT_PLAYLIST_ITEM_POSITION);
    if (stmt == NULL)
        return DB_ERR_SQL;
    for (guint i = 0; i < order->len; i++) {
        const int64_t item = g_array_index(order, int64_t, i);
        if (i < old->len && g_array_index(old, int64_t, i) == item)
            continue;
        sqlite3_bind_int64(stmt, 1, item);
        sqlite3_bind_int64(stmt, 2, (int64_t)i);
        const int rc = stmt_run(d, stmt, NULL);
        if (rc != DB_OK)
            return rc;
        if (changed != NULL)
            *changed = true;
    }
    return DB_OK;
}

/*
 * Zbiór id z `item_ids` sprawdzony względem pozycji playlisty `ids`:
 * powtórzenie → DB_ERR_INVAL, id spoza playlisty → DB_ERR_NOT_FOUND.
 * g_hash_table_unref().
 */
static int playlist_item_set(const GArray *ids, const int64_t *item_ids, size_t count,
                             GHashTable **out)
{
    *out = NULL;
    GHashTable *present = g_hash_table_new(g_int64_hash, g_int64_equal);
    for (guint i = 0; i < ids->len; i++)
        g_hash_table_add(present, &g_array_index(ids, int64_t, i));
    GHashTable *set = g_hash_table_new(g_int64_hash, g_int64_equal);
    int rc = DB_OK;
    for (size_t i = 0; i < count && rc == DB_OK; i++) {
        if (g_hash_table_contains(set, &item_ids[i]))
            rc = DB_ERR_INVAL;
        else if (!g_hash_table_contains(present, &item_ids[i]))
            rc = DB_ERR_NOT_FOUND;
        else
            g_hash_table_add(set, (gpointer)&item_ids[i]);
    }
    g_hash_table_unref(present);
    if (rc != DB_OK) {
        g_hash_table_unref(set);
        return rc;
    }
    *out = set;
    return DB_OK;
}

int db_playlist_create(db *d, const char *name, const char *description, int64_t *id)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    char *clean = playlist_name_clean(name);
    if (clean == NULL)
        return DB_ERR_INVAL;
    sqlite3_stmt *stmt = stmt_get(d, STMT_PLAYLIST_CREATE);
    if (stmt == NULL) {
        g_free(clean);
        return DB_ERR_SQL;
    }
    bool own = false;
    rc = write_begin(d, &own);
    if (rc == DB_OK) {
        sqlite3_bind_text(stmt, 1, clean, -1, SQLITE_STATIC);
        bind_text(stmt, 2, description);
        sqlite3_bind_int64(stmt, 3, now_seconds());
        rc = write_end(d, own, stmt_run(d, stmt, id));
    }
    g_free(clean);
    return rc;
}

int db_playlist_rename(db *d, int64_t id, const char *name)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    char *clean = playlist_name_clean(name);
    if (clean == NULL)
        return DB_ERR_INVAL;
    sqlite3_stmt *stmt = stmt_get(d, STMT_PLAYLIST_RENAME);
    if (stmt == NULL) {
        g_free(clean);
        return DB_ERR_SQL;
    }
    bool own = false;
    rc = write_begin(d, &own);
    if (rc == DB_OK) {
        sqlite3_bind_int64(stmt, 1, id);
        sqlite3_bind_text(stmt, 2, clean, -1, SQLITE_STATIC);
        sqlite3_bind_int64(stmt, 3, now_seconds());
        rc = write_end(d, own, run_changes(d, stmt));
    }
    g_free(clean);
    return rc;
}

int db_playlist_set_description(db *d, int64_t id, const char *description)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    if (description != NULL && !g_utf8_validate(description, -1, NULL))
        return DB_ERR_INVAL;
    sqlite3_stmt *stmt = stmt_get(d, STMT_PLAYLIST_DESCRIBE);
    if (stmt == NULL)
        return DB_ERR_SQL;
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    sqlite3_bind_int64(stmt, 1, id);
    bind_text(stmt, 2, description);
    sqlite3_bind_int64(stmt, 3, now_seconds());
    return write_end(d, own, run_changes(d, stmt));
}

int db_playlist_set_cover(db *d, int64_t id, const char *hash, const char *mime, int width,
                          int height)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    sqlite3_stmt *stmt = stmt_get(d, STMT_PLAYLIST_COVER);
    if (stmt == NULL)
        return DB_ERR_SQL;
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    int64_t cover = 0;
    if (hash != NULL)
        rc = db_cover_put(d, hash, mime, width, height, &cover);
    if (rc == DB_OK) {
        sqlite3_bind_int64(stmt, 1, id);
        if (cover > 0)
            sqlite3_bind_int64(stmt, 2, cover);
        else
            sqlite3_bind_null(stmt, 2);
        sqlite3_bind_int64(stmt, 3, now_seconds());
        rc = run_changes(d, stmt);
    }
    return write_end(d, own, rc);
}

int db_playlist_delete(db *d, int64_t id)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    sqlite3_stmt *stmt = stmt_get(d, STMT_PLAYLIST_DELETE);
    if (stmt == NULL)
        return DB_ERR_SQL;
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    sqlite3_bind_int64(stmt, 1, id);
    return write_end(d, own, run_changes(d, stmt));
}

static int playlist_add(db *d, int64_t id, char *const *uris, size_t count, int64_t position)
{
    int rc = playlist_exists(d, id);
    GArray *ids = NULL;
    if (rc == DB_OK)
        rc = playlist_item_ids(d, id, &ids);
    if (rc != DB_OK)
        return rc;
    const int64_t n = (int64_t)ids->len;
    g_array_unref(ids);
    if (position < 0)
        position = n;
    if (position > n)
        return DB_ERR_INVAL;

    if (position < n) {
        sqlite3_stmt *shift = stmt_get(d, STMT_PLAYLIST_SHIFT);
        if (shift == NULL)
            return DB_ERR_SQL;
        sqlite3_bind_int64(shift, 1, id);
        sqlite3_bind_int64(shift, 2, position);
        sqlite3_bind_int64(shift, 3, (int64_t)count);
        rc = stmt_run(d, shift, NULL);
        if (rc != DB_OK)
            return rc;
    }
    sqlite3_stmt *add = stmt_get(d, STMT_PLAYLIST_ITEM_ADD);
    if (add == NULL)
        return DB_ERR_SQL;
    const int64_t now = now_seconds();
    for (size_t i = 0; i < count && rc == DB_OK; i++) {
        sqlite3_bind_int64(add, 1, id);
        sqlite3_bind_int64(add, 2, position + (int64_t)i);
        sqlite3_bind_text(add, 3, uris[i], -1, SQLITE_STATIC);
        sqlite3_bind_int64(add, 4, now);
        rc = stmt_run(d, add, NULL);
    }
    return rc == DB_OK ? playlist_touch(d, id) : rc;
}

int db_playlist_add(db *d, int64_t id, char *const *uris, size_t count, int64_t position)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    if (uris == NULL || count == 0)
        return DB_ERR_INVAL;
    for (size_t i = 0; i < count; i++) {
        if (uris[i] == NULL || uris[i][0] == '\0')
            return DB_ERR_INVAL;
    }
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    return write_end(d, own, playlist_add(d, id, uris, count, position));
}

static int playlist_remove(db *d, int64_t id, const int64_t *item_ids, size_t count)
{
    int rc = playlist_exists(d, id);
    GArray *ids = NULL;
    GHashTable *gone = NULL;
    GArray *rest = NULL;
    if (rc == DB_OK)
        rc = playlist_item_ids(d, id, &ids);
    if (rc == DB_OK)
        rc = playlist_item_set(ids, item_ids, count, &gone);
    sqlite3_stmt *remove = rc == DB_OK ? stmt_get(d, STMT_PLAYLIST_ITEM_REMOVE) : NULL;
    if (rc == DB_OK && remove == NULL)
        rc = DB_ERR_SQL;
    for (size_t i = 0; i < count && rc == DB_OK; i++) {
        sqlite3_bind_int64(remove, 1, item_ids[i]);
        rc = stmt_run(d, remove, NULL);
    }
    if (rc == DB_OK) {
        rest = g_array_sized_new(FALSE, FALSE, sizeof(int64_t), ids->len);
        for (guint i = 0; i < ids->len; i++) {
            if (!g_hash_table_contains(gone, &g_array_index(ids, int64_t, i)))
                g_array_append_val(rest, g_array_index(ids, int64_t, i));
        }
        rc = playlist_renumber(d, ids, rest, NULL);
    }
    if (rc == DB_OK)
        rc = playlist_touch(d, id);
    if (rest != NULL)
        g_array_unref(rest);
    if (gone != NULL)
        g_hash_table_unref(gone);
    if (ids != NULL)
        g_array_unref(ids);
    return rc;
}

int db_playlist_remove(db *d, int64_t id, const int64_t *item_ids, size_t count)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    if (item_ids == NULL || count == 0)
        return DB_ERR_INVAL;
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    return write_end(d, own, playlist_remove(d, id, item_ids, count));
}

static int playlist_move(db *d, int64_t id, const int64_t *item_ids, size_t count, int64_t position,
                         bool *changed)
{
    int rc = playlist_exists(d, id);
    GArray *ids = NULL;
    GHashTable *moved = NULL;
    GArray *order = NULL;
    if (rc == DB_OK)
        rc = playlist_item_ids(d, id, &ids);
    if (rc == DB_OK)
        rc = playlist_item_set(ids, item_ids, count, &moved);
    if (rc == DB_OK && position > (int64_t)(ids->len - count))
        rc = DB_ERR_INVAL;
    if (rc == DB_OK) {
        /* Reszta w kolejności, a blok (w kolejności playlisty) wstawiony na `position`. */
        GArray *block = g_array_sized_new(FALSE, FALSE, sizeof(int64_t), (guint)count);
        order = g_array_sized_new(FALSE, FALSE, sizeof(int64_t), ids->len);
        for (guint i = 0; i < ids->len; i++) {
            const int64_t item = g_array_index(ids, int64_t, i);
            if (g_hash_table_contains(moved, &item))
                g_array_append_val(block, item);
            else
                g_array_append_val(order, item);
        }
        g_array_insert_vals(order, (guint)position, block->data, block->len);
        g_array_unref(block);
        bool any = false;
        rc = playlist_renumber(d, ids, order, &any);
        if (rc == DB_OK && any)
            rc = playlist_touch(d, id);
        if (changed != NULL)
            *changed = any;
    }
    if (order != NULL)
        g_array_unref(order);
    if (moved != NULL)
        g_hash_table_unref(moved);
    if (ids != NULL)
        g_array_unref(ids);
    return rc;
}

int db_playlist_move(db *d, int64_t id, const int64_t *item_ids, size_t count, int64_t position,
                     bool *changed)
{
    if (changed != NULL)
        *changed = false;
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    if (item_ids == NULL || count == 0 || position < 0)
        return DB_ERR_INVAL;
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    rc = write_end(d, own, playlist_move(d, id, item_ids, count, position, changed));
    if (rc != DB_OK && changed != NULL)
        *changed = false;
    return rc;
}

/* ---- polubione ----------------------------------------------------------- */

static int likes_write(db *d, stmt_id id, char *const *uris, size_t count, int64_t *changed)
{
    if (changed != NULL)
        *changed = 0;
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    if (uris == NULL || count == 0)
        return DB_ERR_INVAL;
    for (size_t i = 0; i < count; i++) {
        if (uris[i] == NULL || uris[i][0] == '\0')
            return DB_ERR_INVAL;
    }
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    const int64_t now = g_get_real_time() / G_USEC_PER_SEC;
    int64_t n = 0;
    sqlite3_stmt *stmt = stmt_get(d, id);
    if (stmt == NULL)
        rc = DB_ERR_SQL;
    for (size_t i = 0; i < count && rc == DB_OK; i++) {
        sqlite3_bind_text(stmt, 1, uris[i], -1, SQLITE_STATIC);
        if (id == STMT_LIKE_ADD)
            sqlite3_bind_int64(stmt, 2, now);
        rc = stmt_run(d, stmt, NULL);
        if (rc == DB_OK)
            n += sqlite3_changes(d->conn);
    }
    rc = write_end(d, own, rc);
    if (rc == DB_OK && changed != NULL)
        *changed = n;
    return rc;
}

int db_like_add(db *d, char *const *uris, size_t count, int64_t *changed)
{
    return likes_write(d, STMT_LIKE_ADD, uris, count, changed);
}

int db_like_remove(db *d, char *const *uris, size_t count, int64_t *changed)
{
    return likes_write(d, STMT_LIKE_REMOVE, uris, count, changed);
}

/* ---- zapamiętana kolejka ------------------------------------------------ */

static int queue_items_write(db *d, const db_queue *q)
{
    sqlite3_stmt *clear = stmt_get(d, STMT_QUEUE_CLEAR);
    sqlite3_stmt *add = stmt_get(d, STMT_QUEUE_ITEM_ADD);
    if (clear == NULL || add == NULL)
        return DB_ERR_SQL;
    int rc = stmt_run(d, clear, NULL);
    for (size_t i = 0; i < q->count && rc == DB_OK; i++) {
        sqlite3_bind_int64(add, 1, (sqlite3_int64)i);
        sqlite3_bind_text(add, 2, q->uris[i], -1, SQLITE_STATIC);
        sqlite3_bind_int(add, 3, q->next != NULL && q->next[i] ? 1 : 0);
        if (q->shuffle && q->original != NULL)
            sqlite3_bind_int64(add, 4, (sqlite3_int64)q->original[i]);
        rc = stmt_run(d, add, NULL);
    }
    return rc;
}

int db_queue_save(db *d, db_queue_part part, const db_queue *q)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    const bool items = part == DB_QUEUE_ITEMS;
    if (q == NULL || (items && q->uris == NULL && q->count > 0))
        return DB_ERR_INVAL;
    for (size_t i = 0; items && i < q->count; i++) {
        if (q->uris[i] == NULL)
            return DB_ERR_INVAL;
    }
    sqlite3_stmt *state =
        stmt_get(d, part == DB_QUEUE_MODES ? STMT_QUEUE_MODES_SET : STMT_QUEUE_STATE_SET);
    if (state == NULL)
        return DB_ERR_SQL;
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    if (items)
        rc = queue_items_write(d, q);
    if (rc == DB_OK) {
        sqlite3_bind_int64(state, 1, g_get_real_time() / G_USEC_PER_SEC);
        sqlite3_bind_int(state, 2, q->shuffle ? 1 : 0);
        sqlite3_bind_int(state, 3, q->repeat);
        if (part != DB_QUEUE_MODES) {
            sqlite3_bind_int64(state, 4, q->queue_index >= 0 ? q->queue_index : -1);
            sqlite3_bind_int64(state, 5, q->position_ms > 0 ? q->position_ms : 0);
        }
        rc = stmt_run(d, state, NULL);
    }
    return write_end(d, own, rc);
}

/* Pola propozycji od numeru `first`: kolejność jak w db_proposal_tags. */
static void bind_proposal_tags(sqlite3_stmt *stmt, int first, const db_proposal_tags *t)
{
    bind_text(stmt, first, t->artist);
    bind_text(stmt, first + 1, t->title);
    bind_text(stmt, first + 2, t->album);
    bind_text(stmt, first + 3, t->album_artist);
    bind_positive(stmt, first + 4, t->track_no);
    bind_positive(stmt, first + 5, t->track_total);
    bind_positive(stmt, first + 6, t->disc_no);
    bind_positive(stmt, first + 7, t->disc_total);
    bind_positive(stmt, first + 8, t->year);
}

int db_proposal_put(db *d, const db_proposal *p)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    if (p == NULL || p->uri == NULL)
        return DB_ERR_INVAL;
    sqlite3_stmt *stmt = stmt_get(d, STMT_PROPOSAL_PUT);
    if (stmt == NULL)
        return DB_ERR_SQL;
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    /* Osobne DELETE, nie OR REPLACE: ten nie rusza triggera, który sprząta starą okładkę. */
    rc = db_proposal_remove(d, p->uri);
    if (rc != DB_OK)
        return write_end(d, own, rc);
    bind_text(stmt, 1, p->uri);
    sqlite3_bind_int(stmt, 2, (int)p->source);
    sqlite3_bind_int(stmt, 3, p->confidence);
    bind_real(stmt, 4, p->score);
    bind_proposal_tags(stmt, 5, &p->tags);
    bind_text(stmt, 14, p->recording_mbid);
    bind_text(stmt, 15, p->release_mbid);
    bind_positive(stmt, 16, p->cover_id);
    bind_text(stmt, 17, p->cover_file);
    sqlite3_bind_int64(stmt, 18, p->file_mtime);
    sqlite3_bind_int64(stmt, 19, p->file_size);
    sqlite3_bind_int64(stmt, 20, g_get_real_time() / G_USEC_PER_SEC);
    int64_t id = 0;
    rc = stmt_run(d, stmt, &id);
    if (rc == DB_OK && id == 0)
        rc = DB_ERR_NOT_FOUND;
    return write_end(d, own, rc);
}

int db_proposal_decide(db *d, const char *uri, db_proposal_decision decision,
                       const db_proposal_tags *tags)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    if (uri == NULL || decision < DB_PROPOSAL_UNDECIDED || decision > DB_PROPOSAL_REJECTED)
        return DB_ERR_INVAL;
    sqlite3_stmt *edit = stmt_get(d, STMT_PROPOSAL_EDIT);
    sqlite3_stmt *decide = stmt_get(d, STMT_PROPOSAL_DECIDE);
    if (edit == NULL || decide == NULL)
        return DB_ERR_SQL;
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    if (tags != NULL) {
        bind_text(edit, 1, uri);
        bind_proposal_tags(edit, 2, tags);
        rc = stmt_run(d, edit, NULL);
    }
    int64_t id = 0;
    if (rc == DB_OK) {
        bind_text(decide, 1, uri);
        sqlite3_bind_int(decide, 2, (int)decision);
        sqlite3_bind_int64(decide, 3, g_get_real_time() / G_USEC_PER_SEC);
        rc = stmt_run(d, decide, &id);
    }
    if (rc == DB_OK && id == 0)
        rc = DB_ERR_NOT_FOUND;
    return write_end(d, own, rc);
}

int db_proposal_file(db *d, const char *uri, int64_t *mtime, int64_t *size)
{
    if (d == NULL || uri == NULL || mtime == NULL || size == NULL)
        return DB_ERR_INVAL;
    sqlite3_stmt *stmt = stmt_get(d, STMT_PROPOSAL_FILE);
    if (stmt == NULL)
        return DB_ERR_SQL;
    bind_text(stmt, 1, uri);
    const int step = sqlite3_step(stmt);
    if (step == SQLITE_ROW) {
        *mtime = sqlite3_column_int64(stmt, 0);
        *size = sqlite3_column_int64(stmt, 1);
    }
    const int rc = read_done(d, stmt, step);
    return rc == DB_OK && step != SQLITE_ROW ? DB_ERR_NOT_FOUND : rc;
}

int db_proposal_remove(db *d, const char *uri)
{
    const int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    if (uri == NULL)
        return DB_ERR_INVAL;
    sqlite3_stmt *stmt = stmt_get(d, STMT_PROPOSAL_REMOVE);
    if (stmt == NULL)
        return DB_ERR_SQL;
    bind_text(stmt, 1, uri);
    return stmt_run(d, stmt, NULL);
}

int db_untagged_count(db *d, int64_t *count)
{
    if (d == NULL || count == NULL)
        return DB_ERR_INVAL;
    *count = 0;
    sqlite3_stmt *stmt = stmt_get(d, STMT_UNTAGGED_COUNT);
    if (stmt == NULL)
        return DB_ERR_SQL;
    const int step = sqlite3_step(stmt);
    if (step == SQLITE_ROW)
        *count = sqlite3_column_int64(stmt, 0);
    return read_done(d, stmt, step);
}

int db_untagged_tracks(db *d, const char *uri, db_untagged_fn fn, void *user)
{
    if (d == NULL || fn == NULL)
        return DB_ERR_INVAL;
    sqlite3_stmt *stmt = stmt_get(d, uri != NULL ? STMT_UNTAGGED_ONE : STMT_UNTAGGED_NEW);
    if (stmt == NULL)
        return DB_ERR_SQL;
    if (uri != NULL)
        bind_text(stmt, 1, uri);
    int step;
    while ((step = sqlite3_step(stmt)) == SQLITE_ROW)
        fn(user, (const char *)sqlite3_column_text(stmt, 0),
           (const char *)sqlite3_column_text(stmt, 1), (const char *)sqlite3_column_text(stmt, 2));
    return read_done(d, stmt, step);
}

int db_proposal_cover_files(db *d, void (*fn)(void *user, const char *file), void *user)
{
    if (d == NULL || fn == NULL)
        return DB_ERR_INVAL;
    sqlite3_stmt *stmt = stmt_get(d, STMT_PROPOSAL_COVER_FILES);
    if (stmt == NULL)
        return DB_ERR_SQL;
    int step;
    while ((step = sqlite3_step(stmt)) == SQLITE_ROW)
        fn(user, (const char *)sqlite3_column_text(stmt, 0));
    return read_done(d, stmt, step);
}

int db_setting_set(db *d, const char *key, const char *value)
{
    const int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    if (key == NULL || value == NULL)
        return DB_ERR_INVAL;
    sqlite3_stmt *s = stmt_get(d, STMT_SETTING_SET);
    if (s == NULL)
        return DB_ERR_SQL;
    sqlite3_bind_text(s, 1, key, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 2, value, -1, SQLITE_TRANSIENT);
    return stmt_run(d, s, NULL);
}

int db_setting_get(db *d, const char *key, char **out)
{
    if (out == NULL)
        return DB_ERR_INVAL;
    *out = NULL;
    if (d == NULL || key == NULL)
        return DB_ERR_INVAL;
    sqlite3_stmt *s = stmt_get(d, STMT_SETTING_GET);
    if (s == NULL)
        return DB_ERR_SQL;
    sqlite3_bind_text(s, 1, key, -1, SQLITE_TRANSIENT);
    const int step = sqlite3_step(s);
    if (step == SQLITE_ROW)
        *out = g_strdup((const char *)sqlite3_column_text(s, 0));
    const int rc = step == SQLITE_ROW || step == SQLITE_DONE
                       ? DB_OK
                       : map_rc(sqlite3_extended_errcode(d->conn));
    sqlite3_reset(s);
    sqlite3_clear_bindings(s);
    return rc;
}

#define TAGS_SCANNED_KEY "tags_version"

int db_set_tags_scanned(db *d, int version)
{
    int now = 0;
    const int rc = db_get_tags_scanned(d, &now);
    if (rc != DB_OK || now == version)
        return rc;
    char *text = g_strdup_printf("%d", version);
    const int wr = db_setting_set(d, TAGS_SCANNED_KEY, text);
    g_free(text);
    return wr;
}

int db_get_tags_scanned(db *d, int *version)
{
    if (version == NULL)
        return DB_ERR_INVAL;
    *version = 0;
    char *text = NULL;
    const int rc = db_setting_get(d, TAGS_SCANNED_KEY, &text);
    if (text != NULL)
        *version = (int)g_ascii_strtoll(text, NULL, 10);
    g_free(text);
    return rc;
}

/* ---- łączenie albumów (album_group.h) ------------------------------------ */

typedef struct {
    int64_t id, added_at;
    int year;
    char *path, *artist, *album_artist, *album, *key;
} group_row;

static void group_row_clear(gpointer p)
{
    group_row *r = p;
    g_free(r->path);
    g_free(r->artist);
    g_free(r->album_artist);
    g_free(r->album);
    g_free(r->key);
}

static int regroup_track(db *d, const group_row *r, const album_group_track *t)
{
    int64_t artist_id = 0, album_id = 0;
    char *artist_key = NULL;
    int rc = artist_put(d, t->owner, &artist_id, &artist_key);
    g_free(artist_key);
    if (rc == DB_OK)
        rc = album_upsert(d, t->key, t->title, artist_id, r->year, r->added_at, NULL, &album_id);
    sqlite3_stmt *st = rc == DB_OK ? stmt_get(d, STMT_TRACK_SET_ALBUM) : NULL;
    if (st == NULL)
        return rc != DB_OK ? rc : DB_ERR_SQL;
    sqlite3_bind_int64(st, 1, r->id);
    sqlite3_bind_int64(st, 2, album_id);
    return stmt_run(d, st, NULL);
}

int db_albums_regroup(db *d, int64_t *moved)
{
    if (moved != NULL)
        *moved = 0;
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;

    GArray *rows = g_array_new(FALSE, TRUE, sizeof(group_row));
    GArray *tracks = g_array_new(FALSE, TRUE, sizeof(album_group_track));
    g_array_set_clear_func(rows, group_row_clear);
    sqlite3_stmt *st = stmt_get(d, STMT_ALBUM_TRACKS);
    if (st == NULL) {
        rc = DB_ERR_SQL;
    } else {
        int step;
        while ((step = sqlite3_step(st)) == SQLITE_ROW) {
            const group_row r = {.id = sqlite3_column_int64(st, 0),
                                 .path = column_dup(st, 1),
                                 .artist = column_dup(st, 2),
                                 .album_artist = column_dup(st, 3),
                                 .album = column_dup(st, 4),
                                 .year = sqlite3_column_int(st, 7),
                                 .added_at = sqlite3_column_int64(st, 8),
                                 .key = column_dup(st, 9)};
            const album_group_track t = {.path = r.path,
                                         .artist = r.artist,
                                         .album_artist = r.album_artist,
                                         .album = r.album,
                                         .disc_no = sqlite3_column_int(st, 5),
                                         .track_no = sqlite3_column_int(st, 6)};
            g_array_append_val(rows, r);
            g_array_append_val(tracks, t);
        }
        rc = read_done(d, st, step);
    }
    album_group_track *all = (album_group_track *)(void *)tracks->data;
    if (rc == DB_OK)
        album_group_assign(all, tracks->len);
    int64_t changed = 0;
    for (guint i = 0; i < rows->len && rc == DB_OK; i++) {
        const group_row *r = &g_array_index(rows, group_row, i);
        if (g_strcmp0(r->key, all[i].key) == 0)
            continue;
        rc = regroup_track(d, r, &all[i]);
        changed++;
    }
    album_group_clear(all, tracks->len);
    g_array_unref(tracks);
    g_array_unref(rows);
    rc = write_end(d, own, rc);
    if (rc == DB_OK && moved != NULL)
        *moved = changed;
    return rc;
}

#define ALBUMS_VERSION_KEY "albums_version"

int db_albums_regroup_once(db *d)
{
    char *text = NULL;
    int rc = db_setting_get(d, ALBUMS_VERSION_KEY, &text);
    const int64_t known = text != NULL ? g_ascii_strtoll(text, NULL, 10) : 0;
    g_free(text);
    if (rc != DB_OK || known >= ALBUM_GROUP_VERSION)
        return rc;
    rc = db_albums_regroup(d, NULL);
    if (rc != DB_OK)
        return rc;
    text = g_strdup_printf("%d", ALBUM_GROUP_VERSION);
    rc = db_setting_set(d, ALBUMS_VERSION_KEY, text);
    g_free(text);
    return rc;
}

void db_queue_clear(db_queue *q)
{
    if (q == NULL)
        return;
    for (size_t i = 0; i < q->count; i++)
        g_free(q->uris[i]);
    g_free(q->uris);
    g_free(q->next);
    g_free(q->original);
    memset(q, 0, sizeof(*q));
    q->queue_index = -1;
}

int db_queue_load(db *d, db_queue *out)
{
    if (d == NULL || out == NULL)
        return DB_ERR_INVAL;
    memset(out, 0, sizeof(*out));
    out->queue_index = -1;
    sqlite3_stmt *items = stmt_get(d, STMT_QUEUE_ITEMS);
    sqlite3_stmt *state = stmt_get(d, STMT_QUEUE_STATE);
    if (items == NULL || state == NULL)
        return DB_ERR_SQL;

    /* Jedna migawka na obie tabele: zapis demona nie wejdzie pomiędzy. */
    bool own = sqlite3_get_autocommit(d->conn) != 0;
    int rc = own ? exec(d, "BEGIN") : DB_OK;
    GPtrArray *uris = g_ptr_array_new();
    GByteArray *next = g_byte_array_new();
    GArray *original = g_array_new(FALSE, FALSE, sizeof(uint32_t));
    int step = SQLITE_DONE;
    while (rc == DB_OK && (step = sqlite3_step(items)) == SQLITE_ROW) {
        const char *uri = (const char *)sqlite3_column_text(items, 0);
        const guint8 mark = sqlite3_column_int(items, 1) != 0;
        g_ptr_array_add(uris, g_strdup(uri != NULL ? uri : ""));
        g_byte_array_append(next, &mark, 1);
        const sqlite3_int64 number = sqlite3_column_int64(items, 2);
        if (sqlite3_column_type(items, 2) == SQLITE_INTEGER && number >= 0 && number < UINT32_MAX) {
            const uint32_t n = (uint32_t)number;
            g_array_append_val(original, n);
        }
    }
    if (rc == DB_OK && step != SQLITE_DONE)
        rc = map_rc(sqlite3_extended_errcode(d->conn));
    sqlite3_reset(items);
    if (rc == DB_OK) {
        step = sqlite3_step(state);
        if (step == SQLITE_ROW) {
            out->queue_index = sqlite3_column_int64(state, 0);
            out->position_ms = sqlite3_column_int64(state, 1);
            out->shuffle = sqlite3_column_int(state, 2) != 0;
            out->repeat = sqlite3_column_int(state, 3);
        } else if (step != SQLITE_DONE) {
            rc = map_rc(sqlite3_extended_errcode(d->conn));
        }
        sqlite3_reset(state);
    }
    if (own && sqlite3_get_autocommit(d->conn) == 0)
        exec(d, rc == DB_OK ? "COMMIT" : "ROLLBACK");

    out->count = uris->len;
    out->uris = (char **)g_ptr_array_free(uris, FALSE);
    out->next = g_byte_array_free(next, FALSE);
    /* Brak choćby jednego numeru: kolejność jak zapisana. */
    const bool complete = original->len == out->count && out->count > 0;
    out->original = (uint32_t *)(void *)g_array_free(original, !complete);
    if (rc != DB_OK) {
        db_queue_clear(out);
        return rc;
    }
    if (out->queue_index < 0 || out->queue_index >= (int64_t)out->count)
        out->queue_index = -1;
    if (out->position_ms < 0)
        out->position_ms = 0;
    return DB_OK;
}

/* ---- zapisy tagów ----------------------------------------------------------- */

int db_set_durable(db *d)
{
    const int rc = writable(d);
    return rc == DB_OK ? exec(d, "PRAGMA synchronous=FULL") : rc;
}

static void write_free(gpointer data)
{
    db_write *w = data;
    g_free(w->uri);
    g_free((char *)w->tags.artist);
    g_free((char *)w->tags.title);
    g_free((char *)w->tags.album);
    g_free((char *)w->tags.album_artist);
    g_free(w->recording_mbid);
    g_free(w->release_mbid);
    g_free(w->cover_file);
    g_free(w->copy);
    g_free(w->backup);
    g_free(w);
}

void db_writes_free(GPtrArray *writes)
{
    if (writes != NULL)
        g_ptr_array_unref(writes);
}

/* Uruchamia przygotowane zapytanie w (ewentualnie własnej) transakcji. */
static int write_one(db *d, sqlite3_stmt *stmt, int64_t *id)
{
    bool own = false;
    const int rc = write_begin(d, &own);
    if (rc != DB_OK) {
        sqlite3_clear_bindings(stmt);
        return rc;
    }
    return write_end(d, own, stmt_run(d, stmt, id));
}

int db_write_forget(db *d, const char *uri)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    sqlite3_stmt *undecide = stmt_get(d, STMT_WRITE_UNDECIDE);
    sqlite3_stmt *forget = stmt_get(d, STMT_WRITE_FORGET);
    if (undecide == NULL || forget == NULL)
        return DB_ERR_SQL;
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    bind_text(undecide, 1, uri);
    rc = stmt_run(d, undecide, NULL);
    if (rc == DB_OK) {
        bind_text(forget, 1, uri);
        rc = stmt_run(d, forget, NULL);
    }
    return write_end(d, own, rc);
}

int db_write_request(db *d, const char *uri, int64_t batch)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    if (uri == NULL)
        return DB_ERR_INVAL;
    sqlite3_stmt *forget = stmt_get(d, STMT_WRITE_FORGET);
    sqlite3_stmt *stmt = stmt_get(d, STMT_WRITE_REQUEST);
    if (stmt == NULL || forget == NULL)
        return DB_ERR_SQL;
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    bind_text(forget, 1, uri);
    rc = stmt_run(d, forget, NULL);
    int64_t id = 0;
    if (rc == DB_OK) {
        bind_text(stmt, 1, uri);
        sqlite3_bind_int64(stmt, 2, batch);
        sqlite3_bind_int64(stmt, 3, now_seconds());
        rc = stmt_run(d, stmt, &id);
    }
    if (rc == DB_OK && id == 0)
        rc = DB_ERR_NOT_FOUND;
    return write_end(d, own, rc);
}

static char *dup_text(sqlite3_stmt *st, int col)
{
    return g_strdup((const char *)sqlite3_column_text(st, col));
}

int db_writes_load(db *d, db_write_state state, GPtrArray **out)
{
    if (out == NULL)
        return DB_ERR_INVAL;
    *out = NULL;
    if (d == NULL)
        return DB_ERR_INVAL;
    sqlite3_stmt *st = stmt_get(d, STMT_WRITE_LOAD);
    if (st == NULL)
        return DB_ERR_SQL;
    sqlite3_bind_int(st, 1, (int)state);
    GPtrArray *list = g_ptr_array_new_with_free_func(write_free);
    int step;
    while ((step = sqlite3_step(st)) == SQLITE_ROW) {
        db_write *w = g_new0(db_write, 1);
        w->id = sqlite3_column_int64(st, 0);
        w->uri = dup_text(st, 1);
        w->state = (db_write_state)sqlite3_column_int(st, 2);
        w->in_library = sqlite3_column_int(st, 3) != 0;
        w->reason = sqlite3_column_int(st, 4);
        w->fields = (unsigned)sqlite3_column_int(st, 5);
        w->source = (db_proposal_source)sqlite3_column_int(st, 6);
        w->confidence = sqlite3_column_int(st, 7);
        w->score = sqlite3_column_type(st, 8) == SQLITE_NULL ? NAN : sqlite3_column_double(st, 8);
        w->tags = (db_proposal_tags){
            .artist = dup_text(st, 9),
            .title = dup_text(st, 10),
            .album = dup_text(st, 11),
            .album_artist = dup_text(st, 12),
            .track_no = sqlite3_column_int(st, 13),
            .track_total = sqlite3_column_int(st, 14),
            .disc_no = sqlite3_column_int(st, 15),
            .disc_total = sqlite3_column_int(st, 16),
            .year = sqlite3_column_int(st, 17),
        };
        w->recording_mbid = dup_text(st, 18);
        w->release_mbid = dup_text(st, 19);
        w->cover_file = dup_text(st, 20);
        w->before_mtime = sqlite3_column_int64(st, 21);
        w->before_size = sqlite3_column_int64(st, 22);
        w->after_mtime = sqlite3_column_int64(st, 23);
        w->after_size = sqlite3_column_int64(st, 24);
        w->undo_mtime = sqlite3_column_int64(st, 25);
        w->undo_size = sqlite3_column_int64(st, 26);
        w->copy = dup_text(st, 27);
        w->backup = dup_text(st, 28);
        g_ptr_array_add(list, w);
    }
    const int rc = read_done(d, st, step);
    if (rc == DB_OK)
        *out = list;
    else
        g_ptr_array_unref(list);
    return rc;
}

int db_writes_count(db *d, db_write_state state, int64_t *count)
{
    if (d == NULL || count == NULL)
        return DB_ERR_INVAL;
    *count = 0;
    sqlite3_stmt *st = stmt_get(d, STMT_WRITE_COUNT);
    if (st == NULL)
        return DB_ERR_SQL;
    sqlite3_bind_int(st, 1, (int)state);
    const int step = sqlite3_step(st);
    if (step == SQLITE_ROW)
        *count = sqlite3_column_int64(st, 0);
    return read_done(d, st, step);
}

int db_write_begin(db *d, int64_t id, db_write_state state, const char *copy, const char *backup)
{
    const int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    sqlite3_stmt *st = stmt_get(d, STMT_WRITE_BEGIN);
    if (st == NULL)
        return DB_ERR_SQL;
    sqlite3_bind_int64(st, 1, id);
    sqlite3_bind_int(st, 2, (int)state);
    bind_text(st, 3, copy);
    bind_text(st, 4, backup);
    int64_t found = 0;
    const int result = write_one(d, st, &found);
    return result == DB_OK && found == 0 ? DB_ERR_NOT_FOUND : result;
}

int db_write_prepared(db *d, const db_write *w, int64_t mtime, int64_t size, unsigned fields)
{
    const int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    const bool undo = w->state == DB_WRITE_UNDO;
    sqlite3_stmt *st = stmt_get(d, undo ? STMT_WRITE_UNDO_PREPARED : STMT_WRITE_PREPARED);
    if (st == NULL)
        return DB_ERR_SQL;
    sqlite3_bind_int64(st, 1, w->id);
    sqlite3_bind_int64(st, 2, mtime);
    sqlite3_bind_int64(st, 3, size);
    if (!undo)
        sqlite3_bind_int(st, 4, (int)fields);
    return write_one(d, st, NULL);
}

/* place: 0 plik, 1 biblioteka, -1 bez zmiany. */
static int set_state(db *d, int64_t id, db_write_state state, int reason, int place, bool finished)
{
    sqlite3_stmt *st = stmt_get(d, STMT_WRITE_STATE);
    if (st == NULL)
        return DB_ERR_SQL;
    sqlite3_bind_int64(st, 1, id);
    sqlite3_bind_int(st, 2, (int)state);
    sqlite3_bind_int(st, 3, reason);
    if (place >= 0)
        sqlite3_bind_int(st, 4, place);
    if (finished)
        sqlite3_bind_int64(st, 5, now_seconds());
    return stmt_run(d, st, NULL);
}

/* Wiersz utworu do ponownego odczytu. */
static int mark_track(db *d, const char *uri, bool untagged, int origin, int64_t cover_id)
{
    sqlite3_stmt *st = stmt_get(d, STMT_WRITE_TRACK);
    if (st == NULL)
        return DB_ERR_SQL;
    bind_text(st, 1, uri);
    sqlite3_bind_int(st, 2, untagged ? 1 : 0);
    sqlite3_bind_int(st, 3, origin);
    bind_positive(st, 4, cover_id);
    return stmt_run(d, st, NULL);
}

int db_write_wait(db *d, int64_t id, db_write_state state, int reason)
{
    const int rc = writable(d);
    return rc == DB_OK ? set_state(d, id, state, reason, -1, false) : rc;
}

static int done(db *d, const db_write *w, int reason, bool library, int64_t cover_id)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    rc = set_state(d, w->id, DB_WRITE_DONE, reason, library ? 1 : 0, true);
    if (rc == DB_OK)
        rc = mark_track(d, w->uri, library, library ? 1 : 0, cover_id);
    if (rc == DB_OK)
        rc = db_proposal_remove(d, w->uri);
    return write_end(d, own, rc);
}

int db_write_done(db *d, const db_write *w)
{
    return done(d, w, 0, false, 0);
}

int db_write_done_library(db *d, const db_write *w, int reason, int64_t cover_id)
{
    return done(d, w, reason, true, cover_id);
}

int db_write_failed(db *d, const db_write *w, int reason)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    rc = set_state(d, w->id, DB_WRITE_FAILED, reason, -1, true);
    if (rc == DB_OK) {
        rc = db_proposal_decide(d, w->uri, DB_PROPOSAL_UNDECIDED, NULL);
        if (rc == DB_ERR_NOT_FOUND)
            rc = DB_OK;
    }
    return write_end(d, own, rc);
}

int db_write_undone(db *d, const db_write *w, int64_t mtime, int64_t size, int64_t cover_id)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    rc = set_state(d, w->id, DB_WRITE_UNDONE, 0, -1, true);
    if (rc == DB_OK)
        rc = mark_track(d, w->uri, true, 0, 0);
    if (rc == DB_OK) {
        const db_proposal p = {
            .uri = w->uri,
            .source = w->source,
            .confidence = w->confidence,
            .score = w->score,
            .tags = w->tags,
            .recording_mbid = w->recording_mbid,
            .release_mbid = w->release_mbid,
            .cover_id = cover_id,
            .cover_file = cover_id > 0 ? w->cover_file : NULL,
            .file_mtime = mtime,
            .file_size = size,
        };
        rc = db_proposal_put(d, &p);
        if (rc == DB_ERR_NOT_FOUND) /* utworu nie ma już w bibliotece */
            rc = DB_OK;
    }
    return write_end(d, own, rc);
}

int db_write_kept(db *d, const db_write *w, int reason)
{
    const int rc = writable(d);
    return rc == DB_OK ? set_state(d, w->id, DB_WRITE_KEPT, reason, -1, true) : rc;
}

int db_write_last(db *d, db_write_batch *out)
{
    if (d == NULL || out == NULL)
        return DB_ERR_INVAL;
    *out = (db_write_batch){0};
    sqlite3_stmt *st = stmt_get(d, STMT_WRITE_LAST);
    if (st == NULL)
        return DB_ERR_SQL;
    const int step = sqlite3_step(st);
    if (step == SQLITE_ROW)
        *out = (db_write_batch){.batch = sqlite3_column_int64(st, 0),
                                .files = sqlite3_column_int64(st, 1),
                                .at = sqlite3_column_int64(st, 2)};
    return read_done(d, st, step);
}

/* Uri czekających zleceń jednego kliknięcia. */
static int batch_waiting(db *d, int64_t batch, GPtrArray **out)
{
    *out = g_ptr_array_new_with_free_func(g_free);
    sqlite3_stmt *st = stmt_get(d, STMT_WRITE_BATCH_WAITING);
    if (st == NULL)
        return DB_ERR_SQL;
    sqlite3_bind_int64(st, 1, batch);
    int step;
    while ((step = sqlite3_step(st)) == SQLITE_ROW)
        g_ptr_array_add(*out, dup_text(st, 0));
    return read_done(d, st, step);
}

int db_write_undo(db *d, int64_t batch)
{
    int rc = writable(d);
    if (rc != DB_OK)
        return rc;
    sqlite3_stmt *undo = stmt_get(d, STMT_WRITE_UNDO);
    if (undo == NULL)
        return DB_ERR_SQL;
    GPtrArray *waiting = NULL;
    bool own = false;
    rc = write_begin(d, &own);
    if (rc != DB_OK)
        return rc;
    /* Czekające z tego kliknięcia: nic jeszcze nie zapisały, więc po prostu wypadają. */
    rc = batch_waiting(d, batch, &waiting);
    for (guint i = 0; rc == DB_OK && i < waiting->len; i++)
        rc = db_write_forget(d, g_ptr_array_index(waiting, i));
    if (rc == DB_OK) {
        sqlite3_bind_int64(undo, 1, batch);
        rc = stmt_run(d, undo, NULL);
    }
    if (waiting != NULL)
        g_ptr_array_unref(waiting);
    return write_end(d, own, rc);
}
