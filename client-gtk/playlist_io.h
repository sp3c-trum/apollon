/*
 * playlist_io — import i eksport playlist M3U/M3U8 w GUI (M6.7), bez
 * widżetów: plik czyta i pisze GTask (common/m3u.c), playlistę tworzy demon
 * (playlist_create + playlist_add w częściach przez gui_send_uris).
 *
 * Import: plik → m3u_import (uri local: znalezionych i brakujących, w
 * kolejności pliku) → playlist_create(nazwa z #PLAYLIST albo pliku) →
 * playlist_add. Brakujące pliki są pozycjami niedostępnymi, pliki spoza
 * biblioteki — „poza biblioteką” (playlist_read). Adresy http(s) pomijane.
 *
 * Eksport: playlista z bazy (playlist_read_get) → #EXTINF z tagów biblioteki
 * (pozycje spoza niej bez #EXTINF) → m3u_export_file.
 */
#ifndef APOLLON_PLAYLIST_IO_H
#define APOLLON_PLAYLIST_IO_H

#include <gio/gio.h>

#include "gui_send.h"
#include "m3u.h"

G_BEGIN_DECLS

#define PLAYLIST_IO_ERROR (playlist_io_error_quark())
GQuark playlist_io_error_quark(void);

/* Czy plik wygląda na playlistę M3U (rozszerzenie .m3u albo .m3u8). */
gboolean playlist_io_is_m3u(GFile *file);

/* Odczyt pliku w wątku; wynik m3u_import* (m3u_import_free) albo błąd z opisem. */
void playlist_io_read(GFile *file, GCancellable *cancel, GAsyncReadyCallback done, gpointer user);
m3u_import *playlist_io_read_finish(GAsyncResult *res, GError **error);
void m3u_import_free(m3u_import *imp);

/*
 * Koniec importu: playlist_id > 0, gdy playlista powstała (także przy błędzie
 * w trakcie dodawania — wtedy added < imp->count i error != NULL).
 */
typedef void (*playlist_io_import_fn)(int64_t playlist_id, size_t added, const char *error,
                                      gpointer user);

/* playlist_create + playlist_add (imp kopiowany). imp->count == 0: done(0, 0, NULL) od razu. */
void playlist_io_send(const gui_sender *sender, const m3u_import *imp, playlist_io_import_fn done,
                      gpointer user);

/* Zapis playlisty `id` z bazy `db_path` do pliku w wątku; wynik: ile utworów zapisano. */
void playlist_io_export(const char *db_path, int64_t id, GFile *file, gboolean relative,
                        GCancellable *cancel, GAsyncReadyCallback done, gpointer user);
gssize playlist_io_export_finish(GAsyncResult *res, GError **error);

G_END_DECLS

#endif
