#include "ui_text.h"

#include <string.h>

#include <glib.h>
#include <glib/gi18n.h>

#include "platform/locale.h"
#include "platform/process.h"
#include "proposal_read.h"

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
        return g_strdup(_("Brak folderów z muzyką"));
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

char *ui_text_duration(int64_t ms)
{
    return ms < 0 ? g_strdup("–:––") : ui_text_time(ms);
}

char *ui_text_remaining(int64_t position_ms, int64_t duration_ms)
{
    if (duration_ms < 0)
        return g_strdup("–:––");
    const int64_t left = duration_ms > position_ms ? duration_ms - position_ms : 0;
    char *time = ui_text_time(left);
    char *text = g_strconcat("−", time, NULL);
    g_free(time);
    return text;
}

char *ui_text_position_value(int64_t position_ms, int64_t duration_ms)
{
    char *pos = ui_text_time(position_ms);
    char *dur = ui_text_duration(duration_ms);
    /* Translators: pozycja w utworze dla czytnika ekranu, np. "2:14 z 4:38". */
    char *out = g_strdup_printf(_("%s z %s"), pos, dur);
    g_free(pos);
    g_free(dur);
    return out;
}

char *ui_text_now_subtitle(const char *artist, const char *album)
{
    const gboolean has_artist = artist != NULL && artist[0] != '\0';
    const gboolean has_album = album != NULL && album[0] != '\0';
    if (has_artist && has_album)
        return g_strdup_printf("%s · %s", artist, album);
    if (has_artist)
        return g_strdup(artist);
    if (has_album)
        return g_strdup(album);
    return g_strdup("");
}

char *ui_text_title_from_uri(const char *uri)
{
    if (uri == NULL)
        return g_strdup("");
    const char *path = g_str_has_prefix(uri, "local:") ? uri + strlen("local:") : uri;
    /* Ukośniki obu rodzajów: uri ma '/', ale nie polegamy na tym. */
    const char *slash = strrchr(path, '/');
    const char *back = strrchr(path, '\\');
    const char *name = slash > back ? slash + 1 : back != NULL ? back + 1 : path;
    const char *dot = strrchr(name, '.');
    if (dot == NULL || dot == name)
        return g_strdup(name);
    return g_strndup(name, (gsize)(dot - name));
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

char *ui_text_music_length(int64_t ms)
{
    if (ms < 0)
        ms = 0;
    if (ms >= 3600000) {
        const int64_t hours = (ms + 1800000) / 3600000;
        /* Translators: łączny czas biblioteki w godzinach, np. "214 godzin muzyki". */
        return with_number(ngettext("%s godzina muzyki", "%s godzin muzyki", plural_of(hours)),
                           hours);
    }
    int64_t minutes = (ms + 30000) / 60000;
    if (minutes >= 60)
        return with_number(ngettext("%s godzina muzyki", "%s godzin muzyki", 1), 1);
    /* Translators: łączny czas biblioteki poniżej godziny, np. "45 minut muzyki". */
    return with_number(ngettext("%s minuta muzyki", "%s minut muzyki", plural_of(minutes)),
                       minutes);
}

char *ui_text_albums_summary(int64_t albums, int64_t tracks, int64_t ms)
{
    char *a = ui_text_albums(albums);
    char *t = ui_text_tracks(tracks);
    char *l = ui_text_music_length(ms);
    char *text = g_strdup_printf("%s · %s · %s", a, t, l);
    g_free(l);
    g_free(t);
    g_free(a);
    return text;
}

char *ui_text_album_subtitle(const char *artist, int year)
{
    const gboolean has_artist = artist != NULL && artist[0] != '\0';
    if (has_artist && year > 0)
        return g_strdup_printf("%s · %d", artist, year);
    if (has_artist)
        return g_strdup(artist);
    if (year > 0)
        return g_strdup_printf("%d", year);
    return g_strdup(_("Nieznany wykonawca"));
}

char *ui_text_scanning(int64_t folders, const char *first_folder)
{
    if (folders == 1 && first_folder != NULL)
        /* Translators: %s to ścieżka folderu, np. "Skanuję C:/Muzyka…". */
        return g_strdup_printf(_("Skanuję %s…"), first_folder);
    return g_strdup(_("Skanuję foldery z muzyką…"));
}

char *ui_text_scan_progress(int64_t scanned, int64_t total, int64_t changed)
{
    char *files = NULL;
    if (total > 0) {
        char *done = ui_text_number(scanned < 0 ? 0 : scanned);
        char *all = ui_text_number(total);
        /* „z 1 pliku”, ale „z 2 plików”, „z 5 plików”, „z 22 plików”: dopełniacz liczby
         * mnogiej dla każdej liczby poza 1, więc bez ngettext. */
        files = total == 1
                    /* Translators: postęp skanu, np. "1 z 1 pliku". */
                    ? g_strdup_printf(_("%s z %s pliku"), done, all)
                    /* Translators: postęp skanu, np. "4 512 z 10 023 plików". */
                    : g_strdup_printf(_("%s z %s plików"), done, all);
        g_free(all);
        g_free(done);
    } else {
        files = g_strdup(_("Szukam plików…"));
    }
    /* Translators: nowe i zmienione utwory w trwającym skanie, np. "120 nowych". */
    char *fresh = with_number(ngettext("%s nowy", "%s nowych", plural_of(changed)), changed);
    char *text =
        g_strdup_printf("%s · %s · %s", files, fresh, _("albumy pojawiają się na bieżąco"));
    g_free(fresh);
    g_free(files);
    return text;
}

char *ui_text_artists(int64_t n)
{
    /* Translators: liczba wykonawców, np. "126 wykonawców". */
    return with_number(ngettext("%s wykonawca", "%s wykonawców", plural_of(n)), n);
}

char *ui_text_length(int64_t ms)
{
    if (ms < 0)
        ms = 0;
    int64_t hours = 0;
    if (ms >= 3600000)
        hours = (ms + 1800000) / 3600000;
    else if ((ms + 30000) / 60000 >= 60)
        hours = 1;
    if (hours > 0)
        /* Translators: czas w godzinach, np. "214 godzin". */
        return with_number(ngettext("%s godzina", "%s godzin", plural_of(hours)), hours);
    const int64_t minutes = (ms + 30000) / 60000;
    /* Translators: czas poniżej godziny, np. "45 minut". */
    return with_number(ngettext("%s minuta", "%s minut", plural_of(minutes)), minutes);
}

char *ui_text_tracks_summary(int64_t tracks, int64_t ms)
{
    char *t = ui_text_tracks(tracks);
    char *l = ui_text_length(ms);
    char *text = g_strdup_printf("%s · %s", t, l);
    g_free(l);
    g_free(t);
    return text;
}

char *ui_text_artists_summary(int64_t artists)
{
    char *a = ui_text_artists(artists);
    char *text = g_strdup_printf("%s · %s", a, _("wykonawcy albumów i utworów"));
    g_free(a);
    return text;
}

char *ui_text_artist_counts(int64_t albums, int64_t tracks)
{
    char *t = ui_text_tracks(tracks);
    if (albums <= 0)
        return t;
    char *a = ui_text_albums(albums);
    char *text = g_strdup_printf("%s · %s", a, t);
    g_free(a);
    g_free(t);
    return text;
}

char *ui_text_album_meta(int year, int64_t tracks, int discs, int64_t ms)
{
    char *count = ui_text_tracks(tracks);
    if (discs > 1) {
        /* Translators: liczba utworów na płytach, np. "8 utworów na 2 płytach"
         * (miejscownik ma jedną formę dla każdej liczby od 2). */
        char *on = g_strdup_printf(_("%s na %d płytach"), count, discs);
        g_free(count);
        count = on;
    }
    char *total = ui_text_total(ms);
    char *text = year > 0 ? g_strdup_printf("%d · %s · %s", year, count, total)
                          : g_strdup_printf("%s · %s", count, total);
    g_free(total);
    g_free(count);
    return text;
}

char *ui_text_playlists(int64_t n)
{
    /* Translators: liczba playlist, np. "3 playlisty". */
    return with_number(ngettext("%s playlista", "%s playlist", plural_of(n)), n);
}

/* Format z liczbą (%s) i nazwą (%s) w tej kolejności. */
static char *with_number_name(const char *fmt, int64_t n, const char *name)
{
    char *num = ui_text_number(n);
    char *text = g_strdup_printf(fmt, num, name != NULL ? name : "");
    g_free(num);
    return text;
}

char *ui_text_added_to_playlist(int64_t n, const char *name)
{
    /* Translators: toast po dodaniu, %s to liczba i nazwa playlisty. */
    return with_number_name(
        ngettext("Dodano %s utwór do „%s”", "Dodano %s utworów do „%s”", plural_of(n)), n, name);
}

char *ui_text_liked(int64_t n)
{
    if (n == 0)
        return g_strdup(_("Te utwory już są w Polubionych"));
    /* Translators: toast po „Dodaj do Polubionych”. */
    return with_number(ngettext("Dodano %s utwór do Polubionych",
                                "Dodano %s utworów do Polubionych", plural_of(n)),
                       n);
}

char *ui_text_unliked(int64_t n)
{
    /* Translators: toast po „Usuń z Polubionych”. */
    return with_number(ngettext("Usunięto %s utwór z Polubionych",
                                "Usunięto %s utworów z Polubionych", plural_of(n)),
                       n);
}

char *ui_text_added_to_queue(int64_t n)
{
    /* Translators: toast po „Dodaj do kolejki”. */
    return with_number(
        ngettext("Dodano %s utwór do kolejki", "Dodano %s utworów do kolejki", plural_of(n)), n);
}

char *ui_text_removed_from_queue(int64_t n)
{
    /* Translators: toast po usunięciu z kolejki albo „Wyczyść”. */
    return with_number(
        ngettext("Usunięto %s utwór z kolejki", "Usunięto %s utworów z kolejki", plural_of(n)), n);
}

char *ui_text_play_next(int64_t n)
{
    /* Translators: toast po „Odtwórz następne”. */
    return with_number(
        ngettext("%s utwór zagra jako następny", "%s utworów zagra jako następne", plural_of(n)),
        n);
}

char *ui_text_removed_from_playlist(int64_t n, const char *name)
{
    /* Translators: toast po „Usuń z tej playlisty”. */
    return with_number_name(
        ngettext("Usunięto %s utwór z „%s”", "Usunięto %s utworów z „%s”", plural_of(n)), n, name);
}

char *ui_text_duplicates(int64_t n, const char *name)
{
    /* Translators: treść pytania o duplikaty przy dodawaniu do playlisty. */
    return with_number_name(ngettext("%s utwór już jest na playliście „%s”.",
                                     "%s utworów już jest na playliście „%s”.", plural_of(n)),
                            n, name);
}

char *ui_text_partial(int64_t added, int64_t total, const char *error)
{
    char *a = ui_text_number(added), *t = ui_text_number(total);
    /* „z 1 utworu”, „z 2 utworów”, „z 5 utworów” — dopełniacz bez trzech form. */
    char *text = total == 1
                     /* Translators: część dodana, potem błąd demona. */
                     ? g_strdup_printf(_("Dodano %s z %s utworu — %s"), a, t, error)
                     : g_strdup_printf(_("Dodano %s z %s utworów — %s"), a, t, error);
    g_free(a);
    g_free(t);
    return text;
}

char *ui_text_import_summary(int64_t found, int64_t total, int64_t urls)
{
    char *head = NULL;
    if (found == total) {
        /* Translators: toast po imporcie M3U, gdy znaleziono wszystkie pliki. */
        head = with_number(
            ngettext("Zaimportowano %s utwór", "Zaimportowano %s utworów", plural_of(found)),
            found);
    } else {
        char *f = ui_text_number(found), *t = ui_text_number(total),
             *m = ui_text_number(total - found);
        /* „z 1 utworu”, „z 2 utworów” — dopełniacz bez trzech form (jak ui_text_partial). */
        head =
            total == 1
                /* Translators: import M3U; ostatnia liczba to brakujące pliki. */
                ? g_strdup_printf(_("Zaimportowano %s z %s utworu (%s nie znaleziono)"), f, t, m)
                : g_strdup_printf(_("Zaimportowano %s z %s utworów (%s nie znaleziono)"), f, t, m);
        g_free(f);
        g_free(t);
        g_free(m);
    }
    if (urls <= 0)
        return head;
    /* Translators: dopisek do podsumowania importu: adresy http(s) nie są importowane. */
    char *skipped = with_number(ngettext("pominięto %s adres internetowy",
                                         "pominięto %s adresów internetowych", plural_of(urls)),
                                urls);
    char *text = g_strdup_printf("%s, %s", head, skipped);
    g_free(head);
    g_free(skipped);
    return text;
}

char *ui_text_import_empty(const char *file, int64_t urls)
{
    return urls > 0
               /* Translators: %s to nazwa pliku; adresy http(s) nie są jeszcze importowane. */
               ? g_strdup_printf(_("W „%s” są tylko adresy internetowe — tych apollon jeszcze "
                                   "nie importuje."),
                                 file)
               /* Translators: %s to nazwa pliku playlisty. */
               : g_strdup_printf(_("W „%s” nie ma żadnych utworów."), file);
}

char *ui_text_export_done(int64_t n, const char *file)
{
    char *num = ui_text_number(n);
    /* Translators: toast po eksporcie M3U; %s to liczba, potem nazwa pliku. */
    char *text = g_strdup_printf(
        ngettext("Zapisano %s utwór do „%s”", "Zapisano %s utworów do „%s”", plural_of(n)), num,
        file);
    g_free(num);
    return text;
}

char *ui_text_playlist_meta(int64_t tracks, int64_t unavailable, int64_t ms)
{
    char *count = ui_text_tracks(tracks);
    if (unavailable > 0) {
        char *num = ui_text_number(unavailable);
        /* Translators: pozycje playlisty bez pliku, np. "12 utworów (2 niedostępne)". */
        char *with = g_strdup_printf(
            ngettext("%s (%s niedostępny)", "%s (%s niedostępne)", plural_of(unavailable)), count,
            num);
        g_free(num);
        g_free(count);
        count = with;
    }
    char *total = ui_text_total(ms);
    char *text = g_strdup_printf("%s · %s", count, total);
    g_free(total);
    g_free(count);
    return text;
}

char *ui_text_disc(int disc)
{
    /* Translators: nagłówek płyty w albumie wielopłytowym; wyświetlany wersalikami. */
    char *text = g_strdup_printf(_("Płyta %d"), disc > 0 ? disc : 1);
    char *upper = g_utf8_strup(text, -1);
    g_free(text);
    return upper;
}

static char *upper_free(char *text)
{
    char *upper = g_utf8_strup(text, -1);
    g_free(text);
    return upper;
}

/* Liczba z jednym miejscem po przecinku (polski zapis), bez zbędnego ",0" gdy `trim`. */
static char *decimal(double value, gboolean trim)
{
    char buf[G_ASCII_DTOSTR_BUF_SIZE];
    g_ascii_formatd(buf, sizeof(buf), "%.1f", value);
    char *dot = strchr(buf, '.');
    if (dot != NULL) {
        if (trim && dot[1] == '0' && dot[2] == '\0')
            *dot = '\0';
        else
            *dot = ',';
    }
    return g_strdup(buf);
}

char *ui_text_sample_format(int bits_per_sample, int sample_rate, int bitrate_kbps)
{
    if (sample_rate <= 0)
        return NULL;
    char *khz = decimal(sample_rate / 1000.0, TRUE);
    char *text;
    if (bits_per_sample > 0)
        /* Translators: plakietka: "24 bit / 96 kHz". */
        text = g_strdup_printf(_("%d bit / %s kHz"), bits_per_sample, khz);
    else if (bitrate_kbps > 0)
        /* Translators: plakietka kodeka stratnego: "320 kbps / 44,1 kHz". */
        text = g_strdup_printf(_("%d kbps / %s kHz"), bitrate_kbps, khz);
    else
        text = g_strdup_printf(_("%s kHz"), khz);
    g_free(khz);
    return text;
}

char *ui_text_channels(int channels)
{
    if (channels <= 0)
        return NULL;
    if (channels == 1)
        return g_strdup(_("Mono"));
    if (channels == 2)
        return g_strdup(_("Stereo"));
    /* Translators: liczba kanałów dźwięku, np. "6 kanałów". */
    return g_strdup_printf(ngettext("%d kanał", "%d kanałów", plural_of(channels)), channels);
}

char *ui_text_replaygain(const protocol_replaygain *g)
{
    if (g == NULL || !g->applied || (g->mode == PROTOCOL_REPLAYGAIN_USED_NONE && g->db == 0.0))
        return NULL;
    char *value = decimal(g->db < 0 ? -g->db : g->db, FALSE);
    /* Translators: plakietka ReplayGain; %s to wartość ze znakiem, np. "−6,5". */
    const char *sign = strcmp(value, "0,0") == 0 ? "" : g->db < 0 ? "−" : "+";
    char *signed_value = g_strconcat(sign, value, NULL);
    const char *format = g->mode == PROTOCOL_REPLAYGAIN_USED_ALBUM ? _("ReplayGain %s dB · album")
                         : g->mode == PROTOCOL_REPLAYGAIN_USED_TRACK
                             ? _("ReplayGain %s dB · utwór")
                             : _("ReplayGain %s dB · bez tagów");
    char *text = g_strdup_printf(format, signed_value);
    g_free(signed_value);
    g_free(value);
    return text;
}

char *ui_text_lyrics_shift(int64_t ms)
{
    char *value = decimal((double)(ms < 0 ? -ms : ms) / 1000.0, FALSE);
    /* Translators: przesunięcie tekstu piosenki w sekundach, np. "+0,5 s". */
    char *signed_value = g_strconcat(ms < 0 ? "−" : ms > 0 ? "+" : "", value, NULL);
    char *text = g_strdup_printf(_("%s s"), signed_value);
    g_free(signed_value);
    g_free(value);
    return text;
}

char *ui_text_lyrics_hint(const char *uri)
{
    char *name = ui_text_title_from_uri(uri);
    char *text = g_strdup_printf(_("Połóż obok utworu plik „%s.lrc”."), name);
    g_free(name);
    return text;
}

char *ui_text_lyrics_truncated(int64_t lines)
{
    /* Translators: na końcu bardzo długiego tekstu piosenki. */
    return with_number(ngettext("Tekst jest dłuższy. Widać tylko %s linię.",
                                "Tekst jest dłuższy. Widać tylko pierwsze %s linii.",
                                plural_of(lines)),
                       lines);
}

char *ui_text_queue_next(int64_t count)
{
    /* Translators: nagłówek kolejki (wersalikami): "DALEJ · 7 UTWORÓW". */
    return upper_free(
        with_number(ngettext("Dalej · %s utwór", "Dalej · %s utworów", plural_of(count)), count));
}

char *ui_text_now_from_album_markup(const char *album)
{
    if (album == NULL || album[0] == '\0')
        return g_markup_escape_text(_("Teraz odtwarzane"), -1);
    char *escaped = g_markup_printf_escaped("<b>%s</b>", album);
    /* Translators: napis nad „Teraz odtwarzane”; %s to tytuł albumu (pogrubiony). */
    char *text = g_strdup_printf(_("Teraz odtwarzane · z albumu %s"), escaped);
    g_free(escaped);
    return text;
}

char *ui_text_added(int64_t added_at, int64_t now)
{
    if (added_at <= 0)
        return g_strdup("");
    /* Translators: skróty miesięcy w kolumnie „Dodano” (12 sty, 3 lut…). */
    const char *const months[] = {N_("sty"), N_("lut"), N_("mar"), N_("kwi"), N_("maj"), N_("cze"),
                                  N_("lip"), N_("sie"), N_("wrz"), N_("paź"), N_("lis"), N_("gru")};
    GDateTime *then = g_date_time_new_from_unix_local(added_at);
    GDateTime *today = g_date_time_new_from_unix_local(now);
    if (then == NULL || today == NULL) {
        if (then != NULL)
            g_date_time_unref(then);
        if (today != NULL)
            g_date_time_unref(today);
        return g_strdup("");
    }
    const int day = g_date_time_get_day_of_month(then);
    const char *month = _(months[g_date_time_get_month(then) - 1]);
    const int year = g_date_time_get_year(then);
    char *text = year == g_date_time_get_year(today)
                     ? g_strdup_printf("%d %s", day, month)
                     : g_strdup_printf("%d %s %d", day, month, year);
    g_date_time_unref(then);
    g_date_time_unref(today);
    return text;
}

char *ui_text_search_empty(const char *phrase)
{
    /* Translators: widok „Wyniki” bez wyników; %s = wpisana fraza. */
    return g_strdup_printf(_("Brak wyników dla „%s”"), phrase != NULL ? phrase : "");
}

/* "Rodzaj · szczegół" albo sam rodzaj. */
static char *kind_with(const char *kind, const char *detail)
{
    if (detail == NULL || detail[0] == '\0')
        return g_strdup(kind);
    return g_strdup_printf("%s · %s", kind, detail);
}

char *ui_text_search_album(const char *artist)
{
    /* Translators: rodzaj najlepszego wyniku wyszukiwania. */
    return kind_with(_("Album"), artist);
}

char *ui_text_search_track(const char *artist)
{
    /* Translators: rodzaj najlepszego wyniku wyszukiwania. */
    return kind_with(_("Utwór"), artist);
}

char *ui_text_search_artist(void)
{
    /* Translators: rodzaj najlepszego wyniku wyszukiwania. */
    return g_strdup(_("Wykonawca"));
}

char *ui_text_search_playlist(int64_t tracks)
{
    char *count = tracks >= 0 ? ui_text_tracks(tracks) : NULL;
    /* Translators: rodzaj najlepszego wyniku wyszukiwania. */
    char *out = kind_with(_("Playlista"), count);
    g_free(count);
    return out;
}

char *ui_text_theme_error(const char *name, int line)
{
    return line > 0 ? g_strdup_printf(_("Błąd w motywie %s, linia %d"), name, line)
                    : g_strdup_printf(_("Nie można wczytać motywu %s"), name);
}

/* ---- pliki bez tagów ------------------------------------------------------------ */

char *ui_text_files(int64_t n)
{
    /* Translators: liczba plików, %s to liczba z odstępami. */
    return with_number(ngettext("%s plik", "%s plików", plural_of(n)), n);
}

char *ui_text_untagged_found(int64_t n)
{
    return with_number(
        ngettext("Znaleziono %s plik bez tagów", "Znaleziono %s plików bez tagów", plural_of(n)),
        n);
}

char *ui_text_identify_files(int64_t n)
{
    /* Translators: przycisk. */
    return with_number(ngettext("Rozpoznaj %s plik", "Rozpoznaj %s plików", plural_of(n)), n);
}

char *ui_text_tagger_progress(int64_t done, int64_t total)
{
    char *d = ui_text_number(done), *t = ui_text_number(total);
    /* Translators: postęp, np. "Rozpoznawanie plików: 5 z 12". */
    char *text = g_strdup_printf(_("Rozpoznawanie plików: %s z %s"), d, t);
    g_free(t);
    g_free(d);
    return text;
}

char *ui_text_proposals_ready(int64_t n)
{
    if (n <= 0)
        return g_strdup(_("Nie udało się rozpoznać żadnego pliku"));
    return with_number(ngettext("Propozycja tagów czeka na sprawdzenie: %s plik",
                                "Propozycje tagów czekają na sprawdzenie: %s plików", plural_of(n)),
                       n);
}

const char *ui_text_tagger_reason(protocol_tagger_reason reason)
{
    switch (reason) {
    case PROTOCOL_TAGGER_NETWORK:
        return _("Brak połączenia z siecią. Gotowe propozycje zostały zachowane.");
    case PROTOCOL_TAGGER_BUSY:
        return _("Serwer jest przeciążony. Spróbuj ponownie za kilka minut.");
    case PROTOCOL_TAGGER_APP_KEY:
        return _("AcoustID odrzucił klucz aplikacji.");
    case PROTOCOL_TAGGER_USER_KEY:
        return _("Rozpoznawanie wymaga poprawnego klucza AcoustID.");
    case PROTOCOL_TAGGER_INTERNAL:
        return _("Nie udało się zapisać propozycji w bibliotece.");
    case PROTOCOL_TAGGER_CANCELLED:
        return _("Rozpoznawanie przerwane.");
    case PROTOCOL_TAGGER_DONE:
    case PROTOCOL_TAGGER_REASON_COUNT:
        break;
    }
    return _("Rozpoznawanie zakończone.");
}

const char *ui_text_tagger_privacy(void)
{
    return _("Do AcoustID trafia odcisk dźwięku i długość utworu, a do MusicBrainz i Cover Art "
             "Archive identyfikatory z odpowiedzi. Nazwy plików zostają na tym komputerze.");
}

const char *ui_text_confidence(int confidence)
{
    /* Translators: pewność propozycji tagów. */
    return confidence >= PROPOSAL_HIGH     ? _("●●● wysoka")
           : confidence == PROPOSAL_MEDIUM ? _("●●○ średnia")
                                           : _("●○○ niska");
}

char *ui_text_proposal_source(int source, bool edited, bool accepted)
{
    const char *from = source == PROPOSAL_SOURCE_ACOUSTID   ? "AcoustID"
                       : source == PROPOSAL_SOURCE_FILENAME ? _("z nazwy pliku")
                                                            : "";
    const char *mark = edited ? _("poprawione") : accepted ? _("zapamiętano") : NULL;
    if (mark == NULL)
        return g_strdup(from);
    return from[0] == '\0' ? g_strdup(mark) : g_strdup_printf("%s · %s", from, mark);
}

static void add_sentence(GString *out, char *text)
{
    g_string_append_printf(out, "%s%s", out->len > 0 ? " " : "", text);
    g_free(text);
}

char *ui_text_proposals_applied(int64_t accepted, int64_t revoked, int64_t skipped)
{
    GString *out = g_string_new(NULL);
    if (revoked > 0)
        add_sentence(out,
                     with_number(ngettext("Cofnięto decyzję dla %s pliku.",
                                          "Cofnięto decyzję dla %s plików.", plural_of(revoked)),
                                 revoked));
    if (skipped > 0)
        add_sentence(out, with_number(ngettext("Pominięto %s plik, bo zmienił się od rozpoznania "
                                               "albo jest tylko w chmurze.",
                                               "Pominięto %s plików, bo zmieniły się od "
                                               "rozpoznania albo są tylko w chmurze.",
                                               plural_of(skipped)),
                                      skipped));
    if (out->len == 0 && accepted > 0) {
        g_string_free(out, TRUE);
        return NULL;
    }
    if (out->len == 0)
        g_string_append(out, _("Zapamiętano poprawki."));
    return g_string_free(out, FALSE);
}

char *ui_text_write_plan(int64_t n, bool files)
{
    return with_number(
        files ? ngettext("Tagi zostaną zapisane w %s pliku.", "Tagi zostaną zapisane w %s plikach.",
                         plural_of(n))
              : ngettext("Tagi %s pliku trafią tylko do biblioteki, plik się nie zmieni.",
                         "Tagi %s plików trafią tylko do biblioteki, pliki się nie zmienią.",
                         plural_of(n)),
        n);
}

char *ui_text_write_progress(int64_t done, int64_t total, bool undo)
{
    char *d = ui_text_number(done), *t = ui_text_number(total);
    /* Translators: postęp, np. "Zapisywanie tagów: 5 z 12". */
    char *text =
        g_strdup_printf(undo ? _("Cofanie tagów: %s z %s") : _("Zapisywanie tagów: %s z %s"), d, t);
    g_free(t);
    g_free(d);
    return text;
}

/* Po dwukropku: „Pominięto: …”. */
static const char *write_reason(protocol_write_reason reason, bool undo)
{
    switch (reason) {
    case PROTOCOL_WRITE_CHANGED:
        return undo ? _("plik zmienił się od zapisu") : _("plik zmienił się od rozpoznania");
    case PROTOCOL_WRITE_TAGGED:
        return _("plik ma już tagi");
    case PROTOCOL_WRITE_BUSY:
        return _("plik jest używany");
    case PROTOCOL_WRITE_READ_ONLY:
        return _("plik tylko do odczytu");
    case PROTOCOL_WRITE_CLOUD:
        return _("plik tylko w chmurze");
    case PROTOCOL_WRITE_LINKED:
        return _("plik ma twarde dowiązania");
    case PROTOCOL_WRITE_SPACE:
        return _("za mało miejsca na dysku");
    case PROTOCOL_WRITE_FORMAT:
        return _("nieobsługiwana budowa pliku");
    case PROTOCOL_WRITE_VERIFY:
        return _("kopia nie przeszła kontroli");
    case PROTOCOL_WRITE_IO:
    case PROTOCOL_WRITE_NONE:
    case PROTOCOL_WRITE_COUNT:
        break;
    }
    return _("błąd dysku");
}

char *ui_text_write_state(int state, protocol_write_reason reason)
{
    if (state == PROPOSAL_WRITE_FAILED)
        /* Translators: %s to powód, np. "plik ma już tagi". */
        return g_strdup_printf(_("Pominięto: %s"), write_reason(reason, false));
    return g_strdup(reason == PROTOCOL_WRITE_BUSY ? _("Czeka, bo plik jest używany")
                                                  : _("Czeka na zapis"));
}

char *ui_text_write_result(const protocol_event *ev)
{
    GString *out = g_string_new(NULL);
    const unsigned long files = plural_of(ev->write_files);
    if (ev->write_files > 0 && ev->write_undo)
        add_sentence(out, with_number(ngettext("Cofnięto tagowanie %s pliku.",
                                               "Cofnięto tagowanie %s plików.", files),
                                      ev->write_files));
    else if (ev->write_files > 0)
        add_sentence(out, with_number(ngettext("Zapisano tagi w %s pliku.",
                                               "Zapisano tagi w %s plikach.", files),
                                      ev->write_files));
    if (ev->write_library > 0)
        add_sentence(out, with_number(ngettext("Tagi %s pliku są tylko w bibliotece.",
                                               "Tagi %s plików są tylko w bibliotece.",
                                               plural_of(ev->write_library)),
                                      ev->write_library));
    if (ev->write_waiting > 0)
        add_sentence(out,
                     with_number(ngettext("%s plik jest używany i poczeka, aż się zwolni.",
                                          "%s plików jest używanych i poczeka, aż się zwolnią.",
                                          plural_of(ev->write_waiting)),
                                 ev->write_waiting));
    if (ev->write_skipped > 0) {
        char *count = with_number(
            ngettext("Pominięto %s plik", "Pominięto %s plików", plural_of(ev->write_skipped)),
            ev->write_skipped);
        const char *why = write_reason(ev->write_reason, ev->write_undo);
        /* Translators: "Pominięto 3 pliki, najczęściej: plik ma już tagi." */
        add_sentence(out, ev->write_skipped == 1
                              ? g_strdup_printf("%s: %s.", count, why)
                              : g_strdup_printf(_("%s, najczęściej: %s."), count, why));
        g_free(count);
    }
    if (out->len == 0)
        g_string_append(out, ev->write_undo ? _("Wycofano pliki, które czekały na zapis.")
                                            : _("Zapis tagów przerwany."));
    return g_string_free(out, FALSE);
}

char *ui_text_write_undo(int64_t files, int64_t at)
{
    char *count = ui_text_files(files);
    GDateTime *when = g_date_time_new_from_unix_local(at);
    char *date = when != NULL ? g_date_time_format(when, "%-d.%m.%Y, %H:%M") : NULL;
    char *text = date != NULL ? g_strdup_printf("%s · %s", count, date) : g_strdup(count);
    g_free(date);
    g_clear_pointer(&when, g_date_time_unref);
    g_free(count);
    return text;
}
