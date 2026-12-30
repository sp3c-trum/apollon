/*
 * open_files — pliki, które użytkownik otwiera apollonem: argumenty wiersza poleceń
 * („Otwórz za pomocą”), prośba drugiej kopii i pliki upuszczone na okno. Bez GTK.
 *
 * Eksplorator uruchamia osobny proces na każdy zaznaczony plik, więc aplikacja zbiera
 * ścieżki z próśb przychodzących tuż po sobie i dopiero całość daje do open_files_resolve.
 */
#ifndef APOLLON_GUI_OPEN_FILES_H
#define APOLLON_GUI_OPEN_FILES_H

#include <gio/gio.h>

/* Ile utworów najwyżej z jednego otwarcia (folder „C:\" nie zatka kolejki). */
#define OPEN_FILES_MAX 20000

/*
 * Kolejność nazw jak w Eksploratorze: liczby według wartości (2 < 10), bez wielkości
 * liter i znaków diakrytycznych, pliki folderu obok siebie, rozszerzenie na końcu.
 * Różne napisy nigdy nie są równe.
 */
int open_files_compare(const char *a, const char *b);

/* Czy apollon gra pliki z takim rozszerzeniem (= decoder_supports demona, test open-files). */
gboolean open_files_is_audio(const char *path);

/*
 * Argument → ścieżka bezwzględna względem `cwd` (NULL = bieżący katalog); przyjmuje też
 * file://. NULL: pusty albo adres, który nie jest plikiem. g_free().
 */
char *open_files_absolute(const char *arg, const char *cwd);

/*
 * Prośby do działającej kopii: linie ASCII „open <ścieżka> <ścieżka>…” (ścieżki
 * w kodowaniu procentowym), każda najwyżej `max` bajtów. g_strfreev().
 */
char **open_files_requests(char *const *paths, size_t max);
/* Odwrotność jednej linii; NULL, gdy to nie „open” albo treść jest zepsuta. g_strfreev(). */
char **open_files_parse_request(const char *request);

typedef struct {
    char **uris;      /* utwory do zagrania, w kolejności nazw, bez powtórzeń */
    char **playlists; /* ścieżki .m3u i .m3u8 */
    char **folders;   /* tylko przy expand_folders FALSE */
    char *message;    /* co pominięto, do pokazania; NULL = nic */
} open_files_result;

void open_files_result_free(open_files_result *r); /* NULL dozwolony */

/*
 * Rozpoznaje ścieżki bezwzględne; czyta dysk, więc nie w wątku GTK. expand_folders:
 * TRUE = muzyka z folderu i podfolderów (bez dowiązań), FALSE = folder do `folders`.
 * Brakujący plik, obcy typ i folder bez muzyki trafiają do `message`.
 */
open_files_result *open_files_resolve(char *const *paths, gboolean expand_folders);

/* To samo w GTask; `source` (albo NULL) wraca w done. */
void open_files_resolve_async(gpointer source, char *const *paths, gboolean expand_folders,
                              GAsyncReadyCallback done, gpointer user);
open_files_result *open_files_resolve_finish(GAsyncResult *res);

#endif
