#include "error_text.h"

#include <glib.h>
#include <glib/gi18n.h>

typedef struct {
    protocol_cmd first, last; /* zakres poleceń (kolejność w protocol.h) */
    protocol_error_code code;
    const char *text;
} entry;

#define ONE(cmd) PROTOCOL_CMD_##cmd, PROTOCOL_CMD_##cmd
#define NO_FILE N_("nie ma takiego pliku")
#define NO_LIBRARY N_("biblioteka jest niedostępna — szczegóły są w dzienniku")
#define DB_FAILED N_("nie udało się zapisać w bibliotece — szczegóły są w dzienniku")
#define EMPTY_QUEUE N_("kolejka jest pusta")
#define NOTHING_PLAYS N_("nic nie jest odtwarzane")
#define NO_PLAYABLE N_("żadnego utworu z kolejki nie da się odtworzyć")
#define NO_START N_("nie da się zacząć odtwarzania — sprawdź urządzenie wyjściowe")
#define QUEUE_CHANGED N_("kolejka się zmieniła")
#define BAD_POSITION N_("pozycja poza kolejką")
#define BAD_PATH N_("niepoprawna ścieżka pliku")
#define BAD_FOLDER N_("niepoprawna ścieżka folderu")

/* Pierwszy pasujący wpis wygrywa. */
static const entry table[] = {
    {ONE(PLAY), PROTOCOL_ERROR_BAD_STATE, EMPTY_QUEUE},
    {ONE(PLAY), PROTOCOL_ERROR_NOT_FOUND, NO_PLAYABLE},
    {ONE(PLAY), PROTOCOL_ERROR_INTERNAL, NO_START},
    {ONE(PAUSE), PROTOCOL_ERROR_BAD_STATE, NOTHING_PLAYS},
    {ONE(RESUME), PROTOCOL_ERROR_BAD_STATE, NOTHING_PLAYS},
    {ONE(RESUME), PROTOCOL_ERROR_INTERNAL, NO_START},
    {PROTOCOL_CMD_NEXT, PROTOCOL_CMD_PREV, PROTOCOL_ERROR_BAD_STATE, EMPTY_QUEUE},
    {PROTOCOL_CMD_NEXT, PROTOCOL_CMD_PREV, PROTOCOL_ERROR_NOT_FOUND, NO_PLAYABLE},
    {PROTOCOL_CMD_NEXT, PROTOCOL_CMD_PREV, PROTOCOL_ERROR_INTERNAL, NO_START},
    {ONE(SEEK), PROTOCOL_ERROR_BAD_STATE, N_("teraz nie da się przewijać")},
    {ONE(SEEK), PROTOCOL_ERROR_INTERNAL, N_("przewijanie się nie udało")},
    {ONE(SET_VOLUME), PROTOCOL_ERROR_BAD_ARGS, N_("głośność spoza zakresu 0–100")},
    {ONE(QUEUE_ADD), PROTOCOL_ERROR_NOT_FOUND, NO_FILE},
    {ONE(QUEUE_ADD), PROTOCOL_ERROR_BAD_ARGS, BAD_PATH},
    {ONE(QUEUE_REPLACE), PROTOCOL_ERROR_NOT_FOUND, NO_FILE},
    {ONE(QUEUE_REPLACE), PROTOCOL_ERROR_BAD_ARGS, BAD_PATH},
    {PROTOCOL_CMD_QUEUE_INSERT, PROTOCOL_CMD_QUEUE_PLAY_NEXT, PROTOCOL_ERROR_NOT_FOUND, NO_FILE},
    {ONE(QUEUE_REMOVE), PROTOCOL_ERROR_BAD_ARGS, N_("pozycja poza kolejką albo podana dwa razy")},
    {PROTOCOL_CMD_QUEUE_INSERT, PROTOCOL_CMD_QUEUE_MOVE, PROTOCOL_ERROR_BAD_ARGS, BAD_POSITION},
    {PROTOCOL_CMD_QUEUE_INSERT, PROTOCOL_CMD_QUEUE_MOVE, PROTOCOL_ERROR_CONFLICT, QUEUE_CHANGED},
    {ONE(QUEUE_LIST), PROTOCOL_ERROR_BAD_ARGS, BAD_POSITION},

    {ONE(LIBRARY_ADD_FOLDER), PROTOCOL_ERROR_BAD_ARGS, BAD_FOLDER},
    {ONE(LIBRARY_ADD_FOLDER), PROTOCOL_ERROR_NOT_FOUND, N_("nie ma takiego folderu")},
    {ONE(LIBRARY_ADD_FOLDER), PROTOCOL_ERROR_CONFLICT, N_("folder pokrywa się z już dodanym")},
    {ONE(LIBRARY_REMOVE_FOLDER), PROTOCOL_ERROR_BAD_ARGS, BAD_FOLDER},
    {ONE(LIBRARY_REMOVE_FOLDER), PROTOCOL_ERROR_NOT_FOUND, N_("tego folderu nie ma w bibliotece")},
    {PROTOCOL_CMD_LIBRARY_ADD_FOLDER, PROTOCOL_CMD_LIBRARY_SCAN, PROTOCOL_ERROR_BAD_STATE,
     NO_LIBRARY},
    {PROTOCOL_CMD_LIBRARY_ADD_FOLDER, PROTOCOL_CMD_LIBRARY_SCAN, PROTOCOL_ERROR_INTERNAL,
     DB_FAILED},
    {ONE(LIBRARY_SCAN_CANCEL), PROTOCOL_ERROR_BAD_STATE, NO_LIBRARY},

    {ONE(PLAYLIST_SET_COVER), PROTOCOL_ERROR_NOT_FOUND,
     N_("nie ma takiej playlisty albo nie da się odczytać obrazu")},
    {ONE(PLAYLIST_SET_COVER), PROTOCOL_ERROR_BAD_ARGS,
     N_("tego pliku nie da się wczytać jako obrazu")},
    {ONE(PLAYLIST_SET_COVER), PROTOCOL_ERROR_INTERNAL, N_("nie udało się zapisać okładki")},
    {PROTOCOL_CMD_PLAYLIST_CREATE, PROTOCOL_CMD_PLAYLIST_SET_COVER, PROTOCOL_ERROR_NOT_FOUND,
     N_("nie ma takiej playlisty albo pozycji")},
    {PROTOCOL_CMD_PLAYLIST_CREATE, PROTOCOL_CMD_PLAYLIST_SET_COVER, PROTOCOL_ERROR_BAD_ARGS,
     N_("pusta nazwa albo pozycja poza playlistą")},
    {PROTOCOL_CMD_PLAYLIST_CREATE, PROTOCOL_CMD_PLAYLIST_SET_COVER, PROTOCOL_ERROR_BAD_STATE,
     NO_LIBRARY},
    {PROTOCOL_CMD_PLAYLIST_CREATE, PROTOCOL_CMD_PLAYLIST_SET_COVER, PROTOCOL_ERROR_INTERNAL,
     DB_FAILED},
    {PROTOCOL_CMD_LIKE_ADD, PROTOCOL_CMD_LIKE_REMOVE, PROTOCOL_ERROR_BAD_ARGS, BAD_PATH},
    {PROTOCOL_CMD_LIKE_ADD, PROTOCOL_CMD_LIKE_REMOVE, PROTOCOL_ERROR_BAD_STATE, NO_LIBRARY},
    {PROTOCOL_CMD_LIKE_ADD, PROTOCOL_CMD_LIKE_REMOVE, PROTOCOL_ERROR_INTERNAL, DB_FAILED},

    {ONE(SETTINGS_SET), PROTOCOL_ERROR_BAD_ARGS, N_("niepoprawna wartość ustawienia")},
    {ONE(SETTINGS_SET), PROTOCOL_ERROR_INTERNAL, N_("nie udało się zapisać ustawienia")},
    {ONE(AUDIO_DEVICES), PROTOCOL_ERROR_INTERNAL, N_("nie da się odczytać listy urządzeń")},
    {ONE(LYRICS_GET), PROTOCOL_ERROR_NOT_FOUND, NO_FILE},
    {ONE(LYRICS_GET), PROTOCOL_ERROR_BAD_ARGS, BAD_PATH},
    {ONE(LYRICS_GET), PROTOCOL_ERROR_BAD_STATE,
     N_("za dużo szukań w LRCLIB naraz — spróbuj za chwilę")},
    {ONE(LYRICS_SAVE), PROTOCOL_ERROR_BAD_STATE, N_("obok utworu jest już plik .lrc")},
    {ONE(LYRICS_SAVE), PROTOCOL_ERROR_NOT_FOUND, N_("ten utwór nie ma tekstu z LRCLIB")},
    {ONE(LYRICS_SAVE), PROTOCOL_ERROR_INTERNAL, N_("nie da się zapisać pliku .lrc")},
    {ONE(SLEEP_SET), PROTOCOL_ERROR_BAD_STATE, N_("nic nie gra")},

    {ONE(TAGGER_IDENTIFY), PROTOCOL_ERROR_BAD_STATE,
     N_("rozpoznawanie już trwa albo biblioteka jest niedostępna")},
    {ONE(TAGGER_SET_USER_KEY), PROTOCOL_ERROR_BAD_ARGS,
     N_("klucz AcoustID składa się z liter i cyfr")},
    {ONE(TAGGER_SET_USER_KEY), PROTOCOL_ERROR_BAD_STATE,
     N_("ten system nie ma magazynu poświadczeń")},
    {ONE(TAGGER_SET_USER_KEY), PROTOCOL_ERROR_INTERNAL,
     N_("nie da się zapisać klucza w magazynie systemu")},
    {PROTOCOL_CMD_TAGGER_IDENTIFY, PROTOCOL_CMD_TAGGER_UNDO, PROTOCOL_ERROR_BAD_STATE, NO_LIBRARY},
    {PROTOCOL_CMD_TAGGER_IDENTIFY, PROTOCOL_CMD_TAGGER_UNDO, PROTOCOL_ERROR_INTERNAL, DB_FAILED},
};

static const char *general(protocol_error_code code)
{
    switch (code) {
    case PROTOCOL_ERROR_PARSE:
    case PROTOCOL_ERROR_TOO_LONG:
    case PROTOCOL_ERROR_BAD_MESSAGE:
    case PROTOCOL_ERROR_UNKNOWN_COMMAND:
    case PROTOCOL_ERROR_UNSUPPORTED_VERSION:
    case PROTOCOL_ERROR_HELLO_REQUIRED:
        return N_("apollond nie zrozumiał polecenia (inna wersja programu?)");
    case PROTOCOL_ERROR_BAD_ARGS:
        return N_("niepoprawne dane polecenia");
    case PROTOCOL_ERROR_BAD_STATE:
        return N_("teraz nie da się tego zrobić");
    case PROTOCOL_ERROR_NOT_FOUND:
        return N_("nie ma takiego pliku ani pozycji");
    case PROTOCOL_ERROR_CONFLICT:
        return N_("ta lista zmieniła się w międzyczasie");
    case PROTOCOL_ERROR_INTERNAL:
    case PROTOCOL_ERROR_COUNT:
        break;
    }
    return N_("apollond nie wykonał polecenia — szczegóły są w dzienniku");
}

const char *error_text(protocol_cmd cmd, protocol_setting key, protocol_error_code code)
{
    if (cmd == PROTOCOL_CMD_SETTINGS_SET && key == PROTOCOL_SETTING_OUTPUT_DEVICE) {
        if (code == PROTOCOL_ERROR_BAD_ARGS)
            return _("nie ma takiego urządzenia wyjściowego");
        if (code == PROTOCOL_ERROR_INTERNAL)
            return _("nie da się otworzyć tego urządzenia");
    }
    for (size_t i = 0; i < G_N_ELEMENTS(table); i++) {
        const entry *e = &table[i];
        if (cmd >= e->first && cmd <= e->last && code == e->code)
            return _(e->text);
    }
    return _(general(code));
}

const char *error_text_response(const protocol_response *resp)
{
    return error_text(resp->request, resp->request_key, resp->error);
}
