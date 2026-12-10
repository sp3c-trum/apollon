/*
 * Model biblioteki GUI (client-gtk/library_model.h) i granie albumu
 * (client-gtk/album_player.h) na bazie pisanej przez daemon/db.h, w pętli
 * GLib bez okna:
 *  - odczyt, statystyki, uri → album, brak bazy;
 *  - scalanie: drugie odświeżenie z jednym nowym albumem zostawia pozostałe
 *    obiekty (te same wskaźniki), items-changed tylko dla nowej pozycji;
 *    zmiana pola zwykłego = notify bez items-changed; zmiana klucza
 *    sortowania = items-changed (pos, 1, 1) tylko dla tego albumu; usunięcie;
 *  - zmiana roku przy sortowaniu „Rok” (GtkSortListModel + GtkCustomSorter):
 *    album na nowej pozycji, pozostałe obiekty te same;
 *  - zbijanie zleceń odświeżenia, funkcje sortowania;
 *  - album_player: dwa kliknięcia, pierwszy odczyt wolniejszy → gra drugi;
 *    domyślny odczyt daje uri w kolejności albumu.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <sqlite3.h>

#include "album_player.h"
#include "db.h"
#include "db_internal.h"
#include "library_model.h"
#include "platform/startup.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

static void remove_tree(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);
    if (dir != NULL) {
        const char *entry;
        while ((entry = g_dir_read_name(dir)) != NULL) {
            char *child = g_build_filename(path, entry, NULL);
            if (g_file_test(child, G_FILE_TEST_IS_DIR))
                remove_tree(child);
            else
                g_remove(child);
            g_free(child);
        }
        g_dir_close(dir);
    }
    g_rmdir(path);
}

static bool spin_until(bool (*cond)(void *), void *data, int timeout_ms)
{
    const gint64 end = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
    while (!cond(data)) {
        if (g_get_monotonic_time() > end)
            return false;
        g_main_context_iteration(NULL, FALSE);
        g_usleep(500);
    }
    return true;
}

static void spin_for(int ms)
{
    const gint64 end = g_get_monotonic_time() + (gint64)ms * 1000;
    while (g_get_monotonic_time() < end) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(500);
    }
}

static bool library_idle(void *data)
{
    return !apollon_library_is_busy(data);
}

/* Odświeża i czeka na koniec odczytu. */
static bool refresh_wait(ApollonLibrary *lib)
{
    apollon_library_refresh(lib);
    return spin_until(library_idle, lib, 10000);
}

/* ---- zapis --------------------------------------------------------------- */

static int put(db *d, int64_t folder, const char *name, const char *artist, const char *album,
               int year, int track_no)
{
    char *path = g_strdup_printf("C:/M/%s.flac", name);
    char *uri = g_strconcat("local:", path, NULL);
    db_track r;
    memset(&r, 0, sizeof(r));
    r.uri = uri;
    r.path = path;
    r.folder_id = folder;
    r.title = name;
    r.artist = artist;
    r.album = album;
    r.year = year;
    r.disc_no = 1;
    r.track_no = track_no;
    r.duration_ms = 60000;
    r.rg_track_gain = r.rg_track_peak = r.rg_album_gain = r.rg_album_peak = NAN;
    const int rc = db_track_put(d, &r, NULL);
    g_free(uri);
    g_free(path);
    return rc;
}

static bool sql(db *d, const char *query)
{
    char *err = NULL;
    const int rc = sqlite3_exec(db_handle(d), query, NULL, NULL, &err);
    if (rc != SQLITE_OK)
        fprintf(stderr, "SQL: %s\n", err != NULL ? err : "?");
    sqlite3_free(err);
    return rc == SQLITE_OK;
}

/* ---- zapis zdarzeń listy ---------------------------------------------------- */

typedef struct {
    guint pos, removed, added;
} change;

static void on_items_changed(GListModel *model, guint pos, guint removed, guint added,
                             gpointer user)
{
    (void)model;
    change c = {pos, removed, added};
    g_array_append_val((GArray *)user, c);
}

static void on_notify(GObject *object, GParamSpec *pspec, gpointer user)
{
    (void)object;
    g_ptr_array_add(user, g_strdup(pspec->name));
}

static gpointer item_at(GListModel *m, guint i)
{
    gpointer it = g_list_model_get_item(m, i);
    g_object_unref(it); /* lista trzyma referencję */
    return it;
}

static int64_t album_id_by_title(GListModel *albums, const char *title)
{
    for (guint i = 0; i < g_list_model_get_n_items(albums); i++) {
        ApollonAlbumItem *a = item_at(albums, i);
        if (g_strcmp0(apollon_album_item_get_title(a), title) == 0)
            return apollon_album_item_get_id(a);
    }
    return 0;
}

/* ---- model ----------------------------------------------------------------- */

static void test_model(const char *base)
{
    char *path = g_build_filename(base, "model żółty.db", NULL);
    char *missing = g_build_filename(base, "nie ma.db", NULL);
    db *d = NULL;
    ApollonLibrary *lib = NULL, *none = NULL;
    GArray *changes = g_array_new(FALSE, FALSE, sizeof(change));
    GPtrArray *notified = g_ptr_array_new_with_free_func(g_free);
    GtkSortListModel *by_year = NULL;
    gulong handler = 0;
    int64_t folder = 0;
    gpointer before[3] = {NULL};
    GListModel *albums = NULL;

    fprintf(stderr, "model\n");
    /* Brak bazy: pusta biblioteka, a nie błąd. */
    none = apollon_library_new(missing);
    CHECK(apollon_library_get_error(none) == -1);
    CHECK(refresh_wait(none));
    CHECK(apollon_library_get_error(none) == LIBRARY_QUERY_ERR_NO_DB);
    CHECK(g_list_model_get_n_items(apollon_library_get_albums(none)) == 0);
    CHECK(apollon_library_get_stats(none)->folders == 0);

    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/M", &folder) == DB_OK);
    CHECK(put(d, folder, "a1", "Zespół Łąka", "Żółta płyta", 2004, 1) == DB_OK);
    CHECK(put(d, folder, "a2", "Zespół Łąka", "Żółta płyta", 2004, 2) == DB_OK);
    CHECK(put(d, folder, "b1", "Ania", "Bursztyn", 1999, 1) == DB_OK);
    CHECK(put(d, folder, "c1", "Celina", "Cisza", 2010, 1) == DB_OK);
    CHECK(put(d, folder, "s1", "Ania", NULL, 2020, 0) == DB_OK); /* bez albumu */

    lib = apollon_library_new(path);
    albums = apollon_library_get_albums(lib);
    CHECK(refresh_wait(lib));
    CHECK(apollon_library_get_error(lib) == LIBRARY_QUERY_OK);
    CHECK(g_list_model_get_n_items(albums) == 3);
    CHECK(g_list_model_get_n_items(apollon_library_get_tracks(lib)) == 5);
    CHECK(g_list_model_get_n_items(apollon_library_get_artists(lib)) == 3);
    const library_query_stats *st = apollon_library_get_stats(lib);
    CHECK(st->albums == 3 && st->tracks == 5 && st->folders == 1 && st->duration_ms == 300000);
    const int64_t zolta = album_id_by_title(albums, "Żółta płyta");
    CHECK(zolta > 0);
    CHECK(apollon_library_album_for_uri(lib, "local:C:/M/a2.flac") == zolta);
    CHECK(apollon_library_album_for_uri(lib, "local:C:/M/s1.flac") == 0);
    CHECK(apollon_library_album_for_uri(lib, "local:C:/M/nie ma.flac") == 0);
    CHECK(apollon_library_find_album(lib, zolta) != NULL);
    CHECK(apollon_library_find_album(lib, 999999) == NULL);
    ApollonAlbumItem *z = apollon_library_find_album(lib, zolta);
    CHECK(apollon_album_item_get_tracks(z) == 2 && apollon_album_item_get_year(z) == 2004);
    CHECK(g_strcmp0(apollon_album_item_get_artist(z), "Zespół Łąka") == 0);

    for (guint i = 0; i < 3; i++)
        before[i] = item_at(albums, i);
    handler = g_signal_connect(albums, "items-changed", G_CALLBACK(on_items_changed), changes);

    /* Odświeżenie bez zmian: zero items-changed. */
    CHECK(refresh_wait(lib));
    CHECK(changes->len == 0);

    /* Jeden nowy album: pozostałe obiekty te same, items-changed tylko (3, 0, 1). */
    CHECK(put(d, folder, "d1", "Dawid", "Dal", 2015, 1) == DB_OK);
    CHECK(refresh_wait(lib));
    CHECK(g_list_model_get_n_items(albums) == 4);
    for (guint i = 0; i < 3; i++)
        CHECK(item_at(albums, i) == before[i]);
    CHECK(changes->len == 1);
    change c = g_array_index(changes, change, 0);
    CHECK(c.pos == 3 && c.removed == 0 && c.added == 1);
    g_array_set_size(changes, 0);

    /* Zmiana pola, które nie jest kluczem sortowania: notify, bez items-changed. */
    g_signal_connect(z, "notify", G_CALLBACK(on_notify), notified);
    CHECK(put(d, folder, "a3", "Zespół Łąka", "Żółta płyta", 2004, 3) == DB_OK);
    CHECK(refresh_wait(lib));
    CHECK(apollon_library_find_album(lib, zolta) == z);
    CHECK(apollon_album_item_get_tracks(z) == 3);
    CHECK(changes->len == 0);
    CHECK(notified->len == 2); /* tracks, duration-ms */
    g_ptr_array_set_size(notified, 0);

    /* Zmiana tytułu (klucz sortowania): ten sam obiekt, notify, items-changed (pos, 1, 1). */
    char *q = g_strdup_printf("UPDATE albums SET title = 'Żółta płyta (reedycja)' WHERE id = %lld",
                              (long long)zolta);
    const bool updated = sql(d, q);
    g_free(q);
    CHECK(updated);
    CHECK(refresh_wait(lib));
    CHECK(apollon_library_find_album(lib, zolta) == z);
    CHECK(g_strcmp0(apollon_album_item_get_title(z), "Żółta płyta (reedycja)") == 0);
    CHECK(notified->len == 1 && strcmp(notified->pdata[0], "title") == 0);
    CHECK(changes->len == 1);
    c = g_array_index(changes, change, 0);
    CHECK(item_at(albums, c.pos) == z && c.removed == 1 && c.added == 1);
    g_array_set_size(changes, 0);
    g_signal_handlers_disconnect_by_data(z, notified);

    /* Rok przy sortowaniu „Rok”: album przechodzi na początek, reszta nietknięta. */
    GtkCustomSorter *sorter = gtk_custom_sorter_new(apollon_album_compare,
                                                    GINT_TO_POINTER(APOLLON_ALBUM_SORT_YEAR), NULL);
    by_year = gtk_sort_list_model_new(g_object_ref(albums), GTK_SORTER(sorter));
    GListModel *sorted = G_LIST_MODEL(by_year);
    /* Lata: Dal 2015, Cisza 2010, Żółta 2004, Bursztyn 1999. */
    CHECK(g_list_model_get_n_items(sorted) == 4);
    ApollonAlbumItem *last = item_at(sorted, 3);
    CHECK(g_strcmp0(apollon_album_item_get_title(last), "Bursztyn") == 0);
    gpointer others[3] = {item_at(sorted, 0), item_at(sorted, 1), item_at(sorted, 2)};
    q = g_strdup_printf("UPDATE albums SET year = 2030 WHERE id = %lld",
                        (long long)apollon_album_item_get_id(last));
    const bool year_set = sql(d, q);
    g_free(q);
    CHECK(year_set);
    CHECK(refresh_wait(lib));
    CHECK(item_at(sorted, 0) == last && apollon_album_item_get_year(last) == 2030);
    for (guint i = 0; i < 3; i++)
        CHECK(item_at(sorted, i + 1) == others[i]);
    CHECK(changes->len == 1);
    c = g_array_index(changes, change, 0);
    CHECK(item_at(albums, c.pos) == last && c.removed == 1 && c.added == 1);
    for (guint i = 0; i < 4; i++)
        CHECK(i == c.pos || item_at(albums, i) != NULL);
    g_array_set_size(changes, 0);

    /* Usunięcie albumu: znika tylko on. */
    CHECK(db_track_remove(d, "local:C:/M/c1.flac") == DB_OK);
    CHECK(refresh_wait(lib));
    CHECK(g_list_model_get_n_items(albums) == 3);
    CHECK(album_id_by_title(albums, "Cisza") == 0);
    CHECK(changes->len == 1 && g_array_index(changes, change, 0).removed == 1 &&
          g_array_index(changes, change, 0).added == 0);
    CHECK(g_list_model_get_n_items(sorted) == 3);

    /* Zbijanie: trzy zlecenia w trakcie odczytu = jeden odczyt teraz i jeden po nim. */
    const guint reads = apollon_library_get_reads(lib);
    apollon_library_refresh(lib);
    apollon_library_refresh(lib);
    apollon_library_refresh(lib);
    CHECK(spin_until(library_idle, lib, 10000));
    CHECK(apollon_library_get_reads(lib) == reads + 2);

out:
    if (handler != 0)
        g_signal_handler_disconnect(albums, handler);
    g_clear_object(&by_year);
    g_clear_object(&lib);
    g_clear_object(&none);
    db_close(d);
    g_array_unref(changes);
    g_ptr_array_unref(notified);
    g_free(missing);
    g_free(path);
}

/* Funkcje sortowania na obiektach zbudowanych przez model. */
static void test_sorts(const char *base)
{
    char *path = g_build_filename(base, "sortowanie.db", NULL);
    db *d = NULL;
    ApollonLibrary *lib = NULL;
    GtkSortListModel *sorted = NULL;
    int64_t folder = 0;

    fprintf(stderr, "sortowanie\n");
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/M", &folder) == DB_OK);
    /* Kolejność zapisu = kolejność id = kolejność added_at (ustawiana niżej). */
    CHECK(put(d, folder, "1", "beta", "Zima", 2001, 1) == DB_OK);
    CHECK(put(d, folder, "2", "Alfa", "lato", 2005, 1) == DB_OK);
    CHECK(put(d, folder, "3", "Alfa", "Ąbecadło", 1990, 1) == DB_OK);
    CHECK(put(d, folder, "4", NULL, "Bez wykonawcy", 0, 1) == DB_OK);
    CHECK(sql(d, "UPDATE albums SET added_at = id * 100"));
    lib = apollon_library_new(path);
    CHECK(refresh_wait(lib));

    static const struct {
        ApollonAlbumSort sort;
        const char *order;
    } cases[] = {
        /* Wykonawca (bez wielkości liter), w nim rok rosnąco; bez wykonawcy na końcu. */
        {APOLLON_ALBUM_SORT_ARTIST, "Ąbecadło|lato|Zima|Bez wykonawcy"},
        {APOLLON_ALBUM_SORT_TITLE, "Ąbecadło|Bez wykonawcy|lato|Zima"},
        /* Najnowsze najpierw, bez roku na końcu. */
        {APOLLON_ALBUM_SORT_YEAR, "lato|Zima|Ąbecadło|Bez wykonawcy"},
        {APOLLON_ALBUM_SORT_ADDED, "Bez wykonawcy|Ąbecadło|lato|Zima"},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(cases); i++) {
        GtkCustomSorter *sorter =
            gtk_custom_sorter_new(apollon_album_compare, GINT_TO_POINTER(cases[i].sort), NULL);
        g_clear_object(&sorted);
        sorted = gtk_sort_list_model_new(g_object_ref(apollon_library_get_albums(lib)),
                                         GTK_SORTER(sorter));
        GString *order = g_string_new(NULL);
        for (guint j = 0; j < g_list_model_get_n_items(G_LIST_MODEL(sorted)); j++) {
            ApollonAlbumItem *a = item_at(G_LIST_MODEL(sorted), j);
            g_string_append_printf(order, "%s%s", j > 0 ? "|" : "",
                                   apollon_album_item_get_title(a));
        }
        const bool ok = strcmp(order->str, cases[i].order) == 0;
        if (!ok)
            fprintf(stderr, "sortowanie %s: %s\n", apollon_album_sort_name(cases[i].sort),
                    order->str);
        g_string_free(order, TRUE);
        CHECK(ok);
        CHECK(apollon_album_sort_from_name(apollon_album_sort_name(cases[i].sort)) ==
              cases[i].sort);
    }
    CHECK(apollon_album_sort_from_name("nie ma") == APOLLON_ALBUM_SORT_ARTIST);
    CHECK(apollon_album_sort_from_name(NULL) == APOLLON_ALBUM_SORT_ARTIST);

out:
    g_clear_object(&sorted);
    g_clear_object(&lib);
    db_close(d);
    g_free(path);
}

/* ---- album_player ---------------------------------------------------------- */

typedef struct {
    GArray *sent; /* int64_t album_id */
    char **last_uris;
    int reads;
} fake;

typedef struct {
    album_player_read_done done;
    void *token;
    int64_t album_id;
} pending_read;

static gboolean finish_read(gpointer data)
{
    pending_read *r = data;
    char **uris = g_new0(char *, 2);
    uris[0] = g_strdup_printf("local:C:/M/album%lld.flac", (long long)r->album_id);
    r->done(uris, r->token);
    g_free(r);
    return G_SOURCE_REMOVE;
}

/* Album 1 czyta się 300 ms, każdy inny 20 ms. */
static void fake_read(void *user, const char *db_path, int64_t album_id, GCancellable *cancel,
                      album_player_read_done done, void *token)
{
    (void)db_path;
    (void)cancel; /* sztucznie wolny odczyt nie przerywa się sam: liczy się numer zlecenia */
    fake *f = user;
    f->reads++;
    pending_read *r = g_new0(pending_read, 1);
    r->done = done;
    r->token = token;
    r->album_id = album_id;
    g_timeout_add(album_id == 1 ? 300 : 20, finish_read, r);
}

static void fake_send(void *user, int64_t album_id, char **uris)
{
    fake *f = user;
    g_array_append_val(f->sent, album_id);
    g_strfreev(f->last_uris);
    f->last_uris = g_strdupv(uris);
}

static bool sent_one(void *data)
{
    return ((fake *)data)->sent->len >= 1;
}

static void test_player(const char *base)
{
    fake f = {.sent = g_array_new(FALSE, FALSE, sizeof(int64_t))};
    album_player *p = NULL;
    char *path = g_build_filename(base, "granie.db", NULL);
    db *d = NULL;
    ApollonLibrary *lib = NULL;
    int64_t folder = 0;

    fprintf(stderr, "granie albumu\n");
    const album_player_ops ops = {.read = fake_read, .send = fake_send, .user = &f};
    p = album_player_new(NULL, &ops);
    CHECK(album_player_play(p, 1) == 1);
    CHECK(album_player_play(p, 2) == 2);
    spin_for(500); /* oba odczyty skończone */
    CHECK(f.reads == 2);
    CHECK(f.sent->len == 1 && g_array_index(f.sent, int64_t, 0) == 2);
    CHECK(f.last_uris != NULL && strcmp(f.last_uris[0], "local:C:/M/album2.flac") == 0);

    /* Zwolnienie w trakcie odczytu: nic nie zostanie wysłane, bez wycieku. */
    album_player_play(p, 1);
    album_player_free(p);
    p = NULL;
    spin_for(400);
    CHECK(f.sent->len == 1);

    /* Domyślny odczyt z bazy: uri w kolejności albumu. */
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/M", &folder) == DB_OK);
    CHECK(put(d, folder, "t2", "W", "Płyta", 2000, 2) == DB_OK);
    CHECK(put(d, folder, "t1", "W", "Płyta", 2000, 1) == DB_OK);
    lib = apollon_library_new(path);
    CHECK(refresh_wait(lib));
    const int64_t album = album_id_by_title(apollon_library_get_albums(lib), "Płyta");
    CHECK(album > 0);
    const album_player_ops real = {.send = fake_send, .user = &f};
    p = album_player_new(path, &real);
    g_array_set_size(f.sent, 0);
    album_player_play(p, album);
    CHECK(spin_until(sent_one, &f, 10000));
    CHECK(g_array_index(f.sent, int64_t, 0) == album);
    CHECK(g_strv_length(f.last_uris) == 2 && strcmp(f.last_uris[0], "local:C:/M/t1.flac") == 0 &&
          strcmp(f.last_uris[1], "local:C:/M/t2.flac") == 0);

    /* Album bez utworów (nie ma go): nic nie idzie. */
    g_array_set_size(f.sent, 0);
    album_player_play(p, 999999);
    spin_for(300);
    CHECK(f.sent->len == 0);

out:
    album_player_free(p);
    g_clear_object(&lib);
    db_close(d);
    g_free(path);
    g_strfreev(f.last_uris);
    g_array_unref(f.sent);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);

    char *base = g_dir_make_tmp("apollon-model-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    test_model(base);
    test_sorts(base);
    test_player(base);
    remove_tree(base);
    g_free(base);
    if (!failed)
        printf("test_library_model: OK\n");
    return failed;
}
