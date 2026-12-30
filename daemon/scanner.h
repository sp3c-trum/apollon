/*
 * scanner — przyrostowy skan biblioteki w osobnym wątku.
 *
 * Przegląda rekurencyjnie foldery z tabeli `folders` (pliki .flac, .mp3 i .opus, bez
 * ukrytych, systemowych i dowiązań). Plik o tej samej ścieżce, czasie
 * modyfikacji i rozmiarze co w bazie jest pomijany bez otwierania; nowy albo
 * zmieniony idzie przez tags_read() i trafia do bazy paczkami w transakcjach.
 * Plik, którego już nie ma, znika z `tracks` — ale tylko po pełnym przeglądzie
 * folderu: odłączony dysk, katalog bez dostępu albo przerwany skan niczego nie
 * usuwają.
 *
 * Oprócz pełnego skanu (scanner_start) jest skan w tle (scanner_start_auto): bez
 * polecenia użytkownika, cały albo tylko wskazanych katalogów. Różni się tym, że
 * nie przerywa trwającego skanu, plik właśnie zapisywany zostawia na później
 * (deferred) i odzywa się dopiero, gdy ma coś do zrobienia.
 *
 * Plik, który zniknął z jednego miejsca i w tym samym skanie pojawił się w innym
 * (ten sam rozmiar, długość i tagi), to przeniesienie: db_tracks_move() zamiast
 * usunięcia i dodania.
 *
 * Skaner ma własne połączenie z bazą (RW) i własny wątek; nie dotyka
 * kontrolera ani odtwarzacza.
 *
 * Blokady: scanner_*() biorą tylko wewnętrzną blokadę skanera, na krótko.
 * Callbacki (report, busy) są wołane z wątku skanera BEZ tej blokady, więc
 * wolno w nich brać blokady wołającego — ale nie takie, które ten trzyma,
 * czekając w scanner_cancel_and_wait() albo scanner_free(), bo to zakleszczy.
 */
#ifndef APOLLON_SCANNER_H
#define APOLLON_SCANNER_H

#include <stdbool.h>
#include <stdint.h>

#include <glib.h>

enum {
    SCANNER_OK = 0,
    SCANNER_ERR_INVAL = -1, /* błędny argument */
    SCANNER_ERR_NOMEM = -2, /* brak pamięci */
    SCANNER_ERR_DB = -3,    /* nie da się otworzyć bazy */
};

#define SCANNER_DEFAULT_PROGRESS_MS 250
#define SCANNER_DEFAULT_BATCH 500
/* Paczka idzie do bazy także wtedy, gdy od poprzedniej minęło tyle ms. */
#define SCANNER_BATCH_MAX_MS 1000

typedef struct {
    int64_t scan_id;
    int64_t total;     /* pliki audio znalezione; 0, dopóki trwa przegląd katalogów */
    int64_t scanned;   /* porównane z bazą */
    int64_t changed;   /* nowe i zmienione, zapisane */
    int64_t removed;   /* zniknięte z dysku, usunięte z bazy */
    int64_t failed;    /* nie dało się odczytać tagów albo zapisać */
    int64_t tags_read; /* wywołania tags_read() (testy: ponowny skan bez zmian = 0) */
    /*
     * Okładki (poza protokołem; testy i dziennik). covers_decoded: zdekodowane
     * obrazy — ten sam obraz w jednym skanie tylko raz. covers_generated:
     * zapisane pliki miniatur. covers_failed: uszkodzone albo nieczytelne
     * obrazy (każdy raz) i błędy zapisu okładki; utwór idzie wtedy bez niej.
     */
    int64_t covers_decoded;
    int64_t covers_generated;
    int64_t covers_failed;
    bool cancelled;
    bool full; /* wszystkie foldery, a nie lista katalogów */
    /* Skan w tle, który ma mało do zrobienia (SCANNER_BACKGROUND_MAX plików). */
    bool background;
} scanner_stats;

/* Skan w tle z większą liczbą zmian klient pokazuje jak zwykły. */
#define SCANNER_BACKGROUND_MAX 200

/* Katalog do sprawdzenia w skanie w tle. */
typedef struct {
    char *dir;      /* bezwzględny, ukośniki /; nie musi już istnieć */
    bool recursive; /* z podkatalogami */
    bool covers;    /* zmienił się plik okładki: czytaj ją od nowa także plikom bez zmian */
} scanner_target;

scanner_target *scanner_target_new(const char *dir, bool recursive, bool covers);
void scanner_target_free(scanner_target *t); /* NULL dozwolony */

/* Przeniesiony plik: stary i nowy uri. */
typedef struct {
    const char *from;
    const char *to;
} scanner_move;

typedef struct {
    const char *db_path;      /* ścieżka bazy (UTF-8); skaner otwiera własne połączenie */
    int progress_interval_ms; /* <= 0: SCANNER_DEFAULT_PROGRESS_MS */
    int batch_size;           /* <= 0: SCANNER_DEFAULT_BATCH */
    /* Katalog miniatur okładek; NULL: covers_dir_for_db(db_path). */
    const char *covers_dir;

    /*
     * Postęp co progress_interval_ms i raz na końcu (finished = true, także
     * po przerwaniu, wtedy s->cancelled). Każdy skan z scanner_start() kończy
     * się dokładnie jednym finished. Może być NULL.
     *
     * Skan w tle nie zgłasza nic, dopóki nie znajdzie zmian; pełny kończy się
     * zawsze finished, a skan listy katalogów, w których nic się nie zmieniło,
     * nie zgłasza się wcale.
     */
    void (*report)(void *user, const scanner_stats *s, bool finished);
    /* Wątek zaczął pracę (true) albo skończył wszystko i czeka (false). Może być NULL. */
    void (*busy)(void *user, bool active);
    /* Przeniesienia właśnie zapisane w bazie. Napisy ważne na czas wywołania. Może być NULL. */
    void (*moved)(void *user, const scanner_move *moves, size_t count);
    /*
     * Skan w tle zostawił te katalogi na później: ktoś zapisuje w nich plik.
     * Wołany przed finished. Dane ważne na czas wywołania. Może być NULL.
     */
    void (*deferred)(void *user, const scanner_target *targets, size_t count);
    void *user;
} scanner_config;

typedef struct scanner scanner;

/*
 * Miniatury poza skanem (własna okładka playlisty): między lock a unlock skaner
 * nie zapisuje ani nie sprząta katalogu okładek, więc plik zapisany przed
 * wierszem w bazie nie zniknie. Skaner bierze tę blokadę poza transakcją;
 * wołający też nie może mieć wtedy otwartej transakcji.
 */
void scanner_covers_lock(scanner *s);
void scanner_covers_unlock(scanner *s);

/* Otwiera połączenie z bazą i uruchamia (bezczynny) wątek. Zwolnić przez scanner_free(). */
int scanner_new(const scanner_config *config, scanner **out);

/*
 * Zleca skan i wraca od razu; *scan_id (może być NULL) dostaje jego numer.
 * Trwający skan jest przerywany (kończy się finished z cancelled) — nowy
 * zaczyna od początku. Skan zlecony, a jeszcze niezaczęty, nie jest
 * dublowany: drugie wywołanie dostaje ten sam numer.
 */
int scanner_start(scanner *s, int64_t *scan_id);

/*
 * Skan w tle: `targets` (scanner_target*, kopiowane) albo — przy `full` —
 * wszystkie foldery; wtedy z `targets` liczą się tylko `covers`. Nie przerywa
 * trwającego skanu, czeka na jego koniec i łączy się z innym czekającym.
 */
int scanner_start_auto(scanner *s, const GPtrArray *targets, bool full);

/*
 * Przerywa trwający i zlecony skan i czeka, aż wątek będzie bezczynny
 * (finished już wysłane). Potem do bazy skaner nic nie pisze, dopóki ktoś
 * nie zawoła scanner_start(). Zwraca true, gdy przerwany był skan w tle: to, co
 * miał sprawdzić, przepadło i wołający może zlecić pełny.
 */
bool scanner_cancel_and_wait(scanner *s);

/* Przerywa skan, kończy wątek i zwalnia. NULL dozwolony. */
void scanner_free(scanner *s);

#endif
