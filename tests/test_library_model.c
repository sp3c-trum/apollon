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
 *  - wykonawcy: sortowania; „Najczęściej słuchani” zmienia kolejność dopiero
 *    po apollon_library_commit_plays (splice 1→1 tylko zmienionych);
 *  - utwory: sortowania kolumn, tekst do filtra, uri → utwór;
 *  - album_player: dwa kliknięcia, pierwszy odczyt wolniejszy → gra drugi;
 *    domyślny odczyt daje uri w kolejności albumu; start od utworu, losowo
 *    (permutacja), dodaj do kolejki (nie przerywa grania), lista uri.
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
#include "playlist_read.h"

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

/* ---- wykonawcy -------------------------------------------------------------- */

static int play_n(db *d, const char *name, int times)
{
    char *uri = g_strdup_printf("local:C:/M/%s.flac", name);
    db_track_info info;
    memset(&info, 0, sizeof(info));
    int rc = db_track_by_uri(d, uri, &info);
    for (int i = 0; rc == DB_OK && i < times; i++) {
        db_play p;
        memset(&p, 0, sizeof(p));
        p.uri = uri;
        p.track_id = info.id;
        p.started_at = 1765300000 + i;
        p.listened_ms = 60000;
        p.duration_ms = 60000;
        p.completed = p.counted = true;
        rc = db_play_add(d, &p, NULL);
    }
    db_track_info_clear(&info);
    g_free(uri);
    return rc;
}

static char *names_of(GListModel *m)
{
    GString *s = g_string_new(NULL);
    for (guint i = 0; i < g_list_model_get_n_items(m); i++)
        g_string_append_printf(s, "%s%s", i > 0 ? "|" : "",
                               apollon_artist_item_get_name(item_at(m, i)));
    return g_string_free(s, FALSE);
}

static bool order_is(GListModel *m, const char *want)
{
    char *got = names_of(m);
    const bool ok = strcmp(got, want) == 0;
    if (!ok)
        fprintf(stderr, "kolejność: %s (oczekiwano %s)\n", got, want);
    g_free(got);
    return ok;
}

static void test_artists(const char *base)
{
    char *path = g_build_filename(base, "wykonawcy.db", NULL);
    db *d = NULL;
    ApollonLibrary *lib = NULL;
    GtkSortListModel *by_plays = NULL, *by_albums = NULL, *by_name = NULL;
    GArray *changes = g_array_new(FALSE, FALSE, sizeof(change));
    gulong handler = 0;
    int64_t folder = 0;
    GListModel *artists = NULL;

    fprintf(stderr, "wykonawcy\n");
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/M", &folder) == DB_OK);
    CHECK(put(d, folder, "w1", "Wilga", "Pierwsza", 2001, 1) == DB_OK);
    CHECK(put(d, folder, "w2", "Wilga", "Druga", 2002, 1) == DB_OK);
    CHECK(put(d, folder, "p1", "Pasmo", "Pola", 2024, 1) == DB_OK);
    CHECK(put(d, folder, "a1", "ania", "Szron", 2023, 1) == DB_OK);
    CHECK(play_n(d, "p1", 3) == DB_OK && play_n(d, "w1", 1) == DB_OK);

    lib = apollon_library_new(path);
    artists = apollon_library_get_artists(lib);
    CHECK(refresh_wait(lib));
    GtkCustomSorter *s1 = gtk_custom_sorter_new(apollon_artist_compare,
                                                GINT_TO_POINTER(APOLLON_ARTIST_SORT_NAME), NULL);
    by_name = gtk_sort_list_model_new(g_object_ref(artists), GTK_SORTER(s1));
    GtkCustomSorter *s2 = gtk_custom_sorter_new(apollon_artist_compare,
                                                GINT_TO_POINTER(APOLLON_ARTIST_SORT_PLAYS), NULL);
    by_plays = gtk_sort_list_model_new(g_object_ref(artists), GTK_SORTER(s2));
    GtkCustomSorter *s3 = gtk_custom_sorter_new(apollon_artist_compare,
                                                GINT_TO_POINTER(APOLLON_ARTIST_SORT_ALBUMS), NULL);
    by_albums = gtk_sort_list_model_new(g_object_ref(artists), GTK_SORTER(s3));

    CHECK(order_is(G_LIST_MODEL(by_name), "ania|Pasmo|Wilga"));
    CHECK(order_is(G_LIST_MODEL(by_plays), "Pasmo|Wilga|ania"));
    CHECK(order_is(G_LIST_MODEL(by_albums), "Wilga|ania|Pasmo"));
    ApollonArtistItem *ania = item_at(G_LIST_MODEL(by_name), 0);
    CHECK(apollon_artist_item_get_plays(ania) == 0);
    CHECK(apollon_artist_sort_from_name("plays") == APOLLON_ARTIST_SORT_PLAYS);
    CHECK(apollon_artist_sort_from_name("x") == APOLLON_ARTIST_SORT_NAME);
    CHECK(strcmp(apollon_artist_sort_name(APOLLON_ARTIST_SORT_ALBUMS), "albums") == 0);

    /* Nowe odsłuchania: liczba widoczna od razu, kolejność dopiero po commit_plays. */
    handler = g_signal_connect(artists, "items-changed", G_CALLBACK(on_items_changed), changes);
    CHECK(play_n(d, "a1", 5) == DB_OK);
    CHECK(refresh_wait(lib));
    CHECK(apollon_artist_item_get_plays(ania) == 5);
    CHECK(changes->len == 0);
    CHECK(order_is(G_LIST_MODEL(by_plays), "Pasmo|Wilga|ania"));
    apollon_library_commit_plays(lib);
    CHECK(changes->len == 1); /* tylko ania */
    change c = g_array_index(changes, change, 0);
    CHECK(item_at(artists, c.pos) == ania && c.removed == 1 && c.added == 1);
    CHECK(order_is(G_LIST_MODEL(by_plays), "ania|Pasmo|Wilga"));
    g_array_set_size(changes, 0);
    apollon_library_commit_plays(lib); /* nic się nie zmieniło */
    CHECK(changes->len == 0);
    CHECK(apollon_library_find_artist(lib, apollon_artist_item_get_id(ania)) == ania);
    CHECK(apollon_library_find_artist(lib, 999999) == NULL);

out:
    if (handler != 0)
        g_signal_handler_disconnect(artists, handler);
    g_clear_object(&by_name);
    g_clear_object(&by_plays);
    g_clear_object(&by_albums);
    g_clear_object(&lib);
    db_close(d);
    g_array_unref(changes);
    g_free(path);
}

/* ---- utwory ------------------------------------------------------------------ */

static char *titles_of(GListModel *m)
{
    GString *s = g_string_new(NULL);
    for (guint i = 0; i < g_list_model_get_n_items(m); i++)
        g_string_append_printf(s, "%s%s", i > 0 ? "|" : "",
                               apollon_track_item_get_title(item_at(m, i)));
    return g_string_free(s, FALSE);
}

static void test_tracks(const char *base)
{
    char *path = g_build_filename(base, "utwory.db", NULL);
    db *d = NULL;
    ApollonLibrary *lib = NULL;
    GtkSortListModel *sorted = NULL;
    int64_t folder = 0;

    fprintf(stderr, "utwory\n");
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/M", &folder) == DB_OK);
    /* put: tytuł = nazwa pliku, czas 60 s. */
    CHECK(put(d, folder, "Żuraw", "Pasmo", "Pola", 2024, 2) == DB_OK);
    CHECK(put(d, folder, "Iskra", "Pasmo", "Pola", 2024, 1) == DB_OK);
    CHECK(put(d, folder, "ballada", "Ania", "Szron", 2019, 1) == DB_OK);
    CHECK(put(d, folder, "Cisza", NULL, NULL, 0, 0) == DB_OK);
    CHECK(sql(d, "UPDATE tracks SET duration_ms = id * 1000, added_at = 1000 - id"));
    lib = apollon_library_new(path);
    CHECK(refresh_wait(lib));
    GListModel *tracks = apollon_library_get_tracks(lib);

    static const struct {
        ApollonTrackSort sort;
        const char *order;
    } cases[] = {
        {APOLLON_TRACK_SORT_TITLE, "ballada|Cisza|Iskra|Żuraw"},
        /* Wykonawca, w nim album i ścieżka; bez wykonawcy na końcu. */
        {APOLLON_TRACK_SORT_ARTIST, "ballada|Iskra|Żuraw|Cisza"},
        {APOLLON_TRACK_SORT_ALBUM, "Iskra|Żuraw|ballada|Cisza"},
        {APOLLON_TRACK_SORT_YEAR, "ballada|Iskra|Żuraw|Cisza"},
        {APOLLON_TRACK_SORT_DURATION, "Żuraw|Iskra|ballada|Cisza"},
        {APOLLON_TRACK_SORT_ADDED, "Cisza|ballada|Iskra|Żuraw"},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(cases); i++) {
        GtkCustomSorter *sorter =
            gtk_custom_sorter_new(apollon_track_compare, GINT_TO_POINTER(cases[i].sort), NULL);
        g_clear_object(&sorted);
        sorted = gtk_sort_list_model_new(g_object_ref(tracks), GTK_SORTER(sorter));
        char *order = titles_of(G_LIST_MODEL(sorted));
        const bool ok = strcmp(order, cases[i].order) == 0;
        if (!ok)
            fprintf(stderr, "utwory %s: %s\n", apollon_track_sort_name(cases[i].sort), order);
        g_free(order);
        CHECK(ok);
        CHECK(apollon_track_sort_from_name(apollon_track_sort_name(cases[i].sort)) ==
              cases[i].sort);
    }
    CHECK(apollon_track_sort_from_name(NULL) == APOLLON_TRACK_SORT_ARTIST);

    ApollonTrackItem *t = apollon_library_find_track(lib, "local:C:/M/Żuraw.flac");
    CHECK(t != NULL && strcmp(apollon_track_item_get_title(t), "Żuraw") == 0);
    CHECK(strcmp(apollon_track_item_get_folded(t), "zuraw\npasmo\npola") == 0);
    CHECK(apollon_track_item_get_year(t) == 2024 && apollon_track_item_get_track_no(t) == 2);
    CHECK(apollon_track_item_get_artist_id(t) > 0 &&
          apollon_track_item_get_artist_id(t) == apollon_track_item_get_album_artist_id(t));
    CHECK(apollon_library_find_track(lib, "local:C:/M/nie ma.flac") == NULL);
    ApollonTrackItem *cisza = apollon_library_find_track(lib, "local:C:/M/Cisza.flac");
    CHECK(cisza != NULL && strcmp(apollon_track_item_get_folded(cisza), "cisza\n\n") == 0);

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
    int last_index, last_action;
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
    const int n = r->album_id == 7 ? 5 : 1;
    char **uris = g_new0(char *, n + 1);
    for (int i = 0; i < n; i++)
        uris[i] = n == 1 ? g_strdup_printf("local:C:/M/album%lld.flac", (long long)r->album_id)
                         : g_strdup_printf("local:C:/M/t%d.flac", i);
    r->done(uris, r->token);
    g_free(r);
    return G_SOURCE_REMOVE;
}

/* Album 1 czyta się 300 ms, każdy inny 20 ms; album 7 ma pięć utworów. */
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

static void fake_send(void *user, int64_t album_id, char **uris, int play_index, int action)
{
    fake *f = user;
    f->last_index = play_index;
    f->last_action = action;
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
    const album_player_ops ops = {.read = fake_read,
                                  .read_playlist = fake_read,
                                  .send = fake_send,
                                  .user = &f,
                                  .shuffle_seed = 42};
    p = album_player_new(NULL, &ops);
    CHECK(album_player_play(p, 1) == 1);
    CHECK(album_player_play(p, 2) == 2);
    spin_for(500); /* oba odczyty skończone */
    CHECK(f.reads == 2);
    CHECK(f.sent->len == 1 && g_array_index(f.sent, int64_t, 0) == 2);
    CHECK(f.last_uris != NULL && strcmp(f.last_uris[0], "local:C:/M/album2.flac") == 0);

    /* „Odtwórz” bez wybranego utworu: w trybie losowym start losuje demon. */
    CHECK(f.last_index == 0 && f.last_action == ALBUM_PLAYER_START);

    /* Playlista (M12.3): późniejsza od wolnego albumu wygrywa, idzie bez albumu, od początku. */
    g_array_set_size(f.sent, 0);
    album_player_play(p, 1);
    album_player_play_playlist(p, 7);
    spin_for(500);
    CHECK(f.sent->len == 1 && g_array_index(f.sent, int64_t, 0) == 0);
    CHECK(g_strv_length(f.last_uris) == 5 && f.last_index == 0);
    CHECK(f.last_action == ALBUM_PLAYER_START);
    char **again = g_strdupv(f.last_uris);
    album_player_play_uris(p, again, -1);
    CHECK(f.last_index == 0 && f.last_action == ALBUM_PLAYER_START);
    album_player_play_uris(p, again, 0);
    g_strfreev(again);
    CHECK(f.last_index == 0 && f.last_action == ALBUM_PLAYER_REPLACE);

    /* Start od utworu: indeks na liście albumu; nieznany utwór → 0. */
    g_array_set_size(f.sent, 0);
    album_player_play_from(p, 7, "local:C:/M/t3.flac");
    CHECK(spin_until(sent_one, &f, 2000));
    CHECK(f.last_index == 3 && f.last_action == ALBUM_PLAYER_REPLACE);
    g_array_set_size(f.sent, 0);
    album_player_play_from(p, 7, "local:C:/M/obcy.flac");
    CHECK(spin_until(sent_one, &f, 2000) && f.last_index == 0);

    /* Losowo: kolejność albumu i losowa pozycja startu; tasuje demon. */
    g_array_set_size(f.sent, 0);
    album_player_shuffle(p, 7);
    CHECK(spin_until(sent_one, &f, 2000));
    CHECK(f.last_action == ALBUM_PLAYER_SHUFFLE && g_strv_length(f.last_uris) == 5);
    for (int i = 0; i < 5; i++) {
        int k = -1;
        CHECK(sscanf(f.last_uris[i], "local:C:/M/t%d.flac", &k) == 1 && k == i);
    }
    /* Start losowy: przez 40 prób każdy z pięciu utworów choć raz. */
    unsigned starts = 0;
    char **five = g_strdupv(f.last_uris);
    for (int i = 0; i < 40; i++) {
        album_player_shuffle_uris(p, five);
        CHECK(f.last_action == ALBUM_PLAYER_SHUFFLE && f.last_index >= 0 && f.last_index < 5);
        starts |= 1u << f.last_index;
    }
    g_strfreev(five);
    CHECK(starts == 31);

    /* Dodaj do kolejki nie przerywa grania i samo nie jest przerywane. */
    g_array_set_size(f.sent, 0);
    album_player_play(p, 1); /* wolny odczyt */
    album_player_enqueue(p, 2);
    spin_for(500);
    CHECK(f.sent->len == 2);
    CHECK(g_array_index(f.sent, int64_t, 0) == 2 && g_array_index(f.sent, int64_t, 1) == 1);
    CHECK(f.last_action == ALBUM_PLAYER_START);
    g_array_set_size(f.sent, 0);
    album_player_enqueue(p, 2);
    album_player_play(p, 3); /* granie po dodaniu nie anuluje dodania */
    spin_for(200);
    CHECK(f.sent->len == 2);

    /* Lista uri: od razu, z indeksem; anuluje trwający odczyt albumu. */
    g_array_set_size(f.sent, 0);
    album_player_play(p, 1);
    char *single[] = {"local:C:/M/sam.flac", NULL};
    album_player_play_uris(p, single, 0);
    CHECK(f.sent->len == 1 && g_array_index(f.sent, int64_t, 0) == 0);
    spin_for(400);
    CHECK(f.sent->len == 1);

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

    /* Polubione z bazy: ostatnio polubiony pierwszy, bez pozycji spoza biblioteki. */
    char *liked[] = {"local:C:/M/t2.flac", "local:C:/M/nie-ma.flac"};
    CHECK(db_like_add(d, liked, 2, NULL) == DB_OK);
    g_array_set_size(f.sent, 0);
    album_player_play_playlist(p, PLAYLIST_READ_LIKES_ID);
    CHECK(spin_until(sent_one, &f, 10000));
    CHECK(g_strv_length(f.last_uris) == 1 && strcmp(f.last_uris[0], "local:C:/M/t2.flac") == 0);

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
    test_artists(base);
    test_tracks(base);
    test_player(base);
    remove_tree(base);
    g_free(base);
    if (!failed)
        printf("test_library_model: OK\n");
    return failed;
}
