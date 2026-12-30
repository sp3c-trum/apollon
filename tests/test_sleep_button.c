/*
 * Wyłącznik czasowy w GUI (M12.4) w prawdziwych oknach: pasek, „Teraz odtwarzane”,
 * mini i menu utworu. Polecenia idą do fake_send, stan „z demona” podaje test.
 *  1. bez grania opcje nieaktywne; wybór wysyła polecenie i nic nie zmienia sam;
 *  2. ustawiony: klasa .active, odliczanie w każdym miejscu, podpowiedź; po upływie
 *     czasu napis zmienia się bez zdarzenia z demona; anulowanie;
 *  3. własny czas (też wpisany z klawiatury), koniec utworu, albumu i kolejki, błąd;
 *  4. wąski pasek: „…” z jedną pozycją, a przy ustawionym wyłączniku księżyc;
 *  5. Ctrl+T w obu oknach, menu mini; menu grającego utworu, także w kolejce.
 * APOLLON_TEST_SLEEP_PNG=<katalog>: obrazy okien i okienek (podgląd ręczny).
 * Ostrzeżenia i critical GTK są fatalne. Bez ekranu: SKIP.
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>

#include "context_menu.h"
#include "mini_window.h"
#include "platform/startup.h"
#include "track_actions.h"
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

#define URI "local:C:/M/gra.flac"
#define OTHER "local:C:/M/inny.flac"

static ApollonWindow *win;
static ApollonMiniWindow *mini;
static ApollonSleep *model;
static char *last_error;

static struct {
    protocol_command cmd;
    int count;
    gui_reply_fn done;
    gpointer user;
} sent;

static void fake_send(gpointer user, protocol_command *cmd, gui_reply_fn done, gpointer done_user)
{
    (void)user;
    if (sent.done != NULL)
        sent.done(NULL, "bez odpowiedzi", sent.user);
    sent.cmd = *cmd;
    sent.count++;
    sent.done = done;
    sent.user = done_user;
}

static void answer(const char *error)
{
    static const protocol_response ok = {.ok = true};
    gui_reply_fn done = sent.done;
    sent.done = NULL;
    if (done != NULL)
        done(error == NULL ? &ok : NULL, error, sent.user);
}

static bool sent_mode(protocol_sleep_mode mode, int minutes)
{
    const bool good = sent.done != NULL && sent.cmd.cmd == PROTOCOL_CMD_SLEEP_SET &&
                      sent.cmd.sleep.mode == mode && sent.cmd.sleep.minutes == minutes;
    answer(NULL);
    return good;
}

static void on_failed(ApollonSleep *s, const char *text, gpointer user)
{
    (void)s;
    (void)user;
    g_free(last_error);
    last_error = g_strdup(text);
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

static bool is_mapped(void *w)
{
    return gtk_widget_get_mapped(w);
}

static bool is_unmapped(void *w)
{
    return !gtk_widget_get_mapped(w);
}

static bool text_1min(void *button)
{
    return strcmp(apollon_sleep_button_get_text(button), "60 s") == 0;
}

static bool mini_has_chooser(void *data)
{
    (void)data;
    GtkPopover *p = apollon_mini_window_get_popover(mini);
    return APOLLON_IS_SLEEP_POPOVER(p) && gtk_widget_get_mapped(GTK_WIDGET(p));
}

static bool mini_has_menu(void *data)
{
    (void)data;
    GtkPopover *p = apollon_mini_window_get_popover(mini);
    return GTK_IS_POPOVER_MENU(p) && gtk_widget_get_mapped(GTK_WIDGET(p));
}

static bool mini_has_nothing(void *data)
{
    (void)data;
    return apollon_mini_window_get_popover(mini) == NULL;
}

static GtkWidget *child(ApollonSleepPopover *p, const char *name)
{
    return GTK_WIDGET(
        gtk_widget_get_template_child(GTK_WIDGET(p), APOLLON_TYPE_SLEEP_POPOVER, name));
}

/* Przycisk minut po napisie. */
static GtkWidget *preset(ApollonSleepPopover *p, const char *minutes)
{
    for (GtkWidget *w = gtk_widget_get_first_child(child(p, "preset_box")); w != NULL;
         w = gtk_widget_get_next_sibling(w))
        if (GTK_IS_BUTTON(w) && g_strcmp0(gtk_button_get_label(GTK_BUTTON(w)), minutes) == 0)
            return w;
    return NULL;
}

static void click(GtkWidget *w)
{
    g_signal_emit_by_name(w, "clicked");
}

static bool tip_is(ApollonSleepButton *b, const char *want)
{
    const char *got =
        gtk_widget_get_tooltip_text(GTK_WIDGET(apollon_sleep_button_get_menu_button(b)));
    if (g_strcmp0(got, want) != 0)
        fprintf(stderr, "podpowiedź „%s”, oczekiwana „%s”\n", got, want);
    return g_strcmp0(got, want) == 0;
}

static gboolean run_shortcut(GtkWidget *w, const char *trigger)
{
    GtkShortcutTrigger *want = gtk_shortcut_trigger_parse_string(trigger);
    GListModel *ctrls = gtk_widget_observe_controllers(w);
    gboolean found = FALSE, done = FALSE;
    for (guint i = 0; !found && i < g_list_model_get_n_items(ctrls); i++) {
        GObject *ctrl = g_list_model_get_item(ctrls, i);
        GListModel *list = GTK_IS_SHORTCUT_CONTROLLER(ctrl) ? G_LIST_MODEL(ctrl) : NULL;
        for (guint k = 0; list != NULL && !found && k < g_list_model_get_n_items(list); k++) {
            GtkShortcut *s = g_list_model_get_item(list, k);
            if (gtk_shortcut_trigger_equal(gtk_shortcut_get_trigger(s), want)) {
                found = TRUE;
                done = gtk_shortcut_action_activate(gtk_shortcut_get_action(s), 0, w,
                                                    gtk_shortcut_get_arguments(s));
            }
            g_object_unref(s);
        }
        g_object_unref(ctrl);
    }
    g_object_unref(ctrls);
    g_object_unref(want);
    return found && done;
}

/* Podgląd ręczny: widżet z własnym rendererem (okno albo okienko). */
static void dump(GtkWidget *w, const char *name)
{
    const char *dir = g_getenv("APOLLON_TEST_SLEEP_PNG");
    if (dir == NULL)
        return;
    spin_for(400);
    const int width = gtk_widget_get_width(w), height = gtk_widget_get_height(w);
    GdkPaintable *paintable = gtk_widget_paintable_new(w);
    GtkSnapshot *snap = gtk_snapshot_new();
    gdk_paintable_snapshot(paintable, snap, width, height);
    GskRenderNode *node = gtk_snapshot_free_to_node(snap);
    char *path = g_strdup_printf("%s/%s.png", dir, name);
    if (node != NULL) {
        GdkTexture *t =
            gsk_renderer_render_texture(gtk_native_get_renderer(gtk_widget_get_native(w)), node,
                                        &GRAPHENE_RECT_INIT(0, 0, (float)width, (float)height));
        g_remove(path);
        gdk_texture_save_to_png(t, path);
        g_object_unref(t);
        gsk_render_node_unref(node);
    }
    g_free(path);
    g_object_unref(paintable);
}

static void state(protocol_sleep_mode mode, int minutes, int64_t remaining_ms)
{
    const protocol_sleep s = {.mode = mode, .minutes = minutes, .remaining_ms = remaining_ms};
    apollon_sleep_set_state(model, &s);
}

static void test_buttons(ApollonSleepButton *const *all, size_t n)
{
    ApollonSleepButton *bar = all[0];
    ApollonSleepPopover *p = apollon_sleep_button_get_popover(bar);

    /* Pauza: przycisk jest, wybór nieaktywny z powodem. */
    apollon_sleep_set_playing(model, NULL);
    CHECK(!gtk_widget_get_visible(GTK_WIDGET(all[n - 1]))); /* mini: tylko ustawiony */
    CHECK(tip_is(bar, "Wyłącznik czasowy (Ctrl+T)"));
    CHECK(run_shortcut(GTK_WIDGET(win), "<Control>t"));
    CHECK(spin_until(is_mapped, p, 5000));
    CHECK(!gtk_widget_get_sensitive(child(p, "options")));
    CHECK(strcmp(gtk_label_get_text(GTK_LABEL(child(p, "status_label"))),
                 "Najpierw włącz muzykę") == 0);
    CHECK(!gtk_widget_get_visible(child(p, "cancel_button")));

    /* Granie: 30 minut. Do odpowiedzi demona nic się nie zmienia. */
    apollon_sleep_set_playing(model, URI);
    CHECK(gtk_widget_get_sensitive(child(p, "options")));
    CHECK(!gtk_widget_get_visible(child(p, "status_label")));
    dump(GTK_WIDGET(p), "okienko-puste");
    click(preset(p, "30"));
    CHECK(sent_mode(PROTOCOL_SLEEP_MINUTES, 30));
    CHECK(!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(preset(p, "30"))));
    CHECK(!gtk_widget_has_css_class(GTK_WIDGET(bar), "active"));
    CHECK(spin_until(is_unmapped, p, 5000)); /* wybór zamyka okienko */

    state(PROTOCOL_SLEEP_MINUTES, 30, 28 * 60000 - 500);
    for (size_t i = 0; i < n; i++) {
        CHECK(gtk_widget_get_visible(GTK_WIDGET(all[i])));
        CHECK(gtk_widget_has_css_class(GTK_WIDGET(all[i]), "active"));
        CHECK(strcmp(apollon_sleep_button_get_text(all[i]), "28 min") == 0);
        CHECK(tip_is(all[i], "Muzyka zatrzyma się za 28 minut"));
    }
    CHECK(apollon_sleep_button_open(bar) && spin_until(is_mapped, p, 5000));
    CHECK(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(preset(p, "30"))));
    CHECK(!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(preset(p, "45"))));
    dump(GTK_WIDGET(p), "okienko-minuty");
    dump(GTK_WIDGET(win), "okno");
    dump(GTK_WIDGET(mini), "mini");

    /* Upływ czasu widać bez zdarzeń z demona. */
    state(PROTOCOL_SLEEP_MINUTES, 30, 60400);
    CHECK(strcmp(apollon_sleep_button_get_text(bar), "2 min") == 0);
    CHECK(spin_until(text_1min, bar, 3000));

    CHECK(gtk_widget_get_visible(child(p, "cancel_button")));
    click(child(p, "cancel_button"));
    CHECK(sent.done != NULL && sent.cmd.cmd == PROTOCOL_CMD_SLEEP_CANCEL);
    answer(NULL);
    CHECK(gtk_widget_has_css_class(GTK_WIDGET(bar), "active"));
    apollon_sleep_set_state(model, NULL);
    for (size_t i = 0; i < n; i++) {
        CHECK(!gtk_widget_has_css_class(GTK_WIDGET(all[i]), "active"));
        CHECK(strcmp(apollon_sleep_button_get_text(all[i]), "") == 0);
    }

    /* Własny czas: domyślny i wpisany (jeszcze niezatwierdzony Enterem). */
    click(child(p, "set_button"));
    CHECK(sent_mode(PROTOCOL_SLEEP_MINUTES, 25));
    gtk_editable_set_text(GTK_EDITABLE(child(p, "minutes_spin")), "7");
    click(child(p, "set_button"));
    CHECK(sent_mode(PROTOCOL_SLEEP_MINUTES, 7));
    gtk_editable_set_text(GTK_EDITABLE(child(p, "minutes_spin")), "999");
    click(child(p, "set_button"));
    CHECK(sent_mode(PROTOCOL_SLEEP_MINUTES, 180));

    static const struct {
        const char *name;
        protocol_sleep_mode mode;
        const char *tip;
    } goals[] = {
        {"track_button", PROTOCOL_SLEEP_END_OF_TRACK, "Muzyka zatrzyma się po tym utworze"},
        {"album_button", PROTOCOL_SLEEP_END_OF_ALBUM, "Muzyka zatrzyma się po tym albumie"},
        {"queue_button", PROTOCOL_SLEEP_END_OF_QUEUE, "Muzyka zatrzyma się na końcu kolejki"},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(goals); i++) {
        click(child(p, goals[i].name));
        CHECK(sent_mode(goals[i].mode, 0));
        state(goals[i].mode, 0, 0);
        CHECK(tip_is(bar, goals[i].tip));
        CHECK(strcmp(apollon_sleep_button_get_text(bar), "") == 0); /* bez liczby */
        for (size_t k = 0; k < G_N_ELEMENTS(goals); k++)
            CHECK(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(child(p, goals[k].name))) ==
                  (i == k));
    }
    apollon_sleep_set_state(model, NULL);

    click(child(p, "track_button"));
    answer("nic nie gra");
    CHECK(g_strcmp0(last_error, "nic nie gra") == 0);
out:
    return;
}

static void test_narrow(ApollonPlayerBar *bar, ApollonSleepButton *b)
{
    GtkMenuButton *mb = apollon_sleep_button_get_menu_button(b);
    GtkWidget *p = GTK_WIDGET(apollon_sleep_button_get_popover(b));
    spin_until(is_unmapped, p, 5000);
    apollon_player_bar_set_compact(bar, TRUE);
    CHECK(tip_is(b, "Więcej"));
    dump(GTK_WIDGET(bar), "pasek-waski");
    gtk_menu_button_popup(mb);
    GtkWidget *menu = GTK_WIDGET(gtk_menu_button_get_popover(mb));
    CHECK(GTK_IS_POPOVER_MENU(menu) && spin_until(is_mapped, menu, 5000));
    CHECK(gtk_widget_activate_action(menu, "sleep.open", NULL));
    CHECK(spin_until(is_mapped, p, 5000));
    /* Ustawiony: księżyc z czasem zamiast „…”, klik otwiera od razu okienko. */
    state(PROTOCOL_SLEEP_MINUTES, 90, 90 * 60000);
    CHECK(strcmp(apollon_sleep_button_get_text(b), "90 min") == 0);
    gtk_menu_button_popdown(mb);
    CHECK(spin_until(is_unmapped, p, 5000));
    spin_for(50);
    CHECK(GTK_WIDGET(gtk_menu_button_get_popover(mb)) == p);
    dump(GTK_WIDGET(bar), "pasek-waski-ustawiony");
    apollon_sleep_set_state(model, NULL);
    CHECK(GTK_IS_POPOVER_MENU(gtk_menu_button_get_popover(mb)));
    apollon_player_bar_set_compact(bar, FALSE);
    CHECK(GTK_WIDGET(gtk_menu_button_get_popover(mb)) == p);
    CHECK(tip_is(b, "Wyłącznik czasowy (Ctrl+T)"));
out:
    return;
}

static void test_mini(void)
{
    apollon_sleep_set_playing(model, URI);
    CHECK(run_shortcut(GTK_WIDGET(mini), "<Control>t"));
    CHECK(spin_until(mini_has_chooser, NULL, 5000));
    click(preset(APOLLON_SLEEP_POPOVER(apollon_mini_window_get_popover(mini)), "15"));
    CHECK(sent_mode(PROTOCOL_SLEEP_MINUTES, 15));
    CHECK(spin_until(mini_has_nothing, NULL, 5000));

    /* Menu: wyłącznik i „Zatrzymaj po bieżącym”. */
    CHECK(run_shortcut(GTK_WIDGET(mini), "<Shift>F10"));
    CHECK(spin_until(mini_has_menu, NULL, 5000));
    dump(GTK_WIDGET(apollon_mini_window_get_popover(mini)), "mini-menu");
    CHECK(gtk_widget_activate_action(GTK_WIDGET(mini), "mini.stop-after", NULL));
    CHECK(sent_mode(PROTOCOL_SLEEP_END_OF_TRACK, 0));
    CHECK(gtk_widget_activate_action(GTK_WIDGET(mini), "mini.sleep", NULL));
    CHECK(spin_until(mini_has_chooser, NULL, 5000));
    gtk_popover_popdown(apollon_mini_window_get_popover(mini));
    CHECK(spin_until(mini_has_nothing, NULL, 5000));

    /* Ustawiony: księżyc w wierszu tytułu ma własne okienko; okno nie rośnie. */
    state(PROTOCOL_SLEEP_MINUTES, 180, 180 * 60000);
    ApollonSleepButton *b = apollon_mini_window_get_sleep_button(mini);
    CHECK(spin_until(is_mapped, b, 5000));
    spin_for(100);
    CHECK(gtk_widget_get_width(GTK_WIDGET(mini)) == 380);
    CHECK(gtk_widget_get_height(GTK_WIDGET(mini)) == 140);
    CHECK(run_shortcut(GTK_WIDGET(mini), "<Control>t"));
    CHECK(spin_until(is_mapped, apollon_sleep_button_get_popover(b), 5000));
    CHECK(apollon_mini_window_get_popover(mini) == NULL);
    gtk_popover_popdown(GTK_POPOVER(apollon_sleep_button_get_popover(b)));
    apollon_sleep_set_state(model, NULL);
out:
    return;
}

/* Pozycja „track.stop-after” w ostatnio otwartym menu albo NULL. g_free(). */
static char *stop_label(GMenuModel *menu)
{
    char *found = NULL;
    for (int i = 0; menu != NULL && found == NULL && i < g_menu_model_get_n_items(menu); i++) {
        char *action = NULL;
        if (g_menu_model_get_item_attribute(menu, i, "action", "s", &action) &&
            strcmp(action, "track.stop-after") == 0)
            g_menu_model_get_item_attribute(menu, i, "label", "s", &found);
        g_free(action);
        GMenuModel *section = g_menu_model_get_item_link(menu, i, G_MENU_LINK_SECTION);
        if (section != NULL && found == NULL)
            found = stop_label(section);
        g_clear_object(&section);
    }
    return found;
}

static char *open_for(track_place place, const char *uri, bool in_next)
{
    ApollonTrackActions *a = apollon_window_get_track_actions(win);
    track_target *t = track_target_new(place);
    t->uris = g_new0(char *, 2);
    t->uris[0] = g_strdup(uri);
    if (in_next) {
        t->item_ids = g_new0(int64_t, 1);
        t->item_count = 1;
    }
    const GdkRectangle at = {10, 10, 1, 1};
    if (!apollon_track_actions_open(a, GTK_WIDGET(win), &at, t))
        return g_strdup("brak menu");
    return stop_label(apollon_track_actions_get_menu(a));
}

static void test_track_menu(void)
{
    char *label = NULL;
    apollon_sleep_set_playing(model, URI);
    CHECK((label = open_for(TRACK_PLACE_TRACKS, OTHER, false)) == NULL);
    /* Ten sam utwór jeszcze raz w DALEJ nie jest grającym. */
    CHECK((label = open_for(TRACK_PLACE_QUEUE, URI, true)) == NULL);
    CHECK(g_strcmp0(label = open_for(TRACK_PLACE_TRACKS, URI, false), "Zatrzymaj po bieżącym") ==
          0);
    CHECK(gtk_widget_activate_action(GTK_WIDGET(win), "track.stop-after", NULL));
    CHECK(sent_mode(PROTOCOL_SLEEP_END_OF_TRACK, 0));
    state(PROTOCOL_SLEEP_END_OF_TRACK, 0, 0);
    g_free(label);
    CHECK(g_strcmp0(label = open_for(TRACK_PLACE_PLAYLIST, URI, false),
                    "Nie zatrzymuj po bieżącym") == 0);
    CHECK(gtk_widget_activate_action(GTK_WIDGET(win), "track.stop-after", NULL));
    CHECK(sent.done != NULL && sent.cmd.cmd == PROTOCOL_CMD_SLEEP_CANCEL);
    answer(NULL);
    apollon_sleep_set_state(model, NULL);

    /* Wiersz „TERAZ” w panelu kolejki ma to samo menu. */
    protocol_queue_item items[2] = {{.uri = (char *)URI, .title = "a"},
                                    {.uri = (char *)OTHER, .title = "b"}};
    apollon_queue_set_items(apollon_window_get_queue(win), items, 2, 1);
    apollon_queue_set_index(apollon_window_get_queue(win), 0);
    GtkWidget *row = GTK_WIDGET(gtk_widget_get_template_child(
        GTK_WIDGET(apollon_window_get_queue_panel(win)), APOLLON_TYPE_QUEUE_PANEL, "current_row"));
    CHECK(row != NULL && context_menu_open(row, NULL, -1, -1));
    g_free(label);
    label = stop_label(apollon_track_actions_get_menu(apollon_window_get_track_actions(win)));
    CHECK(g_strcmp0(label, "Zatrzymaj po bieżącym") == 0);

    /* Pauza: nic nie gra, więc pozycji nie ma. */
    apollon_sleep_set_playing(model, NULL);
    g_free(label);
    CHECK((label = open_for(TRACK_PLACE_TRACKS, URI, false)) == NULL);
out:
    g_free(label);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);
    if (!gtk_init_check()) {
        printf("test_sleep_button: pominięty (brak ekranu)\n");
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

    const gui_sender sender = {.send = fake_send};
    model = apollon_sleep_new();
    apollon_sleep_set_sender(model, &sender);
    g_signal_connect(model, "failed", G_CALLBACK(on_failed), NULL);
    win = apollon_window_new(NULL, NULL);
    gtk_window_set_default_size(GTK_WINDOW(win), 1200, 800);
    mini = apollon_mini_window_new(NULL, NULL, NULL, NULL, NULL);
    apollon_sleep_set_root(GTK_WIDGET(win), model);
    apollon_sleep_set_root(GTK_WIDGET(mini), model);

    ApollonPlayerBar *bar = apollon_window_get_player_bar(win);
    ApollonNowView *now = apollon_window_get_now_view(win);
    ApollonSleepButton *const all[] = {apollon_player_bar_get_sleep_button(bar),
                                       apollon_now_view_get_sleep_button(now),
                                       apollon_mini_window_get_sleep_button(mini)};
    const protocol_track t = {.uri = (char *)URI, .duration_ms = 50000, .codec = "flac"};
    apollon_player_bar_set_connected(bar, TRUE);
    gtk_window_present(GTK_WINDOW(win));
    gtk_window_present(GTK_WINDOW(mini));
    CHECK(spin_until(is_mapped, win, 10000) && spin_until(is_mapped, mini, 10000));

    /* Nic nie jest bieżące: przycisku nie ma, Ctrl+T mówi dlaczego. */
    CHECK(run_shortcut(GTK_WIDGET(win), "<Control>t"));
    CHECK(g_strcmp0(apollon_window_get_last_toast(win), "Najpierw włącz muzykę") == 0);

    apollon_player_bar_set_state(bar, PROTOCOL_STATE_PLAYING);
    apollon_player_bar_set_track(bar, &t, NULL);
    apollon_now_view_set_connected(now, TRUE);
    apollon_now_view_set_state(now, PROTOCOL_STATE_PLAYING);
    apollon_now_view_set_track(now, &t, NULL);
    apollon_mini_window_set_connected(mini, TRUE);
    apollon_mini_window_set_state(mini, PROTOCOL_STATE_PLAYING);
    apollon_mini_window_set_track(mini, &t);
    CHECK(spin_until(is_mapped, all[0], 5000));

    test_buttons(all, G_N_ELEMENTS(all));
    if (!failed)
        test_narrow(bar, all[0]);
    if (!failed)
        test_mini();
    if (!failed)
        test_track_menu();
out:
    answer(NULL);
    gtk_window_destroy(GTK_WINDOW(mini));
    gtk_window_destroy(GTK_WINDOW(win));
    spin_for(100);
    g_clear_object(&model);
    g_free(last_error);
    if (!failed)
        printf("test_sleep_button: OK\n");
    return failed;
}
