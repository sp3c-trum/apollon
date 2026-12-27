#include "playlist_picker.h"

#include <glib/gi18n.h>
#include <string.h>

#include "playlist_model.h"
#include "search.h"

struct _ApollonPlaylistPicker {
    AdwDialog parent;
    GtkSearchEntry *entry;
    GtkListView *list;
    GtkCustomFilter *filter;
    GtkFilterListModel *filtered;
    GtkSingleSelection *selection;
    char *query; /* search_fold; "" = wszystko */
};

enum { SIGNAL_CHOSEN, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonPlaylistPicker, apollon_playlist_picker, ADW_TYPE_DIALOG)

static gboolean match(gpointer item, gpointer user)
{
    ApollonPlaylistPicker *p = user;
    if (p->query == NULL || p->query[0] == '\0')
        return TRUE;
    char *name = search_fold(apollon_playlist_info_get_name(item));
    const gboolean ok = name != NULL && strstr(name, p->query) != NULL;
    g_free(name);
    return ok;
}

static void on_search(GtkSearchEntry *entry, gpointer user)
{
    ApollonPlaylistPicker *p = user;
    g_free(p->query);
    p->query = search_fold(gtk_editable_get_text(GTK_EDITABLE(entry)));
    gtk_filter_changed(GTK_FILTER(p->filter), GTK_FILTER_CHANGE_DIFFERENT);
    if (g_list_model_get_n_items(G_LIST_MODEL(p->filtered)) > 0)
        gtk_single_selection_set_selected(p->selection, 0);
}

void apollon_playlist_picker_choose(ApollonPlaylistPicker *p, guint position)
{
    g_return_if_fail(APOLLON_IS_PLAYLIST_PICKER(p));
    ApollonPlaylistInfo *info = g_list_model_get_item(G_LIST_MODEL(p->filtered), position);
    if (info == NULL)
        return;
    const gint64 id = apollon_playlist_info_get_id(info);
    g_object_unref(info);
    g_object_ref(p);
    g_signal_emit(p, signals[SIGNAL_CHOSEN], 0, id);
    adw_dialog_close(ADW_DIALOG(p));
    g_object_unref(p);
}

static void on_activate(GtkListView *list, guint position, gpointer user)
{
    (void)list;
    apollon_playlist_picker_choose(user, position);
}

/* Enter w polu: pierwsza (zaznaczona) pozycja. */
static void on_entry_activate(GtkSearchEntry *entry, gpointer user)
{
    (void)entry;
    ApollonPlaylistPicker *p = user;
    const guint sel = gtk_single_selection_get_selected(p->selection);
    if (sel != GTK_INVALID_LIST_POSITION)
        apollon_playlist_picker_choose(p, sel);
}

static void row_setup(GtkSignalListItemFactory *f, GtkListItem *li, gpointer user)
{
    (void)f;
    (void)user;
    GtkWidget *name = gtk_inscription_new(NULL);
    gtk_inscription_set_text_overflow(GTK_INSCRIPTION(name),
                                      GTK_INSCRIPTION_OVERFLOW_ELLIPSIZE_END);
    gtk_widget_add_css_class(name, "picker-name");
    gtk_list_item_set_child(li, name);
}

static void row_bind(GtkSignalListItemFactory *f, GtkListItem *li, gpointer user)
{
    (void)f;
    (void)user;
    ApollonPlaylistInfo *info = gtk_list_item_get_item(li);
    gtk_inscription_set_text(GTK_INSCRIPTION(gtk_list_item_get_child(li)),
                             apollon_playlist_info_get_name(info));
    gtk_list_item_set_accessible_label(li, apollon_playlist_info_get_name(info));
}

static void picker_dispose(GObject *object)
{
    ApollonPlaylistPicker *p = APOLLON_PLAYLIST_PICKER(object);
    if (p->list != NULL)
        gtk_list_view_set_model(p->list, NULL);
    g_clear_object(&p->selection);
    g_clear_object(&p->filtered);
    p->filter = NULL;
    G_OBJECT_CLASS(apollon_playlist_picker_parent_class)->dispose(object);
}

static void picker_finalize(GObject *object)
{
    g_free(APOLLON_PLAYLIST_PICKER(object)->query);
    G_OBJECT_CLASS(apollon_playlist_picker_parent_class)->finalize(object);
}

static void apollon_playlist_picker_class_init(ApollonPlaylistPickerClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = picker_dispose;
    G_OBJECT_CLASS(klass)->finalize = picker_finalize;
    signals[SIGNAL_CHOSEN] = g_signal_new("chosen", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
                                          NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_INT64);
}

static void apollon_playlist_picker_init(ApollonPlaylistPicker *p)
{
    p->query = g_strdup("");
    adw_dialog_set_title(ADW_DIALOG(p), _("Dodaj do playlisty"));
    gtk_widget_add_css_class(GTK_WIDGET(p), "playlist-picker");

    GtkWidget *toolbar = adw_toolbar_view_new();
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(toolbar), adw_header_bar_new());
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(box, "playlist-picker-body");
    p->entry = GTK_SEARCH_ENTRY(gtk_search_entry_new());
    gtk_search_entry_set_placeholder_text(p->entry, _("Szukaj playlisty"));
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(p->entry));

    p->filter = gtk_custom_filter_new(match, p, NULL);
    p->filtered = gtk_filter_list_model_new(NULL, GTK_FILTER(p->filter));
    p->selection = gtk_single_selection_new(G_LIST_MODEL(g_object_ref(p->filtered)));
    GtkListItemFactory *f = gtk_signal_list_item_factory_new();
    g_signal_connect(f, "setup", G_CALLBACK(row_setup), p);
    g_signal_connect(f, "bind", G_CALLBACK(row_bind), p);
    p->list = GTK_LIST_VIEW(gtk_list_view_new(GTK_SELECTION_MODEL(g_object_ref(p->selection)), f));
    gtk_list_view_set_tab_behavior(p->list, GTK_LIST_TAB_ITEM);
    gtk_list_view_set_single_click_activate(p->list, TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(p->list), "playlist-picker-list");
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), GTK_WIDGET(p->list));
    gtk_box_append(GTK_BOX(box), scroll);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(toolbar), box);
    adw_dialog_set_child(ADW_DIALOG(p), toolbar);
    adw_dialog_set_focus(ADW_DIALOG(p), GTK_WIDGET(p->entry));

    g_signal_connect(p->entry, "search-changed", G_CALLBACK(on_search), p);
    g_signal_connect(p->entry, "activate", G_CALLBACK(on_entry_activate), p);
    g_signal_connect(p->list, "activate", G_CALLBACK(on_activate), p);
}

AdwDialog *apollon_playlist_picker_new(GListModel *playlists)
{
    ApollonPlaylistPicker *p = g_object_new(APOLLON_TYPE_PLAYLIST_PICKER, NULL);
    gtk_filter_list_model_set_model(p->filtered, playlists);
    return ADW_DIALOG(p);
}

GtkEditable *apollon_playlist_picker_get_entry(ApollonPlaylistPicker *p)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLIST_PICKER(p), NULL);
    return GTK_EDITABLE(p->entry);
}

GListModel *apollon_playlist_picker_get_model(ApollonPlaylistPicker *p)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLIST_PICKER(p), NULL);
    return G_LIST_MODEL(p->filtered);
}
