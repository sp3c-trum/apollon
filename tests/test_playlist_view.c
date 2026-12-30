/*
 * Playlisty w GUI (M6.3) w prawdziwym oknie ApollonWindow, na bazie z
 * daemon/db.h. Polecenia do demona idą przez wstrzyknięty gui_sender: test
 * zapisuje je, sam robi to, co zrobiłby demon (db_playlist_*, odświeżenie po
 * playlists_changed) i odpowiada wtedy, kiedy chce — także w złej kolejności.
 *  1. „+” w panelu → playlist_create „Nowa playlista 2”; odpowiedź otwiera
 *     stronę z nazwą w edycji, wiersz panelu zaznaczony;
 *  2. zmiana nazwy w miejscu: playlist_rename; pusta nic nie wysyła; błąd
 *     przywraca nazwę z bazy i daje "error";
 *  3. mozaika 0/1/4 w nagłówku i w panelu;
 *  4. niedostępna pozycja: wyszarzona, „Brak pliku”, nie gra; inne grają
 *     bez niej z dobrym indeksem;
 *  5. upuszczenie: playlist_move z id zaznaczonych i pozycją, lista
 *     przestawiona od razu (te same obiekty); błąd wycofuje i daje "error";
 *  6. dwa upuszczenia bez czekania: odczyt po pierwszym nie cofa listy,
 *     po drugiej odpowiedzi lista = baza, bez żadnego items-changed;
 *  7. Alt+↑/↓ (akcje skrótów), na granicy nic;
 *  8. scalanie po id: te same obiekty po dopisaniu pozycji;
 *  9. Delete → playlist_remove; „Usuń playlistę” → dialog → playlist_delete;
 * 10. .drop-before znika z wiersza przy recyklingu (przewinięcie).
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
#include "platform/startup.h"
#include "playlist_cover.h"
#include "playlist_model.h"
#include "playlist_row.h"
#include "playlist_view.h"
#include "ui_text.h"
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

/* ---- wstrzyknięta wysyłka ------------------------------------------------------------ */

typedef struct {
    protocol_cmd cmd;
    int64_t playlist_id;
    char *name;
    char *path;
    GArray *ids; /* int64 */
    bool has_position;
    int64_t position;
    gui_reply_fn done;
    gpointer done_user;
    bool answered;
} sent_cmd;

static GPtrArray *sent; /* sent_cmd* */

static void sent_free(gpointer p)
{
    sent_cmd *s = p;
    g_free(s->name);
    g_free(s->path);
    g_array_unref(s->ids);
    g_free(s);
}

static void fake_send(gpointer user, protocol_command *cmd, gui_reply_fn done, gpointer done_user)
{
    (void)user;
    sent_cmd *s = g_new0(sent_cmd, 1);
    s->cmd = cmd->cmd;
    s->playlist_id = cmd->playlist_id;
    s->name = g_strdup(cmd->name);
    s->path = g_strdup(cmd->path);
    s->ids = g_array_new(FALSE, FALSE, sizeof(int64_t));
    if (cmd->item_id_count > 0)
        g_array_append_vals(s->ids, cmd->item_ids, (guint)cmd->item_id_count);
    s->has_position = cmd->has_position;
    s->position = cmd->position;
    s->done = done;
    s->done_user = done_user;
    g_ptr_array_add(sent, s);
}

static sent_cmd *last_sent(void)
{
    return sent->len > 0 ? g_ptr_array_index(sent, sent->len - 1) : NULL;
}

/* Odpowiedź demona: ok (z playlist_id dla create) albo błąd z tekstem. */
static void answer(sent_cmd *s, bool ok, int64_t playlist_id, const char *error)
{
    g_assert(!s->answered);
    s->answered = true;
    protocol_response r;
    memset(&r, 0, sizeof(r));
    r.ok = true;
    r.playlist_id = playlist_id;
    s->done(ok ? &r : NULL, ok ? NULL : error, s->done_user);
}

/* Wszystkie bez odpowiedzi dostają ok (sprzątanie przed zamknięciem okna). */
static void answer_all(void)
{
    for (guint i = 0; sent != NULL && i < sent->len; i++) {
        sent_cmd *s = g_ptr_array_index(sent, i);
        if (!s->answered)
            answer(s, true, 0, NULL);
    }
}

/* ---- baza ------------------------------------------------------------------------------ */

/* Długa playlista: GtkListView trzyma do ok. 200 wierszy, recykling dopiero za tym. */
enum { ALBUMS = 6, PER_ALBUM = 2, LONG_ITEMS = 600 };

static char *uri_of(int album, int n)
{
    return g_strdup_printf("local:C:/M/%d-%d.flac", album, n);
}

static int build(db *d)
{
    int64_t folder = 0;
    int rc = db_folder_add(d, "C:/M", &folder);
    for (int a = 0; rc == DB_OK && a < ALBUMS; a++) {
        int64_t cover = 0;
        char hash[8], album[16];
        g_snprintf(hash, sizeof(hash), "h%d", a);
        g_snprintf(album, sizeof(album), "Album %d", a);
        /* Album 5 bez okładki: do playlisty „zero”. */
        if (a != 5)
            rc = db_cover_put(d, hash, "image/jpeg", 10, 10, &cover);
        for (int n = 0; rc == DB_OK && n < PER_ALBUM; n++) {
            char *uri = uri_of(a, n);
            char *path = g_strdup(uri + strlen("local:"));
            char title[32];
            g_snprintf(title, sizeof(title), "Utwór %d-%d", a, n);
            db_track t;
            memset(&t, 0, sizeof(t));
            t.uri = uri;
            t.path = path;
            t.folder_id = folder;
            t.title = title;
            t.artist = "Wykonawca";
            t.album_artist = "Wykonawca";
            t.album = album;
            t.track_no = n + 1;
            t.duration_ms = 60000;
            t.cover_id = cover;
            t.rg_track_gain = t.rg_track_peak = t.rg_album_gain = t.rg_album_peak = NAN;
            rc = db_track_put(d, &t, NULL);
            g_free(path);
            g_free(uri);
        }
    }
    return rc;
}

/* Playlista z uri (album, numer); album -1 = brak pliku. */
static int64_t make_playlist(db *d, const char *name, const int (*items)[2], size_t count)
{
    int64_t id = 0;
    if (db_playlist_create(d, name, NULL, &id) != DB_OK)
        return 0;
    if (count == 0)
        return id;
    char **uris = g_new0(char *, count + 1);
    for (size_t i = 0; i < count; i++)
        uris[i] = items[i][0] < 0 ? g_strdup_printf("local:C:/M/brak-%zu.flac", i)
                                  : uri_of(items[i][0], items[i][1]);
    const int rc = db_playlist_add(d, id, uris, count, -1);
    g_strfreev(uris);
    return rc == DB_OK ? id : 0;
}

/* ---- pomocnicy okna ---------------------------------------------------------------------- */

typedef struct {
    ApollonWindow *win;
    ApollonPlaylists *pl;
} ctx;

static bool playlists_idle(void *data)
{
    return !apollon_playlists_is_busy(data);
}

static bool page_loaded(void *data)
{
    ApollonPlaylistView *page = apollon_window_get_playlist_page(data);
    return page != NULL && !apollon_playlist_view_is_loading(page);
}

/* Strona (jeśli jest) bez odczytu w toku. */
static bool page_settled(void *data)
{
    ApollonPlaylistView *page = apollon_window_get_playlist_page(data);
    return page == NULL || !apollon_playlist_view_is_loading(page);
}

static bool page_idle(void *data)
{
    return !apollon_playlist_view_is_loading(data);
}

/* Po zmianie w bazie: to, co app.c robi po playlists_changed. */
static bool changed(ctx *c, int64_t id)
{
    apollon_playlists_refresh(c->pl);
    apollon_window_playlists_changed(c->win, id);
    return spin_until(playlists_idle, c->pl, 10000) && spin_until(page_settled, c->win, 10000);
}

static ApollonPlaylistView *open_page(ctx *c, int64_t id)
{
    apollon_window_open_playlist(c->win, id, FALSE);
    if (!spin_until(page_loaded, c->win, 10000))
        return NULL;
    ApollonPlaylistView *page = apollon_window_get_playlist_page(c->win);
    return page != NULL && apollon_playlist_view_get_playlist(page) == id ? page : NULL;
}

static ApollonPlaylistEntry *entry_at(ApollonPlaylistView *page, guint i)
{
    GListModel *m = apollon_playlist_view_get_entries(page);
    ApollonPlaylistEntry *e = g_list_model_get_item(m, i);
    g_object_unref(e); /* lista trzyma referencję */
    return e;
}

static int64_t id_at(ApollonPlaylistView *page, guint i)
{
    return apollon_playlist_entry_get_item_id(entry_at(page, i));
}

/* Kolejność id na stronie jako napis „id,id,…” (g_free). */
static char *order_of(ApollonPlaylistView *page)
{
    GString *s = g_string_new(NULL);
    const guint n = g_list_model_get_n_items(apollon_playlist_view_get_entries(page));
    for (guint i = 0; i < n; i++)
        g_string_append_printf(s, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", id_at(page, i));
    return g_string_free(s, FALSE);
}

/* Kolejność z tablicy id (g_free). */
static char *order_from(const int64_t *ids, size_t n)
{
    GString *s = g_string_new(NULL);
    for (size_t i = 0; i < n; i++)
        g_string_append_printf(s, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", ids[i]);
    return g_string_free(s, FALSE);
}

static void collect_rows(GtkWidget *w, GPtrArray *out)
{
    if (APOLLON_IS_PLAYLIST_ROW(w))
        g_ptr_array_add(out, w);
    for (GtkWidget *c = gtk_widget_get_first_child(w); c != NULL;
         c = gtk_widget_get_next_sibling(c))
        collect_rows(c, out);
}

/* Wiersz listy z pozycją `item_id` albo NULL. */
static ApollonPlaylistRow *row_for(ApollonPlaylistView *page, int64_t item_id)
{
    GPtrArray *rows = g_ptr_array_new();
    collect_rows(GTK_WIDGET(apollon_playlist_view_get_list(page)), rows);
    ApollonPlaylistRow *found = NULL;
    for (guint i = 0; i < rows->len && found == NULL; i++) {
        ApollonPlaylistEntry *e = apollon_playlist_row_get_entry(g_ptr_array_index(rows, i));
        if (e != NULL && apollon_playlist_entry_get_item_id(e) == item_id)
            found = g_ptr_array_index(rows, i);
    }
    g_ptr_array_free(rows, TRUE);
    return found;
}

/* Węzeł `row` listy nad wierszem. */
static GtkWidget *list_row_of(GtkWidget *w)
{
    while (w != NULL && g_strcmp0(gtk_widget_get_css_name(w), "row") != 0)
        w = gtk_widget_get_parent(w);
    return w;
}

/* Skrót strony o danym wyzwalaczu, wykonany z jego argumentami. */
static gboolean run_shortcut(ApollonPlaylistView *page, const char *trigger)
{
    GListModel *m = G_LIST_MODEL(apollon_playlist_view_get_shortcuts(page));
    GtkShortcutTrigger *want = gtk_shortcut_trigger_parse_string(trigger);
    gboolean done = FALSE, found = FALSE;
    for (guint i = 0; !found && i < g_list_model_get_n_items(m); i++) {
        GtkShortcut *s = g_list_model_get_item(m, i);
        if (gtk_shortcut_trigger_equal(gtk_shortcut_get_trigger(s), want)) {
            found = TRUE;
            done = gtk_shortcut_action_activate(gtk_shortcut_get_action(s), 0,
                                                GTK_WIDGET(apollon_playlist_view_get_list(page)),
                                                gtk_shortcut_get_arguments(s));
        }
        g_object_unref(s);
    }
    g_object_unref(want);
    return found && done;
}

/* Wiersz panelu playlisty `id`. */
static GtkListBoxRow *sidebar_row(ctx *c, int64_t id)
{
    GtkListBox *list = apollon_window_get_playlist_list(c->win);
    for (int i = 0;; i++) {
        GtkListBoxRow *row = gtk_list_box_get_row_at_index(list, i);
        if (row == NULL)
            return NULL;
        if (GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(row), "apollon-playlist-id")) == (gsize)id)
            return row;
    }
}

static int sidebar_tiles(ctx *c, int64_t id)
{
    GtkListBoxRow *row = sidebar_row(c, id);
    if (row == NULL)
        return -1;
    GtkWidget *box = gtk_list_box_row_get_child(row);
    return apollon_playlist_cover_get_tiles(
        APOLLON_PLAYLIST_COVER(gtk_widget_get_first_child(box)));
}

/* ---- sygnały strony ------------------------------------------------------------------------ */

typedef struct {
    int plays;
    char **uris;
    int index;
    int errors;
    char *error;
    guint changes; /* items-changed na pozycjach strony */
} page_log;

static page_log plog;

static void on_play_uris(ApollonWindow *win, char **uris, int index, gpointer user)
{
    (void)win;
    (void)user;
    plog.plays++;
    g_strfreev(plog.uris);
    plog.uris = g_strdupv(uris);
    plog.index = index;
}

static void on_error(ApollonPlaylistView *view, const char *text, gpointer user)
{
    (void)view;
    (void)user;
    plog.errors++;
    g_free(plog.error);
    plog.error = g_strdup(text);
}

static void on_items_changed(GListModel *m, guint pos, guint removed, guint added, gpointer user)
{
    (void)m;
    (void)pos;
    (void)removed;
    (void)added;
    (void)user;
    plog.changes++;
}

/* Strona z podpiętym "error" (raz na stronę). */
static ApollonPlaylistView *watched(ApollonPlaylistView *page)
{
    if (page != NULL && g_object_get_data(G_OBJECT(page), "test-watched") == NULL) {
        g_signal_connect(page, "error", G_CALLBACK(on_error), NULL);
        g_object_set_data(G_OBJECT(page), "test-watched", GINT_TO_POINTER(1));
    }
    return page;
}

/* ---- testy ------------------------------------------------------------------------------------
 */

static void test_create_rename(ctx *c, db *d)
{
    fprintf(stderr, "tworzenie i zmiana nazwy\n");
    int64_t id = 0;
    ApollonPlaylistView *page = NULL;
    GtkEditableLabel *name = NULL;

    /* „Nowa playlista 1” już jest: następna dostaje 2. */
    g_signal_emit_by_name(apollon_window_get_new_playlist_button(c->win), "clicked");
    sent_cmd *s = last_sent();
    CHECK(s != NULL && s->cmd == PROTOCOL_CMD_PLAYLIST_CREATE);
    CHECK(g_strcmp0(s->name, "Nowa playlista 2") == 0);
    /* Demon: zapis, playlists_changed (przed odpowiedzią), odpowiedź z id. */
    CHECK(db_playlist_create(d, s->name, NULL, &id) == DB_OK);
    CHECK(changed(c, 0));
    answer(s, true, id, NULL);
    CHECK(spin_until(page_loaded, c->win, 10000));
    page = watched(apollon_window_get_playlist_page(c->win));
    CHECK(page != NULL && apollon_playlist_view_get_playlist(page) == id);
    name = apollon_playlist_view_get_name_label(page);
    CHECK(gtk_editable_label_get_editing(name));
    CHECK(g_strcmp0(apollon_window_get_view(c->win), "playlists") == 0);
    GtkListBoxRow *selected =
        gtk_list_box_get_selected_row(apollon_window_get_playlist_list(c->win));
    CHECK(selected != NULL && selected == sidebar_row(c, id));

    /* Zatwierdzenie edycji: playlist_rename z obciętą nazwą. */
    guint before = sent->len;
    gtk_editable_set_text(GTK_EDITABLE(name), "  Do biegania ");
    gtk_editable_label_stop_editing(name, TRUE);
    CHECK(sent->len == before + 1);
    s = last_sent();
    CHECK(s->cmd == PROTOCOL_CMD_PLAYLIST_RENAME && s->playlist_id == id);
    CHECK(g_strcmp0(s->name, "Do biegania") == 0);
    CHECK(db_playlist_rename(d, id, "Do biegania") == DB_OK);
    CHECK(changed(c, id));
    answer(s, true, 0, NULL);
    CHECK(g_strcmp0(gtk_editable_get_text(GTK_EDITABLE(name)), "Do biegania") == 0);

    /* Pusta nazwa: bez polecenia, wraca poprzednia. */
    before = sent->len;
    gtk_editable_label_start_editing(name);
    gtk_editable_set_text(GTK_EDITABLE(name), "   ");
    gtk_editable_label_stop_editing(name, TRUE);
    CHECK(sent->len == before);
    CHECK(g_strcmp0(gtk_editable_get_text(GTK_EDITABLE(name)), "Do biegania") == 0);

    /* Błąd demona: nazwa z bazy i "error". */
    const int errors = plog.errors;
    gtk_editable_label_start_editing(name);
    gtk_editable_set_text(GTK_EDITABLE(name), "Odrzucona");
    gtk_editable_label_stop_editing(name, TRUE);
    s = last_sent();
    CHECK(s->cmd == PROTOCOL_CMD_PLAYLIST_RENAME && g_strcmp0(s->name, "Odrzucona") == 0);
    answer(s, false, 0, "nazwa zajęta");
    CHECK(plog.errors == errors + 1 && g_strcmp0(plog.error, "nazwa zajęta") == 0);
    CHECK(spin_until(page_idle, page, 10000));
    CHECK(g_strcmp0(gtk_editable_get_text(GTK_EDITABLE(name)), "Do biegania") == 0);
out:
    return;
}

static void test_mosaic(ctx *c, int64_t zero, int64_t one, int64_t many)
{
    fprintf(stderr, "mozaika\n");
    const int64_t ids[] = {zero, one, many};
    const int want[] = {0, 1, 4};
    for (int i = 0; i < 3; i++) {
        ApollonPlaylistView *page = open_page(c, ids[i]);
        CHECK(page != NULL);
        CHECK(apollon_playlist_cover_get_tiles(apollon_playlist_view_get_cover(page)) == want[i]);
        CHECK(sidebar_tiles(c, ids[i]) == want[i]);
    }
out:
    return;
}

/* „Usuń własną okładkę”: czy wysłało polecenie (nieaktywne nie wysyła). */
static bool remove_cover(ApollonPlaylistView *page)
{
    const guint before = sent->len;
    gtk_widget_activate_action(GTK_WIDGET(page), "playlist.remove-cover", NULL);
    return sent->len > before;
}

/* Własna okładka: polecenie z pliku, jeden kafel zamiast czterech, usunięcie. */
static void test_custom_cover(ctx *c, db *d, int64_t many)
{
    fprintf(stderr, "własna okładka\n");
    char *path = g_build_filename(g_get_tmp_dir(), "Okładka źdźbło.png", NULL);
    GFile *file = g_file_new_for_path(path);
    ApollonPlaylistView *page = open_page(c, many);
    CHECK(page != NULL);
    CHECK(!remove_cover(page)); /* nie ma czego usuwać */
    apollon_playlist_view_set_cover_file(page, file);
    sent_cmd *s = last_sent();
    const bool right = s->cmd == PROTOCOL_CMD_PLAYLIST_SET_COVER && s->playlist_id == many &&
                       g_strcmp0(s->path, path) == 0;
    CHECK(right);
    CHECK(db_playlist_set_cover(d, many, "h3", "image/jpeg", 10, 10) == DB_OK);
    CHECK(changed(c, 0));
    answer(s, true, 0, NULL);
    CHECK(apollon_playlist_cover_get_tiles(apollon_playlist_view_get_cover(page)) == 1);
    CHECK(sidebar_tiles(c, many) == 1);

    CHECK(remove_cover(page));
    s = last_sent();
    CHECK(s->cmd == PROTOCOL_CMD_PLAYLIST_SET_COVER && s->playlist_id == many && s->path == NULL);
    CHECK(db_playlist_set_cover(d, many, NULL, NULL, 0, 0) == DB_OK);
    CHECK(changed(c, 0));
    answer(s, true, 0, NULL);
    CHECK(apollon_playlist_cover_get_tiles(apollon_playlist_view_get_cover(page)) == 4);
    CHECK(sidebar_tiles(c, many) == 4);
    CHECK(!remove_cover(page));
out:
    g_object_unref(file);
    g_free(path);
}

/* Pusta playlista: komunikat zamiast listy i nagłówka kolumn (M7.4). */
static bool shows_empty(ApollonPlaylistView *page)
{
    GtkWidget *w = GTK_WIDGET(page);
    const bool empty = gtk_widget_get_visible(
        GTK_WIDGET(gtk_widget_get_template_child(w, APOLLON_TYPE_PLAYLIST_VIEW, "empty_page")));
    const bool columns = gtk_widget_get_visible(
        GTK_WIDGET(gtk_widget_get_template_child(w, APOLLON_TYPE_PLAYLIST_VIEW, "columns")));
    return empty && !columns;
}

static bool page_shows_empty(void *page)
{
    return shows_empty(page);
}

static void test_empty(ctx *c, int64_t empty, int64_t one)
{
    fprintf(stderr, "pusta playlista\n");
    ApollonPlaylistView *page = open_page(c, empty);
    CHECK(page != NULL && spin_until(page_shows_empty, page, 5000));
    page = open_page(c, one);
    CHECK(page != NULL && !shows_empty(page));
out:
    return;
}

static void test_unavailable(ctx *c, int64_t holes)
{
    fprintf(stderr, "niedostępne pozycje\n");
    char *a0 = uri_of(0, 0), *a1 = uri_of(0, 1), *b0 = uri_of(1, 0);
    ApollonPlaylistView *page = open_page(c, holes);
    CHECK(page != NULL);
    /* [0-0, brak, 0-1, 1-0] */
    CHECK(g_list_model_get_n_items(apollon_playlist_view_get_entries(page)) == 4);
    CHECK(!apollon_playlist_entry_get_available(entry_at(page, 1)));
    CHECK(g_strcmp0(apollon_playlist_view_get_meta(page), "4 utwory (1 niedostępny) · 3 min") == 0);

    spin_for(100);
    ApollonPlaylistRow *row = row_for(page, id_at(page, 1));
    CHECK(row != NULL);
    GtkWidget *node = list_row_of(GTK_WIDGET(row));
    CHECK(node != NULL && gtk_widget_has_css_class(node, "unavailable"));
    CHECK(g_strcmp0(gtk_widget_get_tooltip_text(GTK_WIDGET(row)), "Brak pliku") == 0);
    ApollonPlaylistRow *ok_row = row_for(page, id_at(page, 2));
    CHECK(ok_row != NULL &&
          !gtk_widget_has_css_class(list_row_of(GTK_WIDGET(ok_row)), "unavailable"));

    /* Niedostępna nie gra. */
    const int plays = plog.plays;
    apollon_playlist_view_activate(page, 1);
    CHECK(plog.plays == plays);
    /* Pozycja za nią: lista bez niej, indeks przeliczony. */
    apollon_playlist_view_activate(page, 2);
    CHECK(plog.plays == plays + 1 && g_strv_length(plog.uris) == 3);
    CHECK(g_strcmp0(plog.uris[0], a0) == 0 && g_strcmp0(plog.uris[1], a1) == 0 &&
          g_strcmp0(plog.uris[2], b0) == 0);
    CHECK(plog.index == 1);
    /* „Odtwórz”: bez wybranego utworu (−1), więc w trybie losowym start losowy. */
    g_signal_emit_by_name(
        gtk_widget_get_template_child(GTK_WIDGET(page), APOLLON_TYPE_PLAYLIST_VIEW, "play_button"),
        "clicked");
    CHECK(plog.plays == plays + 2 && plog.index == -1);
out:
    g_free(a0);
    g_free(a1);
    g_free(b0);
}

static void test_drop(ctx *c, db *d, int64_t pid)
{
    fprintf(stderr, "przeciąganie\n");
    char *start = NULL, *want = NULL, *now = NULL;
    ApollonPlaylistView *page = watched(open_page(c, pid));
    CHECK(page != NULL);
    GListModel *m = apollon_playlist_view_get_entries(page);
    CHECK(g_list_model_get_n_items(m) == 6);
    int64_t ids[6];
    ApollonPlaylistEntry *objs[6];
    for (guint i = 0; i < 6; i++) {
        ids[i] = id_at(page, i);
        objs[i] = entry_at(page, i);
    }
    start = order_of(page);

    /* Zaznaczone 1 i 3, łapany 3, upuszczony za ostatnim → pozycja 4. */
    GtkSelectionModel *sel = apollon_playlist_view_get_selection(page);
    gtk_selection_model_select_item(sel, 1, TRUE);
    gtk_selection_model_select_item(sel, 3, FALSE);
    CHECK(apollon_playlist_view_drop(page, ids[3], 5, TRUE));
    sent_cmd *s = last_sent();
    CHECK(s->cmd == PROTOCOL_CMD_PLAYLIST_MOVE && s->playlist_id == pid);
    CHECK(s->ids->len == 2 && g_array_index(s->ids, int64_t, 0) == ids[1] &&
          g_array_index(s->ids, int64_t, 1) == ids[3]);
    CHECK(s->has_position && s->position == 4);
    const int64_t moved[] = {ids[0], ids[2], ids[4], ids[5], ids[1], ids[3]};
    want = order_from(moved, 6);
    now = order_of(page);
    CHECK(g_strcmp0(now, want) == 0);
    CHECK(entry_at(page, 4) == objs[1] && entry_at(page, 5) == objs[3]);
    CHECK(apollon_playlist_view_get_moves_pending(page) == 1);
    /* Zaznaczenie poszło za wierszami. */
    CHECK(gtk_selection_model_is_selected(sel, 4) && gtk_selection_model_is_selected(sel, 5));
    CHECK(!gtk_selection_model_is_selected(sel, 1));

    /* Bez zmiany kolejności: nic. */
    const guint count = sent->len;
    CHECK(!apollon_playlist_view_drop(page, ids[0], 0, FALSE));
    CHECK(sent->len == count);

    /* Błąd demona: kolejność z bazy (niezmieniona) i "error". */
    const int errors = plog.errors;
    answer(s, false, 0, "nie wolno");
    CHECK(plog.errors == errors + 1);
    CHECK(spin_until(page_idle, page, 10000));
    g_free(now);
    now = order_of(page);
    CHECK(g_strcmp0(now, start) == 0);
    CHECK(entry_at(page, 1) == objs[1]); /* te same obiekty po wycofaniu */
    CHECK(apollon_playlist_view_get_moves_pending(page) == 0);

    /*
     * Dwa upuszczenia bez czekania. Demon robi pierwsze, rozgłasza zmianę
     * (odczyt), potem odpowiada; potem to samo z drugim. Lista nie może po
     * drodze wrócić do stanu po samym pierwszym: zero items-changed od drugiego
     * upuszczenia do końca, a na końcu kolejność z bazy.
     */
    gtk_selection_model_unselect_all(sel);
    CHECK(apollon_playlist_view_drop(page, ids[0], 2, TRUE)); /* 0 za 2: 1,2,0,3,4,5 */
    sent_cmd *first = last_sent();
    CHECK(first->position == 2);
    gtk_selection_model_unselect_all(sel);
    CHECK(apollon_playlist_view_drop(page, ids[5], 0, FALSE)); /* 5 na początek */
    sent_cmd *second = last_sent();
    CHECK(second != first && second->position == 0);
    const int64_t both[] = {ids[5], ids[1], ids[2], ids[0], ids[3], ids[4]};
    g_free(want);
    want = order_from(both, 6);
    g_free(now);
    now = order_of(page);
    CHECK(g_strcmp0(now, want) == 0);
    CHECK(apollon_playlist_view_get_moves_pending(page) == 2);

    plog.changes = 0;
    const gulong h = g_signal_connect(m, "items-changed", G_CALLBACK(on_items_changed), NULL);
    CHECK(db_playlist_move(d, pid, (int64_t *)first->ids->data, first->ids->len, first->position,
                           NULL) == DB_OK);
    CHECK(changed(c, pid));
    g_free(now);
    now = order_of(page);
    CHECK(g_strcmp0(now, want) == 0);
    answer(first, true, 0, NULL);
    CHECK(apollon_playlist_view_get_moves_pending(page) == 1);
    g_free(now);
    now = order_of(page);
    CHECK(g_strcmp0(now, want) == 0);
    CHECK(db_playlist_move(d, pid, (int64_t *)second->ids->data, second->ids->len, second->position,
                           NULL) == DB_OK);
    CHECK(changed(c, pid));
    answer(second, true, 0, NULL);
    CHECK(apollon_playlist_view_get_moves_pending(page) == 0);
    g_free(now);
    now = order_of(page);
    CHECK(g_strcmp0(now, want) == 0);
    CHECK(plog.changes == 0);
    g_signal_handler_disconnect(m, h);
    /* Baza naprawdę ma tę kolejność: świeży odczyt nic nie zmienia. */
    CHECK(changed(c, pid));
    g_free(now);
    now = order_of(page);
    CHECK(g_strcmp0(now, want) == 0);
out:
    g_free(start);
    g_free(want);
    g_free(now);
}

static void test_alt_keys(ctx *c, db *d, int64_t pid)
{
    fprintf(stderr, "Alt+strzałki\n");
    char *want = NULL, *now = NULL;
    ApollonPlaylistView *page = open_page(c, pid);
    CHECK(page != NULL);
    const guint n = g_list_model_get_n_items(apollon_playlist_view_get_entries(page));
    CHECK(n == 6);
    int64_t ids[6];
    for (guint i = 0; i < n; i++)
        ids[i] = id_at(page, i);
    GtkSelectionModel *sel = apollon_playlist_view_get_selection(page);

    /* Alt+↓ na 2: pozycja 3. */
    gtk_selection_model_select_item(sel, 2, TRUE);
    CHECK(run_shortcut(page, "<Alt>Down"));
    sent_cmd *s = last_sent();
    CHECK(s->cmd == PROTOCOL_CMD_PLAYLIST_MOVE && s->ids->len == 1);
    CHECK(g_array_index(s->ids, int64_t, 0) == ids[2] && s->position == 3);
    CHECK(id_at(page, 3) == ids[2] && gtk_selection_model_is_selected(sel, 3));
    CHECK(db_playlist_move(d, pid, &ids[2], 1, 3, NULL) == DB_OK);
    CHECK(changed(c, pid));
    answer(s, true, 0, NULL);

    /* Alt+↑ z powrotem. */
    CHECK(run_shortcut(page, "<Alt>Up"));
    s = last_sent();
    CHECK(s->position == 2 && id_at(page, 2) == ids[2]);
    CHECK(db_playlist_move(d, pid, &ids[2], 1, 2, NULL) == DB_OK);
    CHECK(changed(c, pid));
    answer(s, true, 0, NULL);
    want = order_from(ids, 6);
    now = order_of(page);
    CHECK(g_strcmp0(now, want) == 0);

    /* Granice: pierwszy w górę i ostatni w dół — nic. */
    const guint count = sent->len;
    gtk_selection_model_select_item(sel, 0, TRUE);
    CHECK(run_shortcut(page, "<Alt>Up"));
    gtk_selection_model_select_item(sel, n - 1, TRUE);
    CHECK(run_shortcut(page, "<Alt>Down"));
    CHECK(sent->len == count);
out:
    g_free(want);
    g_free(now);
}

static void test_merge(ctx *c, db *d, int64_t pid)
{
    fprintf(stderr, "scalanie po id\n");
    ApollonPlaylistView *page = open_page(c, pid);
    CHECK(page != NULL);
    GListModel *m = apollon_playlist_view_get_entries(page);
    const guint n = g_list_model_get_n_items(m);
    ApollonPlaylistEntry *objs[8];
    CHECK(n <= G_N_ELEMENTS(objs));
    for (guint i = 0; i < n; i++)
        objs[i] = entry_at(page, i);
    char *extra[] = {uri_of(4, 1), NULL};
    const int rc = db_playlist_add(d, pid, extra, 1, -1);
    g_free(extra[0]);
    CHECK(rc == DB_OK);
    plog.changes = 0;
    const gulong h = g_signal_connect(m, "items-changed", G_CALLBACK(on_items_changed), NULL);
    const bool ok = changed(c, pid);
    g_signal_handler_disconnect(m, h);
    CHECK(ok);
    CHECK(g_list_model_get_n_items(m) == n + 1);
    for (guint i = 0; i < n; i++)
        CHECK(entry_at(page, i) == objs[i]);
    CHECK(plog.changes == 1);
out:
    return;
}

static void test_remove_delete(ctx *c, int64_t pid)
{
    fprintf(stderr, "Delete i usunięcie playlisty\n");
    ApollonPlaylistView *page = open_page(c, pid);
    CHECK(page != NULL);
    GtkSelectionModel *sel = apollon_playlist_view_get_selection(page);
    const int64_t a = id_at(page, 0), b = id_at(page, 2);
    gtk_selection_model_select_item(sel, 0, TRUE);
    gtk_selection_model_select_item(sel, 2, FALSE);
    CHECK(run_shortcut(page, "Delete"));
    sent_cmd *s = last_sent();
    CHECK(s->cmd == PROTOCOL_CMD_PLAYLIST_REMOVE && s->playlist_id == pid);
    CHECK(s->ids->len == 2 && g_array_index(s->ids, int64_t, 0) == a &&
          g_array_index(s->ids, int64_t, 1) == b);
    answer(s, true, 0, NULL);

    /* „Usuń playlistę”: dialog, odpowiedź „delete” → playlist_delete i powrót. */
    CHECK(gtk_widget_activate_action(GTK_WIDGET(page), "playlist.delete", NULL));
    GtkWidget *dialog = apollon_playlist_view_get_delete_dialog(page);
    CHECK(dialog != NULL);
    g_object_ref(dialog);
    const guint count = sent->len;
    g_signal_emit_by_name(dialog, "response", "delete");
    adw_dialog_force_close(ADW_DIALOG(dialog));
    g_object_unref(dialog);
    CHECK(sent->len == count + 1);
    s = last_sent();
    CHECK(s->cmd == PROTOCOL_CMD_PLAYLIST_DELETE && s->playlist_id == pid);
    answer(s, true, 0, NULL);
    spin_for(100);
    CHECK(apollon_window_get_playlist_page(c->win) == NULL);
out:
    return;
}

typedef struct {
    ApollonPlaylistRow *row;
    ApollonPlaylistEntry *entry;
} rebind_wait;

static bool rebound(void *data)
{
    rebind_wait *w = data;
    return apollon_playlist_row_get_entry(w->row) != w->entry;
}

static void test_recycle(ctx *c, int64_t pid)
{
    fprintf(stderr, "linia wstawienia a recykling\n");
    GtkWidget *node = NULL;
    rebind_wait w = {0};
    ApollonPlaylistView *page = open_page(c, pid);
    CHECK(page != NULL);
    CHECK(g_list_model_get_n_items(apollon_playlist_view_get_entries(page)) == LONG_ITEMS);
    spin_for(100);
    /* Nie wiersz 0: GTK 4.18 trzyma jego widżet zawsze (tracker „selected” staje na 0,
     * gdy lista przestaje być pusta), więc nigdy nie idzie do recyklingu. */
    w.entry = entry_at(page, 3);
    w.row = row_for(page, apollon_playlist_entry_get_item_id(w.entry));
    CHECK(w.row != NULL);
    g_object_ref(w.row);
    node = g_object_ref(list_row_of(GTK_WIDGET(w.row)));
    apollon_playlist_row_set_drop(w.row, TRUE);
    CHECK(gtk_widget_has_css_class(node, "drop-before"));
    gtk_list_view_scroll_to(apollon_playlist_view_get_list(page), LONG_ITEMS - 1,
                            GTK_LIST_SCROLL_FOCUS, NULL);
    CHECK(spin_until(rebound, &w, 5000));
    CHECK(!gtk_widget_has_css_class(node, "drop-before"));
    CHECK(!gtk_widget_has_css_class(node, "drop-after"));
out:
    g_clear_object(&w.row);
    g_clear_object(&node);
}

/* ---- main --------------------------------------------------------------------------------------
 */

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);
    if (!gtk_init_check()) {
        printf("test_playlist_view: pominięty (brak ekranu)\n");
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

    char *base = g_dir_make_tmp("apollon-playlisty-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    char *path = g_build_filename(base, "library.db", NULL);
    db *d = NULL;
    ctx c = {0};
    sent = g_ptr_array_new_with_free_func(sent_free);
    int64_t first = 0, zero = 0, one = 0, many = 0, holes = 0, order = 0, alt = 0, longer = 0;

    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(build(d) == DB_OK);
    CHECK((first = make_playlist(d, "Nowa playlista 1", NULL, 0)) > 0);
    static const int zero_items[][2] = {{5, 0}, {5, 1}};
    static const int one_items[][2] = {{2, 0}, {2, 1}};
    static const int many_items[][2] = {{0, 0}, {1, 0}, {2, 0}, {3, 0}, {4, 0}};
    static const int hole_items[][2] = {{0, 0}, {-1, 0}, {0, 1}, {1, 0}};
    static const int six[][2] = {{0, 0}, {0, 1}, {1, 0}, {1, 1}, {2, 0}, {2, 1}};
    CHECK((zero = make_playlist(d, "zero", zero_items, 2)) > 0);
    CHECK((one = make_playlist(d, "jeden", one_items, 2)) > 0);
    CHECK((many = make_playlist(d, "wiele", many_items, 5)) > 0);
    CHECK((holes = make_playlist(d, "dziury", hole_items, 4)) > 0);
    CHECK((order = make_playlist(d, "kolejność", six, 6)) > 0);
    CHECK((alt = make_playlist(d, "alt", six, 6)) > 0);
    int (*long_items)[2] = g_malloc(sizeof(int[2]) * LONG_ITEMS);
    for (int i = 0; i < LONG_ITEMS; i++) {
        long_items[i][0] = i % ALBUMS;
        long_items[i][1] = (i / ALBUMS) % PER_ALBUM;
    }
    longer = make_playlist(d, "długa", (const int (*)[2])long_items, LONG_ITEMS);
    g_free(long_items);
    CHECK(longer > 0);

    c.pl = apollon_playlists_new(path);
    apollon_playlists_refresh(c.pl);
    CHECK(spin_until(playlists_idle, c.pl, 10000));
    c.win = apollon_window_new(NULL, NULL);
    gtk_window_set_default_size(GTK_WINDOW(c.win), 1200, 800);
    const gui_sender sender = {.send = fake_send, .user = NULL};
    apollon_window_set_playlists(c.win, c.pl, &sender);
    g_signal_connect(c.win, "play-uris", G_CALLBACK(on_play_uris), NULL);
    gtk_window_present(GTK_WINDOW(c.win));
    spin_for(200);
    CHECK(sidebar_row(&c, many) != NULL);

    test_create_rename(&c, d);
    test_mosaic(&c, zero, one, many);
    test_custom_cover(&c, d, many);
    test_empty(&c, first, one);
    test_unavailable(&c, holes);
    test_drop(&c, d, order);
    test_alt_keys(&c, d, alt);
    test_merge(&c, d, alt);
    test_remove_delete(&c, alt);
    test_recycle(&c, longer);

out:
    answer_all();
    if (c.win != NULL) {
        apollon_window_set_playlists(c.win, NULL, NULL);
        gtk_window_destroy(GTK_WINDOW(c.win));
    }
    spin_for(100);
    g_clear_object(&c.pl);
    g_clear_pointer(&sent, g_ptr_array_unref);
    db_close(d);
    remove_tree(base);
    g_free(path);
    g_free(base);
    g_strfreev(plog.uris);
    g_free(plog.error);
    if (!failed)
        printf("test_playlist_view: OK\n");
    return failed;
}
