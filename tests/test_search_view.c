/*
 * Wyszukiwanie globalne w prawdziwym oknie (M6.6), na małej bazie
 * z daemon/db.h:
 *  1. fraza w polu pokazuje „Wyniki” (najlepszy wynik, utwory, karty);
 *     Esc w polu i w wynikach czyści i wraca do poprzedniego widoku ze
 *     stosem nawigacji nietkniętym; gui.ini nigdy nie dostaje „search”;
 *  2. szybkie pisanie: wyniki starszych zleceń (dostarczone po nowszym) są
 *     wyrzucane — widać tylko ostatnią frazę;
 *  3. Enter od razu po wpisaniu: zapytanie bez opóźnienia, a gra/otwiera
 *     najlepszy wynik PEŁNEJ frazy (z jej odpowiedzi), nie poprzedniej;
 *     opóźnione search-changed nie robi drugiego zlecenia;
 *  4. ↓ z pola = fokus na najlepszym wyniku, ↑ wraca; klik najlepszego albumu
 *     otwiera album;
 *  5. menu kontekstowe M6.4 na wierszu utworu i karcie albumu w wynikach;
 *  6. „Brak wyników dla „…””;
 *  7. „Pokaż wszystkie” i powrót;
 *  8. odświeżenie po zmianie biblioteki i playlist: ta sama fraza, nowe
 *     wyniki, karta z fokusem zostaje (ten sam widżet i obiekt).
 * Ostrzeżenia i critical GTK są fatalne. Bez ekranu: SKIP.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "album_card.h"
#include "card_row.h"
#include "context_menu.h"
#include "db.h"
#include "gui_settings.h"
#include "list_drag.h"
#include "platform/startup.h"
#include "search.h"
#include "search_model.h"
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

/* ---- baza ------------------------------------------------------------------------------ */

typedef struct {
    const char *title, *artist, *album;
} spec;

static const spec library[] = {
    {"Creep", "Radiohead", "Pablo Honey"},
    {"Anyone Can Play Guitar", "Radiohead", "Pablo Honey"},
    {"You", "Radiohead", "Pablo Honey"},
    {"Karma Police", "Radiohead", "OK Computer"},
    {"Airbag", "Radiohead", "OK Computer"},
    {"Łzy", "Kasia", "Płynie rzeka"},
    {"Płynie rzeka", "Kasia", "Płynie rzeka"},
    {"Money", "Pink Floyd", "The Dark Side of the Moon"},
    {"Time", "Pink Floyd", "The Dark Side of the Moon"},
    {"Echo raz", "Echo Band", "Echo A"},
    {"Echo dwa", "Echo Band", "Echo A"},
};

enum { FALA_ALBUMS = 4, FALA_TRACKS = 3 };

static char *uri_for(const char *album, const char *title)
{
    char *a = g_uri_escape_string(album, NULL, FALSE);
    char *t = g_uri_escape_string(title, NULL, FALSE);
    char *uri = g_strdup_printf("local:C:/S/%s/%s.flac", a, t);
    g_free(a);
    g_free(t);
    return uri;
}

static int put(db *d, int64_t folder, const char *title, const char *artist, const char *album,
               int track_no)
{
    char *uri = uri_for(album, title);
    char *p = g_strdup(uri + strlen("local:"));
    db_track r;
    memset(&r, 0, sizeof(r));
    r.uri = uri;
    r.path = p;
    r.folder_id = folder;
    r.title = title;
    r.artist = artist;
    r.album_artist = artist;
    r.album = album;
    r.track_no = track_no;
    r.duration_ms = 200000;
    r.rg_track_gain = r.rg_track_peak = r.rg_album_gain = r.rg_album_peak = NAN;
    const int rc = db_track_put(d, &r, NULL);
    g_free(uri);
    g_free(p);
    return rc;
}

static int build(db *d, int64_t *folder)
{
    int rc = db_folder_add(d, "C:/S", folder);
    for (size_t i = 0; rc == DB_OK && i < G_N_ELEMENTS(library); i++)
        rc = put(d, *folder, library[i].title, library[i].artist, library[i].album, (int)i + 1);
    /* „fala”: 12 utworów — więcej niż pięć pod najlepszym wynikiem. */
    for (int a = 0; rc == DB_OK && a < FALA_ALBUMS; a++)
        for (int t = 0; rc == DB_OK && t < FALA_TRACKS; t++) {
            char album[32], title[32];
            g_snprintf(album, sizeof(album), "Morze %d", a);
            g_snprintf(title, sizeof(title), "Fala %d", a * FALA_TRACKS + t);
            rc = put(d, *folder, title, "Wiatr", album, t + 1);
        }
    return rc;
}

/* ---- wykonanie zapytań ------------------------------------------------------------------- */

/*
 * Ręczne wykonanie: zlecenia czekają w `requests`, test odpowiada w dowolnej
 * kolejności wynikiem search_all na tej samej bazie.
 */
typedef struct {
    guint serial;
    char *phrase;
} request;

static GPtrArray *requests; /* request* */
static search *direct;

static void request_free(gpointer p)
{
    request *r = p;
    g_free(r->phrase);
    g_free(r);
}

static void manual_start(ApollonSearch *self, guint serial, const char *phrase, gpointer user)
{
    (void)self;
    (void)user;
    request *r = g_new0(request, 1);
    r->serial = serial;
    r->phrase = g_strdup(phrase);
    g_ptr_array_add(requests, r);
}

static request *request_for(const char *phrase)
{
    for (guint i = 0; i < requests->len; i++) {
        request *r = g_ptr_array_index(requests, i);
        if (g_strcmp0(r->phrase, phrase) == 0)
            return r;
    }
    return NULL;
}

static bool deliver(ApollonSearch *s, const char *phrase)
{
    request *r = request_for(phrase);
    if (r == NULL) {
        fprintf(stderr, "brak zlecenia „%s”\n", phrase);
        return false;
    }
    const search_limits limits = {.tracks = APOLLON_SEARCH_TRACKS,
                                  .albums = APOLLON_SEARCH_CARDS,
                                  .artists = APOLLON_SEARCH_CARDS,
                                  .playlists = APOLLON_SEARCH_CARDS};
    search_results res;
    const int rc = search_all(direct, r->phrase, &limits, &res);
    apollon_search_deliver(s, r->serial, &res, rc);
    search_results_clear(&res);
    g_ptr_array_remove(requests, r);
    return rc == SEARCH_OK;
}

/* ---- okno -------------------------------------------------------------------------------- */

typedef struct {
    ApollonWindow *win;
    ApollonLibrary *lib;
    ApollonPlaylists *pl;
    char *path, *settings;
    db *d;
    int64_t folder;
    /* sygnały okna */
    char *played_uri;
    gint64 played_album;
} ctx;

static bool library_idle(void *data)
{
    return !apollon_library_is_busy(data);
}

static bool playlists_idle(void *data)
{
    return !apollon_playlists_is_busy(data);
}

static ApollonSearch *model(ctx *c)
{
    return apollon_window_get_search(c->win);
}

static ApollonSearchView *view(ctx *c)
{
    return apollon_window_get_search_view(c->win);
}

static GtkWidget *entry(ctx *c)
{
    return apollon_window_get_search_entry(c->win);
}

static void on_play_track(ApollonWindow *win, const char *uri, gpointer user)
{
    (void)win;
    ctx *c = user;
    g_free(c->played_uri);
    c->played_uri = g_strdup(uri);
}

static void on_play_album(ApollonWindow *win, gint64 album_id, const char *uri, gpointer user)
{
    (void)win;
    (void)uri;
    ctx *c = user;
    c->played_album = album_id;
}

/* Wynik ostatniego zlecenia na listach (domyślne wykonanie w wątku). */
static bool settled(void *data)
{
    ctx *c = data;
    ApollonSearch *s = model(c);
    return !apollon_search_is_pending(s) &&
           apollon_search_get_shown_serial(s) == apollon_search_get_serial(s);
}

typedef struct {
    ctx *c;
    const char *phrase;
} phrase_want;

static bool phrase_shown(void *data)
{
    phrase_want *w = data;
    return g_strcmp0(apollon_search_get_phrase(model(w->c)), w->phrase) == 0 && settled(w->c);
}

/* Wpisanie frazy w pole (search-changed po 100 ms) i czekanie na jej wynik. */
static bool type_and_wait(ctx *c, const char *phrase)
{
    gtk_editable_set_text(GTK_EDITABLE(entry(c)), phrase);
    phrase_want w = {c, phrase};
    if (!spin_until(phrase_shown, &w, 10000)) {
        fprintf(stderr, "„%s”: brak wyniku (fraza modelu „%s”)\n", phrase,
                apollon_search_get_phrase(model(c)));
        return false;
    }
    spin_for(30);
    return true;
}

static const char *best_name(ctx *c, search_kind *kind)
{
    GObject *best = apollon_search_get_best(model(c), kind);
    if (best == NULL)
        return NULL;
    if (APOLLON_IS_ARTIST_ITEM(best))
        return apollon_artist_item_get_name(APOLLON_ARTIST_ITEM(best));
    if (APOLLON_IS_ALBUM_ITEM(best))
        return apollon_album_item_get_title(APOLLON_ALBUM_ITEM(best));
    if (APOLLON_IS_TRACK_ITEM(best))
        return apollon_track_item_get_title(APOLLON_TRACK_ITEM(best));
    return apollon_playlist_info_get_name(APOLLON_PLAYLIST_INFO(best));
}

static bool best_is(ctx *c, search_kind kind, const char *name)
{
    search_kind got = SEARCH_KIND_NONE;
    const char *n = best_name(c, &got);
    const bool ok = got == kind && g_strcmp0(n, name) == 0;
    if (!ok)
        fprintf(stderr, "najlepszy: %d „%s”, oczekiwany %d „%s”\n", (int)got, n ? n : "-",
                (int)kind, name);
    return ok;
}

static gboolean run_shortcut(GtkWidget *w, const char *trigger)
{
    GListModel *ctrls = gtk_widget_observe_controllers(w);
    GtkShortcutTrigger *want = gtk_shortcut_trigger_parse_string(trigger);
    gboolean done = FALSE, found = FALSE;
    for (guint i = 0; !found && i < g_list_model_get_n_items(ctrls); i++) {
        GObject *ctrl = g_list_model_get_item(ctrls, i);
        if (GTK_IS_SHORTCUT_CONTROLLER(ctrl)) {
            GListModel *m = G_LIST_MODEL(ctrl);
            for (guint k = 0; !found && k < g_list_model_get_n_items(m); k++) {
                GtkShortcut *s = g_list_model_get_item(m, k);
                if (gtk_shortcut_trigger_equal(gtk_shortcut_get_trigger(s), want)) {
                    found = TRUE;
                    done = gtk_shortcut_action_activate(gtk_shortcut_get_action(s), 0, w,
                                                        gtk_shortcut_get_arguments(s));
                }
                g_object_unref(s);
            }
        }
        g_object_unref(ctrl);
    }
    g_object_unref(want);
    g_object_unref(ctrls);
    return done;
}

/* Klawisz przez kontroler klawiszy widżetu (GTK 4 nie wstrzykuje zdarzeń). */
static gboolean press_key(GtkWidget *w, guint keyval)
{
    GListModel *ctrls = gtk_widget_observe_controllers(w);
    gboolean handled = FALSE;
    for (guint i = 0; !handled && i < g_list_model_get_n_items(ctrls); i++) {
        GObject *ctrl = g_list_model_get_item(ctrls, i);
        if (GTK_IS_EVENT_CONTROLLER_KEY(ctrl))
            g_signal_emit_by_name(ctrl, "key-pressed", keyval, 0, (GdkModifierType)0, &handled);
        g_object_unref(ctrl);
    }
    g_object_unref(ctrls);
    return handled;
}

static GtkWidget *focus_of(ctx *c)
{
    return gtk_root_get_focus(GTK_ROOT(c->win));
}

static bool focus_within(ctx *c, GtkWidget *w)
{
    GtkWidget *f = focus_of(c);
    return f != NULL && (f == w || gtk_widget_is_ancestor(f, w));
}

static guint nav_depth(ctx *c, const char *view_name)
{
    GListModel *stack =
        adw_navigation_view_get_navigation_stack(apollon_window_get_nav(c->win, view_name));
    const guint n = g_list_model_get_n_items(stack);
    g_object_unref(stack);
    return n;
}

static void collect(GtkWidget *w, GType type, GPtrArray *out)
{
    if (G_TYPE_CHECK_INSTANCE_TYPE(w, type) && gtk_widget_get_mapped(w))
        g_ptr_array_add(out, w);
    for (GtkWidget *ch = gtk_widget_get_first_child(w); ch != NULL;
         ch = gtk_widget_get_next_sibling(ch))
        collect(ch, type, out);
}

/* Wiersz (pudełko z list_item_attach) listy na pozycji `pos`. */
static GtkWidget *row_at(GtkListView *list, guint pos)
{
    GPtrArray *all = g_ptr_array_new();
    collect(GTK_WIDGET(list), GTK_TYPE_BOX, all);
    GtkWidget *found = NULL;
    for (guint i = 0; i < all->len && found == NULL; i++)
        if (list_item_position(g_ptr_array_index(all, i)) == pos)
            found = g_ptr_array_index(all, i);
    g_ptr_array_free(all, TRUE);
    return found;
}

typedef struct {
    GtkListView *list;
    guint pos;
} row_want;

static bool row_ready(void *data)
{
    row_want *w = data;
    return row_at(w->list, w->pos) != NULL;
}

static GtkWidget *wait_row(GtkListView *list, guint pos)
{
    row_want w = {list, pos};
    return spin_until(row_ready, &w, 3000) ? row_at(list, pos) : NULL;
}

static ApollonTrackActions *actions(ctx *c)
{
    return apollon_window_get_track_actions(c->win);
}

static void close_menu(ctx *c)
{
    spin_for(20); /* menu pokazuje się w idle (track_actions.c) */
    GtkPopover *p = apollon_track_actions_get_popover(actions(c));
    if (p != NULL)
        gtk_popover_popdown(p);
    spin_for(20);
}

/* ---- 1. wyniki, Esc, gui.ini ---------------------------------------------------------------- */

static void test_results_and_escape(ctx *c)
{
    gui_settings s = {0};
    fprintf(stderr, "wyniki i Esc\n");
    /* Albumy ze stroną albumu na stosie: po Esc musi zostać. */
    apollon_window_set_view(c->win, "albums");
    {
        char *creep = uri_for("Pablo Honey", "Creep");
        apollon_window_open_album(c->win, apollon_library_album_for_uri(c->lib, creep));
        g_free(creep);
    }
    spin_for(100);
    CHECK(nav_depth(c, "albums") == 2);

    gtk_widget_grab_focus(entry(c));
    CHECK(type_and_wait(c, "radiohead"));
    CHECK(apollon_window_get_searching(c->win));
    CHECK(g_strcmp0(apollon_window_get_view(c->win), "search") == 0);
    CHECK(g_strcmp0(apollon_search_view_get_state(view(c)), "results") == 0);
    CHECK(best_is(c, SEARCH_KIND_ARTIST, "Radiohead"));
    CHECK(g_list_model_get_n_items(apollon_search_get_tracks(model(c))) == 5);
    CHECK(apollon_search_view_get_card(view(c), SEARCH_KIND_ALBUM, 0) != NULL);
    CHECK(apollon_search_view_get_card(view(c), SEARCH_KIND_ALBUM, 1) != NULL);
    CHECK(apollon_search_view_get_card(view(c), SEARCH_KIND_ALBUM, 2) == NULL);
    CHECK(apollon_card_row_get_shown(
              APOLLON_CARD_ROW(apollon_search_view_get_row(view(c), SEARCH_KIND_ALBUM))) == 2);

    /* gui.ini: widok sprzed wyszukiwania. */
    apollon_window_save_settings(c->win);
    gui_settings_load(c->settings, &s);
    CHECK(g_strcmp0(s.view, "albums") == 0);
    gui_settings_clear(&s);

    /* Esc w polu. */
    CHECK(focus_within(c, entry(c)));
    CHECK(run_shortcut(GTK_WIDGET(c->win), "Escape"));
    CHECK(!apollon_window_get_searching(c->win));
    CHECK(g_strcmp0(apollon_window_get_view(c->win), "albums") == 0);
    CHECK(nav_depth(c, "albums") == 2);
    CHECK(g_strcmp0(gtk_editable_get_text(GTK_EDITABLE(entry(c))), "") == 0);
    spin_for(250); /* opóźnione search-changed pustego pola nic nie psuje */
    CHECK(!apollon_window_get_searching(c->win));

    /* Esc w wynikach (fokus na najlepszym), z Wykonawców. */
    apollon_window_set_view(c->win, "artists");
    gtk_widget_grab_focus(entry(c));
    CHECK(type_and_wait(c, "kasia"));
    CHECK(press_key(entry(c), GDK_KEY_Down));
    CHECK(focus_within(c, apollon_search_view_get_best(view(c))));
    CHECK(run_shortcut(GTK_WIDGET(c->win), "Escape"));
    CHECK(g_strcmp0(apollon_window_get_view(c->win), "artists") == 0);
    CHECK(nav_depth(c, "albums") == 2);
    /* Bez wyszukiwania Esc nie jest okna (listy, pola). */
    CHECK(!run_shortcut(GTK_WIDGET(c->win), "Escape"));

    /* Pusta fraza (skasowany tekst) też wraca. */
    apollon_window_set_view(c->win, "tracks");
    CHECK(type_and_wait(c, "echo"));
    CHECK(apollon_window_get_searching(c->win));
    gtk_editable_set_text(GTK_EDITABLE(entry(c)), "");
    spin_for(300);
    CHECK(g_strcmp0(apollon_window_get_view(c->win), "tracks") == 0);
    /* Wybór widoku w panelu zamyka wyniki, tekst zostaje. */
    CHECK(type_and_wait(c, "echo"));
    apollon_window_set_view(c->win, "albums");
    CHECK(!apollon_window_get_searching(c->win));
    CHECK(g_strcmp0(gtk_editable_get_text(GTK_EDITABLE(entry(c))), "echo") == 0);
    gtk_editable_set_text(GTK_EDITABLE(entry(c)), "");
    spin_for(300);

out:
    gui_settings_clear(&s);
}

/* ---- 2. szybkie pisanie ------------------------------------------------------------------- */

static void test_fast_typing(ctx *c)
{
    fprintf(stderr, "szybkie pisanie\n");
    ApollonSearch *s = model(c);
    apollon_search_set_runner(s, manual_start, NULL);
    const guint a = apollon_search_query(s, "r");
    const guint b = apollon_search_query(s, "ra");
    const guint last = apollon_search_query(s, "radiohead");
    CHECK(a < b && b < last && requests->len == 3);
    /* Odpowiedzi w odwrotnej kolejności: najnowsza pierwsza, starsze wyrzucone. */
    CHECK(deliver(s, "radiohead"));
    CHECK(apollon_search_get_shown_serial(s) == last);
    CHECK(best_is(c, SEARCH_KIND_ARTIST, "Radiohead"));
    const guint tracks = g_list_model_get_n_items(apollon_search_get_tracks(s));
    CHECK(deliver(s, "r"));
    CHECK(deliver(s, "ra"));
    CHECK(apollon_search_get_shown_serial(s) == last);
    CHECK(g_strcmp0(apollon_search_get_phrase(s), "radiohead") == 0);
    CHECK(g_list_model_get_n_items(apollon_search_get_tracks(s)) == tracks);
    CHECK(best_is(c, SEARCH_KIND_ARTIST, "Radiohead"));

out:
    g_ptr_array_set_size(requests, 0);
    apollon_search_set_runner(s, NULL, NULL);
    apollon_search_query(s, "");
}

/* ---- 3. Enter od razu po wpisaniu -------------------------------------------------------------
 */

static bool request_arrived(void *data)
{
    return request_for(data) != NULL;
}

static void test_enter_now(ctx *c)
{
    fprintf(stderr, "Enter od razu\n");
    ApollonSearch *s = model(c);
    apollon_search_set_runner(s, manual_start, NULL);
    g_clear_pointer(&c->played_uri, g_free);
    apollon_window_set_view(c->win, "albums");
    adw_navigation_view_pop_to_tag(apollon_window_get_nav(c->win, "albums"), "root");
    spin_for(50);
    gtk_widget_grab_focus(entry(c));

    /* „pab” doszło (po opóźnieniu), ale jego wynik jeszcze nie. */
    gtk_editable_set_text(GTK_EDITABLE(entry(c)), "pab");
    CHECK(spin_until(request_arrived, (void *)"pab", 3000));
    /* Pełna fraza i Enter bez czekania: zlecenie od razu, nic jeszcze nie gra. */
    gtk_editable_set_text(GTK_EDITABLE(entry(c)), "creep");
    g_signal_emit_by_name(entry(c), "activate");
    CHECK(request_for("creep") != NULL);
    CHECK(c->played_uri == NULL);
    /* Wynik „pab” (album Pablo Honey) przychodzi pierwszy — starszy, wyrzucony, nic nie gra. */
    CHECK(deliver(s, "pab"));
    CHECK(c->played_uri == NULL && c->played_album == 0);
    CHECK(nav_depth(c, "albums") == 1);
    /* Opóźnione search-changed tej samej frazy nie robi drugiego zlecenia. */
    spin_for(300);
    CHECK(requests->len == 1);
    /* Wynik „creep”: gra najlepszy wynik pełnej frazy (utwór Creep). */
    CHECK(deliver(s, "creep"));
    spin_for(20);
    {
        char *creep = uri_for("Pablo Honey", "Creep");
        const bool ok = g_strcmp0(c->played_uri, creep) == 0;
        if (!ok)
            fprintf(stderr, "zagrało „%s”\n", c->played_uri ? c->played_uri : "(nic)");
        g_free(creep);
        CHECK(ok);
    }
    /* Enter przy gotowym wyniku: od razu (album → strona albumu). */
    g_clear_pointer(&c->played_uri, g_free);
    gtk_editable_set_text(GTK_EDITABLE(entry(c)), "pablo honey");
    g_signal_emit_by_name(entry(c), "activate");
    CHECK(deliver(s, "pablo honey"));
    spin_for(20);
    CHECK(!apollon_window_get_searching(c->win));
    CHECK(g_strcmp0(apollon_window_get_view(c->win), "albums") == 0);
    CHECK(nav_depth(c, "albums") == 2);

out:
    g_ptr_array_set_size(requests, 0);
    apollon_search_set_runner(s, NULL, NULL);
    gtk_editable_set_text(GTK_EDITABLE(entry(c)), "");
    spin_for(300);
}

/* ---- 4. klawiatura
 * ------------------------------------------------------------------------------- */

static void test_keyboard(ctx *c)
{
    fprintf(stderr, "klawiatura\n");
    apollon_window_set_view(c->win, "albums");
    adw_navigation_view_pop_to_tag(apollon_window_get_nav(c->win, "albums"), "root");
    gtk_widget_grab_focus(entry(c));
    CHECK(type_and_wait(c, "ok computer"));
    CHECK(best_is(c, SEARCH_KIND_ALBUM, "OK Computer"));
    CHECK(press_key(entry(c), GDK_KEY_Down));
    GtkWidget *best = apollon_search_view_get_best(view(c));
    CHECK(focus_within(c, best));
    /* ↑ z najlepszego wyniku: z powrotem w polu. */
    CHECK(press_key(best, GDK_KEY_Up));
    CHECK(focus_within(c, entry(c)));
    /* Enter na najlepszym (klik): album otwarty, wyniki zamknięte. */
    g_signal_emit_by_name(best, "clicked");
    spin_for(50);
    CHECK(!apollon_window_get_searching(c->win));
    CHECK(nav_depth(c, "albums") == 2);
    /* Utwór: Enter na wierszu listy = play-track. */
    g_clear_pointer(&c->played_uri, g_free);
    CHECK(type_and_wait(c, "radiohead"));
    g_signal_emit_by_name(apollon_search_view_get_top_list(view(c)), "activate", 0u);
    CHECK(c->played_uri != NULL);

out:
    gtk_editable_set_text(GTK_EDITABLE(entry(c)), "");
    spin_for(300);
}

/* ---- 5. menu kontekstowe
 * ------------------------------------------------------------------------- */

static void test_menu(ctx *c)
{
    fprintf(stderr, "menu kontekstowe\n");
    CHECK(type_and_wait(c, "radiohead"));
    GtkWidget *row = wait_row(apollon_search_view_get_top_list(view(c)), 1);
    CHECK(row != NULL);
    CHECK(context_menu_open(row, NULL, -1, -1));
    const track_target *t = apollon_track_actions_get_target(actions(c));
    CHECK(t != NULL && t->place == TRACK_PLACE_TRACKS && !t->album && track_target_count(t) == 1);
    {
        ApollonTrackItem *second = g_list_model_get_item(apollon_search_get_tracks(model(c)), 1);
        const bool same = g_strcmp0(t->uris[0], apollon_track_item_get_uri(second)) == 0;
        g_object_unref(second);
        CHECK(same);
    }
    close_menu(c);
    GtkWidget *card = apollon_search_view_get_card(view(c), SEARCH_KIND_ALBUM, 0);
    CHECK(card != NULL);
    CHECK(context_menu_open(gtk_button_get_child(GTK_BUTTON(card)), NULL, -1, -1));
    t = apollon_track_actions_get_target(actions(c));
    CHECK(t != NULL && t->album && t->place == TRACK_PLACE_GRID && t->album_id > 0);
    close_menu(c);
    /* Najlepszy wynik-utwór też ma menu. */
    CHECK(type_and_wait(c, "creep"));
    CHECK(best_is(c, SEARCH_KIND_TRACK, "Creep"));
    CHECK(context_menu_open(apollon_search_view_get_best(view(c)), NULL, -1, -1));
    t = apollon_track_actions_get_target(actions(c));
    CHECK(t != NULL && track_target_count(t) == 1 && t->album_id > 0);
    close_menu(c);

out:
    close_menu(c);
    gtk_editable_set_text(GTK_EDITABLE(entry(c)), "");
    spin_for(300);
}

/* ---- 6–7. brak wyników, „Pokaż wszystkie” -------------------------------------------------------
 */

static void test_empty_and_all(ctx *c)
{
    fprintf(stderr, "brak wyników, pokaż wszystkie\n");
    CHECK(type_and_wait(c, "xyzzy"));
    CHECK(g_strcmp0(apollon_search_view_get_state(view(c)), "empty") == 0);
    CHECK(g_strcmp0(apollon_search_view_get_empty_title(view(c)), "Brak wyników dla „xyzzy”") == 0);
    CHECK(!apollon_search_view_focus_first(view(c)));

    /* Polskie znaki w obie strony. */
    CHECK(type_and_wait(c, "lzy"));
    CHECK(best_is(c, SEARCH_KIND_TRACK, "Łzy"));
    CHECK(type_and_wait(c, "PŁYNIE"));
    CHECK(best_is(c, SEARCH_KIND_ALBUM, "Płynie rzeka"));

    CHECK(type_and_wait(c, "fala"));
    CHECK(g_list_model_get_n_items(apollon_search_get_tracks(model(c))) ==
          FALA_ALBUMS * FALA_TRACKS);
    GtkWidget *all = apollon_search_view_get_all_button(view(c));
    CHECK(gtk_widget_get_visible(all));
    g_signal_emit_by_name(all, "clicked");
    CHECK(g_strcmp0(apollon_search_view_get_state(view(c)), "all") == 0);
    CHECK(wait_row(apollon_search_view_get_all_list(view(c)), FALA_ALBUMS * FALA_TRACKS - 1) !=
          NULL);
    apollon_search_view_show_all(view(c), FALSE);
    CHECK(g_strcmp0(apollon_search_view_get_state(view(c)), "results") == 0);
    /* Mało utworów: bez „Pokaż wszystkie”. */
    CHECK(type_and_wait(c, "kasia"));
    CHECK(!gtk_widget_get_visible(apollon_search_view_get_all_button(view(c))));

out:
    gtk_editable_set_text(GTK_EDITABLE(entry(c)), "");
    spin_for(300);
}

/* ---- 8. odświeżenie po skanie i zmianie playlist --------------------------------------------- */

static bool serial_after(void *data)
{
    ctx *c = ((ctx **)data)[0];
    const guint before = GPOINTER_TO_UINT(((gpointer *)data)[1]);
    return apollon_search_get_shown_serial(model(c)) > before && settled(c);
}

static void test_refresh(ctx *c)
{
    fprintf(stderr, "odświeżenie\n");
    gtk_widget_grab_focus(entry(c));
    CHECK(type_and_wait(c, "echo"));
    GListModel *albums = apollon_search_get_albums(model(c));
    CHECK(g_list_model_get_n_items(albums) == 1);
    GtkWidget *card = apollon_search_view_get_card(view(c), SEARCH_KIND_ALBUM, 0);
    CHECK(card != NULL);
    ApollonAlbumItem *first =
        apollon_album_card_get_album(APOLLON_ALBUM_CARD(gtk_button_get_child(GTK_BUTTON(card))));
    CHECK(first != NULL);
    gtk_widget_grab_focus(card);
    CHECK(focus_of(c) == card);

    /* Nowy album (skan) — po odczycie biblioteki ta sama fraza z nowym numerem. */
    CHECK(put(c->d, c->folder, "Echo trzy", "Echo Band", "Echo B", 1) == DB_OK);
    guint before = apollon_search_get_shown_serial(model(c));
    apollon_library_refresh(c->lib);
    gpointer want[2] = {c, GUINT_TO_POINTER(before)};
    CHECK(spin_until(serial_after, want, 10000));
    spin_for(50);
    CHECK(g_strcmp0(apollon_search_get_phrase(model(c)), "echo") == 0);
    CHECK(g_list_model_get_n_items(albums) == 2);
    CHECK(apollon_search_view_get_card(view(c), SEARCH_KIND_ALBUM, 0) == card);
    CHECK(apollon_album_card_get_album(
              APOLLON_ALBUM_CARD(gtk_button_get_child(GTK_BUTTON(card)))) == first);
    CHECK(focus_of(c) == card);
    CHECK(apollon_search_view_get_card(view(c), SEARCH_KIND_ALBUM, 1) != NULL);

    /* Nowa playlista (playlists_changed → odczyt playlist). */
    CHECK(g_list_model_get_n_items(apollon_search_get_playlists(model(c))) == 0);
    {
        int64_t id = 0;
        CHECK(db_playlist_create(c->d, "Echo lista", NULL, &id) == DB_OK);
    }
    before = apollon_search_get_shown_serial(model(c));
    want[1] = GUINT_TO_POINTER(before);
    apollon_playlists_refresh(c->pl);
    CHECK(spin_until(serial_after, want, 10000));
    CHECK(g_list_model_get_n_items(apollon_search_get_playlists(model(c))) == 1);
    CHECK(apollon_search_view_get_card(view(c), SEARCH_KIND_PLAYLIST, 0) != NULL);
    CHECK(focus_of(c) == card);
    CHECK(spin_until(playlists_idle, c->pl, 10000));

out:
    gtk_editable_set_text(GTK_EDITABLE(entry(c)), "");
    spin_for(300);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);
    if (!gtk_init_check()) {
        printf("test_search_view: pominięty (brak ekranu)\n");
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

    char *base = g_dir_make_tmp("apollon-wyniki-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    char *covers_dir = g_build_filename(base, "covers", NULL);
    ctx c = {0};
    c.path = g_build_filename(base, "library.db", NULL);
    c.settings = g_build_filename(base, "gui.ini", NULL);
    cover_cache *covers = NULL;
    ApollonNowPlaying *np = NULL;
    requests = g_ptr_array_new_with_free_func(request_free);

    CHECK(db_open(c.path, DB_READ_WRITE, &c.d) == DB_OK);
    CHECK(build(c.d, &c.folder) == DB_OK);
    CHECK(search_open(c.path, &direct) == SEARCH_OK);
    c.lib = apollon_library_new(c.path);
    apollon_library_refresh(c.lib);
    CHECK(spin_until(library_idle, c.lib, 60000));
    c.pl = apollon_playlists_new(c.path);
    apollon_playlists_refresh(c.pl);
    CHECK(spin_until(playlists_idle, c.pl, 10000));
    covers = cover_cache_new(covers_dir, 16 * 1024 * 1024);
    np = apollon_now_playing_new();
    c.win = apollon_window_new(NULL, c.settings);
    gtk_window_set_default_size(GTK_WINDOW(c.win), 1200, 800);
    apollon_window_set_library(c.win, c.lib, covers, np);
    apollon_window_set_playlists(c.win, c.pl, NULL);
    g_signal_connect(c.win, "play-track", G_CALLBACK(on_play_track), &c);
    g_signal_connect(c.win, "play-album", G_CALLBACK(on_play_album), &c);
    gtk_window_present(GTK_WINDOW(c.win));
    spin_for(300);

    test_results_and_escape(&c);
    if (!failed)
        test_fast_typing(&c);
    if (!failed)
        test_enter_now(&c);
    if (!failed)
        test_keyboard(&c);
    if (!failed)
        test_menu(&c);
    if (!failed)
        test_empty_and_all(&c);
    if (!failed)
        test_refresh(&c);

out:
    if (c.win != NULL) {
        apollon_window_set_playlists(c.win, NULL, NULL);
        gtk_window_destroy(GTK_WINDOW(c.win));
    }
    spin_for(200);
    g_clear_object(&c.pl);
    g_clear_object(&c.lib);
    g_clear_object(&np);
    if (covers != NULL)
        cover_cache_free(covers);
    g_clear_pointer(&requests, g_ptr_array_unref);
    search_close(direct);
    db_close(c.d);
    remove_tree(base);
    g_free(base);
    g_free(covers_dir);
    g_free(c.path);
    g_free(c.settings);
    g_free(c.played_uri);
    if (!failed)
        printf("test_search_view: OK\n");
    return failed;
}
