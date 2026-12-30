/*
 * db_read — otwieranie bazy biblioteki do odczytu według docs/DATABASE.md
 * („Jak czytać”): READONLY bez tworzenia pliku, query_only, busy_timeout,
 * sprawdzenie wersji schematu. Jedna implementacja tych reguł dla
 * wszystkich czytelników w common/ (search, library_query).
 */
#ifndef APOLLON_DB_READ_H
#define APOLLON_DB_READ_H

#include <sqlite3.h>

/* Wersja schematu, którą rozumieją czytelnicy (= DB_SCHEMA_VERSION demona). */
#define DB_READ_SCHEMA_VERSION 13

/* Wartości jak SEARCH_* w search.h i LIBRARY_QUERY_* w library_query.h. */
enum {
    DB_READ_OK = 0,
    DB_READ_ERR_INVAL = -1,
    DB_READ_ERR_NOMEM = -2,
    DB_READ_ERR_NO_DB = -3,   /* nie ma pliku bazy (demon jeszcze nie działał) */
    DB_READ_ERR_VERSION = -4, /* inna wersja schematu albo to nie baza apollona */
    DB_READ_ERR_SQL = -5,     /* błąd SQLite (uszkodzony plik, zajęta baza, ...) */
};

#define DB_READ_BUSY_TIMEOUT_MS 5000

/* Otwiera bazę i sprawdza wersję; *out zamknąć sqlite3_close(). */
int db_read_open(const char *path, sqlite3 **out);
/*
 * To samo bez wewnętrznych blokad SQLite (przy pełnym przebiegu tabeli to ok. 15 %
 * czasu): połączenia używa najwyżej jeden wątek naraz, o co dba wywołujący.
 */
int db_read_open_exclusive(const char *path, sqlite3 **out);

/* Kod SQLite → DB_READ_*. */
int db_read_map(int sqlite_rc);

#endif
