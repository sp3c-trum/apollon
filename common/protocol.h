/*
 * protocol — kodek protokołu IPC między apollond a klientami.
 *
 * Opis formatu: docs/PROTOCOL.md. Ten moduł zamienia linie JSON na struktury
 * i z powrotem oraz składa linie ze strumienia bajtów. Nie zna transportu
 * (named pipe, gniazdo) ani stanu połączenia — kolejność "najpierw hello",
 * role i subskrypcje egzekwuje serwer.
 *
 * Wszystkie napisy są w UTF-8. Żadna funkcja nie ufa wejściu: uszkodzona linia
 * daje kod błędu, nigdy awarię. Moduł nie ma stanu globalnego; różne wątki mogą
 * go używać jednocześnie, byle nie na tym samym obiekcie.
 */
#ifndef APOLLON_PROTOCOL_H
#define APOLLON_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PROTOCOL_VERSION 1

/* Największa długość linii w bajtach, razem z kończącym '\n' (1 MiB). */
#define PROTOCOL_MAX_LINE ((size_t)1048576)

/* Największe id polecenia: 2^53 - 1 (liczba całkowita dokładna w każdym JSON-ie). */
#define PROTOCOL_MAX_ID INT64_C(9007199254740991)

#define PROTOCOL_VOLUME_MAX 100

enum {
    PROTOCOL_OK = 0,
    PROTOCOL_ERR_INVAL = -1,    /* błędny argument funkcji albo niepoprawna struktura */
    PROTOCOL_ERR_NOMEM = -2,    /* brak pamięci */
    PROTOCOL_ERR_TOO_LONG = -3, /* linia dłuższa niż PROTOCOL_MAX_LINE */
    PROTOCOL_ERR_PARSE = -4,    /* to nie jest poprawny JSON w UTF-8 */
    PROTOCOL_ERR_MESSAGE = -5,  /* JSON poprawny, ale to nie wiadomość protokołu */
    PROTOCOL_ERR_UNKNOWN = -6,  /* nieznane polecenie albo zdarzenie */
    PROTOCOL_ERR_ARGS = -7,     /* brakujący albo błędny argument polecenia */
};

typedef enum {
    PROTOCOL_MSG_COMMAND,
    PROTOCOL_MSG_RESPONSE,
    PROTOCOL_MSG_EVENT,
} protocol_msg_kind;

typedef enum {
    PROTOCOL_CMD_HELLO,
    PROTOCOL_CMD_PLAY,
    PROTOCOL_CMD_PAUSE,
    PROTOCOL_CMD_RESUME,
    PROTOCOL_CMD_STOP,
    PROTOCOL_CMD_NEXT,
    PROTOCOL_CMD_PREV,
    PROTOCOL_CMD_SEEK,
    PROTOCOL_CMD_SET_VOLUME,
    PROTOCOL_CMD_QUEUE_ADD,
    PROTOCOL_CMD_QUEUE_CLEAR,
    PROTOCOL_CMD_STATUS,
    PROTOCOL_CMD_QUIT,
    PROTOCOL_CMD_LIBRARY_ADD_FOLDER,
    PROTOCOL_CMD_LIBRARY_REMOVE_FOLDER,
    PROTOCOL_CMD_LIBRARY_FOLDERS,
    PROTOCOL_CMD_LIBRARY_SCAN,
    PROTOCOL_CMD_QUEUE_REPLACE,
    PROTOCOL_CMD_LIBRARY_SCAN_CANCEL,
    PROTOCOL_CMD_QUEUE_LIST,
    PROTOCOL_CMD_PLAYLIST_CREATE,
    PROTOCOL_CMD_PLAYLIST_RENAME,
    PROTOCOL_CMD_PLAYLIST_SET_DESCRIPTION,
    PROTOCOL_CMD_PLAYLIST_DELETE,
    PROTOCOL_CMD_PLAYLIST_ADD,
    PROTOCOL_CMD_PLAYLIST_REMOVE,
    PROTOCOL_CMD_PLAYLIST_MOVE,
    PROTOCOL_CMD_PLAYLIST_SET_COVER,
    PROTOCOL_CMD_QUEUE_INSERT,
    PROTOCOL_CMD_QUEUE_PLAY_NEXT,
    PROTOCOL_CMD_QUEUE_REMOVE,
    PROTOCOL_CMD_QUEUE_MOVE,
    PROTOCOL_CMD_SETTINGS_GET,
    PROTOCOL_CMD_SETTINGS_SET,
    PROTOCOL_CMD_AUDIO_DEVICES,
    PROTOCOL_CMD_LYRICS_GET,
    PROTOCOL_CMD_LYRICS_SAVE,
    PROTOCOL_CMD_SET_SHUFFLE,
    PROTOCOL_CMD_SET_REPEAT,
    PROTOCOL_CMD_LIKE_ADD,
    PROTOCOL_CMD_LIKE_REMOVE,
    PROTOCOL_CMD_SLEEP_SET,
    PROTOCOL_CMD_SLEEP_CANCEL,
    PROTOCOL_CMD_TAGGER_IDENTIFY,
    PROTOCOL_CMD_TAGGER_CANCEL,
    PROTOCOL_CMD_TAGGER_STATUS,
    PROTOCOL_CMD_TAGGER_DECIDE,
    PROTOCOL_CMD_TAGGER_UNDO,
    PROTOCOL_CMD_TAGGER_SET_USER_KEY,
    PROTOCOL_CMD_CLIENT_HANDOVER,
    PROTOCOL_CMD_COUNT,
} protocol_cmd;

typedef enum {
    PROTOCOL_EVENT_STATE_CHANGED,
    PROTOCOL_EVENT_TRACK_CHANGED,
    PROTOCOL_EVENT_POSITION,
    PROTOCOL_EVENT_VOLUME_CHANGED,
    PROTOCOL_EVENT_LIBRARY_SCAN_PROGRESS,
    PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED,
    PROTOCOL_EVENT_QUEUE_CHANGED,
    PROTOCOL_EVENT_PLAYLISTS_CHANGED,
    PROTOCOL_EVENT_SETTINGS_CHANGED,
    PROTOCOL_EVENT_REPLAYGAIN_CHANGED,
    PROTOCOL_EVENT_LYRICS_CHANGED,
    PROTOCOL_EVENT_MODES_CHANGED,
    PROTOCOL_EVENT_LIKES_CHANGED,
    PROTOCOL_EVENT_SLEEP_CHANGED,
    PROTOCOL_EVENT_UNTAGGED_FOUND,
    PROTOCOL_EVENT_TAGGER_PROGRESS,
    PROTOCOL_EVENT_TAGGER_FINISHED,
    PROTOCOL_EVENT_PROPOSALS_CHANGED,
    PROTOCOL_EVENT_TAGGER_WRITE_PROGRESS,
    PROTOCOL_EVENT_TAGGER_WRITE_FINISHED,
    PROTOCOL_EVENT_COUNT,
} protocol_event_type;

/* Tryb powtarzania. */
typedef enum {
    PROTOCOL_REPEAT_OFF,
    PROTOCOL_REPEAT_ALL,
    PROTOCOL_REPEAT_ONE,
    PROTOCOL_REPEAT_COUNT,
} protocol_repeat;

/* Wyłącznik czasowy: kiedy demon sam wstrzyma odtwarzanie. */
typedef enum {
    PROTOCOL_SLEEP_NONE, /* wyłączony (w JSON-ie null) */
    PROTOCOL_SLEEP_MINUTES,
    PROTOCOL_SLEEP_END_OF_TRACK,
    PROTOCOL_SLEEP_END_OF_ALBUM,
    PROTOCOL_SLEEP_END_OF_QUEUE,
    PROTOCOL_SLEEP_COUNT,
} protocol_sleep_mode;

#define PROTOCOL_SLEEP_MINUTES_MIN 5
#define PROTOCOL_SLEEP_MINUTES_MAX 180

/* minutes i remaining_ms tylko przy PROTOCOL_SLEEP_MINUTES, inaczej 0. */
typedef struct {
    protocol_sleep_mode mode;
    int minutes;          /* na ile ustawiono */
    int64_t remaining_ms; /* ile zostało (nie w poleceniu sleep_set) */
} protocol_sleep;

/* Rola decyduje tylko o tym, czy klient trzyma demona przy życiu. */
typedef enum {
    PROTOCOL_ROLE_PERSISTENT,
    PROTOCOL_ROLE_TRANSIENT,
    PROTOCOL_ROLE_COUNT,
} protocol_role;

typedef enum {
    PROTOCOL_STATE_STOPPED,
    PROTOCOL_STATE_PLAYING,
    PROTOCOL_STATE_PAUSED,
    PROTOCOL_STATE_COUNT,
} protocol_state;

/* Kody błędów wysyłane w odpowiedzi (pole error.code). */
typedef enum {
    PROTOCOL_ERROR_PARSE,
    PROTOCOL_ERROR_TOO_LONG,
    PROTOCOL_ERROR_BAD_MESSAGE,
    PROTOCOL_ERROR_UNKNOWN_COMMAND,
    PROTOCOL_ERROR_BAD_ARGS,
    PROTOCOL_ERROR_UNSUPPORTED_VERSION,
    PROTOCOL_ERROR_HELLO_REQUIRED,
    PROTOCOL_ERROR_BAD_STATE,
    PROTOCOL_ERROR_NOT_FOUND,
    PROTOCOL_ERROR_INTERNAL,
    PROTOCOL_ERROR_CONFLICT,
    PROTOCOL_ERROR_COUNT,
} protocol_error_code;

/* Który zestaw pól wyniku jest wypełniony w odpowiedzi z ok == true. */
typedef enum {
    PROTOCOL_RESULT_NONE,
    PROTOCOL_RESULT_HELLO,
    PROTOCOL_RESULT_STATUS,
    PROTOCOL_RESULT_QUEUE_ADD,
    PROTOCOL_RESULT_FOLDER,
    PROTOCOL_RESULT_FOLDERS,
    PROTOCOL_RESULT_SCAN,
    PROTOCOL_RESULT_QUEUE_LIST,
    PROTOCOL_RESULT_PLAYLIST,
    PROTOCOL_RESULT_SETTINGS,
    PROTOCOL_RESULT_AUDIO_DEVICES,
    PROTOCOL_RESULT_LYRICS,
    PROTOCOL_RESULT_TAGGER_IDENTIFY,
    PROTOCOL_RESULT_TAGGER_STATUS,
    PROTOCOL_RESULT_TAGGER_DECIDE,
} protocol_result_kind;

/* queue_list: domyślna i największa liczba elementów na stronę. */
#define PROTOCOL_QUEUE_LIST_DEFAULT 100
#define PROTOCOL_QUEUE_LIST_MAX 500

/*
 * Ile bajtów JSON-a może zająć strona queue_list. Demon kończy stronę
 * wcześniej, gdy następny element by ten budżet przekroczył; zapas do
 * PROTOCOL_MAX_LINE zostaje na resztę odpowiedzi.
 */
#define PROTOCOL_QUEUE_PAGE_BYTES ((size_t)768 * 1024)

/* lyrics_get: ile bajtów JSON-a mogą zająć linie tekstu; dalsze demon odcina. */
#define PROTOCOL_LYRICS_BYTES ((size_t)768 * 1024)

/* Z którego tagu ReplayGain wzięto wzmocnienie. */
typedef enum {
    PROTOCOL_REPLAYGAIN_USED_NONE, /* null: wyłączone albo utwór bez tagów */
    PROTOCOL_REPLAYGAIN_USED_TRACK,
    PROTOCOL_REPLAYGAIN_USED_ALBUM,
    PROTOCOL_REPLAYGAIN_USED_COUNT,
} protocol_replaygain_used;

/* Wzmocnienie zastosowane do utworu (pola replaygain_db i replaygain_mode). */
typedef struct {
    bool applied; /* false: replaygain_db = null (wyłączone albo utwór jeszcze nieotwarty) */
    double db;
    protocol_replaygain_used mode;
} protocol_replaygain;

typedef struct {
    const char *uri;
    int64_t duration_ms; /* -1 = nieznany */
    int sample_rate;
    int channels;
    int bits_per_sample; /* 0 dla kodeków stratnych */
    const char *codec;
    protocol_replaygain replaygain;
} protocol_track;

/* Folder biblioteki (wynik library_add_folder i library_folders). */
typedef struct {
    int64_t id;
    const char *path;   /* postać znormalizowana, z ukośnikami / */
    int64_t scanned_at; /* koniec ostatniego pełnego skanu, s od epoki; 0 = nigdy (null) */
    int64_t tracks;
} protocol_folder;

/* Element kolejki (wynik queue_list). Tagi NULL = null: plik spoza biblioteki. */
typedef struct {
    const char *uri;
    const char *title;
    const char *artist;
    const char *album;
    int64_t duration_ms; /* -1 = nieznany */
    bool next;           /* dodany przez queue_play_next i jeszcze nie minięty */
} protocol_queue_item;

/* Ustawienia demona (settings_get, settings_set, settings_changed). */
typedef enum {
    PROTOCOL_SETTING_PREV_RESTART_MS,
    PROTOCOL_SETTING_RESTORE_QUEUE,
    PROTOCOL_SETTING_OUTPUT_DEVICE,
    PROTOCOL_SETTING_REPLAYGAIN,
    PROTOCOL_SETTING_REPLAYGAIN_PREAMP_DB,
    PROTOCOL_SETTING_REPLAYGAIN_UNTAGGED_DB,
    PROTOCOL_SETTING_LYRICS_ONLINE,
    PROTOCOL_SETTING_LYRICS_SAVE_LRC,
    PROTOCOL_SETTING_LIBRARY_WATCH,
    PROTOCOL_SETTING_LIBRARY_SCAN_INTERVAL_MIN,
    PROTOCOL_SETTING_TAGGER_WRITE_FILES,
    PROTOCOL_SETTING_COUNT,
} protocol_setting;

/* Tryb ReplayGain (ustawienie replaygain). */
typedef enum {
    PROTOCOL_REPLAYGAIN_OFF,
    PROTOCOL_REPLAYGAIN_TRACK,
    PROTOCOL_REPLAYGAIN_ALBUM,
    PROTOCOL_REPLAYGAIN_AUTO, /* album, gdy sąsiad w kolejce jest z tego samego albumu */
    PROTOCOL_REPLAYGAIN_COUNT,
} protocol_replaygain_mode;

/* Skąd biblioteka wie o zmianach w folderach (ustawienie library_watch). */
typedef enum {
    PROTOCOL_LIBRARY_WATCH_WATCH,    /* obserwowanie, a rzadki skan okresowy jako zapas */
    PROTOCOL_LIBRARY_WATCH_INTERVAL, /* sam skan co library_scan_interval_min */
    PROTOCOL_LIBRARY_WATCH_MANUAL,   /* tylko library_scan */
    PROTOCOL_LIBRARY_WATCH_COUNT,
} protocol_library_watch;

/* Zakres library_scan_interval_min. */
#define PROTOCOL_SCAN_INTERVAL_MIN 15
#define PROTOCOL_SCAN_INTERVAL_MAX 1440

/* Zakresy ustawień w dB. */
#define PROTOCOL_PREAMP_MIN_DB (-6.0)
#define PROTOCOL_PREAMP_MAX_DB 6.0
#define PROTOCOL_UNTAGGED_MIN_DB (-15.0)
#define PROTOCOL_UNTAGGED_MAX_DB 6.0

typedef struct {
    /* 0 (prev zawsze przechodzi do poprzedniego), 3000 albo 5000 */
    int prev_restart_ms;
    bool restore_queue;
    const char *output_device; /* id z audio_devices; NULL = domyślne systemu (null) */
    protocol_replaygain_mode replaygain;
    double replaygain_preamp_db;   /* dodawane do zysku z tagów */
    double replaygain_untagged_db; /* zamiast zysku dla plików bez tagów */
    bool lyrics_online;            /* szukaj brakujących tekstów w LRCLIB */
    bool lyrics_save_lrc;          /* pobrane zapisuj jako .lrc obok utworu (przy lyrics_online) */
    protocol_library_watch library_watch;
    int library_scan_interval_min;
    bool tagger_write_files; /* przyjęte tagi do plików; false = tylko do biblioteki */
} protocol_settings;

/* Wartości, dopóki nikt ich nie zmienił. */
#define PROTOCOL_SETTINGS_DEFAULT                                                                  \
    ((protocol_settings){.prev_restart_ms = 3000,                                                  \
                         .restore_queue = true,                                                    \
                         .output_device = NULL,                                                    \
                         .replaygain = PROTOCOL_REPLAYGAIN_AUTO,                                   \
                         .lyrics_online = true,                                                    \
                         .library_watch = PROTOCOL_LIBRARY_WATCH_WATCH,                            \
                         .library_scan_interval_min = 60,                                          \
                         .tagger_write_files = true})

/* Urządzenie wyjściowe (wynik audio_devices). */
typedef struct {
    const char *id;
    const char *name;
    bool is_default; /* domyślne urządzenie systemu w tej chwili */
} protocol_audio_device;

/* Skąd jest tekst utworu (wynik lyrics_get). */
typedef enum {
    PROTOCOL_LYRICS_NONE,   /* tekstu nie ma */
    PROTOCOL_LYRICS_LRC,    /* plik .lrc obok utworu */
    PROTOCOL_LYRICS_TAG,    /* tag w pliku audio */
    PROTOCOL_LYRICS_LRCLIB, /* pobrany z LRCLIB (pamięć na dysku) */
    PROTOCOL_LYRICS_SOURCE_COUNT,
} protocol_lyrics_source;

/* Jak skończyło się szukanie w LRCLIB (zdarzenie lyrics_changed). */
typedef enum {
    PROTOCOL_LYRICS_SEARCH_FOUND,  /* tekst jest: zapytaj lyrics_get jeszcze raz */
    PROTOCOL_LYRICS_SEARCH_NONE,   /* LRCLIB go nie ma */
    PROTOCOL_LYRICS_SEARCH_FAILED, /* brak sieci, błąd serwera, limit zapytań */
    PROTOCOL_LYRICS_SEARCH_COUNT,
} protocol_lyrics_search;

typedef struct {
    int64_t time_ms;  /* -1 w tekście niesynchronizowanym */
    const char *text; /* "" = przerwa instrumentalna albo odstęp między zwrotkami */
} protocol_lyrics_line;

/* Liczniki skanu biblioteki (zdarzenia library_scan_*). */
typedef struct {
    int64_t scan_id;
    int64_t total;   /* pliki audio znalezione; 0, dopóki trwa przegląd katalogów */
    int64_t scanned; /* porównane z bazą */
    int64_t changed; /* nowe i zmienione, zapisane */
    int64_t removed; /* zniknięte z dysku, usunięte z bazy */
    int64_t failed;  /* tylko library_scan_finished: pliki, których nie dało się odczytać */
    bool cancelled;  /* tylko library_scan_finished: skan przerwany */
    /* Mały skan, którego nikt nie zlecił (obserwowanie, okresowy): bez karty postępu. */
    bool background;
} protocol_scan;

/* Dlaczego skończyło się rozpoznawanie (tagger_finished). */
typedef enum {
    PROTOCOL_TAGGER_DONE,
    PROTOCOL_TAGGER_CANCELLED,
    PROTOCOL_TAGGER_NETWORK,  /* brak sieci albo serwer nie odpowiada */
    PROTOCOL_TAGGER_BUSY,     /* serwer prosi o przerwę */
    PROTOCOL_TAGGER_APP_KEY,  /* brak klucza aplikacji AcoustID albo serwer go odrzucił */
    PROTOCOL_TAGGER_USER_KEY, /* brak klucza użytkownika albo serwer go odrzucił */
    PROTOCOL_TAGGER_INTERNAL, /* baza albo dysk */
    PROTOCOL_TAGGER_REASON_COUNT,
} protocol_tagger_reason;

/*
 * Dlaczego plik nie dostał tagów albo dostał je tylko w bibliotece (tagger_write_finished
 * i tag_writes.reason w bazie, więc numerów nie zmieniać).
 */
typedef enum {
    PROTOCOL_WRITE_NONE = 0,
    PROTOCOL_WRITE_CHANGED = 1,   /* plik zmienił się od rozpoznania */
    PROTOCOL_WRITE_TAGGED = 2,    /* ma już wykonawcę albo tytuł */
    PROTOCOL_WRITE_BUSY = 3,      /* używa go inny program albo odtwarzacz */
    PROTOCOL_WRITE_READ_ONLY = 4, /* tylko do odczytu albo brak uprawnień */
    PROTOCOL_WRITE_CLOUD = 5,     /* treść tylko w chmurze */
    PROTOCOL_WRITE_LINKED = 6,    /* ma twarde dowiązania */
    PROTOCOL_WRITE_SPACE = 7,     /* brak miejsca na kopię */
    PROTOCOL_WRITE_FORMAT = 8,    /* budowa pliku nie pozwala na bezpieczny zapis */
    PROTOCOL_WRITE_VERIFY = 9,    /* kopia nie przeszła sprawdzenia */
    PROTOCOL_WRITE_IO = 10,       /* błąd dysku */
    PROTOCOL_WRITE_COUNT = 11,
} protocol_write_reason;

/* Decyzja o propozycji tagów (tagger_decide); ACCEPT zleca zapis. */
typedef enum {
    PROTOCOL_DECISION_NONE, /* cofnięta albo jeszcze żadna */
    PROTOCOL_DECISION_ACCEPT,
    PROTOCOL_DECISION_REJECT,
    PROTOCOL_DECISION_COUNT,
} protocol_decision;

/* Największa liczba w polach numerów i roku. */
#define PROTOCOL_TAG_NUMBER_MAX 9999
/* Najwięcej pozycji w jednym tagger_decide (każda czyta plik). */
#define PROTOCOL_DECIDE_MAX 200

typedef struct {
    const char *uri;
    protocol_decision decision;
    /* Pola po poprawkach użytkownika: wszystkie naraz; NULL i 0 = puste (null). */
    bool has_tags;
    const char *artist, *title, *album, *album_artist;
    int track_no, track_total, disc_no, disc_total, year;
} protocol_tag_decision;

/* Pola poza `id` i `cmd` mają znaczenie tylko dla polecenia z komentarza. */
typedef struct {
    int64_t id;
    protocol_cmd cmd;

    /* hello */
    int protocol;
    protocol_role role;
    bool has_events; /* czy klient podał pole "events" */
    bool events;
    const char *client; /* NULL, gdy nie podano */

    /* play */
    bool has_index;
    int64_t index;

    /* seek */
    int64_t position_ms;

    /* set_volume */
    int volume;

    /* set_shuffle */
    bool enabled;
    /* set_repeat */
    protocol_repeat repeat;
    /* sleep_set: mode inny niż NONE; minutes tylko przy MINUTES */
    protocol_sleep sleep;

    /* queue_add, queue_replace, queue_insert, queue_play_next, playlist_add,
     * like_add, like_remove: `uri_count` napisów; po protocol_parse() tablica kończy się NULL-em */
    char **uris;
    size_t uri_count;

    /* queue_replace: od którego utworu nowej kolejki zacząć (0 … uri_count - 1) */
    int64_t play_index;
    /* queue_replace: opcjonalne "shuffle":true — włącza tryb losowy razem z nową kolejką */
    bool replace_shuffle;
    /*
     * queue_replace: opcjonalne "random_start":true — w trybie losowym zaczyna
     * losowy utwór, a nie play_index (bez trybu losowego nic nie zmienia)
     */
    bool random_start;

    /* library_add_folder, library_remove_folder; playlist_set_cover (pole
     * wymagane, NULL = null: usuń własną okładkę) */
    const char *path;

    /* lyrics_get, lyrics_save */
    const char *uri;
    /* lyrics_get: szukaj w LRCLIB na wyraźne życzenie, także przy lyrics_online = false */
    bool online;

    /* queue_list: od którego elementu i najwyżej ile (1 … PROTOCOL_QUEUE_LIST_MAX);
     * protocol_parse() wstawia 0 i PROTOCOL_QUEUE_LIST_DEFAULT, gdy ich nie podano */
    int64_t offset;
    int64_t limit;

    /* playlist_* poza create: id playlisty (args.id, >= 1) */
    int64_t playlist_id;
    /* playlist_create, playlist_rename */
    const char *name;
    /* playlist_create (opcjonalny), playlist_set_description (wymagany, może być
     * null): has_description = pole jest; description NULL = null */
    bool has_description;
    const char *description;
    /* playlist_add (opcjonalna: brak = koniec), playlist_move i queue_insert
     * (wymagana) */
    bool has_position;
    int64_t position;
    /* playlist_remove, playlist_move: `item_id_count` (> 0) id pozycji */
    int64_t *item_ids;
    size_t item_id_count;

    /* queue_remove: `index_count` (> 0) pozycji kolejki (>= 0) albo — gdy
     * index_count == 0 — zakres `remove_count` (>= 1) pozycji od `remove_from` */
    int64_t *indices;
    size_t index_count;
    int64_t remove_from;
    int64_t remove_count;

    /* queue_insert: opcjonalne "next" — wstawione dostają znacznik „odtwórz następne” */
    bool insert_next;
    /* queue_insert: opcjonalne "mix" — pozycja w pierwotnej kolejności, a w trybie
     * losowym losowe miejsca za bieżącym; nie razem z "next" */
    bool insert_mix;

    /* queue_insert, queue_remove, queue_move: opcjonalny strażnik — polecenie
     * działa tylko na tej wersji kolejki (inna → conflict) */
    bool has_queue_version;
    int64_t queue_version;

    /* queue_move: blok `move_count` (>= 1) pozycji od `move_from` (>= 0) tak,
     * że pierwsza stoi potem na `move_to` (>= 0) */
    int64_t move_from;
    int64_t move_count;
    int64_t move_to;

    /* settings_set: znaczenie ma tylko pole `setting` wskazane przez setting_key */
    protocol_setting setting_key;
    protocol_settings setting;

    /* tagger_identify: `uris` jak wyżej, ale opcjonalne (uri_count 0 = wszystkie bez tagów,
     * których nikt jeszcze nie rozpoznawał); offline = same nazwy plików, bez sieci */
    bool offline;
    /* tagger_decide: 1 … PROTOCOL_DECIDE_MAX */
    protocol_tag_decision *decisions;
    size_t decision_count;
    int64_t batch; /* wspólny numer części jednego kliknięcia; 0 = osobne */
    /* tagger_set_user_key: "" = usuń. Sekret: nie zapisywać poza platform/credentials.h */
    const char *key;
} protocol_command;

typedef struct {
    /* Na co to odpowiedź: wpisuje klient IPC (dla error_text), nie ma tego w JSON-ie. */
    protocol_cmd request;
    protocol_setting request_key; /* tylko settings_set */

    bool has_id; /* false = "id":null (nie dało się odczytać id polecenia) */
    int64_t id;
    bool ok;

    /* ok == false */
    protocol_error_code error;
    const char *error_message; /* NULL przy serializacji = pusty */

    /* ok == true */
    protocol_result_kind result;

    /* PROTOCOL_RESULT_HELLO */
    int protocol;
    const char *server;
    bool events;

    /* PROTOCOL_RESULT_STATUS */
    protocol_state state;
    int64_t position_ms;
    int volume;
    bool shuffle;
    protocol_repeat repeat;
    protocol_sleep sleep;
    int64_t queue_index; /* -1 = brak bieżącego utworu */
    int64_t queue_length;
    bool has_track;
    protocol_track track;

    /* PROTOCOL_RESULT_QUEUE_ADD (queue_add, queue_replace, queue_insert,
     * queue_play_next, playlist_add, like_add) */
    int64_t added;

    /* PROTOCOL_RESULT_FOLDER */
    protocol_folder folder;

    /* PROTOCOL_RESULT_FOLDERS: `folder_count` elementów (może być 0 i NULL) */
    protocol_folder *folders;
    size_t folder_count;

    /* PROTOCOL_RESULT_SCAN */
    int64_t scan_id;

    /* PROTOCOL_RESULT_QUEUE_LIST (także queue_index i queue_length wyżej):
     * `item_count` elementów od pozycji `list_offset` (może być 0 i NULL) */
    int64_t queue_version;
    int64_t list_offset;
    protocol_queue_item *items;
    size_t item_count;

    /* PROTOCOL_RESULT_PLAYLIST (playlist_create) */
    int64_t playlist_id;

    /* PROTOCOL_RESULT_SETTINGS */
    protocol_settings settings;

    /* PROTOCOL_RESULT_AUDIO_DEVICES: `device_count` elementów (może być 0 i NULL) */
    protocol_audio_device *devices;
    size_t device_count;

    /* PROTOCOL_RESULT_LYRICS: `line_count` linii (może być 0 i NULL);
     * lyrics_offset_ms jest już doliczony do time_ms */
    protocol_lyrics_source lyrics_source;
    bool synced;
    int64_t lyrics_offset_ms;
    protocol_lyrics_line *lines;
    size_t line_count;
    bool lyrics_pending;    /* trwa szukanie w LRCLIB: wynik zapowie lyrics_changed */
    bool lyrics_searchable; /* source "none": tagi wystarczą, żeby szukać w LRCLIB */

    /* PROTOCOL_RESULT_TAGGER_IDENTIFY (także tagger_undo): ile plików wzięto (tagger_total) */
    /* PROTOCOL_RESULT_TAGGER_STATUS: przy tagger_running także done i total */
    bool tagger_running;
    int64_t tagger_done, tagger_total;
    bool has_app_key, has_user_key;
    int64_t write_waiting; /* przyjęte, czekające na zapis */
    /* Co cofnie tagger_undo: liczba plików (0 = nic) i kiedy je zapisano (s od epoki). */
    int64_t undo_files, undo_at;
    /* PROTOCOL_RESULT_TAGGER_DECIDE: zapisane i pominięte (plik się zmienił albo ma tagi) */
    int64_t decided, decide_skipped;
} protocol_response;

typedef struct {
    protocol_event_type type;

    /* state_changed */
    protocol_state state;

    /* track_changed */
    int64_t queue_index; /* -1 = brak */
    bool has_track;
    protocol_track track;

    /* position */
    int64_t position_ms;
    int64_t duration_ms; /* -1 = nieznany */

    /* volume_changed */
    int volume;

    /* modes_changed */
    bool shuffle;
    protocol_repeat repeat;

    /* sleep_changed; fired = wyłącznik właśnie zatrzymał muzykę */
    protocol_sleep sleep;
    bool sleep_fired;

    /* library_scan_progress, library_scan_finished */
    protocol_scan scan;

    /* queue_changed */
    int64_t queue_version;
    int64_t queue_length;

    /* playlists_changed: playlist_id 0 = null (lista playlist, nazwy, opisy);
     * version rośnie przy każdej zmianie playlist w tym procesie demona */
    int64_t playlist_id;
    int64_t playlists_version;
    /* likes_changed: rośnie przy każdej zmianie polubień w tym procesie demona */
    int64_t likes_version;

    /* settings_changed: wszystkie ustawienia; device_lost = wybrane urządzenie
     * zniknęło i demon sam wrócił na domyślne systemu */
    protocol_settings settings;
    bool device_lost;

    /* replaygain_changed: nowe wzmocnienie bieżącego utworu */
    protocol_replaygain replaygain;

    /* lyrics_changed */
    const char *lyrics_uri;
    protocol_lyrics_search lyrics_status;

    /* untagged_found: pliki bez tagów, których nikt jeszcze nie rozpoznawał */
    int64_t untagged_count;
    /* tagger_progress */
    int64_t tagger_done, tagger_total;
    /* tagger_finished: rozpoznane (także z nazwy), nierozpoznane, bez wyniku */
    int64_t tagger_identified, tagger_unrecognized, tagger_skipped;
    int64_t tagger_cloud; /* w tym pominięte, bo są tylko w chmurze */
    protocol_tagger_reason tagger_reason;
    /* tagger_write_progress: tagger_done i tagger_total; tagger_write_finished: */
    bool write_undo;       /* koniec cofania, nie zapisu */
    int64_t write_files;   /* zapisane w plikach (przy cofaniu: cofnięte) */
    int64_t write_library; /* tylko w bibliotece */
    int64_t write_waiting; /* czekają, aż plik będzie wolny */
    int64_t write_skipped;
    protocol_write_reason write_reason; /* najczęstszy powód pominięcia */
    /* proposals_changed: rośnie przy każdej zmianie w tym procesie demona */
    int64_t proposals_version;
} protocol_event;

typedef struct {
    protocol_msg_kind kind;
    union {
        protocol_command command;
        protocol_response response;
        protocol_event event;
    } u;
} protocol_message;

/* Czy wszystkie wartości są dozwolone (zakresy przy protocol_settings). */
bool protocol_settings_valid(const protocol_settings *s);

/* Co udało się ustalić o linii, także gdy protocol_parse() zwróciło błąd. */
typedef struct {
    bool has_id;
    int64_t id;
} protocol_parse_info;

/*
 * Parsuje jedną linię (`len` bajtów; kończące "\n" albo "\r\n" jest dozwolone).
 * Przy sukcesie *out trzeba zwolnić przez protocol_message_free(); przy błędzie
 * *out == NULL.
 *
 * `info` (może być NULL) jest wypełniane zawsze: jeśli linia była poleceniem
 * z czytelnym id, serwer może odesłać błąd z tym samym id.
 *
 * Błędy: ERR_TOO_LONG, ERR_PARSE, ERR_MESSAGE, ERR_UNKNOWN, ERR_ARGS, ERR_NOMEM,
 * ERR_INVAL (line albo out == NULL).
 */
int protocol_parse(const char *line, size_t len, protocol_message **out, protocol_parse_info *info);

/* Zwalnia wiadomość z protocol_parse() razem z jej napisami. NULL jest dozwolony. */
void protocol_message_free(protocol_message *msg);

/*
 * Zwalnia napisy i tablice odpowiedzi (nie samą strukturę), zaalokowane przez
 * g_malloc/g_strdup — tak jak zostawia je protocol_parse() i handler poleceń.
 */
void protocol_response_clear(protocol_response *r);

/*
 * Zamienia wiadomość na linię JSON zakończoną '\n' (i bajtem zerowym, którego
 * *out_len nie liczy). *out_line zwalnia g_free(). `out_len` może być NULL.
 *
 * Wiadomość może leżeć na stosie i wskazywać na cudze napisy — funkcja niczego
 * nie przejmuje. Struktura z wartościami spoza zakresu, złym URI albo napisem,
 * który nie jest UTF-8, daje ERR_INVAL; linia ponad limit — ERR_TOO_LONG.
 */
int protocol_serialize(const protocol_message *msg, char **out_line, size_t *out_len);

/*
 * Górne oszacowanie, ile bajtów zajmie element kolejki w zapisie JSON
 * (z przecinkiem). Służy do dzielenia stron queue_list.
 */
size_t protocol_queue_item_json_size(const protocol_queue_item *item);

/*
 * Skraca wynik queue_list tak, żeby elementy zmieściły się w `budget` bajtach
 * (protocol_queue_item_json_size). Pierwszy element zostaje zawsze. Usunięte
 * elementy są zwalniane jak w protocol_response_clear().
 */
void protocol_queue_trim(protocol_response *r, size_t budget);

/*
 * Odcina końcowe linie wyniku lyrics_get, które nie mieszczą się w `budget`
 * bajtach JSON-a. true, gdy coś odcięto.
 */
bool protocol_lyrics_trim(protocol_response *r, size_t budget);

/*
 * Gotowa odpowiedź z błędem. `has_id == false` daje "id":null.
 * `message` może być NULL.
 */
int protocol_error_response(bool has_id, int64_t id, protocol_error_code code, const char *message,
                            char **out_line, size_t *out_len);

/*
 * Kod błędu do odesłania klientowi po nieudanym protocol_parse():
 * ERR_PARSE -> parse_error, ERR_ARGS -> bad_args itd.; reszta -> internal.
 */
protocol_error_code protocol_error_from_result(int result);

/* Nazwy używane w JSON-ie; NULL dla wartości spoza zakresu. */
const char *protocol_cmd_name(protocol_cmd cmd);
const char *protocol_event_name(protocol_event_type type);
const char *protocol_setting_name(protocol_setting key);
const char *protocol_replaygain_mode_name(protocol_replaygain_mode mode);
const char *protocol_library_watch_name(protocol_library_watch mode);
bool protocol_library_watch_from_name(const char *name, protocol_library_watch *out);
/* false (i *out bez zmian), gdy nazwa nieznana. */
bool protocol_replaygain_mode_from_name(const char *name, protocol_replaygain_mode *out);
const char *protocol_repeat_name(protocol_repeat mode);
/* false (i *out bez zmian), gdy nazwa nieznana. */
bool protocol_repeat_from_name(const char *name, protocol_repeat *out);
/* NULL także dla PROTOCOL_SLEEP_NONE. */
const char *protocol_sleep_name(protocol_sleep_mode mode);
const char *protocol_role_name(protocol_role role);
const char *protocol_state_name(protocol_state state);
const char *protocol_error_name(protocol_error_code code);
const char *protocol_lyrics_source_name(protocol_lyrics_source source);
const char *protocol_lyrics_search_name(protocol_lyrics_search status);
const char *protocol_tagger_reason_name(protocol_tagger_reason reason);
const char *protocol_write_reason_name(protocol_write_reason reason);
const char *protocol_decision_name(protocol_decision decision);

/*
 * Czy klient po tym hello ma dostawać zdarzenia: jawne pole "events", a gdy go
 * nie było — true dla roli persistent, false dla transient.
 */
bool protocol_hello_wants_events(const protocol_command *hello);

/* Czy napis ma kształt URI utworu: schemat [a-z][a-z0-9+.-]*, ':' i niepusta reszta. */
bool protocol_uri_is_valid(const char *uri);

/*
 * Ścieżka pliku (UTF-8, bezwzględna — tego funkcja nie sprawdza) -> URI źródła
 * lokalnego, np. "C:\Muzyka\a.flac" -> "local:C:/Muzyka/a.flac". Separator
 * katalogów systemu jest zamieniany na '/'. *out_uri zwalnia g_free().
 * ERR_INVAL: pusta ścieżka albo niepoprawny UTF-8.
 */
int protocol_uri_from_path(const char *path, char **out_uri);

/*
 * URI "local:..." -> ścieżka (z separatorem '/', który GLib przyjmuje na każdym
 * systemie). *out_path zwalnia g_free(). ERR_ARGS: to nie jest URI źródła local.
 */
int protocol_uri_to_path(const char *uri, char **out_path);

/* Zapas na resztę linii polecenia z listą URI (id, cmd, args poza listą). */
#define PROTOCOL_URI_BATCH_OVERHEAD ((size_t)256)

/*
 * Ile pierwszych URI z `uris[0..count)` zmieści się w jednym poleceniu
 * z listą URI (queue_add, queue_replace, queue_insert, queue_play_next,
 * playlist_add), którego linia ma najwyżej `budget` bajtów — z zapasem na
 * znaki zapisywane w JSON-ie jako sekwencje \uXXXX. Zawsze co najmniej 1,
 * gdy count > 0 (pojedynczy URI i tak musi się zmieścić w protokole).
 * Wspólne dla apollonctl i GUI.
 */
size_t protocol_uri_batch(char *const *uris, size_t count, size_t budget);

/*
 * Framer: składa linie ze strumienia bajtów i pilnuje limitu długości.
 * Pamięć, którą trzyma, nigdy nie przekracza PROTOCOL_MAX_LINE.
 */
typedef struct protocol_framer protocol_framer;

/* Wynik protocol_framer_push(), gdy dane się skończyły, a linii jeszcze nie ma. */
#define PROTOCOL_FRAMER_MORE 1

int protocol_framer_new(protocol_framer **out);
void protocol_framer_free(protocol_framer *f);

/*
 * Podaje framerowi `len` bajtów ze strumienia. Funkcja zjada ich tyle, ile
 * trzeba, by coś zgłosić, i zapisuje tę liczbę w *consumed; resztę trzeba podać
 * w następnym wywołaniu. Typowa pętla:
 *
 *     while (off < n) {
 *         rc = protocol_framer_push(f, buf + off, n - off, &used, &line, &line_len);
 *         off += used;
 *         ...
 *     }
 *
 * Wynik:
 *   PROTOCOL_OK           — pełna linia w *line (bez "\n" i "\r", zakończona
 *                           bajtem zerowym, długość w *line_len); wskaźnik jest
 *                           ważny do następnego wywołania na tym framerze
 *   PROTOCOL_FRAMER_MORE  — wszystko zjedzone, potrzeba więcej danych
 *   PROTOCOL_ERR_TOO_LONG — linia przekroczyła limit; framer odrzuca ją do
 *                           najbliższego '\n' i pracuje dalej (zgłasza raz)
 *   PROTOCOL_ERR_NOMEM, PROTOCOL_ERR_INVAL
 *
 * Puste linie są pomijane.
 */
int protocol_framer_push(protocol_framer *f, const char *data, size_t len, size_t *consumed,
                         const char **line, size_t *line_len);

#endif
