#include "cover_image.h"

struct _ApollonCoverImage {
    GtkWidget parent;
    GdkTexture *texture;
    GtkWidget *placeholder;
};

G_DEFINE_FINAL_TYPE(ApollonCoverImage, apollon_cover_image, GTK_TYPE_WIDGET)

/* Rozmiar nie zależy ani od tekstury, ani od ikony zastępczej. */
static void cover_measure(GtkWidget *widget, GtkOrientation o, int for_size, int *min, int *nat,
                          int *min_base, int *nat_base)
{
    (void)widget;
    (void)o;
    (void)for_size;
    *min = *nat = 0;
    *min_base = *nat_base = -1;
}

/* Zastępnik w swoim naturalnym rozmiarze (z CSS), wyśrodkowany. */
static void cover_allocate(GtkWidget *widget, int width, int height, int baseline)
{
    (void)baseline;
    ApollonCoverImage *self = APOLLON_COVER_IMAGE(widget);
    int w = 0, h = 0;
    gtk_widget_measure(self->placeholder, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &w, NULL, NULL);
    gtk_widget_measure(self->placeholder, GTK_ORIENTATION_VERTICAL, w, NULL, &h, NULL, NULL);
    w = MIN(w, width);
    h = MIN(h, height);
    GskTransform *at = gsk_transform_translate(
        NULL, &GRAPHENE_POINT_INIT((float)(width - w) / 2.0f, (float)(height - h) / 2.0f));
    gtk_widget_allocate(self->placeholder, w, h, -1, at);
}

static void cover_snapshot(GtkWidget *widget, GtkSnapshot *snapshot)
{
    ApollonCoverImage *self = APOLLON_COVER_IMAGE(widget);
    const float w = (float)gtk_widget_get_width(widget);
    const float h = (float)gtk_widget_get_height(widget);
    if (self->texture != NULL && w > 0 && h > 0) {
        const float tw = (float)gdk_texture_get_width(self->texture);
        const float th = (float)gdk_texture_get_height(self->texture);
        /* „cover”: skala do większego z ilorazów, środek tekstury w środku widżetu. */
        const float scale = MAX(w / tw, h / th);
        const float dw = tw * scale, dh = th * scale;
        const graphene_rect_t bounds = GRAPHENE_RECT_INIT(0, 0, w, h);
        const graphene_rect_t dest = GRAPHENE_RECT_INIT((w - dw) / 2, (h - dh) / 2, dw, dh);
        const gboolean crop = dw > w + 0.5f || dh > h + 0.5f;
        if (crop)
            gtk_snapshot_push_clip(snapshot, &bounds);
        gtk_snapshot_append_scaled_texture(snapshot, self->texture, GSK_SCALING_FILTER_TRILINEAR,
                                           &dest);
        if (crop)
            gtk_snapshot_pop(snapshot);
    }
    gtk_widget_snapshot_child(widget, self->placeholder, snapshot);
}

static void cover_dispose(GObject *object)
{
    ApollonCoverImage *self = APOLLON_COVER_IMAGE(object);
    g_clear_object(&self->texture);
    g_clear_pointer(&self->placeholder, gtk_widget_unparent);
    G_OBJECT_CLASS(apollon_cover_image_parent_class)->dispose(object);
}

static void apollon_cover_image_class_init(ApollonCoverImageClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = cover_dispose;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->measure = cover_measure;
    wc->size_allocate = cover_allocate;
    wc->snapshot = cover_snapshot;
    gtk_widget_class_set_css_name(wc, "coverimage");
}

static void apollon_cover_image_init(ApollonCoverImage *self)
{
    gtk_widget_set_hexpand(GTK_WIDGET(self), TRUE);
    gtk_widget_set_vexpand(GTK_WIDGET(self), TRUE);
}

GtkWidget *apollon_cover_image_new(const char *placeholder_icon)
{
    ApollonCoverImage *self = g_object_new(APOLLON_TYPE_COVER_IMAGE, NULL);
    self->placeholder = gtk_image_new_from_icon_name(placeholder_icon);
    gtk_widget_add_css_class(self->placeholder, "cover-placeholder");
    gtk_widget_set_can_target(self->placeholder, FALSE);
    gtk_widget_set_parent(self->placeholder, GTK_WIDGET(self));
    return GTK_WIDGET(self);
}

void apollon_cover_image_set_texture(ApollonCoverImage *self, GdkTexture *texture)
{
    g_return_if_fail(APOLLON_IS_COVER_IMAGE(self));
    if (texture == self->texture)
        return;
    g_set_object(&self->texture, texture);
    /* Krycie, nie widoczność: zmiana widoczności przelicza układ aż do siatki. */
    gtk_widget_set_opacity(self->placeholder, texture == NULL ? 1.0 : 0.0);
    gtk_widget_queue_draw(GTK_WIDGET(self));
}

GdkTexture *apollon_cover_image_get_texture(ApollonCoverImage *self)
{
    g_return_val_if_fail(APOLLON_IS_COVER_IMAGE(self), NULL);
    return self->texture;
}
