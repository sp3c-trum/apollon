/*
 * Trzy wątki i podział pracy:
 *
 *   sterujący  — woła player_*(); z wątkiem dekodującym rozmawia przez `lock`
 *                i `cond`.
 *   dekodujący — player_thread(): czyta plik, dosypuje do ring buffera,
 *                wykonuje przewijanie i operacje na następnym utworze,
 *                otwiera i zamyka wyjście audio.
 *   audio      — player_render(): wyjmuje próbki z ring buffera. Nie dotyka
 *                `lock`; z resztą łączą go tylko ring buffer i atomiki.
 *
 * Wyjście otwiera i zamyka zawsze wątek dekodujący (output.h wymaga jednego
 * wątku dla obu operacji); start i stop woła ten, kto trzyma `lock`.
 *
 * Gapless. `dec` to utwór, który słychać, `next_dec` — przygotowany następny.
 * Gdy `dec` się skończy, wątek dekodujący zapisuje granicę (ile ramek weszło
 * do bufora od ostatniego wyczyszczenia) i dekoduje dalej z `next_dec`
 * (`feeding_next`). Wątek audio, mijając granicę, przestawia pozycję na nowy
 * utwór i zwiększa licznik przejść; wątek dekodujący, widząc to, „awansuje”
 * `next_dec` na `dec`. Kto pierwszy zdejmie `boundary_pending` (CAS), ten
 * decyduje: wątek audio — przejście nastąpiło; wątek dekodujący (przewinięcie,
 * odwołanie następnego) — przejścia nie będzie.
 *
 * Przejście (pozycja, pozycja końca poprzedniego, licznik) zapisuje się pod
 * licznikiem sekwencji `seq` (nieparzysty = zapis w toku), żeby status nigdy
 * nie pokazał nowej pozycji ze starym utworem.
 */
#include "player.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>

#include "decoder.h"
#include "gain.h"
#include "output.h"
#include "ringbuf.h"

/* Kody błędów pliku przechodzą z dekodera bez tłumaczenia. */
_Static_assert(PLAYER_ERR_INVAL == DECODER_ERR_INVAL, "kody player i decoder muszą się zgadzać");
_Static_assert(PLAYER_ERR_NOMEM == DECODER_ERR_NOMEM, "kody player i decoder muszą się zgadzać");
_Static_assert(PLAYER_ERR_IO == DECODER_ERR_IO, "kody player i decoder muszą się zgadzać");
_Static_assert(PLAYER_ERR_UNSUPPORTED == DECODER_ERR_UNSUPPORTED,
               "kody player i decoder muszą się zgadzać");
_Static_assert(PLAYER_ERR_FORMAT == DECODER_ERR_FORMAT, "kody player i decoder muszą się zgadzać");
_Static_assert(PLAYER_ERR_SEEK == DECODER_ERR_SEEK, "kody player i decoder muszą się zgadzać");

/* Ile ramek dekodujemy jednym wywołaniem. */
#define PLAYER_CHUNK_FRAMES 4096
/* Ring buffer mieści pół sekundy dźwięku: zapas na zacięcia dysku i dekodera. */
#define PLAYER_BUFFER_DIVISOR 2
/* Jak często wątek dekodujący sprawdza, czy zwolniło się miejsce w buforze. */
#define PLAYER_POLL_US 5000
/* Ile czekamy, aż wątek audio wyrzuci stary dźwięk po przewinięciu. */
#define PLAYER_FLUSH_TIMEOUT_US (500 * 1000)
/* Co ile ponawiamy otwarcie wyjścia po utracie urządzenia. */
#define PLAYER_REOPEN_INTERVAL_US (1000 * 1000)

/* Operacje, które wątek sterujący zleca dekodującemu i czeka na wynik. */
typedef enum {
    OP_NONE,
    OP_SEEK,
    OP_CLEAR_NEXT,
    OP_SKIP_TO_NEXT,
    OP_SET_DEVICE,
} player_op;

struct player {
    uint32_t channels; /* stałe przez cały czas życia (warunek dołączenia następnego) */
    ringbuf *ring;
    char *backend;
    float *chunk; /* bufor roboczy wątku dekodującego */

    GThread *thread;
    GMutex lock;
    GCond cond;

    /* --- pod `lock`: wątek sterujący i dekodujący --- */
    decoder *dec;          /* utwór, który słychać (do awansu: ten przed granicą) */
    decoder_format format; /* jego format */
    decoder *
        next_dec; /* przygotowany następny; zmienia go tylko set_next (z NULL) i wątek dekodujący */
    decoder_format next_format;
    bool feeding_next;        /* do bufora idzie już next_dec (granica zapisana) */
    bool next_consumed;       /* przygotowany następny już gra (do player_clear_next) */
    uint64_t promoted_serial; /* ostatnie przejście, po którym next_dec stał się dec */
    int64_t written;          /* ramki zapisane do bufora od ostatniego wyczyszczenia */

    char *device;     /* wybrane urządzenie (id z output.h); NULL = domyślne systemu */
    bool device_lost; /* wybrane zniknęło, gramy na domyślnym */
    output *out;      /* NULL, gdy urządzenie utracone i czekamy na ponowne otwarcie */
    bool ready;       /* wątek dekodujący skończył start (wynik w open_rc) */
    int open_rc;
    bool quit;
    bool want_playing;
    player_op op; /* zlecona operacja; OP_NONE, gdy żadnej */
    int64_t op_target;
    const char *op_device; /* OP_SET_DEVICE: należy do czekającego wołającego */
    int op_rc;
    bool decoder_eof;      /* źródło (dec albo next_dec) skończone, a dalej nic nie ma */
    int decode_error;      /* błąd dekodera; po nim nic więcej nie dosypujemy */
    int output_error;      /* PLAYER_ERR_OUTPUT, gdy wyjście nie działa */
    gint64 next_reopen_at; /* kiedy znów próbować otworzyć wyjście */
    bool output_broken;    /* wyjście nie dało się uruchomić: zamknąć i otworzyć od nowa */

    /* --- atomiki: wspólne z wątkiem audio --- */
    atomic_bool flush_req;        /* dekodujący prosi audio o wyrzucenie bufora */
    atomic_bool flush_advance;    /* ...i o przejście do następnego utworu przy okazji */
    _Atomic int64_t flush_pos;    /* pozycja, od której liczyć po wyrzuceniu */
    _Atomic int64_t position;     /* ramki oddane wyjściu, licząc od początku utworu */
    atomic_bool source_done;      /* do bufora nie trafi już nic więcej */
    atomic_bool ended;            /* bufor opróżniony po source_done: utwór dograł */
    _Atomic uint64_t underruns;   /* zabrakło próbek, choć utwór trwa */
    atomic_bool refilling;        /* bufor świeżo pusty (start, przewinięcie): to nie underrun */
    _Atomic float gain_target;    /* wzmocnienie ustawione przez player_set_volume() */
    atomic_bool boundary_pending; /* w buforze jest granica utworów */
    _Atomic int64_t boundary_at;  /* ...po tylu ramkach od wyczyszczenia */
    _Atomic int64_t read_total;   /* ramki wyjęte z bufora od wyczyszczenia */
    _Atomic uint64_t seq;         /* 2 * liczba przejść; nieparzysty = przejście w toku */
    _Atomic int64_t previous_end; /* pozycja końca poprzedniego utworu */

    /* --- tylko wątek audio (ustawiane przed startem) --- */
    float gain_current; /* wzmocnienie ostatniej oddanej ramki; < 0 = jeszcze nic nie oddano */
    player_tap_fn tap;
    void *tap_user;
};

/*
 * Przejście do następnego utworu: pozycja końca poprzedniego i nowa pozycja.
 * Pisze wątek audio albo — gdy wyjście stoi — dekodujący; nigdy oba naraz.
 */
static void player_mark_transition(player *p, int64_t previous_end, int64_t position)
{
    atomic_fetch_add(&p->seq, 1);
    atomic_store(&p->previous_end, previous_end);
    atomic_store(&p->position, position);
    atomic_fetch_add(&p->seq, 1);
}

/* Liczba zakończonych przejść (przejście w toku jeszcze się nie liczy). */
static uint64_t player_serial(player *p)
{
    return atomic_load(&p->seq) >> 1;
}

/*
 * Wątek audio. Zero malloc, zero locków, zero I/O: tylko ring buffer i atomiki.
 */
static void player_render(void *user, float *out, size_t frames)
{
    player *p = user;
    const size_t channels = p->channels;
    const size_t want = frames * channels;

    if (atomic_load(&p->flush_req)) {
        /* Po przewinięciu: stary dźwięk won, licznik pozycji od nowego miejsca. */
        ringbuf_clear(p->ring);
        atomic_store(&p->read_total, 0);
        if (atomic_load(&p->flush_advance)) {
            player_mark_transition(p, atomic_load(&p->position), atomic_load(&p->flush_pos));
            atomic_store(&p->flush_advance, false);
        } else {
            atomic_store(&p->position, atomic_load(&p->flush_pos));
        }
        atomic_store(&p->flush_req, false);
        memset(out, 0, want * sizeof(float));
        if (p->tap != NULL)
            p->tap(p->tap_user, out, frames);
        return;
    }

    /*
     * source_done czytamy PRZED buforem: jeśli było ustawione, nic nowego już
     * nie dojdzie, więc niepełny odczyt naprawdę oznacza koniec utworu.
     */
    const bool done = atomic_load(&p->source_done);
    const size_t got = ringbuf_read(p->ring, out, want);

    if (got < want) {
        memset(out + got, 0, (want - got) * sizeof(float));
        /*
         * Drugi odczyt source_done: końcówka utworu mogła dojść między pierwszym
         * odczytem a wyjęciem próbek — to nadal nie jest brak danych.
         */
        if (done)
            atomic_store(&p->ended, true);
        else if (!atomic_load(&p->source_done) && !atomic_load(&p->refilling))
            atomic_fetch_add(&p->underruns, 1);
    }

    /* Zmiana głośności rozłożona na ten bufor; pierwszy bufor od razu z docelową. */
    const float target = atomic_load(&p->gain_target);
    const float from = p->gain_current < 0.0f ? target : p->gain_current;
    gain_apply_ramp(out, got / channels, channels, from, target);
    p->gain_current = target;

    if (p->tap != NULL)
        p->tap(p->tap_user, out, frames);

    const int64_t got_frames = (int64_t)(got / channels);
    const int64_t before = atomic_load(&p->read_total);
    const int64_t after = before + got_frames;
    atomic_store(&p->read_total, after);

    /* Granica utworów w tym buforze: od niej liczy się już następny. */
    if (atomic_load(&p->boundary_pending)) {
        const int64_t boundary = atomic_load(&p->boundary_at);
        bool expected = true;
        if (after > boundary &&
            atomic_compare_exchange_strong(&p->boundary_pending, &expected, false)) {
            const int64_t end = atomic_load(&p->position) + (boundary - before);
            player_mark_transition(p, end, after - boundary);
            return;
        }
    }
    atomic_fetch_add(&p->position, got_frames);
}

static int player_map_output_error(int rc)
{
    switch (rc) {
    case OUTPUT_OK:
        return PLAYER_OK;
    case OUTPUT_ERR_NOMEM:
        return PLAYER_ERR_NOMEM;
    case OUTPUT_ERR_UNSUPPORTED:
        return PLAYER_ERR_UNSUPPORTED;
    case OUTPUT_ERR_NO_DEVICE:
        return PLAYER_ERR_NO_DEVICE;
    default:
        return PLAYER_ERR_OUTPUT;
    }
}

/* Wątek dekodujący, `lock` trzymany. Otwiera dokładnie `device` (NULL = domyślne). */
static int player_open_device(player *p, const char *device)
{
    const output_config config = {
        .backend = p->backend,
        .device = device,
        .sample_rate = p->format.sample_rate,
        .channels = p->channels,
        .render = player_render,
        .user = p,
    };

    int rc = output_open(&config, &p->out);
    if (rc == OUTPUT_OK && p->want_playing) {
        rc = output_start(p->out);
        if (rc != OUTPUT_OK) {
            output_close(p->out);
            p->out = NULL;
        }
    }
    return player_map_output_error(rc);
}

/*
 * Wątek dekodujący, `lock` trzymany. Wybranego urządzenia nie ma w systemie:
 * przechodzimy na domyślne i już przy nim zostajemy, choćby tamto wróciło.
 * Urządzenie, które jest, ale się nie otwiera, to zwykły błąd (ponawiany).
 */
static int player_open_output(player *p)
{
    int rc = player_open_device(p, p->device);
    if (rc == PLAYER_ERR_NO_DEVICE) {
        g_clear_pointer(&p->device, g_free);
        p->device_lost = true;
        rc = player_open_device(p, NULL);
    }
    return rc;
}

/*
 * Wątek dekodujący, `lock` trzymany. Zmienia urządzenie: bufor i pozycja
 * zostają, więc dźwięk rusza dalej od tego samego miejsca. Gdy nowe się nie
 * otwiera, wraca poprzednie.
 */
static int player_do_set_device(player *p, const char *device)
{
    output_close(p->out);
    p->out = NULL;
    p->output_broken = false;
    const int rc = player_open_device(p, device);
    if (rc != PLAYER_OK) {
        p->next_reopen_at = 0; /* player_watch_output() otworzy poprzednie */
        p->output_error = PLAYER_ERR_OUTPUT;
        return rc;
    }
    g_free(p->device);
    p->device = g_strdup(device);
    p->device_lost = false;
    p->output_error = PLAYER_OK;
    return PLAYER_OK;
}

/*
 * Wątek dekodujący, `lock` trzymany. Urządzenie, które padło (odłączona karta,
 * zmiana formatu w ustawieniach systemu), zamykamy i co chwilę próbujemy
 * otworzyć od nowa; zbuforowany dźwięk i pozycja zostają.
 */
static void player_watch_output(player *p)
{
    if (p->out != NULL && (p->output_broken || output_is_lost(p->out))) {
        output_close(p->out);
        p->out = NULL;
        p->output_broken = false;
        p->output_error = PLAYER_ERR_OUTPUT;
        p->next_reopen_at = 0;
    }

    if (p->out == NULL && g_get_monotonic_time() >= p->next_reopen_at) {
        if (player_open_output(p) == PLAYER_OK)
            p->output_error = PLAYER_OK;
        else
            p->next_reopen_at = g_get_monotonic_time() + PLAYER_REOPEN_INTERVAL_US;
    }
}

/* Czyszczenie bufora przez samego wątek dekodujący (wątek audio nie działa). */
static void player_flush_here(player *p, int64_t pos, bool advance)
{
    ringbuf_clear(p->ring);
    atomic_store(&p->read_total, 0);
    if (advance)
        player_mark_transition(p, atomic_load(&p->position), pos);
    else
        atomic_store(&p->position, pos);
}

/*
 * Wątek dekodujący, `lock` trzymany. Wyrzuca dźwięk z bufora i ustawia licznik
 * pozycji na `pos`; z `advance` — liczy to jako przejście do następnego utworu.
 *
 * Bufor wolno czyścić tylko od strony konsumenta. Gdy wyjście gra, robi to
 * wątek audio na naszą prośbę (flush_req). Gdy stoi, wątku audio nie ma
 * (output_stop to gwarantuje), więc czyścimy sami.
 */
static void player_flush(player *p, int64_t pos, bool advance)
{
    p->written = 0;
    atomic_store(&p->flush_pos, pos);

    if (p->out != NULL && p->want_playing) {
        atomic_store(&p->flush_advance, advance);
        atomic_store(&p->flush_req, true);
        const gint64 deadline = g_get_monotonic_time() + PLAYER_FLUSH_TIMEOUT_US;
        while (atomic_load(&p->flush_req) && g_get_monotonic_time() < deadline)
            g_usleep(500);
        if (!atomic_load(&p->flush_req))
            return;

        /* Wątek audio nie odpowiada (urządzenie stoi): zatrzymujemy i czyścimy sami. */
        output_stop(p->out);
        atomic_store(&p->flush_req, false);
        atomic_store(&p->flush_advance, false);
        player_flush_here(p, pos, advance);
        if (output_start(p->out) != OUTPUT_OK)
            p->output_broken = true; /* player_watch_output() otworzy je od nowa */
        return;
    }

    player_flush_here(p, pos, advance);
}

/* Wątek dekodujący, `lock` trzymany: po przejściu następny staje się bieżącym. */
static void player_promote(player *p)
{
    const uint64_t serial = player_serial(p);
    if (serial == p->promoted_serial || p->next_dec == NULL)
        return;

    decoder_close(p->dec);
    p->dec = p->next_dec;
    p->format = p->next_format;
    p->next_dec = NULL;
    p->feeding_next = false;
    p->next_consumed = true;
    p->promoted_serial = serial;
}

/*
 * Wątek dekodujący, `lock` trzymany, `feeding_next`. Zdejmuje granicę z bufora,
 * zanim minie ją wątek audio. Zwraca false, gdy ten był pierwszy — wtedy
 * przejście nastąpiło i po powrocie jest już obsłużone (awans).
 */
static bool player_cancel_boundary(player *p)
{
    bool expected = true;
    if (atomic_compare_exchange_strong(&p->boundary_pending, &expected, false))
        return true;

    /* Wątek audio właśnie przechodzi: kończy w mikrosekundach. */
    while (player_serial(p) == p->promoted_serial)
        g_thread_yield();
    player_promote(p);
    return false;
}

/* Wątek dekodujący, `lock` trzymany. Od teraz do bufora idzie nowy dźwięk. */
static void player_restart_source(player *p)
{
    atomic_store(&p->source_done, false);
    p->decoder_eof = false;
    p->decode_error = 0;
    atomic_store(&p->refilling, true);
}

/* Wątek dekodujący, `lock` trzymany. Przewija `dec`, czyli utwór, który słychać. */
static int player_seek_current(player *p, int64_t frame)
{
    if (p->feeding_next && player_cancel_boundary(p)) {
        /* Początek następnego jest już w buforze: odtąd od nowa. */
        p->feeding_next = false;
        if (decoder_seek(p->next_dec, 0) != DECODER_OK) {
            decoder_close(p->next_dec);
            p->next_dec = NULL;
        }
    }

    const int rc = decoder_seek(p->dec, frame);

    /* Zły argument: dekoder nietknięty, gramy dalej jak gdyby nigdy nic. */
    if (rc == DECODER_ERR_INVAL)
        return rc;

    player_restart_source(p);
    if (rc < 0) {
        /* Pozycja w pliku jest nieokreślona: nie ma czego dalej dekodować. */
        p->decode_error = rc;
        atomic_store(&p->source_done, true);
    }

    player_flush(p, frame, false);
    atomic_store(&p->ended, false);
    return rc;
}

/* Wątek dekodujący, `lock` trzymany. */
static int player_do_clear_next(player *p)
{
    if (p->next_dec == NULL)
        return p->next_consumed ? PLAYER_ERR_NEXT : PLAYER_OK;

    if (p->feeding_next) {
        if (!player_cancel_boundary(p))
            return PLAYER_ERR_NEXT;
        /* Bufor ma już początek następnego: wracamy do miejsca, które słychać. */
        p->feeding_next = false;
        int64_t pos = atomic_load(&p->position);
        if (p->format.total_frames >= 0 && pos > p->format.total_frames)
            pos = p->format.total_frames;
        player_seek_current(p, pos);
    }

    decoder_close(p->next_dec);
    p->next_dec = NULL;
    p->next_consumed = false;
    return PLAYER_OK;
}

/* Wątek dekodujący, `lock` trzymany. */
static int player_do_skip_to_next(player *p)
{
    if (p->next_dec == NULL)
        return PLAYER_ERR_NEXT;

    if (p->feeding_next) {
        if (!player_cancel_boundary(p))
            return PLAYER_ERR_NEXT;
        const int rc = decoder_seek(p->next_dec, 0);
        if (rc != DECODER_OK) {
            p->feeding_next = false;
            decoder_close(p->next_dec);
            p->next_dec = NULL;
            return rc;
        }
    }

    /* Od teraz dekodujemy następny; przejście liczy wyczyszczenie bufora. */
    p->feeding_next = true;
    player_restart_source(p);
    player_flush(p, 0, true);
    atomic_store(&p->ended, false);
    player_promote(p);
    return PLAYER_OK;
}

static void player_do_op(player *p)
{
    player_promote(p);
    switch (p->op) {
    case OP_SEEK:
        p->op_rc = player_seek_current(p, p->op_target);
        break;
    case OP_CLEAR_NEXT:
        p->op_rc = player_do_clear_next(p);
        break;
    case OP_SKIP_TO_NEXT:
        p->op_rc = player_do_skip_to_next(p);
        break;
    case OP_SET_DEVICE:
        p->op_rc = player_do_set_device(p, p->op_device);
        break;
    default:
        p->op_rc = PLAYER_OK;
        break;
    }
    p->op = OP_NONE;
    g_cond_broadcast(&p->cond);
}

/* Wątek dekodujący, `lock` trzymany: bieżące źródło dekodowania się skończyło. */
static void player_source_ended(player *p)
{
    if (!p->feeding_next && p->next_dec != NULL) {
        /* Gapless: granica w buforze, dalej dekodujemy następny utwór. */
        atomic_store(&p->boundary_at, p->written);
        atomic_store(&p->boundary_pending, true);
        p->feeding_next = true;
        return;
    }
    p->decoder_eof = true;
    atomic_store(&p->source_done, true);
}

static gpointer player_thread(gpointer data)
{
    player *p = data;
    const size_t channels = p->channels;

    g_mutex_lock(&p->lock);
    p->open_rc = player_open_output(p);
    p->ready = true;
    g_cond_broadcast(&p->cond);
    if (p->open_rc != PLAYER_OK) {
        g_mutex_unlock(&p->lock);
        return NULL;
    }

    while (!p->quit) {
        if (p->op != OP_NONE) {
            player_do_op(p);
            continue;
        }

        player_promote(p);
        player_watch_output(p);

        /*
         * Nie ma co dekodować albo bufor pełny: czekamy. Z limitem czasu, bo
         * wątek audio zwalnia miejsce bez budzenia nas (nie wolno mu ruszać
         * cond), a utratę urządzenia i przejście utworów też trzeba zauważyć.
         */
        const bool idle = p->decoder_eof || p->decode_error != 0;
        const size_t space = ringbuf_available_write(p->ring) / channels;
        if (idle || space < PLAYER_CHUNK_FRAMES) {
            const gint64 wait = idle ? 20 * PLAYER_POLL_US : PLAYER_POLL_US;
            g_cond_wait_until(&p->cond, &p->lock, g_get_monotonic_time() + wait);
            continue;
        }

        /*
         * Dekodowanie (I/O) poza blokadą, żeby nie wstrzymywać wątku sterującego.
         * Źródło zmienia tylko ten wątek, więc wskaźnik pozostaje ważny.
         */
        decoder *source = p->feeding_next ? p->next_dec : p->dec;
        g_mutex_unlock(&p->lock);
        size_t got = 0;
        const int rc = decoder_read(source, p->chunk, PLAYER_CHUNK_FRAMES, &got);
        g_mutex_lock(&p->lock);

        /*
         * Kawałek trafia do bufora nawet wtedy, gdy w międzyczasie przyszło
         * zlecenie: wykona się zaraz potem, a jeśli czyści bufor, wyrzuci go
         * razem z resztą. Wyrzucanie tutaj gubiłoby dźwięk przy zleceniach,
         * które kończą się niczym (np. przeskok bez przygotowanego następnego).
         */
        if (p->quit)
            continue;

        /* Miejsce było sprawdzone, a tylko my piszemy, więc zapis mieści się w całości. */
        ringbuf_write(p->ring, p->chunk, got * channels);
        p->written += (int64_t)got;
        atomic_store(&p->refilling, false);

        if (rc < 0) {
            p->decode_error = rc;
            atomic_store(&p->source_done, true);
        } else if (got < PLAYER_CHUNK_FRAMES) {
            player_source_ended(p);
        }
    }

    output_close(p->out);
    p->out = NULL;
    g_mutex_unlock(&p->lock);
    return NULL;
}

int player_open(const char *path, const char *output_backend, player **out)
{
    return player_open_on(path, output_backend, NULL, out);
}

int player_open_on(const char *path, const char *output_backend, const char *device, player **out)
{
    if (out == NULL)
        return PLAYER_ERR_INVAL;
    *out = NULL;
    if (path == NULL)
        return PLAYER_ERR_INVAL;

    player *p = calloc(1, sizeof(*p));
    if (p == NULL)
        return PLAYER_ERR_NOMEM;
    g_mutex_init(&p->lock);
    g_cond_init(&p->cond);
    atomic_init(&p->flush_req, false);
    atomic_init(&p->flush_advance, false);
    atomic_init(&p->flush_pos, 0);
    atomic_init(&p->position, 0);
    atomic_init(&p->source_done, false);
    atomic_init(&p->ended, false);
    atomic_init(&p->underruns, 0);
    atomic_init(&p->refilling, true);
    atomic_init(&p->gain_target, 1.0f);
    atomic_init(&p->boundary_pending, false);
    atomic_init(&p->boundary_at, 0);
    atomic_init(&p->read_total, 0);
    atomic_init(&p->seq, 0);
    atomic_init(&p->previous_end, 0);
    p->gain_current = -1.0f;

    int rc = decoder_open(path, &p->dec);
    if (rc < 0) {
        player_close(p);
        return rc;
    }
    p->format = *decoder_get_format(p->dec);
    p->channels = p->format.channels;

    const size_t samples_per_second = (size_t)p->format.sample_rate * p->channels;
    size_t capacity = samples_per_second / PLAYER_BUFFER_DIVISOR;
    const size_t min_capacity = (size_t)4 * PLAYER_CHUNK_FRAMES * p->channels;
    if (capacity < min_capacity)
        capacity = min_capacity;

    p->backend = output_backend != NULL ? g_strdup(output_backend) : NULL;
    p->device = g_strdup(device);
    p->chunk = malloc((size_t)PLAYER_CHUNK_FRAMES * p->channels * sizeof(float));
    if (p->chunk == NULL || ringbuf_new(capacity, &p->ring) != RINGBUF_OK) {
        player_close(p);
        return PLAYER_ERR_NOMEM;
    }

    /* Wątek dekodujący sam otwiera wyjście; czekamy na wynik. */
    p->thread = g_thread_try_new("apollon-dekoder", player_thread, p, NULL);
    if (p->thread == NULL) {
        player_close(p);
        return PLAYER_ERR_NOMEM;
    }
    g_mutex_lock(&p->lock);
    while (!p->ready)
        g_cond_wait(&p->cond, &p->lock);
    rc = p->open_rc;
    g_mutex_unlock(&p->lock);

    if (rc != PLAYER_OK) {
        player_close(p);
        return rc;
    }

    *out = p;
    return PLAYER_OK;
}

void player_close(player *p)
{
    if (p == NULL)
        return;

    if (p->thread != NULL) {
        g_mutex_lock(&p->lock);
        p->quit = true;
        g_cond_broadcast(&p->cond);
        g_mutex_unlock(&p->lock);
        g_thread_join(p->thread); /* wątek zamyka wyjście przed końcem */
    }

    decoder_close(p->dec);
    decoder_close(p->next_dec);
    ringbuf_free(p->ring);
    free(p->chunk);
    g_free(p->backend);
    g_free(p->device);
    g_cond_clear(&p->cond);
    g_mutex_clear(&p->lock);
    free(p);
}

int player_play(player *p)
{
    if (p == NULL)
        return PLAYER_ERR_INVAL;

    g_mutex_lock(&p->lock);
    p->want_playing = true;
    int rc = PLAYER_OK;
    if (p->out != NULL) {
        rc = player_map_output_error(output_start(p->out));
        if (rc != PLAYER_OK) {
            /* Wątek dekodujący zamknie to wyjście i otworzy nowe; ruszy samo. */
            p->output_broken = true;
            g_cond_broadcast(&p->cond);
        }
    } else {
        rc = PLAYER_ERR_OUTPUT; /* urządzenie utracone; ruszy samo po ponownym otwarciu */
    }
    g_mutex_unlock(&p->lock);
    return rc;
}

int player_pause(player *p)
{
    if (p == NULL)
        return PLAYER_ERR_INVAL;

    g_mutex_lock(&p->lock);
    p->want_playing = false;
    int rc = PLAYER_OK;
    if (p->out != NULL)
        rc = player_map_output_error(output_stop(p->out));
    g_mutex_unlock(&p->lock);
    return rc;
}

/* `lock` trzymany. Format utworu, który słychać (przed awansem: następnego). */
static const decoder_format *player_audible_format(player *p, uint64_t serial)
{
    return serial != p->promoted_serial && p->next_dec != NULL ? &p->next_format : &p->format;
}

/* Zleca operację wątkowi dekodującemu i czeka na wynik. `lock` trzymany. */
static int player_run_op(player *p, player_op op, int64_t target)
{
    p->op = op;
    p->op_target = target;
    g_cond_broadcast(&p->cond);
    while (p->op != OP_NONE)
        g_cond_wait(&p->cond, &p->lock);
    return p->op_rc;
}

int player_seek(player *p, int64_t frame)
{
    if (p == NULL)
        return PLAYER_ERR_INVAL;

    g_mutex_lock(&p->lock);
    while (p->op != OP_NONE)
        g_cond_wait(&p->cond, &p->lock);

    /* Złe żądanie odrzucamy od razu, bez budzenia wątku dekodującego. */
    const decoder_format *fmt = player_audible_format(p, player_serial(p));
    int rc = PLAYER_OK;
    if (frame < 0 || (fmt->total_frames >= 0 && frame > fmt->total_frames))
        rc = PLAYER_ERR_INVAL;
    else if (!fmt->seekable)
        rc = PLAYER_ERR_SEEK;
    if (rc == PLAYER_OK)
        rc = player_run_op(p, OP_SEEK, frame);
    g_mutex_unlock(&p->lock);
    return rc;
}

int player_set_next(player *p, const char *path)
{
    if (p == NULL || path == NULL)
        return PLAYER_ERR_INVAL;

    /* Otwarcie (I/O, czasem przegląd całego pliku) poza blokadą. */
    decoder *d = NULL;
    const int rc = decoder_open(path, &d);
    if (rc < 0)
        return rc;
    const decoder_format *fmt = decoder_get_format(d);

    g_mutex_lock(&p->lock);
    /*
     * Gdy źródło już się skończyło bez następnego, wątek audio mógł zgłosić
     * koniec utworu: tego nie da się odwołać, więc następny przejdzie zwyczajnie.
     */
    const bool accepted = fmt->sample_rate == p->format.sample_rate &&
                          fmt->channels == p->channels && p->next_dec == NULL &&
                          !atomic_load(&p->source_done) && p->decode_error == 0;
    if (accepted) {
        p->next_dec = d;
        p->next_format = *fmt;
        p->next_consumed = false;
    }
    g_mutex_unlock(&p->lock);

    if (!accepted) {
        decoder_close(d);
        return PLAYER_ERR_NEXT;
    }
    return PLAYER_OK;
}

int player_clear_next(player *p)
{
    if (p == NULL)
        return PLAYER_ERR_INVAL;

    g_mutex_lock(&p->lock);
    while (p->op != OP_NONE)
        g_cond_wait(&p->cond, &p->lock);
    const int rc = player_run_op(p, OP_CLEAR_NEXT, 0);
    g_mutex_unlock(&p->lock);
    return rc;
}

int player_skip_to_next(player *p)
{
    if (p == NULL)
        return PLAYER_ERR_INVAL;

    g_mutex_lock(&p->lock);
    while (p->op != OP_NONE)
        g_cond_wait(&p->cond, &p->lock);
    const int rc = player_run_op(p, OP_SKIP_TO_NEXT, 0);
    g_mutex_unlock(&p->lock);
    return rc;
}

int player_set_device(player *p, const char *device)
{
    if (p == NULL)
        return PLAYER_ERR_INVAL;

    g_mutex_lock(&p->lock);
    while (p->op != OP_NONE)
        g_cond_wait(&p->cond, &p->lock);
    p->op_device = device;
    const int rc = player_run_op(p, OP_SET_DEVICE, 0);
    p->op_device = NULL;
    g_mutex_unlock(&p->lock);
    return rc;
}

void player_set_tap(player *p, player_tap_fn fn, void *user)
{
    if (p == NULL)
        return;
    g_mutex_lock(&p->lock);
    p->tap = fn;
    p->tap_user = user;
    g_mutex_unlock(&p->lock);
}

int player_set_volume(player *p, float gain)
{
    /* Zapis w tej postaci odrzuca też NaN. */
    if (p == NULL || !(gain >= 0.0f && gain <= 1.0f))
        return PLAYER_ERR_INVAL;
    atomic_store(&p->gain_target, gain);
    return PLAYER_OK;
}

const char *player_error_text(int code)
{
    switch (code) {
    case PLAYER_OK:
        return "bez błędu";
    case PLAYER_ERR_INVAL:
        return "błędny argument";
    case PLAYER_ERR_NOMEM:
        return "brak pamięci";
    case PLAYER_ERR_IO:
        return "nie da się otworzyć albo odczytać pliku";
    case PLAYER_ERR_UNSUPPORTED:
        return "nieobsługiwany format pliku albo wyjścia";
    case PLAYER_ERR_FORMAT:
        return "plik jest uszkodzony";
    case PLAYER_ERR_SEEK:
        return "przewijanie się nie udało";
    case PLAYER_ERR_OUTPUT:
        return "wyjście audio nie działa";
    case PLAYER_ERR_NEXT:
        return "następnego utworu nie da się dołączyć bez przerwy";
    case PLAYER_ERR_NO_DEVICE:
        return "wybranego urządzenia nie ma w systemie";
    default:
        return "nieznany błąd";
    }
}

int player_get_status(player *p, player_status *status)
{
    if (p == NULL || status == NULL)
        return PLAYER_ERR_INVAL;

    /*
     * `ended` przed blokadą: jeśli już jest ustawione, to błąd dekodera, który
     * do tego doprowadził, na pewno zdążył się zapisać i zobaczymy go niżej.
     */
    const bool ended = atomic_load(&p->ended);

    g_mutex_lock(&p->lock);
    const bool want_playing = p->want_playing;
    const int decode_error = p->decode_error;
    const int output_error = p->output_error;
    status->device_lost = p->device_lost;

    /* Pozycja i licznik przejść z jednej chwili (pod licznikiem sekwencji). */
    uint64_t seq;
    int64_t position;
    int64_t previous_end;
    for (;;) {
        seq = atomic_load(&p->seq);
        if (seq & 1u) {
            g_thread_yield();
            continue;
        }
        position = atomic_load(&p->position);
        previous_end = atomic_load(&p->previous_end);
        if (atomic_load(&p->seq) == seq)
            break;
    }
    /* Awans wymaga `lock`, więc format pasuje do odczytanego licznika. */
    const decoder_format fmt = *player_audible_format(p, seq >> 1);
    g_mutex_unlock(&p->lock);

    if (fmt.total_frames >= 0 && position > fmt.total_frames)
        position = fmt.total_frames;

    status->error = PLAYER_OK;
    if (output_error != PLAYER_OK) {
        status->state = PLAYER_FAILED;
        status->error = output_error;
    } else if (decode_error != 0 && ended) {
        /* Błąd dekodera zgłaszamy dopiero, gdy dogra to, co zdążyło się zdekodować. */
        status->state = PLAYER_FAILED;
        status->error = decode_error;
    } else if (ended) {
        status->state = PLAYER_ENDED;
    } else {
        status->state = want_playing ? PLAYER_PLAYING : PLAYER_PAUSED;
    }

    status->position_frames = position;
    status->total_frames = fmt.total_frames;
    status->sample_rate = fmt.sample_rate;
    status->channels = fmt.channels;
    status->bits_per_sample = fmt.bits_per_sample;
    status->codec = fmt.codec;
    status->underruns = atomic_load(&p->underruns);
    status->track_serial = seq >> 1;
    status->previous_end_frames = previous_end;
    return PLAYER_OK;
}
