#include "playlist_row.h"

#include <string.h>

#include <glib/gi18n.h>

#include "context_menu.h"
#include "heart_button.h"
#include "track_row.h"
#include "track_thumb.h"
#include "ui_text.h"

enum { CELL_NUMBER, CELL_TITLE, CELL_ARTIST, CELL_ALBUM, CELL_ADDED, CELL_TIME, N_CELLS };

struct _ApollonPlaylistRow {
    GtkWidget parent;
    GtkWidget *thumb, *heart;
    GtkInscription *cells[N_CELLS];
    ApollonPlaylistEntry *entry;
    gulong revision_id;
    int64_t number; /* −1 = z pozycji na playliście */
    cover_cache *covers;
    ApollonNowPlaying *np;
};

enum { SIGNAL_PLAY, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonPlaylistRow, apollon_playlist_row, GTK_TYPE_WIDGET)

static void set_cell(ApollonPlaylistRow *row, int cell, const char *text)
{
    gtk_inscription_set_text(row->cells[cell], text != NULL ? text : "");
}

static void update(ApollonPlaylistRow *row)
{
    ApollonPlaylistEntry *e = row->entry;
    const gboolean available = apollon_playlist_entry_get_available(e);
    const gboolean outside = apollon_playlist_entry_get_outside(e);
    const gboolean playable = available || outside;
    char *number = g_strdup_printf("%" G_GINT64_FORMAT,
                                   row->number >= 0 ? row->number
                                                    : apollon_playlist_entry_get_position(e) + 1);
    set_cell(row, CELL_NUMBER, number);
    g_free(number);

    const char *title = apollon_playlist_entry_get_title(e);
    char *from_uri = NULL;
    if (title == NULL)
        title = from_uri = available ? g_strdup(_("Bez tytułu"))
                                     : ui_text_title_from_uri(apollon_playlist_entry_get_uri(e));
    set_cell(row, CELL_TITLE, title);
    set_cell(row, CELL_ARTIST, apollon_playlist_entry_get_artist(e));
    /* Translators: kolumna Album pozycji playlisty, której pliku nie ma w bibliotece. */
    set_cell(row, CELL_ALBUM, outside ? _("Poza biblioteką") : apollon_playlist_entry_get_album(e));
    char *added =
        ui_text_added(apollon_playlist_entry_get_added_at(e), g_get_real_time() / G_USEC_PER_SEC);
    set_cell(row, CELL_ADDED, added);
    g_free(added);
    const int64_t ms = apollon_playlist_entry_get_duration_ms(e);
    char *time = ms > 0 ? ui_text_time(ms) : NULL;
    set_cell(row, CELL_TIME, time);
    g_free(time);

    apollon_track_thumb_bind(APOLLON_TRACK_THUMB(row->thumb), apollon_playlist_entry_get_uri(e),
                             title, apollon_playlist_entry_get_cover(e), playable, row->covers,
                             playable ? row->np : NULL);
    apollon_heart_button_set_uri(APOLLON_HEART_BUTTON(row->heart),
                                 apollon_playlist_entry_get_uri(e));
    g_free(from_uri);
    char *tip = NULL;
    if (outside) {
        const char *uri = apollon_playlist_entry_get_uri(e);
        char *path = g_strdup(uri + strlen("local:"));
        g_strdelimit(path, "/", G_DIR_SEPARATOR);
        /* Translators: dymek pozycji spoza biblioteki; %s to ścieżka pliku. */
        tip = g_strdup_printf(_("Poza biblioteką: %s"), path);
        g_free(path);
    }
    gtk_widget_set_tooltip_text(GTK_WIDGET(row), outside     ? tip
                                                 : available ? NULL
                                                             : _("Brak pliku"));
    g_free(tip);
    apollon_track_row_set_class(GTK_WIDGET(row), "unavailable", !playable);
    apollon_track_row_set_class(GTK_WIDGET(row), "outside", outside);
}

static void on_revision(GObject *entry, GParamSpec *pspec, gpointer user)
{
    (void)entry;
    (void)pspec;
    update(user);
}

void apollon_playlist_row_bind(ApollonPlaylistRow *row, ApollonPlaylistEntry *entry,
                               cover_cache *covers, ApollonNowPlaying *np)
{
    g_return_if_fail(APOLLON_IS_PLAYLIST_ROW(row));
    if (row->entry != NULL)
        apollon_playlist_row_unbind(row);
    row->entry = g_object_ref(entry);
    row->covers = covers;
    row->np = np;
    row->revision_id = g_signal_connect(entry, "notify::revision", G_CALLBACK(on_revision), row);
    update(row);
}

void apollon_playlist_row_set_number(ApollonPlaylistRow *row, int64_t number)
{
    g_return_if_fail(APOLLON_IS_PLAYLIST_ROW(row));
    if (row->number == number)
        return;
    row->number = number;
    if (row->entry != NULL)
        update(row);
}

void apollon_playlist_row_clear_drop(ApollonPlaylistRow *row)
{
    g_return_if_fail(APOLLON_IS_PLAYLIST_ROW(row));
    apollon_track_row_set_class(GTK_WIDGET(row), "drop-before", FALSE);
    apollon_track_row_set_class(GTK_WIDGET(row), "drop-after", FALSE);
}

void apollon_playlist_row_set_drop(ApollonPlaylistRow *row, gboolean before)
{
    g_return_if_fail(APOLLON_IS_PLAYLIST_ROW(row));
    apollon_track_row_set_class(GTK_WIDGET(row), "drop-before", before);
    apollon_track_row_set_class(GTK_WIDGET(row), "drop-after", !before);
}

void apollon_playlist_row_unbind(ApollonPlaylistRow *row)
{
    g_return_if_fail(APOLLON_IS_PLAYLIST_ROW(row));
    if (row->entry != NULL) {
        g_signal_handler_disconnect(row->entry, row->revision_id);
        row->revision_id = 0;
        g_clear_object(&row->entry);
    }
    apollon_track_thumb_unbind(APOLLON_TRACK_THUMB(row->thumb));
    apollon_heart_button_set_uri(APOLLON_HEART_BUTTON(row->heart), NULL);
    apollon_track_row_set_class(GTK_WIDGET(row), "unavailable", FALSE);
    apollon_track_row_set_class(GTK_WIDGET(row), "outside", FALSE);
    apollon_playlist_row_clear_drop(row);
    gtk_widget_set_tooltip_text(GTK_WIDGET(row), NULL);
    row->covers = NULL;
    row->np = NULL;
}

ApollonPlaylistEntry *apollon_playlist_row_get_entry(ApollonPlaylistRow *row)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLIST_ROW(row), NULL);
    return row->entry;
}

static void on_thumb_play(ApollonTrackThumb *th, gpointer user)
{
    (void)th;
    ApollonPlaylistRow *row = user;
    if (row->entry != NULL && apollon_playlist_entry_get_playable(row->entry))
        g_signal_emit(row, signals[SIGNAL_PLAY], 0);
}

/* Unbind w setup/teardown GtkListView nie zawsze przychodzi przed dispose. */
static void row_dispose(GObject *object)
{
    ApollonPlaylistRow *row = APOLLON_PLAYLIST_ROW(object);
    if (row->entry != NULL) {
        g_signal_handler_disconnect(row->entry, row->revision_id);
        g_clear_object(&row->entry);
    }
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(row))) != NULL)
        gtk_widget_unparent(child);
    row->thumb = row->heart = NULL;
    G_OBJECT_CLASS(apollon_playlist_row_parent_class)->dispose(object);
}

static void apollon_playlist_row_class_init(ApollonPlaylistRowClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = row_dispose;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_layout_manager_type(wc, GTK_TYPE_BOX_LAYOUT);
    gtk_widget_class_set_css_name(wc, "playlistrow");
    signals[SIGNAL_PLAY] = g_signal_new("play", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
                                        NULL, NULL, NULL, G_TYPE_NONE, 0);
}

/*
 * Kolumny: GtkInscription, więc szerokość nie zależy od tekstu. Stałe
 * kolumny (numer, dodano, czas) mają min-width w CSS — te same klasy ma
 * nagłówek kolumn w playlist_view.ui, więc kolumny się pokrywają mimo innego
 * rozmiaru fontu; tekstowe dzielą resztę po równo (naturalna szerokość 0).
 * Odstępy i kolory w CSS (.playlist-row > …).
 */
static GtkInscription *add_cell(ApollonPlaylistRow *row, const char *css, const char *column,
                                gboolean expand, float xalign)
{
    GtkWidget *w = gtk_inscription_new(NULL);
    GtkInscription *cell = GTK_INSCRIPTION(w);
    gtk_inscription_set_text_overflow(cell, GTK_INSCRIPTION_OVERFLOW_ELLIPSIZE_END);
    gtk_inscription_set_xalign(cell, xalign);
    gtk_widget_set_hexpand(w, expand);
    gtk_widget_set_valign(w, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(w, css);
    if (column != NULL) {
        gtk_widget_add_css_class(w, column);
        gtk_widget_add_css_class(w, "numeric");
    }
    gtk_widget_set_parent(w, GTK_WIDGET(row));
    return cell;
}

static void apollon_playlist_row_init(ApollonPlaylistRow *row)
{
    row->number = -1;
    gtk_widget_add_css_class(GTK_WIDGET(row), "playlist-row");
    row->cells[CELL_NUMBER] = add_cell(row, "track-cell", "playlist-number", FALSE, 1.0f);
    row->thumb = apollon_track_thumb_new();
    gtk_widget_set_parent(row->thumb, GTK_WIDGET(row));
    g_signal_connect(row->thumb, "play", G_CALLBACK(on_thumb_play), row);
    row->cells[CELL_TITLE] = add_cell(row, "track-title", NULL, TRUE, 0.0f);
    row->cells[CELL_ARTIST] = add_cell(row, "track-cell", NULL, TRUE, 0.0f);
    row->cells[CELL_ALBUM] = add_cell(row, "track-cell", NULL, TRUE, 0.0f);
    row->cells[CELL_ADDED] = add_cell(row, "track-cell", "playlist-added", FALSE, 1.0f);
    row->cells[CELL_TIME] = add_cell(row, "track-cell", "playlist-time", FALSE, 1.0f);
    row->heart = apollon_heart_row_new();
    gtk_widget_set_parent(row->heart, GTK_WIDGET(row));
    /* „…”: menu wiersza (cel daje strona playlisty przez context_menu_attach). */
    gtk_widget_set_parent(context_menu_more_button(GTK_WIDGET(row)), GTK_WIDGET(row));
}

GtkWidget *apollon_playlist_row_new(void)
{
    return g_object_new(APOLLON_TYPE_PLAYLIST_ROW, NULL);
}
