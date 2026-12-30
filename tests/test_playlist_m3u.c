/*
 * Import i eksport M3U w prawdziwym oknie (M6.7), na bazie z daemon/db.h
 * i prawdziwych plikach w folderze z polskimi znakami. Polecenia idą przez
 * wstrzyknięty gui_sender, który robi to, co demon (db_playlist_create /
 * db_playlist_add), i odpowiada w idle:
 *  1. import pliku (względne ścieżki z \ i /, utwór z biblioteki, plik spoza
 *     biblioteki, brakujący, http): playlist_create z nazwą z pliku, toast
 *     „Zaimportowano 3 z 4 utworów (1 nie znaleziono), pominięto…”, strona
 *     playlisty otwarta; wiersz spoza biblioteki z nazwą pliku i „Poza
 *     biblioteką” gra, brakujący jest niedostępny i nie gra;
 *  2. upuszczenie plików na okno (ten sam cel co folder do biblioteki):
 *     .m3u8 importowany, sam .txt tylko toast; plik z samymi adresami —
 *     toast bez playlisty;
 *  3. „Eksportuj…”: okno z wyborem ścieżek; zapis (względne i bezwzględne),
 *     toast „Zapisano 4 utwory do „…””, ponowny import daje te same uri;
 *  4. przycisk importu w panelu aktywny tylko z połączeniem.
 * Ostrzeżenia i critical GTK są fatalne. Bez ekranu: SKIP.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "db.h"
#include "db_read.h"
#include "m3u.h"
#include "platform/startup.h"
#include "playlist_read.h"
#include "playlist_row.h"
#include "ui_text.h"
#include "uri.h"
#include "window.h"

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

static bool write_bytes(const char *path, const char *data, size_t len)
{
    char *parent = g_path_get_dirname(path);
    g_mkdir_with_parents(parent, 0755);
    g_free(parent);
    FILE *f = g_fopen(path, "wb");
    if (f == NULL)
        return false;
    const bool ok = fwrite(data, 1, len, f) == len;
    return fclose(f) == 0 && ok;
}

static char *uri_of(const char *path)
{
    char *canon = uri_path_normalize(path);
    char *uri = g_strconcat("local:", canon, NULL);
    g_free(canon);
    return uri;
}

/* ---- „demon” ---------------------------------------------------------------------------- */

static db *daemon_db;
static guint commands; /* wszystkie polecenia */
static guint creates;  /* playlist_create */

typedef struct {
    gui_reply_fn done;
    gpointer user;
    protocol_response r;
    char *error;
} reply;

static gboolean deliver(gpointer data)
{
    reply *r = data;
    r->done(r->error == NULL ? &r->r : NULL, r->error, r->user);
    g_free(r->error);
    g_free(r);
    return G_SOURCE_REMOVE;
}

static void fake_send(gpointer user, protocol_command *cmd, gui_reply_fn done, gpointer done_user)
{
    (void)user;
    commands++;
    reply *r = g_new0(reply, 1);
    r->done = done;
    r->user = done_user;
    r->r.ok = true;
    int rc = DB_OK;
    if (cmd->cmd == PROTOCOL_CMD_PLAYLIST_CREATE) {
        creates++;
        int64_t id = 0;
        rc = db_playlist_create(daemon_db, cmd->name, NULL, &id);
        r->r.playlist_id = id;
    } else if (cmd->cmd == PROTOCOL_CMD_PLAYLIST_ADD) {
        rc = db_playlist_add(daemon_db, cmd->playlist_id, cmd->uris, cmd->uri_count,
                             cmd->has_position ? cmd->position : -1);
        r->r.added = (int64_t)cmd->uri_count;
    }
    if (rc != DB_OK)
        r->error = g_strdup("błąd bazy");
    g_idle_add(deliver, r);
}

/* ---- okno -------------------------------------------------------------------------------- */

typedef struct {
    ApollonWindow *win;
    ApollonLibrary *lib;
    ApollonPlaylists *pl;
    char *path, *dir;
    char **played;
} ctx;

static bool idle_all(void *data)
{
    ctx *c = data;
    return !apollon_library_is_busy(c->lib) && !apollon_playlists_is_busy(c->pl) &&
           apollon_window_get_imports_pending(c->win) == 0;
}

static bool toast_is(ctx *c, const char *want)
{
    const char *got = apollon_window_get_last_toast(c->win);
    const bool ok = g_strcmp0(got, want) == 0;
    if (!ok)
        fprintf(stderr, "toast: „%s”, oczekiwany „%s”\n", got != NULL ? got : "(brak)", want);
    return ok;
}

static void on_play_uris(ApollonWindow *win, char **uris, int index, gpointer user)
{
    (void)win;
    (void)index;
    ctx *c = user;
    g_strfreev(c->played);
    c->played = g_strdupv(uris);
}

static bool page_loaded(void *data)
{
    ctx *c = data;
    ApollonPlaylistView *page = apollon_window_get_playlist_page(c->win);
    return page != NULL && !apollon_playlist_view_is_loading(page) &&
           g_list_model_get_n_items(apollon_playlist_view_get_entries(page)) > 0;
}

/* Import i czekanie aż wszystko ucichnie (odczyt, polecenia, odświeżenie playlist). */
static bool import_file(ctx *c, const char *path)
{
    GFile *f = g_file_new_for_path(path);
    apollon_window_import_playlist(c->win, f);
    g_object_unref(f);
    if (!spin_until(idle_all, c, 10000))
        return false;
    apollon_playlists_refresh(c->pl);
    return spin_until(idle_all, c, 10000);
}

/* uri pozycji playlisty `id` z bazy (g_strfreev). */
static char **playlist_uris(ctx *c, int64_t id)
{
    sqlite3 *conn = NULL;
    if (db_read_open(c->path, &conn) != 0)
        return NULL;
    bool found = false;
    playlist_read_item *items = NULL;
    size_t count = 0;
    char **out = NULL;
    if (playlist_read_get(conn, id, &found, NULL, &items, &count) == 0 && found) {
        out = g_new0(char *, count + 1);
        for (size_t i = 0; i < count; i++)
            out[i] = g_strdup(items[i].uri);
    }
    playlist_read_items_free(items, count);
    sqlite3_close(conn);
    return out;
}

static void collect_rows(GtkWidget *w, GPtrArray *out)
{
    if (APOLLON_IS_PLAYLIST_ROW(w) && gtk_widget_get_mapped(w))
        g_ptr_array_add(out, w);
    for (GtkWidget *ch = gtk_widget_get_first_child(w); ch != NULL;
         ch = gtk_widget_get_next_sibling(ch))
        collect_rows(ch, out);
}

static ApollonPlaylistRow *row_for(ctx *c, guint pos)
{
    GPtrArray *all = g_ptr_array_new();
    collect_rows(GTK_WIDGET(apollon_window_get_playlist_page(c->win)), all);
    ApollonPlaylistRow *found = NULL;
    for (guint i = 0; i < all->len && found == NULL; i++) {
        ApollonPlaylistRow *r = g_ptr_array_index(all, i);
        ApollonPlaylistEntry *e = apollon_playlist_row_get_entry(r);
        if (e != NULL && apollon_playlist_entry_get_position(e) == (int64_t)pos)
            found = r;
    }
    g_ptr_array_free(all, TRUE);
    return found;
}

static bool rows_ready(void *data)
{
    return row_for(data, 3) != NULL;
}

static GtkWidget *list_row_of(GtkWidget *w)
{
    while (w != NULL && g_strcmp0(gtk_widget_get_css_name(w), "row") != 0)
        w = gtk_widget_get_parent(w);
    return w;
}

static const char *cell_text(ApollonPlaylistRow *row, guint index)
{
    guint i = 0;
    for (GtkWidget *ch = gtk_widget_get_first_child(GTK_WIDGET(row)); ch != NULL;
         ch = gtk_widget_get_next_sibling(ch)) {
        if (!GTK_IS_INSCRIPTION(ch))
            continue;
        if (i++ == index)
            return gtk_inscription_get_text(GTK_INSCRIPTION(ch));
    }
    return NULL;
}

static GtkDropTarget *file_target(ctx *c)
{
    GListModel *ctrls = gtk_widget_observe_controllers(GTK_WIDGET(c->win));
    GtkDropTarget *found = NULL;
    for (guint i = 0; found == NULL && i < g_list_model_get_n_items(ctrls); i++) {
        GObject *o = g_list_model_get_item(ctrls, i);
        if (GTK_IS_DROP_TARGET(o)) {
            gsize n = 0;
            const GType *types =
                gdk_content_formats_get_gtypes(gtk_drop_target_get_formats(GTK_DROP_TARGET(o)), &n);
            for (gsize k = 0; k < n; k++)
                if (types[k] == GDK_TYPE_FILE_LIST)
                    found = GTK_DROP_TARGET(o);
        }
        g_object_unref(o);
    }
    g_object_unref(ctrls);
    return found;
}

static gboolean drop_files(ctx *c, const char *const *paths)
{
    GSList *files = NULL;
    for (const char *const *p = paths; *p != NULL; p++)
        files = g_slist_append(files, g_file_new_for_path(*p));
    GdkFileList *list = gdk_file_list_new_from_list(files);
    g_slist_free_full(files, g_object_unref);
    GValue v = G_VALUE_INIT;
    g_value_init(&v, GDK_TYPE_FILE_LIST);
    g_value_take_boxed(&v, list);
    gboolean dropped = FALSE;
    GtkDropTarget *t = file_target(c);
    if (t != NULL)
        g_signal_emit_by_name(t, "drop", &v, 10.0, 10.0, &dropped);
    else
        fprintf(stderr, "okno nie ma celu upuszczania plików\n");
    g_value_unset(&v);
    return dropped;
}

/* ---- testy ---------------------------------------------------------------------------------- */

static int64_t imported_id;
static char *lib_a, *lib_b, *outside_path, *missing_path;

static void test_import(ctx *c)
{
    char *m3u = NULL, *text = NULL, **uris = NULL;
    fprintf(stderr, "import\n");
    CHECK(gtk_widget_get_sensitive(GTK_WIDGET(apollon_window_get_import_playlist_button(c->win))));
    text = g_strdup_printf("#EXTM3U\r\n"
                           "#EXTINF:180,Zespół - Pierwszy\r\n"
                           "..\\Muzyka/Album\\01 Pierwszy.flac\r\n"
                           "http://radio.example/stream\r\n"
                           "%s\r\n"
                           "..\\poza\\Nagranie z dyktafonu.flac\r\n"
                           "..\\nie ma\\zgubiony.flac\r\n",
                           lib_b);
    m3u = g_build_filename(c->dir, "listy", "Lato ąę.m3u8", NULL);
    CHECK(write_bytes(m3u, text, strlen(text)));
    const guint before = creates;
    CHECK(import_file(c, m3u));
    CHECK(creates == before + 1);
    CHECK(toast_is(c, "Zaimportowano 3 z 4 utworów (1 nie znaleziono), pominięto 1 adres "
                      "internetowy"));
    ApollonPlaylistView *page = apollon_window_get_playlist_page(c->win);
    CHECK(page != NULL);
    imported_id = apollon_playlist_view_get_playlist(page);
    ApollonPlaylistInfo *info = apollon_playlists_find(c->pl, imported_id);
    CHECK(info != NULL && g_strcmp0(apollon_playlist_info_get_name(info), "Lato ąę") == 0);
    CHECK(apollon_playlist_info_get_unavailable(info) == 1);
    uris = playlist_uris(c, imported_id);
    CHECK(uris != NULL && g_strv_length(uris) == 4);
    {
        char *a = uri_of(lib_a), *b = uri_of(lib_b), *o = uri_of(outside_path),
             *m = uri_of(missing_path);
        const bool same = strcmp(uris[0], a) == 0 && strcmp(uris[1], b) == 0 &&
                          strcmp(uris[2], o) == 0 && strcmp(uris[3], m) == 0;
        g_free(a);
        g_free(b);
        g_free(o);
        g_free(m);
        CHECK(same);
    }

    /* Wiersze: biblioteka, spoza biblioteki (gra), brakujący (nie gra). */
    CHECK(spin_until(page_loaded, c, 5000));
    CHECK(spin_until(rows_ready, c, 5000));
    ApollonPlaylistRow *out_row = row_for(c, 2), *miss_row = row_for(c, 3),
                       *lib_row = row_for(c, 0);
    CHECK(out_row != NULL && miss_row != NULL && lib_row != NULL);
    ApollonPlaylistEntry *oe = apollon_playlist_row_get_entry(out_row);
    CHECK(!apollon_playlist_entry_get_available(oe) && apollon_playlist_entry_get_outside(oe));
    CHECK(g_strcmp0(cell_text(out_row, 1), "Nagranie z dyktafonu") == 0);
    CHECK(g_strcmp0(cell_text(out_row, 3), "Poza biblioteką") == 0);
    CHECK(!gtk_widget_has_css_class(list_row_of(GTK_WIDGET(out_row)), "unavailable"));
    CHECK(gtk_widget_has_css_class(list_row_of(GTK_WIDGET(out_row)), "outside"));
    CHECK(gtk_widget_has_css_class(list_row_of(GTK_WIDGET(miss_row)), "unavailable"));
    CHECK(g_strcmp0(cell_text(lib_row, 1), "Pierwszy") == 0);
    CHECK(g_str_has_prefix(apollon_playlist_view_get_meta(page), "4 utwory (1 niedostępny)"));

    /* Odtwórz z wiersza spoza biblioteki: gra od niego, brakujący pominięty. */
    apollon_playlist_view_activate(page, 2);
    CHECK(c->played != NULL && g_strv_length(c->played) == 3);
    CHECK(g_strcmp0(c->played[2], apollon_playlist_entry_get_uri(oe)) == 0);

out:
    g_strfreev(uris);
    g_free(text);
    g_free(m3u);
}

static bool toast_said(void *data)
{
    ctx *c = data;
    return g_strcmp0(apollon_window_get_last_toast(c->win),
                     "Przeciągnij folder z muzyką, pliki audio albo playlistę .m3u lub .m3u8.") == 0;
}

static void test_drop(ctx *c)
{
    char *m3u = NULL, *txt = NULL, *urls = NULL;
    fprintf(stderr, "upuszczanie\n");
    m3u = g_build_filename(c->dir, "listy", "upuszczona.M3U8", NULL);
    txt = g_build_filename(c->dir, "listy", "notatki.txt", NULL);
    urls = g_build_filename(c->dir, "listy", "radio.m3u", NULL);
    const char one[] = "../Muzyka/Album/02 Drugi.flac\n";
    const char web[] = "#EXTM3U\nhttps://radio.example/a\nhttp://radio.example/b\n";
    CHECK(write_bytes(m3u, one, sizeof(one) - 1));
    CHECK(write_bytes(txt, "x", 1));
    CHECK(write_bytes(urls, web, sizeof(web) - 1));

    guint before = creates;
    {
        /* Nie folder i nie playlista: ta sama droga co upuszczony folder, tylko toast. */
        const char *const only_txt[] = {txt, NULL};
        CHECK(drop_files(c, only_txt));
        CHECK(spin_until(toast_said, c, 5000));
        CHECK(toast_is(c, "Przeciągnij folder z muzyką, pliki audio albo playlistę .m3u lub .m3u8."));
    }
    {
        const char *const both[] = {txt, m3u, NULL};
        CHECK(drop_files(c, both));
        CHECK(spin_until(idle_all, c, 10000));
        CHECK(creates == before + 1);
        CHECK(toast_is(c, "Zaimportowano 1 utwór"));
        ApollonPlaylistView *page = apollon_window_get_playlist_page(c->win);
        CHECK(page != NULL && apollon_playlist_view_get_playlist(page) != imported_id);
    }
    before = creates;
    {
        const char *const radio[] = {urls, NULL};
        CHECK(drop_files(c, radio));
        CHECK(spin_until(idle_all, c, 10000));
        CHECK(creates == before);
        CHECK(toast_is(c, "W „radio.m3u” są tylko adresy internetowe — tych apollon jeszcze nie "
                          "importuje."));
    }
    /* Plik, którego nie da się odczytać. */
    {
        char *gone = g_build_filename(c->dir, "listy", "nie ma.m3u", NULL);
        const char *const missing[] = {gone, NULL};
        const gboolean dropped = drop_files(c, missing);
        g_free(gone);
        CHECK(dropped);
        CHECK(spin_until(idle_all, c, 10000));
        CHECK(toast_is(c, "Nie udało się odczytać pliku „nie ma.m3u”."));
        CHECK(creates == before);
    }

out:
    g_free(m3u);
    g_free(txt);
    g_free(urls);
}

static bool exports_done(void *data)
{
    ctx *c = data;
    ApollonPlaylistView *page = apollon_window_get_playlist_page(c->win);
    return page != NULL && apollon_playlist_view_get_exports_pending(page) == 0;
}

static bool roundtrip(ctx *c, ApollonPlaylistView *page, const char *name, gboolean relative)
{
    char *path = g_build_filename(c->dir, "eksport", name, NULL);
    char *parent = g_path_get_dirname(path);
    g_mkdir_with_parents(parent, 0755);
    g_free(parent);
    GFile *f = g_file_new_for_path(path);
    apollon_playlist_view_export_to(page, f, relative);
    g_object_unref(f);
    bool ok = spin_until(exports_done, c, 10000);
    char *want = ui_text_export_done(4, name);
    ok = ok && toast_is(c, want);
    g_free(want);
    /* Tekst: #EXTINF z biblioteki tylko dla jej utworów. */
    char *data = NULL;
    ok = ok && g_file_get_contents(path, &data, NULL, NULL);
    ok = ok && strstr(data, "#PLAYLIST:Lato ąę\n") != NULL &&
         strstr(data, "#EXTINF:180,Zespół - Pierwszy\n") != NULL &&
         strstr(data, "dyktafonu") != NULL && strstr(data, "#EXTINF:-1,Nagranie") == NULL;
    if (relative)
        ok = ok && strstr(data, ".." G_DIR_SEPARATOR_S "Muzyka") != NULL;
    else
        ok = ok && strstr(data, "..") == NULL;
    g_free(data);
    /* Ponowny import: te same uri w tej samej kolejności. */
    const guint before = creates;
    ok = ok && import_file(c, path) && creates == before + 1;
    ApollonPlaylistView *again = apollon_window_get_playlist_page(c->win);
    char **a = playlist_uris(c, imported_id);
    char **b = again != NULL ? playlist_uris(c, apollon_playlist_view_get_playlist(again)) : NULL;
    ok = ok && a != NULL && b != NULL &&
         g_strv_equal((const char *const *)a, (const char *const *)b);
    if (!ok)
        fprintf(stderr, "pętla %s nie zgadza się\n", name);
    g_strfreev(a);
    g_strfreev(b);
    g_free(path);
    return ok;
}

static void test_export(ctx *c)
{
    fprintf(stderr, "eksport\n");
    apollon_window_open_playlist(c->win, imported_id, FALSE);
    CHECK(spin_until(page_loaded, c, 5000));
    ApollonPlaylistView *page = apollon_window_get_playlist_page(c->win);
    CHECK(page != NULL);
    /* „Eksportuj…” w menu „…”: okno z przełącznikiem ścieżek. */
    gtk_widget_activate_action(GTK_WIDGET(page), "playlist.export", NULL);
    spin_for(50);
    GtkWidget *dialog = apollon_playlist_view_get_export_dialog(page);
    CHECK(dialog != NULL);
    adw_dialog_close(ADW_DIALOG(dialog));
    spin_for(300);
    CHECK(apollon_playlist_view_get_export_dialog(page) == NULL);

    CHECK(roundtrip(c, page, "Lato ąę.m3u8", TRUE));
    apollon_window_open_playlist(c->win, imported_id, FALSE);
    CHECK(spin_until(page_loaded, c, 5000));
    page = apollon_window_get_playlist_page(c->win);
    CHECK(roundtrip(c, page, "bezwzględne.m3u8", FALSE));

out:
    return;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);
    if (!gtk_init_check()) {
        printf("test_playlist_m3u: pominięty (brak ekranu)\n");
        return 77;
    }
    adw_init();
    g_log_set_always_fatal(G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL);
    if (ui_text_init() != 0) {
        fprintf(stderr, "ui_text_init nie wczytał tłumaczeń\n");
        return 1;
    }
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_resource(css, "/io/github/sp3c_trum/Apollon/style.css");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    char *base = g_dir_make_tmp("apollon-m3u-gui-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    ctx c = {0};
    c.dir = g_build_filename(base, "Łąka", NULL);
    c.path = g_build_filename(base, "library.db", NULL);
    char *covers_dir = g_build_filename(base, "covers", NULL);
    cover_cache *covers = NULL;
    ApollonNowPlaying *np = NULL;
    lib_a = g_build_filename(c.dir, "Muzyka", "Album", "01 Pierwszy.flac", NULL);
    lib_b = g_build_filename(c.dir, "Muzyka", "Album", "02 Drugi.flac", NULL);
    outside_path = g_build_filename(c.dir, "poza", "Nagranie z dyktafonu.flac", NULL);
    missing_path = g_build_filename(c.dir, "nie ma", "zgubiony.flac", NULL);

    CHECK(write_bytes(lib_a, "x", 1) && write_bytes(lib_b, "x", 1) &&
          write_bytes(outside_path, "x", 1));
    CHECK(db_open(c.path, DB_READ_WRITE, &daemon_db) == DB_OK);
    {
        int64_t folder = 0;
        char *music = g_build_filename(c.dir, "Muzyka", NULL);
        char *canon = uri_path_normalize(music);
        g_free(music);
        const int rc = db_folder_add(daemon_db, canon, &folder);
        g_free(canon);
        CHECK(rc == DB_OK);
        const char *paths[] = {lib_a, lib_b};
        const char *titles[] = {"Pierwszy", "Drugi"};
        for (int i = 0; i < 2; i++) {
            char *uri = uri_of(paths[i]);
            db_track r;
            memset(&r, 0, sizeof(r));
            r.uri = uri;
            r.path = uri + strlen("local:");
            r.folder_id = folder;
            r.title = titles[i];
            r.artist = "Zespół";
            r.album_artist = "Zespół";
            r.album = "Album";
            r.track_no = i + 1;
            r.duration_ms = 180000;
            r.rg_track_gain = r.rg_track_peak = r.rg_album_gain = r.rg_album_peak = NAN;
            const int put = db_track_put(daemon_db, &r, NULL);
            g_free(uri);
            CHECK(put == DB_OK);
        }
    }

    c.lib = apollon_library_new(c.path);
    apollon_library_refresh(c.lib);
    c.pl = apollon_playlists_new(c.path);
    apollon_playlists_refresh(c.pl);
    covers = cover_cache_new(covers_dir, 16 * 1024 * 1024);
    np = apollon_now_playing_new();
    c.win = apollon_window_new(NULL, NULL);
    gtk_window_set_default_size(GTK_WINDOW(c.win), 1200, 800);
    CHECK(!gtk_widget_get_sensitive(GTK_WIDGET(apollon_window_get_import_playlist_button(c.win))));
    apollon_window_set_library(c.win, c.lib, covers, np);
    const gui_sender sender = {.send = fake_send, .user = NULL};
    apollon_window_set_playlists(c.win, c.pl, &sender);
    g_signal_connect(c.win, "play-uris", G_CALLBACK(on_play_uris), &c);
    gtk_window_present(GTK_WINDOW(c.win));
    CHECK(spin_until(idle_all, &c, 60000));
    spin_for(200);

    test_import(&c);
    if (!failed)
        test_drop(&c);
    if (!failed)
        test_export(&c);

out:
    if (c.win != NULL) {
        spin_until(idle_all, &c, 5000);
        apollon_window_set_playlists(c.win, NULL, NULL);
        gtk_window_destroy(GTK_WINDOW(c.win));
    }
    spin_for(200);
    g_clear_object(&c.pl);
    g_clear_object(&c.lib);
    g_clear_object(&np);
    if (covers != NULL)
        cover_cache_free(covers);
    db_close(daemon_db);
    g_strfreev(c.played);
    remove_tree(base);
    g_free(base);
    g_free(covers_dir);
    g_free(c.dir);
    g_free(c.path);
    g_free(lib_a);
    g_free(lib_b);
    g_free(outside_path);
    g_free(missing_path);
    if (!failed)
        printf("test_playlist_m3u: OK\n");
    return failed;
}
