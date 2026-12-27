#include "cover_theme.h"

#include "cover_colors.h"
#include "track_detail.h"

/* Miniatura, z której liczy się paleta i tło (DATABASE.md: 256 i 512). */
#define SOURCE_SIZE 256
/* Pamięć wyników: tyle okładek (paleta + 9 KB tła na wpis). */
#define CACHE_ENTRIES 64

struct _ApollonCoverTheme {
    GObject parent;
    char *db_path;
    cover_cache *covers; /* aplikacji, bez referencji */
    cover_colors_cache *results;
    gboolean dynamic_accent; /* [appearance] dynamic_accent w gui.ini */
    gboolean theme_dynamic;  /* dynamic_accent z nagłówka motywu */

    char *uri;  /* ostatni set_track (NULL = żaden) */
    char *hash; /* okładka bieżącego utworu; NULL = brak */
    gboolean hash_known;
    track_detail_slot detail;
    guint cover_request;
    GCancellable *analysis;
    guint serial; /* numer zlecenia okładki: wynik starszego jest wyrzucany */

    /* Ostatnio zastosowane: paleta (do ponownego dopasowania) i wynik. */
    gboolean has_palette;
    cover_palette palette;
    GBytes *backdrop_raw;
    gboolean has_colors;
    gui_theme_colors colors;
    GdkTexture *backdrop;
};

G_DEFINE_FINAL_TYPE(ApollonCoverTheme, apollon_cover_theme, G_TYPE_OBJECT)

static guint changed_signal;

static GdkRGBA to_gdk(cover_rgb c)
{
    return (GdkRGBA){c.r, c.g, c.b, 1.0f};
}

static cover_rgb from_gdk(const GdkRGBA *c)
{
    return (cover_rgb){c->red, c->green, c->blue};
}

static gboolean same_rgba(const GdkRGBA *a, const GdkRGBA *b)
{
    return gdk_rgba_equal(a, b);
}

static gboolean same_colors(const gui_theme_colors *a, const gui_theme_colors *b)
{
    return same_rgba(&a->accent, &b->accent) && same_rgba(&a->on_accent, &b->on_accent) &&
           same_rgba(&a->glow_2, &b->glow_2);
}

/*
 * Wynik dla bieżącej okładki (palette NULL = brak okładki): dopasowanie do
 * teł motywu, jedno przeładowanie CSS przy innych kolorach, tło, "changed".
 */
static void apply(ApollonCoverTheme *self, const cover_palette *palette, GBytes *backdrop_raw)
{
    self->has_palette = palette != NULL;
    if (palette != NULL)
        self->palette = *palette;
    if (backdrop_raw != NULL)
        g_bytes_ref(backdrop_raw);
    g_clear_pointer(&self->backdrop_raw, g_bytes_unref);
    self->backdrop_raw = backdrop_raw;

    GdkRGBA bgs_gdk[GUI_THEME_BACKGROUNDS];
    const int n = gui_theme_backgrounds(bgs_gdk, GUI_THEME_BACKGROUNDS);
    cover_rgb bgs[GUI_THEME_BACKGROUNDS];
    for (int i = 0; i < n; i++)
        bgs[i] = from_gdk(&bgs_gdk[i]);

    cover_colors fitted;
    const gboolean has = self->dynamic_accent && self->theme_dynamic && palette != NULL && n > 0 &&
                         cover_colors_fit(palette, bgs, n, &fitted);
    gui_theme_colors next = {0};
    if (has) {
        next.accent = to_gdk(fitted.accent);
        next.on_accent = to_gdk(fitted.on_accent);
        next.glow_2 = to_gdk(fitted.glow_2);
    }
    const gboolean colors_changed =
        has != self->has_colors || (has && !same_colors(&next, &self->colors));
    if (colors_changed) {
        /* Poprzednie kolory zostają na warstwie gasnącej poświaty. */
        gui_theme_set_dynamic(has ? &next : NULL, self->has_colors ? &self->colors : NULL);
        self->has_colors = has;
        self->colors = next;
    }

    g_clear_object(&self->backdrop);
    if (backdrop_raw != NULL && n > 0) {
        guint8 *toned = g_malloc(COVER_BACKDROP_BYTES);
        cover_colors_backdrop_tone(g_bytes_get_data(backdrop_raw, NULL), bgs[0], toned);
        GBytes *bytes = g_bytes_new_take(toned, COVER_BACKDROP_BYTES);
        self->backdrop =
            gdk_memory_texture_new(COVER_BACKDROP_SIZE, COVER_BACKDROP_SIZE, GDK_MEMORY_R8G8B8A8,
                                   bytes, COVER_BACKDROP_SIZE * 4);
        g_bytes_unref(bytes);
    }
    g_signal_emit(self, changed_signal, 0, colors_changed);
}

static void apply_entry(ApollonCoverTheme *self, const cover_colors_entry *e)
{
    apply(self, &e->palette, e->backdrop);
}

/* ---- analiza w wątku tła ----------------------------------------------------- */

typedef struct {
    GBytes *pixels;
    int width, height;
    gsize stride;
    char *hash;
    guint serial;
    GCancellable *cancel;
    cover_palette palette;
    GBytes *backdrop;
} analysis_job;

static void analysis_job_free(gpointer data)
{
    analysis_job *j = data;
    g_bytes_unref(j->pixels);
    g_clear_pointer(&j->backdrop, g_bytes_unref);
    g_clear_object(&j->cancel);
    g_free(j->hash);
    g_free(j);
}

static void analysis_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    (void)cancel;
    analysis_job *j = data;
    const guint8 *px = g_bytes_get_data(j->pixels, NULL);
    cover_colors_extract(px, j->width, j->height, (int)j->stride, &j->palette);
    guint8 *out = g_malloc(COVER_BACKDROP_BYTES);
    if (cover_colors_backdrop(px, j->width, j->height, (int)j->stride, out) == 0)
        j->backdrop = g_bytes_new_take(out, COVER_BACKDROP_BYTES);
    else
        g_free(out);
    g_task_return_boolean(task, TRUE);
}

static void analysis_done(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)source;
    analysis_job *j = g_task_get_task_data(G_TASK(res));
    /* Odwołane (nowsze zlecenie albo dispose): self może już nie istnieć. */
    if (g_cancellable_is_cancelled(j->cancel))
        return;
    ApollonCoverTheme *self = user;
    if (j->serial != self->serial)
        return;
    g_clear_object(&self->analysis);
    cover_colors_cache_put(self->results, j->hash, &j->palette, j->backdrop);
    const cover_colors_entry *e = cover_colors_cache_lookup(self->results, j->hash);
    if (e != NULL)
        apply_entry(self, e);
}

static void analyze(ApollonCoverTheme *self, GdkTexture *texture)
{
    /* Pobranie pikseli w wątku GTK (~0,1 ms dla 256²); liczenie w tle. */
    GdkTextureDownloader *d = gdk_texture_downloader_new(texture);
    gdk_texture_downloader_set_format(d, GDK_MEMORY_R8G8B8A8);
    analysis_job *j = g_new0(analysis_job, 1);
    j->pixels = gdk_texture_downloader_download_bytes(d, &j->stride);
    gdk_texture_downloader_free(d);
    j->width = gdk_texture_get_width(texture);
    j->height = gdk_texture_get_height(texture);
    j->hash = g_strdup(self->hash);
    j->serial = self->serial;
    j->cancel = g_cancellable_new();
    self->analysis = g_object_ref(j->cancel);

    GTask *task = g_task_new(NULL, j->cancel, analysis_done, self);
    g_task_set_task_data(task, j, analysis_job_free);
    g_task_run_in_thread(task, analysis_thread);
    g_object_unref(task);
}

/* ---- okładka i opis utworu ----------------------------------------------------- */

static void cancel_cover(ApollonCoverTheme *self)
{
    if (self->cover_request != 0 && self->covers != NULL)
        cover_cache_cancel(self->covers, self->cover_request);
    self->cover_request = 0;
    if (self->analysis != NULL)
        g_cancellable_cancel(self->analysis);
    g_clear_object(&self->analysis);
}

static void on_cover(GdkTexture *texture, gpointer user)
{
    ApollonCoverTheme *self = user;
    self->cover_request = 0;
    if (texture != NULL)
        analyze(self, texture);
    else
        apply(self, NULL, NULL); /* pliku nie ma: domyślne motywu */
}

void apollon_cover_theme_set_cover(ApollonCoverTheme *ct, const char *hash)
{
    g_return_if_fail(APOLLON_IS_COVER_THEME(ct));
    if (ct->hash_known && g_strcmp0(ct->hash, hash) == 0)
        return;
    cancel_cover(ct);
    ct->serial++;
    g_free(ct->hash);
    ct->hash = g_strdup(hash);
    ct->hash_known = TRUE;
    if (hash == NULL || ct->covers == NULL) {
        apply(ct, NULL, NULL);
        return;
    }
    const cover_colors_entry *e = cover_colors_cache_lookup(ct->results, hash);
    if (e != NULL) {
        apply_entry(ct, e);
        return;
    }
    GdkTexture *hit = cover_cache_lookup(ct->covers, hash, SOURCE_SIZE);
    if (hit != NULL) {
        analyze(ct, hit);
        g_object_unref(hit);
        return;
    }
    ct->cover_request = cover_cache_request(ct->covers, hash, SOURCE_SIZE, on_cover, ct);
}

static void on_detail(int rc, const library_query_detail *detail, gpointer user)
{
    ApollonCoverTheme *self = user;
    const char *hash = rc == LIBRARY_QUERY_OK && detail->found ? detail->cover : NULL;
    apollon_cover_theme_set_cover(self, hash);
}

void apollon_cover_theme_set_track(ApollonCoverTheme *ct, const char *uri)
{
    g_return_if_fail(APOLLON_IS_COVER_THEME(ct));
    if (uri == NULL || g_strcmp0(ct->uri, uri) == 0)
        return;
    g_free(ct->uri);
    ct->uri = g_strdup(uri);
    if (ct->db_path == NULL) {
        apollon_cover_theme_set_cover(ct, NULL);
        return;
    }
    track_detail_load(&ct->detail, ct->db_path, uri, on_detail, ct);
}

void apollon_cover_theme_refit(ApollonCoverTheme *ct)
{
    g_return_if_fail(APOLLON_IS_COVER_THEME(ct));
    /* Zapamiętana paleta i surowe tło: bez nowej analizy okładki. */
    GBytes *raw = ct->backdrop_raw != NULL ? g_bytes_ref(ct->backdrop_raw) : NULL;
    const cover_palette palette = ct->palette;
    apply(ct, ct->has_palette ? &palette : NULL, raw);
    if (raw != NULL)
        g_bytes_unref(raw);
}

void apollon_cover_theme_set_dynamic(ApollonCoverTheme *ct, gboolean dynamic_accent)
{
    g_return_if_fail(APOLLON_IS_COVER_THEME(ct));
    dynamic_accent = dynamic_accent != FALSE;
    if (ct->dynamic_accent == dynamic_accent)
        return;
    ct->dynamic_accent = dynamic_accent;
    apollon_cover_theme_refit(ct);
}

void apollon_cover_theme_set_theme_dynamic(ApollonCoverTheme *ct, gboolean dynamic_accent)
{
    g_return_if_fail(APOLLON_IS_COVER_THEME(ct));
    ct->theme_dynamic = dynamic_accent != FALSE;
}

GdkTexture *apollon_cover_theme_get_backdrop(ApollonCoverTheme *ct)
{
    g_return_val_if_fail(APOLLON_IS_COVER_THEME(ct), NULL);
    return ct->backdrop;
}

gboolean apollon_cover_theme_get_colors(ApollonCoverTheme *ct, gui_theme_colors *out)
{
    g_return_val_if_fail(APOLLON_IS_COVER_THEME(ct), FALSE);
    if (ct->has_colors && out != NULL)
        *out = ct->colors;
    return ct->has_colors;
}

gboolean apollon_cover_theme_is_busy(ApollonCoverTheme *ct)
{
    g_return_val_if_fail(APOLLON_IS_COVER_THEME(ct), FALSE);
    return ct->detail.cancel != NULL || ct->cover_request != 0 || ct->analysis != NULL;
}

/* ---- GObject ------------------------------------------------------------------- */

static void apollon_cover_theme_dispose(GObject *object)
{
    ApollonCoverTheme *self = APOLLON_COVER_THEME(object);
    track_detail_cancel(&self->detail);
    cancel_cover(self);
    g_clear_object(&self->backdrop);
    g_clear_pointer(&self->backdrop_raw, g_bytes_unref);
    G_OBJECT_CLASS(apollon_cover_theme_parent_class)->dispose(object);
}

static void apollon_cover_theme_finalize(GObject *object)
{
    ApollonCoverTheme *self = APOLLON_COVER_THEME(object);
    cover_colors_cache_free(self->results);
    g_free(self->db_path);
    g_free(self->uri);
    g_free(self->hash);
    G_OBJECT_CLASS(apollon_cover_theme_parent_class)->finalize(object);
}

static void apollon_cover_theme_class_init(ApollonCoverThemeClass *klass)
{
    GObjectClass *object_class = G_OBJECT_CLASS(klass);
    object_class->dispose = apollon_cover_theme_dispose;
    object_class->finalize = apollon_cover_theme_finalize;
    changed_signal = g_signal_new("changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                  NULL, NULL, G_TYPE_NONE, 1, G_TYPE_BOOLEAN);
}

static void apollon_cover_theme_init(ApollonCoverTheme *self)
{
    self->results = cover_colors_cache_new(CACHE_ENTRIES);
}

ApollonCoverTheme *apollon_cover_theme_new(const char *db_path, cover_cache *covers,
                                           gboolean dynamic_accent)
{
    ApollonCoverTheme *self = g_object_new(APOLLON_TYPE_COVER_THEME, NULL);
    self->db_path = g_strdup(db_path);
    self->covers = covers;
    self->dynamic_accent = dynamic_accent != FALSE;
    self->theme_dynamic = TRUE;
    return self;
}
