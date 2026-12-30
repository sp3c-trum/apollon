/*
 * Testy kodeka protokołu IPC: serializacja i parsowanie każdego rodzaju
 * wiadomości, przykłady z docs/PROTOCOL.md, złośliwe wejście, limit długości
 * linii, framer i deterministyczny mini-fuzz.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "protocol.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

#define URI_PL "local:C:/Muzyka/Łąka/żółw.flac"
#define URI_RU "local:C:/Музыка/песня.mp3"
#define URI_JA "local:C:/音楽/曲.flac"

static int parse_str(const char *s, protocol_message **out)
{
    return protocol_parse(s, strlen(s), out, NULL);
}

/*
 * Serializuje, sprawdza kształt linii, parsuje z powrotem i sprawdza, że
 * ponowna serializacja daje te same bajty.
 */
static int roundtrip(const protocol_message *msg, protocol_message **out)
{
    char *line = NULL;
    size_t len = 0;
    CHECK(protocol_serialize(msg, &line, &len) == PROTOCOL_OK);
    CHECK(line != NULL && len > 1);
    CHECK(strlen(line) == len);
    CHECK(line[len - 1] == '\n');
    CHECK(memchr(line, '\n', len - 1) == NULL);

    CHECK(protocol_parse(line, len, out, NULL) == PROTOCOL_OK);
    CHECK(*out != NULL);
    CHECK((*out)->kind == msg->kind);

    char *again = NULL;
    CHECK(protocol_serialize(*out, &again, NULL) == PROTOCOL_OK);
    CHECK(strcmp(line, again) == 0);

    g_free(again);
    g_free(line);
    return 0;
}

static protocol_track sample_track(void)
{
    protocol_track t = {
        .uri = URI_PL,
        .duration_ms = 215000,
        .sample_rate = 44100,
        .channels = 2,
        .bits_per_sample = 16,
        .codec = "flac",
        .replaygain = {.applied = true, .db = -6.5, .mode = PROTOCOL_REPLAYGAIN_USED_ALBUM},
    };
    return t;
}

static int check_track(const protocol_track *got, const protocol_track *want)
{
    CHECK(strcmp(got->uri, want->uri) == 0);
    CHECK(got->duration_ms == want->duration_ms);
    CHECK(got->sample_rate == want->sample_rate);
    CHECK(got->channels == want->channels);
    CHECK(got->bits_per_sample == want->bits_per_sample);
    CHECK(strcmp(got->codec, want->codec) == 0);
    CHECK(got->replaygain.applied == want->replaygain.applied);
    CHECK(got->replaygain.db == want->replaygain.db);
    CHECK(got->replaygain.mode == want->replaygain.mode);
    return 0;
}

static int test_names(void)
{
    CHECK(strcmp(protocol_cmd_name(PROTOCOL_CMD_HELLO), "hello") == 0);
    CHECK(strcmp(protocol_cmd_name(PROTOCOL_CMD_SET_VOLUME), "set_volume") == 0);
    CHECK(strcmp(protocol_cmd_name(PROTOCOL_CMD_QUIT), "quit") == 0);
    CHECK(strcmp(protocol_cmd_name(PROTOCOL_CMD_CLIENT_HANDOVER), "client_handover") == 0);
    CHECK(protocol_cmd_name(PROTOCOL_CMD_COUNT) == NULL);
    CHECK(strcmp(protocol_event_name(PROTOCOL_EVENT_VOLUME_CHANGED), "volume_changed") == 0);
    CHECK(protocol_event_name(PROTOCOL_EVENT_COUNT) == NULL);
    CHECK(strcmp(protocol_role_name(PROTOCOL_ROLE_TRANSIENT), "transient") == 0);
    CHECK(protocol_role_name(PROTOCOL_ROLE_COUNT) == NULL);
    CHECK(strcmp(protocol_state_name(PROTOCOL_STATE_PAUSED), "paused") == 0);
    CHECK(protocol_state_name(PROTOCOL_STATE_COUNT) == NULL);
    CHECK(strcmp(protocol_error_name(PROTOCOL_ERROR_INTERNAL), "internal") == 0);
    CHECK(strcmp(protocol_error_name(PROTOCOL_ERROR_CONFLICT), "conflict") == 0);
    CHECK(strcmp(protocol_cmd_name(PROTOCOL_CMD_LIBRARY_SCAN), "library_scan") == 0);
    CHECK(strcmp(protocol_cmd_name(PROTOCOL_CMD_QUEUE_REPLACE), "queue_replace") == 0);
    CHECK(strcmp(protocol_cmd_name(PROTOCOL_CMD_LIBRARY_SCAN_CANCEL), "library_scan_cancel") == 0);
    CHECK(strcmp(protocol_cmd_name(PROTOCOL_CMD_QUEUE_LIST), "queue_list") == 0);
    CHECK(strcmp(protocol_event_name(PROTOCOL_EVENT_QUEUE_CHANGED), "queue_changed") == 0);
    CHECK(strcmp(protocol_event_name(PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED),
                 "library_scan_finished") == 0);
    CHECK(protocol_error_name(PROTOCOL_ERROR_COUNT) == NULL);

    /* Każda wartość ma nazwę (pilnuje tablic przy dopisywaniu nowych pozycji). */
    for (int i = 0; i < PROTOCOL_CMD_COUNT; i++)
        CHECK(protocol_cmd_name((protocol_cmd)i) != NULL);
    for (int i = 0; i < PROTOCOL_EVENT_COUNT; i++)
        CHECK(protocol_event_name((protocol_event_type)i) != NULL);
    for (int i = 0; i < PROTOCOL_ERROR_COUNT; i++)
        CHECK(protocol_error_name((protocol_error_code)i) != NULL);

    CHECK(protocol_error_from_result(PROTOCOL_ERR_PARSE) == PROTOCOL_ERROR_PARSE);
    CHECK(protocol_error_from_result(PROTOCOL_ERR_TOO_LONG) == PROTOCOL_ERROR_TOO_LONG);
    CHECK(protocol_error_from_result(PROTOCOL_ERR_MESSAGE) == PROTOCOL_ERROR_BAD_MESSAGE);
    CHECK(protocol_error_from_result(PROTOCOL_ERR_UNKNOWN) == PROTOCOL_ERROR_UNKNOWN_COMMAND);
    CHECK(protocol_error_from_result(PROTOCOL_ERR_ARGS) == PROTOCOL_ERROR_BAD_ARGS);
    CHECK(protocol_error_from_result(PROTOCOL_ERR_NOMEM) == PROTOCOL_ERROR_INTERNAL);
    CHECK(protocol_error_from_result(12345) == PROTOCOL_ERROR_INTERNAL);
    return 0;
}

static int test_commands(void)
{
    protocol_message *got = NULL;

    /* hello z kompletem pól */
    protocol_message msg = {.kind = PROTOCOL_MSG_COMMAND};
    protocol_command *c = &msg.u.command;
    c->id = 1;
    c->cmd = PROTOCOL_CMD_HELLO;
    c->protocol = PROTOCOL_VERSION;
    c->role = PROTOCOL_ROLE_TRANSIENT;
    c->has_events = true;
    c->events = true;
    c->client = "apollonctl";
    CHECK(roundtrip(&msg, &got) == 0);
    CHECK(got->u.command.id == 1);
    CHECK(got->u.command.cmd == PROTOCOL_CMD_HELLO);
    CHECK(got->u.command.protocol == PROTOCOL_VERSION);
    CHECK(got->u.command.role == PROTOCOL_ROLE_TRANSIENT);
    CHECK(got->u.command.has_events && got->u.command.events);
    CHECK(strcmp(got->u.command.client, "apollonctl") == 0);
    protocol_message_free(got);

    /* hello bez pól opcjonalnych */
    c->role = PROTOCOL_ROLE_PERSISTENT;
    c->has_events = false;
    c->client = NULL;
    CHECK(roundtrip(&msg, &got) == 0);
    CHECK(got->u.command.role == PROTOCOL_ROLE_PERSISTENT);
    CHECK(!got->u.command.has_events);
    CHECK(got->u.command.client == NULL);
    protocol_message_free(got);

    /* polecenia bez argumentów */
    const protocol_cmd plain[] = {
        PROTOCOL_CMD_PLAY,        PROTOCOL_CMD_PAUSE,  PROTOCOL_CMD_RESUME,
        PROTOCOL_CMD_STOP,        PROTOCOL_CMD_NEXT,   PROTOCOL_CMD_PREV,
        PROTOCOL_CMD_QUEUE_CLEAR, PROTOCOL_CMD_STATUS, PROTOCOL_CMD_QUIT,
    };
    for (size_t i = 0; i < G_N_ELEMENTS(plain); i++) {
        protocol_message m = {.kind = PROTOCOL_MSG_COMMAND};
        m.u.command.id = (int64_t)(100 + i);
        m.u.command.cmd = plain[i];
        CHECK(roundtrip(&m, &got) == 0);
        CHECK(got->u.command.id == (int64_t)(100 + i));
        CHECK(got->u.command.cmd == plain[i]);
        CHECK(!got->u.command.has_index);
        protocol_message_free(got);
    }

    /* play z indeksem */
    protocol_message play = {.kind = PROTOCOL_MSG_COMMAND};
    play.u.command.id = 0;
    play.u.command.cmd = PROTOCOL_CMD_PLAY;
    play.u.command.has_index = true;
    play.u.command.index = 7;
    CHECK(roundtrip(&play, &got) == 0);
    CHECK(got->u.command.id == 0);
    CHECK(got->u.command.has_index && got->u.command.index == 7);
    protocol_message_free(got);

    /* seek, także z największym id */
    protocol_message seek = {.kind = PROTOCOL_MSG_COMMAND};
    seek.u.command.id = PROTOCOL_MAX_ID;
    seek.u.command.cmd = PROTOCOL_CMD_SEEK;
    seek.u.command.position_ms = 61500;
    CHECK(roundtrip(&seek, &got) == 0);
    CHECK(got->u.command.id == PROTOCOL_MAX_ID);
    CHECK(got->u.command.position_ms == 61500);
    protocol_message_free(got);

    /* set_volume na obu końcach zakresu */
    const int volumes[] = {0, 37, 100};
    for (size_t i = 0; i < G_N_ELEMENTS(volumes); i++) {
        protocol_message vol = {.kind = PROTOCOL_MSG_COMMAND};
        vol.u.command.id = 5;
        vol.u.command.cmd = PROTOCOL_CMD_SET_VOLUME;
        vol.u.command.volume = volumes[i];
        CHECK(roundtrip(&vol, &got) == 0);
        CHECK(got->u.command.cmd == PROTOCOL_CMD_SET_VOLUME);
        CHECK(got->u.command.volume == volumes[i]);
        protocol_message_free(got);
    }

    /* queue_add: URI z polskimi znakami, cyrylicą i japońskim wracają bajt w bajt */
    const char *uris[] = {URI_PL, URI_RU, URI_JA};
    protocol_message add = {.kind = PROTOCOL_MSG_COMMAND};
    add.u.command.id = 6;
    add.u.command.cmd = PROTOCOL_CMD_QUEUE_ADD;
    add.u.command.uris = (char **)uris;
    add.u.command.uri_count = G_N_ELEMENTS(uris);
    CHECK(roundtrip(&add, &got) == 0);
    CHECK(got->u.command.uri_count == G_N_ELEMENTS(uris));
    for (size_t i = 0; i < G_N_ELEMENTS(uris); i++)
        CHECK(strcmp(got->u.command.uris[i], uris[i]) == 0);
    CHECK(got->u.command.uris[G_N_ELEMENTS(uris)] == NULL);
    protocol_message_free(got);

    /* Znaki nie są zamieniane na \uXXXX ani ukośniki na \/ . */
    char *line = NULL;
    CHECK(protocol_serialize(&add, &line, NULL) == PROTOCOL_OK);
    CHECK(strstr(line, "\"" URI_PL "\"") != NULL);
    g_free(line);
    return 0;
}

static int test_responses(void)
{
    protocol_message *got = NULL;
    protocol_track track = sample_track();

    /* ok bez wyniku */
    protocol_message none = {.kind = PROTOCOL_MSG_RESPONSE};
    none.u.response.has_id = true;
    none.u.response.id = 3;
    none.u.response.ok = true;
    none.u.response.result = PROTOCOL_RESULT_NONE;
    CHECK(roundtrip(&none, &got) == 0);
    CHECK(got->u.response.has_id && got->u.response.id == 3);
    CHECK(got->u.response.ok);
    CHECK(got->u.response.result == PROTOCOL_RESULT_NONE);
    protocol_message_free(got);

    /* wynik hello */
    protocol_message hello = {.kind = PROTOCOL_MSG_RESPONSE};
    hello.u.response.has_id = true;
    hello.u.response.id = 1;
    hello.u.response.ok = true;
    hello.u.response.result = PROTOCOL_RESULT_HELLO;
    hello.u.response.protocol = PROTOCOL_VERSION;
    hello.u.response.server = "0.1.0";
    hello.u.response.events = true;
    CHECK(roundtrip(&hello, &got) == 0);
    CHECK(got->u.response.result == PROTOCOL_RESULT_HELLO);
    CHECK(got->u.response.protocol == PROTOCOL_VERSION);
    CHECK(strcmp(got->u.response.server, "0.1.0") == 0);
    CHECK(got->u.response.events);
    protocol_message_free(got);

    /* wynik status z utworem */
    protocol_message status = {.kind = PROTOCOL_MSG_RESPONSE};
    protocol_response *r = &status.u.response;
    r->has_id = true;
    r->id = 13;
    r->ok = true;
    r->result = PROTOCOL_RESULT_STATUS;
    r->state = PROTOCOL_STATE_PLAYING;
    r->position_ms = 61500;
    r->volume = 80;
    r->shuffle = true;
    r->repeat = PROTOCOL_REPEAT_ONE;
    r->queue_index = 0;
    r->queue_length = 2;
    r->has_track = true;
    r->track = track;
    CHECK(roundtrip(&status, &got) == 0);
    CHECK(got->u.response.result == PROTOCOL_RESULT_STATUS);
    CHECK(got->u.response.state == PROTOCOL_STATE_PLAYING);
    CHECK(got->u.response.position_ms == 61500);
    CHECK(got->u.response.volume == 80);
    CHECK(got->u.response.shuffle && got->u.response.repeat == PROTOCOL_REPEAT_ONE);
    CHECK(got->u.response.queue_index == 0);
    CHECK(got->u.response.queue_length == 2);
    CHECK(got->u.response.has_track);
    CHECK(check_track(&got->u.response.track, &track) == 0);
    protocol_message_free(got);

    /* wynik status bez utworu */
    r->state = PROTOCOL_STATE_STOPPED;
    r->position_ms = 0;
    r->volume = 100;
    r->queue_index = -1;
    r->queue_length = 0;
    r->has_track = false;
    CHECK(roundtrip(&status, &got) == 0);
    CHECK(got->u.response.state == PROTOCOL_STATE_STOPPED);
    CHECK(got->u.response.volume == 100);
    CHECK(got->u.response.queue_index == -1);
    CHECK(!got->u.response.has_track);
    protocol_message_free(got);

    /* wynik queue_add */
    protocol_message added = {.kind = PROTOCOL_MSG_RESPONSE};
    added.u.response.has_id = true;
    added.u.response.id = 2;
    added.u.response.ok = true;
    added.u.response.result = PROTOCOL_RESULT_QUEUE_ADD;
    added.u.response.added = 250;
    CHECK(roundtrip(&added, &got) == 0);
    CHECK(got->u.response.result == PROTOCOL_RESULT_QUEUE_ADD);
    CHECK(got->u.response.added == 250);
    protocol_message_free(got);

    /* każdy kod błędu, z id i z "id":null */
    for (int code = 0; code < PROTOCOL_ERROR_COUNT; code++) {
        for (int with_id = 0; with_id < 2; with_id++) {
            protocol_message err = {.kind = PROTOCOL_MSG_RESPONSE};
            err.u.response.has_id = with_id != 0;
            err.u.response.id = 9;
            err.u.response.ok = false;
            err.u.response.error = (protocol_error_code)code;
            err.u.response.error_message = "zażółć \"gęślą\"\njaźń";
            CHECK(roundtrip(&err, &got) == 0);
            CHECK(!got->u.response.ok);
            CHECK(got->u.response.has_id == (with_id != 0));
            CHECK(!got->u.response.has_id || got->u.response.id == 9);
            CHECK(got->u.response.error == (protocol_error_code)code);
            CHECK(strcmp(got->u.response.error_message, "zażółć \"gęślą\"\njaźń") == 0);
            protocol_message_free(got);
        }
    }
    return 0;
}

static int test_events(void)
{
    protocol_message *got = NULL;
    protocol_track track = sample_track();

    for (int state = 0; state < PROTOCOL_STATE_COUNT; state++) {
        protocol_message ev = {.kind = PROTOCOL_MSG_EVENT};
        ev.u.event.type = PROTOCOL_EVENT_STATE_CHANGED;
        ev.u.event.state = (protocol_state)state;
        CHECK(roundtrip(&ev, &got) == 0);
        CHECK(got->u.event.type == PROTOCOL_EVENT_STATE_CHANGED);
        CHECK(got->u.event.state == (protocol_state)state);
        protocol_message_free(got);
    }

    protocol_message changed = {.kind = PROTOCOL_MSG_EVENT};
    changed.u.event.type = PROTOCOL_EVENT_TRACK_CHANGED;
    changed.u.event.queue_index = 4;
    changed.u.event.has_track = true;
    changed.u.event.track = track;
    CHECK(roundtrip(&changed, &got) == 0);
    CHECK(got->u.event.type == PROTOCOL_EVENT_TRACK_CHANGED);
    CHECK(got->u.event.queue_index == 4);
    CHECK(got->u.event.has_track);
    CHECK(check_track(&got->u.event.track, &track) == 0);
    protocol_message_free(got);

    changed.u.event.queue_index = -1;
    changed.u.event.has_track = false;
    CHECK(roundtrip(&changed, &got) == 0);
    CHECK(got->u.event.queue_index == -1);
    CHECK(!got->u.event.has_track);
    protocol_message_free(got);

    protocol_message pos = {.kind = PROTOCOL_MSG_EVENT};
    pos.u.event.type = PROTOCOL_EVENT_POSITION;
    pos.u.event.position_ms = 61750;
    pos.u.event.duration_ms = -1;
    CHECK(roundtrip(&pos, &got) == 0);
    CHECK(got->u.event.type == PROTOCOL_EVENT_POSITION);
    CHECK(got->u.event.position_ms == 61750);
    CHECK(got->u.event.duration_ms == -1);
    protocol_message_free(got);

    protocol_message vol = {.kind = PROTOCOL_MSG_EVENT};
    vol.u.event.type = PROTOCOL_EVENT_VOLUME_CHANGED;
    vol.u.event.volume = 80;
    CHECK(roundtrip(&vol, &got) == 0);
    CHECK(got->u.event.type == PROTOCOL_EVENT_VOLUME_CHANGED);
    CHECK(got->u.event.volume == 80);
    protocol_message_free(got);
    return 0;
}

/* Polecenia, wyniki i zdarzenia biblioteki poza przykładami z dokumentu. */
static int test_library_messages(void)
{
    protocol_message *got = NULL;
    char *line = NULL;

    /* path jest wymagany, niepusty i napisem. */
    CHECK(parse_str("{\"id\":1,\"cmd\":\"library_add_folder\"}", &got) == PROTOCOL_ERR_ARGS);
    CHECK(parse_str("{\"id\":1,\"cmd\":\"library_add_folder\",\"args\":{\"path\":\"\"}}", &got) ==
          PROTOCOL_ERR_ARGS);
    CHECK(parse_str("{\"id\":1,\"cmd\":\"library_remove_folder\",\"args\":{\"path\":5}}", &got) ==
          PROTOCOL_ERR_ARGS);
    CHECK(parse_str("{\"id\":1,\"cmd\":\"library_add_folder\",\"args\":{\"path\":\"a\\u0000b\"}}",
                    &got) == PROTOCOL_ERR_ARGS);
    CHECK(parse_str("{\"id\":1,\"cmd\":\"library_remove_folder\",\"args\":{\"path\":\"D:/ż\"}}",
                    &got) == PROTOCOL_OK);
    CHECK(got->u.command.cmd == PROTOCOL_CMD_LIBRARY_REMOVE_FOLDER);
    CHECK(strcmp(got->u.command.path, "D:/ż") == 0);
    protocol_message_free(got);
    got = NULL;

    /* Pusta lista folderów to też wynik library_folders. */
    protocol_message empty = {.kind = PROTOCOL_MSG_RESPONSE};
    empty.u.response.has_id = true;
    empty.u.response.id = 3;
    empty.u.response.ok = true;
    empty.u.response.result = PROTOCOL_RESULT_FOLDERS;
    CHECK(protocol_serialize(&empty, &line, NULL) == PROTOCOL_OK);
    CHECK(strcmp(line, "{\"id\":3,\"ok\":true,\"result\":{\"folders\":[]}}\n") == 0);
    g_free(line);
    line = NULL;
    CHECK(roundtrip(&empty, &got) == 0);
    CHECK(got->u.response.result == PROTOCOL_RESULT_FOLDERS && got->u.response.folder_count == 0);
    protocol_message_free(got);
    got = NULL;

    /* Kilka folderów w obie strony. */
    protocol_folder list[2] = {
        {.id = 1, .path = "C:/A", .scanned_at = 0, .tracks = 0},
        {.id = 2, .path = "D:/Łąka", .scanned_at = 1765300000, .tracks = 12},
    };
    protocol_message folders = empty;
    folders.u.response.folders = list;
    folders.u.response.folder_count = 2;
    CHECK(roundtrip(&folders, &got) == 0);
    CHECK(got->u.response.folder_count == 2);
    CHECK(got->u.response.folders[0].scanned_at == 0 && got->u.response.folders[0].id == 1);
    CHECK(strcmp(got->u.response.folders[1].path, "D:/Łąka") == 0);
    CHECK(got->u.response.folders[1].tracks == 12);
    protocol_message_free(got);
    got = NULL;

    /* Złe wartości nie wychodzą: folder bez id, ścieżki, ujemne liczniki. */
    list[0].id = 0;
    CHECK(protocol_serialize(&folders, &line, NULL) == PROTOCOL_ERR_INVAL);
    list[0].id = 1;
    list[1].path = NULL;
    CHECK(protocol_serialize(&folders, &line, NULL) == PROTOCOL_ERR_INVAL);
    folders.u.response.folders = NULL;
    CHECK(protocol_serialize(&folders, &line, NULL) == PROTOCOL_ERR_INVAL);

    protocol_message finished = {.kind = PROTOCOL_MSG_EVENT};
    finished.u.event.type = PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED;
    finished.u.event.scan = (protocol_scan){
        .scan_id = 9, .total = 5, .scanned = 2, .changed = 1, .failed = 1, .cancelled = true};
    CHECK(roundtrip(&finished, &got) == 0);
    CHECK(got->u.event.scan.scan_id == 9 && got->u.event.scan.cancelled);
    CHECK(got->u.event.scan.failed == 1 && got->u.event.scan.scanned == 2);
    protocol_message_free(got);
    got = NULL;
    finished.u.event.scan.removed = -1;
    CHECK(protocol_serialize(&finished, &line, NULL) == PROTOCOL_ERR_INVAL);
    finished.u.event.scan.removed = 0;
    finished.u.event.scan.scan_id = 0;
    CHECK(protocol_serialize(&finished, &line, NULL) == PROTOCOL_ERR_INVAL);

    /* finished bez failed/cancelled to nie wiadomość protokołu; progress ich nie ma. */
    CHECK(parse_str("{\"event\":\"library_scan_finished\",\"scan_id\":1,\"total\":0,"
                    "\"scanned\":0,\"changed\":0,\"removed\":0}",
                    &got) == PROTOCOL_ERR_MESSAGE);
    CHECK(parse_str("{\"event\":\"library_scan_progress\",\"scan_id\":1,\"total\":0,"
                    "\"scanned\":0,\"changed\":0,\"removed\":0}",
                    &got) == PROTOCOL_OK);
    CHECK(got->u.event.type == PROTOCOL_EVENT_LIBRARY_SCAN_PROGRESS);
    protocol_message_free(got);
    got = NULL;

    /* Wynik library_scan z id spoza zakresu. */
    CHECK(parse_str("{\"id\":1,\"ok\":true,\"result\":{\"scan_id\":0}}", &got) ==
          PROTOCOL_ERR_MESSAGE);
    CHECK(parse_str("{\"id\":1,\"ok\":true,\"result\":{\"folder\":[]}}", &got) ==
          PROTOCOL_ERR_MESSAGE);
    return 0;
}

static int test_queue_list(void)
{
    protocol_message *got = NULL;
    char *line = NULL;

    /* Bez argumentów: domyślna strona od początku. */
    CHECK(parse_str("{\"id\":1,\"cmd\":\"queue_list\"}", &got) == PROTOCOL_OK);
    CHECK(got->u.command.cmd == PROTOCOL_CMD_QUEUE_LIST);
    CHECK(got->u.command.offset == 0 && got->u.command.limit == PROTOCOL_QUEUE_LIST_DEFAULT);
    protocol_message_free(got);
    got = NULL;
    CHECK(parse_str("{\"id\":1,\"cmd\":\"queue_list\",\"args\":{\"offset\":7,\"limit\":500}}",
                    &got) == PROTOCOL_OK);
    CHECK(got->u.command.offset == 7 && got->u.command.limit == 500);
    protocol_message_free(got);
    got = NULL;

    static const char *const bad[] = {
        "{\"id\":1,\"cmd\":\"queue_list\",\"args\":{\"offset\":-1}}",
        "{\"id\":1,\"cmd\":\"queue_list\",\"args\":{\"limit\":0}}",
        "{\"id\":1,\"cmd\":\"queue_list\",\"args\":{\"limit\":501}}",
        "{\"id\":1,\"cmd\":\"queue_list\",\"args\":{\"limit\":\"5\"}}",
        "{\"id\":1,\"cmd\":\"queue_list\",\"args\":{\"offset\":1.5}}",
        "{\"id\":1,\"cmd\":\"queue_list\",\"args\":{\"offset\":null}}",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(bad); i++)
        CHECK(parse_str(bad[i], &got) == PROTOCOL_ERR_ARGS);

    /* Pusta strona. */
    protocol_message page = {.kind = PROTOCOL_MSG_RESPONSE};
    page.u.response.has_id = true;
    page.u.response.id = 2;
    page.u.response.ok = true;
    page.u.response.result = PROTOCOL_RESULT_QUEUE_LIST;
    page.u.response.queue_index = -1;
    CHECK(protocol_serialize(&page, &line, NULL) == PROTOCOL_OK);
    CHECK(strcmp(line, "{\"id\":2,\"ok\":true,\"result\":{\"queue_version\":0,\"queue_length\":0,"
                       "\"queue_index\":-1,\"offset\":0,\"items\":[]}}\n") == 0);
    g_free(line);
    line = NULL;

    /* Elementy z tagami i bez, w obie strony. */
    protocol_queue_item items[2] = {
        {.uri = URI_PL, .title = "Żółw", .artist = "Pasmo", .album = NULL, .duration_ms = 5},
        {.uri = URI_JA, .duration_ms = -1},
    };
    page.u.response.items = items;
    page.u.response.item_count = 2;
    page.u.response.queue_length = 9;
    page.u.response.list_offset = 7;
    page.u.response.queue_version = 4;
    CHECK(roundtrip(&page, &got) == 0);
    const protocol_response *r = &got->u.response;
    CHECK(r->result == PROTOCOL_RESULT_QUEUE_LIST && r->item_count == 2);
    CHECK(r->queue_length == 9 && r->list_offset == 7 && r->queue_version == 4);
    CHECK(strcmp(r->items[0].title, "Żółw") == 0 && r->items[0].album == NULL);
    CHECK(r->items[1].title == NULL && r->items[1].duration_ms == -1);
    CHECK(strcmp(r->items[1].uri, URI_JA) == 0);
    protocol_message_free(got);
    got = NULL;

    /* Złe elementy nie wychodzą i nie wchodzą. */
    items[1].uri = "bez-schematu";
    CHECK(protocol_serialize(&page, &line, NULL) == PROTOCOL_ERR_INVAL);
    items[1].uri = URI_JA;
    items[1].duration_ms = -2;
    CHECK(protocol_serialize(&page, &line, NULL) == PROTOCOL_ERR_INVAL);
    items[1].duration_ms = -1;
    CHECK(parse_str("{\"id\":1,\"ok\":true,\"result\":{\"queue_version\":0,\"queue_length\":1,"
                    "\"queue_index\":0,\"offset\":0,\"items\":[{\"uri\":\"local:a\",\"title\":5,"
                    "\"artist\":null,\"album\":null,\"duration_ms\":-1}]}}",
                    &got) == PROTOCOL_ERR_MESSAGE);
    CHECK(parse_str("{\"id\":1,\"ok\":true,\"result\":{\"queue_version\":0,\"queue_length\":1,"
                    "\"queue_index\":0,\"offset\":0,\"items\":{}}}",
                    &got) == PROTOCOL_ERR_MESSAGE);

    /* Zdarzenie. */
    protocol_message ev = {.kind = PROTOCOL_MSG_EVENT};
    ev.u.event.type = PROTOCOL_EVENT_QUEUE_CHANGED;
    ev.u.event.queue_version = 12;
    ev.u.event.queue_length = 3;
    CHECK(roundtrip(&ev, &got) == 0);
    CHECK(got->u.event.queue_version == 12 && got->u.event.queue_length == 3);
    protocol_message_free(got);
    got = NULL;
    ev.u.event.queue_length = -1;
    CHECK(protocol_serialize(&ev, &line, NULL) == PROTOCOL_ERR_INVAL);
    CHECK(parse_str("{\"event\":\"queue_changed\",\"queue_version\":1}", &got) ==
          PROTOCOL_ERR_MESSAGE);

    /* Przycinanie strony: oszacowanie nie jest mniejsze niż prawdziwy zapis. */
    char *title = g_strnfill(4096, 'a');
    title[10] = '"';
    title[11] = '\n';
    protocol_queue_item big[3];
    for (int i = 0; i < 3; i++)
        big[i] = (protocol_queue_item){
            .uri = g_strdup(URI_PL), .title = g_strdup(title), .duration_ms = 1000};
    protocol_message trimmed = page;
    trimmed.u.response.items = g_memdup2(big, sizeof(big));
    trimmed.u.response.item_count = 3;
    const size_t one = protocol_queue_item_json_size(&big[0]);
    CHECK(protocol_serialize(&trimmed, &line, NULL) == PROTOCOL_OK);
    const size_t base = strlen("{\"id\":2,\"ok\":true,\"result\":{\"queue_version\":4,"
                               "\"queue_length\":9,\"queue_index\":-1,\"offset\":7,"
                               "\"items\":[]}}\n");
    CHECK(strlen(line) - base <= 3 * one);
    g_free(line);
    line = NULL;
    protocol_queue_trim(&trimmed.u.response, 2 * one + one / 2);
    CHECK(trimmed.u.response.item_count == 2);
    protocol_queue_trim(&trimmed.u.response, 1); /* pierwszy zostaje zawsze */
    CHECK(trimmed.u.response.item_count == 1);
    CHECK(strcmp(trimmed.u.response.items[0].title, title) == 0);
    protocol_response_clear(&trimmed.u.response);
    CHECK(trimmed.u.response.items == NULL && trimmed.u.response.item_count == 0);
    g_free(title);
    return 0;
}

/* Rola mówi o cyklu życia demona, "events" o subskrypcji — niezależnie od siebie. */
static int test_hello_events(void)
{
    static const struct {
        const char *args;
        protocol_role role;
        bool has_events;
        bool wants;
    } cases[] = {
        {"\"role\":\"persistent\"", PROTOCOL_ROLE_PERSISTENT, false, true},
        {"\"role\":\"transient\"", PROTOCOL_ROLE_TRANSIENT, false, false},
        {"\"role\":\"persistent\",\"events\":true", PROTOCOL_ROLE_PERSISTENT, true, true},
        {"\"role\":\"persistent\",\"events\":false", PROTOCOL_ROLE_PERSISTENT, true, false},
        {"\"role\":\"transient\",\"events\":true", PROTOCOL_ROLE_TRANSIENT, true, true},
        {"\"role\":\"transient\",\"events\":false", PROTOCOL_ROLE_TRANSIENT, true, false},
    };

    for (size_t i = 0; i < G_N_ELEMENTS(cases); i++) {
        char *line = g_strdup_printf("{\"id\":1,\"cmd\":\"hello\",\"args\":{\"protocol\":1,%s}}",
                                     cases[i].args);
        protocol_message *msg = NULL;
        CHECK(parse_str(line, &msg) == PROTOCOL_OK);
        CHECK(msg->u.command.role == cases[i].role);
        CHECK(msg->u.command.has_events == cases[i].has_events);
        CHECK(protocol_hello_wants_events(&msg->u.command) == cases[i].wants);

        /* Po przejściu przez serializację znaczenie zostaje to samo. */
        protocol_message *again = NULL;
        CHECK(roundtrip(msg, &again) == 0);
        CHECK(again->u.command.role == cases[i].role);
        CHECK(protocol_hello_wants_events(&again->u.command) == cases[i].wants);

        protocol_message_free(again);
        protocol_message_free(msg);
        g_free(line);
    }

    CHECK(!protocol_hello_wants_events(NULL));
    return 0;
}

/*
 * Przykłady z docs/PROTOCOL.md, dosłownie. Każdy musi się sparsować, a ponowna
 * serializacja musi dać dokładnie ten sam tekst — dokument i kod nie mogą się
 * rozjechać.
 */
static const char *const doc_examples[] = {
    "{\"id\":1,\"cmd\":\"hello\",\"args\":{\"protocol\":1,\"role\":\"persistent\",\"client\":"
    "\"apollon\"}}",
    "{\"id\":1,\"ok\":true,\"result\":{\"protocol\":1,\"server\":\"0.1.0\",\"events\":true}}",
    "{\"id\":1,\"cmd\":\"hello\",\"args\":{\"protocol\":1,\"role\":\"transient\",\"events\":true}}",
    "{\"id\":2,\"cmd\":\"queue_add\",\"args\":{\"uris\":[\"local:C:/Muzyka/Łąka/"
    "żółw.flac\",\"local:C:/Muzyka/b.mp3\"]}}",
    "{\"id\":2,\"ok\":true,\"result\":{\"added\":2}}",
    "{\"id\":3,\"cmd\":\"play\"}",
    "{\"id\":3,\"ok\":true}",
    "{\"id\":4,\"cmd\":\"play\",\"args\":{\"index\":1}}",
    "{\"id\":5,\"cmd\":\"seek\",\"args\":{\"position_ms\":61500}}",
    "{\"id\":6,\"cmd\":\"set_volume\",\"args\":{\"volume\":80}}",
    "{\"id\":47,\"cmd\":\"set_shuffle\",\"args\":{\"enabled\":true}}",
    "{\"id\":48,\"cmd\":\"set_repeat\",\"args\":{\"mode\":\"all\"}}",
    "{\"id\":69,\"cmd\":\"queue_replace\",\"args\":{\"uris\":[\"local:C:/Muzyka/Łąka/"
    "żółw.flac\",\"local:C:/Muzyka/b.mp3\"],\"play_index\":0,\"random_start\":true}}",
    "{\"id\":49,\"cmd\":\"queue_replace\",\"args\":{\"uris\":[\"local:C:/Muzyka/Łąka/"
    "żółw.flac\",\"local:C:/Muzyka/b.mp3\"],\"play_index\":1,\"shuffle\":true}}",
    "{\"id\":50,\"cmd\":\"queue_insert\",\"args\":{\"uris\":[\"local:C:/Muzyka/"
    "b.mp3\"],\"position\":2,\"mix\":true}}",
    "{\"event\":\"modes_changed\",\"shuffle\":true,\"repeat\":\"one\"}",
    "{\"id\":70,\"cmd\":\"sleep_set\",\"args\":{\"mode\":\"minutes\",\"minutes\":30}}",
    "{\"id\":71,\"cmd\":\"sleep_set\",\"args\":{\"mode\":\"end_of_track\"}}",
    "{\"id\":72,\"cmd\":\"sleep_cancel\"}",
    "{\"event\":\"sleep_changed\",\"sleep\":{\"mode\":\"minutes\",\"minutes\":30,\"remaining_ms\":"
    "1800000},\"fired\":false}",
    "{\"event\":\"sleep_changed\",\"sleep\":{\"mode\":\"end_of_track\"},\"fired\":false}",
    "{\"event\":\"sleep_changed\",\"sleep\":null,\"fired\":true}",
    "{\"id\":80,\"cmd\":\"tagger_identify\"}",
    "{\"id\":80,\"ok\":true,\"result\":{\"files\":12}}",
    "{\"id\":81,\"cmd\":\"tagger_identify\",\"args\":{\"uris\":[\"local:C:/Muzyka/"
    "track1.mp3\"],\"offline\":true}}",
    "{\"id\":82,\"cmd\":\"tagger_cancel\"}",
    "{\"id\":83,\"cmd\":\"tagger_status\"}",
    "{\"id\":83,\"ok\":true,\"result\":{\"tagger\":{\"running\":true,\"done\":5,\"total\":12,\"app_"
    "key\":true,\"user_key\":false,\"waiting\":1,\"undo_files\":8,\"undo_at\":1798640000}}}",
    "{\"id\":84,\"cmd\":\"tagger_decide\",\"args\":{\"items\":[{\"uri\":\"local:C:/Muzyka/"
    "track1.mp3\",\"decision\":\"accept\",\"tags\":{\"artist\":\"Zażółć\",\"title\":\"Gęśl\","
    "\"album\":null,\"album_artist\":null,\"track_no\":3,\"track_total\":null,\"disc_no\":null,"
    "\"disc_total\":null,\"year\":1997}},{\"uri\":\"local:C:/Muzyka/"
    "b.mp3\",\"decision\":\"reject\"}],\"batch\":1798640000123456}}",
    "{\"id\":84,\"ok\":true,\"result\":{\"decided\":2,\"skipped\":0}}",
    "{\"id\":85,\"cmd\":\"tagger_set_user_key\",\"args\":{\"key\":\"\"}}",
    "{\"id\":86,\"cmd\":\"tagger_undo\"}",
    "{\"id\":86,\"ok\":true,\"result\":{\"files\":8}}",
    "{\"event\":\"untagged_found\",\"count\":12}",
    "{\"event\":\"tagger_progress\",\"done\":5,\"total\":12}",
    "{\"event\":\"tagger_finished\",\"identified\":9,\"unrecognized\":2,\"skipped\":1,\"cloud\":0,"
    "\"reason\":"
    "\"done\"}",
    "{\"event\":\"tagger_write_progress\",\"done\":3,\"total\":8}",
    "{\"event\":\"tagger_write_finished\",\"undo\":false,\"written\":6,\"library_only\":0,"
    "\"waiting\":1,"
    "\"skipped\":1,\"reason\":\"changed\"}",
    "{\"event\":\"proposals_changed\",\"version\":3}",
    "{\"id\":7,\"cmd\":\"pause\"}",
    "{\"id\":8,\"cmd\":\"resume\"}",
    "{\"id\":9,\"cmd\":\"next\"}",
    "{\"id\":10,\"cmd\":\"prev\"}",
    "{\"id\":11,\"cmd\":\"stop\"}",
    "{\"id\":12,\"cmd\":\"queue_clear\"}",
    "{\"id\":15,\"cmd\":\"queue_replace\",\"args\":{\"uris\":[\"local:C:/Muzyka/Łąka/"
    "żółw.flac\",\"local:C:/Muzyka/b.mp3\"],\"play_index\":0}}",
    "{\"id\":15,\"ok\":true,\"result\":{\"added\":2}}",
    "{\"id\":13,\"cmd\":\"status\"}",
    "{\"id\":14,\"cmd\":\"quit\"}",
    "{\"id\":16,\"cmd\":\"queue_list\",\"args\":{\"offset\":0,\"limit\":100}}",
    "{\"id\":16,\"ok\":true,\"result\":{\"queue_version\":3,\"queue_length\":2,\"queue_index\":0,"
    "\"offset\":0,\"items\":[{\"uri\":\"local:C:/Muzyka/Łąka/żółw.flac\",\"title\":\"Żółw\","
    "\"artist\":\"Pasmo\",\"album\":\"Łąka\",\"duration_ms\":215000,\"next\":false},{\"uri\":"
    "\"local:C:/Muzyka/b.mp3\",\"title\":null,\"artist\":null,\"album\":null,\"duration_ms\":-1,"
    "\"next\":true}]}}",
    "{\"id\":13,\"ok\":true,\"result\":{\"state\":\"playing\",\"position_ms\":61500,\"volume\":80,"
    "\"shuffle\":true,\"repeat\":\"all\",\"sleep\":null,"
    "\"queue_index\":0,\"queue_length\":2,\"track\":{\"uri\":\"local:C:/Muzyka/Łąka/"
    "żółw.flac\",\"duration_ms\":215000,\"sample_rate\":44100,\"channels\":2,\"bits_per_sample\":"
    "16,\"codec\":\"flac\",\"replaygain_db\":-6.5,\"replaygain_mode\":\"album\"}}}",
    "{\"id\":13,\"ok\":true,\"result\":{\"state\":\"stopped\",\"position_ms\":0,\"volume\":100,"
    "\"shuffle\":false,\"repeat\":\"off\",\"sleep\":null,"
    "\"queue_index\":-1,\"queue_length\":0,\"track\":null}}",
    "{\"id\":20,\"cmd\":\"library_add_folder\",\"args\":{\"path\":\"C:/Muzyka/Łąka\"}}",
    "{\"id\":20,\"ok\":true,\"result\":{\"folder\":{\"id\":1,\"path\":\"C:/Muzyka/Łąka\","
    "\"scanned_at\":null,\"tracks\":0}}}",
    "{\"id\":21,\"ok\":false,\"error\":{\"code\":\"conflict\",\"message\":\"folder pokrywa się "
    "z już dodanym: C:/Muzyka/Łąka\"}}",
    "{\"id\":22,\"cmd\":\"library_folders\"}",
    "{\"id\":22,\"ok\":true,\"result\":{\"folders\":[{\"id\":1,\"path\":\"C:/Muzyka/Łąka\","
    "\"scanned_at\":1765300000,\"tracks\":10023}]}}",
    "{\"id\":23,\"cmd\":\"library_scan\"}",
    "{\"id\":23,\"ok\":true,\"result\":{\"scan_id\":7}}",
    "{\"id\":24,\"cmd\":\"library_remove_folder\",\"args\":{\"path\":\"C:/Muzyka/Łąka\"}}",
    "{\"id\":25,\"cmd\":\"library_scan_cancel\"}",
    "{\"id\":87,\"cmd\":\"client_handover\"}",
    "{\"event\":\"state_changed\",\"state\":\"paused\"}",
    "{\"event\":\"track_changed\",\"queue_index\":1,\"track\":{\"uri\":\"local:C:/Muzyka/"
    "b.mp3\",\"duration_ms\":-1,\"sample_rate\":48000,\"channels\":2,\"bits_per_sample\":0,"
    "\"codec\":\"mp3\",\"replaygain_db\":0.0,\"replaygain_mode\":null}}",
    "{\"event\":\"replaygain_changed\",\"replaygain_db\":-4.25,\"replaygain_mode\":\"track\"}",
    "{\"event\":\"replaygain_changed\",\"replaygain_db\":null,\"replaygain_mode\":null}",
    "{\"event\":\"track_changed\",\"queue_index\":-1,\"track\":null}",
    "{\"event\":\"position\",\"position_ms\":61750,\"duration_ms\":215000}",
    "{\"event\":\"volume_changed\",\"volume\":80}",
    "{\"event\":\"library_scan_progress\",\"scan_id\":7,\"total\":10023,\"scanned\":4512,"
    "\"changed\":120,\"removed\":3,\"background\":false}",
    "{\"event\":\"library_scan_finished\",\"scan_id\":7,\"total\":10023,\"scanned\":10023,"
    "\"changed\":250,\"removed\":3,\"background\":false,\"failed\":2,\"cancelled\":false}",
    "{\"event\":\"queue_changed\",\"queue_version\":4,\"queue_length\":12}",
    "{\"id\":30,\"cmd\":\"playlist_create\",\"args\":{\"name\":\"Na lato\"}}",
    "{\"id\":30,\"ok\":true,\"result\":{\"playlist_id\":7}}",
    "{\"id\":31,\"cmd\":\"playlist_create\",\"args\":{\"name\":\"Łąka\",\"description\":"
    "\"Spokojne\"}}",
    "{\"id\":32,\"cmd\":\"playlist_rename\",\"args\":{\"id\":7,\"name\":\"Lato 2026\"}}",
    "{\"id\":33,\"cmd\":\"playlist_set_description\",\"args\":{\"id\":7,\"description\":"
    "\"Na drogę\"}}",
    "{\"id\":34,\"cmd\":\"playlist_set_description\",\"args\":{\"id\":7,\"description\":"
    "null}}",
    "{\"id\":35,\"cmd\":\"playlist_add\",\"args\":{\"id\":7,\"uris\":[\"local:C:/Muzyka/Łąka/"
    "żółw.flac\",\"local:C:/Muzyka/b.mp3\"]}}",
    "{\"id\":35,\"ok\":true,\"result\":{\"added\":2}}",
    "{\"id\":36,\"cmd\":\"playlist_add\",\"args\":{\"id\":7,\"uris\":[\"local:C:/Muzyka/"
    "b.mp3\"],\"position\":0}}",
    "{\"id\":37,\"cmd\":\"playlist_move\",\"args\":{\"id\":7,\"item_ids\":[12,15],"
    "\"position\":0}}",
    "{\"id\":38,\"cmd\":\"playlist_remove\",\"args\":{\"id\":7,\"item_ids\":[13]}}",
    "{\"id\":39,\"cmd\":\"playlist_delete\",\"args\":{\"id\":7}}",
    "{\"id\":39,\"ok\":false,\"error\":{\"code\":\"not_found\",\"message\":\"nie ma takiej "
    "playlisty albo pozycji\"}}",
    "{\"id\":40,\"cmd\":\"playlist_set_cover\",\"args\":{\"id\":7,\"path\":\"C:/Zdjęcia/"
    "łąka.jpg\"}}",
    "{\"id\":41,\"cmd\":\"playlist_set_cover\",\"args\":{\"id\":7,\"path\":null}}",
    "{\"event\":\"playlists_changed\",\"playlist_id\":null,\"version\":1}",
    "{\"event\":\"playlists_changed\",\"playlist_id\":7,\"version\":2}",
    "{\"id\":42,\"cmd\":\"like_add\",\"args\":{\"uris\":[\"local:C:/Muzyka/Łąka/żółw.flac\","
    "\"local:C:/Muzyka/b.mp3\"]}}",
    "{\"id\":42,\"ok\":true,\"result\":{\"added\":1}}",
    "{\"id\":43,\"cmd\":\"like_remove\",\"args\":{\"uris\":[\"local:C:/Muzyka/b.mp3\"]}}",
    "{\"event\":\"likes_changed\",\"version\":1}",
    "{\"id\":5,\"cmd\":\"seek\",\"args\":{\"position_ms\":61500}}",
    "{\"id\":50,\"cmd\":\"settings_get\"}",
    "{\"id\":50,\"ok\":true,\"result\":{\"settings\":{\"prev_restart_ms\":3000,\"restore_queue\":"
    "true,\"output_device\":null,\"replaygain\":\"auto\",\"replaygain_preamp_db\":0.0,"
    "\"replaygain_untagged_db\":0.0,\"lyrics_online\":true,\"lyrics_save_lrc\":false,\"library_"
    "watch\":\"watch\",\"library_scan_interval_min\":60,\"tagger_write_files\":true}}}",
    "{\"id\":51,\"cmd\":\"settings_set\",\"args\":{\"key\":\"prev_restart_ms\",\"value\":5000}}",
    "{\"id\":52,\"cmd\":\"settings_set\",\"args\":{\"key\":\"restore_queue\",\"value\":false}}",
    "{\"id\":53,\"cmd\":\"settings_set\",\"args\":{\"key\":\"output_device\",\"value\":\"{0.0.0."
    "00000000}.{a1}\"}}",
    "{\"id\":54,\"cmd\":\"settings_set\",\"args\":{\"key\":\"output_device\",\"value\":null}}",
    "{\"id\":56,\"cmd\":\"settings_set\",\"args\":{\"key\":\"replaygain\",\"value\":"
    "\"album\"}}",
    "{\"id\":57,\"cmd\":\"settings_set\",\"args\":{\"key\":\"replaygain_preamp_db\",\"value\":"
    "1.5}}",
    "{\"id\":58,\"cmd\":\"settings_set\",\"args\":{\"key\":\"replaygain_untagged_db\","
    "\"value\":-8.0}}",
    "{\"id\":59,\"cmd\":\"settings_set\",\"args\":{\"key\":\"lyrics_online\",\"value\":false}}",
    "{\"id\":68,\"cmd\":\"settings_set\",\"args\":{\"key\":\"lyrics_save_lrc\",\"value\":true}}",
    "{\"id\":69,\"cmd\":\"settings_set\",\"args\":{\"key\":\"library_watch\",\"value\":"
    "\"interval\"}}",
    "{\"id\":70,\"cmd\":\"settings_set\",\"args\":{\"key\":\"library_scan_interval_min\",\"value\":"
    "120}}",
    "{\"id\":71,\"cmd\":\"settings_set\",\"args\":{\"key\":\"tagger_write_files\",\"value\":false}"
    "}",
    "{\"id\":55,\"cmd\":\"audio_devices\"}",
    "{\"id\":55,\"ok\":true,\"result\":{\"devices\":[{\"id\":\"{0.0.0.00000000}.{a1}\",\"name\":"
    "\"Słuchawki (USB)\",\"default\":false}]}}",
    "{\"id\":5,\"ok\":false,\"error\":{\"code\":\"bad_args\",\"message\":\"position_ms musi być "
    "liczbą >= 0\"}}",
    "{\"event\":\"settings_changed\",\"settings\":{\"prev_restart_ms\":5000,\"restore_queue\":true,"
    "\"output_device\":null,\"replaygain\":\"auto\",\"replaygain_preamp_db\":0.0,"
    "\"replaygain_untagged_db\":0.0,\"lyrics_online\":true,\"lyrics_save_lrc\":false,\"library_"
    "watch\":\"watch\",\"library_scan_interval_min\":60,\"tagger_write_files\":true},\"device_"
    "lost\":false}",
    "{\"event\":\"lyrics_changed\",\"uri\":\"local:C:/Muzyka/Łąka/żółw.flac\",\"status\":"
    "\"found\"}",
    "{\"id\":40,\"cmd\":\"queue_insert\",\"args\":{\"uris\":[\"local:C:/Muzyka/b.mp3\"],"
    "\"position\":1}}",
    "{\"id\":40,\"ok\":true,\"result\":{\"added\":1}}",
    "{\"id\":41,\"cmd\":\"queue_play_next\",\"args\":{\"uris\":[\"local:C:/Muzyka/Łąka/"
    "żółw.flac\"]}}",
    "{\"id\":42,\"cmd\":\"queue_remove\",\"args\":{\"indices\":[3,0]}}",
    "{\"id\":43,\"cmd\":\"queue_move\",\"args\":{\"from\":4,\"count\":2,\"to\":0}}",
    "{\"id\":43,\"ok\":false,\"error\":{\"code\":\"bad_args\",\"message\":\"blok albo cel "
    "poza kolejką\"}}",
    "{\"id\":60,\"cmd\":\"lyrics_get\",\"args\":{\"uri\":\"local:C:/Muzyka/Łąka/żółw.flac\"}}",
    "{\"id\":60,\"ok\":true,\"result\":{\"source\":\"lrc\",\"synced\":true,\"offset_ms\":500,"
    "\"pending\":false,\"searchable\":false,\"lines\":[{\"time_ms\":11500,\"text\":\"Idzie "
    "żółw\"},{\"time_ms\":15250,\"text\":\"\"}]}}",
    "{\"id\":61,\"ok\":true,\"result\":{\"source\":\"tag\",\"synced\":false,\"offset_ms\":0,"
    "\"pending\":false,\"searchable\":false,\"lines\":[{\"time_ms\":-1,\"text\":\"Idzie żółw\"}]}}",
    "{\"id\":62,\"ok\":true,\"result\":{\"source\":\"none\",\"synced\":false,\"offset_ms\":0,"
    "\"pending\":false,\"searchable\":true,\"lines\":[]}}",
    "{\"id\":63,\"cmd\":\"lyrics_get\",\"args\":{\"uri\":\"local:C:/Muzyka/Łąka/żółw.flac\","
    "\"online\":true}}",
    "{\"id\":63,\"ok\":true,\"result\":{\"source\":\"none\",\"synced\":false,\"offset_ms\":0,"
    "\"pending\":true,\"searchable\":true,\"lines\":[]}}",
    "{\"id\":64,\"ok\":true,\"result\":{\"source\":\"lrclib\",\"synced\":false,\"offset_ms\":0,"
    "\"pending\":false,\"searchable\":false,\"lines\":[{\"time_ms\":-1,\"text\":\"Idzie "
    "żółw\"}]}}",
    "{\"id\":65,\"cmd\":\"lyrics_save\",\"args\":{\"uri\":\"local:C:/Muzyka/Łąka/żółw.flac\"}}",
    "{\"id\":46,\"cmd\":\"queue_insert\",\"args\":{\"uris\":[\"local:C:/Muzyka/b.mp3\"],"
    "\"position\":1,\"next\":true}}",
    "{\"id\":44,\"cmd\":\"queue_remove\",\"args\":{\"from\":1,\"count\":5,\"queue_version\":7}}",
    "{\"id\":45,\"cmd\":\"queue_move\",\"args\":{\"from\":4,\"count\":1,\"to\":2,"
    "\"queue_version\":7}}",
    "{\"id\":45,\"ok\":false,\"error\":{\"code\":\"conflict\",\"message\":\"kolejka się "
    "zmieniła\"}}",
    "{\"id\":5,\"ok\":false,\"error\":{\"code\":\"bad_args\",\"message\":\"position_ms musi być "
    "liczbą >= 0\"}}",
    "{\"id\":null,\"ok\":false,\"error\":{\"code\":\"parse_error\",\"message\":\"niepoprawny "
    "JSON\"}}",
};

static int test_doc_examples(void)
{
    for (size_t i = 0; i < G_N_ELEMENTS(doc_examples); i++) {
        protocol_message *msg = NULL;
        if (parse_str(doc_examples[i], &msg) != PROTOCOL_OK) {
            fprintf(stderr, "przykład %zu nie parsuje się: %s\n", i, doc_examples[i]);
            return 1;
        }

        char *line = NULL;
        size_t len = 0;
        CHECK(protocol_serialize(msg, &line, &len) == PROTOCOL_OK);
        CHECK(len == strlen(doc_examples[i]) + 1);
        if (strncmp(line, doc_examples[i], len - 1) != 0) {
            fprintf(stderr, "przykład %zu po serializacji wygląda inaczej:\n  %s\n  %s", i,
                    doc_examples[i], line);
            return 1;
        }
        g_free(line);
        protocol_message_free(msg);
    }
    return 0;
}

/* playlist_*: pola, wartości domyślne i błędne argumenty. */
static int test_playlist_messages(void)
{
    protocol_message *got = NULL;

    CHECK(parse_str("{\"id\":1,\"cmd\":\"playlist_add\",\"args\":{\"id\":3,\"uris\":"
                    "[\"local:C:/a.flac\"]}}",
                    &got) == PROTOCOL_OK);
    CHECK(got->u.command.cmd == PROTOCOL_CMD_PLAYLIST_ADD && got->u.command.playlist_id == 3 &&
          got->u.command.uri_count == 1 && !got->u.command.has_position);
    protocol_message_free(got);
    got = NULL;
    CHECK(parse_str("{\"id\":1,\"cmd\":\"playlist_move\",\"args\":{\"id\":3,\"item_ids\":"
                    "[5,4,9],\"position\":2}}",
                    &got) == PROTOCOL_OK);
    CHECK(got->u.command.item_id_count == 3 && got->u.command.item_ids[0] == 5 &&
          got->u.command.item_ids[2] == 9 && got->u.command.has_position &&
          got->u.command.position == 2);
    protocol_message_free(got);
    got = NULL;
    /* Opis pominięty przy create: has_description false; null przy set: true i NULL. */
    CHECK(parse_str("{\"id\":1,\"cmd\":\"playlist_create\",\"args\":{\"name\":\" \"}}", &got) ==
          PROTOCOL_OK);
    CHECK(!got->u.command.has_description && strcmp(got->u.command.name, " ") == 0);
    protocol_message_free(got);
    got = NULL;
    CHECK(parse_str("{\"id\":1,\"cmd\":\"playlist_set_description\",\"args\":{\"id\":1,"
                    "\"description\":null}}",
                    &got) == PROTOCOL_OK);
    CHECK(got->u.command.has_description && got->u.command.description == NULL);
    protocol_message_free(got);
    got = NULL;

    static const char *const bad[] = {
        "{\"id\":1,\"cmd\":\"playlist_create\"}",
        "{\"id\":1,\"cmd\":\"like_add\",\"args\":{\"uris\":[]}}",
        "{\"id\":1,\"cmd\":\"like_add\",\"args\":{\"uris\":[\"bez-schematu\"]}}",
        "{\"id\":1,\"cmd\":\"like_remove\",\"args\":{}}",
        "{\"id\":1,\"cmd\":\"playlist_create\",\"args\":{\"name\":null}}",
        "{\"id\":1,\"cmd\":\"playlist_create\",\"args\":{\"name\":\"a\",\"description\":5}}",
        "{\"id\":1,\"cmd\":\"playlist_rename\",\"args\":{\"name\":\"a\"}}",
        "{\"id\":1,\"cmd\":\"playlist_rename\",\"args\":{\"id\":0,\"name\":\"a\"}}",
        "{\"id\":1,\"cmd\":\"playlist_set_description\",\"args\":{\"id\":1}}",
        "{\"id\":1,\"cmd\":\"playlist_set_cover\",\"args\":{\"id\":1}}",
        "{\"id\":1,\"cmd\":\"playlist_set_cover\",\"args\":{\"id\":1,\"path\":\"\"}}",
        "{\"id\":1,\"cmd\":\"playlist_set_cover\",\"args\":{\"id\":1,\"path\":5}}",
        "{\"id\":1,\"cmd\":\"playlist_set_cover\",\"args\":{\"path\":null}}",
        "{\"id\":1,\"cmd\":\"playlist_delete\",\"args\":{\"id\":\"1\"}}",
        "{\"id\":1,\"cmd\":\"playlist_delete\",\"args\":{\"id\":-2}}",
        "{\"id\":1,\"cmd\":\"playlist_add\",\"args\":{\"id\":1,\"uris\":[]}}",
        "{\"id\":1,\"cmd\":\"playlist_add\",\"args\":{\"id\":1,\"uris\":[\"bez-schematu\"]}}",
        "{\"id\":1,\"cmd\":\"playlist_add\",\"args\":{\"id\":1,\"uris\":[\"local:C:/a\"],"
        "\"position\":-1}}",
        "{\"id\":1,\"cmd\":\"playlist_remove\",\"args\":{\"id\":1,\"item_ids\":[]}}",
        "{\"id\":1,\"cmd\":\"playlist_remove\",\"args\":{\"id\":1,\"item_ids\":[0]}}",
        "{\"id\":1,\"cmd\":\"playlist_remove\",\"args\":{\"id\":1,\"item_ids\":[1.5]}}",
        "{\"id\":1,\"cmd\":\"playlist_remove\",\"args\":{\"id\":1,\"item_ids\":7}}",
        "{\"id\":1,\"cmd\":\"playlist_move\",\"args\":{\"id\":1,\"item_ids\":[1]}}",
        "{\"id\":1,\"cmd\":\"playlist_move\",\"args\":{\"id\":1,\"item_ids\":[1],"
        "\"position\":-1}}",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(bad); i++) {
        if (parse_str(bad[i], &got) != PROTOCOL_ERR_ARGS) {
            fprintf(stderr, "przyjęte, a nie powinno: %s\n", bad[i]);
            return 1;
        }
    }

    /* Zdarzenie: playlist_id 0 nie jest poprawnym id (null to brak). */
    CHECK(parse_str("{\"event\":\"playlists_changed\",\"playlist_id\":0,\"version\":1}", &got) ==
          PROTOCOL_ERR_MESSAGE);
    CHECK(parse_str("{\"event\":\"playlists_changed\",\"playlist_id\":null}", &got) ==
          PROTOCOL_ERR_MESSAGE);
    CHECK(parse_str("{\"event\":\"likes_changed\"}", &got) == PROTOCOL_ERR_MESSAGE);
    CHECK(strcmp(protocol_cmd_name(PROTOCOL_CMD_PLAYLIST_SET_DESCRIPTION),
                 "playlist_set_description") == 0);
    CHECK(strcmp(protocol_event_name(PROTOCOL_EVENT_PLAYLISTS_CHANGED), "playlists_changed") == 0);
    /* settings_set: nieznany klucz, zły typ, wartość spoza listy. */
    static const struct {
        const char *line;
        int rc;
    } bad_settings[] = {
        {"{\"id\":1,\"cmd\":\"settings_set\",\"args\":{\"key\":\"glosnosc\",\"value\":1}}",
         PROTOCOL_ERR_ARGS},
        {"{\"id\":1,\"cmd\":\"settings_set\",\"args\":{\"value\":1}}", PROTOCOL_ERR_ARGS},
        {"{\"id\":1,\"cmd\":\"settings_set\",\"args\":{\"key\":\"prev_restart_ms\",\"value\":2999}"
         "}",
         PROTOCOL_ERR_ARGS},
        {"{\"id\":1,\"cmd\":\"settings_set\",\"args\":{\"key\":\"prev_restart_ms\",\"value\":true}"
         "}",
         PROTOCOL_ERR_ARGS},
        {"{\"id\":1,\"cmd\":\"settings_set\",\"args\":{\"key\":\"restore_queue\",\"value\":1}}",
         PROTOCOL_ERR_ARGS},
        {"{\"id\":1,\"cmd\":\"settings_set\",\"args\":{\"key\":\"output_device\",\"value\":\"\"}}",
         PROTOCOL_ERR_ARGS},
        {"{\"id\":1,\"cmd\":\"settings_set\",\"args\":{\"key\":\"output_device\"}}",
         PROTOCOL_ERR_ARGS},
        {"{\"event\":\"settings_changed\",\"device_lost\":false}", PROTOCOL_ERR_MESSAGE},
        {"{\"id\":1,\"cmd\":\"settings_set\",\"args\":{\"key\":\"replaygain\",\"value\":\"smart\"}"
         "}",
         PROTOCOL_ERR_ARGS},
        {"{\"id\":1,\"cmd\":\"settings_set\",\"args\":{\"key\":\"replaygain_preamp_db\",\"value\":"
         "6.5}}",
         PROTOCOL_ERR_ARGS},
        {"{\"id\":1,\"cmd\":\"settings_set\",\"args\":{\"key\":\"replaygain_preamp_db\",\"value\":"
         "\"3\"}}",
         PROTOCOL_ERR_ARGS},
        {"{\"id\":1,\"cmd\":\"settings_set\",\"args\":{\"key\":\"replaygain_untagged_db\","
         "\"value\":-15.5}}",
         PROTOCOL_ERR_ARGS},
        {"{\"event\":\"replaygain_changed\",\"replaygain_db\":-1,\"replaygain_mode\":\"x\"}",
         PROTOCOL_ERR_MESSAGE},
        {"{\"event\":\"replaygain_changed\",\"replaygain_db\":null,\"replaygain_mode\":\"album\"}",
         PROTOCOL_ERR_MESSAGE},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(bad_settings); i++)
        CHECK(parse_str(bad_settings[i].line, &got) == bad_settings[i].rc);
    CHECK(parse_str("{\"id\":1,\"cmd\":\"settings_set\",\"args\":{\"key\":\"prev_restart_ms\","
                    "\"value\":0}}",
                    &got) == PROTOCOL_OK);
    CHECK(got->u.command.setting_key == PROTOCOL_SETTING_PREV_RESTART_MS &&
          got->u.command.setting.prev_restart_ms == 0);
    protocol_message_free(got);
    got = NULL;
    /* Liczba całkowita też jest liczbą dB; brzeg zakresu dozwolony. */
    CHECK(parse_str("{\"id\":1,\"cmd\":\"settings_set\",\"args\":{\"key\":"
                    "\"replaygain_untagged_db\",\"value\":-15}}",
                    &got) == PROTOCOL_OK);
    CHECK(got->u.command.setting.replaygain_untagged_db == -15.0);
    protocol_message_free(got);
    got = NULL;
    /* Utwór od starszego demona: bez pól ReplayGain. */
    CHECK(parse_str("{\"event\":\"track_changed\",\"queue_index\":0,\"track\":{\"uri\":"
                    "\"local:C:/a.flac\",\"duration_ms\":1,\"sample_rate\":1,\"channels\":1,"
                    "\"bits_per_sample\":1,\"codec\":\"flac\"}}",
                    &got) == PROTOCOL_OK);
    CHECK(!got->u.event.track.replaygain.applied &&
          got->u.event.track.replaygain.mode == PROTOCOL_REPLAYGAIN_USED_NONE);
    protocol_message_free(got);
    got = NULL;
    return 0;
}

static int test_queue_edit_messages(void)
{
    protocol_message *got = NULL;

    CHECK(parse_str("{\"id\":1,\"cmd\":\"queue_insert\",\"args\":{\"uris\":[\"local:C:/a.flac\","
                    "\"local:C:/b.flac\"],\"position\":0}}",
                    &got) == PROTOCOL_OK);
    CHECK(got->u.command.cmd == PROTOCOL_CMD_QUEUE_INSERT && got->u.command.uri_count == 2 &&
          got->u.command.has_position && got->u.command.position == 0);
    protocol_message_free(got);
    got = NULL;
    CHECK(parse_str("{\"id\":1,\"cmd\":\"queue_remove\",\"args\":{\"indices\":[0,7,2]}}", &got) ==
          PROTOCOL_OK);
    CHECK(got->u.command.cmd == PROTOCOL_CMD_QUEUE_REMOVE && got->u.command.index_count == 3 &&
          got->u.command.indices[0] == 0 && got->u.command.indices[1] == 7);
    protocol_message_free(got);
    got = NULL;
    CHECK(parse_str("{\"id\":1,\"cmd\":\"queue_remove\",\"args\":{\"from\":2,\"count\":3,"
                    "\"queue_version\":9}}",
                    &got) == PROTOCOL_OK);
    CHECK(got->u.command.index_count == 0 && got->u.command.remove_from == 2 &&
          got->u.command.remove_count == 3 && got->u.command.has_queue_version &&
          got->u.command.queue_version == 9);
    protocol_message_free(got);
    got = NULL;
    CHECK(parse_str("{\"id\":1,\"cmd\":\"queue_insert\",\"args\":{\"uris\":[\"local:C:/a.flac\"],"
                    "\"position\":1,\"queue_version\":4}}",
                    &got) == PROTOCOL_OK);
    CHECK(got->u.command.has_queue_version && got->u.command.queue_version == 4);
    protocol_message_free(got);
    got = NULL;
    CHECK(parse_str("{\"id\":1,\"cmd\":\"queue_move\",\"args\":{\"from\":0,\"count\":1,"
                    "\"to\":0}}",
                    &got) == PROTOCOL_OK);
    CHECK(got->u.command.move_from == 0 && got->u.command.move_count == 1 &&
          got->u.command.move_to == 0);
    protocol_message_free(got);
    got = NULL;

    static const char *const bad[] = {
        "{\"id\":1,\"cmd\":\"queue_insert\",\"args\":{\"uris\":[\"local:C:/a\"]}}",
        "{\"id\":1,\"cmd\":\"queue_insert\",\"args\":{\"uris\":[\"local:C:/a\"],\"position\":-1}}",
        "{\"id\":1,\"cmd\":\"queue_insert\",\"args\":{\"uris\":[],\"position\":0}}",
        "{\"id\":1,\"cmd\":\"queue_play_next\",\"args\":{\"uris\":[]}}",
        "{\"id\":1,\"cmd\":\"queue_play_next\"}",
        "{\"id\":1,\"cmd\":\"queue_remove\",\"args\":{\"indices\":[]}}",
        "{\"id\":1,\"cmd\":\"queue_remove\",\"args\":{\"indices\":[-1]}}",
        "{\"id\":1,\"cmd\":\"queue_remove\",\"args\":{\"indices\":[\"1\"]}}",
        "{\"id\":1,\"cmd\":\"queue_remove\",\"args\":{\"indices\":3}}",
        "{\"id\":1,\"cmd\":\"queue_move\",\"args\":{\"from\":0,\"count\":0,\"to\":1}}",
        "{\"id\":1,\"cmd\":\"queue_move\",\"args\":{\"from\":-1,\"count\":1,\"to\":1}}",
        "{\"id\":1,\"cmd\":\"queue_move\",\"args\":{\"from\":0,\"count\":1}}",
        "{\"id\":1,\"cmd\":\"queue_move\",\"args\":{\"from\":0,\"count\":1,\"to\":-3}}",
        // clang-format off
        "{\"id\":1,\"cmd\":\"queue_move\",\"args\":{\"from\":0,\"count\":1,\"to\":1,\"queue_version\":\"7\"}}",
        // clang-format on
        "{\"id\":1,\"cmd\":\"queue_remove\"}",
        "{\"id\":1,\"cmd\":\"queue_remove\",\"args\":{\"from\":0}}",
        "{\"id\":1,\"cmd\":\"queue_remove\",\"args\":{\"from\":0,\"count\":0}}",
        "{\"id\":1,\"cmd\":\"queue_remove\",\"args\":{\"from\":-1,\"count\":2}}",
        "{\"id\":1,\"cmd\":\"queue_remove\",\"args\":{\"indices\":[1],\"from\":0,\"count\":1}}",
        "{\"id\":1,\"cmd\":\"queue_remove\",\"args\":{\"indices\":[1],\"queue_version\":-1}}",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(bad); i++) {
        if (parse_str(bad[i], &got) != PROTOCOL_ERR_ARGS) {
            fprintf(stderr, "przyjęte, a nie powinno: %s\n", bad[i]);
            return 1;
        }
    }
    CHECK(strcmp(protocol_cmd_name(PROTOCOL_CMD_QUEUE_PLAY_NEXT), "queue_play_next") == 0);
    return 0;
}

/* Tryby: nazwy, polecenia, pola opcjonalne i zdarzenie. */
static int test_modes_messages(void)
{
    protocol_message *got = NULL;
    protocol_repeat mode = PROTOCOL_REPEAT_OFF;
    for (int m = 0; m < PROTOCOL_REPEAT_COUNT; m++) {
        CHECK(protocol_repeat_from_name(protocol_repeat_name((protocol_repeat)m), &mode));
        CHECK((int)mode == m);
    }
    CHECK(!protocol_repeat_from_name("dwa", &mode) && !protocol_repeat_from_name(NULL, &mode));

    protocol_message cmd = {.kind = PROTOCOL_MSG_COMMAND};
    cmd.u.command.id = 5;
    cmd.u.command.cmd = PROTOCOL_CMD_SET_SHUFFLE;
    for (int on = 0; on < 2; on++) {
        cmd.u.command.enabled = on == 1;
        CHECK(roundtrip(&cmd, &got) == 0);
        CHECK(got->u.command.cmd == PROTOCOL_CMD_SET_SHUFFLE &&
              got->u.command.enabled == (on == 1));
        protocol_message_free(got);
    }
    cmd.u.command.cmd = PROTOCOL_CMD_SET_REPEAT;
    for (int m = 0; m < PROTOCOL_REPEAT_COUNT; m++) {
        cmd.u.command.repeat = (protocol_repeat)m;
        CHECK(roundtrip(&cmd, &got) == 0);
        CHECK(got->u.command.cmd == PROTOCOL_CMD_SET_REPEAT && (int)got->u.command.repeat == m);
        protocol_message_free(got);
    }

    /* Bez "shuffle" i "mix" (także z false): zwykłe polecenia. */
    CHECK(parse_str("{\"id\":1,\"cmd\":\"queue_replace\",\"args\":{\"uris\":[\"local:a\"],"
                    "\"play_index\":0,\"shuffle\":false}}",
                    &got) == PROTOCOL_OK);
    CHECK(!got->u.command.replace_shuffle);
    protocol_message_free(got);
    CHECK(parse_str("{\"id\":1,\"cmd\":\"queue_insert\",\"args\":{\"uris\":[\"local:a\"],"
                    "\"position\":0}}",
                    &got) == PROTOCOL_OK);
    CHECK(!got->u.command.insert_mix && !got->u.command.insert_next);
    protocol_message_free(got);

    protocol_message ev = {.kind = PROTOCOL_MSG_EVENT};
    ev.u.event.type = PROTOCOL_EVENT_MODES_CHANGED;
    ev.u.event.shuffle = true;
    ev.u.event.repeat = PROTOCOL_REPEAT_ALL;
    CHECK(roundtrip(&ev, &got) == 0);
    CHECK(got->u.event.type == PROTOCOL_EVENT_MODES_CHANGED);
    CHECK(got->u.event.shuffle && got->u.event.repeat == PROTOCOL_REPEAT_ALL);
    protocol_message_free(got);

    /* Wyłącznik: polecenie, status i zdarzenie; minuty tylko w swoim trybie. */
    for (int m = PROTOCOL_SLEEP_MINUTES; m < PROTOCOL_SLEEP_COUNT; m++) {
        const bool minutes = m == PROTOCOL_SLEEP_MINUTES;
        const protocol_sleep sleep = {
            .mode = (protocol_sleep_mode)m,
            .minutes = minutes ? 45 : 0,
            .remaining_ms = minutes ? 1234567 : 0,
        };
        cmd.u.command.cmd = PROTOCOL_CMD_SLEEP_SET;
        cmd.u.command.sleep = sleep;
        CHECK(roundtrip(&cmd, &got) == 0);
        CHECK(got->u.command.sleep.mode == sleep.mode &&
              got->u.command.sleep.minutes == sleep.minutes);
        protocol_message_free(got);
        ev.u.event = (protocol_event){.type = PROTOCOL_EVENT_SLEEP_CHANGED, .sleep = sleep};
        CHECK(roundtrip(&ev, &got) == 0);
        CHECK(memcmp(&got->u.event.sleep, &sleep, sizeof(sleep)) == 0);
        CHECK(!got->u.event.sleep_fired);
        protocol_message_free(got);
        protocol_message st = {.kind = PROTOCOL_MSG_RESPONSE};
        st.u.response.has_id = st.u.response.ok = true;
        st.u.response.result = PROTOCOL_RESULT_STATUS;
        st.u.response.sleep = sleep;
        CHECK(roundtrip(&st, &got) == 0);
        CHECK(memcmp(&got->u.response.sleep, &sleep, sizeof(sleep)) == 0);
        protocol_message_free(got);
    }
    return 0;
}

static int test_uri(void)
{
    CHECK(protocol_uri_is_valid("local:C:/Muzyka/a.flac"));
    CHECK(protocol_uri_is_valid("local:/home/user/a.flac"));
    CHECK(protocol_uri_is_valid("subsonic:serwer/123"));
    CHECK(protocol_uri_is_valid("a+b.c-d9:x"));
    CHECK(protocol_uri_is_valid(URI_JA));

    CHECK(!protocol_uri_is_valid(NULL));
    CHECK(!protocol_uri_is_valid(""));
    CHECK(!protocol_uri_is_valid("local"));
    CHECK(!protocol_uri_is_valid("local:"));
    CHECK(!protocol_uri_is_valid(":x"));
    CHECK(!protocol_uri_is_valid("Local:x"));
    CHECK(!protocol_uri_is_valid("lo cal:x"));
    CHECK(!protocol_uri_is_valid("9local:x"));
    CHECK(!protocol_uri_is_valid("C:/Muzyka/a.flac"));
    CHECK(!protocol_uri_is_valid("/home/user/a.flac"));
    CHECK(!protocol_uri_is_valid("żółw:x"));

    /* Ścieżka -> URI. Odwrotny ukośnik jest separatorem tylko na Windowsie. */
    char *uri = NULL;
    CHECK(protocol_uri_from_path("C:\\Muzyka\\Łąka\\żółw.flac", &uri) == PROTOCOL_OK);
    if (G_DIR_SEPARATOR == '\\')
        CHECK(strcmp(uri, URI_PL) == 0);
    else
        CHECK(strcmp(uri, "local:C:\\Muzyka\\Łąka\\żółw.flac") == 0);
    CHECK(protocol_uri_is_valid(uri));
    g_free(uri);

    CHECK(protocol_uri_from_path("C:/Muzyka/Łąka/żółw.flac", &uri) == PROTOCOL_OK);
    CHECK(strcmp(uri, URI_PL) == 0);

    /* URI -> ścieżka */
    char *path = NULL;
    CHECK(protocol_uri_to_path(uri, &path) == PROTOCOL_OK);
    CHECK(strcmp(path, "C:/Muzyka/Łąka/żółw.flac") == 0);
    g_free(path);
    g_free(uri);

    uri = (char *)&uri;
    CHECK(protocol_uri_from_path("", &uri) == PROTOCOL_ERR_INVAL);
    CHECK(uri == NULL);
    CHECK(protocol_uri_from_path(NULL, &uri) == PROTOCOL_ERR_INVAL);
    CHECK(protocol_uri_from_path("a.flac", NULL) == PROTOCOL_ERR_INVAL);
    CHECK(protocol_uri_from_path("C:/z\xff.flac", &uri) == PROTOCOL_ERR_INVAL);

    path = (char *)&path;
    CHECK(protocol_uri_to_path("subsonic:serwer/1", &path) == PROTOCOL_ERR_ARGS);
    CHECK(path == NULL);
    CHECK(protocol_uri_to_path("local:", &path) == PROTOCOL_ERR_ARGS);
    CHECK(protocol_uri_to_path("C:/a.flac", &path) == PROTOCOL_ERR_ARGS);
    CHECK(protocol_uri_to_path(NULL, &path) == PROTOCOL_ERR_INVAL);
    CHECK(protocol_uri_to_path("local:a", NULL) == PROTOCOL_ERR_INVAL);
    return 0;
}

#define CMD(rest) "{\"id\":1,\"cmd\":" rest "}"
#define ADD(uris) CMD("\"queue_add\",\"args\":{\"uris\":" uris "}")

/* Wejście, które musi dać dokładnie ten kod błędu. */
static const struct {
    const char *line;
    int expected;
} bad_lines[] = {
    /* to nie JSON */
    {"", PROTOCOL_ERR_PARSE},
    {" \t ", PROTOCOL_ERR_PARSE},
    {"\n", PROTOCOL_ERR_PARSE},
    {"{", PROTOCOL_ERR_PARSE},
    {"{\"id\":1,\"cmd\":\"play\"", PROTOCOL_ERR_PARSE},
    {"{\"id\":1,\"cmd\":\"pla", PROTOCOL_ERR_PARSE},
    {"}{", PROTOCOL_ERR_PARSE},
    {"play", PROTOCOL_ERR_PARSE},
    {"{'id':1,'cmd':'play'}", PROTOCOL_ERR_PARSE},
    {"{\"id\":1,\"cmd\":\"play\",}", PROTOCOL_ERR_PARSE},
    {"{\"id\":1,/* x */\"cmd\":\"play\"}", PROTOCOL_ERR_PARSE},
    {"{\"id\":NaN,\"cmd\":\"play\"}", PROTOCOL_ERR_PARSE},
    {"{\"id\":1,\"cmd\":\"play\"}{\"id\":2,\"cmd\":\"play\"}", PROTOCOL_ERR_PARSE},
    {"{\"id\":1,\"cmd\":\"play\"} x", PROTOCOL_ERR_PARSE},
    {"{\"id\":1,\n\"cmd\":\"play\"}", PROTOCOL_ERR_PARSE},
    {"{\"id\":1,\"cmd\":\"play\"}\n\n", PROTOCOL_ERR_PARSE},
    {"\x01\x02\x7f\x80\xfe\xff", PROTOCOL_ERR_PARSE},
    /* niepoprawny UTF-8: samotny bajt, zbyt długie kodowanie, surogat, ucięta sekwencja */
    {ADD("[\"local:\xff\"]"), PROTOCOL_ERR_PARSE},
    {ADD("[\"local:\xc0\xaf\"]"), PROTOCOL_ERR_PARSE},
    {ADD("[\"local:\xed\xa0\x80\"]"), PROTOCOL_ERR_PARSE},
    {ADD("[\"local:\xc5\"]"), PROTOCOL_ERR_PARSE},
    {ADD("[\"local:\\ud800\"]"), PROTOCOL_ERR_PARSE},
    {ADD("[\"local:\\x41\"]"), PROTOCOL_ERR_PARSE},

    /* JSON, ale nie wiadomość */
    {"[]", PROTOCOL_ERR_MESSAGE},
    {"1", PROTOCOL_ERR_MESSAGE},
    {"null", PROTOCOL_ERR_MESSAGE},
    {"true", PROTOCOL_ERR_MESSAGE},
    {"\"play\"", PROTOCOL_ERR_MESSAGE},
    {"{}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1}", PROTOCOL_ERR_MESSAGE},
    {"[{\"id\":1,\"cmd\":\"play\"}]", PROTOCOL_ERR_MESSAGE},
    {"{\"cmd\":\"status\"}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"cmd\":5}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"cmd\":null}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"cmd\":[\"status\"]}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":-1,\"cmd\":\"status\"}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1.5,\"cmd\":\"status\"}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1.0,\"cmd\":\"status\"}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":\"1\",\"cmd\":\"status\"}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":null,\"cmd\":\"status\"}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":true,\"cmd\":\"status\"}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":9007199254740992,\"cmd\":\"status\"}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":18446744073709551615,\"cmd\":\"status\"}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":18446744073709551616,\"cmd\":\"status\"}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":-9223372036854775808,\"cmd\":\"status\"}", PROTOCOL_ERR_MESSAGE},

    /* nieznane polecenie */
    {CMD("\"dance\""), PROTOCOL_ERR_UNKNOWN},
    {CMD("\"\""), PROTOCOL_ERR_UNKNOWN},
    {CMD("\"STATUS\""), PROTOCOL_ERR_UNKNOWN},
    {CMD("\"status \""), PROTOCOL_ERR_UNKNOWN},
    {CMD("\"status\\u0000\""), PROTOCOL_ERR_UNKNOWN},
    {CMD("\"status\\u0000x\""), PROTOCOL_ERR_UNKNOWN},

    /* złe argumenty */
    {CMD("\"status\",\"args\":[]"), PROTOCOL_ERR_ARGS},
    {CMD("\"status\",\"args\":null"), PROTOCOL_ERR_ARGS},
    {CMD("\"status\",\"args\":\"x\""), PROTOCOL_ERR_ARGS},
    {CMD("\"status\",\"args\":7"), PROTOCOL_ERR_ARGS},
    {CMD("\"hello\""), PROTOCOL_ERR_ARGS},
    {CMD("\"hello\",\"args\":{}"), PROTOCOL_ERR_ARGS},
    {CMD("\"hello\",\"args\":{\"protocol\":1}"), PROTOCOL_ERR_ARGS},
    {CMD("\"hello\",\"args\":{\"role\":\"transient\"}"), PROTOCOL_ERR_ARGS},
    {CMD("\"hello\",\"args\":{\"protocol\":\"1\",\"role\":\"transient\"}"), PROTOCOL_ERR_ARGS},
    {CMD("\"hello\",\"args\":{\"protocol\":-1,\"role\":\"transient\"}"), PROTOCOL_ERR_ARGS},
    {CMD("\"hello\",\"args\":{\"protocol\":4294967296,\"role\":\"transient\"}"), PROTOCOL_ERR_ARGS},
    {CMD("\"hello\",\"args\":{\"protocol\":1,\"role\":\"admin\"}"), PROTOCOL_ERR_ARGS},
    {CMD("\"hello\",\"args\":{\"protocol\":1,\"role\":1}"), PROTOCOL_ERR_ARGS},
    {CMD("\"hello\",\"args\":{\"protocol\":1,\"role\":\"transient\",\"events\":1}"),
     PROTOCOL_ERR_ARGS},
    {CMD("\"hello\",\"args\":{\"protocol\":1,\"role\":\"transient\",\"events\":\"true\"}"),
     PROTOCOL_ERR_ARGS},
    {CMD("\"hello\",\"args\":{\"protocol\":1,\"role\":\"transient\",\"events\":null}"),
     PROTOCOL_ERR_ARGS},
    {CMD("\"hello\",\"args\":{\"protocol\":1,\"role\":\"transient\",\"client\":5}"),
     PROTOCOL_ERR_ARGS},
    {CMD("\"hello\",\"args\":{\"protocol\":1,\"role\":\"transient\",\"client\":\"a\\u0000b\"}"),
     PROTOCOL_ERR_ARGS},
    {CMD("\"play\",\"args\":{\"index\":-1}"), PROTOCOL_ERR_ARGS},
    {CMD("\"play\",\"args\":{\"index\":\"0\"}"), PROTOCOL_ERR_ARGS},
    {CMD("\"play\",\"args\":{\"index\":0.5}"), PROTOCOL_ERR_ARGS},
    {CMD("\"play\",\"args\":{\"index\":null}"), PROTOCOL_ERR_ARGS},
    {CMD("\"seek\""), PROTOCOL_ERR_ARGS},
    {CMD("\"seek\",\"args\":{}"), PROTOCOL_ERR_ARGS},
    {CMD("\"seek\",\"args\":{\"position_ms\":-1}"), PROTOCOL_ERR_ARGS},
    {CMD("\"seek\",\"args\":{\"position_ms\":\"10\"}"), PROTOCOL_ERR_ARGS},
    {CMD("\"seek\",\"args\":{\"position_ms\":1.5}"), PROTOCOL_ERR_ARGS},
    {CMD("\"seek\",\"args\":{\"position_ms\":1e3}"), PROTOCOL_ERR_ARGS},
    {CMD("\"seek\",\"args\":{\"position_ms\":9007199254740992}"), PROTOCOL_ERR_ARGS},
    {CMD("\"set_volume\""), PROTOCOL_ERR_ARGS},
    {CMD("\"set_volume\",\"args\":{}"), PROTOCOL_ERR_ARGS},
    {CMD("\"set_volume\",\"args\":{\"volume\":-1}"), PROTOCOL_ERR_ARGS},
    {CMD("\"set_volume\",\"args\":{\"volume\":101}"), PROTOCOL_ERR_ARGS},
    {CMD("\"set_volume\",\"args\":{\"volume\":50.5}"), PROTOCOL_ERR_ARGS},
    {CMD("\"set_volume\",\"args\":{\"volume\":\"50\"}"), PROTOCOL_ERR_ARGS},
    {CMD("\"set_volume\",\"args\":{\"volume\":4294967346}"), PROTOCOL_ERR_ARGS},
    {CMD("\"set_shuffle\""), PROTOCOL_ERR_ARGS},
    {CMD("\"set_shuffle\",\"args\":{}"), PROTOCOL_ERR_ARGS},
    {CMD("\"set_shuffle\",\"args\":{\"enabled\":1}"), PROTOCOL_ERR_ARGS},
    {CMD("\"set_shuffle\",\"args\":{\"enabled\":null}"), PROTOCOL_ERR_ARGS},
    {CMD("\"set_repeat\""), PROTOCOL_ERR_ARGS},
    {CMD("\"set_repeat\",\"args\":{}"), PROTOCOL_ERR_ARGS},
    {CMD("\"set_repeat\",\"args\":{\"mode\":\"All\"}"), PROTOCOL_ERR_ARGS},
    {CMD("\"set_repeat\",\"args\":{\"mode\":1}"), PROTOCOL_ERR_ARGS},
    {CMD("\"sleep_set\""), PROTOCOL_ERR_ARGS},
    {CMD("\"sleep_set\",\"args\":{\"mode\":\"\"}"), PROTOCOL_ERR_ARGS},
    {CMD("\"sleep_set\",\"args\":{\"mode\":\"minutes\"}"), PROTOCOL_ERR_ARGS},
    {CMD("\"sleep_set\",\"args\":{\"mode\":\"minutes\",\"minutes\":4}"), PROTOCOL_ERR_ARGS},
    {CMD("\"sleep_set\",\"args\":{\"mode\":\"minutes\",\"minutes\":181}"), PROTOCOL_ERR_ARGS},
    {CMD("\"sleep_set\",\"args\":{\"mode\":\"minutes\",\"minutes\":30.5}"), PROTOCOL_ERR_ARGS},
    {CMD("\"sleep_set\",\"args\":{\"mode\":\"end_of_track\",\"minutes\":30}"), PROTOCOL_ERR_ARGS},
    {CMD("\"queue_replace\",\"args\":{\"uris\":[\"local:a\"],\"play_index\":0,\"shuffle\":1}"),
     PROTOCOL_ERR_ARGS},
    {CMD("\"queue_replace\",\"args\":{\"uris\":[\"local:a\"],\"play_index\":0,\"random_start\":1}"),
     PROTOCOL_ERR_ARGS},
    {CMD("\"queue_insert\",\"args\":{\"uris\":[\"local:a\"],\"position\":0,\"mix\":\"x\"}"),
     PROTOCOL_ERR_ARGS},
    {CMD("\"queue_insert\",\"args\":{\"uris\":[\"local:a\"],\"position\":0,\"mix\":true,\"next\":"
         "true}"),
     PROTOCOL_ERR_ARGS},
    {CMD("\"queue_add\""), PROTOCOL_ERR_ARGS},
    {ADD("[]"), PROTOCOL_ERR_ARGS},
    {ADD("\"local:C:/a.flac\""), PROTOCOL_ERR_ARGS},
    {ADD("{\"0\":\"local:C:/a.flac\"}"), PROTOCOL_ERR_ARGS},
    {ADD("[1]"), PROTOCOL_ERR_ARGS},
    {ADD("[null]"), PROTOCOL_ERR_ARGS},
    {ADD("[[\"local:C:/a.flac\"]]"), PROTOCOL_ERR_ARGS},
    {ADD("[\"\"]"), PROTOCOL_ERR_ARGS},
    {ADD("[\"local:C:/a.flac\",\"\"]"), PROTOCOL_ERR_ARGS},
    {ADD("[\"local:C:/a.flac\",5]"), PROTOCOL_ERR_ARGS},
    {ADD("[\"a.flac\"]"), PROTOCOL_ERR_ARGS},
    {ADD("[\"C:/a.flac\"]"), PROTOCOL_ERR_ARGS},
    {ADD("[\":a\"]"), PROTOCOL_ERR_ARGS},
    {ADD("[\"local:\"]"), PROTOCOL_ERR_ARGS},
    {ADD("[\"Local:a\"]"), PROTOCOL_ERR_ARGS},
    {ADD("[\"lo cal:a\"]"), PROTOCOL_ERR_ARGS},
    {ADD("[\"local:a\\u0000b\"]"), PROTOCOL_ERR_ARGS},
    {ADD("[\"\\u0000local:a\"]"), PROTOCOL_ERR_ARGS},
    {CMD("\"queue_replace\""), PROTOCOL_ERR_ARGS},
    {CMD("\"queue_replace\",\"args\":{\"uris\":[\"local:a\"]}"), PROTOCOL_ERR_ARGS},
    {CMD("\"queue_replace\",\"args\":{\"uris\":[],\"play_index\":0}"), PROTOCOL_ERR_ARGS},
    {CMD("\"queue_replace\",\"args\":{\"uris\":[\"local:a\"],\"play_index\":1}"),
     PROTOCOL_ERR_ARGS},
    {CMD("\"queue_replace\",\"args\":{\"uris\":[\"local:a\"],\"play_index\":-1}"),
     PROTOCOL_ERR_ARGS},
    {CMD("\"queue_replace\",\"args\":{\"uris\":[\"local:a\"],\"play_index\":\"0\"}"),
     PROTOCOL_ERR_ARGS},
    {CMD("\"queue_replace\",\"args\":{\"uris\":[\"a.flac\"],\"play_index\":0}"), PROTOCOL_ERR_ARGS},

    /* odpowiedzi */
    {"{\"ok\":true}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":\"yes\"}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":1}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":-1,\"ok\":true}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":\"1\",\"ok\":true}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":true,\"result\":[]}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":true,\"result\":null}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":false}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":false,\"error\":\"bad_args\"}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":false,\"error\":{}}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":false,\"error\":{\"code\":5}}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":false,\"error\":{\"code\":\"bad_args\",\"message\":5}}",
     PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":true,\"result\":{\"added\":-1}}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":true,\"result\":{\"added\":\"2\"}}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":true,\"result\":{\"server\":\"0.1.0\"}}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":true,\"result\":{\"protocol\":1,\"server\":5,\"events\":true}}",
     PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":true,\"result\":{\"protocol\":1,\"server\":\"x\",\"events\":0}}",
     PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":true,\"result\":{\"state\":\"playing\"}}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":true,\"result\":{\"state\":\"dancing\",\"position_ms\":0,\"volume\":1,"
     "\"queue_index\":-1,\"queue_length\":0,\"track\":null}}",
     PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":true,\"result\":{\"state\":\"stopped\",\"position_ms\":0,\"volume\":101,"
     "\"queue_index\":-1,\"queue_length\":0,\"track\":null}}",
     PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":true,\"result\":{\"state\":\"stopped\",\"position_ms\":0,\"volume\":1,"
     "\"queue_index\":-2,\"queue_length\":0,\"track\":null}}",
     PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":true,\"result\":{\"state\":\"stopped\",\"position_ms\":0,\"volume\":1,"
     "\"queue_index\":-1,\"queue_length\":0}}",
     PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":true,\"result\":{\"state\":\"stopped\",\"position_ms\":0,\"volume\":1,"
     "\"queue_index\":-1,\"queue_length\":0,\"track\":5}}",
     PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":true,\"result\":{\"state\":\"stopped\",\"position_ms\":0,\"volume\":1,"
     "\"queue_index\":-1,\"queue_length\":0,\"track\":{}}}",
     PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":true,\"result\":{\"state\":\"stopped\",\"position_ms\":0,\"volume\":1,"
     "\"queue_index\":-1,\"queue_length\":0,\"track\":{\"uri\":\"a.flac\",\"duration_ms\":1,"
     "\"sample_rate\":1,\"channels\":1,\"bits_per_sample\":1,\"codec\":\"flac\"}}}",
     PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":true,\"result\":{\"state\":\"stopped\",\"position_ms\":0,\"volume\":1,"
     "\"queue_index\":-1,\"queue_length\":0,\"track\":{\"uri\":\"local:a\",\"duration_ms\":-2,"
     "\"sample_rate\":1,\"channels\":1,\"bits_per_sample\":1,\"codec\":\"flac\"}}}",
     PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":true,\"result\":{\"state\":\"stopped\",\"position_ms\":0,\"volume\":1,"
     "\"queue_index\":-1,\"queue_length\":0,\"track\":{\"uri\":\"local:a\",\"duration_ms\":1,"
     "\"sample_rate\":-1,\"channels\":1,\"bits_per_sample\":1,\"codec\":\"flac\"}}}",
     PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":true,\"result\":{\"state\":\"stopped\",\"position_ms\":0,\"volume\":1,"
     "\"queue_index\":-1,\"queue_length\":0,\"track\":{\"uri\":\"local:a\",\"duration_ms\":1,"
     "\"sample_rate\":1,\"channels\":1,\"bits_per_sample\":1}}}",
     PROTOCOL_ERR_MESSAGE},

    /* zdarzenia */
    {"{\"event\":\"boom\"}", PROTOCOL_ERR_UNKNOWN},
    {"{\"event\":\"\"}", PROTOCOL_ERR_UNKNOWN},
    {"{\"event\":5}", PROTOCOL_ERR_MESSAGE},
    {"{\"event\":null}", PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"state_changed\"}", PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"state_changed\",\"state\":1}", PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"state_changed\",\"state\":\"Playing\"}", PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"track_changed\",\"queue_index\":0}", PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"track_changed\",\"track\":null}", PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"track_changed\",\"queue_index\":0,\"track\":\"local:a\"}", PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"position\",\"position_ms\":1}", PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"position\",\"position_ms\":-1,\"duration_ms\":5}", PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"position\",\"position_ms\":1,\"duration_ms\":-2}", PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"position\",\"position_ms\":1.5,\"duration_ms\":5}", PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":true,\"result\":{\"state\":\"stopped\",\"position_ms\":0,\"volume\":1,"
     "\"shuffle\":true,\"queue_index\":-1,\"queue_length\":0,\"track\":null}}",
     PROTOCOL_ERR_MESSAGE},
    {"{\"id\":1,\"ok\":true,\"result\":{\"state\":\"stopped\",\"position_ms\":0,\"volume\":1,"
     "\"shuffle\":0,\"repeat\":\"off\",\"queue_index\":-1,\"queue_length\":0,\"track\":null}}",
     PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"sleep_changed\",\"fired\":true}", PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"sleep_changed\",\"sleep\":null}", PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"sleep_changed\",\"sleep\":{\"mode\":\"minutes\"},\"fired\":false}",
     PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"sleep_changed\",\"sleep\":{\"mode\":\"x\"},\"fired\":false}",
     PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"modes_changed\"}", PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"modes_changed\",\"shuffle\":true}", PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"modes_changed\",\"shuffle\":true,\"repeat\":\"two\"}", PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"modes_changed\",\"shuffle\":\"yes\",\"repeat\":\"off\"}", PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"volume_changed\"}", PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"volume_changed\",\"volume\":200}", PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"volume_changed\",\"volume\":-1}", PROTOCOL_ERR_MESSAGE},
    {"{\"event\":\"volume_changed\",\"volume\":\"80\"}", PROTOCOL_ERR_MESSAGE},
};

static int test_malicious(void)
{
    for (size_t i = 0; i < G_N_ELEMENTS(bad_lines); i++) {
        const char *text = bad_lines[i].line;
        size_t len = strlen(text);

        /*
         * Kopia dokładnie na `len` bajtów, bez bajtu zerowego: ASan złapie każdy
         * odczyt poza wejściem.
         */
        char *exact = g_malloc(len > 0 ? len : 1);
        memcpy(exact, text, len);

        protocol_message *msg = (protocol_message *)&msg;
        int rc = protocol_parse(exact, len, &msg, NULL);
        g_free(exact);
        if (rc != bad_lines[i].expected || msg != NULL) {
            fprintf(stderr, "linia %zu: wynik %d zamiast %d: %s\n", i, rc, bad_lines[i].expected,
                    text);
            protocol_message_free(rc == PROTOCOL_OK ? msg : NULL);
            return 1;
        }
    }

    /* Liczba poza zakresem double: błąd, obojętnie który. */
    protocol_message *msg = NULL;
    CHECK(parse_str("{\"id\":1e999,\"cmd\":\"status\"}", &msg) != PROTOCOL_OK);
    CHECK(msg == NULL);
    CHECK(parse_str("{\"id\":-0,\"cmd\":\"status\"}", &msg) != PROTOCOL_OK || msg != NULL);
    protocol_message_free(msg);
    msg = NULL;

    /* Bajt zerowy w środku linii: długość jest jawna, więc nie ucina wejścia po cichu. */
    const char with_nul[] = "{\"id\":1,\"cmd\":\"status\"\0}";
    CHECK(protocol_parse(with_nul, sizeof(with_nul) - 1, &msg, NULL) == PROTOCOL_ERR_PARSE);
    const char nul_in_string[] = "{\"id\":1,\"cmd\":\"sta\0tus\"}";
    CHECK(protocol_parse(nul_in_string, sizeof(nul_in_string) - 1, &msg, NULL) ==
          PROTOCOL_ERR_PARSE);
    const char only_nul[] = "\0\0\0";
    CHECK(protocol_parse(only_nul, 3, &msg, NULL) == PROTOCOL_ERR_PARSE);

    /* Błędne argumenty samej funkcji. */
    CHECK(protocol_parse(NULL, 0, &msg, NULL) == PROTOCOL_ERR_INVAL);
    CHECK(protocol_parse("{}", 2, NULL, NULL) == PROTOCOL_ERR_INVAL);
    protocol_message_free(NULL);
    return 0;
}

/* Rzeczy dziwne, ale dozwolone. */
static int test_tolerated(void)
{
    protocol_message *msg = NULL;
    protocol_parse_info info;

    /* "\n" i "\r\n" na końcu, odstępy wokół */
    CHECK(parse_str("{\"id\":1,\"cmd\":\"status\"}\n", &msg) == PROTOCOL_OK);
    protocol_message_free(msg);
    CHECK(parse_str("{\"id\":1,\"cmd\":\"status\"}\r\n", &msg) == PROTOCOL_OK);
    protocol_message_free(msg);
    CHECK(parse_str("  { \"id\" : 1 , \"cmd\" : \"status\" }  ", &msg) == PROTOCOL_OK);
    protocol_message_free(msg);

    /* nieznane pola są ignorowane, także w args */
    CHECK(parse_str("{\"id\":4,\"cmd\":\"seek\",\"future\":[1,{\"a\":null}],"
                    "\"args\":{\"position_ms\":5,\"fade\":true}}",
                    &msg) == PROTOCOL_OK);
    CHECK(msg->u.command.cmd == PROTOCOL_CMD_SEEK && msg->u.command.position_ms == 5);
    protocol_message_free(msg);

    /* argumenty polecenia, które ich nie ma, też są ignorowane */
    CHECK(parse_str("{\"id\":4,\"cmd\":\"pause\",\"args\":{\"x\":1}}", &msg) == PROTOCOL_OK);
    protocol_message_free(msg);

    /* powtórzony klucz: liczy się pierwszy */
    const char *twice = "{\"id\":1,\"id\":2,\"cmd\":\"status\",\"cmd\":\"quit\"}";
    CHECK(protocol_parse(twice, strlen(twice), &msg, &info) == PROTOCOL_OK);
    CHECK(msg->u.command.id == 1 && msg->u.command.cmd == PROTOCOL_CMD_STATUS);
    CHECK(info.has_id && info.id == 1);
    protocol_message_free(msg);

    /* "cmd" ma pierwszeństwo przed "event" i "ok" */
    CHECK(parse_str("{\"ok\":true,\"event\":\"position\",\"id\":1,\"cmd\":\"status\"}", &msg) ==
          PROTOCOL_OK);
    CHECK(msg->kind == PROTOCOL_MSG_COMMAND);
    protocol_message_free(msg);

    /* największe id */
    CHECK(parse_str("{\"id\":9007199254740991,\"cmd\":\"status\"}", &msg) == PROTOCOL_OK);
    CHECK(msg->u.command.id == PROTOCOL_MAX_ID);
    protocol_message_free(msg);

    /* nieznany kod błędu (nowszy demon) -> internal; brak "message" -> pusty napis */
    CHECK(parse_str("{\"id\":1,\"ok\":false,\"error\":{\"code\":\"quota_exceeded\"}}", &msg) ==
          PROTOCOL_OK);
    CHECK(msg->u.response.error == PROTOCOL_ERROR_INTERNAL);
    CHECK(strcmp(msg->u.response.error_message, "") == 0);
    protocol_message_free(msg);

    /* status starszego demona, bez trybów: wyłączone */
    CHECK(parse_str("{\"id\":1,\"ok\":true,\"result\":{\"state\":\"stopped\",\"position_ms\":0,"
                    "\"volume\":1,\"queue_index\":-1,\"queue_length\":0,\"track\":null}}",
                    &msg) == PROTOCOL_OK);
    CHECK(!msg->u.response.shuffle && msg->u.response.repeat == PROTOCOL_REPEAT_OFF);
    protocol_message_free(msg);

    /* pusty "result" to wynik bez danych */
    CHECK(parse_str("{\"id\":1,\"ok\":true,\"result\":{}}", &msg) == PROTOCOL_OK);
    CHECK(msg->u.response.result == PROTOCOL_RESULT_NONE);
    protocol_message_free(msg);

    /* ucieczki JSON w napisach są rozwijane */
    CHECK(parse_str(ADD("[\"local:C:/\\u017c\\u00f3\\u0142w \\ud83c\\udfb5.flac\"]"), &msg) ==
          PROTOCOL_OK);
    CHECK(strcmp(msg->u.command.uris[0], "local:C:/żółw 🎵.flac") == 0);
    protocol_message_free(msg);
    return 0;
}

/* id wraca przez `info` także wtedy, gdy polecenie jest błędne. */
static int test_parse_info(void)
{
    protocol_message *msg = NULL;
    protocol_parse_info info = {.has_id = true, .id = 99};

    CHECK(protocol_parse("{\"id\":42,\"cmd\":\"dance\"}", 23, &msg, &info) == PROTOCOL_ERR_UNKNOWN);
    CHECK(msg == NULL);
    CHECK(info.has_id && info.id == 42);

    const char *bad_args = "{\"id\":43,\"cmd\":\"seek\",\"args\":{\"position_ms\":-5}}";
    CHECK(protocol_parse(bad_args, strlen(bad_args), &msg, &info) == PROTOCOL_ERR_ARGS);
    CHECK(info.has_id && info.id == 43);

    const char *no_cmd = "{\"id\":44,\"cmd\":7}";
    CHECK(protocol_parse(no_cmd, strlen(no_cmd), &msg, &info) == PROTOCOL_ERR_MESSAGE);
    CHECK(info.has_id && info.id == 44);

    info.has_id = true;
    CHECK(protocol_parse("{\"id\":4", 7, &msg, &info) == PROTOCOL_ERR_PARSE);
    CHECK(!info.has_id);

    info.has_id = true;
    CHECK(protocol_parse("{\"id\":-4,\"cmd\":\"status\"}", 24, &msg, &info) ==
          PROTOCOL_ERR_MESSAGE);
    CHECK(!info.has_id);

    info.has_id = true;
    CHECK(protocol_parse(NULL, 0, &msg, &info) == PROTOCOL_ERR_INVAL);
    CHECK(!info.has_id);
    return 0;
}

/* Tak serwer odpowiada na uszkodzoną linię. */
static int test_error_response(void)
{
    protocol_message *bad = NULL;
    protocol_parse_info info;
    int rc = protocol_parse("{\"id\":7,\"cmd\":\"seek\"}", 21, &bad, &info);
    CHECK(rc == PROTOCOL_ERR_ARGS);

    char *line = NULL;
    size_t len = 0;
    CHECK(protocol_error_response(info.has_id, info.id, protocol_error_from_result(rc),
                                  "brak position_ms", &line, &len) == PROTOCOL_OK);
    CHECK(strcmp(line, "{\"id\":7,\"ok\":false,\"error\":{\"code\":\"bad_args\","
                       "\"message\":\"brak position_ms\"}}\n") == 0);

    protocol_message *msg = NULL;
    CHECK(protocol_parse(line, len, &msg, NULL) == PROTOCOL_OK);
    CHECK(msg->kind == PROTOCOL_MSG_RESPONSE);
    CHECK(!msg->u.response.ok && msg->u.response.has_id && msg->u.response.id == 7);
    CHECK(msg->u.response.error == PROTOCOL_ERROR_BAD_ARGS);
    protocol_message_free(msg);
    g_free(line);

    /* śmieci zamiast JSON-a: "id":null, komunikat NULL = pusty */
    rc = protocol_parse("\xff\xfe", 2, &bad, &info);
    CHECK(rc == PROTOCOL_ERR_PARSE && !info.has_id);
    CHECK(protocol_error_response(info.has_id, info.id, protocol_error_from_result(rc), NULL, &line,
                                  NULL) == PROTOCOL_OK);
    CHECK(strcmp(line, "{\"id\":null,\"ok\":false,\"error\":{\"code\":\"parse_error\","
                       "\"message\":\"\"}}\n") == 0);
    g_free(line);

    line = (char *)&line;
    CHECK(protocol_error_response(true, -1, PROTOCOL_ERROR_INTERNAL, "x", &line, NULL) ==
          PROTOCOL_ERR_INVAL);
    CHECK(line == NULL);
    CHECK(protocol_error_response(true, 1, PROTOCOL_ERROR_COUNT, "x", &line, NULL) ==
          PROTOCOL_ERR_INVAL);
    CHECK(protocol_error_response(true, 1, PROTOCOL_ERROR_INTERNAL, "z\xff", &line, NULL) ==
          PROTOCOL_ERR_INVAL);
    CHECK(protocol_error_response(true, 1, PROTOCOL_ERROR_INTERNAL, "x", NULL, NULL) ==
          PROTOCOL_ERR_INVAL);
    return 0;
}

/* Struktury, których nie wolno wysłać. */
static int test_serialize_invalid(void)
{
    char *line = (char *)&line;
    size_t len = 123;

    CHECK(protocol_serialize(NULL, &line, &len) == PROTOCOL_ERR_INVAL);
    CHECK(line == NULL && len == 0);

    protocol_message vol = {.kind = PROTOCOL_MSG_COMMAND};
    vol.u.command.cmd = PROTOCOL_CMD_SET_VOLUME;
    vol.u.command.volume = 101;
    CHECK(protocol_serialize(&vol, &line, NULL) == PROTOCOL_ERR_INVAL);
    vol.u.command.volume = -1;
    CHECK(protocol_serialize(&vol, &line, NULL) == PROTOCOL_ERR_INVAL);
    vol.u.command.volume = 50;
    vol.u.command.id = -1;
    CHECK(protocol_serialize(&vol, &line, NULL) == PROTOCOL_ERR_INVAL);
    vol.u.command.id = PROTOCOL_MAX_ID + 1;
    CHECK(protocol_serialize(&vol, &line, NULL) == PROTOCOL_ERR_INVAL);
    vol.u.command.id = 1;
    vol.u.command.cmd = PROTOCOL_CMD_COUNT;
    CHECK(protocol_serialize(&vol, &line, NULL) == PROTOCOL_ERR_INVAL);

    protocol_message seek = {.kind = PROTOCOL_MSG_COMMAND};
    seek.u.command.cmd = PROTOCOL_CMD_SEEK;
    seek.u.command.position_ms = -1;
    CHECK(protocol_serialize(&seek, &line, NULL) == PROTOCOL_ERR_INVAL);

    protocol_message add = {.kind = PROTOCOL_MSG_COMMAND};
    add.u.command.cmd = PROTOCOL_CMD_QUEUE_ADD;
    CHECK(protocol_serialize(&add, &line, NULL) == PROTOCOL_ERR_INVAL);
    const char *no_scheme[] = {"C:/Muzyka/a.flac"};
    add.u.command.uris = (char **)no_scheme;
    add.u.command.uri_count = 1;
    CHECK(protocol_serialize(&add, &line, NULL) == PROTOCOL_ERR_INVAL);
    const char *with_null[] = {"local:a", NULL};
    add.u.command.uris = (char **)with_null;
    add.u.command.uri_count = 2;
    CHECK(protocol_serialize(&add, &line, NULL) == PROTOCOL_ERR_INVAL);
    const char *not_utf8[] = {"local:C:/z\xff.flac"};
    add.u.command.uris = (char **)not_utf8;
    add.u.command.uri_count = 1;
    CHECK(protocol_serialize(&add, &line, NULL) == PROTOCOL_ERR_INVAL);
    CHECK(line == NULL);

    protocol_message status = {.kind = PROTOCOL_MSG_RESPONSE};
    status.u.response.has_id = true;
    status.u.response.ok = true;
    status.u.response.result = PROTOCOL_RESULT_STATUS;
    status.u.response.volume = 100;
    status.u.response.queue_index = -1;
    CHECK(protocol_serialize(&status, &line, NULL) == PROTOCOL_OK);
    g_free(line);
    status.u.response.has_track = true; /* utwór bez uri i kodeka */
    CHECK(protocol_serialize(&status, &line, NULL) == PROTOCOL_ERR_INVAL);
    status.u.response.has_track = false;
    status.u.response.volume = 101;
    CHECK(protocol_serialize(&status, &line, NULL) == PROTOCOL_ERR_INVAL);

    protocol_message hello = {.kind = PROTOCOL_MSG_RESPONSE};
    hello.u.response.ok = true;
    hello.u.response.result = PROTOCOL_RESULT_HELLO; /* server == NULL */
    CHECK(protocol_serialize(&hello, &line, NULL) == PROTOCOL_ERR_INVAL);

    protocol_message ev = {.kind = PROTOCOL_MSG_EVENT};
    ev.u.event.type = PROTOCOL_EVENT_VOLUME_CHANGED;
    ev.u.event.volume = 101;
    CHECK(protocol_serialize(&ev, &line, NULL) == PROTOCOL_ERR_INVAL);
    ev.u.event.type = PROTOCOL_EVENT_COUNT;
    CHECK(protocol_serialize(&ev, &line, NULL) == PROTOCOL_ERR_INVAL);
    ev.u.event.type = PROTOCOL_EVENT_POSITION;
    ev.u.event.duration_ms = -2;
    CHECK(protocol_serialize(&ev, &line, NULL) == PROTOCOL_ERR_INVAL);

    protocol_message ok = {.kind = PROTOCOL_MSG_COMMAND};
    ok.u.command.cmd = PROTOCOL_CMD_STATUS;
    CHECK(protocol_serialize(&ok, NULL, NULL) == PROTOCOL_ERR_INVAL);
    return 0;
}

#define LIMIT_PREFIX "{\"id\":1,\"cmd\":\"queue_add\",\"args\":{\"uris\":[\"local:"
#define LIMIT_SUFFIX "\"]}}\n"

/* Linia queue_add o zadanej długości całkowitej (razem z '\n'). */
static char *line_of_length(size_t total)
{
    size_t fixed = strlen(LIMIT_PREFIX) + strlen(LIMIT_SUFFIX);
    size_t fill = total - fixed;
    char *line = g_malloc(total + 1);
    memcpy(line, LIMIT_PREFIX, strlen(LIMIT_PREFIX));
    memset(line + strlen(LIMIT_PREFIX), 'a', fill);
    memcpy(line + strlen(LIMIT_PREFIX) + fill, LIMIT_SUFFIX, strlen(LIMIT_SUFFIX) + 1);
    return line;
}

static int test_line_limit(void)
{
    size_t fixed = strlen(LIMIT_PREFIX) + strlen(LIMIT_SUFFIX);

    /* dokładnie na limicie */
    char *line = line_of_length(PROTOCOL_MAX_LINE);
    protocol_message *msg = NULL;
    CHECK(protocol_parse(line, PROTOCOL_MAX_LINE, &msg, NULL) == PROTOCOL_OK);
    CHECK(msg->u.command.uri_count == 1);
    CHECK(strlen(msg->u.command.uris[0]) == strlen("local:") + PROTOCOL_MAX_LINE - fixed);

    char *out = NULL;
    size_t out_len = 0;
    CHECK(protocol_serialize(msg, &out, &out_len) == PROTOCOL_OK);
    CHECK(out_len == PROTOCOL_MAX_LINE);
    CHECK(memcmp(out, line, out_len) == 0);
    g_free(out);
    protocol_message_free(msg);
    g_free(line);

    /* o bajt za długa */
    line = line_of_length(PROTOCOL_MAX_LINE + 1);
    msg = (protocol_message *)&msg;
    CHECK(protocol_parse(line, PROTOCOL_MAX_LINE + 1, &msg, NULL) == PROTOCOL_ERR_TOO_LONG);
    CHECK(msg == NULL);

    /* ta sama treść zbudowana ręcznie też nie przejdzie przez serializację */
    size_t uri_len = strlen("local:") + PROTOCOL_MAX_LINE + 1 - fixed;
    char *uri = g_malloc(uri_len + 1);
    memcpy(uri, "local:", 6);
    memset(uri + 6, 'a', uri_len - 6);
    uri[uri_len] = '\0';
    char *uris[] = {uri};
    protocol_message add = {.kind = PROTOCOL_MSG_COMMAND};
    add.u.command.id = 1;
    add.u.command.cmd = PROTOCOL_CMD_QUEUE_ADD;
    add.u.command.uris = uris;
    add.u.command.uri_count = 1;
    out = (char *)&out;
    CHECK(protocol_serialize(&add, &out, &out_len) == PROTOCOL_ERR_TOO_LONG);
    CHECK(out == NULL && out_len == 0);
    g_free(uri);
    g_free(line);

    /* ogromna długość bez czytania danych */
    CHECK(protocol_parse("{}", SIZE_MAX, &msg, NULL) == PROTOCOL_ERR_TOO_LONG);
    return 0;
}

/* Głębokie zagnieżdżenie nie może przepełnić stosu. */
static int test_deep_nesting(void)
{
    const size_t depth = 10000;
    protocol_message *msg = NULL;

    GString *s = g_string_new(NULL);
    for (size_t i = 0; i < depth; i++)
        g_string_append_c(s, '[');
    for (size_t i = 0; i < depth; i++)
        g_string_append_c(s, ']');
    CHECK(protocol_parse(s->str, s->len, &msg, NULL) == PROTOCOL_ERR_MESSAGE);

    /* to samo jako nieznane pole poprawnego polecenia */
    g_string_prepend(s, "{\"id\":1,\"cmd\":\"status\",\"x\":");
    g_string_append_c(s, '}');
    CHECK(protocol_parse(s->str, s->len, &msg, NULL) == PROTOCOL_OK);
    CHECK(msg->u.command.cmd == PROTOCOL_CMD_STATUS);
    protocol_message_free(msg);

    /* obiekty w obiektach, niedomknięte */
    g_string_truncate(s, 0);
    for (size_t i = 0; i < depth; i++)
        g_string_append(s, "{\"a\":");
    CHECK(protocol_parse(s->str, s->len, &msg, NULL) == PROTOCOL_ERR_PARSE);
    g_string_free(s, TRUE);
    return 0;
}

/* Wynik podania danych framerowi: zebrane linie i liczba zgłoszeń "za długa". */
typedef struct {
    GPtrArray *lines;
    int too_long;
} framed;

static int feed(protocol_framer *f, const char *data, size_t len, framed *out)
{
    size_t off = 0;
    while (off < len) {
        size_t used = 0;
        const char *line = NULL;
        size_t line_len = 0;
        int rc = protocol_framer_push(f, data + off, len - off, &used, &line, &line_len);
        CHECK(used <= len - off);
        off += used;
        if (rc == PROTOCOL_OK) {
            CHECK(line != NULL && line_len > 0);
            CHECK(strlen(line) == line_len);
            CHECK(used > 0);
            g_ptr_array_add(out->lines, g_strdup(line));
        } else if (rc == PROTOCOL_ERR_TOO_LONG) {
            CHECK(used > 0);
            out->too_long++;
        } else {
            CHECK(rc == PROTOCOL_FRAMER_MORE);
            CHECK(off == len);
        }
    }
    return 0;
}

static const char *framed_line(const framed *out, guint i)
{
    return g_ptr_array_index(out->lines, i);
}

static int test_framer(void)
{
    protocol_framer *f = (protocol_framer *)&f;
    CHECK(protocol_framer_new(NULL) == PROTOCOL_ERR_INVAL);
    CHECK(protocol_framer_new(&f) == PROTOCOL_OK);
    CHECK(f != NULL);

    framed out = {.lines = g_ptr_array_new_with_free_func(g_free), .too_long = 0};

    /* kilka linii w jednym kawałku, "\r\n", puste linie, niedokończony ogon */
    const char *stream = "{\"id\":1,\"cmd\":\"play\"}\n\n\r\n{\"id\":2,\"cmd\":\"pause\"}\r\n"
                         "{\"event\":\"volume_changed\",\"volume\":5}\n{\"id\":3,";
    CHECK(feed(f, stream, strlen(stream), &out) == 0);
    CHECK(out.lines->len == 3 && out.too_long == 0);
    CHECK(strcmp(framed_line(&out, 0), "{\"id\":1,\"cmd\":\"play\"}") == 0);
    CHECK(strcmp(framed_line(&out, 1), "{\"id\":2,\"cmd\":\"pause\"}") == 0);
    CHECK(strcmp(framed_line(&out, 2), "{\"event\":\"volume_changed\",\"volume\":5}") == 0);

    /* dokończenie ogona w następnym kawałku */
    const char *tail = "\"cmd\":\"stop\"}\n";
    CHECK(feed(f, tail, strlen(tail), &out) == 0);
    CHECK(out.lines->len == 4);
    CHECK(strcmp(framed_line(&out, 3), "{\"id\":3,\"cmd\":\"stop\"}") == 0);

    /* każda zebrana linia jest poprawną wiadomością */
    for (guint i = 0; i < out.lines->len; i++) {
        protocol_message *msg = NULL;
        CHECK(parse_str(framed_line(&out, i), &msg) == PROTOCOL_OK);
        protocol_message_free(msg);
    }

    /* ten sam strumień po jednym bajcie (także "\r" i "\n" w osobnych kawałkach) */
    g_ptr_array_set_size(out.lines, 0);
    for (size_t i = 0; i < strlen(stream); i++)
        CHECK(feed(f, stream + i, 1, &out) == 0);
    for (size_t i = 0; i < strlen(tail); i++)
        CHECK(feed(f, tail + i, 1, &out) == 0);
    CHECK(out.lines->len == 4 && out.too_long == 0);
    CHECK(strcmp(framed_line(&out, 1), "{\"id\":2,\"cmd\":\"pause\"}") == 0);
    CHECK(strcmp(framed_line(&out, 3), "{\"id\":3,\"cmd\":\"stop\"}") == 0);

    /* linia dokładnie na limicie przechodzi */
    g_ptr_array_set_size(out.lines, 0);
    char *big = g_malloc(PROTOCOL_MAX_LINE + 8);
    memset(big, 'a', PROTOCOL_MAX_LINE + 8);
    big[PROTOCOL_MAX_LINE - 1] = '\n';
    CHECK(feed(f, big, PROTOCOL_MAX_LINE, &out) == 0);
    CHECK(out.lines->len == 1 && out.too_long == 0);
    CHECK(strlen(framed_line(&out, 0)) == PROTOCOL_MAX_LINE - 1);

    /* o bajt dłuższa jest odrzucana, a następna linia czyta się normalnie */
    g_ptr_array_set_size(out.lines, 0);
    big[PROTOCOL_MAX_LINE - 1] = 'a';
    big[PROTOCOL_MAX_LINE] = '\n';
    memcpy(big + PROTOCOL_MAX_LINE + 1, "next\n", 5);
    CHECK(feed(f, big, PROTOCOL_MAX_LINE + 6, &out) == 0);
    CHECK(out.too_long == 1);
    CHECK(out.lines->len == 1);
    CHECK(strcmp(framed_line(&out, 0), "next") == 0);

    /* to samo w kawałkach po 4093 bajty: granica kawałka wypada w różnych miejscach */
    g_ptr_array_set_size(out.lines, 0);
    out.too_long = 0;
    for (size_t off = 0; off < PROTOCOL_MAX_LINE + 6; off += 4093) {
        size_t n = MIN((size_t)4093, PROTOCOL_MAX_LINE + 6 - off);
        CHECK(feed(f, big + off, n, &out) == 0);
    }
    CHECK(out.too_long == 1);
    CHECK(out.lines->len == 1);
    CHECK(strcmp(framed_line(&out, 0), "next") == 0);

    /* 8 MiB bez znaku nowej linii: jedno zgłoszenie, potem cisza aż do '\n' */
    g_ptr_array_set_size(out.lines, 0);
    out.too_long = 0;
    memset(big, 'x', 65536);
    for (int i = 0; i < 128; i++)
        CHECK(feed(f, big, 65536, &out) == 0);
    CHECK(out.too_long == 1 && out.lines->len == 0);
    CHECK(feed(f, "reszta\nok\n", 10, &out) == 0);
    CHECK(out.too_long == 1);
    CHECK(out.lines->len == 1);
    CHECK(strcmp(framed_line(&out, 0), "ok") == 0);
    g_free(big);

    /* bajt zerowy w linii nie gubi reszty: długość mówi prawdę, parser odrzuca */
    size_t used = 0, line_len = 0;
    const char *line = NULL;
    CHECK(protocol_framer_push(f, "a\0b\n", 4, &used, &line, &line_len) == PROTOCOL_OK);
    CHECK(used == 4 && line_len == 3 && memcmp(line, "a\0b", 3) == 0);

    /* puste dane i błędne argumenty */
    CHECK(protocol_framer_push(f, NULL, 0, &used, &line, &line_len) == PROTOCOL_FRAMER_MORE);
    CHECK(used == 0 && line == NULL);
    CHECK(protocol_framer_push(f, "", 0, &used, &line, &line_len) == PROTOCOL_FRAMER_MORE);
    CHECK(protocol_framer_push(NULL, "a\n", 2, &used, &line, &line_len) == PROTOCOL_ERR_INVAL);
    CHECK(protocol_framer_push(f, NULL, 2, &used, &line, &line_len) == PROTOCOL_ERR_INVAL);
    CHECK(protocol_framer_push(f, "a\n", 2, NULL, &line, &line_len) == PROTOCOL_ERR_INVAL);
    CHECK(protocol_framer_push(f, "a\n", 2, &used, NULL, &line_len) == PROTOCOL_ERR_INVAL);
    CHECK(protocol_framer_push(f, "a\n", 2, &used, &line, NULL) == PROTOCOL_ERR_INVAL);

    g_ptr_array_free(out.lines, TRUE);
    protocol_framer_free(f);
    protocol_framer_free(NULL);
    return 0;
}

static uint32_t rng_state = 0x9e3779b9u;

static uint32_t rng_next(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

/*
 * Mini-fuzz ze stałym ziarnem: psuje poprawne wiadomości na kilka sposobów.
 * Parser ma albo zwrócić błąd, albo dać wiadomość, którą da się zserializować
 * i sparsować ponownie. Awarie i wyjścia poza bufor łapie ASan.
 */
static int test_fuzz(void)
{
    const char fragments[][12] = {"\"",   "\\",       "{",    "}",      "[",       "]",
                                  ",",    ":",        "null", "-1",     "1e999",   "\\u0000",
                                  "\xff", "\xed\xa0", "true", "\"id\"", "\"cmd\"", "99999999999"};
    int accepted = 0;

    for (int iter = 0; iter < 30000; iter++) {
        const char *seed = doc_examples[rng_next() % G_N_ELEMENTS(doc_examples)];
        GByteArray *buf = g_byte_array_new();
        g_byte_array_append(buf, (const guint8 *)seed, (guint)strlen(seed));

        int mutations = 1 + (int)(rng_next() % 3);
        for (int m = 0; m < mutations && buf->len > 0; m++) {
            guint pos = rng_next() % buf->len;
            switch (rng_next() % 6) {
            case 0: /* odwrócenie bitu */
                buf->data[pos] ^= (guint8)(1u << (rng_next() % 8));
                break;
            case 1: /* ucięcie */
                g_byte_array_set_size(buf, pos);
                break;
            case 2: /* losowy bajt w miejsce istniejącego */
                buf->data[pos] = (guint8)rng_next();
                break;
            case 3: /* usunięcie bajtu */
                g_byte_array_remove_index(buf, pos);
                break;
            case 4: { /* wstawienie fragmentu składni */
                const char *frag = fragments[rng_next() % G_N_ELEMENTS(fragments)];
                guint tail = buf->len - pos;
                guint frag_len = (guint)strlen(frag);
                g_byte_array_set_size(buf, buf->len + frag_len);
                memmove(buf->data + pos + frag_len, buf->data + pos, tail);
                memcpy(buf->data + pos, frag, frag_len);
                break;
            }
            default: { /* powtórzenie kawałka */
                guint n = 1 + rng_next() % 16;
                if (n > buf->len - pos)
                    n = buf->len - pos;
                /* Przez kopię: dopisywanie może przenieść bufor w inne miejsce. */
                guint8 chunk[16];
                memcpy(chunk, buf->data + pos, n);
                g_byte_array_append(buf, chunk, n);
                break;
            }
            }
        }

        /* Kopia dokładnie na miarę: odczyt o bajt za daleko to błąd ASan. */
        size_t len = buf->len;
        char *exact = g_malloc(len > 0 ? len : 1);
        if (len > 0)
            memcpy(exact, buf->data, len);
        g_byte_array_free(buf, TRUE);

        protocol_message *msg = NULL;
        protocol_parse_info info;
        int rc = protocol_parse(exact, len, &msg, &info);
        if (rc == PROTOCOL_OK) {
            CHECK(msg != NULL);
            accepted++;
            protocol_message *again = NULL;
            if (roundtrip(msg, &again) != 0) {
                fprintf(stderr, "fuzz %d: przyjęta linia nie wraca: %.*s\n", iter, (int)len, exact);
                return 1;
            }
            protocol_message_free(again);
            protocol_message_free(msg);
        } else {
            CHECK(msg == NULL);
            CHECK(rc == PROTOCOL_ERR_PARSE || rc == PROTOCOL_ERR_MESSAGE ||
                  rc == PROTOCOL_ERR_UNKNOWN || rc == PROTOCOL_ERR_ARGS);
        }
        g_free(exact);
    }

    /* Fuzz ma sens tylko wtedy, gdy część mutacji przechodzi, a część nie. */
    CHECK(accepted > 100);
    CHECK(accepted < 29000);
    return 0;
}

/* lyrics_get: błędne pola i przycinanie do limitu linii. */
static int test_lyrics_messages(void)
{
    protocol_message *got = NULL;
    CHECK(parse_str("{\"id\":1,\"cmd\":\"lyrics_get\"}", &got) == PROTOCOL_ERR_ARGS);
    CHECK(parse_str("{\"id\":1,\"cmd\":\"lyrics_get\",\"args\":{\"uri\":\"zly\"}}", &got) ==
          PROTOCOL_ERR_ARGS);
    CHECK(parse_str(
              "{\"id\":1,\"cmd\":\"lyrics_get\",\"args\":{\"uri\":\"local:C:/a\",\"online\":1}}",
              &got) == PROTOCOL_ERR_ARGS);
    CHECK(parse_str("{\"id\":1,\"cmd\":\"lyrics_save\"}", &got) == PROTOCOL_ERR_ARGS);
    CHECK(parse_str("{\"id\":1,\"cmd\":\"settings_set\",\"args\":{\"key\":\"lyrics_online\","
                    "\"value\":\"true\"}}",
                    &got) == PROTOCOL_ERR_ARGS);
    static const char *const bad[] = {
        "{\"id\":1,\"ok\":true,\"result\":{\"source\":\"x\",\"synced\":true,\"offset_ms\":0,"
        "\"pending\":false,\"searchable\":false,\"lines\":[]}}",
        "{\"id\":1,\"ok\":true,\"result\":{\"source\":\"lrc\",\"offset_ms\":0,"
        "\"pending\":false,\"searchable\":false,\"lines\":[]}}",
        "{\"id\":1,\"ok\":true,\"result\":{\"source\":\"lrc\",\"synced\":true,\"offset_ms\":0,"
        "\"pending\":false,\"searchable\":false,\"lines\":[{\"time_ms\":-2,\"text\":\"a\"}]}}",
        "{\"id\":1,\"ok\":true,\"result\":{\"source\":\"lrc\",\"synced\":true,\"offset_ms\":0,"
        "\"pending\":false,\"searchable\":false,\"lines\":[{\"time_ms\":1,\"text\":\"a\"},7]}}",
        "{\"id\":1,\"ok\":true,\"result\":{\"source\":\"none\",\"synced\":false,\"offset_ms\":0,"
        "\"pending\":1,\"searchable\":true,\"lines\":[]}}",
        "{\"event\":\"lyrics_changed\",\"uri\":\"local:C:/a\",\"status\":\"x\"}",
        "{\"event\":\"lyrics_changed\",\"uri\":\"zly\",\"status\":\"none\"}",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(bad); i++)
        CHECK(parse_str(bad[i], &got) == PROTOCOL_ERR_MESSAGE && got == NULL);

    /* Najgorsze napisy: znaki sterujące rosną w JSON-ie sześciokrotnie. */
    enum { LINES = 40000 };
    protocol_message m = {.kind = PROTOCOL_MSG_RESPONSE};
    protocol_response *r = &m.u.response;
    r->ok = true;
    r->result = PROTOCOL_RESULT_LYRICS;
    r->lyrics_source = PROTOCOL_LYRICS_TAG;
    r->line_count = LINES;
    r->lines = g_new0(protocol_lyrics_line, LINES);
    for (int i = 0; i < LINES; i++) {
        r->lines[i].time_ms = PROTOCOL_MAX_ID;
        r->lines[i].text = g_strdup(i % 2 == 0 ? "\x01\x02\x03\"\\" : "");
    }
    char *line = NULL;
    CHECK(protocol_serialize(&m, &line, NULL) == PROTOCOL_ERR_TOO_LONG);
    CHECK(protocol_lyrics_trim(r, PROTOCOL_LYRICS_BYTES));
    CHECK(r->line_count > 1000 && r->line_count < LINES);
    size_t len = 0;
    CHECK(protocol_serialize(&m, &line, &len) == PROTOCOL_OK);
    CHECK(len <= PROTOCOL_LYRICS_BYTES + 256);
    CHECK(!protocol_lyrics_trim(r, PROTOCOL_LYRICS_BYTES)); /* drugi raz nic nie tnie */
    g_free(line);
    protocol_response_clear(r);
    CHECK(r->lines == NULL && r->line_count == 0);
    return 0;
}

/* Rozpoznawanie: opcjonalne pola, zakresy, nazwy przyczyn i decyzji. */
static int test_tagger_messages(void)
{
    protocol_message *got = NULL;
    char *line = NULL;
    for (int i = 0; i < PROTOCOL_TAGGER_REASON_COUNT; i++)
        CHECK(protocol_tagger_reason_name((protocol_tagger_reason)i) != NULL);
    for (int i = 0; i < PROTOCOL_WRITE_COUNT; i++)
        CHECK(protocol_write_reason_name((protocol_write_reason)i) != NULL);
    for (int i = 0; i < PROTOCOL_DECISION_COUNT; i++)
        CHECK(protocol_decision_name((protocol_decision)i) != NULL);
    CHECK(protocol_decision_name(PROTOCOL_DECISION_COUNT) == NULL);

    CHECK(parse_str("{\"id\":1,\"cmd\":\"tagger_identify\"}", &got) == PROTOCOL_OK);
    CHECK(got->u.command.uri_count == 0 && !got->u.command.offline);
    protocol_message_free(got);
    /* `tags` niesie wszystkie pola: pominięte to błąd, a nie ciche wyczyszczenie. */
    CHECK(parse_str("{\"id\":1,\"cmd\":\"tagger_decide\",\"args\":{\"items\":[{\"uri\":"
                    "\"local:a\",\"decision\":\"accept\",\"tags\":{\"title\":\"T\"}}]}}",
                    &got) == PROTOCOL_ERR_ARGS);
    protocol_message_free(got);
    CHECK(parse_str("{\"id\":1,\"cmd\":\"tagger_decide\",\"args\":{\"items\":[{\"uri\":"
                    "\"local:a\",\"decision\":\"accept\",\"tags\":{\"artist\":null,\"title\":\"T\","
                    "\"album\":null,\"album_artist\":null,\"track_no\":null,\"track_total\":null,"
                    "\"disc_no\":2,\"disc_total\":null,\"year\":null}}]}}",
                    &got) == PROTOCOL_OK);
    const protocol_tag_decision *d = &got->u.command.decisions[0];
    CHECK(d->has_tags && strcmp(d->title, "T") == 0 && d->artist == NULL && d->disc_no == 2);
    protocol_message_free(got);
    got = NULL;

    static const char *const bad[] = {
        "\"tagger_identify\",\"args\":{\"uris\":[]}",
        "\"tagger_identify\",\"args\":{\"uris\":[5]}",
        "\"tagger_identify\",\"args\":{\"offline\":1}",
        "\"tagger_decide\"",
        "\"tagger_decide\",\"args\":{\"items\":[]}",
        "\"tagger_decide\",\"args\":{\"items\":[5]}",
        "\"tagger_decide\",\"args\":{\"items\":[{\"uri\":\"local:a\",\"decision\":\"none\"}],"
        "\"batch\":-1}",
        "\"tagger_decide\",\"args\":{\"items\":[{\"uri\":\"local:a\",\"decision\":\"none\"}],"
        "\"batch\":\"x\"}",
        "\"tagger_decide\",\"args\":{\"items\":[{\"uri\":\"local:a\"}]}",
        "\"tagger_decide\",\"args\":{\"items\":[{\"decision\":\"none\"}]}",
        "\"tagger_decide\",\"args\":{\"items\":[{\"uri\":\"local:a\",\"decision\":\"tak\"}]}",
        "\"tagger_decide\",\"args\":{\"items\":[{\"uri\":\"local:a\",\"decision\":\"none\","
        "\"tags\":5}]}",
        "\"tagger_decide\",\"args\":{\"items\":[{\"uri\":\"local:a\",\"decision\":\"none\","
        "\"tags\":{\"year\":-1}}]}",
        "\"tagger_decide\",\"args\":{\"items\":[{\"uri\":\"local:a\",\"decision\":\"none\","
        "\"tags\":{\"year\":\"1997\"}}]}",
        "\"tagger_set_user_key\"",
        "\"tagger_set_user_key\",\"args\":{\"key\":null}",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(bad); i++) {
        char *text = g_strdup_printf("{\"id\":1,\"cmd\":%s}", bad[i]);
        const int rc = parse_str(text, &got);
        if (rc != PROTOCOL_ERR_ARGS)
            fprintf(stderr, "%s → %d\n", text, rc);
        g_free(text);
        CHECK(rc == PROTOCOL_ERR_ARGS);
        protocol_message_free(got);
        got = NULL;
    }

    protocol_tag_decision many[PROTOCOL_DECIDE_MAX + 1];
    for (size_t i = 0; i < G_N_ELEMENTS(many); i++)
        many[i] = (protocol_tag_decision){.uri = "local:a"};
    protocol_message m = {.kind = PROTOCOL_MSG_COMMAND};
    m.u.command.id = 1;
    m.u.command.cmd = PROTOCOL_CMD_TAGGER_DECIDE;
    m.u.command.decisions = many;
    m.u.command.decision_count = PROTOCOL_DECIDE_MAX + 1;
    CHECK(protocol_serialize(&m, &line, NULL) == PROTOCOL_ERR_INVAL);
    m.u.command.decision_count = PROTOCOL_DECIDE_MAX;
    CHECK(roundtrip(&m, &got) == 0 && got->u.command.decision_count == PROTOCOL_DECIDE_MAX);
    protocol_message_free(got);
    return 0;
}

int main(void)
{
    static int (*const tests[])(void) = {
        test_names,
        test_commands,
        test_responses,
        test_events,
        test_hello_events,
        test_doc_examples,
        test_uri,
        test_modes_messages,
        test_malicious,
        test_tolerated,
        test_parse_info,
        test_error_response,
        test_serialize_invalid,
        test_line_limit,
        test_deep_nesting,
        test_framer,
        test_fuzz,
        test_library_messages,
        test_queue_list,
        test_playlist_messages,
        test_queue_edit_messages,
        test_lyrics_messages,
        test_tagger_messages,
    };

    for (size_t i = 0; i < G_N_ELEMENTS(tests); i++) {
        if (tests[i]() != 0)
            return 1;
    }
    return 0;
}
