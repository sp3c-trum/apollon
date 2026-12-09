/*
 * search — wyszukiwanie utworów w bazie biblioteki (FTS5), tylko do odczytu.
 *
 * Dla każdego programu, który czyta bazę: apollonctl, GUI. Pisze do niej
 * wyłącznie apollond (docs/DATABASE.md); search_fold() jest wspólne dla
 * obu stron: demon indeksuje tekst złożony tą funkcją, a zapytanie składa
 * frazę tak samo. Zmiana reguł składania wymaga migracji, która przelicza
 * kolumny tracks.search_*.
 *
 * Uchwyt search nie jest bezpieczny dla wątków: jeden na wątek.
 */
#ifndef APOLLON_SEARCH_H
#define APOLLON_SEARCH_H

#include <stddef.h>
#include <stdint.h>

/* Wersja schematu bazy, którą rozumie ten moduł (= DB_SCHEMA_VERSION demona). */
#define SEARCH_SCHEMA_VERSION 4

enum {
    SEARCH_OK = 0,
    SEARCH_ERR_INVAL = -1,   /* błędny argument */
    SEARCH_ERR_NOMEM = -2,   /* brak pamięci */
    SEARCH_ERR_NO_DB = -3,   /* nie ma pliku bazy (demon jeszcze nie działał) */
    SEARCH_ERR_VERSION = -4, /* baza w innej wersji schematu */
    SEARCH_ERR_SQL = -5,     /* błąd SQLite (uszkodzony plik, zajęta baza, ...) */
};

typedef enum {
    SEARCH_ORDER_RANK,  /* trafność (bm25: tytuł > wykonawca > album) */
    SEARCH_ORDER_ALBUM, /* wykonawca albumu, rok, album, płyta, ścieżka, plik */
} search_order;

typedef struct {
    int64_t id;
    char *uri;
    char *path;
    char *title;           /* może być NULL */
    char *artist;          /* może być NULL */
    char *album;           /* może być NULL */
    int64_t duration_ms;   /* 0 = nieznany */
    int disc_no, track_no; /* 0 = brak */
} search_hit;

typedef struct search search;

/*
 * Tekst do indeksu i zapytań: bez znaków diakrytycznych (także ł → l, ß → ss),
 * małymi literami, wszystko poza literami i cyframi jako pojedyncze odstępy.
 * "Zażółć gęślą jaźń" → "zazolc gesla jazn". NULL → NULL. g_free().
 */
char *search_fold(const char *text);

/*
 * Domyślna ścieżka bazy, ta sama co w demonie: zmienna APOLLON_DB, a bez niej
 * <katalog stanu użytkownika>/apollon/library.db (%LOCALAPPDATA% na Windowsie).
 * g_free().
 */
char *search_default_db_path(void);

/*
 * Otwiera bazę tylko do odczytu (nigdy jej nie tworzy) i sprawdza wersję
 * schematu. Zamknąć przez search_close().
 */
int search_open(const char *db_path, search **out);

/*
 * Utwory pasujące do frazy: każde słowo jako prefiks, wszystkie wymagane,
 * w dowolnej kolumnie (tytuł, wykonawca, album). Zbiór wyników to `limit`
 * (> 0) najtrafniejszych niezależnie od `order`, który ustala tylko ich
 * kolejność. Fraza bez słów daje 0 wyników. Wyniki: search_hits_free().
 */
int search_query(search *s, const char *phrase, int limit, search_order order, search_hit **hits,
                 size_t *count);

/* NULL wolno. */
void search_hits_free(search_hit *hits, size_t count);

/* Stan biblioteki do paska bocznego GUI (jedna migawka bazy). */
typedef struct {
    int64_t folders;    /* liczba folderów biblioteki */
    char *first_folder; /* ścieżka folderu dodanego najwcześniej; NULL, gdy nie ma */
    int64_t tracks;     /* liczba utworów */
    int64_t scanned_at; /* najnowszy koniec pełnego skanu (s, UTC); 0 = żaden */
} search_summary_info;

/* Wypełnia *out (zwolnić search_summary_clear()). */
int search_summary(search *s, search_summary_info *out);
void search_summary_clear(search_summary_info *info); /* NULL wolno */

/* NULL wolno. */
void search_close(search *s);

/* Opis kodu błędu po polsku. */
const char *search_error_text(int rc);

#endif
