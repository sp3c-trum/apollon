/*
 * Panel tekstu (client-gtk/lyrics_view.c) w prawdziwym oknie z arkuszem aplikacji:
 *  - tekst synchronizowany: właściwa linia bieżąca i klasy (.past przed nią, nic
 *    po niej), zmiana linii rusza tylko dwa wiersze, linia sama rusza między
 *    zdarzeniami position, pauza ją zatrzymuje;
 *  - seek w tył i w przód: linia od razu; przewinięcie stawia ją na 1/3 panelu;
 *  - kliknięcie linii → "seek" z jej czasem (i z przesunięciem ±0,5 s, które
 *    jest pamiętane per utwór);
 *  - przewinięcie ręką wstrzymuje przewijanie, wraca przycisk, a po chwili
 *    grania — samo;
 *  - tekst niesynchronizowany bez kliknięć i podświetlenia;
 *  - brak tekstu, wczytywanie, błąd, brak połączenia; zmiana utworu przy
 *    otwartym panelu; „Ogranicz animacje” — przewinięcie od razu.
 *
 * APOLLON_TEST_LYRICS_PNG=<plik> zapisuje wygląd panelu (ręczny podgląd).
 * Ostrzeżenia i critical GTK są fatalne. Bez ekranu: SKIP.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>

#include "empty_state.h"
#include "lyrics_view.h"
#include "platform/startup.h"
#include "theme.h"
#include "ui_text.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

enum { LINES = 60, STEP_MS = 4000 };

static ApollonLyricsView *view;
static gint64 sought;
static int seeks;

static int64_t now_ms(void)
{
    return g_get_monotonic_time() / 1000;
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

static bool never(void *data)
{
    (void)data;
    return false;
}

static bool is_mapped(void *w)
{
    return gtk_widget_get_mapped(w);
}

static GtkWidget *child(const char *name)
{
    return apollon_lyrics_view_get_child(view, name);
}

static GtkWidget *row(int i)
{
    return GTK_WIDGET(gtk_list_box_get_row_at_index(GTK_LIST_BOX(child("list")), i));
}

static const char *page(void)
{
    return gtk_stack_get_visible_child_name(GTK_STACK(child("stack")));
}

static bool page_is(void *name)
{
    return strcmp(page(), name) == 0;
}

static GtkAdjustment *vadj(void)
{
    return gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(child("scroller")));
}

/* Bieżąca `line`, wszystkie wcześniejsze .past, późniejsze bez klas. */
static bool lines_are(int line)
{
    if (apollon_lyrics_view_get_line(view) != line)
        return false;
    for (int i = 0; i < LINES; i++) {
        const bool cur = gtk_widget_has_css_class(row(i), "current");
        const bool past = gtk_widget_has_css_class(row(i), "past");
        if (cur != (i == line) || past != (i < line)) {
            fprintf(stderr, "linia %d przy bieżącej %d: current %d, past %d\n", i, line, cur, past);
            return false;
        }
    }
    return true;
}

static bool line_is(void *data)
{
    return apollon_lyrics_view_get_line(view) == GPOINTER_TO_INT(data);
}

/* Bieżąca linia stoi na 1/3 panelu (środkiem, z dokładnością do piksela). */
static bool placed(void *data)
{
    (void)data;
    GtkWidget *r = row(apollon_lyrics_view_get_line(view));
    GtkWidget *sw = child("scroller");
    graphene_rect_t b;
    if (r == NULL || gtk_adjustment_get_page_size(vadj()) < 100 || gtk_widget_get_height(r) <= 0 ||
        !gtk_widget_compute_bounds(r, sw, &b))
        return false;
    const double middle = b.origin.y + b.size.height / 2;
    return fabs(middle - gtk_adjustment_get_page_size(vadj()) / 3) < 1.5;
}

static lyrics_text *make_text(const char *uri, bool synced)
{
    int64_t times[LINES];
    char *lines[LINES];
    for (int i = 0; i < LINES; i++) {
        /* Co dziewiąta to przerwa; reszta różnej długości, także zawijane. */
        lines[i] = i % 9 == 8 ? g_strdup("")
                              : g_strdup_printf("%s, linia %d%s", uri + 6, i + 1,
                                                i % 4 == 1 ? " i jeszcze kilka słów, żeby ta "
                                                             "jedna zajęła więcej miejsca"
                                                           : "");
        times[i] = synced ? (int64_t)i * STEP_MS : -1;
    }
    lyrics_text *t = lyrics_text_new(uri, synced, LINES, times, lines);
    for (int i = 0; i < LINES; i++)
        g_free(lines[i]);
    return t;
}

static void show(const char *uri, lyrics_text *t)
{
    apollon_lyrics_view_set_track(view, uri);
    apollon_lyrics_view_set_content(view, LYRICS_FETCH_READY, t, NULL);
}

static void on_seek(ApollonLyricsView *v, gint64 ms, gpointer user)
{
    (void)v;
    (void)user;
    sought = ms;
    seeks++;
}

static int searches, saves;

static void on_count(ApollonLyricsView *v, gpointer user)
{
    (void)v;
    ++*(int *)user;
}

static void click(const char *name)
{
    g_signal_emit_by_name(child(name), "clicked");
}

static void dump_png_to(GtkWidget *w, const char *path)
{
    const int width = gtk_widget_get_width(w), height = gtk_widget_get_height(w);
    GdkPaintable *paintable = gtk_widget_paintable_new(w);
    GtkSnapshot *snap = gtk_snapshot_new();
    gdk_paintable_snapshot(paintable, snap, width, height);
    GskRenderNode *node = gtk_snapshot_free_to_node(snap);
    if (node != NULL) {
        GdkTexture *t =
            gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(w)), node,
                                        &GRAPHENE_RECT_INIT(0, 0, (float)width, (float)height));
        g_remove(path);
        gdk_texture_save_to_png(t, path);
        g_object_unref(t);
        gsk_render_node_unref(node);
    }
    g_object_unref(paintable);
}

static void dump_png(GtkWidget *w)
{
    const char *path = g_getenv("APOLLON_TEST_LYRICS_PNG");
    if (path != NULL)
        dump_png_to(w, path);
}

/* APOLLON_TEST_LYRICS_ONLINE_PNG=<początek nazwy>: stany LRCLIB, po jednym pliku. */
static void dump_online(const char *state)
{
    const char *prefix = g_getenv("APOLLON_TEST_LYRICS_ONLINE_PNG");
    if (prefix == NULL)
        return;
    spin_until(never, NULL, 400);
    char *path = g_strdup_printf("%s-%s.png", prefix, state);
    dump_png_to(GTK_WIDGET(gtk_widget_get_root(GTK_WIDGET(view))), path);
    g_free(path);
}

/* Klasy zmienione przy przejściu do następnej linii. */
static int class_changes;

static void on_classes(GObject *o, GParamSpec *p, gpointer user)
{
    (void)o;
    (void)p;
    (void)user;
    class_changes++;
}

static void test_synced(lyrics_text *a)
{
    show("local:A", a);
    CHECK(strcmp(page(), "text") == 0);
    CHECK(gtk_widget_get_visible(child("shift_box")));
    apollon_lyrics_view_set_position(view, 10 * STEP_MS + 100, now_ms());
    CHECK(lines_are(10));
    CHECK(spin_until(placed, NULL, 3000));
    for (int i = 0; i < LINES; i++)
        CHECK(gtk_widget_get_visible(row(i)));
    spin_until(never, NULL, 250); /* przejścia kolorów */
    dump_png(GTK_WIDGET(gtk_widget_get_root(GTK_WIDGET(view))));

    /* Następna linia: dwa wiersze, każdy klasa zdjęta i założona. */
    gulong ids[LINES];
    for (int i = 0; i < LINES; i++)
        ids[i] = g_signal_connect(row(i), "notify::css-classes", G_CALLBACK(on_classes), NULL);
    class_changes = 0;
    int touched = 0;
    apollon_lyrics_view_set_position(view, 11 * STEP_MS, now_ms() + 1);
    CHECK(lines_are(11));
    touched = class_changes;
    CHECK(touched > 0 && touched <= 4);
    for (int i = 0; i < LINES; i++)
        g_signal_handler_disconnect(row(i), ids[i]);
    CHECK(spin_until(placed, NULL, 3000));

    /* Między zdarzeniami position linia rusza z zegara… */
    apollon_lyrics_view_set_playing(view, TRUE);
    apollon_lyrics_view_set_position(view, 13 * STEP_MS - 300, now_ms() + 2);
    CHECK(lines_are(12));
    CHECK(spin_until(line_is, GINT_TO_POINTER(13), 3000));
    CHECK(lines_are(13));
    /* … a na pauzie stoi. */
    apollon_lyrics_view_set_position(view, 15 * STEP_MS - 200, now_ms() + 3);
    apollon_lyrics_view_set_playing(view, FALSE);
    CHECK(!spin_until(line_is, GINT_TO_POINTER(15), 500));
    CHECK(lines_are(14));
    /* Drobna korekta wstecz nie cofa linii. */
    apollon_lyrics_view_set_position(view, 15 * STEP_MS + 10, now_ms() + 4);
    apollon_lyrics_view_set_position(view, 15 * STEP_MS - 60, now_ms() + 5);
    CHECK(lines_are(15));

    /* Seek w przód i w tył: od razu, bez czekania na position. */
    apollon_lyrics_view_seek(view, 40 * STEP_MS + 5);
    CHECK(lines_are(40));
    CHECK(spin_until(placed, NULL, 3000));
    apollon_lyrics_view_set_position(view, 15 * STEP_MS, now_ms() + 6); /* spóźniona */
    CHECK(lines_are(40));
    apollon_lyrics_view_seek(view, 5 * STEP_MS);
    CHECK(lines_are(5));
    CHECK(spin_until(placed, NULL, 3000));
}

static void test_click(void)
{
    /* Klik i Enter to ten sam sygnał listy. */
    seeks = 0;
    g_signal_emit_by_name(child("list"), "row-activated", row(20));
    CHECK(seeks == 1 && sought == 20 * STEP_MS);
    CHECK(lines_are(20));
    gtk_widget_activate(row(21));
    CHECK(seeks == 2 && sought == 21 * STEP_MS);

    /* Korekta: tekst później o 1 s — klik trafia o 1 s dalej, linia ta sama. */
    click("later_button");
    click("later_button");
    CHECK(strcmp(gtk_label_get_text(GTK_LABEL(child("shift_label"))), "+1,0 s") == 0);
    CHECK(gtk_widget_get_visible(child("shift_label")));
    CHECK(lines_are(20));
    g_signal_emit_by_name(child("list"), "row-activated", row(30));
    CHECK(sought == 30 * STEP_MS + 1000);
    CHECK(lines_are(30));
}

static void test_shift_memory(lyrics_text *a, lyrics_text *b)
{
    /* Inny utwór ma swoje przesunięcie, powrót przywraca zapamiętane. */
    show("local:B", b);
    CHECK(!gtk_widget_get_visible(child("shift_label")));
    CHECK(lines_are(0)); /* nowy utwór od początku */
    show("local:A", a);
    CHECK(strcmp(gtk_label_get_text(GTK_LABEL(child("shift_label"))), "+1,0 s") == 0);
    CHECK(lines_are(-1)); /* pierwsza linia dopiero w 1,0 s */
    CHECK(apollon_lyrics_view_shift(view, -2));
    CHECK(!gtk_widget_get_visible(child("shift_label")));
    CHECK(lines_are(0));
}

static bool resumed(void *data)
{
    (void)data;
    return !apollon_lyrics_view_get_suspended(view);
}

static void test_manual_scroll(void)
{
    apollon_lyrics_view_seek(view, 10 * STEP_MS);
    CHECK(spin_until(placed, NULL, 3000));
    CHECK(!apollon_lyrics_view_get_suspended(view) &&
          !gtk_widget_get_visible(child("back_button")));

    /* Jak kółko albo pasek przewijania: zmiana wartości nie od nas. */
    gtk_adjustment_set_value(vadj(), 900);
    CHECK(apollon_lyrics_view_get_suspended(view) && gtk_widget_get_visible(child("back_button")));
    apollon_lyrics_view_set_position(view, 11 * STEP_MS, now_ms() + 10);
    apollon_lyrics_view_set_position(view, 12 * STEP_MS, now_ms() + 2000);
    spin_until(never, NULL, 450);
    CHECK(fabs(gtk_adjustment_get_value(vadj()) - 900) < 0.5); /* linia idzie, widok stoi */

    click("back_button");
    CHECK(!apollon_lyrics_view_get_suspended(view) &&
          !gtk_widget_get_visible(child("back_button")));
    CHECK(spin_until(placed, NULL, 3000));

    /* Samo wraca tylko w czasie grania. */
    apollon_lyrics_view_set_resume_ms(view, 200);
    gtk_adjustment_set_value(vadj(), 1200);
    CHECK(!spin_until(resumed, NULL, 600));
    apollon_lyrics_view_set_playing(view, TRUE);
    CHECK(spin_until(resumed, NULL, 3000));
    CHECK(spin_until(placed, NULL, 3000));
    apollon_lyrics_view_set_playing(view, FALSE);

    /* Klik w linię też kończy wstrzymanie. */
    gtk_adjustment_set_value(vadj(), 1200);
    CHECK(apollon_lyrics_view_get_suspended(view));
    g_signal_emit_by_name(child("list"), "row-activated", row(25));
    CHECK(!apollon_lyrics_view_get_suspended(view));
    CHECK(spin_until(placed, NULL, 3000));
}

static void test_unsynced(lyrics_text *u)
{
    show("local:C", u);
    CHECK(strcmp(page(), "text") == 0);
    CHECK(!gtk_widget_get_visible(child("shift_box")));
    CHECK(!apollon_lyrics_view_shift(view, 1));
    CHECK(gtk_widget_has_css_class(row(0), "plain"));
    CHECK(!gtk_list_box_row_get_activatable(GTK_LIST_BOX_ROW(row(3))));
    seeks = 0;
    gtk_widget_activate(row(3));
    g_signal_emit_by_name(child("list"), "row-activated", row(3));
    CHECK(seeks == 0);
    apollon_lyrics_view_set_position(view, 20 * STEP_MS, now_ms() + 3000);
    CHECK(lines_are(-1));
    spin_until(never, NULL, 200);
    gtk_adjustment_set_value(vadj(), 300);
    CHECK(!apollon_lyrics_view_get_suspended(view));
    CHECK(gtk_adjustment_get_value(vadj()) == 300);
}

static void test_states(lyrics_text *a)
{
    ApollonEmptyState *empty = APOLLON_EMPTY_STATE(child("empty_state"));
    apollon_lyrics_view_set_track(view, "local:C:/M/Las.flac");
    CHECK(strcmp(page(), "blank") == 0); /* bez mignięcia przy szybkim wczytaniu */
    CHECK(spin_until(page_is, "loading", 3000));
    /* Spóźniony tekst innego utworu nie wchodzi na ekran. */
    apollon_lyrics_view_set_content(view, LYRICS_FETCH_READY, a, NULL);
    CHECK(strcmp(page(), "loading") == 0);

    apollon_lyrics_view_set_content(view, LYRICS_FETCH_NONE, NULL, NULL);
    CHECK(strcmp(page(), "empty") == 0);
    CHECK(strcmp(apollon_empty_state_get_title(empty), "Brak tekstu dla tego utworu") == 0);
    CHECK(strstr(apollon_empty_state_get_description(empty), "Las.lrc") != NULL);
    apollon_lyrics_view_set_content(view, LYRICS_FETCH_ERROR, NULL, "nie ma pliku");
    CHECK(strcmp(apollon_empty_state_get_description(empty), "nie ma pliku") == 0);
    apollon_lyrics_view_set_connected(view, FALSE);
    CHECK(strcmp(apollon_empty_state_get_title(empty), "Brak połączenia z apollond") == 0);
    apollon_lyrics_view_set_connected(view, TRUE);
    CHECK(strcmp(apollon_empty_state_get_description(empty), "nie ma pliku") == 0);
}

/* LRCLIB: przycisk w pustym stanie, podpis i zapis pod pobranym tekstem. */
static void test_online(void)
{
    ApollonEmptyState *empty = APOLLON_EMPTY_STATE(child("empty_state"));
    GtkWidget *button = child("search_button");
    apollon_lyrics_view_set_track(view, "local:C:/M/Las.flac");
    apollon_lyrics_view_set_online(view, LYRICS_ONLINE_UNAVAILABLE);
    CHECK(!gtk_widget_get_visible(child("online_box"))); /* jeszcze wczytuje */
    apollon_lyrics_view_set_content(view, LYRICS_FETCH_NONE, NULL, NULL);
    CHECK(gtk_widget_get_visible(child("online_box")) && !gtk_widget_get_sensitive(button));

    apollon_lyrics_view_set_online(view, LYRICS_ONLINE_IDLE);
    CHECK(gtk_widget_get_sensitive(button) && !gtk_widget_get_visible(child("search_spinner")));
    CHECK(strcmp(gtk_button_get_label(GTK_BUTTON(button)), "Szukaj tekstu w LRCLIB") == 0);
    CHECK(strstr(gtk_label_get_text(GTK_LABEL(child("search_note"))), "lrclib.net") != NULL);
    dump_online("przycisk");
    click("search_button");
    CHECK(searches == 1);
    apollon_lyrics_view_set_online(view, LYRICS_ONLINE_SEARCHING);
    CHECK(!gtk_widget_get_sensitive(button) && gtk_widget_get_visible(child("search_spinner")));
    dump_online("szukam");
    apollon_lyrics_view_set_online(view, LYRICS_ONLINE_NONE);
    CHECK(strcmp(apollon_empty_state_get_title(empty), "LRCLIB nie ma tego tekstu") == 0);
    apollon_lyrics_view_set_online(view, LYRICS_ONLINE_FAILED);
    CHECK(gtk_widget_get_sensitive(button));
    CHECK(strcmp(gtk_button_get_label(GTK_BUTTON(button)), "Spróbuj ponownie") == 0);
    apollon_lyrics_view_set_content(view, LYRICS_FETCH_ERROR, NULL, "nie ma pliku");
    CHECK(!gtk_widget_get_visible(child("online_box")));

    lyrics_text *t = make_text("local:C:/M/Las.flac", true);
    apollon_lyrics_view_set_content(view, LYRICS_FETCH_READY, t, NULL);
    CHECK(!gtk_widget_get_visible(child("source_label")));
    CHECK(!gtk_widget_get_visible(child("menu_button")));
    gtk_widget_activate_action(GTK_WIDGET(view), "lyrics.save", NULL);
    CHECK(saves == 0); /* akcja wyłączona */
    lyrics_text *net = make_text("local:C:/M/Las.flac", true);
    net->source = PROTOCOL_LYRICS_LRCLIB;
    apollon_lyrics_view_set_content(view, LYRICS_FETCH_READY, net, NULL);
    CHECK(gtk_widget_get_visible(child("source_label")));
    CHECK(gtk_widget_get_visible(child("menu_button")));
    dump_online("tekst");
    CHECK(gtk_widget_activate_action(GTK_WIDGET(view), "lyrics.save", NULL) && saves == 1);
    apollon_lyrics_view_set_connected(view, FALSE);
    CHECK(!gtk_widget_get_visible(child("source_label")));
    apollon_lyrics_view_set_connected(view, TRUE);
    lyrics_text_unref(t);
    lyrics_text_unref(net);
}

/* Nowy tekst ma cały układ (wiersze dochodzą porcjami) i jest widoczny. */
static bool laid_out(void *data)
{
    (void)data;
    return !gtk_widget_has_css_class(child("list"), "placing");
}

static void test_reduced(lyrics_text *b)
{
    show("local:B", b);
    g_object_set(gtk_settings_get_default(), "gtk-enable-animations", FALSE, NULL);
    CHECK(spin_until(laid_out, NULL, 5000));
    apollon_lyrics_view_seek(view, 30 * STEP_MS);
    /* Cel od razu, bez klatek pośrednich (układ dogania w następnej klatce). */
    const double value = gtk_adjustment_get_value(vadj());
    CHECK(spin_until(placed, NULL, 3000));
    CHECK(gtk_adjustment_get_value(vadj()) == value);
    g_object_set(gtk_settings_get_default(), "gtk-enable-animations", TRUE, NULL);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);
    if (!gtk_init_check()) {
        printf("test_lyrics_view: pominięty (brak ekranu)\n");
        return 77;
    }
    adw_init();
    g_log_set_always_fatal(G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL);
    if (ui_text_init() != 0)
        return 1;
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_resource(css, "/io/github/sp3c_trum/Apollon/style.css");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
    gui_theme_install();
    g_object_set(gtk_settings_get_default(), "gtk-enable-animations", TRUE, NULL);

    char *dir = g_dir_make_tmp("apollon-tekst-XXXXXX", NULL);
    if (dir == NULL)
        return 1;
    char *path = g_build_filename(dir, "lyrics-offsets.tsv", NULL);
    lyrics_offsets *offsets = lyrics_offsets_new(path);

    GtkWidget *win = gtk_window_new();
    gtk_window_set_default_size(GTK_WINDOW(win), 380, 620);
    view = g_object_new(APOLLON_TYPE_LYRICS_VIEW, NULL);
    gtk_widget_add_css_class(GTK_WIDGET(view), "queue-panel");
    gtk_widget_add_css_class(GTK_WIDGET(view), "lyrics-panel");
    gtk_window_set_child(GTK_WINDOW(win), GTK_WIDGET(view));
    g_signal_connect(view, "seek", G_CALLBACK(on_seek), NULL);
    g_signal_connect(view, "search", G_CALLBACK(on_count), &searches);
    g_signal_connect(view, "save", G_CALLBACK(on_count), &saves);
    apollon_lyrics_view_set_offsets(view, offsets);
    apollon_lyrics_view_set_connected(view, TRUE);
    gtk_window_present(GTK_WINDOW(win));

    lyrics_text *a = make_text("local:A", true), *b = make_text("local:B", true);
    lyrics_text *u = make_text("local:C", false);
    if (spin_until(is_mapped, view, 10000)) {
        test_synced(a);
        test_click();
        test_shift_memory(a, b);
        test_manual_scroll();
        test_unsynced(u);
        test_states(a);
        test_online();
        test_reduced(b);
    } else {
        CHECK(!"okno się nie pokazało");
    }

    gtk_window_destroy(GTK_WINDOW(win));
    spin_until(never, NULL, 50);
    lyrics_text_unref(a);
    lyrics_text_unref(b);
    lyrics_text_unref(u);
    lyrics_offsets_free(offsets);
    g_remove(path);
    g_rmdir(dir);
    g_free(path);
    g_free(dir);
    if (!failed)
        printf("test_lyrics_view: OK\n");
    return failed;
}
