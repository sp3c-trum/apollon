/*
 * tagger — rozpoznawanie plików bez tagów: odcisk dźwięku → AcoustID → MusicBrainz →
 * Cover Art Archive, a zapasowo nazwa pliku. Wynik to PROPOZYCJA w bazie
 * (tag_proposals). Przyjęte zapisuje do plików tagwriter.h, jedyny, który to robi.
 *
 * Nic nie wychodzi do sieci bez polecenia tagger_identify. Do AcoustID idzie odcisk
 * i długość utworu, do MusicBrainz i Cover Art Archive identyfikatory z AcoustID.
 *
 * Jeden wątek roboczy i własne połączenie z bazą. Polecenia (tagger_command) wolno
 * wołać z wątków klientów; tagger_decide czyta pliki, więc może czekać na dysk.
 */
#ifndef APOLLON_TAGGER_H
#define APOLLON_TAGGER_H

#include <stdbool.h>

#include <glib.h>

#include "protocol.h"

enum {
    TAGGER_OK = 0,
    TAGGER_ERR_INVAL = -1,
    TAGGER_ERR_DB = -2,
};

/* Inny adres serwera (testy); tylko z tymi zmiennymi wolno http. */
#define TAGGER_ACOUSTID_URL_ENV "APOLLON_ACOUSTID_URL"
#define TAGGER_MUSICBRAINZ_URL_ENV "APOLLON_MUSICBRAINZ_URL"
#define TAGGER_COVERART_URL_ENV "APOLLON_COVERART_URL"

typedef struct {
    const char *db_path;
    /* NULL: zmienna środowiska albo prawdziwy serwer. */
    const char *acoustid_url, *musicbrainz_url, *coverart_url;
    const char *dir; /* oryginały okładek; NULL = paths_tagger_dir() */
    /* <= 0: domyślne (odstępy między zapytaniami, limit czasu, pierwsza przerwa po 503). */
    int acoustid_gap_ms, musicbrainz_gap_ms, timeout_ms, retry_ms;

    /*
     * Z wątku taggera albo klienta. emit: untagged_found, tagger_*, proposals_changed;
     * nie może blokować. busy: trwa rozpoznawanie albo zapis. covers_lock: blokada katalogu
     * miniatur (scanner_covers_lock), brana poza transakcją.
     */
    void (*emit)(void *user, const protocol_message *event);
    void (*busy)(void *user, bool active);
    void (*covers_lock)(void *user, bool lock);
    /* Zapisane pliki: katalogi (char*), które skaner ma odczytać. Nie czeka. */
    void (*scan)(void *user, const GPtrArray *dirs);
    void *user;
    int write_retry_ms; /* odstęp prób na zajętym pliku; <= 0: domyślny */
} tagger_config;

typedef struct tagger tagger;

/* Baza musi mieć bieżący schemat (library_new). Od razu sprząta osierocone okładki. */
int tagger_new(const tagger_config *config, tagger **out);

/*
 * Po skanie i usunięciu folderu: usuwa okładki bez propozycji, liczy pliki bez tagów
 * i rozgłasza untagged_found, gdy ich przybyło. Nie czeka. NULL wolno.
 */
void tagger_library_changed(tagger *t);

/*
 * Zaczyna zapisy: porządki po przerwanym demonie i zlecenia, które czekały. Wołać,
 * gdy callbacki mogą już przychodzić. NULL wolno, tak jak w trzech następnych.
 */
void tagger_start(tagger *t);

/* Ustawienie tagger_write_files. */
void tagger_set_write_files(tagger *t, bool on);

/* Zmienił się grający utwór albo stan: plik, na który ktoś czeka, mógł się zwolnić. */
void tagger_file_released(tagger *t);

/* Czy zmiana pliku, którą widzi obserwowanie folderów, to własny zapis. */
bool tagger_owns_change(tagger *t, const char *path);

bool tagger_handles(protocol_cmd cmd);

/* Zasady dla `resp` jak w library_command(). Uri w postaci kanonicznej. */
int tagger_command(tagger *t, const protocol_command *cmd, protocol_response *resp);

/* Przerywa pracę i kończy wątek; polecenia dalej odpowiadają (błędem). NULL wolno. */
void tagger_stop(tagger *t);
void tagger_free(tagger *t);

#endif
