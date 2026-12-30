#include "track_row.h"
#include "theme.h"

#include <glib/gi18n.h>

#include "context_menu.h"
#include "heart_button.h"
#include "track_logic.h"
#include "ui_text.h"

gboolean apollon_track_row_state(GtkWidget *cell, gboolean playing, gboolean paused)
{
    GtkWidget *row = cell;
    while (row != NULL && g_strcmp0(gtk_widget_get_css_name(row), "row") != 0)
        row = gtk_widget_get_parent(row);
    if (row == NULL)
        return FALSE;
    if (playing)
        gtk_widget_add_css_class(row, "playing");
    else
        gtk_widget_remove_css_class(row, "playing");
    /* Grający wiersz w kolorach okładki: dostawca tylko na nim (theme.h). */
    gui_theme_attach(row, playing);
    if (playing && paused)
        gtk_widget_add_css_class(row, "paused");
    else
        gtk_widget_remove_css_class(row, "paused");
    return TRUE;
}

gboolean apollon_track_row_set_class(GtkWidget *cell, const char *css_class, gboolean on)
{
    GtkWidget *row = cell;
    while (row != NULL && g_strcmp0(gtk_widget_get_css_name(row), "row") != 0)
        row = gtk_widget_get_parent(row);
    if (row == NULL)
        return FALSE;
    if (on)
        gtk_widget_add_css_class(row, css_class);
    else
        gtk_widget_remove_css_class(row, css_class);
    return TRUE;
}

track_target *apollon_track_target_for(GListModel *tracks, GtkBitset *set, track_place place)
{
    const guint64 n = set != NULL ? gtk_bitset_get_size(set) : 0;
    if (n == 0)
        return NULL;
    track_target *t = track_target_new(place);
    t->uris = g_new0(char *, n + 1);
    size_t k = 0;
    GtkBitsetIter it;
    guint pos;
    for (gboolean ok = gtk_bitset_iter_init_first(&it, set, &pos); ok;
         ok = gtk_bitset_iter_next(&it, &pos)) {
        ApollonTrackItem *item = g_list_model_get_item(tracks, pos);
        if (item == NULL)
            continue;
        const int64_t album = apollon_track_item_get_album_id(item);
        const int64_t artist = apollon_track_item_get_artist_id(item);
        if (k == 0) {
            t->album_id = album;
            t->artist_id = artist;
        } else {
            if (t->album_id != album)
                t->album_id = 0;
            if (t->artist_id != artist)
                t->artist_id = 0;
        }
        t->uris[k++] = g_strdup(apollon_track_item_get_uri(item));
        g_object_unref(item);
    }
    if (k == 0) {
        track_target_free(t);
        return NULL;
    }
    t->first_uri = g_strdup(t->uris[0]);
    return t;
}

ApollonTrackDrag *apollon_track_drag_for(GListModel *tracks, GtkBitset *set)
{
    track_target *t = apollon_track_target_for(tracks, set, TRACK_PLACE_TRACKS);
    if (t == NULL)
        return NULL;
    ApollonTrackDrag *d = apollon_track_drag_new_tracks(t->uris);
    track_target_free(t);
    return d;
}

/* ===== wiersz listy albumu ================================================= */

struct _ApollonTrackRow {
    GtkWidget parent;
    GtkWidget *number, *play, *heart, *more;
    ApollonEqBars *eq;
    GtkLabel *title, *feat, *time;
    ApollonTrackItem *track;
    ApollonNowPlaying *np;
    gulong uri_id, paused_id, parent_id;
};

enum { SIGNAL_PLAY, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonTrackRow, apollon_track_row, GTK_TYPE_WIDGET)

static void row_update_state(ApollonTrackRow *row)
{
    const gboolean playing =
        row->track != NULL && row->np != NULL &&
        apollon_now_playing_is_uri(row->np, apollon_track_item_get_uri(row->track));
    const gboolean paused = playing && apollon_now_playing_get_paused(row->np);
    apollon_track_row_state(GTK_WIDGET(row), playing, paused);
    apollon_eq_bars_set_state(row->eq, playing, paused);
}

static void on_np_notify(GObject *np, GParamSpec *pspec, gpointer user)
{
    (void)np;
    (void)pspec;
    row_update_state(user);
}

/* Wiersz bywa przypinany do listy dopiero po bind: wtedy stan przy zmianie rodzica. */
static void on_parent_changed(GObject *object, GParamSpec *pspec, gpointer user)
{
    (void)object;
    (void)pspec;
    row_update_state(user);
}

void apollon_track_row_bind(ApollonTrackRow *row, ApollonTrackItem *track, int64_t album_artist_id,
                            ApollonNowPlaying *np)
{
    g_return_if_fail(APOLLON_IS_TRACK_ROW(row));
    apollon_track_row_unbind(row);
    row->track = g_object_ref(track);

    const int no = apollon_track_item_get_track_no(track);
    char *num = no > 0 ? g_strdup_printf("%d", no) : g_strdup("");
    apollon_heart_button_set_uri(APOLLON_HEART_BUTTON(row->heart),
                                 apollon_track_item_get_uri(track));
    gtk_label_set_text(GTK_LABEL(row->number), num);
    g_free(num);
    const char *title = apollon_track_item_get_title(track);
    gtk_label_set_text(row->title, title != NULL ? title : _("Bez tytułu"));
    const char *artist = apollon_track_item_get_artist(track);
    const gboolean feat =
        track_logic_shows_artist(apollon_track_item_get_artist_id(track), album_artist_id, artist);
    gtk_label_set_text(row->feat, feat ? artist : "");
    gtk_widget_set_visible(GTK_WIDGET(row->feat), feat);
    const int64_t ms = apollon_track_item_get_duration_ms(track);
    char *time = ms > 0 ? ui_text_time(ms) : g_strdup("");
    gtk_label_set_text(row->time, time);
    g_free(time);
    char *label = g_strdup_printf(_("Odtwórz %s"), title != NULL ? title : _("Bez tytułu"));
    gtk_accessible_update_property(GTK_ACCESSIBLE(row->play), GTK_ACCESSIBLE_PROPERTY_LABEL, label,
                                   -1);
    g_free(label);

    if (np != NULL) {
        row->np = g_object_ref(np);
        row->uri_id = g_signal_connect(np, "notify::uri", G_CALLBACK(on_np_notify), row);
        row->paused_id = g_signal_connect(np, "notify::paused", G_CALLBACK(on_np_notify), row);
    }
    row_update_state(row);
}

void apollon_track_row_unbind(ApollonTrackRow *row)
{
    g_return_if_fail(APOLLON_IS_TRACK_ROW(row));
    if (row->np != NULL) {
        g_signal_handler_disconnect(row->np, row->uri_id);
        g_signal_handler_disconnect(row->np, row->paused_id);
        row->uri_id = row->paused_id = 0;
        g_clear_object(&row->np);
    }
    g_clear_object(&row->track);
    apollon_heart_button_set_uri(APOLLON_HEART_BUTTON(row->heart), NULL);
    apollon_track_row_state(GTK_WIDGET(row), FALSE, FALSE);
    apollon_eq_bars_set_state(row->eq, FALSE, FALSE);
}

ApollonTrackItem *apollon_track_row_get_track(ApollonTrackRow *row)
{
    g_return_val_if_fail(APOLLON_IS_TRACK_ROW(row), NULL);
    return row->track;
}

GtkWidget *apollon_track_row_get_more(ApollonTrackRow *row)
{
    g_return_val_if_fail(APOLLON_IS_TRACK_ROW(row), NULL);
    return row->more;
}

void apollon_track_row_click_play(ApollonTrackRow *row)
{
    g_return_if_fail(APOLLON_IS_TRACK_ROW(row));
    g_signal_emit_by_name(row->play, "clicked");
}

static void on_play_clicked(GtkButton *button, gpointer user)
{
    (void)button;
    g_signal_emit(user, signals[SIGNAL_PLAY], 0);
}

static void row_dispose(GObject *object)
{
    ApollonTrackRow *row = APOLLON_TRACK_ROW(object);
    if (row->track != NULL || row->np != NULL)
        apollon_track_row_unbind(row);
    if (row->parent_id != 0) {
        g_signal_handler_disconnect(row, row->parent_id);
        row->parent_id = 0;
    }
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(row))) != NULL)
        gtk_widget_unparent(child);
    G_OBJECT_CLASS(apollon_track_row_parent_class)->dispose(object);
}

static void apollon_track_row_class_init(ApollonTrackRowClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = row_dispose;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_layout_manager_type(wc, GTK_TYPE_BOX_LAYOUT);
    gtk_widget_class_set_css_name(wc, "trackrow");
    signals[SIGNAL_PLAY] = g_signal_new("play", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
                                        NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void apollon_track_row_init(ApollonTrackRow *row)
{
    GtkWidget *self = GTK_WIDGET(row);
    gtk_widget_add_css_class(self, "track-row");

    /* Pierwsza kolumna: numer, słupki i play w jednym miejscu; który widać — CSS. */
    GtkWidget *lead = gtk_overlay_new();
    gtk_widget_add_css_class(lead, "track-lead");
    row->number = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(row->number), 0);
    gtk_widget_add_css_class(row->number, "track-number");
    gtk_overlay_set_child(GTK_OVERLAY(lead), row->number);
    row->eq = APOLLON_EQ_BARS(apollon_eq_bars_new());
    gtk_overlay_add_overlay(GTK_OVERLAY(lead), GTK_WIDGET(row->eq));
    row->play = gtk_button_new_from_icon_name("media-playback-start-symbolic");
    gtk_widget_add_css_class(row->play, "track-play");
    gtk_widget_set_halign(row->play, GTK_ALIGN_START);
    gtk_widget_set_valign(row->play, GTK_ALIGN_CENTER);
    gtk_widget_set_focusable(row->play, FALSE); /* klawiatura: Enter na wierszu */
    gtk_widget_set_tooltip_text(row->play, _("Odtwórz"));
    g_signal_connect(row->play, "clicked", G_CALLBACK(on_play_clicked), row);
    gtk_overlay_add_overlay(GTK_OVERLAY(lead), row->play);
    gtk_widget_set_parent(lead, self);

    GtkWidget *titles = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(titles, "track-titles");
    gtk_widget_set_hexpand(titles, TRUE);
    row->title = GTK_LABEL(gtk_label_new(NULL));
    gtk_label_set_xalign(row->title, 0);
    gtk_label_set_ellipsize(row->title, PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(GTK_WIDGET(row->title), "track-title");
    gtk_box_append(GTK_BOX(titles), GTK_WIDGET(row->title));
    row->feat = GTK_LABEL(gtk_label_new(NULL));
    gtk_label_set_xalign(row->feat, 0);
    gtk_label_set_ellipsize(row->feat, PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(GTK_WIDGET(row->feat), "track-feat");
    gtk_box_append(GTK_BOX(titles), GTK_WIDGET(row->feat));
    gtk_widget_set_parent(titles, self);

    row->time = GTK_LABEL(gtk_label_new(NULL));
    gtk_label_set_xalign(row->time, 1);
    gtk_widget_add_css_class(GTK_WIDGET(row->time), "caption");
    gtk_widget_add_css_class(GTK_WIDGET(row->time), "track-time");
    gtk_widget_set_parent(GTK_WIDGET(row->time), self);

    row->heart = apollon_heart_row_new();
    gtk_widget_set_parent(row->heart, self);

    /* „…”: menu utworu (cel daje widok przez context_menu_attach na wierszu). */
    row->more = context_menu_more_button(self);
    gtk_widget_set_parent(row->more, self);

    row->parent_id = g_signal_connect(row, "notify::parent", G_CALLBACK(on_parent_changed), row);
}

GtkWidget *apollon_track_row_new(void)
{
    return g_object_new(APOLLON_TYPE_TRACK_ROW, NULL);
}
