/*
 * client-gtk/playlist_model.c na bazie z daemon/db.h, pętla GLib bez okna:
 *  - lista playlist: odczyt w tle, zbijanie zleceń, scalanie po id (zmiana
 *    nazwy = notify na tym samym obiekcie, nowa i usunięta playlista),
 *    mozaika;
 *  - pozycje: odczyt, scalanie po id pozycji — przestawienie i dodanie
 *    zostawiają te same obiekty, items-changed tylko w zmienionym środku.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "db.h"
#include "platform/startup.h"
#include "playlist_model.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

static bool spin_until(bool (*cond)(void *), void *data)
{
    const gint64 end = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
    while (!cond(data)) {
        if (g_get_monotonic_time() > end)
            return false;
        g_main_context_iteration(NULL, FALSE);
        g_usleep(500);
    }
    return true;
}

static bool not_busy(void *data)
{
    return !apollon_playlists_is_busy(data);
}

static bool refreshed(ApollonPlaylists *pl)
{
    apollon_playlists_refresh(pl);
    return spin_until(not_busy, pl);
}

/* Utwór albumu `album` z okładką `cover` (0 = bez). */
static int put_track(db *d, int64_t folder, const char *name, const char *album, int64_t cover)
{
    char uri[64], path[64];
    g_snprintf(uri, sizeof(uri), "local:C:/M/%s.flac", name);
    g_snprintf(path, sizeof(path), "C:/M/%s.flac", name);
    db_track t;
    memset(&t, 0, sizeof(t));
    t.uri = uri;
    t.path = path;
    t.folder_id = folder;
    t.title = name;
    t.artist = "W";
    t.album_artist = "W";
    t.album = album;
    t.duration_ms = 1000;
    t.cover_id = cover;
    t.rg_track_gain = t.rg_track_peak = t.rg_album_gain = t.rg_album_peak = NAN;
    return db_track_put(d, &t, NULL);
}

typedef struct {
    apollon_playlist_items *result;
    bool done;
} read_wait;

static void on_items(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)source;
    read_wait *w = user;
    w->result = apollon_playlist_items_read_finish(res);
    w->done = true;
}

static bool read_finished(void *data)
{
    return ((read_wait *)data)->done;
}

/* Odczyt pozycji i scalenie do `store`; false przy błędzie. */
static bool read_merge(const char *path, int64_t id, GListStore *store)
{
    read_wait w = {0};
    apollon_playlist_items_read(path, id, NULL, on_items, &w);
    if (!spin_until(read_finished, &w) || w.result == NULL || w.result->rc != 0 ||
        !w.result->found) {
        apollon_playlist_items_free(w.result);
        return false;
    }
    apollon_playlist_entries_merge(store, w.result->items, w.result->count);
    apollon_playlist_items_free(w.result);
    return true;
}

typedef struct {
    guint calls;
    guint position, removed, added; /* ostatnie items-changed */
} changes;

static void on_items_changed(GListModel *m, guint position, guint removed, guint added,
                             gpointer user)
{
    (void)m;
    changes *c = user;
    c->calls++;
    c->position = position;
    c->removed = removed;
    c->added = added;
}

static guint revisions;

static void on_revision(GObject *o, GParamSpec *p, gpointer user)
{
    (void)o;
    (void)p;
    (void)user;
    revisions++;
}

static gpointer item_at(GListModel *m, guint i)
{
    gpointer o = g_list_model_get_item(m, i);
    g_object_unref(o); /* lista trzyma referencję */
    return o;
}

static const char *title_at(GListModel *m, guint i)
{
    return apollon_playlist_entry_get_title(item_at(m, i));
}

int main(int argc, char **argv)
{
    platform_console_init();
    (void)argc;
    (void)argv;
    char *dir = g_dir_make_tmp("playlist-model-XXXXXX", NULL);
    char *path = g_build_filename(dir, "baza.db", NULL);
    db *d = NULL;
    ApollonPlaylists *pl = NULL;
    GListStore *store = g_list_store_new(APOLLON_TYPE_PLAYLIST_ENTRY);
    changes ch = {0};
    int64_t folder = 0, cover = 0, a = 0, b = 0, c = 0;
    gpointer first = NULL, keep[5] = {NULL};

    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/M", &folder) == DB_OK);
    CHECK(db_cover_put(d, "okladka", "image/jpeg", 10, 10, &cover) == DB_OK);
    const char *names[] = {"t0", "t1", "t2", "t3", "t4"};
    for (int i = 0; i < 5; i++)
        CHECK(put_track(d, folder, names[i], i < 2 ? "Album A" : "Album B", i < 2 ? cover : 0) ==
              DB_OK);
    CHECK(db_playlist_create(d, "Beta", NULL, &b) == DB_OK);
    CHECK(db_playlist_create(d, "Alfa", "opis", &a) == DB_OK);
    char *uris[] = {"local:C:/M/t0.flac", "local:C:/M/t1.flac", "local:C:/M/t2.flac",
                    "local:C:/M/t3.flac", "local:C:/M/t4.flac", NULL};
    CHECK(db_playlist_add(d, a, uris, 5, -1) == DB_OK);

    /* Lista playlist: po nazwie, mozaika, liczniki. */
    pl = apollon_playlists_new(path);
    CHECK(apollon_playlists_get_error(pl) == -1);
    apollon_playlists_refresh(pl);
    apollon_playlists_refresh(pl); /* w trakcie: jedno kolejne */
    apollon_playlists_refresh(pl);
    CHECK(spin_until(not_busy, pl));
    CHECK(apollon_playlists_get_reads(pl) == 2);
    GListModel *list = apollon_playlists_get_list(pl);
    CHECK(g_list_model_get_n_items(list) == 2);
    ApollonPlaylistInfo *alfa = item_at(list, 0);
    CHECK(apollon_playlist_info_get_id(alfa) == a);
    CHECK(g_strcmp0(apollon_playlist_info_get_description(alfa), "opis") == 0);
    CHECK(apollon_playlist_info_get_items(alfa) == 5);
    CHECK(apollon_playlist_info_get_duration_ms(alfa) == 5000);
    const char *const *mosaic = apollon_playlist_info_get_mosaic(alfa);
    CHECK(mosaic[0] != NULL && strcmp(mosaic[0], "okladka") == 0 && mosaic[1] == NULL);
    CHECK(apollon_playlists_find(pl, b) == item_at(list, 1));
    CHECK(apollon_playlists_find(pl, 999) == NULL);

    /* Zmiana nazwy: ten sam obiekt, notify, przeniesienie na miejsce w kolejności. */
    g_signal_connect(alfa, "notify::revision", G_CALLBACK(on_revision), NULL);
    CHECK(db_playlist_rename(d, a, "Gamma") == DB_OK);
    CHECK(refreshed(pl));
    CHECK(revisions == 1);
    CHECK(g_list_model_get_n_items(list) == 2 && item_at(list, 1) == alfa);
    CHECK(strcmp(apollon_playlist_info_get_name(alfa), "Gamma") == 0);
    /* Bez zmian w bazie: nic. */
    CHECK(refreshed(pl));
    CHECK(revisions == 1);
    /* Nowa i usunięta. */
    CHECK(db_playlist_create(d, "Delta", NULL, &c) == DB_OK);
    CHECK(db_playlist_delete(d, b) == DB_OK);
    CHECK(refreshed(pl));
    CHECK(g_list_model_get_n_items(list) == 2 && item_at(list, 0) != alfa &&
          apollon_playlist_info_get_id(item_at(list, 0)) == c && item_at(list, 1) == alfa);

    /* Pozycje: odczyt i scalenie. */
    CHECK(read_merge(path, a, store));
    GListModel *m = G_LIST_MODEL(store);
    CHECK(g_list_model_get_n_items(m) == 5);
    for (guint i = 0; i < 5; i++)
        keep[i] = item_at(m, i);
    first = keep[0];
    CHECK(strcmp(title_at(m, 0), "t0") == 0 &&
          strcmp(apollon_playlist_entry_get_cover(first), "okladka") == 0);
    CHECK(apollon_playlist_entry_get_album_id(first) > 0);
    CHECK(apollon_playlist_entry_get_cover(item_at(m, 3)) == NULL);
    g_signal_connect(store, "items-changed", G_CALLBACK(on_items_changed), &ch);

    /* Przestawienie t3 przed t1: zmienia się tylko środek 1…3, te same obiekty. */
    int64_t ids[] = {apollon_playlist_entry_get_item_id(keep[3])};
    bool moved = false;
    CHECK(db_playlist_move(d, a, ids, 1, 1, &moved) == DB_OK && moved);
    CHECK(read_merge(path, a, store));
    CHECK(ch.calls == 1 && ch.position == 1 && ch.removed == 3 && ch.added == 3);
    CHECK(item_at(m, 0) == keep[0] && item_at(m, 1) == keep[3] && item_at(m, 2) == keep[1] &&
          item_at(m, 3) == keep[2] && item_at(m, 4) == keep[4]);
    CHECK(apollon_playlist_entry_get_position(keep[3]) == 1 &&
          apollon_playlist_entry_get_position(keep[2]) == 3);

    /* Ten sam odczyt jeszcze raz: bez items-changed. */
    CHECK(read_merge(path, a, store));
    CHECK(ch.calls == 1);

    /* Dodanie na koniec i utwór znika z biblioteki: stare obiekty zostają. */
    char *more[] = {"local:C:/M/t0.flac", NULL};
    CHECK(db_playlist_add(d, a, more, 1, -1) == DB_OK);
    CHECK(db_track_remove(d, "local:C:/M/t4.flac") == DB_OK);
    CHECK(read_merge(path, a, store));
    CHECK(ch.calls == 2 && ch.position == 5 && ch.removed == 0 && ch.added == 1);
    CHECK(g_list_model_get_n_items(m) == 6 && item_at(m, 4) == keep[4]);
    CHECK(!apollon_playlist_entry_get_available(keep[4]));
    CHECK(item_at(m, 5) != keep[0] &&
          g_strcmp0(apollon_playlist_entry_get_uri(item_at(m, 5)), "local:C:/M/t0.flac") == 0);

    /* Usunięta playlista: found = false. */
    {
        read_wait w = {0};
        apollon_playlist_items_read(path, b, NULL, on_items, &w);
        CHECK(spin_until(read_finished, &w));
        const bool gone = w.result != NULL && w.result->rc == 0 && !w.result->found;
        apollon_playlist_items_free(w.result);
        CHECK(gone);
    }

out:
    g_clear_object(&store);
    g_clear_object(&pl);
    db_close(d);
    g_remove(path);
    char *covers = g_build_filename(dir, "covers", NULL);
    g_rmdir(covers);
    g_free(covers);
    g_rmdir(dir);
    g_free(path);
    g_free(dir);
    if (failed == 0)
        printf("test_playlist_model: OK\n");
    return failed;
}
