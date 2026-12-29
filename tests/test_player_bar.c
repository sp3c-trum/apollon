/*
 * Pasek odtwarzania (client-gtk/player_bar.c), skróty okna i przenikanie
 * poświaty w prawdziwym oknie GTK:
 *  - strony: offline (wyszarzony, przyciski nieaktywne), empty, playing;
 *    tytuł i podtytuł z biblioteki, z nazwy pliku dla uri spoza niej,
 *    plakietka formatu, czasy, nieznana długość;
 *  - suwak pozycji: position w trakcie przeciągania nie rusza suwaka, po
 *    puszczeniu jeden seek, stare position po seek nie cofa suwaka; seek
 *    z klawiatury ograniczony, ostatnia wartość wysłana;
 *  - głośność: seria zmian → ograniczona liczba set-volume, ostatnia zawsze;
 *    echo starszej wartości nie cofa suwaka; Wycisz/Przywróć (30 bez
 *    zapamiętanej), zapamiętana w gui.ini przeżywa nowe okno;
 *  - każdy przycisk z ikoną: tooltip i etykieta dostępności;
 *  - skróty: kontroler okna w fazie capture; spacja przy fokusie na
 *    GtkListView, GtkGridView i GtkColumnView → play-pause, w polu
 *    wyszukiwania oddana polu; Ctrl+→/←, Ctrl+F;
 *  - poświata: przenikanie przy zmianie utworu (stan AdwAnimation, bez
 *    czekania na zegar), bez animacji przy gtk-enable-animations = false.
 * Ostrzeżenia i critical GTK są fatalne. Bez ekranu: SKIP.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>

#include "bar_logic.h"
#include "cover_cache.h"
#include "db.h"
#include "glow.h"
#include "gui_settings.h"
#include "library_model.h"
#include "now_playing.h"
#include "platform/startup.h"
#include "player_bar.h"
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

static bool library_idle(void *data)
{
    return !apollon_library_is_busy(data);
}

static bool is_mapped(void *data)
{
    return gtk_widget_get_mapped(data);
}

/* ---- baza: jeden album, dwa utwory ---------------------------------------- */

static int put(db *d, int64_t folder, const char *name, const char *title, int no)
{
    char *path = g_strdup_printf("C:/M/%s.flac", name);
    char *uri = g_strconcat("local:", path, NULL);
    db_track r;
    memset(&r, 0, sizeof(r));
    r.uri = uri;
    r.path = path;
    r.folder_id = folder;
    r.title = title;
    r.artist = "Ania";
    r.album_artist = "Ania";
    r.album = "Pole";
    r.disc_no = 1;
    r.track_no = no;
    r.year = 2024;
    r.duration_ms = 240000;
    r.codec = "flac";
    r.sample_rate = 96000;
    r.bits_per_sample = 24;
    r.channels = 2;
    r.rg_track_gain = r.rg_track_peak = r.rg_album_gain = r.rg_album_peak = NAN;
    const int rc = db_track_put(d, &r, NULL);
    g_free(uri);
    g_free(path);
    return rc;
}

static int build_db(const char *path)
{
    db *d = NULL;
    int64_t folder = 0;
    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    int rc = db_open(path, DB_READ_WRITE, &d);
    if (rc == DB_OK)
        rc = db_folder_add(d, "C:/M", &folder);
    if (rc == DB_OK)
        rc = db_begin(d);
    if (rc == DB_OK)
        rc = put(d, folder, "a1", "Sygnał", 1);
    if (rc == DB_OK)
        rc = put(d, folder, "a2", "Szum", 2);
    if (rc == DB_OK)
        rc = db_commit(d);
    db_close(d);
    return rc;
}

/* ---- liczniki sygnałów ------------------------------------------------------ */

typedef struct {
    int play_pause, next, prev, seeks, volumes, opens;
    int64_t last_seek;
    int last_volume;
    int64_t last_album;
    int shuffles, repeats;
    gboolean last_shuffle;
    int last_repeat;
} counts;

static void on_play_pause(ApollonPlayerBar *b, gpointer u)
{
    (void)b;
    ((counts *)u)->play_pause++;
}
static void on_next(ApollonPlayerBar *b, gpointer u)
{
    (void)b;
    ((counts *)u)->next++;
}
static void on_prev(ApollonPlayerBar *b, gpointer u)
{
    (void)b;
    ((counts *)u)->prev++;
}
static void on_seek(ApollonPlayerBar *b, gint64 ms, gpointer u)
{
    (void)b;
    counts *c = u;
    c->seeks++;
    c->last_seek = ms;
}
static void on_volume(ApollonPlayerBar *b, int v, gpointer u)
{
    (void)b;
    counts *c = u;
    c->volumes++;
    c->last_volume = v;
}
static void on_open_album(ApollonPlayerBar *b, gint64 id, gpointer u)
{
    (void)b;
    counts *c = u;
    c->opens++;
    c->last_album = id;
}

static void on_shuffle(ApollonPlayerBar *b, gboolean on, gpointer u)
{
    (void)b;
    counts *c = u;
    c->shuffles++;
    c->last_shuffle = on;
}
static void on_repeat(ApollonPlayerBar *b, int mode, gpointer u)
{
    (void)b;
    counts *c = u;
    c->repeats++;
    c->last_repeat = mode;
}

static void connect_counts(ApollonPlayerBar *bar, counts *c)
{
    g_signal_connect(bar, "set-shuffle", G_CALLBACK(on_shuffle), c);
    g_signal_connect(bar, "set-repeat", G_CALLBACK(on_repeat), c);
    g_signal_connect(bar, "play-pause", G_CALLBACK(on_play_pause), c);
    g_signal_connect(bar, "next", G_CALLBACK(on_next), c);
    g_signal_connect(bar, "prev", G_CALLBACK(on_prev), c);
    g_signal_connect(bar, "seek", G_CALLBACK(on_seek), c);
    g_signal_connect(bar, "set-volume", G_CALLBACK(on_volume), c);
    g_signal_connect(bar, "open-album", G_CALLBACK(on_open_album), c);
}

static GObject *bar_child(ApollonPlayerBar *bar, const char *name)
{
    return gtk_widget_get_template_child(GTK_WIDGET(bar), APOLLON_TYPE_PLAYER_BAR, name);
}

static const char *label_of(ApollonPlayerBar *bar, const char *name)
{
    return gtk_label_get_text(GTK_LABEL(bar_child(bar, name)));
}

static const char *page_of(ApollonPlayerBar *bar)
{
    return gtk_stack_get_visible_child_name(GTK_STACK(bar_child(bar, "bar_stack")));
}

static double range_value(ApollonPlayerBar *bar, const char *name)
{
    return gtk_range_get_value(GTK_RANGE(bar_child(bar, name)));
}

/* Zmiana z ręki: GtkRange emituje change-value i (domyślnie) ustawia wartość. */
static void user_change(ApollonPlayerBar *bar, const char *name, GtkScrollType scroll, double value)
{
    GtkRange *range = GTK_RANGE(bar_child(bar, name));
    gboolean handled = FALSE;
    g_signal_emit_by_name(range, "change-value", scroll, value, &handled);
    if (!handled)
        gtk_range_set_value(range, value);
}

/* Ostatni seek serii z klawiatury już wysłany. */
static bool seek_settled(void *data)
{
    return ((counts *)data)->last_seek == 150250;
}

/* Klik (gtk_widget_activate emituje clicked z opóźnieniem i tylko na pokazanym przycisku). */
static void click(gpointer button)
{
    g_signal_emit_by_name(button, "clicked");
}

/* Przycisk trybu: wciśnięty albo nie, etykieta i początek tooltipu, ikona. */
static bool mode_shown(ApollonPlayerBar *bar, const char *name, bool on, const char *text,
                       const char *icon)
{
    GtkWidget *b = GTK_WIDGET(bar_child(bar, name));
    char *err =
        gtk_test_accessible_check_property(GTK_ACCESSIBLE(b), GTK_ACCESSIBLE_PROPERTY_LABEL, text);
    const char *tip = gtk_widget_get_tooltip_text(b);
    const bool ok = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b)) == on && err == NULL &&
                    tip != NULL && g_str_has_prefix(tip, text) &&
                    g_strcmp0(gtk_button_get_icon_name(GTK_BUTTON(b)), icon) == 0;
    if (!ok)
        fprintf(stderr, "%s: tooltip „%s”, etykieta %s, ikona %s\n", name, tip,
                err != NULL ? err : "zgodna", gtk_button_get_icon_name(GTK_BUTTON(b)));
    g_free(err);
    return ok;
}

#define SHUFFLE_ICON "media-playlist-shuffle-symbolic"
#define REPEAT_ICON "media-playlist-repeat-symbolic"

/* Losowo i powtarzaj: klik tylko prosi, stan zmienia dopiero demon. */
static bool test_modes(ApollonPlayerBar *bar, counts *c)
{
    bool ok = false;
    GtkToggleButton *shuffle = GTK_TOGGLE_BUTTON(bar_child(bar, "shuffle_button"));
    GtkToggleButton *repeat = GTK_TOGGLE_BUTTON(bar_child(bar, "repeat_button"));
    CHECK(gtk_widget_get_sensitive(GTK_WIDGET(shuffle)));
    CHECK(gtk_widget_get_sensitive(GTK_WIDGET(repeat)));
    CHECK(mode_shown(bar, "shuffle_button", false, "Losowo: wyłączone", SHUFFLE_ICON));
    CHECK(mode_shown(bar, "repeat_button", false, "Powtarzaj: wyłączone", REPEAT_ICON));

    /* Klik: jedna prośba, przycisk bez zmian. */
    click(shuffle);
    CHECK(c->shuffles == 1 && c->last_shuffle);
    CHECK(mode_shown(bar, "shuffle_button", false, "Losowo: wyłączone", SHUFFLE_ICON));
    apollon_player_bar_set_modes(bar, TRUE, PROTOCOL_REPEAT_OFF);
    CHECK(mode_shown(bar, "shuffle_button", true, "Losowo: włączone", SHUFFLE_ICON));
    CHECK(c->shuffles == 1); /* stan z demona nie wysyła polecenia */
    click(shuffle);
    CHECK(c->shuffles == 2 && !c->last_shuffle && gtk_toggle_button_get_active(shuffle));

    /* Powtarzaj: wyłączone → wszystko → jeden → wyłączone. */
    click(repeat);
    CHECK(c->repeats == 1 && c->last_repeat == PROTOCOL_REPEAT_ALL);
    CHECK(!gtk_toggle_button_get_active(repeat));
    apollon_player_bar_set_modes(bar, TRUE, PROTOCOL_REPEAT_ALL);
    CHECK(mode_shown(bar, "repeat_button", true, "Powtarzaj: wszystko", REPEAT_ICON));
    click(repeat);
    CHECK(c->repeats == 2 && c->last_repeat == PROTOCOL_REPEAT_ONE);
    apollon_player_bar_set_modes(bar, TRUE, PROTOCOL_REPEAT_ONE);
    CHECK(mode_shown(bar, "repeat_button", true, "Powtarzaj: jeden utwór",
                     "media-playlist-repeat-song-symbolic"));
    click(repeat);
    CHECK(c->repeats == 3 && c->last_repeat == PROTOCOL_REPEAT_OFF);
    apollon_player_bar_set_modes(bar, FALSE, PROTOCOL_REPEAT_OFF);
    CHECK(mode_shown(bar, "repeat_button", false, "Powtarzaj: wyłączone", REPEAT_ICON));
    CHECK(c->shuffles == 2 && c->repeats == 3);
    ok = true;
out:
    return ok;
}

/* ---- pasek ------------------------------------------------------------------ */

static void test_bar(ApollonLibrary *lib, cover_cache *covers)
{
    GtkWidget *window = gtk_window_new();
    ApollonPlayerBar *bar = g_object_new(APOLLON_TYPE_PLAYER_BAR, NULL);
    counts c = {0};
    connect_counts(bar, &c);
    gtk_window_set_child(GTK_WINDOW(window), GTK_WIDGET(bar));
    gtk_window_set_default_size(GTK_WINDOW(window), 1200, 100);
    apollon_player_bar_set_covers(bar, covers);
    gtk_window_present(GTK_WINDOW(window));
    CHECK(spin_until(is_mapped, bar, 10000));

    /* Bez połączenia: wyszarzony, przyciski nieaktywne, skróty nic nie wysyłają. */
    CHECK(g_strcmp0(page_of(bar), "offline") == 0);
    CHECK(gtk_widget_has_css_class(GTK_WIDGET(bar), "offline"));
    CHECK(!gtk_widget_get_sensitive(GTK_WIDGET(bar_child(bar, "play_button"))));
    apollon_player_bar_play_pause(bar);
    CHECK(c.play_pause == 0);

    apollon_player_bar_set_connected(bar, TRUE);
    apollon_player_bar_set_state(bar, PROTOCOL_STATE_STOPPED);
    CHECK(g_strcmp0(page_of(bar), "empty") == 0);
    CHECK(!gtk_widget_has_css_class(GTK_WIDGET(bar), "offline"));
    CHECK(gtk_widget_get_sensitive(GTK_WIDGET(bar_child(bar, "play_button"))));
    CHECK(test_modes(bar, &c));
    /* Kolejka to przełącznik panelu okna (M6.5). */
    CHECK(!gtk_widget_get_sensitive(GTK_WIDGET(bar_child(bar, "lyrics_button")))); /* bez utworu */
    CHECK(GTK_IS_TOGGLE_BUTTON(bar_child(bar, "queue_button")));
    CHECK(g_strcmp0(gtk_actionable_get_action_name(GTK_ACTIONABLE(bar_child(bar, "queue_button"))),
                    "win.show-queue") == 0);

    /* Utwór z biblioteki. */
    const protocol_track t = {.uri = "local:C:/M/a1.flac",
                              .duration_ms = 240000,
                              .sample_rate = 96000,
                              .channels = 2,
                              .bits_per_sample = 24,
                              .codec = "flac"};
    ApollonTrackItem *item = apollon_library_find_track(lib, t.uri);
    CHECK(item != NULL);
    apollon_player_bar_set_track(bar, &t, item);
    apollon_player_bar_set_state(bar, PROTOCOL_STATE_PLAYING);
    CHECK(g_strcmp0(page_of(bar), "playing") == 0);
    CHECK(strcmp(label_of(bar, "title_label"), "Sygnał") == 0);
    CHECK(strcmp(label_of(bar, "subtitle_label"), "Ania · Pole") == 0);
    CHECK(strcmp(label_of(bar, "format_badge"), "FLAC 24/96") == 0);
    CHECK(gtk_widget_get_visible(GTK_WIDGET(bar_child(bar, "format_badge"))));
    CHECK(strcmp(gtk_button_get_icon_name(GTK_BUTTON(bar_child(bar, "play_button"))),
                 "media-playback-pause-symbolic") == 0);
    apollon_player_bar_set_state(bar, PROTOCOL_STATE_PAUSED);
    CHECK(strcmp(gtk_button_get_icon_name(GTK_BUTTON(bar_child(bar, "play_button"))),
                 "media-playback-start-symbolic") == 0);
    apollon_player_bar_set_state(bar, PROTOCOL_STATE_PLAYING);

    /* Klik w utwór → jego album. */
    GtkWidget *now = GTK_WIDGET(bar_child(bar, "now_box"));
    CHECK(gtk_widget_has_css_class(now, "clickable"));
    GListModel *ctrls = gtk_widget_observe_controllers(now);
    for (guint i = 0; i < g_list_model_get_n_items(ctrls); i++) {
        GObject *ctrl = g_list_model_get_item(ctrls, i);
        if (GTK_IS_GESTURE_CLICK(ctrl))
            g_signal_emit_by_name(ctrl, "released", 1, 1.0, 1.0);
        g_object_unref(ctrl);
    }
    g_object_unref(ctrls);
    CHECK(c.opens == 1 && c.last_album == apollon_track_item_get_album_id(item));

    /* Pozycja i czasy. */
    apollon_player_bar_set_position(bar, 61000, 240000);
    CHECK(strcmp(label_of(bar, "time_label"), "1:01") == 0);
    CHECK(strcmp(label_of(bar, "duration_label"), "4:00") == 0);
    CHECK(fabs(range_value(bar, "progress_scale") - 61000) < 0.5);

    /* Przeciąganie: zdarzenia position nie ruszają suwaka; seek po puszczeniu. */
    apollon_player_bar_test_progress_press(bar, TRUE);
    user_change(bar, "progress_scale", GTK_SCROLL_JUMP, 120000);
    CHECK(strcmp(label_of(bar, "time_label"), "2:00") == 0);
    apollon_player_bar_set_position(bar, 61250, 240000);
    apollon_player_bar_set_position(bar, 61500, 240000);
    CHECK(fabs(range_value(bar, "progress_scale") - 120000) < 0.5);
    CHECK(c.seeks == 0);
    apollon_player_bar_test_progress_press(bar, FALSE);
    CHECK(c.seeks == 1 && c.last_seek == 120000);
    /* Stare position (wysłane przed seek) nie cofa suwaka. */
    apollon_player_bar_set_position(bar, 61750, 240000);
    CHECK(fabs(range_value(bar, "progress_scale") - 120000) < 0.5);
    CHECK(strcmp(label_of(bar, "time_label"), "2:00") == 0);
    /* Potwierdzenie — dalej zwykłe zdarzenia. */
    apollon_player_bar_set_position(bar, 120250, 240000);
    CHECK(fabs(range_value(bar, "progress_scale") - 120250) < 0.5);

    /* Klawiatura: seria strzałek → ograniczona liczba seek, ostatnia wartość wysłana. */
    c.seeks = 0;
    for (int i = 1; i <= 6; i++)
        user_change(bar, "progress_scale", GTK_SCROLL_STEP_FORWARD, 120250 + i * 5000.0);
    CHECK(c.seeks >= 1 && c.seeks < 6);
    /* Oczekująca wartość dochodzi z zegara ogranicznika. */
    CHECK(spin_until(seek_settled, &c, 3000));
    CHECK(c.seeks <= 3);

    /* Głośność: seria w czasie krótszym niż odstęp → mało poleceń, ostatnie wysłane. */
    apollon_player_bar_set_volume(bar, 80);
    CHECK(fabs(range_value(bar, "volume_scale") - 80) < 0.5);
    c.volumes = 0;
    apollon_player_bar_test_volume_press(bar, TRUE);
    for (int v = 79; v >= 60; v--)
        user_change(bar, "volume_scale", GTK_SCROLL_JUMP, v);
    CHECK(c.volumes >= 1 && c.volumes <= 3);
    /* Echo starszej wartości w trakcie: suwak zostaje. */
    apollon_player_bar_set_volume(bar, 79);
    CHECK(fabs(range_value(bar, "volume_scale") - 60) < 0.5);
    apollon_player_bar_test_volume_press(bar, FALSE);
    CHECK(c.last_volume == 60);
    apollon_player_bar_set_volume(bar, 75); /* echo sprzed puszczenia */
    CHECK(fabs(range_value(bar, "volume_scale") - 60) < 0.5);
    apollon_player_bar_set_volume(bar, 60); /* potwierdzenie */
    apollon_player_bar_set_volume(bar, 55); /* zmiana z innego klienta */
    CHECK(fabs(range_value(bar, "volume_scale") - 55) < 0.5);

    /* Wycisz / Przywróć. */
    GtkWidget *mute = GTK_WIDGET(bar_child(bar, "mute_button"));
    c.last_volume = -1;
    click(mute);
    CHECK(c.last_volume == 0 && apollon_player_bar_get_volume_before_mute(bar) == 55);
    CHECK(strcmp(gtk_button_get_icon_name(GTK_BUTTON(mute)), "audio-volume-muted-symbolic") == 0);
    CHECK(strcmp(gtk_widget_get_tooltip_text(mute), "Przywróć dźwięk") == 0);
    click(mute);
    CHECK(c.last_volume == 55);
    /* Demon potwierdza 55, potem ktoś inny ścisza do zera; nic nie zapamiętane → 30. */
    apollon_player_bar_set_volume(bar, 55);
    apollon_player_bar_set_volume(bar, 0);
    CHECK(fabs(range_value(bar, "volume_scale")) < 0.5);
    apollon_player_bar_set_volume_before_mute(bar, 0);
    click(mute);
    CHECK(c.last_volume == BAR_UNMUTE_DEFAULT);

    /* Utwór spoza biblioteki: tytuł z pliku, bez podtytułu i bez albumu. */
    const protocol_track loose = {
        .uri = "local:C:/Inne/Żółw.mp3", .duration_ms = -1, .codec = "mp3", .sample_rate = 44100};
    apollon_player_bar_set_track(bar, &loose, NULL);
    CHECK(strcmp(label_of(bar, "title_label"), "Żółw") == 0);
    CHECK(!gtk_widget_get_visible(GTK_WIDGET(bar_child(bar, "subtitle_label"))));
    CHECK(!gtk_widget_has_css_class(now, "clickable"));
    CHECK(strcmp(label_of(bar, "format_badge"), "MP3") == 0);
    /* Nieznana długość: suwak nieaktywny, „–:––”. */
    CHECK(strcmp(label_of(bar, "duration_label"), "–:––") == 0);
    CHECK(!gtk_widget_get_sensitive(GTK_WIDGET(bar_child(bar, "progress_scale"))));

    /* Wąskie okno: bez losowo/powtarzaj, plakietki i suwaka głośności. */
    apollon_player_bar_set_compact(bar, TRUE);
    CHECK(!gtk_widget_get_visible(GTK_WIDGET(bar_child(bar, "shuffle_button"))));
    CHECK(!gtk_widget_get_visible(GTK_WIDGET(bar_child(bar, "repeat_button"))));
    CHECK(!gtk_widget_get_visible(GTK_WIDGET(bar_child(bar, "format_badge"))));
    CHECK(!gtk_widget_get_visible(GTK_WIDGET(bar_child(bar, "volume_scale"))));
    apollon_player_bar_set_compact(bar, FALSE);
    CHECK(gtk_widget_get_visible(GTK_WIDGET(bar_child(bar, "format_badge"))));

    /* Zerwane połączenie. */
    apollon_player_bar_set_connected(bar, FALSE);
    CHECK(g_strcmp0(page_of(bar), "offline") == 0);
    CHECK(gtk_widget_has_css_class(GTK_WIDGET(bar), "offline"));
    CHECK(!gtk_widget_get_sensitive(mute));

out:
    gtk_window_destroy(GTK_WINDOW(window));
}

/*
 * Każdy przycisk z ikoną w szablonie paska ma tooltip i etykietę dostępności
 * (<accessibility><property name="label">). Etykiet dostępności GTK nie
 * oddaje publicznym API, więc sprawdzamy szablon.
 */
static void test_button_labels(void)
{
    char *text = NULL;
    GBytes *ui = g_resources_lookup_data("/io/github/sp3c_trum/Apollon/player_bar.ui", 0, NULL);
    CHECK(ui != NULL);
    text = g_strndup(g_bytes_get_data(ui, NULL), g_bytes_get_size(ui));
    g_bytes_unref(ui);
    int buttons = 0;
    for (const char *p = strstr(text, "<object class=\"Gtk"); p != NULL;
         p = strstr(p + 1, "<object class=\"Gtk")) {
        if (!g_str_has_prefix(p, "<object class=\"GtkButton\"") &&
            !g_str_has_prefix(p, "<object class=\"GtkToggleButton\""))
            continue;
        const char *end = strstr(p, "</object>");
        char *block = g_strndup(p, end != NULL ? (gsize)(end - p) : strlen(p));
        if (strstr(block, "\"icon-name\"") != NULL) {
            buttons++;
            const bool ok = strstr(block, "\"tooltip-text\"") != NULL &&
                            strstr(block, "<accessibility>") != NULL &&
                            strstr(block, "<property name=\"label\"") != NULL;
            if (!ok)
                fprintf(stderr, "przycisk bez tooltipu albo etykiety: %.80s\n", block);
            g_free(block);
            if (!ok) {
                failed = 1;
                break;
            }
        } else {
            g_free(block);
        }
    }
    /* 9 przycisków sterowania (z miniodtwarzaczem i tekstem) i okładka (przycisk z obrazkiem
     * zastępczym). */
    CHECK(buttons == 10);
out:
    g_free(text);
}

/* ---- skróty i gui.ini w oknie ---------------------------------------------- */

static GtkShortcutController *capture_shortcuts(GtkWidget *win)
{
    GtkShortcutController *found = NULL;
    GListModel *ctrls = gtk_widget_observe_controllers(win);
    for (guint i = 0; i < g_list_model_get_n_items(ctrls) && found == NULL; i++) {
        GObject *ctrl = g_list_model_get_item(ctrls, i);
        if (GTK_IS_SHORTCUT_CONTROLLER(ctrl) &&
            gtk_event_controller_get_propagation_phase(GTK_EVENT_CONTROLLER(ctrl)) ==
                GTK_PHASE_CAPTURE)
            found = GTK_SHORTCUT_CONTROLLER(ctrl);
        g_object_unref(ctrl);
    }
    g_object_unref(ctrls);
    return found; /* bez referencji: należy do okna */
}

/* Akcja skrótu o danym wyzwalaczu (np. "space", "<Control>Right"). */
static GtkShortcutAction *shortcut_action(GtkShortcutController *sc, const char *trigger)
{
    GtkShortcutTrigger *want = gtk_shortcut_trigger_parse_string(trigger);
    GtkShortcutAction *action = NULL;
    GListModel *list = G_LIST_MODEL(sc);
    for (guint i = 0; i < g_list_model_get_n_items(list) && action == NULL; i++) {
        GtkShortcut *s = g_list_model_get_item(list, i);
        if (gtk_shortcut_trigger_equal(gtk_shortcut_get_trigger(s), want))
            action = gtk_shortcut_get_action(s);
        g_object_unref(s);
    }
    g_object_unref(want);
    return action;
}

/* Wynik skrótu przy fokusie na `focus` (jak naciśnięcie klawisza w oknie). */
static gboolean press(ApollonWindow *win, GtkShortcutAction *action, GtkWidget *focus)
{
    gtk_widget_grab_focus(focus);
    return gtk_shortcut_action_activate(action, 0, GTK_WIDGET(win), NULL);
}

static GtkWidget *find_type(GtkWidget *w, GType type)
{
    if (G_TYPE_CHECK_INSTANCE_TYPE(w, type) && gtk_widget_get_mapped(w))
        return w;
    for (GtkWidget *c = gtk_widget_get_first_child(w); c != NULL;
         c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *hit = find_type(c, type);
        if (hit != NULL)
            return hit;
    }
    return NULL;
}

typedef struct {
    GtkWidget *root;
    GType type;
} find_req;

static bool type_shown(void *data)
{
    find_req *r = data;
    return find_type(r->root, r->type) != NULL;
}

static GtkWidget *wait_for(GtkWidget *root, GType type)
{
    find_req r = {root, type};
    return spin_until(type_shown, &r, 10000) ? find_type(root, type) : NULL;
}

static bool focus_in(GtkWidget *w)
{
    GtkWidget *focus = gtk_root_get_focus(gtk_widget_get_root(w));
    return focus != NULL && (focus == w || gtk_widget_is_ancestor(focus, w));
}

static int64_t first_album(ApollonLibrary *lib)
{
    GListModel *albums = apollon_library_get_albums(lib);
    ApollonAlbumItem *a = g_list_model_get_item(albums, 0);
    const int64_t id = a != NULL ? apollon_album_item_get_id(a) : 0;
    g_clear_object(&a);
    return id;
}

static void test_window(ApollonLibrary *lib, cover_cache *covers, ApollonNowPlaying *np,
                        const char *ini)
{
    ApollonWindow *win = apollon_window_new(NULL, ini);
    ApollonWindow *again = NULL;
    apollon_window_set_library(win, lib, covers, np);
    ApollonPlayerBar *bar = apollon_window_get_player_bar(win);
    counts c = {0};
    connect_counts(bar, &c);
    apollon_player_bar_set_connected(bar, TRUE);
    gtk_window_present(GTK_WINDOW(win));
    CHECK(spin_until(is_mapped, win, 10000));

    GtkShortcutController *sc = capture_shortcuts(GTK_WIDGET(win));
    CHECK(sc != NULL);
    GtkShortcutAction *space = shortcut_action(sc, "space");
    GtkShortcutAction *next = shortcut_action(sc, "<Control>Right");
    GtkShortcutAction *prev = shortcut_action(sc, "<Control>Left");
    GtkShortcutAction *find = shortcut_action(sc, "<Control>f");
    CHECK(space != NULL && next != NULL && prev != NULL && find != NULL);

    /* Spacja z fokusem na listach: play-pause (obsłużona w capture — lista jej nie dostaje). */
    CHECK(apollon_window_set_view(win, "albums"));
    GtkWidget *grid = wait_for(GTK_WIDGET(win), GTK_TYPE_GRID_VIEW);
    CHECK(grid != NULL);
    CHECK(press(win, space, grid) && c.play_pause == 1);

    CHECK(apollon_window_set_view(win, "tracks"));
    GtkWidget *table = wait_for(GTK_WIDGET(win), GTK_TYPE_COLUMN_VIEW);
    CHECK(table != NULL);
    CHECK(press(win, space, table) && c.play_pause == 2);

    apollon_window_open_album(win, first_album(lib));
    GtkWidget *list =
        wait_for(GTK_WIDGET(apollon_window_get_nav(win, "albums")), GTK_TYPE_LIST_VIEW);
    CHECK(list != NULL);
    CHECK(press(win, space, list) && c.play_pause == 3);

    /* Pole wyszukiwania: skrót oddaje klawisz polu (spacja, Ctrl+strzałki). */
    GtkWidget *search = GTK_WIDGET(
        gtk_widget_get_template_child(GTK_WIDGET(win), APOLLON_TYPE_WINDOW, "search_entry"));
    CHECK(!press(win, space, search) && c.play_pause == 3);
    CHECK(!press(win, next, search) && c.next == 0);
    CHECK(focus_in(search));

    /* Ctrl+→/← poza polem. */
    CHECK(press(win, next, list) && c.next == 1);
    CHECK(press(win, prev, list) && c.prev == 1);

    /* Ctrl+S i Ctrl+R: prośba do demona, także z pola wyszukiwania. */
    GtkShortcutAction *shuffle = shortcut_action(sc, "<Control>s");
    GtkShortcutAction *repeat = shortcut_action(sc, "<Control>r");
    CHECK(shuffle != NULL && repeat != NULL);
    CHECK(press(win, shuffle, list) && c.shuffles == 1 && c.last_shuffle);
    CHECK(press(win, repeat, search) && c.repeats == 1 && c.last_repeat == PROTOCOL_REPEAT_ALL);

    /* Ctrl+F: fokus w polu wyszukiwania. */
    CHECK(press(win, find, list) && focus_in(search));

    /* Wyciszenie zapamiętane w gui.ini przeżywa nowe okno. */
    apollon_player_bar_set_volume(bar, 65);
    c.last_volume = -1;
    click(gtk_widget_get_template_child(GTK_WIDGET(bar), APOLLON_TYPE_PLAYER_BAR, "mute_button"));
    CHECK(c.last_volume == 0);
    gui_settings s;
    gui_settings_load(ini, &s);
    const int saved = s.volume_before_mute;
    gui_settings_clear(&s);
    CHECK(saved == 65);
    gtk_window_destroy(GTK_WINDOW(win));
    win = NULL;
    again = apollon_window_new(NULL, ini);
    CHECK(apollon_player_bar_get_volume_before_mute(apollon_window_get_player_bar(again)) == 65);

out:
    if (win != NULL)
        gtk_window_destroy(GTK_WINDOW(win));
    if (again != NULL)
        gtk_window_destroy(GTK_WINDOW(again));
}

/* ---- poświata ------------------------------------------------------------------ */

static void test_glow(void)
{
    GtkSettings *settings = gtk_settings_get_default();
    gboolean animations = TRUE;
    g_object_get(settings, "gtk-enable-animations", &animations, NULL);
    g_object_set(settings, "gtk-enable-animations", TRUE, NULL);

    ApollonWindow *win = apollon_window_new(NULL, NULL);
    gtk_window_present(GTK_WINDOW(win));
    ApollonGlow *glow =
        APOLLON_GLOW(gtk_widget_get_template_child(GTK_WIDGET(win), APOLLON_TYPE_WINDOW, "glow"));
    CHECK(spin_until(is_mapped, glow, 10000));

    /* Pierwszy utwór: poświata się pojawia (CSS), bez przenikania warstw. */
    apollon_window_set_playing(win, TRUE);
    apollon_window_set_cover_theme(win, FALSE, NULL);
    CHECK(apollon_glow_get_active(glow));
    CHECK(apollon_glow_get_animation(glow) == NULL);
    CHECK(apollon_glow_get_layer_opacity(glow, TRUE) == 1.0);
    CHECK(!apollon_glow_get_layer_previous(glow, TRUE));
    CHECK(apollon_glow_get_layer_previous(glow, FALSE));

    /* Te same kolory (utwór z tej samej płyty): bez przenikania. */
    apollon_window_set_cover_theme(win, FALSE, NULL);
    CHECK(apollon_glow_get_animation(glow) == NULL);

    /* Nowe kolory: przenikanie trwa — stan i wartość, bez czekania na zegar. */
    apollon_window_set_cover_theme(win, TRUE, NULL);
    AdwAnimation *fade = apollon_glow_get_animation(glow);
    CHECK(fade != NULL);
    CHECK(adw_animation_get_state(fade) == ADW_ANIMATION_PLAYING);
    CHECK(adw_animation_get_value(fade) < 1.0);
    CHECK(apollon_glow_get_layer_opacity(glow, TRUE) < 1.0);
    CHECK(apollon_glow_get_layer_opacity(glow, FALSE) > 0.0);
    /* Gasnąca warstwa zatrzymuje stare kolory (--glow-prev-*), bieżąca bierze nowe. */
    CHECK(apollon_glow_get_layer_previous(glow, FALSE));
    CHECK(!apollon_glow_get_layer_previous(glow, TRUE));
    CHECK(adw_timed_animation_get_duration(ADW_TIMED_ANIMATION(fade)) == 600);
    adw_animation_skip(fade);
    CHECK(adw_animation_get_state(fade) == ADW_ANIMATION_FINISHED);
    CHECK(adw_animation_get_value(fade) == 1.0);
    CHECK(apollon_glow_get_layer_opacity(glow, TRUE) == 1.0);
    CHECK(apollon_glow_get_layer_opacity(glow, FALSE) == 0.0);

    /* Pauza, odświeżenie: bez nowego przenikania. */
    apollon_window_set_playing(win, TRUE);
    CHECK(adw_animation_get_state(fade) == ADW_ANIMATION_FINISHED);

    /* Animacje wyłączone: zmiana od razu. */
    g_object_set(settings, "gtk-enable-animations", FALSE, NULL);
    apollon_window_set_cover_theme(win, TRUE, NULL);
    CHECK(adw_animation_get_state(fade) == ADW_ANIMATION_FINISHED);
    CHECK(apollon_glow_get_layer_opacity(glow, TRUE) == 1.0);
    CHECK(apollon_glow_get_layer_opacity(glow, FALSE) == 0.0);
    CHECK(!apollon_glow_get_layer_previous(glow, TRUE));
    g_object_set(settings, "gtk-enable-animations", TRUE, NULL);

    /* Koniec grania: poświata znika; nowe kolory bez poświaty nie animują. */
    apollon_window_set_playing(win, FALSE);
    CHECK(!apollon_glow_get_active(glow));
    apollon_window_set_cover_theme(win, TRUE, NULL);
    CHECK(adw_animation_get_state(fade) == ADW_ANIMATION_FINISHED);

out:
    g_object_set(settings, "gtk-enable-animations", animations, NULL);
    gtk_window_destroy(GTK_WINDOW(win));
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);
    if (!gtk_init_check()) {
        printf("test_player_bar: pominięty (brak ekranu)\n");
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

    char *base = g_dir_make_tmp("apollon-pasek-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    char *db_path = g_build_filename(base, "baza", "library.db", NULL);
    char *covers_dir = g_build_filename(base, "baza", "covers", NULL);
    char *ini = g_build_filename(base, "konfiguracja", "gui.ini", NULL);
    ApollonLibrary *lib = NULL;
    cover_cache *covers = cover_cache_new(covers_dir, COVER_CACHE_BUDGET_AUTO);
    ApollonNowPlaying *np = apollon_now_playing_new();

    CHECK(build_db(db_path) == DB_OK);
    lib = apollon_library_new(db_path);
    apollon_library_refresh(lib);
    CHECK(spin_until(library_idle, lib, 10000));

    test_bar(lib, covers);
    test_button_labels();
    test_window(lib, covers, np, ini);
    test_glow();

out:
    spin_for(50);
    g_clear_object(&np);
    g_clear_object(&lib);
    cover_cache_free(covers);
    remove_tree(base);
    g_free(db_path);
    g_free(covers_dir);
    g_free(ini);
    g_free(base);
    if (!failed)
        printf("test_player_bar: OK\n");
    return failed;
}
