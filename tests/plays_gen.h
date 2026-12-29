/*
 * plays_gen — wymyślona historia odsłuchań dla utworów istniejącej bazy
 * (gen_plays i test stats). To samo ziarno i ta sama baza dają te same wpisy.
 *
 * Wzorce: pory dnia inne w dni robocze i w weekend, ulubieni wykonawcy (Zipf)
 * zmieniający się co kwartał, sesje albumowe i mieszane, pominięcia, pauzy,
 * powtarzanie jednego utworu, przerwy bez słuchania, czas letni i zimowy,
 * wyjazdy do innych stref, pliki usunięte z biblioteki, starsze pisownie tagów.
 * Odtworzenia nigdy na siebie nie nachodzą.
 */
#ifndef APOLLON_TESTS_PLAYS_GEN_H
#define APOLLON_TESTS_PLAYS_GEN_H

#include <stdint.h>

#include "db.h"

typedef struct {
    int64_t end; /* koniec historii, s Unix UTC */
    int days;    /* ile dni wstecz */
    int plays;   /* ile wpisów (dokładnie, chyba że zabraknie dni) */
    uint32_t seed;
} plays_gen_options;

/* Dopisuje historię jedną transakcją. 0 = OK, < 0 = błąd (komunikat na stderr). */
int plays_gen_run(db *d, const plays_gen_options *options);

#endif
