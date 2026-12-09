/*
 * Wnętrze modułu db dla testów: migracje na żądanie i surowe połączenie.
 * Poza db.c i tests/ nie dołączać.
 */
#ifndef APOLLON_DB_INTERNAL_H
#define APOLLON_DB_INTERNAL_H

#include <stddef.h>

#include <sqlite3.h>

#include "db.h"

typedef struct {
    int version;     /* kolejne liczby od 1 */
    const char *sql; /* jedna lub wiele instrukcji */
} db_migration;

/* Migracje wbudowane; ostatnia ma wersję DB_SCHEMA_VERSION. */
extern const db_migration db_migrations[];
extern const size_t db_migration_count;

/* Otwiera do zapisu (katalog, plik, pragmy) bez wykonywania migracji. */
int db_open_unmigrated(const char *path, db **out);

/*
 * Wykonuje po kolei migracje z `list` o wersjach wyższych niż bieżąca i nie
 * wyższych niż `target`. Każda w osobnej transakcji BEGIN IMMEDIATE razem
 * z wpisem do schema_version; błąd cofa tylko tę jedną migrację i przerywa.
 * Wersja w pliku wyższa niż najwyższa w `list` daje DB_ERR_VERSION bez zmian.
 */
int db_migrate(db *d, const db_migration *list, size_t count, int target);

/* Surowe połączenie SQLite (tylko testy). */
sqlite3 *db_handle(db *d);

#endif
