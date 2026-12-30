/*
 * tagwriter — wykonuje zlecenia z tabeli tag_writes: zapis przyjętych propozycji do plików
 * (tagwrite.h) albo tylko do biblioteki i cofanie. Część taggera: tworzy go tagger.c,
 * a zlecenia wpisuje do bazy obsługa poleceń.
 *
 * Własny wątek i własne połączenie z bazą, żeby zapis nie czekał na długie rozpoznawanie.
 * Pliki idą po jednym. Zajęty plik czeka i jest próbowany ponownie; samo czekanie nie
 * podtrzymuje demona, a zlecenia przetrwają jego koniec.
 */
#ifndef APOLLON_TAGWRITER_H
#define APOLLON_TAGWRITER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <glib.h>

#include "db.h"
#include "protocol.h"
#include "tagwrite.h"

typedef struct {
    const char *db_path;
    const char *dir; /* oryginały okładek (katalog taggera) */
    /* Z wątku tagwritera; nie mogą blokować (covers_lock czeka na skaner). */
    void (*emit)(void *user, const protocol_event *ev); /* tagger_write_* */
    void (*changed)(void *user);                        /* propozycje się zmieniły */
    void (*busy)(void *user, bool active);
    void (*covers_lock)(void *user, bool lock);
    void (*scan)(void *user, const GPtrArray *dirs); /* char*: katalogi do odczytania */
    void *user;
    int retry_ms; /* <= 0: domyślnie */
} tagwriter_config;

typedef struct tagwriter tagwriter;

/* NULL = nie da się otworzyć bazy. Do tagwriter_start() nic nie robi. */
tagwriter *tagwriter_new(const tagwriter_config *config);

/* Porządki po przerwanym demonie i zlecenia, które czekały. NULL wolno wszędzie. */
void tagwriter_start(tagwriter *w);

/* Ustawienie tagger_write_files. */
void tagwriter_set_files(tagwriter *w, bool on);

/* W bazie są nowe zlecenia od użytkownika; `undo`: cofanie, które zawsze ogłasza koniec. */
void tagwriter_wake(tagwriter *w, bool undo);

/* Odtwarzacz mógł zwolnić plik: próba za chwilę, jeśli coś czeka. */
void tagwriter_released(tagwriter *w);

/* Bieżący plik kończy się normalnie, reszta zleceń zapisu wypada. */
void tagwriter_cancel(tagwriter *w);

/* Czy ostatnia zmiana pliku to nasz własny zapis (obserwowanie folderów). */
bool tagwriter_owns(tagwriter *w, const char *path);

void tagwriter_stop(tagwriter *w);
void tagwriter_free(tagwriter *w);

/* Miniatury i wiersz okładki; 0 = się nie dało. Pod covers_lock i blokadą połączenia `d`. */
int64_t tagwriter_put_cover(db *d, const char *covers_dir, const void *data, size_t len);

/* Zapis przez plik tymczasowy: przerwany nie zostawia uciętego obrazu. */
bool tagwriter_save_original(const char *dir, const char *path, const void *data, size_t len);

#endif
