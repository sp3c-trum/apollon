/*
 * library — polecenia biblioteki (library_*) z protokołu: foldery i skan.
 *
 * Trzyma własne połączenie z bazą do poleceń i skaner (scanner.h) z jego
 * połączeniem i wątkiem. Zdarzenia skanu oddaje przez callback `emit`.
 *
 * library_command() jest bezpieczna wątkowo: handler IPC woła ją równolegle
 * z wątków wszystkich klientów. Blokady i ich kolejność opisuje library.c.
 */
#ifndef APOLLON_LIBRARY_H
#define APOLLON_LIBRARY_H

#include <stdbool.h>
#include <stdint.h>

#include <glib.h>

#include "protocol.h"

enum {
    LIBRARY_OK = 0,
    LIBRARY_ERR_INVAL = -1, /* błędny argument */
    LIBRARY_ERR_NOMEM = -2, /* brak pamięci */
    LIBRARY_ERR_DB = -3,    /* nie da się otworzyć bazy */
};

typedef struct {
    const char *db_path;      /* UTF-8 */
    int progress_interval_ms; /* <= 0: domyślnie (scanner.h) */

    /*
     * Wołane z wątku skanera. Nie mogą blokować na długo ani wołać
     * library_*() — library_command() czekające na koniec skanu by się
     * zakleszczyło. Mogą być NULL.
     *
     * emit: zdarzenie library_scan_progress / library_scan_finished (z wątku
     * skanera) albo playlists_changed (z wątku klienta, pod blokadą bazy,
     * przed odpowiedzią na polecenie playlist_*); wiadomość ważna tylko na
     * czas wywołania. Nie może blokować.
     * busy: skan trwa (true) albo skaner jest bezczynny (false).
     */
    void (*emit)(void *user, const protocol_message *event);
    void (*busy)(void *user, bool active);
    /*
     * Skan rozpoznał przeniesione pliki i zapisał nowe uri w bazie; kolejka
     * w pamięci kontrolera musi dostać je osobno. Napisy ważne na czas wywołania.
     */
    void (*moved)(void *user, const char *const *from, const char *const *to, size_t count);
    /* Zmiana pliku audio to własny zapis demona: obserwowanie ją pomija. NULL wolno. */
    bool (*own_change)(void *user, const char *path);
    void *user;
} library_config;

typedef struct library library;

/* Otwiera bazę (RW, z migracjami) i uruchamia skaner. Zwolnić przez library_free(). */
int library_new(const library_config *config, library **out);

/*
 * Raz po zmianie reguł odczytu tagów (TAGS_VERSION): gdy biblioteka nie przeszła
 * jeszcze pełnego skanu z bieżącą wersją, zleca zwykły skan przyrostowy — pliki
 * bez zmian tracą wtedy tylko czas na odczyt ReplayGain. Nie czeka. Skan
 * przerwany albo bez końca powtórzy się przy następnym starcie. Bez folderów
 * niczego nie zleca. Wołać, gdy callbacki mogą już przychodzić.
 */
void library_rescan_tags(library *lib);

/*
 * Koniec skanów (przerywa trwający i czeka) i obserwowania: potem callback `moved`
 * już nie przyjdzie. Wołać przed zwolnieniem kontrolera; odczyty działają dalej.
 */
void library_stop(library *lib);

/* Ustawienia library_watch i library_scan_interval_min; nie czeka (library_watch.h). */
void library_set_watch(library *lib, protocol_library_watch mode, int interval_min);

/* Czy to polecenie biblioteki (library_*, playlist_*). */
bool library_handles(protocol_cmd cmd);

/*
 * Wykonuje polecenie library_*; zasady dla `resp` jak w ipc_server_command_fn
 * (napisy i tablice przez g_malloc/g_strdup, zwalnia wołający). Zwraca
 * LIBRARY_OK także wtedy, gdy odpowiedź jest błędem protokołu.
 */
int library_command(library *lib, const protocol_command *cmd, protocol_response *resp);

/*
 * Uzupełnia elementy wyniku queue_list (od kontrolera: same uri) o tytuł,
 * wykonawcę, album i czas z bazy. Utwory spoza biblioteki i błędy bazy
 * zostawiają null / -1. Bezpieczna wątkowo (bierze db_lock).
 */
void library_fill_queue(library *lib, protocol_response *resp);

/*
 * Postać kanoniczna uri (docs/PROTOCOL.md §3): uri_normalize() z common/uri.h,
 * a na systemie bez rozróżniania wielkości liter pisownia utworu biblioteki,
 * jeśli różni się tylko wielkością liter. `lib` może być NULL (sama składnia).
 * *out: tablica `count` napisów zakończona NULL-em, g_strfreev().
 * LIBRARY_ERR_INVAL: któreś uri ma zły kształt albo ścieżkę względną.
 * Bezpieczna wątkowo (bierze db_lock).
 */
int library_canonical_uris(library *lib, char *const *uris, size_t count, char ***out);

/* Rozmiar miniatury okładki w library_track_meta() (covers.h: 256, 512, 1024). */
#define LIBRARY_META_COVER_SIZE 512

/* Opis utworu dla nakładki systemu (media_link.h). Napisy g_free, NULL = brak. */
typedef struct {
    bool found; /* false: utworu nie ma w bibliotece (reszta pusta) */
    char *title;
    char *artist;
    char *album;
    int64_t duration_ms; /* -1 = nieznany */
    char *cover_path;    /* miniatura LIBRARY_META_COVER_SIZE, tylko gdy plik istnieje */
} library_track_meta_info;

/*
 * Tagi i okładka utworu o danym uri. Utwór spoza biblioteki to LIBRARY_OK
 * z found == false. Bezpieczna wątkowo (bierze db_lock). Zwolnić przez
 * library_track_meta_clear() (także po błędzie).
 */
int library_track_meta(library *lib, const char *uri, library_track_meta_info *out);
void library_track_meta_clear(library_track_meta_info *info);

/* Skan w tle tych katalogów (char*, bez podkatalogów); nie czeka. */
void library_scan_dirs(library *lib, const GPtrArray *dirs);

/* Blokada katalogu miniatur dla innego modułu, który je zapisuje (scanner_covers_lock). */
void library_covers_lock(library *lib, bool lock);

/* Przerywa skan, zamyka bazę i zwalnia. NULL dozwolony. */
void library_free(library *lib);

#endif
