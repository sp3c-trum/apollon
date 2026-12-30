#include "tagger_logic.h"

#include <string.h>

#include "identity.h"
#include "search.h"
#include "tags_internal.h"

void tagger_tags_clear(tagger_tags *t)
{
    g_free(t->artist);
    g_free(t->title);
    g_free(t->album);
    g_free(t->album_artist);
    memset(t, 0, sizeof(*t));
}

/* ---- nazwy --------------------------------------------------------------- */

static const char *base_name(const char *path)
{
    const char *name = path;
    for (const char *p = path; *p != '\0'; p++) {
        if (*p == '/' || *p == '\\')
            name = p + 1;
    }
    return name;
}

/* „12 Nazwa” → 12 i reszta; 0, gdy nazwa nie zaczyna się od liczby i odstępu. */
static int leading_number(const char *name, const char **rest)
{
    const char *p = name;
    int value = 0;
    while (g_ascii_isdigit(*p) && p - name < 3)
        value = value * 10 + (*p++ - '0');
    if (p == name || (*p != ' ' && *p != '_'))
        return 0;
    while (*p == ' ' || *p == '_')
        p++;
    *rest = p;
    return *p != '\0' ? value : 0;
}

bool tagger_folder_numbered(const char *const *paths, size_t count)
{
    if (count < 2)
        return false;
    GHashTable *seen = g_hash_table_new(NULL, NULL);
    bool ok = true;
    for (size_t i = 0; i < count && ok; i++) {
        const char *rest = NULL;
        const int n = leading_number(base_name(paths[i]), &rest);
        ok = n > 0 && g_hash_table_add(seen, GINT_TO_POINTER(n));
    }
    g_hash_table_destroy(seen);
    return ok;
}

/* „A - B” (także z półpauzą i pauzą) → A i B; g_free(). */
static bool split_dash(const char *text, char **left, char **right)
{
    static const char *const dashes[] = {" - ", " – ", " — "};
    const char *at = NULL;
    size_t len = 0;
    for (size_t i = 0; i < G_N_ELEMENTS(dashes); i++) {
        const char *hit = strstr(text, dashes[i]);
        if (hit != NULL && (at == NULL || hit < at)) {
            at = hit;
            len = strlen(dashes[i]);
        }
    }
    if (at == NULL)
        return false;
    char *head = g_strndup(text, (gsize)(at - text));
    *left = tags_clean_text(head);
    *right = tags_clean_text(at + len);
    g_free(head);
    if (*left != NULL && *right != NULL)
        return true;
    g_clear_pointer(left, g_free);
    g_clear_pointer(right, g_free);
    return false;
}

static bool is_year(const char *text)
{
    return strlen(text) == 4 && mm_year(text) >= 1900;
}

/* Zdejmuje z końca „(1997)” albo „[1997]”; zwraca rok albo 0. */
static int take_year(char *album)
{
    const size_t n = strlen(album);
    if (n < 8)
        return 0;
    char *tail = album + n - 6;
    if (!((tail[0] == '(' && tail[5] == ')') || (tail[0] == '[' && tail[5] == ']')))
        return 0;
    char digits[5] = {tail[1], tail[2], tail[3], tail[4], '\0'};
    if (!is_year(digits))
        return 0;
    *tail = '\0';
    g_strchomp(album);
    return (int)g_ascii_strtoll(digits, NULL, 10);
}

/* Co mówią katalogi. „Wykonawca - Album”, „1997 - Album” albo Wykonawca/Album. */
static void guess_folders(tags_info *t, int *year)
{
    char *left = NULL, *right = NULL;
    *year = 0;
    if (t->album == NULL)
        return;
    if (split_dash(t->album, &left, &right)) {
        if (is_year(left)) {
            *year = (int)g_ascii_strtoll(left, NULL, 10);
            g_free(left);
        } else {
            g_free(t->artist);
            t->artist = left;
            /* „Wykonawca - 1997 - Album” */
            char *a = NULL, *b = NULL;
            if (split_dash(right, &a, &b) && is_year(a)) {
                *year = (int)g_ascii_strtoll(a, NULL, 10);
                g_free(right);
                right = g_steal_pointer(&b);
            }
            g_free(a);
            g_free(b);
        }
        g_free(t->album);
        t->album = right;
    }
    const int tail = take_year(t->album);
    if (tail > 0)
        *year = tail;
}

static bool same_key(const char *a, const char *b)
{
    char *x = identity_key(a), *y = identity_key(b);
    const bool same = x != NULL && y != NULL && strcmp(x, y) == 0;
    g_free(x);
    g_free(y);
    return same;
}

bool tagger_guess_name(const char *path, const char *root, bool numbered, tagger_tags *out)
{
    memset(out, 0, sizeof(*out));
    tags_info t = {0};
    tags_guess_from_path(&t, path, root);
    int year = 0;
    guess_folders(&t, &year);

    char *name = g_strdup(t.title != NULL ? t.title : "");
    if (strchr(name, ' ') == NULL)
        g_strdelimit(name, "_", ' ');
    const char *text = name, *rest = NULL;
    if (t.track_no == 0 && numbered) {
        const int n = leading_number(name, &rest);
        if (n > 0) {
            t.track_no = n;
            text = rest;
        }
    }
    char *artist = NULL, *title = NULL;
    if (!split_dash(text, &artist, &title)) {
        artist = g_strdup(t.artist);
        title = tags_clean_text(text);
    }
    const bool ok = artist != NULL && title != NULL;
    if (ok) {
        out->artist = artist;
        out->title = title;
        out->track_no = t.track_no;
        out->disc_no = t.disc_no;
        /* Folder innego wykonawcy to raczej zbiór plików niż album. */
        if (t.album != NULL && t.artist != NULL && same_key(artist, t.artist)) {
            out->album = g_strdup(t.album);
            out->album_artist = g_strdup(t.artist);
            out->year = year;
        }
    } else {
        g_free(artist);
        g_free(title);
    }
    g_free(name);
    g_free(t.title);
    g_free(t.artist);
    g_free(t.album);
    return ok;
}

/* Tekst do porównań (search_fold: małe litery bez znaków diakrytycznych) z odstępem po bokach. */
static char *words(const char *text)
{
    char *folded = search_fold(text != NULL ? text : "");
    char *padded = g_strconcat(" ", folded, " ", NULL);
    g_free(folded);
    return padded;
}

/* Czy `part` stoi w `text` jako całe słowa; puste nie stoi nigdzie. */
static bool contains(const char *text, const char *part)
{
    char *w = words(part);
    const bool found = strlen(w) > 2 && strstr(text, w) != NULL;
    g_free(w);
    return found;
}

int tagger_name_verdict(const char *path, const char *root, bool numbered, const char *artist,
                        const char *title, const char *album)
{
    tags_info t = {0};
    tags_guess_from_path(&t, path, root);
    char *file = words(t.title);
    char *dirs_text =
        g_strjoin(" ", t.artist != NULL ? t.artist : "", t.album != NULL ? t.album : "", NULL);
    char *dirs = words(dirs_text);
    char *main_artist = identity_primary_artist(artist);
    const bool artist_in = contains(file, main_artist) || contains(dirs, main_artist);
    const bool title_in = contains(file, title);
    const bool album_in = album != NULL && contains(dirs, album);

    int verdict = 0;
    if (title_in || (artist_in && album_in)) {
        verdict = 1;
    } else {
        tagger_tags guess;
        if (!artist_in && tagger_guess_name(path, root, numbered, &guess)) {
            /* Pełna nazwa mówi o innym wykonawcy; tytułu w niej nie ma (title_in). */
            char *other = words(title);
            if (!contains(other, guess.title))
                verdict = -1;
            g_free(other);
            tagger_tags_clear(&guess);
        }
    }
    g_free(main_artist);
    g_free(dirs);
    g_free(dirs_text);
    g_free(file);
    g_free(t.title);
    g_free(t.artist);
    g_free(t.album);
    return verdict;
}

/* ---- nagranie ------------------------------------------------------------ */

static int64_t distance(int64_t a, int64_t b)
{
    if (a <= 0 || b <= 0)
        return INT64_MAX;
    return a > b ? a - b : b - a;
}

const mm_recording *tagger_pick_recording(const GPtrArray *recordings, int64_t duration_ms,
                                          const char *path, const char *root, bool numbered,
                                          bool *rival)
{
    *rival = false;
    double top = 0;
    for (guint i = 0; recordings != NULL && i < recordings->len; i++) {
        const mm_recording *r = g_ptr_array_index(recordings, i);
        top = MAX(top, r->score);
    }
    if (top < TAGGER_SCORE_MIN)
        return NULL;
    const double limit = MAX(top - TAGGER_SCORE_RIVAL, TAGGER_SCORE_MIN);
    const mm_recording *best = NULL;
    int best_name = 0;
    for (guint i = 0; i < recordings->len; i++) {
        const mm_recording *r = g_ptr_array_index(recordings, i);
        if (r->score < limit)
            continue;
        const int name = tagger_name_verdict(path, root, numbered, r->artist, r->title, NULL);
        bool better = best == NULL;
        if (!better && name != best_name) {
            better = name > best_name;
        } else if (!better) {
            const int64_t a = distance(r->duration_ms, duration_ms);
            const int64_t b = distance(best->duration_ms, duration_ms);
            if (a != b)
                better = a < b;
            else if (r->sources != best->sources)
                better = r->sources > best->sources;
            else
                better = strcmp(r->mbid, best->mbid) < 0;
        }
        if (better) {
            best = r;
            best_name = name;
        }
    }
    for (guint i = 0; i < recordings->len && !*rival; i++) {
        const mm_recording *r = g_ptr_array_index(recordings, i);
        *rival = r->score >= limit &&
                 !(same_key(r->title, best->title) && same_key(r->artist, best->artist));
    }
    return best;
}

/* ---- wydanie ------------------------------------------------------------- */

int tagger_release_compare(const mm_release *a, unsigned hits_a, const mm_release *b,
                           unsigned hits_b)
{
    if (hits_a != hits_b)
        return hits_a > hits_b ? -1 : 1;
    if (a->official != b->official)
        return a->official ? -1 : 1;
    if (a->kind != b->kind)
        return a->kind < b->kind ? -1 : 1;
    if (a->various != b->various)
        return a->various ? 1 : -1;
    const char *da = mm_year(a->date) > 0 ? a->date : "~"; /* za każdą cyfrą: brak na końcu */
    const char *db = mm_year(b->date) > 0 ? b->date : "~";
    const int date = strcmp(da, db);
    if (date != 0)
        return date;
    if (a->region != b->region)
        return a->region < b->region ? -1 : 1;
    return strcmp(a->mbid, b->mbid);
}

void tagger_choose_releases(GPtrArray *const *lists, size_t count, const mm_release **chosen,
                            unsigned *hits)
{
    /* MBID wydania → ile plików folderu na nim jest. */
    GHashTable *files = g_hash_table_new(g_str_hash, g_str_equal);
    for (size_t i = 0; i < count; i++) {
        GHashTable *mine = g_hash_table_new(g_str_hash, g_str_equal);
        for (guint k = 0; lists[i] != NULL && k < lists[i]->len; k++) {
            const mm_release *r = g_ptr_array_index(lists[i], k);
            if (g_hash_table_add(mine, r->mbid))
                g_hash_table_insert(
                    files, r->mbid,
                    GUINT_TO_POINTER(GPOINTER_TO_UINT(g_hash_table_lookup(files, r->mbid)) + 1));
        }
        g_hash_table_destroy(mine);
    }
    GHashTable *used = g_hash_table_new(g_str_hash, g_str_equal);
    for (size_t i = 0; i < count; i++) {
        chosen[i] = NULL;
        unsigned best = 0;
        for (guint k = 0; lists[i] != NULL && k < lists[i]->len; k++) {
            const mm_release *r = g_ptr_array_index(lists[i], k);
            const unsigned n = GPOINTER_TO_UINT(g_hash_table_lookup(files, r->mbid));
            if (chosen[i] == NULL || tagger_release_compare(r, n, chosen[i], best) < 0) {
                chosen[i] = r;
                best = n;
            }
        }
        if (chosen[i] != NULL)
            g_hash_table_insert(
                used, chosen[i]->mbid,
                GUINT_TO_POINTER(GPOINTER_TO_UINT(g_hash_table_lookup(used, chosen[i]->mbid)) + 1));
    }
    for (size_t i = 0; i < count; i++)
        hits[i] =
            chosen[i] != NULL ? GPOINTER_TO_UINT(g_hash_table_lookup(used, chosen[i]->mbid)) : 0;
    g_hash_table_destroy(used);
    g_hash_table_destroy(files);
}

const mm_track *tagger_find_track(const mm_release_detail *d, const mm_recording *rec,
                                  int64_t duration_ms)
{
    const mm_track *best = NULL;
    for (guint i = 0; d != NULL && i < d->tracks->len; i++) {
        const mm_track *t = g_ptr_array_index(d->tracks, i);
        if (g_strcmp0(t->recording_mbid, rec->mbid) != 0)
            continue;
        if (best == NULL ||
            distance(t->duration_ms, duration_ms) < distance(best->duration_ms, duration_ms))
            best = t;
    }
    return best;
}

/* ---- pewność ------------------------------------------------------------- */

int tagger_confidence(const tagger_evidence *e)
{
    const bool length_ok = distance(e->file_ms, e->recording_ms) <= TAGGER_DURATION_MS;
    const bool confirmed = e->name_verdict > 0 || e->same_release >= 2;
    int level = TAGGER_LOW;
    if (e->score < TAGGER_SCORE_MIN)
        return TAGGER_UNRECOGNIZED;
    if (length_ok && e->score >= TAGGER_SCORE_HIGH && !e->rival && confirmed)
        level = TAGGER_HIGH;
    else if (length_ok && e->score >= TAGGER_SCORE_MEDIUM)
        level = TAGGER_MEDIUM;
    if (e->name_verdict < 0)
        level = MAX(level - 1, TAGGER_LOW);
    return level;
}
