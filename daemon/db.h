/*
 * db — baza biblioteki (SQLite w trybie WAL). Schemat, zasady dostępu i znaczenie
 * kolumn opisuje docs/DATABASE.md; to kontrakt z GUI, które czyta bazę samo.
 *
 * Pisze wyłącznie apollond (DB_READ_WRITE). Każdy inny program otwiera bazę
 * w trybie DB_READ_ONLY: bez tworzenia pliku, bez migracji, z odmową, gdy
 * wersja schematu nie jest dokładnie DB_SCHEMA_VERSION.
 *
 * Jeden `db` to jedno połączenie SQLite. Wolno go używać z dowolnego wątku,
 * ale tylko z jednego naraz; każdy wątek, który potrzebuje bazy równolegle,
 * otwiera własne połączenie. Robi I/O i może czekać na blokadę pliku
 * (busy_timeout): NIGDY z wątku audio ani z callbacków kontrolera.
 */
#ifndef APOLLON_DB_H
#define APOLLON_DB_H

#include <stdbool.h>
#include <stdint.h>

#include <glib.h>

#include "replaygain.h"

enum {
    DB_OK = 0,
    DB_ERR_INVAL = -1,      /* błędny argument */
    DB_ERR_NOMEM = -2,      /* brak pamięci */
    DB_ERR_IO = -3,         /* nie da się otworzyć ani utworzyć pliku, błąd dysku */
    DB_ERR_VERSION = -4,    /* schemat nowszy niż znany albo (tylko odczyt) inny niż znany */
    DB_ERR_READONLY = -5,   /* zapis przez połączenie tylko do odczytu */
    DB_ERR_CONSTRAINT = -6, /* naruszenie ograniczenia (UNIQUE, klucz obcy) */
    DB_ERR_SQL = -7,        /* inny błąd SQLite, szczegóły w db_last_error() */
    DB_ERR_BUSY = -8,       /* baza zablokowana dłużej niż busy_timeout */
    DB_ERR_CONFLICT = -9,   /* folder równy dodanemu, w nim albo go zawierający */
    DB_ERR_NOT_FOUND = -10, /* nie ma takiej playlisty albo pozycji na niej */
};

/* Wersja schematu, którą zna ten program (najwyższa migracja). */
#define DB_SCHEMA_VERSION 14

/* Ile milisekund połączenie czeka na blokadę, zanim zwróci DB_ERR_BUSY. */
#define DB_BUSY_TIMEOUT_MS 5000

typedef enum {
    DB_READ_WRITE, /* tworzy plik i katalogi, ustawia WAL, wykonuje migracje */
    DB_READ_ONLY,  /* plik musi istnieć i mieć schemat w wersji DB_SCHEMA_VERSION */
} db_mode;

typedef struct db db;

/*
 * Utwór do zapisania przez db_track_put(). Brak wartości: NULL dla napisów,
 * 0 dla liczb całkowitych i identyfikatorów, NAN dla ReplayGain — w bazie
 * każdy taki brak to NULL.
 */
typedef struct {
    const char *uri;  /* wymagane, np. "local:C:/Muzyka/a.flac"; klucz utworu */
    const char *path; /* wymagane: ścieżka absolutna w UTF-8, z ukośnikami / */
    int64_t folder_id;
    int64_t mtime_us; /* czas modyfikacji pliku, mikrosekundy Unix */
    int64_t size;     /* bajty */

    const char *title;
    const char *artist;
    const char *album_artist;
    const char *album;
    const char *musicbrainz_album_id; /* gdy jest, wyznacza album (docs/DATABASE.md) */
    const char *genre;
    int track_no, track_total;
    int disc_no, disc_total;
    int year;

    int64_t duration_ms;
    const char *codec; /* "flac", "mp3", ... */
    int sample_rate;
    int bits_per_sample;
    int channels;
    int bitrate_kbps;

    double rg_track_gain, rg_track_peak; /* dB, współczynnik; NAN = brak */
    double rg_album_gain, rg_album_peak;
    int tags_version; /* wersja reguł odczytu tagów (TAGS_VERSION) */
    bool untagged;    /* ani tytułu, ani wykonawcy w pliku (tags.h) */
    unsigned guessed; /* TAGS_GUESSED_*: pola zgadnięte ze ścieżki ustępują rozpoznanym */

    int64_t cover_id; /* z db_cover_put() */
} db_track;

/*
 * Otwiera bazę. DB_READ_WRITE: tworzy katalog i plik, ustawia WAL,
 * foreign_keys i busy_timeout, po czym doprowadza schemat do
 * DB_SCHEMA_VERSION (każda migracja w osobnej transakcji). Ścieżka w UTF-8.
 */
int db_open(const char *path, db_mode mode, db **out);

/*
 * Połączenie do zapisu bez migracji: schemat musi mieć dokładnie
 * DB_SCHEMA_VERSION, inaczej DB_ERR_VERSION (baza nietknięta). Dla skanera
 * i historii — migruje wyłącznie biblioteka (library_new, pierwsza w demonie),
 * więc drugi pisarz nigdy nie pracuje po cichu na starym schemacie.
 */
int db_open_current(const char *path, db **out);

/* Zamyka połączenie. NULL wolno. */
void db_close(db *d);

/*
 * Domyślna ścieżka bazy: zmienna środowiska APOLLON_DB (testy), a bez niej
 * na Windowsie %LOCALAPPDATA%\apollon\library.db, gdzie indziej
 * $XDG_STATE_HOME/apollon/library.db. g_free().
 */
char *db_default_path(void);

/* Wersja schematu zapisana w pliku (0 = pusta baza). */
int db_schema_version(db *d, int *out);

/* Opis kodu błędu po polsku. */
const char *db_error_text(int rc);

/* Komunikat SQLite o ostatnim błędzie tego połączenia (ważny do następnego wywołania). */
const char *db_last_error(db *d);

/*
 * Transakcja obejmująca wiele zapisów (np. paczkę ze skanera). db_begin to
 * BEGIN IMMEDIATE; pojedyncze zapisy poza nią też biorą blokadę pisarza od
 * razu, więc kilka połączeń RW w jednym procesie czeka na siebie (do
 * DB_BUSY_TIMEOUT_MS) zamiast dostawać DB_ERR_BUSY. Paczki mają być krótkie.
 */
int db_begin(db *d);
int db_commit(db *d);
int db_rollback(db *d);

/*
 * Postać ścieżki folderu, w jakiej trafia do bazy: absolutna, bez "." i "..",
 * z ukośnikami /, bez końcowego / (poza korzeniem "C:/" albo "/"), litera
 * dysku wielka. NULL, gdy ścieżka nie jest absolutna albo nie jest UTF-8. g_free().
 */
char *db_folder_normalize(const char *path);

/*
 * Dodaje folder z muzyką (ścieżka absolutna, normalizowana db_folder_normalize).
 * Foldery nie mogą się pokrywać: równy już dodanemu, leżący w nim albo go
 * zawierający to DB_ERR_CONFLICT, a *id dostaje id tamtego folderu. Na
 * Windowsie porównanie nie rozróżnia wielkości liter. Ścieżka względna: DB_ERR_INVAL.
 */
int db_folder_add(db *d, const char *path, int64_t *id);

/* Usuwa folder razem z jego utworami; osierocone albumy, wykonawcy i okładki znikają. */
int db_folder_remove(db *d, int64_t id);

typedef struct {
    int64_t id;
    char *path;         /* postać znormalizowana */
    int64_t scanned_at; /* koniec ostatniego pełnego skanu (s od epoki); 0 = nigdy */
    int64_t tracks;     /* liczba utworów w folderze */
} db_folder;

/* Wszystkie foldery, po ścieżce. Zwolnić przez db_folder_list_free(). */
int db_folder_list(db *d, db_folder **out, size_t *count);
void db_folder_list_free(db_folder *folders, size_t count);

/*
 * Id folderu o tej ścieżce (normalizacja i porównanie wielkości liter jak
 * w db_folder_add); *id = 0, gdy takiego nie ma. Ścieżka względna: DB_ERR_INVAL.
 */
int db_folder_find(db *d, const char *path, int64_t *id);

/* Zapisuje koniec pełnego skanu folderu (s od epoki). */
int db_folder_set_scanned(db *d, int64_t id, int64_t at);

/* Wołana dla każdego utworu folderu; napisy ważne tylko na czas wywołania. */
typedef void (*db_folder_track_fn)(void *user, const char *uri, const char *path, int64_t mtime_us,
                                   int64_t size, int tags_version);

/* Przechodzi utwory folderu (kolejność dowolna). */
int db_folder_tracks(db *d, int64_t folder_id, db_folder_track_fn fn, void *user);

/*
 * Okładka o danym skrócie treści (np. SHA-1 obrazka, szesnastkowo);
 * istniejący skrót zwraca swoje id. mime może być NULL, wymiary 0 = nieznane.
 */
int db_cover_put(db *d, const char *hash, const char *mime, int width, int height, int64_t *id);

/* Przechodzi skróty wszystkich okładek (sprzątanie miniatur); napis ważny na czas wywołania. */
int db_cover_hashes(db *d, void (*fn)(void *user, const char *hash), void *user);

/*
 * Dodaje utwór albo aktualizuje istniejący o tym samym uri (added_at zostaje).
 * Plik nadal bez tagów, którego tagi apollon zapisał tylko w bibliotece (tag_writes),
 * dostaje je z powrotem: w wierszu są wtedy one, a tags_origin = 1.
 * Sam znajduje lub tworzy wykonawcę i album (tożsamość albumu: docs/DATABASE.md).
 * Całość jest atomowa, także wewnątrz db_begin(). `id` może być NULL.
 */
int db_track_put(db *d, const db_track *t, int64_t *id);

/*
 * Łączy w jeden album utwory bez wykonawcy albumu z jednego katalogu (album_group.h)
 * i rozdziela te, które już do siebie nie pasują. db_track_put patrzy na jeden utwór, więc
 * wołane po skanie. Zmienia tylko tracks.album_id. *moved (może być NULL): ile utworów
 * zmieniło album. Jedna transakcja.
 */
int db_albums_regroup(db *d, int64_t *moved);

/* Wersja reguły łączenia, z którą policzono całą bibliotekę (ustawienie albums_version). */
#define ALBUM_GROUP_VERSION 1
int db_albums_regroup_once(db *d);

/*
 * Poprawia w istniejącym utworze same wartości ReplayGain, znacznik „bez tagów”
 * i wersję odczytu tagów; reszty wiersza, okładek i indeksu wyszukiwania nie rusza.
 * Nieistniejące uri to nie błąd.
 */
int db_track_retag(db *d, const char *uri, const replaygain_tags *rg, bool untagged,
                   int tags_version);

/* Plik przeniesiony albo przemianowany: `from` i `to` to uri, to_path — nowa ścieżka. */
typedef struct {
    const char *from;
    const char *to;
    const char *to_path;
} db_move;

/*
 * Zmienia adresy utworów w całej bazie naraz: tracks (id i added_at zostają, więc
 * i liczba odsłuchań), likes, playlist_items, zapamiętana kolejka i plays. Gdy
 * utwór `to` już jest w bibliotece, przejmuje to, co wskazywało na `from`,
 * a wiersz `from` znika. Żadne `to` nie może być zarazem czyimś `from`.
 */
int db_tracks_move(db *d, const db_move *moves, size_t count);

/* Wołana dla każdego utworu dodanego od `since`; napisy ważne na czas wywołania. */
typedef void (*db_recent_track_fn)(void *user, const char *uri, const char *path, int64_t size);

/* Przechodzi utwory dodane do biblioteki od chwili `since` (s od epoki). */
int db_recent_tracks(db *d, int64_t since, db_recent_track_fn fn, void *user);

/* Usuwa utwór; nieistniejące uri to nie błąd. */
int db_track_remove(db *d, const char *uri);

/* Utwór biblioteki znaleziony po uri; id = 0, gdy go nie ma. Napisy g_free (db_track_info_clear).
 */
typedef struct {
    int64_t id;
    char *title;
    char *artist;
    char *album;
    char *album_artist;
    int64_t duration_ms; /* -1 = nieznany (NULL w bazie) */
    char *cover_hash;    /* okładka utworu, a bez niej albumu (covers.hash); NULL = brak */
} db_track_info;

/*
 * ReplayGain i album utworu po uri. Brak utworu to DB_OK z *found == false
 * (w *out same NAN i album_id 0).
 */
int db_track_replaygain(db *d, const char *uri, replaygain_track *out, bool *found);

/* Limit czekania na blokadę bazy dla tego połączenia (domyślnie DB_BUSY_TIMEOUT_MS). */
void db_set_busy_timeout(db *d, int ms);

/* Szuka utworu po uri. Brak utworu to DB_OK z out->id == 0. */
int db_track_by_uri(db *d, const char *uri, db_track_info *out);
void db_track_info_clear(db_track_info *info);

/*
 * Jedno odtworzenie do historii (tabela plays, docs/DATABASE.md). track_id 0
 * i duration_ms < 0 to NULL; puste napisy też. source zawsze 'apollon'.
 */
typedef struct {
    const char *uri; /* wymagane */
    int64_t track_id;
    int64_t started_at; /* s Unix UTC */
    int32_t utc_offset_s;
    int64_t listened_ms;
    int64_t duration_ms;
    bool completed, skipped, counted;
    const char *title, *artist, *album, *album_artist;
} db_play;

/* Dopisuje wiersz do plays. `id` może być NULL. */
int db_play_add(db *d, const db_play *p, int64_t *id);

/* Przechodzi uri wszystkich utworów biblioteki; napis ważny na czas wywołania. */
int db_track_uris(db *d, void (*fn)(void *user, const char *uri), void *user);

/*
 * Playlisty (docs/DATABASE.md, playlists i playlist_items). Każda funkcja to
 * jedna transakcja (BEGIN IMMEDIATE, wewnątrz db_begin() SAVEPOINT); przy
 * błędzie nic się nie zmienia. Nazwa traci białe znaki z brzegów (Unicode);
 * pusta po tym → DB_ERR_INVAL. Opis NULL albo "" = brak (NULL w bazie).
 * Nieznana playlista albo pozycja spoza niej → DB_ERR_NOT_FOUND. Zmiana
 * zawartości, nazwy, opisu i okładki ustawia playlists.updated_at.
 */
int db_playlist_create(db *d, const char *name, const char *description, int64_t *id);
int db_playlist_rename(db *d, int64_t id, const char *name);
int db_playlist_set_description(db *d, int64_t id, const char *description);
/*
 * Własna okładka (skrót i dane jak w db_cover_put, miniatury już zapisane);
 * hash NULL = bez własnej (wraca mozaika). Jedna transakcja.
 */
int db_playlist_set_cover(db *d, int64_t id, const char *hash, const char *mime, int width,
                          int height);
/* Usuwa playlistę razem z jej pozycjami (ON DELETE CASCADE). */
int db_playlist_delete(db *d, int64_t id);

/*
 * Wstawia `count` uri (> 0) przed pozycją `position` (0 … liczba pozycji);
 * position < 0 = na koniec. Pozycja za końcem → DB_ERR_INVAL. Uri zapisywane
 * dosłownie — postać kanoniczną daje wołający (library_canonical_uris).
 */
int db_playlist_add(db *d, int64_t id, char *const *uris, size_t count, int64_t position);

/* Usuwa pozycje (id z playlist_items); reszta przenumerowana bez dziur.
 * Powtórzone id → DB_ERR_INVAL. */
int db_playlist_remove(db *d, int64_t id, const int64_t *item_ids, size_t count);

/*
 * Przenosi blok pozycji tak, że pierwsza z nich stoi potem na `position`
 * (0 … n - count); przenoszone zachowują kolejność z playlisty, nie z
 * `item_ids`. Przenumerowany jest tylko zmieniony zakres. *changed (może być
 * NULL) = czy kolejność się zmieniła; bez zmiany nie ma też zapisu.
 */
int db_playlist_move(db *d, int64_t id, const int64_t *item_ids, size_t count, int64_t position,
                     bool *changed);

/*
 * Polubione (docs/DATABASE.md, likes): `count` uri (> 0, postać kanoniczna od
 * wołającego) w jednej transakcji. Uri już polubiony zostaje ze swoją datą,
 * niepolubiony przy usuwaniu jest pomijany; *changed (może być NULL) = ile
 * wierszy naprawdę przybyło albo ubyło.
 */
int db_like_add(db *d, char *const *uris, size_t count, int64_t *changed);
int db_like_remove(db *d, char *const *uris, size_t count, int64_t *changed);

/* ---- propozycje tagów (docs/DATABASE.md, tag_proposals) -------------------- */

/* Pola, które można zaproponować. NULL i 0 = brak. */
typedef struct {
    const char *artist, *title, *album, *album_artist;
    int track_no, track_total, disc_no, disc_total;
    int year;
} db_proposal_tags;

typedef enum {
    DB_PROPOSAL_SOURCE_NONE, /* nie rozpoznano */
    DB_PROPOSAL_SOURCE_ACOUSTID,
    DB_PROPOSAL_SOURCE_FILENAME,
} db_proposal_source;

typedef enum {
    DB_PROPOSAL_UNDECIDED,
    DB_PROPOSAL_ACCEPTED,
    DB_PROPOSAL_REJECTED,
} db_proposal_decision;

typedef struct {
    const char *uri;
    db_proposal_source source;
    int confidence; /* 0 nie rozpoznano, 1 niska, 2 średnia, 3 wysoka */
    double score;   /* wynik AcoustID 0–1; NAN = brak */
    db_proposal_tags tags;
    const char *recording_mbid, *release_mbid;
    int64_t cover_id;              /* z db_cover_put(); 0 = brak */
    const char *cover_file;        /* nazwa oryginału w katalogu taggera */
    int64_t file_mtime, file_size; /* platform_file_stat() z chwili rozpoznania */
} db_proposal;

/*
 * Zapisuje wynik rozpoznania w miejsce poprzedniego (także z decyzją). Tylko dla
 * utworu biblioteki oznaczonego „bez tagów”, inaczej DB_ERR_NOT_FOUND.
 */
int db_proposal_put(db *d, const db_proposal *p);

/*
 * Decyzja, a przy `tags` != NULL także pola po poprawkach (edited = 1). Brak propozycji,
 * a przy zgodzie także brak wykonawcy albo tytułu: DB_ERR_NOT_FOUND i nic się nie zmienia.
 */
int db_proposal_decide(db *d, const char *uri, db_proposal_decision decision,
                       const db_proposal_tags *tags);

/* Stan pliku zapisany w propozycji (sprawdzenie przed decyzją). */
int db_proposal_file(db *d, const char *uri, int64_t *mtime, int64_t *size);
int db_proposal_remove(db *d, const char *uri);

/* Utwory „bez tagów”, których nikt jeszcze nie próbował rozpoznać. */
int db_untagged_count(db *d, int64_t *count);
/* Wołana dla utworów „bez tagów”; `root` to folder biblioteki. */
typedef void (*db_untagged_fn)(void *user, const char *uri, const char *path, const char *root);
/* `uri` != NULL: tylko ten utwór, także już rozpoznawany. NULL: wszystkie nieruszane. */
int db_untagged_tracks(db *d, const char *uri, db_untagged_fn fn, void *user);
/* Nazwy oryginałów okładek, których używa jakaś propozycja. */
int db_proposal_cover_files(db *d, void (*fn)(void *user, const char *file), void *user);

/* ---- zapisy tagów (docs/DATABASE.md, tag_writes) --------------------------- */

typedef enum {
    DB_WRITE_WAITING, /* przyjęte, czeka na zapis (albo aż plik będzie wolny) */
    DB_WRITE_WRITING, /* w trakcie: po przerwaniu trzeba sprawdzić plik */
    DB_WRITE_DONE,
    DB_WRITE_FAILED, /* pominięte; propozycja zostaje bez decyzji */
    DB_WRITE_UNDO,   /* zapisane, czeka na cofnięcie */
    DB_WRITE_UNDOING,
    DB_WRITE_UNDONE,
    DB_WRITE_KEPT, /* cofnięcie odmówione: plik zmienił się po zapisie */
} db_write_state;

typedef struct {
    int64_t id;
    char *uri;
    db_write_state state;
    bool in_library;       /* tagi są tylko w bibliotece, plik nietknięty */
    int reason;            /* protocol_write_reason ostatniej próby; 0 = brak */
    unsigned fields;       /* TAGWRITE_ARTIST …: co doszło do pliku */
    db_proposal_tags tags; /* napisy należą do wiersza */
    db_proposal_source source;
    int confidence;
    double score;
    char *recording_mbid, *release_mbid, *cover_file;
    int64_t before_mtime, before_size; /* plik przed zapisem */
    int64_t after_mtime, after_size;   /* po zapisie; 0 = jeszcze nie wiadomo */
    int64_t undo_mtime, undo_size;     /* po cofnięciu */
    char *copy, *backup;               /* nazwy plików trwającej pracy */
} db_write;

/* Zapis natychmiast na dysk (synchronous=FULL): dziennik musi wyprzedzać zmianę pliku. */
int db_set_durable(db *d);

/*
 * Zleca zapis przyjętej propozycji (decision = 1) z tymi wartościami, które ma teraz;
 * wcześniejsze niewykonane zlecenie tego pliku znika. DB_ERR_NOT_FOUND: nie ma czego.
 */
int db_write_request(db *d, const char *uri, int64_t batch);

/* Usuwa niewykonane zlecenie pliku (uri NULL = wszystkie) i cofa decyzję o propozycji. */
int db_write_forget(db *d, const char *uri);

/* Wiersze w stanie `state`, w kolejności zleceń. Zwolnić przez db_writes_free(). */
int db_writes_load(db *d, db_write_state state, GPtrArray **out);
int db_writes_count(db *d, db_write_state state, int64_t *count);

/*
 * Początek pracy nad plikiem: WAITING → WRITING albo UNDO → UNDOING i nazwy kopii.
 * DB_ERR_NOT_FOUND: zlecenie tymczasem wycofano.
 */
int db_write_begin(db *d, int64_t id, db_write_state state, const char *copy, const char *backup);
/* Tuż przed podmianą: stan, jaki plik będzie miał, i dopisane pola (cofanie ich nie zmienia). */
int db_write_prepared(db *d, const db_write *w, int64_t mtime, int64_t size, unsigned fields);
/* Z powrotem do czekania (WAITING albo UNDO). */
int db_write_wait(db *d, int64_t id, db_write_state state, int reason);

/*
 * Tagi są w pliku: propozycja znika, a wiersz utworu czeka na odczyt skanerem
 * (tracks.mtime_us = −1).
 */
int db_write_done(db *d, const db_write *w);
/* Tagi tylko w bibliotece; cover_id 0 = bez okładki, istniejąca zostaje. */
int db_write_done_library(db *d, const db_write *w, int reason, int64_t cover_id);
int db_write_failed(db *d, const db_write *w, int reason);
/* Cofnięte: propozycja wraca bez decyzji, ze stanem pliku mtime/size. */
int db_write_undone(db *d, const db_write *w, int64_t mtime, int64_t size, int64_t cover_id);
int db_write_kept(db *d, const db_write *w, int reason);

/* Ostatnie zlecenie (jedno „Zastosuj”), które da się cofnąć; files 0 = nie ma czego. */
typedef struct {
    int64_t batch, files, at; /* at: s od epoki */
} db_write_batch;
int db_write_last(db *d, db_write_batch *out);
/* Jego zapisane pliki przechodzą do stanu UNDO, a czekające wypadają. */
int db_write_undo(db *d, int64_t batch);

void db_writes_free(GPtrArray *writes);

/*
 * Klucz tożsamości napisu: NFKC, casefold, bez białych znaków na brzegach,
 * ciągi białych znaków jako jedna spacja. NULL dla NULL. g_free().
 */
char *db_key(const char *text);

/* ---- zapamiętana kolejka odtwarzania (wyłącznie demon) --------------------- */

typedef struct {
    char **uris;   /* `count` napisów (db_queue_clear zwalnia) */
    uint8_t *next; /* znaczniki „odtwórz następne”, `count` bajtów */
    /* Tryb losowy: numery w pierwotnej kolejności; NULL poza nim (i gdy w bazie ich brak). */
    uint32_t *original;
    size_t count;
    int64_t queue_index; /* -1 = brak bieżącego */
    int64_t position_ms;
    bool shuffle;
    int repeat; /* protocol_repeat: 0 wyłączone, 1 wszystko, 2 jeden utwór */
} db_queue;

/* Ile zapisać; każdy następny zawiera poprzednie. */
typedef enum {
    DB_QUEUE_MODES, /* same tryby: bieżąca pozycja i zawartość w bazie zostają */
    DB_QUEUE_STATE, /* także bieżąca pozycja i miejsce w utworze */
    DB_QUEUE_ITEMS, /* także zawartość */
} db_queue_part;

/* Zapisuje kolejkę w jednej transakcji. */
int db_queue_save(db *d, db_queue_part part, const db_queue *q);

/*
 * Wczytuje zapamiętaną kolejkę. Bez zapisu: pusta, queue_index -1. Indeks
 * spoza zawartości daje -1. *out zwolnić przez db_queue_clear().
 */
int db_queue_load(db *d, db_queue *out);
void db_queue_clear(db_queue *q);

/* ---- ustawienia demona (wyłącznie demon) ----------------------------------- */

/* Zapisuje wartość ustawienia; istniejącą zastępuje. */
int db_setting_set(db *d, const char *key, const char *value);

/*
 * Wersja reguł odczytu tagów (TAGS_VERSION), z którą biblioteka przeszła już
 * pełny skan; 0 = jeszcze żadna. Wiersz tags_version w tabeli settings.
 */
int db_set_tags_scanned(db *d, int version);
int db_get_tags_scanned(db *d, int *version);

/* Wartość ustawienia (g_free) albo *out = NULL, gdy nie zapisano żadnej. */
int db_setting_get(db *d, const char *key, char **out);

#endif
