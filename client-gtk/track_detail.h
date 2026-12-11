/*
 * track_detail — opis jednego utworu z bazy (library_query_track_detail)
 * w wątku GTask, jedno zlecenie naraz na „gniazdo”. Nowe zlecenie unieważnia
 * poprzednie; wynik starszego jest wyrzucany. Bez GTK (miniodtwarzacz
 * i powiadomienia).
 */
#ifndef APOLLON_TRACK_DETAIL_H
#define APOLLON_TRACK_DETAIL_H

#include <gio/gio.h>

#include "library_query.h"

/*
 * rc: LIBRARY_QUERY_OK albo błąd odczytu; detail ważne tylko w callbacku
 * (detail->found = false: utworu nie ma w bibliotece). Callback przychodzi
 * w wątku, który zlecił odczyt (jego thread-default context), tylko dla
 * ostatniego, nieodwołanego zlecenia.
 */
typedef void (*track_detail_fn)(int rc, const library_query_detail *detail, gpointer user);

/* Gniazdo w strukturze właściciela; zerowe = puste. Przed zwolnieniem: track_detail_cancel. */
typedef struct {
    GCancellable *cancel;
    guint serial;
} track_detail_slot;

void track_detail_load(track_detail_slot *slot, const char *db_path, const char *uri,
                       track_detail_fn fn, gpointer user);

/* Odwołuje zlecenie w toku (callback już nie przyjdzie). */
void track_detail_cancel(track_detail_slot *slot);

#endif
