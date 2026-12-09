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

/* Liczba dla ngettext (wybór formy); w napisie idzie ui_text_number. */
static unsigned long plural_of(int64_t n)
{
    return n < 0 ? 0 : (unsigned long)(n % 1000000000);
}

static int count_of(int64_t n)
{
    return n < 0 ? 0 : n > G_MAXINT ? G_MAXINT : (int)n;
}

char *ui_text_number(int64_t n)
{
    char *digits = g_strdup_printf("%" G_GINT64_FORMAT, n < 0 ? -n : n);
    const size_t len = strlen(digits);
    GString *out = g_string_new(n < 0 ? "-" : "");
    for (size_t i = 0; i < len; i++) {
        /* Odstęp przed każdą grupą trzech cyfr licząc od końca (od 1 000 w górę). */
        if (i > 0 && (len - i) % 3 == 0 && len > 3)
            g_string_append(out, "\u00A0");
        g_string_append_c(out, digits[i]);
    }
    g_free(digits);
    return g_string_free(out, FALSE);
}

/* `fmt` z jednym %s na liczbę. */
static char *with_number(const char *fmt, int64_t n)
{
    char *num = ui_text_number(n);
    char *text = g_strdup_printf(fmt, num);
    g_free(num);
    return text;
}

char *ui_text_tracks(int64_t n)
{
    /* Translators: liczba utworów, %s to liczba z odstępami, np. "3 104 utwory". */
    return with_number(ngettext("%s utwór", "%s utworów", plural_of(n)), n);
}

char *ui_text_albums(int64_t n)
{
    /* Translators: liczba albumów, np. "248 albumów". */
    return with_number(ngettext("%s album", "%s albumów", plural_of(n)), n);
}

char *ui_text_folders(int64_t n)
{
    /* Translators: liczba folderów biblioteki, np. "2 foldery". */
    return with_number(ngettext("%s folder", "%s folderów", plural_of(n)), n);
}

char *ui_text_scanned(int64_t scanned_at, int64_t now)
{
    if (scanned_at <= 0)
        return g_strdup(_("jeszcze nie zeskanowano"));

    /* Różnica dni kalendarzowych w strefie użytkownika, nie 24-godzinnych okresów. */
    GDateTime *then_dt = g_date_time_new_from_unix_local(scanned_at);
    GDateTime *now_dt = g_date_time_new_from_unix_local(now);
    int64_t days = 0;
    if (then_dt != NULL && now_dt != NULL) {
        GDate a, b;
        g_date_set_dmy(&a, (GDateDay)g_date_time_get_day_of_month(then_dt),
                       (GDateMonth)g_date_time_get_month(then_dt),
                       (GDateYear)g_date_time_get_year(then_dt));
        g_date_set_dmy(&b, (GDateDay)g_date_time_get_day_of_month(now_dt),
                       (GDateMonth)g_date_time_get_month(now_dt),
                       (GDateYear)g_date_time_get_year(now_dt));
        days = g_date_days_between(&a, &b);
    }
    if (then_dt != NULL)
        g_date_time_unref(then_dt);
    if (now_dt != NULL)
        g_date_time_unref(now_dt);

    if (days <= 0) /* dziś (albo zegar się cofnął) */
        return g_strdup(_("zeskanowano dziś"));
    if (days == 1)
        return g_strdup(_("zeskanowano wczoraj"));
    /* Translators: %d to liczba dni, np. "zeskanowano 3 dni temu". */
    return g_strdup_printf(
        ngettext("zeskanowano %d dzień temu", "zeskanowano %d dni temu", plural_of(days)),
        count_of(days));
}

char *ui_text_library(int64_t folders, const char *first_folder, int64_t tracks, int64_t scanned_at,
                      int64_t now)
{
    if (folders <= 0)
        return g_strdup(_("Biblioteka jest pusta"));
    char *where =
        folders == 1 && first_folder != NULL ? g_strdup(first_folder) : ui_text_folders(folders);
    char *count = ui_text_tracks(tracks);
    char *when = ui_text_scanned(scanned_at, now);
    char *text = g_strdup_printf("%s\n%s · %s", where, count, when);
    g_free(when);
    g_free(count);
    g_free(where);
    return text;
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
