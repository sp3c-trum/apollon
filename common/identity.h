/*
 * identity — klucze tożsamości napisów z tagów (docs/DATABASE.md, „Klucz
 * tożsamości”). Jedna implementacja dla demona (artists.key, albums.key) i dla
 * statystyk, które łączą wpisy historii tą samą regułą co biblioteka.
 */
#ifndef APOLLON_IDENTITY_H
#define APOLLON_IDENTITY_H

/*
 * NFKC, casefold, bez białych znaków na brzegach, ciągi białych znaków jako
 * jedna spacja. NULL dla NULL. g_free().
 */
char *identity_key(const char *text);

/*
 * Klucz albumu bez MBID: klucz wykonawcy albumu, U+001F, klucz tytułu. NULL
 * liczy się jak pusty. g_free().
 */
char *identity_album_key(const char *artist_key, const char *title_key);

/*
 * Pierwszy wykonawca pola: tekst sprzed „;” albo sprzed „feat”, „feat.”, „ft.”,
 * „featuring” (osobne słowo, także po nawiasie), bez białych znaków na brzegach.
 * Nie dzieli na „&”, „,”, „/”, „x” ani „i”: to bywają części nazwy (AC/DC).
 * Gdy przed separatorem nic nie ma, całe pole. NULL dla NULL. g_free().
 */
char *identity_primary_artist(const char *artist);

#endif
