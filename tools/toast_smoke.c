/*
 * toast_smoke — ręczna próba powiadomień systemowych (platform/notify.h) bez
 * GUI i demona. Nie jest testem meson: pokazuje prawdziwe toasty.
 *
 *   toast_smoke [okładka.jpg|png] [--seconds N]
 *
 * Rejestruje AppUserModelID apollona w HKCU (jak GUI przy pierwszym
 * powiadomieniu), pokazuje toast „Próba 1”, po 4 s „Próba 2” z tym samym
 * tagiem (w centrum powiadomień ma zostać jeden wpis) i wypisuje każde
 * kliknięcie toastu. Okładka jest kopiowana do pliku z polskimi znakami
 * w katalogu tymczasowym (ścieżka profilu i nazwa: „żółw”). Toasty wygasają
 * po 2 min. Kończy się po 60 s (albo N).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "platform/notify.h"
#include "platform/process.h"
#include "platform/startup.h"

#define APP_ID "io.github.sp3c_trum.Apollon"

static void on_activated(void *user)
{
    (void)user;
    printf("kliknięto\n");
    fflush(stdout);
}

/* <katalog exe>/../client-gtk/apollon.ico (build) albo obok exe; NULL, gdy brak. */
static char *find_icon(void)
{
    char *self = NULL;
    if (platform_self_path(&self) != PLATFORM_OK)
        return NULL;
    char *dir = g_path_get_dirname(self);
    g_free(self);
    static const char *const candidates[] = {"../client-gtk/apollon.ico", "apollon.ico"};
    for (size_t i = 0; i < G_N_ELEMENTS(candidates); i++) {
        char *path = g_build_filename(dir, candidates[i], NULL);
        char *canonical = g_canonicalize_filename(path, NULL);
        g_free(path);
        if (g_file_test(canonical, G_FILE_TEST_IS_REGULAR)) {
            g_free(dir);
            return canonical;
        }
        g_free(canonical);
    }
    g_free(dir);
    return NULL;
}

/* Kopia okładki pod ścieżką z polskimi znakami. g_free(); NULL przy błędzie. */
static char *polish_copy(const char *cover)
{
    char *data = NULL;
    gsize len = 0;
    if (!g_file_get_contents(cover, &data, &len, NULL))
        return NULL;
    const char *ext = strrchr(cover, '.');
    char *name = g_strconcat("apollon-toast-żółw", ext != NULL ? ext : ".jpg", NULL);
    char *path = g_build_filename(g_get_tmp_dir(), name, NULL);
    g_free(name);
    FILE *f = g_fopen(path, "wb");
    const gboolean ok = f != NULL && fwrite(data, 1, len, f) == len;
    if (f != NULL && fclose(f) != 0)
        g_clear_pointer(&path, g_free);
    g_free(data);
    if (!ok)
        g_clear_pointer(&path, g_free);
    return path;
}

int main(int argc, char **argv)
{
    platform_console_init();
    int n = 0;
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &n, &args) != 0) {
        fprintf(stderr, "toast_smoke: złe argumenty\n");
        return 2;
    }
    const char *cover = NULL;
    int seconds = 60;
    for (int i = 1; i < n; i++) {
        if (strcmp(args[i], "--seconds") == 0 && i + 1 < n)
            seconds = atoi(args[++i]);
        else
            cover = args[i];
    }
    if (cover != NULL && !g_file_test(cover, G_FILE_TEST_IS_REGULAR)) {
        fprintf(stderr, "toast_smoke: nie ma pliku %s\n", cover);
        g_strfreev(args);
        return 2;
    }
    char *image = cover != NULL ? polish_copy(cover) : NULL;
    char *icon = find_icon();

    platform_notifier *notifier = NULL;
    if (platform_notifier_new(APP_ID, "apollon", icon, on_activated, NULL, &notifier) != 0) {
        fprintf(stderr, "toast_smoke: nie da się utworzyć notifiera\n");
        g_free(image);
        g_free(icon);
        g_strfreev(args);
        return 1;
    }
    printf("toast_smoke: ikona %s, okładka %s\n", icon != NULL ? icon : "brak",
           image != NULL ? image : "brak");
    fflush(stdout);

    const platform_notification first = {
        .title = "Próba 1 — Zażółć gęślą jaźń",
        .body = "apollon · Próba powiadomień",
        .image_path = image,
        .expire_ms = 2 * 60 * 1000,
    };
    platform_notifier_show(notifier, &first);
    g_usleep(4 * G_USEC_PER_SEC);
    const platform_notification second = {
        .title = "Próba 2 (zastępuje 1)",
        .body = "apollon · Próba powiadomień",
        .image_path = image,
        .expire_ms = 2 * 60 * 1000,
    };
    platform_notifier_show(notifier, &second);
    g_usleep(G_USEC_PER_SEC);
    printf("toast_smoke: przyjęte przez system: %u z 2. Kliknij toast; koniec za %d s.\n",
           platform_notifier_shown(notifier), seconds);
    fflush(stdout);

    for (int i = 0; i < seconds * 10; i++)
        g_usleep(100 * 1000);

    platform_notifier_free(notifier);
    if (image != NULL)
        g_remove(image);
    g_free(image);
    g_free(icon);
    g_strfreev(args);
    printf("toast_smoke: koniec\n");
    return 0;
}
