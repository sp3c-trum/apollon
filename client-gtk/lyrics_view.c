#include "lyrics_view.h"

#include <adwaita.h>
#include <glib/gi18n.h>

#include "empty_state.h"
#include "lyrics_logic.h"
#include "smooth_scroll.h"
#include "ui_text.h"

/* Przewinięcie do bieżącej linii (DESIGN.md §10). */
#define SCROLL_MS 300
/* Ręczne przewinięcie: tyle grania bez ruchu i widok wraca do bieżącej linii. */
#define RESUME_MS 5000
/* Zwykłe wczytanie trwa kilka ms: napis dopiero po tylu, żeby nie mignął. */
#define LOADING_DELAY_MS 300
/* Tyle wierszy na klatkę dochodzi do układu: 270 naraz to jedna klatka ok. 190 ms. */
#define REVEAL_ROWS 20

struct _ApollonLyricsView {
    GtkWidget parent;

    GtkWidget *box, *shift_box, *back_button;
    GtkButton *earlier_button, *later_button;
    GtkLabel *shift_label;
    GtkStack *stack;
    ApollonEmptyState *empty_state;
    GtkWidget *online_box, *search_button, *search_spinner, *source_label, *menu_button;
    GtkLabel *search_note;
    GtkScrolledWindow *scroller;
    GtkListBox *list;

    gboolean connected;
    char *uri;
    lyrics_fetch_state state;
    lyrics_online_state online;
    char *error;
    lyrics_text *text;
    GPtrArray *rows; /* GtkWidget* (własność listy), po jednym na linię */
    GtkWidget *note; /* „tekst jest dłuższy” albo NULL */
    guint revealed;  /* pierwsze wiersze już widoczne; reszta w on_place_tick */
    guint loading_timer;

    lyrics_offsets *offsets;
    int64_t shift_ms;

    lyrics_clock clock;
    int line;
    guint line_timer; /* początek następnej linii */

    /* Przewijanie. */
    AdwAnimation *scroll;
    gboolean own_change;     /* wartość zmieniamy my, nie użytkownik */
    gboolean layout_changed; /* nowy układ: następna klatka ustawia widok bez animacji */
    guint place_tick;
    gboolean suspended;
    guint resume_timer, resume_ms;
};

enum { SIGNAL_SEEK, SIGNAL_MESSAGE, SIGNAL_SEARCH, SIGNAL_SAVE, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonLyricsView, apollon_lyrics_view, GTK_TYPE_WIDGET)

static int64_t now_ms(void)
{
    return g_get_monotonic_time() / 1000;
}

static gboolean is_synced(ApollonLyricsView *v)
{
    return v->text != NULL && v->text->synced;
}

/* ---- przewijanie --------------------------------------------------------------- */

static void set_scroll(ApollonLyricsView *v, double value)
{
    v->own_change = TRUE;
    gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(v->scroller), value);
    v->own_change = FALSE;
}

static void on_scroll_value(double value, gpointer user)
{
    set_scroll(user, value);
}

/* Cel dla bieżącej linii; FALSE, gdy wiersze nie mają jeszcze układu. */
static gboolean scroll_target(ApollonLyricsView *v, double *out)
{
    *out = 0;
    if (v->line < 0)
        return TRUE;
    GtkWidget *row = g_ptr_array_index(v->rows, (guint)v->line);
    GtkWidget *list = GTK_WIDGET(v->list);
    /* Początek układu widżetu leży za jego paddingiem; przewija się całe pudełko listy. */
    graphene_rect_t r, box;
    if (gtk_widget_get_height(row) <= 0 || !gtk_widget_compute_bounds(row, list, &r) ||
        !gtk_widget_compute_bounds(list, list, &box))
        return FALSE;
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(v->scroller);
    *out = lyrics_logic_scroll(r.origin.y - box.origin.y, r.size.height,
                               gtk_adjustment_get_page_size(adj), gtk_adjustment_get_upper(adj));
    return TRUE;
}

static void scroll_to_line(ApollonLyricsView *v)
{
    double target = 0;
    /* Przy zmianie układu ustawi widok on_place_tick. */
    if (v->suspended || v->layout_changed || !gtk_widget_get_mapped(GTK_WIDGET(v)) ||
        !scroll_target(v, &target))
        return;
    AdwTimedAnimation *a = ADW_TIMED_ANIMATION(v->scroll);
    adw_animation_pause(v->scroll);
    adw_timed_animation_set_value_from(
        a, gtk_adjustment_get_value(gtk_scrolled_window_get_vadjustment(v->scroller)));
    adw_timed_animation_set_value_to(a, target);
    /* reset ustawia wartość początkową, czyli obecną; bez animacji play skacze na cel. */
    adw_animation_reset(v->scroll);
    adw_animation_play(v->scroll);
}

/* Następna porcja wierszy; FALSE, gdy wszystkie są już widoczne. */
static gboolean reveal_rows(ApollonLyricsView *v)
{
    if (v->revealed >= v->rows->len)
        return FALSE;
    const guint end = MIN(v->revealed + REVEAL_ROWS, v->rows->len);
    for (; v->revealed < end; v->revealed++)
        gtk_widget_set_visible(g_ptr_array_index(v->rows, v->revealed), TRUE);
    if (v->note != NULL && v->revealed == v->rows->len)
        gtk_widget_set_visible(v->note, TRUE);
    return TRUE;
}

/* Klatka po zmianie układu (nowy tekst, inny rozmiar): widok od razu na miejscu. */
static gboolean on_place_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer user)
{
    (void)clock;
    (void)user;
    ApollonLyricsView *v = APOLLON_LYRICS_VIEW(widget);
    if (!gtk_widget_get_mapped(GTK_WIDGET(v->scroller))) {
        v->place_tick = 0; /* layout_changed zostaje: dokończy pokazanie strony */
        return G_SOURCE_REMOVE;
    }
    if (reveal_rows(v))
        return G_SOURCE_CONTINUE;
    if (is_synced(v) && !v->suspended) {
        double target = 0;
        if (!scroll_target(v, &target))
            return G_SOURCE_CONTINUE;
        set_scroll(v, target);
    }
    gtk_widget_remove_css_class(GTK_WIDGET(v->list), "placing");
    v->layout_changed = FALSE;
    v->place_tick = 0;
    return G_SOURCE_REMOVE;
}

static void place_later(ApollonLyricsView *v)
{
    v->layout_changed = TRUE;
    if (v->scroll != NULL)
        adw_animation_pause(v->scroll);
    if (v->place_tick == 0 && gtk_widget_get_mapped(GTK_WIDGET(v)))
        v->place_tick = gtk_widget_add_tick_callback(GTK_WIDGET(v), on_place_tick, NULL, NULL);
}

static void on_bounds_changed(GtkAdjustment *adj, gpointer user)
{
    (void)adj;
    place_later(user);
}

static void set_suspended(ApollonLyricsView *v, gboolean suspended)
{
    g_clear_handle_id(&v->resume_timer, g_source_remove);
    v->suspended = suspended;
    /* Przycisk z fokusem znika: fokus na listę, a nie w próżnię. */
    if (!suspended && gtk_widget_has_focus(v->back_button) && v->line >= 0)
        gtk_widget_grab_focus(g_ptr_array_index(v->rows, (guint)v->line));
    gtk_widget_set_visible(v->back_button, suspended);
}

static void resume(ApollonLyricsView *v)
{
    set_suspended(v, FALSE);
    scroll_to_line(v);
}

static gboolean on_resume_timer(gpointer user)
{
    ApollonLyricsView *v = user;
    v->resume_timer = 0;
    resume(v);
    return G_SOURCE_REMOVE;
}

/* Na pauzie nie wraca samo: użytkownik może spokojnie czytać dalej. */
static void restart_resume_timer(ApollonLyricsView *v)
{
    g_clear_handle_id(&v->resume_timer, g_source_remove);
    if (v->suspended && v->clock.playing)
        v->resume_timer = g_timeout_add(v->resume_ms, on_resume_timer, v);
}

static void user_scrolled(ApollonLyricsView *v)
{
    if (!is_synced(v))
        return;
    adw_animation_pause(v->scroll);
    if (!v->suspended)
        set_suspended(v, TRUE);
    restart_resume_timer(v);
}

/* Kółko, touchpad, pasek przewijania, fokus z klawiatury — wszystko, co nie jest nasze. */
static void on_value_changed(GtkAdjustment *adj, gpointer user)
{
    (void)adj;
    ApollonLyricsView *v = user;
    if (!v->own_change && !v->layout_changed)
        user_scrolled(v);
}

static void on_move_cursor(GtkListBox *list, GtkMovementStep step, int count, gboolean extend,
                           gboolean modify, gpointer user)
{
    (void)list;
    (void)step;
    (void)count;
    (void)extend;
    (void)modify;
    user_scrolled(user);
}

static void on_back_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    resume(user);
}

/* ---- bieżąca linia --------------------------------------------------------------- */

typedef enum { LINE_FUTURE, LINE_CURRENT, LINE_PAST } line_state;

static void set_line_state(ApollonLyricsView *v, int i, line_state state)
{
    static const char *const classes[] = {NULL, "current", "past"};
    GtkWidget *row = g_ptr_array_index(v->rows, (guint)i);
    for (int k = LINE_CURRENT; k <= LINE_PAST; k++) {
        if ((int)state == k)
            gtk_widget_add_css_class(row, classes[k]);
        else
            gtk_widget_remove_css_class(row, classes[k]);
    }
}

/* Następna linia: dwa wiersze. Skok: tylko te między starą a nową. */
static void set_line(ApollonLyricsView *v, int line)
{
    const int old = v->line;
    if (line == old)
        return;
    for (int i = MAX(old, 0); i < line; i++)
        set_line_state(v, i, LINE_PAST);
    for (int i = line + 1; i <= old; i++)
        set_line_state(v, i, LINE_FUTURE);
    v->line = line;
    if (line < 0) {
        gtk_list_box_unselect_all(v->list);
        return;
    }
    set_line_state(v, line, LINE_CURRENT);
    /* Wybrany wiersz = bieżący: Tab wchodzi na niego, a czytnik ekranu zna jego stan. */
    gtk_list_box_select_row(v->list, GTK_LIST_BOX_ROW(g_ptr_array_index(v->rows, (guint)line)));
    if (v->clock.playing && gtk_widget_get_mapped(GTK_WIDGET(v)) && v->text->lines[line][0] != '\0')
        gtk_accessible_announce(GTK_ACCESSIBLE(v), v->text->lines[line],
                                GTK_ACCESSIBLE_ANNOUNCEMENT_PRIORITY_LOW);
}

static void update_line(ApollonLyricsView *v, gboolean jump);

static gboolean on_line_timer(gpointer user)
{
    ApollonLyricsView *v = user;
    v->line_timer = 0;
    update_line(v, FALSE);
    return G_SOURCE_REMOVE;
}

/* jump: skok użytkownika — bez tłumienia drobnych cofnięć zegara. */
static void update_line(ApollonLyricsView *v, gboolean jump)
{
    g_clear_handle_id(&v->line_timer, g_source_remove);
    if (!is_synced(v) || !gtk_widget_get_mapped(GTK_WIDGET(v)))
        return;
    const int64_t t = lyrics_clock_time(&v->clock, now_ms()) - v->shift_ms;
    const int line =
        lyrics_logic_follow(v->text->times, v->rows->len, jump ? LYRICS_NO_LINE : v->line, t);
    if (line != v->line) {
        set_line(v, line);
        scroll_to_line(v);
    }
    const int64_t wait = lyrics_logic_wait(v->text->times, v->rows->len, line, t);
    /* Dalej niż zegar może dobiec bez position: następne zdarzenie i tak nas obudzi. */
    if (v->clock.playing && wait >= 0 && wait <= LYRICS_MAX_AHEAD_MS)
        v->line_timer = g_timeout_add((guint)wait, on_line_timer, v);
}

/* ---- treść ------------------------------------------------------------------------- */

static GtkWidget *line_row(const char *text, gboolean synced)
{
    GtkWidget *label = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    gtk_widget_add_css_class(label, synced ? "heading" : "body");
    GtkWidget *row = gtk_list_box_row_new();
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), label);
    gtk_widget_add_css_class(row, "lyrics-line");
    if (synced) {
        gtk_widget_set_cursor_from_name(row, "pointer");
    } else {
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
        gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), FALSE);
        gtk_widget_set_focusable(row, FALSE);
        gtk_widget_add_css_class(row, "plain");
    }
    return row;
}

static void clear_lines(ApollonLyricsView *v)
{
    g_clear_handle_id(&v->line_timer, g_source_remove);
    adw_animation_pause(v->scroll);
    g_ptr_array_set_size(v->rows, 0);
    v->line = LYRICS_NO_LINE;
    v->note = NULL;
    v->revealed = 0;
    gtk_list_box_remove_all(v->list);
    g_clear_pointer(&v->text, lyrics_text_unref);
    set_suspended(v, FALSE);
}

static void build_lines(ApollonLyricsView *v, lyrics_text *text)
{
    v->text = lyrics_text_ref(text);
    const size_t n = MIN(text->count, (size_t)LYRICS_VIEW_MAX_LINES);
    for (size_t i = 0; i < n; i++) {
        const gboolean pause = text->synced && text->lines[i][0] == '\0';
        GtkWidget *row = line_row(pause ? "· · ·" : text->lines[i], text->synced);
        if (pause)
            gtk_accessible_update_property(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                           _("Przerwa instrumentalna"), -1);
        gtk_widget_set_visible(row, FALSE);
        g_ptr_array_add(v->rows, row);
        gtk_list_box_append(v->list, row);
    }
    if (n < text->count) {
        char *note = ui_text_lyrics_truncated((int64_t)n);
        v->note = line_row(note, FALSE);
        gtk_widget_set_visible(v->note, FALSE);
        gtk_list_box_append(v->list, v->note);
        g_free(note);
    }
    /* Niewidoczny, dopóki nie stanie na bieżącej linii (kilka klatek). */
    if (text->synced)
        gtk_widget_add_css_class(GTK_WIDGET(v->list), "placing");
    else
        gtk_widget_remove_css_class(GTK_WIDGET(v->list), "placing");
    set_scroll(v, 0);
    place_later(v);
}

static gboolean on_loading_timer(gpointer user)
{
    ApollonLyricsView *v = user;
    v->loading_timer = 0;
    gtk_stack_set_visible_child_name(v->stack, "loading");
    return G_SOURCE_REMOVE;
}

static void show_empty(ApollonLyricsView *v, const char *title, const char *description)
{
    apollon_empty_state_set_title(v->empty_state, title);
    apollon_empty_state_set_description(v->empty_state, description);
    gtk_stack_set_visible_child_name(v->stack, "empty");
}

static void update_shift(ApollonLyricsView *v)
{
    char *text = ui_text_lyrics_shift(v->shift_ms);
    gtk_label_set_text(v->shift_label, text);
    g_free(text);
    gtk_widget_set_visible(GTK_WIDGET(v->shift_label), v->shift_ms != 0);
    gtk_widget_set_sensitive(GTK_WIDGET(v->earlier_button), v->shift_ms > -LYRICS_SHIFT_MAX_MS);
    gtk_widget_set_sensitive(GTK_WIDGET(v->later_button), v->shift_ms < LYRICS_SHIFT_MAX_MS);
}

/* Brak tekstu w plikach: co wiadomo o LRCLIB i przycisk szukania. */
static void show_none(ApollonLyricsView *v)
{
    const char *title = _("Brak tekstu dla tego utworu");
    const char *button = _("Szukaj tekstu w LRCLIB");
    const char *note = _("Do lrclib.net trafią wykonawca, tytuł, album i czas trwania utworu. "
                         "Serwer zobaczy też Twój adres IP.");
    char *hint = ui_text_lyrics_hint(v->uri);
    const char *description = hint;
    switch (v->online) {
    case LYRICS_ONLINE_UNAVAILABLE:
        note = _("Żeby szukać w LRCLIB, plik musi mieć tagi z wykonawcą i tytułem.");
        break;
    case LYRICS_ONLINE_SEARCHING:
        title = _("Szukam w LRCLIB…");
        description = NULL;
        break;
    case LYRICS_ONLINE_NONE:
        title = _("LRCLIB nie ma tego tekstu");
        button = _("Szukaj jeszcze raz");
        break;
    case LYRICS_ONLINE_FAILED:
        title = _("Nie udało się pobrać tekstu z LRCLIB");
        description = _("Sprawdź połączenie z internetem albo spróbuj za chwilę.");
        button = _("Spróbuj ponownie");
        break;
    case LYRICS_ONLINE_IDLE:
    default:
        break;
    }
    const gboolean searching = v->online == LYRICS_ONLINE_SEARCHING;
    gtk_button_set_label(GTK_BUTTON(v->search_button), button);
    gtk_label_set_text(v->search_note, note);
    /* Nieaktywny, nie ukryty: układ nie skacze, gdy szukanie się kończy. */
    gtk_widget_set_sensitive(v->search_button,
                             !searching && v->online != LYRICS_ONLINE_UNAVAILABLE);
    gtk_widget_set_visible(v->search_spinner, searching);
    show_empty(v, title, description);
    gtk_widget_set_visible(v->online_box, TRUE);
    g_free(hint);
}

static void update_page(ApollonLyricsView *v)
{
    g_clear_handle_id(&v->loading_timer, g_source_remove);
    const gboolean downloaded =
        v->connected && v->text != NULL && v->text->source == PROTOCOL_LYRICS_LRCLIB;
    gtk_widget_set_visible(v->source_label, downloaded);
    gtk_widget_set_visible(v->menu_button, downloaded);
    gtk_widget_action_set_enabled(GTK_WIDGET(v), "lyrics.save", downloaded);
    gtk_widget_set_visible(v->online_box, FALSE);
    gtk_widget_set_visible(v->shift_box, v->connected && is_synced(v));
    if (!v->connected) {
        show_empty(v, _("Brak połączenia z apollond"), _("Tekst pojawi się po połączeniu."));
        return;
    }
    switch (v->state) {
    case LYRICS_FETCH_READY:
        gtk_stack_set_visible_child_name(v->stack, "text");
        place_later(v);
        break;
    case LYRICS_FETCH_NONE:
        show_none(v);
        break;
    case LYRICS_FETCH_ERROR:
        show_empty(v, _("Nie da się wczytać tekstu"), v->error);
        break;
    case LYRICS_FETCH_LOADING:
        gtk_stack_set_visible_child_name(v->stack, "blank");
        v->loading_timer = g_timeout_add(LOADING_DELAY_MS, on_loading_timer, v);
        break;
    case LYRICS_FETCH_IDLE:
    default:
        gtk_stack_set_visible_child_name(v->stack, "blank");
        break;
    }
}

/* ---- API ------------------------------------------------------------------------------ */

static void load_shift(ApollonLyricsView *v)
{
    v->shift_ms = v->offsets != NULL ? lyrics_offsets_get(v->offsets, v->uri) : 0;
    update_shift(v);
}

void apollon_lyrics_view_set_offsets(ApollonLyricsView *v, lyrics_offsets *offsets)
{
    g_return_if_fail(APOLLON_IS_LYRICS_VIEW(v));
    v->offsets = offsets;
    load_shift(v);
}

void apollon_lyrics_view_set_connected(ApollonLyricsView *v, gboolean connected)
{
    g_return_if_fail(APOLLON_IS_LYRICS_VIEW(v));
    if (v->connected == !!connected)
        return;
    v->connected = !!connected;
    update_page(v);
}

void apollon_lyrics_view_set_track(ApollonLyricsView *v, const char *uri)
{
    g_return_if_fail(APOLLON_IS_LYRICS_VIEW(v));
    if (g_strcmp0(uri, v->uri) == 0)
        return;
    char *copy = g_strdup(uri);
    g_free(v->uri);
    v->uri = copy;
    lyrics_clock_reset(&v->clock, now_ms());
    clear_lines(v);
    v->state = copy != NULL ? LYRICS_FETCH_LOADING : LYRICS_FETCH_IDLE;
    v->online = LYRICS_ONLINE_IDLE;
    load_shift(v);
    update_page(v);
}

void apollon_lyrics_view_set_content(ApollonLyricsView *v, lyrics_fetch_state state,
                                     lyrics_text *text, const char *error)
{
    g_return_if_fail(APOLLON_IS_LYRICS_VIEW(v));
    if (text != NULL && g_strcmp0(text->uri, v->uri) != 0)
        return;
    if (state == v->state && text == v->text && g_strcmp0(error, v->error) == 0)
        return;
    v->state = state;
    char *copy = g_strdup(error);
    g_free(v->error);
    v->error = copy;
    if (text != v->text) {
        clear_lines(v);
        if (text != NULL)
            build_lines(v, text);
    }
    update_page(v);
    update_line(v, TRUE);
}

void apollon_lyrics_view_set_online(ApollonLyricsView *v, lyrics_online_state online)
{
    g_return_if_fail(APOLLON_IS_LYRICS_VIEW(v));
    if (v->online == online)
        return;
    v->online = online;
    if (v->state == LYRICS_FETCH_NONE)
        update_page(v);
}

void apollon_lyrics_view_set_playing(ApollonLyricsView *v, gboolean playing)
{
    g_return_if_fail(APOLLON_IS_LYRICS_VIEW(v));
    if (v->clock.playing == !!playing)
        return;
    lyrics_clock_set_playing(&v->clock, playing, now_ms());
    restart_resume_timer(v);
    update_line(v, FALSE);
}

void apollon_lyrics_view_set_position(ApollonLyricsView *v, int64_t position_ms, int64_t at_ms)
{
    g_return_if_fail(APOLLON_IS_LYRICS_VIEW(v));
    if (lyrics_clock_position(&v->clock, position_ms, at_ms, now_ms()))
        update_line(v, FALSE);
}

void apollon_lyrics_view_seek(ApollonLyricsView *v, int64_t position_ms)
{
    g_return_if_fail(APOLLON_IS_LYRICS_VIEW(v));
    lyrics_clock_seek(&v->clock, position_ms, now_ms());
    set_suspended(v, FALSE);
    update_line(v, TRUE);
    scroll_to_line(v); /* ta sama linia, ale widok mógł być przewinięty */
}

gboolean apollon_lyrics_view_shift(ApollonLyricsView *v, int steps)
{
    g_return_val_if_fail(APOLLON_IS_LYRICS_VIEW(v), FALSE);
    if (!v->connected || !is_synced(v))
        return FALSE;
    const int64_t shift = lyrics_logic_shift(v->shift_ms, steps);
    if (shift == v->shift_ms)
        return TRUE;
    v->shift_ms = shift;
    update_shift(v);
    update_line(v, TRUE);
    if (v->offsets != NULL && lyrics_offsets_set(v->offsets, v->uri, shift) != 0)
        g_signal_emit(v, signals[SIGNAL_MESSAGE], 0, _("Nie da się zapisać przesunięcia tekstu"));
    return TRUE;
}

int apollon_lyrics_view_get_line(ApollonLyricsView *v)
{
    g_return_val_if_fail(APOLLON_IS_LYRICS_VIEW(v), LYRICS_NO_LINE);
    return v->line;
}

gboolean apollon_lyrics_view_get_suspended(ApollonLyricsView *v)
{
    g_return_val_if_fail(APOLLON_IS_LYRICS_VIEW(v), FALSE);
    return v->suspended;
}

void apollon_lyrics_view_set_resume_ms(ApollonLyricsView *v, guint ms)
{
    g_return_if_fail(APOLLON_IS_LYRICS_VIEW(v));
    v->resume_ms = ms;
}

GtkWidget *apollon_lyrics_view_get_child(ApollonLyricsView *v, const char *name)
{
    g_return_val_if_fail(APOLLON_IS_LYRICS_VIEW(v), NULL);
    GObject *o = gtk_widget_get_template_child(GTK_WIDGET(v), APOLLON_TYPE_LYRICS_VIEW, name);
    return GTK_IS_WIDGET(o) ? GTK_WIDGET(o) : NULL;
}

/* ---- klasa ----------------------------------------------------------------------------- */

/* Klik i Enter: pozycja, od której linia jest bieżąca (z korektą użytkownika). */
static void on_row_activated(GtkListBox *list, GtkListBoxRow *row, gpointer user)
{
    (void)list;
    ApollonLyricsView *v = user;
    const int i = gtk_list_box_row_get_index(row);
    if (!is_synced(v) || i < 0 || (guint)i >= v->rows->len)
        return;
    const int64_t ms = lyrics_logic_seek_target(v->text->times[i], v->shift_ms);
    apollon_lyrics_view_seek(v, ms);
    g_signal_emit(v, signals[SIGNAL_SEEK], 0, (gint64)ms);
}

static void on_earlier_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    apollon_lyrics_view_shift(user, -1);
}

static void on_later_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    apollon_lyrics_view_shift(user, 1);
}

static void on_search_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    g_signal_emit(user, signals[SIGNAL_SEARCH], 0);
}

static void on_save_action(GtkWidget *widget, const char *name, GVariant *parameter)
{
    (void)name;
    (void)parameter;
    g_signal_emit(widget, signals[SIGNAL_SAVE], 0);
}

/* Ukryty panel nie pracuje (zegar chodzi dalej); pokazany staje od razu na bieżącej linii. */
static void apollon_lyrics_view_map(GtkWidget *widget)
{
    GTK_WIDGET_CLASS(apollon_lyrics_view_parent_class)->map(widget);
    ApollonLyricsView *v = APOLLON_LYRICS_VIEW(widget);
    place_later(v);
    update_line(v, TRUE);
}

static void stop_work(ApollonLyricsView *v)
{
    g_clear_handle_id(&v->line_timer, g_source_remove);
    if (v->place_tick != 0)
        gtk_widget_remove_tick_callback(GTK_WIDGET(v), v->place_tick);
    v->place_tick = 0;
    if (v->scroll != NULL)
        adw_animation_pause(v->scroll);
}

static void apollon_lyrics_view_unmap(GtkWidget *widget)
{
    ApollonLyricsView *v = APOLLON_LYRICS_VIEW(widget);
    stop_work(v);
    set_suspended(v, FALSE);
    GTK_WIDGET_CLASS(apollon_lyrics_view_parent_class)->unmap(widget);
}

static void apollon_lyrics_view_dispose(GObject *object)
{
    ApollonLyricsView *v = APOLLON_LYRICS_VIEW(object);
    stop_work(v);
    g_clear_handle_id(&v->loading_timer, g_source_remove);
    g_clear_handle_id(&v->resume_timer, g_source_remove);
    g_clear_object(&v->scroll);
    if (v->scroller != NULL)
        g_signal_handlers_disconnect_by_data(gtk_scrolled_window_get_vadjustment(v->scroller), v);
    gtk_widget_dispose_template(GTK_WIDGET(v), APOLLON_TYPE_LYRICS_VIEW);
    G_OBJECT_CLASS(apollon_lyrics_view_parent_class)->dispose(object);
}

static void apollon_lyrics_view_finalize(GObject *object)
{
    ApollonLyricsView *v = APOLLON_LYRICS_VIEW(object);
    g_ptr_array_unref(v->rows);
    lyrics_text_unref(v->text);
    g_free(v->uri);
    g_free(v->error);
    G_OBJECT_CLASS(apollon_lyrics_view_parent_class)->finalize(object);
}

#define BIND(name) gtk_widget_class_bind_template_child(widget_class, ApollonLyricsView, name)

static void apollon_lyrics_view_class_init(ApollonLyricsViewClass *klass)
{
    GObjectClass *object_class = G_OBJECT_CLASS(klass);
    object_class->dispose = apollon_lyrics_view_dispose;
    object_class->finalize = apollon_lyrics_view_finalize;

    const GType t = G_TYPE_FROM_CLASS(klass);
    signals[SIGNAL_SEEK] = g_signal_new("seek", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                        G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_MESSAGE] = g_signal_new("message", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                           G_TYPE_NONE, 1, G_TYPE_STRING);
    signals[SIGNAL_SEARCH] =
        g_signal_new("search", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    signals[SIGNAL_SAVE] =
        g_signal_new("save", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);

    GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(klass);
    widget_class->map = apollon_lyrics_view_map;
    widget_class->unmap = apollon_lyrics_view_unmap;
    gtk_widget_class_set_layout_manager_type(widget_class, GTK_TYPE_BIN_LAYOUT);
    gtk_widget_class_set_css_name(widget_class, "lyricsview");
    gtk_widget_class_install_action(widget_class, "lyrics.save", NULL, on_save_action);
    gtk_widget_class_set_template_from_resource(widget_class,
                                                "/io/github/sp3c_trum/Apollon/lyrics_view.ui");
    BIND(box);
    BIND(shift_box);
    BIND(earlier_button);
    BIND(shift_label);
    BIND(later_button);
    BIND(stack);
    BIND(empty_state);
    BIND(online_box);
    BIND(search_button);
    BIND(search_spinner);
    BIND(search_note);
    BIND(source_label);
    BIND(menu_button);
    BIND(scroller);
    BIND(list);
    BIND(back_button);
}

static void apollon_lyrics_view_init(ApollonLyricsView *v)
{
    g_type_ensure(ADW_TYPE_SPINNER);
    g_type_ensure(APOLLON_TYPE_EMPTY_STATE);
    v->rows = g_ptr_array_new();
    v->line = LYRICS_NO_LINE;
    v->online = LYRICS_ONLINE_IDLE;
    v->resume_ms = RESUME_MS;
    lyrics_clock_init(&v->clock);
    gtk_widget_init_template(GTK_WIDGET(v));
    smooth_scroll_attach(v->scroller);

    AdwAnimationTarget *target = adw_callback_animation_target_new(on_scroll_value, v, NULL);
    v->scroll = adw_timed_animation_new(GTK_WIDGET(v), 0, 0, SCROLL_MS, target);
    adw_timed_animation_set_easing(ADW_TIMED_ANIMATION(v->scroll), ADW_EASE_OUT_CUBIC);

    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(v->scroller);
    g_signal_connect(adj, "changed", G_CALLBACK(on_bounds_changed), v);
    g_signal_connect(adj, "value-changed", G_CALLBACK(on_value_changed), v);
    g_signal_connect(v->list, "row-activated", G_CALLBACK(on_row_activated), v);
    g_signal_connect(v->list, "move-cursor", G_CALLBACK(on_move_cursor), v);
    g_signal_connect(v->back_button, "clicked", G_CALLBACK(on_back_clicked), v);
    g_signal_connect(v->earlier_button, "clicked", G_CALLBACK(on_earlier_clicked), v);
    g_signal_connect(v->later_button, "clicked", G_CALLBACK(on_later_clicked), v);
    g_signal_connect(v->search_button, "clicked", G_CALLBACK(on_search_clicked), v);
    update_shift(v);
    update_page(v);
}
