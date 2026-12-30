#include "playlist_cover.h"

#include <math.h>

#include "playlist_logic.h"

enum { MAX_TILES = 4 };

struct _ApollonPlaylistCover {
    GtkWidget parent;
    GtkWidget *placeholder;
    int thumb_size;
    cover_cache *covers;
    gboolean held;
    int tiles;
    gboolean likes;
    char *hash[MAX_TILES];
    GdkTexture *texture[MAX_TILES];
    guint request[MAX_TILES];
};

G_DEFINE_FINAL_TYPE(ApollonPlaylistCover, apollon_playlist_cover, GTK_TYPE_WIDGET)

typedef struct {
    ApollonPlaylistCover *self;
    int tile;
} tile_ref;

static void clear_tiles(ApollonPlaylistCover *self)
{
    for (int i = 0; i < MAX_TILES; i++) {
        if (self->request[i] != 0 && self->covers != NULL)
            cover_cache_cancel(self->covers, self->request[i]);
        self->request[i] = 0;
        g_clear_object(&self->texture[i]);
        g_clear_pointer(&self->hash[i], g_free);
    }
    if (self->held && self->covers != NULL)
        cover_cache_release(self->covers, self->thumb_size);
    self->held = FALSE;
    self->tiles = 0;
}

static void tile_done(GdkTexture *texture, gpointer user)
{
    tile_ref *ref = user;
    ApollonPlaylistCover *self = ref->self;
    const int i = ref->tile;
    self->request[i] = 0;
    g_set_object(&self->texture[i], texture);
    gtk_widget_queue_draw(GTK_WIDGET(self));
}

/* Stałe kotwice callbacków: jedna na kafel, żyją z widżetem. */
static tile_ref *refs_of(ApollonPlaylistCover *self)
{
    tile_ref *refs = g_object_get_data(G_OBJECT(self), "apollon-tile-refs");
    if (refs == NULL) {
        refs = g_new0(tile_ref, MAX_TILES);
        for (int i = 0; i < MAX_TILES; i++) {
            refs[i].self = self;
            refs[i].tile = i;
        }
        g_object_set_data_full(G_OBJECT(self), "apollon-tile-refs", refs, g_free);
    }
    return refs;
}

void apollon_playlist_cover_set(ApollonPlaylistCover *self, cover_cache *covers,
                                const char *const *mosaic)
{
    g_return_if_fail(APOLLON_IS_PLAYLIST_COVER(self));
    int count = 0;
    while (mosaic != NULL && count < MAX_TILES && mosaic[count] != NULL)
        count++;
    const int tiles = playlist_logic_mosaic_tiles(count);
    gboolean same = covers == self->covers && tiles == self->tiles;
    for (int i = 0; same && i < tiles; i++)
        same = g_strcmp0(self->hash[i], mosaic[i]) == 0;
    if (same)
        return;

    clear_tiles(self);
    self->covers = covers;
    self->tiles = tiles;
    tile_ref *refs = refs_of(self);
    if (covers != NULL && tiles > 0) {
        cover_cache_hold(covers, self->thumb_size);
        self->held = TRUE;
    }
    for (int i = 0; i < tiles; i++) {
        self->hash[i] = g_strdup(mosaic[i]);
        if (covers == NULL)
            continue;
        self->texture[i] = cover_cache_lookup(covers, mosaic[i], self->thumb_size);
        if (self->texture[i] == NULL)
            self->request[i] =
                cover_cache_request(covers, mosaic[i], self->thumb_size, tile_done, &refs[i]);
    }
    gtk_widget_set_opacity(self->placeholder, tiles == 0 ? 1.0 : 0.0);
    gtk_widget_queue_draw(GTK_WIDGET(self));
}

void apollon_playlist_cover_set_likes(ApollonPlaylistCover *self, gboolean likes)
{
    g_return_if_fail(APOLLON_IS_PLAYLIST_COVER(self));
    likes = !!likes;
    if (likes == self->likes)
        return;
    self->likes = likes;
    gtk_image_set_from_icon_name(GTK_IMAGE(self->placeholder),
                                 likes ? "apollon-heart-filled-symbolic" : "view-list-symbolic");
    if (likes)
        gtk_widget_add_css_class(GTK_WIDGET(self), "likes");
    else
        gtk_widget_remove_css_class(GTK_WIDGET(self), "likes");
}

void apollon_playlist_cover_set_icon(ApollonPlaylistCover *self, const char *icon_name)
{
    g_return_if_fail(APOLLON_IS_PLAYLIST_COVER(self));
    gtk_image_set_from_icon_name(GTK_IMAGE(self->placeholder), icon_name);
}

gboolean apollon_playlist_cover_get_likes(ApollonPlaylistCover *self)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLIST_COVER(self), FALSE);
    return self->likes;
}

void apollon_playlist_cover_set_info(ApollonPlaylistCover *self, cover_cache *covers,
                                     ApollonPlaylistInfo *info)
{
    g_return_if_fail(APOLLON_IS_PLAYLIST_COVER(self));
    apollon_playlist_cover_set_likes(self, info != NULL && apollon_playlist_info_get_id(info) ==
                                                               PLAYLIST_READ_LIKES_ID);
    apollon_playlist_cover_set(self, covers,
                               info != NULL ? apollon_playlist_info_get_mosaic(info) : NULL);
}

int apollon_playlist_cover_get_tiles(ApollonPlaylistCover *self)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLIST_COVER(self), 0);
    return self->tiles;
}

gboolean apollon_playlist_cover_is_loaded(ApollonPlaylistCover *self)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLIST_COVER(self), FALSE);
    for (int i = 0; i < self->tiles; i++)
        if (self->texture[i] == NULL)
            return FALSE;
    return self->tiles > 0;
}

/* Tekstura „cover” w prostokącie `cell`. */
static void draw_texture(GtkSnapshot *snapshot, GdkTexture *texture, graphene_rect_t cell)
{
    const float tw = (float)gdk_texture_get_width(texture);
    const float th = (float)gdk_texture_get_height(texture);
    const float scale = MAX(cell.size.width / tw, cell.size.height / th);
    const float dw = tw * scale, dh = th * scale;
    const graphene_rect_t dest =
        GRAPHENE_RECT_INIT(cell.origin.x + (cell.size.width - dw) / 2,
                           cell.origin.y + (cell.size.height - dh) / 2, dw, dh);
    gtk_snapshot_push_clip(snapshot, &cell);
    gtk_snapshot_append_scaled_texture(snapshot, texture, GSK_SCALING_FILTER_TRILINEAR, &dest);
    gtk_snapshot_pop(snapshot);
}

static void cover_snapshot(GtkWidget *widget, GtkSnapshot *snapshot)
{
    ApollonPlaylistCover *self = APOLLON_PLAYLIST_COVER(widget);
    const float w = (float)gtk_widget_get_width(widget);
    const float h = (float)gtk_widget_get_height(widget);
    if (w > 0 && h > 0 && self->tiles == 1 && self->texture[0] != NULL)
        draw_texture(snapshot, self->texture[0], GRAPHENE_RECT_INIT(0, 0, w, h));
    if (w > 0 && h > 0 && self->tiles == 4) {
        /* Połówki zaokrąglone do pikseli, żeby między kaflami nie było szwu. */
        const float hw = floorf(w / 2), hh = floorf(h / 2);
        const graphene_rect_t cells[4] = {
            GRAPHENE_RECT_INIT(0, 0, hw, hh),
            GRAPHENE_RECT_INIT(hw, 0, w - hw, hh),
            GRAPHENE_RECT_INIT(0, hh, hw, h - hh),
            GRAPHENE_RECT_INIT(hw, hh, w - hw, h - hh),
        };
        for (int i = 0; i < 4; i++) {
            if (self->texture[i] != NULL)
                draw_texture(snapshot, self->texture[i], cells[i]);
        }
    }
    gtk_widget_snapshot_child(widget, self->placeholder, snapshot);
}

/* Rozmiar wyłącznie z CSS (min-width/min-height): sama zawartość nic nie chce. */
static void cover_measure(GtkWidget *widget, GtkOrientation o, int for_size, int *min, int *nat,
                          int *min_base, int *nat_base)
{
    (void)widget;
    (void)o;
    (void)for_size;
    *min = *nat = 0;
    *min_base = *nat_base = -1;
}

static void cover_allocate(GtkWidget *widget, int width, int height, int baseline)
{
    (void)baseline;
    ApollonPlaylistCover *self = APOLLON_PLAYLIST_COVER(widget);
    int w = 0, h = 0;
    gtk_widget_measure(self->placeholder, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &w, NULL, NULL);
    gtk_widget_measure(self->placeholder, GTK_ORIENTATION_VERTICAL, w, NULL, &h, NULL, NULL);
    w = MIN(w, width);
    h = MIN(h, height);
    GskTransform *at = gsk_transform_translate(
        NULL, &GRAPHENE_POINT_INIT((float)(width - w) / 2.0f, (float)(height - h) / 2.0f));
    gtk_widget_allocate(self->placeholder, w, h, -1, at);
}

static void cover_dispose(GObject *object)
{
    ApollonPlaylistCover *self = APOLLON_PLAYLIST_COVER(object);
    clear_tiles(self);
    self->covers = NULL;
    g_clear_pointer(&self->placeholder, gtk_widget_unparent);
    G_OBJECT_CLASS(apollon_playlist_cover_parent_class)->dispose(object);
}

static void apollon_playlist_cover_class_init(ApollonPlaylistCoverClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = cover_dispose;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->measure = cover_measure;
    wc->size_allocate = cover_allocate;
    wc->snapshot = cover_snapshot;
    gtk_widget_class_set_css_name(wc, "playlistcover");
    gtk_widget_class_set_accessible_role(wc, GTK_ACCESSIBLE_ROLE_PRESENTATION);
}

static void apollon_playlist_cover_init(ApollonPlaylistCover *self)
{
    /* Z szablonu (.ui, nagłówek strony playlisty) nikt nie woła _new(): duża miniatura. */
    self->thumb_size = 512;
    gtk_widget_set_overflow(GTK_WIDGET(self), GTK_OVERFLOW_HIDDEN);
    self->placeholder = gtk_image_new_from_icon_name("view-list-symbolic");
    gtk_widget_add_css_class(self->placeholder, "cover-placeholder");
    gtk_widget_set_can_target(self->placeholder, FALSE);
    gtk_widget_set_parent(self->placeholder, GTK_WIDGET(self));
}

GtkWidget *apollon_playlist_cover_new(int thumb_size)
{
    ApollonPlaylistCover *self = g_object_new(APOLLON_TYPE_PLAYLIST_COVER, NULL);
    self->thumb_size = thumb_size;
    return GTK_WIDGET(self);
}
