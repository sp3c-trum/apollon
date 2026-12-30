/*
 * „Ostatnio odtwarzane” na liście skoków, bez Windows:
 *  1. jump_logic: ukryte pozycje (napis z gui.ini, powrót po nowym użyciu), odstęp 30 s;
 *  2. jump_model na własnej bazie, z udawanym zapisem: kolejność albumów i playlist,
 *     limit 8, tytuły, brak zmian = brak zapisu, seria próśb = jeden odczyt w odstępie,
 *     pozycja usunięta przez użytkownika i jej powrót po odtworzeniu.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "db_internal.h"
#include "gui_settings.h"
#include "jump_logic.h"
#include "jump_model.h"
#include "platform/startup.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

static int test_logic(void)
{
    int failed = 0;
    char *text = NULL;
    jump_hidden h;
    jump_hidden_parse(NULL, &h);
    CHECK(h.count == 0 && jump_hidden_format(&h) == NULL);
    jump_hidden_parse("album:5@100 śmieci next@3 playlist:5@200 album:0@1 album:7@x album:5@50",
                      &h);
    text = jump_hidden_format(&h);
    CHECK(g_strcmp0(text, "album:5@100 playlist:5@200") == 0);
    CHECK(jump_hidden_has(&h, (home_target){false, 5, 100}));
    CHECK(!jump_hidden_has(&h, (home_target){false, 5, 101})); /* odtworzona po usunięciu */
    CHECK(jump_hidden_has(&h, (home_target){true, 5, 150}));
    CHECK(!jump_hidden_has(&h, (home_target){true, 6, 1}));
    jump_hidden_note(&h, (home_target){true, 5, 300});
    CHECK(h.count == 2 && h.items[0].playlist && h.items[0].at == 300);
    for (int i = 0; i < 2 * JUMP_HIDDEN_MAX; i++)
        jump_hidden_note(&h, (home_target){false, 1000 + i, i});
    CHECK(h.count == JUMP_HIDDEN_MAX && h.items[0].id == 999 + 2 * JUMP_HIDDEN_MAX);

    CHECK(jump_logic_wait(5000, -1) == JUMP_SETTLE_MS);
    CHECK(jump_logic_wait(6000, 5000) == JUMP_INTERVAL_MS - 1000);
    CHECK(jump_logic_wait(500000, 5000) == JUMP_SETTLE_MS);
out:
    g_free(text);
    return failed;
}

/* ---- model ------------------------------------------------------------------- */

static struct {
    GMutex lock;
    int count;
    char *text; /* pozycje „argument|tytuł;” ostatniego zapisu */
    char *category;
    size_t tasks;
    char *remove; /* argument zgłoszony jako usunięty w następnym zapisie */
} written;

static int fake_write(void *user, const platform_jump_list *list, char ***removed)
{
    (void)user;
    g_mutex_lock(&written.lock);
    GString *s = g_string_new(NULL);
    for (size_t i = 0; i < list->recent_count; i++) {
        if (g_strcmp0(list->recent[i].arguments, written.remove) != 0)
            g_string_append_printf(s, "%s|%s;", list->recent[i].arguments, list->recent[i].title);
    }
    g_free(written.text);
    written.text = g_string_free(s, FALSE);
    g_free(written.category);
    written.category = g_strdup(list->category);
    written.tasks = list->task_count;
    *removed = NULL;
    if (written.remove != NULL) {
        *removed = g_new0(char *, 2);
        (*removed)[0] = g_steal_pointer(&written.remove);
    }
    written.count++;
    g_mutex_unlock(&written.lock);
    return PLATFORM_OK;
}

static int writes(void)
{
    g_mutex_lock(&written.lock);
    const int n = written.count;
    g_mutex_unlock(&written.lock);
    return n;
}

static void spin_for(int ms)
{
    const gint64 end = g_get_monotonic_time() + (gint64)ms * 1000;
    while (g_get_monotonic_time() < end) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
}

static bool wait_writes(int n)
{
    for (int i = 0; i < 200 && writes() < n; i++)
        spin_for(20);
    spin_for(50); /* zakończenie zlecenia w pętli */
    return writes() == n;
}

static bool put_album(db *d, int64_t folder, int n, int64_t at, int64_t *album_id)
{
    char *name = g_strdup_printf("Płyta %d", n);
    char *path = g_strdup_printf("C:/M/%d.flac", n);
    char *uri = g_strconcat("local:", path, NULL);
    db_track t;
    memset(&t, 0, sizeof(t));
    t.uri = uri;
    t.path = path;
    t.folder_id = folder;
    t.title = t.album = name;
    t.artist = t.album_artist = "Zespół";
    t.duration_ms = 60000;
    t.codec = "flac";
    t.rg_track_gain = t.rg_track_peak = t.rg_album_gain = t.rg_album_peak = NAN;
    db_track_info info;
    memset(&info, 0, sizeof(info));
    replaygain_track rg;
    bool found = false;
    bool ok = db_track_put(d, &t, NULL) == DB_OK && db_track_by_uri(d, uri, &info) == DB_OK &&
              db_track_replaygain(d, uri, &rg, &found) == DB_OK && found;
    *album_id = ok ? rg.album_id : 0;
    if (ok && at > 0) {
        const db_play p = {.uri = uri,
                           .track_id = info.id,
                           .started_at = at,
                           .listened_ms = 60000,
                           .duration_ms = 60000,
                           .completed = true,
                           .counted = true,
                           .title = name,
                           .artist = "Zespół",
                           .album = name};
        ok = db_play_add(d, &p, NULL) == DB_OK;
    }
    db_track_info_clear(&info);
    g_free(name);
    g_free(path);
    g_free(uri);
    return ok;
}

static int test_model(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "żółw.db", NULL),
         *ini = g_build_filename(base, "gui.ini", NULL);
    char *want = NULL;
    db *d = NULL;
    jump_model *m = NULL;
    int64_t folder = 0, ids[10] = {0}, playlist = 0;
    gui_settings s = {0};
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/M", &folder) == DB_OK);
    for (int i = 0; i < 10; i++)
        CHECK(put_album(d, folder, i, 1000 + i * 10, &ids[i]));
    CHECK(db_playlist_create(d, "Wieczór", NULL, &playlist) == DB_OK);
    s.home_visits = g_strdup_printf("%d:1085 99:2000", (int)playlist); /* 99 nie istnieje */
    CHECK(gui_settings_save(ini, &s) == 0);

    const jump_model_options o = {.db_path = path,
                                  .settings = ini,
                                  .app_id = "test",
                                  .write = fake_write,
                                  .settle_ms = 10,
                                  .interval_ms = 300};
    m = jump_model_new(&o);
    for (int i = 0; i < 5; i++)
        jump_model_poke(m);
    CHECK(wait_writes(1));
    {
        GString *w = g_string_new(NULL);
        g_string_append_printf(w,
                               "--action=album:%d|Płyta 9 · Zespół;--action=playlist:%d|Wieczór;",
                               (int)ids[9], (int)playlist);
        for (int i = 8; i > 2; i--)
            g_string_append_printf(w, "--action=album:%d|Płyta %d · Zespół;", (int)ids[i], i);
        want = g_string_free(w, FALSE);
    }
    if (g_strcmp0(written.text, want) != 0)
        fprintf(stderr, "jest: %s\nma być: %s\n", written.text, want);
    CHECK(g_strcmp0(written.text, want) == 0 && written.tasks == 4);
    CHECK(strcmp(written.category, "Ostatnio odtwarzane") == 0);

    /* Nic się nie zmieniło: odczyt tak, zapis nie. */
    jump_model_poke(m);
    spin_for(500);
    CHECK(writes() == 1);

    /* Nowe odtworzenie: zapis dopiero po odstępie od poprzedniego odczytu. */
    CHECK(put_album(d, folder, 0, 5000, &ids[0]));
    jump_model_poke(m);
    CHECK(wait_writes(2));
    CHECK(g_str_has_prefix(strchr(written.text, '|'), "|Płyta 0 · Zespół;"));
    CHECK(put_album(d, folder, 1, 5001, &ids[1]));
    jump_model_poke(m);
    spin_for(80);
    CHECK(writes() == 2);

    /* Użytkownik usunął „Płytę 0”: nie wraca, także po następnych zapisach… */
    written.remove = g_strdup_printf("--action=album:%d", (int)ids[0]);
    CHECK(wait_writes(4)); /* po usunięciu lista zapisuje się jeszcze raz, już bez niej */
    CHECK(strstr(written.text, "Płyta 0 ·") == NULL && strstr(written.text, "Płyta 1 ·") != NULL);
    gui_settings_clear(&s);
    gui_settings_load(ini, &s);
    g_free(want);
    want = g_strdup_printf("album:%d@5000", (int)ids[0]);
    CHECK(g_strcmp0(s.jump_hidden, want) == 0 && s.home_visits != NULL);
    /* …dopóki nie zagra znowu. */
    CHECK(put_album(d, folder, 0, 6000, &ids[0]));
    jump_model_poke(m);
    CHECK(wait_writes(5));
    CHECK(g_str_has_prefix(strchr(written.text, '|'), "|Płyta 0 · Zespół;"));

    /* Zamknięcie w trakcie zlecenia. */
    CHECK(put_album(d, folder, 2, 7000, &ids[2]));
    jump_model_poke(m);
    spin_for(320);
out:
    jump_model_free(m);
    spin_for(200);
    db_close(d);
    gui_settings_clear(&s);
    g_free(want);
    g_free(path);
    g_free(ini);
    return failed;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);
    char *base = g_dir_make_tmp("apollon-skoki-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    const int failed = test_logic() || test_model(base);
    GDir *dir = g_dir_open(base, 0, NULL);
    const char *entry;
    while (dir != NULL && (entry = g_dir_read_name(dir)) != NULL) {
        char *path = g_build_filename(base, entry, NULL);
        g_remove(path);
        g_free(path);
    }
    if (dir != NULL)
        g_dir_close(dir);
    g_rmdir(base);
    g_free(base);
    g_free(written.text);
    g_free(written.category);
    g_free(written.remove);
    if (!failed)
        printf("test_jump_list: OK\n");
    return failed;
}
