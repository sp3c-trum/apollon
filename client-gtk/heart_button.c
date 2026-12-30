#include "heart_button.h"

#include <glib/gi18n.h>

struct _ApollonHeartButton {
    GtkButton parent;
    char *uri;
    ApollonLikes *likes; /* z okna, dopóki serce jest w nim */
    gulong changed_id;
    gboolean liked, enabled;
    gboolean in_row; /* wiersz z recyklingiem: patrz update() */
};

G_DEFINE_FINAL_TYPE(ApollonHeartButton, apollon_heart_button, GTK_TYPE_BUTTON)

static GQuark likes_quark(void)
{
    static GQuark q;
    if (q == 0)
        q = g_quark_from_static_string("apollon-likes");
    return q;
}

ApollonLikes *apollon_heart_find_likes(GtkWidget *widget)
{
    GtkRoot *root = widget != NULL ? gtk_widget_get_root(widget) : NULL;
    return root != NULL ? g_object_get_qdata(G_OBJECT(root), likes_quark()) : NULL;
}

/* Ikona, klasa i etykieta — tylko przy zmianie: serce jest w każdym wierszu tabel. */
static void show_liked(ApollonHeartButton *self, gboolean liked)
{
    self->liked = liked;
    gtk_button_set_icon_name(GTK_BUTTON(self), liked ? "apollon-heart-filled-symbolic"
                                                     : "apollon-heart-outline-symbolic");
    if (liked)
        gtk_widget_add_css_class(GTK_WIDGET(self), "liked");
    else
        gtk_widget_remove_css_class(GTK_WIDGET(self), "liked");
    const char *text = liked ? _("Usuń z Polubionych") : _("Dodaj do Polubionych");
    gtk_widget_set_tooltip_text(GTK_WIDGET(self), text);
    gtk_accessible_update_property(GTK_ACCESSIBLE(self), GTK_ACCESSIBLE_PROPERTY_LABEL, text, -1);
    gtk_accessible_update_state(
        GTK_ACCESSIBLE(self), GTK_ACCESSIBLE_STATE_PRESSED,
        liked ? GTK_ACCESSIBLE_TRISTATE_TRUE : GTK_ACCESSIBLE_TRISTATE_FALSE, -1);
}

/*
 * Odpięty wiersz (uri NULL) zostawia wygląd: za chwilę dostanie następny utwór,
 * a zmiana stanu tam i z powrotem przeliczałaby style przy każdym przewinięciu.
 */
static void update(ApollonHeartButton *self)
{
    if (self->in_row && self->uri == NULL && self->likes != NULL) {
        gtk_widget_set_sensitive(GTK_WIDGET(self), self->enabled);
        return;
    }
    const gboolean liked = self->likes != NULL && apollon_likes_contains(self->likes, self->uri);
    if (liked != self->liked)
        show_liked(self, liked);
    gtk_widget_set_sensitive(GTK_WIDGET(self),
                             self->enabled && self->uri != NULL && self->likes != NULL);
}

static void on_changed(ApollonLikes *likes, gpointer user)
{
    (void)likes;
    update(user);
}

static void take_likes(ApollonHeartButton *self, ApollonLikes *likes)
{
    if (self->likes == likes)
        return;
    if (self->likes != NULL) {
        g_signal_handler_disconnect(self->likes, self->changed_id);
        self->changed_id = 0;
        g_clear_object(&self->likes);
    }
    if (likes != NULL) {
        self->likes = g_object_ref(likes);
        self->changed_id = g_signal_connect(likes, "changed", G_CALLBACK(on_changed), self);
    }
    update(self);
}

static void heart_root(GtkWidget *widget)
{
    GTK_WIDGET_CLASS(apollon_heart_button_parent_class)->root(widget);
    take_likes(APOLLON_HEART_BUTTON(widget), apollon_heart_find_likes(widget));
}

static void heart_unroot(GtkWidget *widget)
{
    take_likes(APOLLON_HEART_BUTTON(widget), NULL);
    GTK_WIDGET_CLASS(apollon_heart_button_parent_class)->unroot(widget);
}

/* Serca zbudowane, zanim okno dostało model (pasek, „Teraz odtwarzane”, mini). */
static void take_all(GtkWidget *widget, ApollonLikes *likes)
{
    if (APOLLON_IS_HEART_BUTTON(widget)) {
        take_likes(APOLLON_HEART_BUTTON(widget), likes);
        return;
    }
    for (GtkWidget *c = gtk_widget_get_first_child(widget); c != NULL;
         c = gtk_widget_get_next_sibling(c))
        take_all(c, likes);
}

void apollon_heart_set_root_likes(GtkWidget *root, ApollonLikes *likes)
{
    g_return_if_fail(GTK_IS_ROOT(root));
    g_object_set_qdata_full(G_OBJECT(root), likes_quark(),
                            likes != NULL ? g_object_ref(likes) : NULL, g_object_unref);
    take_all(root, likes);
}

void apollon_heart_button_toggle(ApollonHeartButton *heart)
{
    g_return_if_fail(APOLLON_IS_HEART_BUTTON(heart));
    if (heart->enabled && heart->likes != NULL && heart->uri != NULL)
        apollon_likes_toggle(heart->likes, heart->uri);
}

static void heart_clicked(GtkButton *button)
{
    apollon_heart_button_toggle(APOLLON_HEART_BUTTON(button));
}

void apollon_heart_button_set_uri(ApollonHeartButton *heart, const char *uri)
{
    g_return_if_fail(APOLLON_IS_HEART_BUTTON(heart));
    if (g_strcmp0(heart->uri, uri) == 0)
        return;
    g_free(heart->uri);
    heart->uri = g_strdup(uri);
    update(heart);
}

const char *apollon_heart_button_get_uri(ApollonHeartButton *heart)
{
    g_return_val_if_fail(APOLLON_IS_HEART_BUTTON(heart), NULL);
    return heart->uri;
}

gboolean apollon_heart_button_get_liked(ApollonHeartButton *heart)
{
    g_return_val_if_fail(APOLLON_IS_HEART_BUTTON(heart), FALSE);
    return heart->liked;
}

void apollon_heart_button_set_enabled(ApollonHeartButton *heart, gboolean enabled)
{
    g_return_if_fail(APOLLON_IS_HEART_BUTTON(heart));
    heart->enabled = !!enabled;
    update(heart);
}

static void heart_dispose(GObject *object)
{
    ApollonHeartButton *self = APOLLON_HEART_BUTTON(object);
    if (self->likes != NULL) {
        g_signal_handler_disconnect(self->likes, self->changed_id);
        g_clear_object(&self->likes);
    }
    G_OBJECT_CLASS(apollon_heart_button_parent_class)->dispose(object);
}

static void heart_finalize(GObject *object)
{
    g_free(APOLLON_HEART_BUTTON(object)->uri);
    G_OBJECT_CLASS(apollon_heart_button_parent_class)->finalize(object);
}

static void apollon_heart_button_class_init(ApollonHeartButtonClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = heart_dispose;
    G_OBJECT_CLASS(klass)->finalize = heart_finalize;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->root = heart_root;
    wc->unroot = heart_unroot;
    gtk_widget_class_set_accessible_role(wc, GTK_ACCESSIBLE_ROLE_TOGGLE_BUTTON);
    GTK_BUTTON_CLASS(klass)->clicked = heart_clicked;
}

static void apollon_heart_button_init(ApollonHeartButton *self)
{
    self->enabled = TRUE;
    gtk_widget_add_css_class(GTK_WIDGET(self), "heart");
    gtk_widget_set_valign(GTK_WIDGET(self), GTK_ALIGN_CENTER);
    show_liked(self, FALSE);
    gtk_widget_set_sensitive(GTK_WIDGET(self), FALSE);
}

GtkWidget *apollon_heart_row_new(void)
{
    GtkWidget *heart = g_object_new(APOLLON_TYPE_HEART_BUTTON, NULL);
    APOLLON_HEART_BUTTON(heart)->in_row = TRUE;
    gtk_widget_add_css_class(heart, "row-heart");
    gtk_widget_add_css_class(heart, "flat");
    gtk_widget_set_focusable(heart, FALSE);
    return heart;
}
