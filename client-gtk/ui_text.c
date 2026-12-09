#include "ui_text.h"

#include <string.h>

#include <glib.h>
#include <glib/gi18n.h>

#include "platform/locale.h"
#include "platform/process.h"

char *ui_text_locale_dir(void)
{
    char *self = NULL;
    if (platform_self_path(&self) != PLATFORM_OK)
        return NULL;
    char *dir = g_path_get_dirname(self);
    g_free(self);

    static const char *const candidates[] = {"share/locale", "po"};
    char *found = NULL;
    for (size_t i = 0; found == NULL && i < G_N_ELEMENTS(candidates); i++) {
        char *path = g_build_filename(dir, "..", candidates[i], NULL);
        char *mo = g_build_filename(path, "pl", "LC_MESSAGES", GETTEXT_PACKAGE ".mo", NULL);
        if (g_file_test(mo, G_FILE_TEST_IS_REGULAR))
            found = g_canonicalize_filename(path, NULL);
        g_free(mo);
        g_free(path);
    }
    g_free(dir);
    return found;
}

/*
 * LANGUAGE = języki użytkownika + "pl": gettext bierze pierwszy, dla którego
 * ma katalog. Dziś jest tylko polski, więc wygrywa zawsze (także na
 * angielskim Windowsie); gdy dojdą inne tłumaczenia, użytkownik dostanie swój
 * język, a polski — język napisów źródłowych — zostanie zapasem.
 *
 * Pomijamy nazwy z kodowaniem (en_US.UTF-8): libintl na Windowsie przerywa na
 * nich przeglądanie listy i nie dochodzi do "pl".
 */
static void set_languages(void)
{
    GString *list = g_string_new(NULL);
    const char *forced = g_getenv("LANGUAGE");
    if (forced != NULL && forced[0] != '\0') {
        g_string_append(list, forced);
    } else {
        const char *const *names = g_get_language_names();
        for (size_t i = 0; names[i] != NULL; i++) {
            if (g_str_equal(names[i], "C") || g_str_equal(names[i], "POSIX") ||
                strchr(names[i], '.') != NULL)
                continue;
            if (list->len > 0)
                g_string_append_c(list, ':');
            g_string_append(list, names[i]);
        }
    }
    if (list->len > 0)
        g_string_append_c(list, ':');
    g_string_append(list, "pl");
    g_setenv("LANGUAGE", list->str, TRUE);
    g_string_free(list, TRUE);
}

int ui_text_init(void)
{
    set_languages();
    textdomain(GETTEXT_PACKAGE);
    char *dir = ui_text_locale_dir();
    if (dir == NULL)
        return -1;
    const int rc = platform_bind_textdomain(GETTEXT_PACKAGE, dir);
    g_free(dir);
    return rc == PLATFORM_OK ? 0 : -1;
}

/* Liczba do napisu i do ngettext: w msgid tylko %d (xgettext nie rozwija makr). */
static int count_of(int64_t n)
{
    return n < 0 ? 0 : n > G_MAXINT ? G_MAXINT : (int)n;
}

char *ui_text_tracks(int64_t n)
{
    const int c = count_of(n);
    /* Translators: liczba utworów, np. "3104 utwory". */
    return g_strdup_printf(ngettext("%d utwór", "%d utworów", (unsigned long)c), c);
}

char *ui_text_albums(int64_t n)
{
    const int c = count_of(n);
    /* Translators: liczba albumów, np. "248 albumów". */
    return g_strdup_printf(ngettext("%d album", "%d albumów", (unsigned long)c), c);
}

char *ui_text_time(int64_t ms)
{
    const int64_t s = ms < 0 ? 0 : ms / 1000;
    if (s >= 3600)
        return g_strdup_printf("%d:%02d:%02d", count_of(s / 3600), (int)(s / 60 % 60),
                               (int)(s % 60));
    return g_strdup_printf("%d:%02d", count_of(s / 60), (int)(s % 60));
}

char *ui_text_total(int64_t ms)
{
    const int64_t min = ms < 0 ? 0 : (ms + 30000) / 60000;
    const int h = count_of(min / 60);
    const int m = (int)(min % 60);
    /* Translators: łączny czas albumu w minutach, np. "47 min". */
    if (h == 0)
        return g_strdup_printf(_("%d min"), m);
    /* Translators: łączny czas pełnych godzin, np. "2 godz.". */
    if (m == 0)
        return g_strdup_printf(_("%d godz."), h);
    /* Translators: łączny czas albumu, np. "1 godz. 12 min". */
    return g_strdup_printf(_("%d godz. %d min"), h, m);
}
