/*
 * proposal_read — propozycje tagów z bazy, tylko do odczytu (docs/DATABASE.md,
 * tag_proposals). Pisze je wyłącznie demon poleceniami tagger_* (docs/PROTOCOL.md).
 * Połączenie daje db_read_open() (db_read.h).
 */
#ifndef APOLLON_PROPOSAL_READ_H
#define APOLLON_PROPOSAL_READ_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <sqlite3.h>

/* tag_proposals.source, .confidence i .decision */
enum { PROPOSAL_SOURCE_NONE, PROPOSAL_SOURCE_ACOUSTID, PROPOSAL_SOURCE_FILENAME };
enum { PROPOSAL_UNRECOGNIZED, PROPOSAL_LOW, PROPOSAL_MEDIUM, PROPOSAL_HIGH };
enum { PROPOSAL_UNDECIDED, PROPOSAL_ACCEPTED, PROPOSAL_REJECTED };
/* Co się dzieje z zapisem tagów tego pliku (tag_writes). */
enum { PROPOSAL_WRITE_NONE, PROPOSAL_WRITE_WAITING, PROPOSAL_WRITE_FAILED };

typedef struct {
    char *artist, *title, *album, *album_artist;          /* NULL = brak */
    int track_no, track_total, disc_no, disc_total, year; /* 0 = brak */
} proposal_fields;

typedef struct {
    int64_t id; /* nowy przy każdym rozpoznaniu tego samego pliku */
    char *uri, *path;
    int source, confidence, decision;
    proposal_fields fields;
    char *cover;      /* hash miniatury; NULL = brak */
    int64_t write_id; /* nowy przy każdym zleceniu zapisu; 0 = nie było */
    int write_state;  /* PROPOSAL_WRITE_* */
    int write_reason; /* protocol_write_reason; 0 = brak */
} proposal_read_item;

typedef struct {
    int64_t untagged;     /* pliki bez tagów, których nikt jeszcze nie rozpoznawał */
    int64_t undecided;    /* propozycje bez decyzji */
    int64_t accepted;     /* przyjęte, jeszcze niezapisane */
    int64_t unrecognized; /* bez propozycji, bo nic nie wyszło, i bez decyzji */
} proposal_read_counts;

/* Kody DB_READ_* (db_read.h). Jedna migawka: lista i liczby pasują do siebie. */
int proposal_read_all(sqlite3 *conn, proposal_read_item **out, size_t *count,
                      proposal_read_counts *counts);
void proposal_read_free(proposal_read_item *items, size_t count);

void proposal_fields_copy(proposal_fields *to, const proposal_fields *from);
void proposal_fields_clear(proposal_fields *f);

#endif
