#include "track_lines.h"

#include "context_menu.h"
#include "heart_button.h"
#include "library_model.h"
#include "list_drag.h"
#include "track_row.h"
#include "track_thumb.h"
#include "ui_text.h"

/* Menu wiersza: zaznaczenie, gdy wiersz jest zaznaczony, inaczej tylko on. */
static track_target *row_target(GtkWidget *row, gpointer user)
{
    GtkSelectionModel *sel = user;
    GtkBitset *set = list_select_for(sel, list_item_position(row), TRUE);
    track_target *t = apollon_track_target_for(G_LIST_MODEL(sel), set, TRACK_PLACE_TRACKS);
    gtk_bitset_unref(set);
    return t;
}

static ApollonTrackDrag *row_drag(GtkBitset *moved, gpointer user)
{
    return apollon_track_drag_for(G_LIST_MODEL(user), moved);
}

static void on_thumb_play(ApollonTrackThumb *th, gpointer user)
{
    const track_lines_env *env = user;
    const char *uri = apollon_track_thumb_get_uri(th);
    if (uri != NULL)
        env->play(env->user, uri);
}

static GtkWidget *row_text(const char *css_class)
{
    GtkWidget *w = gtk_inscription_new(NULL);
    gtk_inscription_set_text_overflow(GTK_INSCRIPTION(w), GTK_INSCRIPTION_OVERFLOW_ELLIPSIZE_END);
    gtk_widget_add_css_class(w, css_class);
    return w;
}

#define FACTORY_SEL "apollon-track-lines-sel"

static void row_setup(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    GtkListItem *li = GTK_LIST_ITEM(object);
    GtkSelectionModel *sel = g_object_get_data(G_OBJECT(f), FACTORY_SEL);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(row, "search-track-row");
    GtkWidget *th = apollon_track_thumb_new();
    g_signal_connect(th, "play", G_CALLBACK(on_thumb_play), user);
    gtk_box_append(GTK_BOX(row), th);
    GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(texts, TRUE);
    gtk_widget_set_valign(texts, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(texts), row_text("item-title"));
    gtk_box_append(GTK_BOX(texts), row_text("secondary"));
    gtk_box_append(GTK_BOX(row), texts);
    GtkWidget *time = gtk_label_new(NULL);
    gtk_widget_set_valign(time, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(time, "caption");
    gtk_widget_add_css_class(time, "search-track-time");
    gtk_box_append(GTK_BOX(row), time);
    gtk_box_append(GTK_BOX(row), apollon_heart_row_new());
    gtk_box_append(GTK_BOX(row), context_menu_more_button(row));
    list_item_attach(row, li);
    context_menu_attach(row, row_target, sel);
    list_drag_attach(row, sel, GDK_ACTION_COPY, row_drag, sel);
    gtk_list_item_set_child(li, row);
}

static void row_bind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    const track_lines_env *env = user;
    GtkListItem *li = GTK_LIST_ITEM(object);
    ApollonTrackItem *t = gtk_list_item_get_item(li);
    GtkWidget *row = gtk_list_item_get_child(li);
    GtkWidget *th = gtk_widget_get_first_child(row);
    GtkWidget *texts = gtk_widget_get_next_sibling(th);
    GtkWidget *time = gtk_widget_get_next_sibling(texts);
    const char *uri = apollon_track_item_get_uri(t);
    const char *title = apollon_track_item_get_title(t);
    char *fallback = title == NULL || title[0] == '\0' ? ui_text_title_from_uri(uri) : NULL;
    apollon_track_thumb_bind(APOLLON_TRACK_THUMB(th), uri, fallback != NULL ? fallback : title,
                             apollon_track_item_get_cover(t), TRUE, env->covers, env->np);
    gtk_inscription_set_text(GTK_INSCRIPTION(gtk_widget_get_first_child(texts)),
                             fallback != NULL ? fallback : title);
    const char *artist = apollon_track_item_get_artist(t);
    GtkWidget *second = gtk_widget_get_last_child(texts);
    gtk_inscription_set_text(GTK_INSCRIPTION(second), artist != NULL ? artist : "");
    gtk_widget_set_visible(second, artist != NULL && artist[0] != '\0');
    char *d = ui_text_duration(apollon_track_item_get_duration_ms(t));
    gtk_label_set_text(GTK_LABEL(time), d);
    g_free(d);
    apollon_heart_button_set_uri(APOLLON_HEART_BUTTON(gtk_widget_get_next_sibling(time)), uri);
    gtk_list_item_set_accessible_label(li, fallback != NULL ? fallback : title);
    g_free(fallback);
}

static void row_unbind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    (void)user;
    GtkWidget *row = gtk_list_item_get_child(GTK_LIST_ITEM(object));
    apollon_track_thumb_unbind(APOLLON_TRACK_THUMB(gtk_widget_get_first_child(row)));
    GtkWidget *heart = gtk_widget_get_prev_sibling(gtk_widget_get_last_child(row));
    apollon_heart_button_set_uri(APOLLON_HEART_BUTTON(heart), NULL);
}

GtkListItemFactory *track_lines_factory(GtkSelectionModel *sel, const track_lines_env *env)
{
    GtkListItemFactory *f = gtk_signal_list_item_factory_new();
    g_object_set_data(G_OBJECT(f), FACTORY_SEL, sel);
    g_signal_connect(f, "setup", G_CALLBACK(row_setup), (gpointer)env);
    g_signal_connect(f, "bind", G_CALLBACK(row_bind), (gpointer)env);
    g_signal_connect(f, "unbind", G_CALLBACK(row_unbind), (gpointer)env);
    return f;
}
