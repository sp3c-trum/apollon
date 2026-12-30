#include "open_files.h"

#include <string.h>

#include <glib/gi18n.h>

#include "playlist_io.h"
#include "protocol.h"
#include "search.h"
#include "ui_text.h"

#define REQUEST_PREFIX "open"
/* Znaki ścieżek, których nie trzeba kodować (spacja rozdziela ścieżki). */
#define REQUEST_PLAIN "/\\:!$&'()*+,;=@[]"
#define MAX_DEPTH 32

/* ---- kolejność nazw ----------------------------------------------------------- */

gboolean open_files_is_audio(const char *path)
{
    static const char *const known[] = {".flac", ".mp3", ".opus"};
    const char *dot = path != NULL ? strrchr(path, '.') : NULL;
    for (size_t i = 0; dot != NULL && i < G_N_ELEMENTS(known); i++) {
        if (g_ascii_strcasecmp(dot, known[i]) == 0)
            return TRUE;
    }
    return FALSE;
}

/*
 * Napis do porównania: litery złożone jak w wyszukiwaniu, separator katalogów jako 0x01
 * (przed każdym innym znakiem), rozszerzenie utworu odcięte („a” < „a 2”).
 */
static char *sort_key(const char *path)
{
    char *valid = g_utf8_make_valid(path, -1);
    if (open_files_is_audio(valid))
        *strrchr(valid, '.') = '\0';
    GString *key = g_string_new(NULL);
    const char *p = valid;
    while (*p != '\0') {
        const char *start = p;
        while (*p != '\0' &&
               (g_unichar_isalnum(g_utf8_get_char(p)) || g_unichar_ismark(g_utf8_get_char(p))))
            p = g_utf8_next_char(p);
        if (p > start) {
            char *run = g_strndup(start, (gsize)(p - start));
            char *folded = search_fold(run);
            g_string_append(key, folded);
            g_free(folded);
            g_free(run);
            continue;
        }
        if (G_IS_DIR_SEPARATOR(*p))
            g_string_append_c(key, '\x01');
        else
            g_string_append_len(key, p, g_utf8_next_char(p) - p);
        p = g_utf8_next_char(p);
    }
    g_free(valid);
    return g_string_free(key, FALSE);
}

static int compare_keys(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0') {
        if (g_ascii_isdigit(*a) && g_ascii_isdigit(*b)) {
            while (*a == '0')
                a++;
            while (*b == '0')
                b++;
            const size_t na = strspn(a, "0123456789"), nb = strspn(b, "0123456789");
            if (na != nb)
                return na < nb ? -1 : 1;
            const int c = strncmp(a, b, na);
            if (c != 0)
                return c;
            a += na;
            b += nb;
            continue;
        }
        /* Bajty UTF-8 porządkują się jak punkty kodowe. */
        if (*a != *b)
            return (unsigned char)*a < (unsigned char)*b ? -1 : 1;
        a++;
        b++;
    }
    return (*a != '\0') - (*b != '\0');
}

int open_files_compare(const char *a, const char *b)
{
    char *ka = sort_key(a), *kb = sort_key(b);
    const int c = compare_keys(ka, kb);
    g_free(ka);
    g_free(kb);
    return c != 0 ? c : strcmp(a, b);
}

typedef struct {
    char *key;
    char *uri; /* postać z '/' : ten sam plik z folderu i podany wprost to ten sam napis */
} item;

static void item_free(gpointer p)
{
    item *it = p;
    g_free(it->key);
    g_free(it->uri);
    g_free(it);
}

static int compare_items(gconstpointer a, gconstpointer b)
{
    const item *x = *(const item *const *)a, *y = *(const item *const *)b;
    const int c = compare_keys(x->key, y->key);
    return c != 0 ? c : strcmp(x->uri, y->uri);
}

/* ---- prośba do działającej kopii ---------------------------------------------- */

char *open_files_absolute(const char *arg, const char *cwd)
{
    if (arg == NULL || arg[0] == '\0')
        return NULL;
    if (g_ascii_strncasecmp(arg, "file:", 5) == 0)
        return g_filename_from_uri(arg, NULL, NULL);
    if (strstr(arg, "://") != NULL)
        return NULL;
    return g_canonicalize_filename(arg, cwd);
}

char **open_files_requests(char *const *paths, size_t max)
{
    GPtrArray *out = g_ptr_array_new();
    GString *line = NULL;
    for (char *const *p = paths; *p != NULL; p++) {
        char *esc = g_uri_escape_string(*p, REQUEST_PLAIN, FALSE);
        const size_t need = strlen(esc) + 1;
        if (line != NULL && line->len + need > max) {
            g_ptr_array_add(out, g_string_free(line, FALSE));
            line = NULL;
        }
        if (strlen(REQUEST_PREFIX) + need <= max) {
            if (line == NULL)
                line = g_string_new(REQUEST_PREFIX);
            g_string_append_printf(line, " %s", esc);
        }
        g_free(esc);
    }
    if (line != NULL)
        g_ptr_array_add(out, g_string_free(line, FALSE));
    g_ptr_array_add(out, NULL);
    return (char **)g_ptr_array_free(out, FALSE);
}

char **open_files_parse_request(const char *request)
{
    if (request == NULL || !g_str_has_prefix(request, REQUEST_PREFIX " "))
        return NULL;
    char **parts = g_strsplit(request + strlen(REQUEST_PREFIX " "), " ", -1);
    for (char **p = parts; *p != NULL; p++) {
        char *path = g_uri_unescape_string(*p, NULL);
        if (path == NULL || !g_utf8_validate(path, -1, NULL) || !g_path_is_absolute(path)) {
            g_free(path);
            g_strfreev(parts);
            return NULL;
        }
        g_free(*p);
        *p = path;
    }
    return parts;
}

/* ---- co jest na dysku ----------------------------------------------------------- */

typedef struct {
    GPtrArray *items;
    GPtrArray *playlists;
    GPtrArray *folders;
    /* Pominięte: nazwa pierwszego i liczba. */
    char *missing, *foreign, *empty;
    int n_missing, n_foreign;
} collector;

static void add_audio(collector *c, const char *path)
{
    char *uri = NULL;
    if (c->items->len >= OPEN_FILES_MAX || protocol_uri_from_path(path, &uri) != 0)
        return;
    item *it = g_new(item, 1);
    it->uri = uri;
    it->key = sort_key(path);
    g_ptr_array_add(c->items, it);
}

static void walk(collector *c, const char *dir, int depth)
{
    GFile *file = g_file_new_for_path(dir);
    /* Bez dowiązań: pętla katalogów nie zatrzyma odczytu. */
    GFileEnumerator *en = g_file_enumerate_children(
        file,
        G_FILE_ATTRIBUTE_STANDARD_NAME "," G_FILE_ATTRIBUTE_STANDARD_TYPE
                                       "," G_FILE_ATTRIBUTE_STANDARD_IS_SYMLINK
                                       "," G_FILE_ATTRIBUTE_STANDARD_IS_HIDDEN,
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
    g_object_unref(file);
    if (en == NULL)
        return;
    GFileInfo *info = NULL;
    while (c->items->len < OPEN_FILES_MAX &&
           (info = g_file_enumerator_next_file(en, NULL, NULL)) != NULL) {
        char *path = g_build_filename(dir, g_file_info_get_name(info), NULL);
        const GFileType type = g_file_info_get_file_type(info);
        if (g_file_info_get_is_symlink(info) || g_file_info_get_is_hidden(info)) {
            /* pomijane */
        } else if (type == G_FILE_TYPE_DIRECTORY && depth < MAX_DEPTH) {
            walk(c, path, depth + 1);
        } else if (type == G_FILE_TYPE_REGULAR && open_files_is_audio(path)) {
            add_audio(c, path);
        }
        g_free(path);
        g_object_unref(info);
    }
    g_object_unref(en);
}

static void note(char **first, int *count, const char *path)
{
    if (*first == NULL)
        *first = g_path_get_basename(path);
    if (count != NULL)
        (*count)++;
}

static char *make_message(const collector *c)
{
    char *text = NULL;
    if (c->n_missing == 1) {
        /* Translators: toast; %s to nazwa pliku podanego do otwarcia. */
        text = g_strdup_printf(_("Nie ma pliku „%s”."), c->missing);
    } else if (c->n_missing > 1) {
        char *n = ui_text_number(c->n_missing);
        /* Translators: toast; liczba plików podanych do otwarcia (zawsze co najmniej 2). */
        text = g_strdup_printf(_("Nie znaleziono %s plików."), n);
        g_free(n);
    } else if (c->n_foreign == 1) {
        /* Translators: toast; %s to nazwa pliku. */
        text = g_strdup_printf(_("apollon nie otwiera plików tego typu: „%s”."), c->foreign);
    } else if (c->n_foreign > 1) {
        char *n = ui_text_number(c->n_foreign);
        /* Translators: toast; %s to liczba pominiętych plików. */
        text = g_strdup_printf(_("Pominięte pliki, których apollon nie otwiera: %s."), n);
        g_free(n);
    } else if (c->empty != NULL) {
        /* Translators: toast; %s to nazwa folderu. */
        text = g_strdup_printf(_("W folderze „%s” nie ma muzyki."), c->empty);
    }
    return text;
}

static char **take(GPtrArray *a)
{
    g_ptr_array_add(a, NULL);
    return (char **)g_ptr_array_free(a, FALSE);
}

open_files_result *open_files_resolve(char *const *paths, gboolean expand_folders)
{
    collector c = {.items = g_ptr_array_new_with_free_func(item_free),
                   .playlists = g_ptr_array_new(),
                   .folders = g_ptr_array_new()};
    for (char *const *p = paths; *p != NULL; p++) {
        if (g_file_test(*p, G_FILE_TEST_IS_DIR)) {
            const guint before = c.items->len;
            if (!expand_folders) {
                g_ptr_array_add(c.folders, g_strdup(*p));
                continue;
            }
            walk(&c, *p, 0);
            if (c.items->len == before && before < OPEN_FILES_MAX)
                note(&c.empty, NULL, *p);
        } else if (!g_file_test(*p, G_FILE_TEST_EXISTS)) {
            note(&c.missing, &c.n_missing, *p);
        } else if (open_files_is_audio(*p)) {
            add_audio(&c, *p);
        } else {
            GFile *file = g_file_new_for_path(*p);
            if (playlist_io_is_m3u(file))
                g_ptr_array_add(c.playlists, g_strdup(*p));
            else
                note(&c.foreign, &c.n_foreign, *p);
            g_object_unref(file);
        }
    }

    g_ptr_array_sort(c.items, compare_items);
    GPtrArray *uris = g_ptr_array_new();
    const char *last = NULL;
    for (guint i = 0; i < c.items->len; i++) {
        const item *it = g_ptr_array_index(c.items, i);
        /* Folder i plik z niego zaznaczone razem to ten sam utwór raz. */
        if (g_strcmp0(last, it->uri) == 0)
            continue;
        last = it->uri;
        g_ptr_array_add(uris, g_strdup(it->uri));
    }

    open_files_result *r = g_new0(open_files_result, 1);
    r->message = make_message(&c);
    r->uris = take(uris);
    r->playlists = take(c.playlists);
    r->folders = take(c.folders);
    g_ptr_array_free(c.items, TRUE);
    g_free(c.missing);
    g_free(c.foreign);
    g_free(c.empty);
    return r;
}

void open_files_result_free(open_files_result *r)
{
    if (r == NULL)
        return;
    g_strfreev(r->uris);
    g_strfreev(r->playlists);
    g_strfreev(r->folders);
    g_free(r->message);
    g_free(r);
}

/* ---- w tle ------------------------------------------------------------------------ */

typedef struct {
    char **paths;
    gboolean expand;
} job;

static void job_free(gpointer p)
{
    job *j = p;
    g_strfreev(j->paths);
    g_free(j);
}

static void resolve_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    (void)cancel;
    const job *j = data;
    g_task_return_pointer(task, open_files_resolve(j->paths, j->expand),
                          (GDestroyNotify)open_files_result_free);
}

void open_files_resolve_async(gpointer source, char *const *paths, gboolean expand_folders,
                              GAsyncReadyCallback done, gpointer user)
{
    job *j = g_new(job, 1);
    j->paths = g_strdupv((char **)paths);
    j->expand = expand_folders;
    GTask *task = g_task_new(source, NULL, done, user);
    g_task_set_task_data(task, j, job_free);
    g_task_run_in_thread(task, resolve_thread);
    g_object_unref(task);
}

open_files_result *open_files_resolve_finish(GAsyncResult *res)
{
    return g_task_propagate_pointer(G_TASK(res), NULL);
}
