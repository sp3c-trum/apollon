#include "theme_preview.h"

struct _ApollonThemePreview {
    GtkWidget parent;
    theme_colors colors, right;
    gboolean split;
};

G_DEFINE_FINAL_TYPE(ApollonThemePreview, apollon_theme_preview, GTK_TYPE_WIDGET)

/* Prostokąt w ułamkach miniatury; radius w ułamku wysokości. */
static void draw_box(GtkSnapshot *s, float w, float h, float x, float y, float bw, float bh,
                     float radius, const cover_rgb *c)
{
    const GdkRGBA color = {c->r, c->g, c->b, 1.0f};
    const graphene_rect_t rect = GRAPHENE_RECT_INIT(x * w, y * h, bw * w, bh * h);
    if (radius <= 0) {
        gtk_snapshot_append_color(s, &color, &rect);
        return;
    }
    GskRoundedRect rounded;
    gsk_rounded_rect_init_from_rect(&rounded, &rect, radius * h);
    gtk_snapshot_push_rounded_clip(s, &rounded);
    gtk_snapshot_append_color(s, &color, &rect);
    gtk_snapshot_pop(s);
}

static void draw_window(GtkSnapshot *s, float w, float h, const theme_colors *c)
{
    draw_box(s, w, h, 0, 0, 1, 1, 0, &c->window_bg);
    /* Panel boczny: wybrany widok i trzy dalsze. */
    draw_box(s, w, h, 0, 0, 0.24f, 0.8f, 0, &c->sidebar_bg);
    draw_box(s, w, h, 0.03f, 0.1f, 0.18f, 0.12f, 0.03f, &c->raised);
    draw_box(s, w, h, 0.055f, 0.14f, 0.1f, 0.04f, 0.02f, &c->text);
    for (int i = 0; i < 3; i++)
        draw_box(s, w, h, 0.055f, 0.29f + 0.11f * (float)i, 0.12f, 0.035f, 0.0175f, &c->text_2);
    /* Nagłówek widoku i karty albumów. */
    draw_box(s, w, h, 0.3f, 0.1f, 0.3f, 0.065f, 0.03f, &c->text);
    draw_box(s, w, h, 0.3f, 0.2f, 0.2f, 0.035f, 0.0175f, &c->text_2);
    for (int i = 0; i < 3; i++) {
        const float x = 0.3f + 0.23f * (float)i;
        draw_box(s, w, h, x, 0.31f, 0.19f, 0.31f, 0.03f, i == 0 ? &c->accent : &c->surface);
        draw_box(s, w, h, x, 0.67f, 0.13f, 0.035f, 0.0175f, &c->text);
    }
    /* Pasek odtwarzania. */
    draw_box(s, w, h, 0, 0.8f, 1, 0.2f, 0, &c->surface_bar);
    draw_box(s, w, h, 0.04f, 0.88f, 0.16f, 0.04f, 0.02f, &c->text_2);
    const float d = 0.13f * h / w; /* koło: ta sama szerokość co wysokość */
    draw_box(s, w, h, 0.5f - d / 2, 0.835f, d, 0.13f, 0.065f, &c->accent);
    draw_box(s, w, h, 0.5f - d / 6, 0.88f, d / 3, 0.04f, 0, &c->on_accent);
}

static void preview_snapshot(GtkWidget *widget, GtkSnapshot *snapshot)
{
    ApollonThemePreview *p = APOLLON_THEME_PREVIEW(widget);
    const float w = (float)gtk_widget_get_width(widget), h = (float)gtk_widget_get_height(widget);
    if (w <= 0 || h <= 0)
        return;
    draw_window(snapshot, w, h, &p->colors);
    if (p->split) {
        gtk_snapshot_push_clip(snapshot, &GRAPHENE_RECT_INIT(w / 2, 0, w / 2, h));
        draw_window(snapshot, w, h, &p->right);
        gtk_snapshot_pop(snapshot);
    }
}

static void apollon_theme_preview_class_init(ApollonThemePreviewClass *klass)
{
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->snapshot = preview_snapshot;
    gtk_widget_class_set_css_name(wc, "themepreview");
    /* Obrazek ozdobny: nazwę i stan motywu mówi przycisk, w którym siedzi. */
    gtk_widget_class_set_accessible_role(wc, GTK_ACCESSIBLE_ROLE_PRESENTATION);
}

static void apollon_theme_preview_init(ApollonThemePreview *p)
{
    gtk_widget_set_overflow(GTK_WIDGET(p), GTK_OVERFLOW_HIDDEN); /* promień z CSS */
}

GtkWidget *apollon_theme_preview_new(const theme_colors *colors, const theme_colors *right)
{
    ApollonThemePreview *p = g_object_new(APOLLON_TYPE_THEME_PREVIEW, NULL);
    p->colors = *colors;
    p->split = right != NULL;
    if (right != NULL)
        p->right = *right;
    return GTK_WIDGET(p);
}

const theme_colors *apollon_theme_preview_get_colors(ApollonThemePreview *p)
{
    g_return_val_if_fail(APOLLON_IS_THEME_PREVIEW(p), NULL);
    return &p->colors;
}
