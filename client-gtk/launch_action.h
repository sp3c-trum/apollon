/*
 * launch_action — opcja apollon --action=… (lista skoków paska zadań) i ta
 * sama treść w prośbie do działającej kopii (platform/single_instance.h):
 *
 *   play-pause | next | prev | mini | album:<id> | playlist:<id>
 */
#ifndef APOLLON_GUI_LAUNCH_ACTION_H
#define APOLLON_GUI_LAUNCH_ACTION_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    LAUNCH_ACTION_NONE,
    LAUNCH_ACTION_PLAY_PAUSE,
    LAUNCH_ACTION_NEXT,
    LAUNCH_ACTION_PREV,
    LAUNCH_ACTION_MINI,
    LAUNCH_ACTION_ALBUM,
    LAUNCH_ACTION_PLAYLIST,
} launch_action_kind;

typedef struct {
    launch_action_kind kind;
    int64_t id; /* ALBUM, PLAYLIST: > 0; inaczej 0 */
} launch_action;

/* Dokładnie jedna z postaci wyżej, bez odstępów. false: *out = NONE. */
bool launch_action_parse(const char *text, launch_action *out);
/* Odwrotność; NULL dla NONE. g_free(). */
char *launch_action_format(launch_action action);

#endif
