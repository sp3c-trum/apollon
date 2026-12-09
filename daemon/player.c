/*
 * Trzy wątki i podział pracy:
 *
 *   sterujący  — woła player_*(); z wątkiem dekodującym rozmawia przez `lock`
 *                i `cond`.
 *   dekodujący — player_thread(): czyta plik, dosypuje do ring buffera,
 *                wykonuje przewijanie, otwiera i zamyka wyjście audio.
 *   audio      — player_render(): wyjmuje próbki z ring buffera. Nie dotyka
 *                `lock`; z resztą łączą go tylko ring buffer i atomiki.
 *
 * Wyjście otwiera i zamyka zawsze wątek dekodujący (output.h wymaga jednego
 * wątku dla obu operacji); start i stop woła ten, kto trzyma `lock`.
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

struct player {
    decoder *dec;
    decoder_format format;
    ringbuf *ring;
    char *backend;
    float *chunk; /* bufor roboczy wątku dekodującego */

    GThread *thread;
    GMutex lock;
    GCond cond;

    /* --- pod `lock`: wątek sterujący i dekodujący --- */
    output *out; /* NULL, gdy urządzenie utracone i czekamy na ponowne otwarcie */
    bool ready;  /* wątek dekodujący skończył start (wynik w open_rc) */
    int open_rc;
    bool quit;
    bool want_playing;
    bool seek_pending;
    int64_t seek_target;
    int seek_rc;
    bool decoder_eof;
    int decode_error;      /* błąd dekodera; po nim nic więcej nie dosypujemy */
    int output_error;      /* PLAYER_ERR_OUTPUT, gdy wyjście nie działa */
    gint64 next_reopen_at; /* kiedy znów próbować otworzyć wyjście */
    bool output_broken;    /* wyjście nie dało się uruchomić: zamknąć i otworzyć od nowa */

    /* --- atomiki: wspólne z wątkiem audio --- */
    atomic_bool flush_req;      /* dekodujący prosi audio o wyrzucenie bufora */
    _Atomic int64_t flush_pos;  /* pozycja, od której liczyć po wyrzuceniu */
    _Atomic int64_t position;   /* ramki oddane wyjściu, licząc od początku utworu */
    atomic_bool source_done;    /* do bufora nie trafi już nic więcej */
    atomic_bool ended;          /* bufor opróżniony po source_done: utwór dograł */
    _Atomic uint64_t underruns; /* zabrakło próbek, choć utwór trwa */
    atomic_bool refilling;      /* bufor świeżo pusty (start, przewinięcie): to nie underrun */
    _Atomic float gain_target;  /* wzmocnienie ustawione przez player_set_volume() */

    /* --- tylko wątek audio --- */
    float gain_current; /* wzmocnienie ostatniej oddanej ramki; < 0 = jeszcze nic nie oddano */
};

/*
 * Wątek audio. Zero malloc, zero locków, zero I/O: tylko ring buffer i atomiki.
 */
static void player_render(void *user, float *out, size_t frames)
{
    player *p = user;
    const size_t channels = p->format.channels;
    const size_t want = frames * channels;

    if (atomic_load(&p->flush_req)) {
        /* Po przewinięciu: stary dźwięk won, licznik pozycji od nowego miejsca. */
        ringbuf_clear(p->ring);
        atomic_store(&p->position, atomic_load(&p->flush_pos));
        atomic_store(&p->flush_req, false);
        memset(out, 0, want * sizeof(float));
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

    atomic_fetch_add(&p->position, (int64_t)(got / channels));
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
    default:
        return PLAYER_ERR_OUTPUT;
    }
}

/* Wątek dekodujący, `lock` trzymany. */
static int player_open_output(player *p)
{
    const output_config config = {
        .backend = p->backend,
        .sample_rate = p->format.sample_rate,
        .channels = p->format.channels,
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

/*
 * Wątek dekodujący, `lock` trzymany. Wyrzuca z bufora dźwięk sprzed przewinięcia
 * i ustawia licznik pozycji na `pos`.
 *
 * Bufor wolno czyścić tylko od strony konsumenta. Gdy wyjście gra, robi to
 * wątek audio na naszą prośbę (flush_req). Gdy stoi, wątku audio nie ma
 * (output_stop to gwarantuje), więc czyścimy sami.
 */
static void player_flush(player *p, int64_t pos)
{
    atomic_store(&p->flush_pos, pos);

    if (p->out != NULL && p->want_playing) {
        atomic_store(&p->flush_req, true);
        const gint64 deadline = g_get_monotonic_time() + PLAYER_FLUSH_TIMEOUT_US;
        while (atomic_load(&p->flush_req) && g_get_monotonic_time() < deadline)
            g_usleep(500);
        if (!atomic_load(&p->flush_req))
            return;

        /* Wątek audio nie odpowiada (urządzenie stoi): zatrzymujemy i czyścimy sami. */
        output_stop(p->out);
        ringbuf_clear(p->ring);
        atomic_store(&p->position, pos);
        atomic_store(&p->flush_req, false);
        if (output_start(p->out) != OUTPUT_OK)
            p->output_broken = true; /* player_watch_output() otworzy je od nowa */
        return;
    }

    ringbuf_clear(p->ring);
    atomic_store(&p->position, pos);
}

/* Wątek dekodujący, `lock` trzymany. */
static void player_do_seek(player *p)
{
    const int rc = decoder_seek(p->dec, p->seek_target);
    p->seek_rc = rc;

    /* Zły argument: dekoder nietknięty, gramy dalej jak gdyby nigdy nic. */
    if (rc == DECODER_ERR_INVAL)
        return;

    /* Od teraz do bufora idzie nowy dźwięk, więc koniec utworu przestaje obowiązywać. */
    atomic_store(&p->source_done, false);
    p->decoder_eof = false;
    p->decode_error = 0;

    if (rc < 0) {
        /* Pozycja w pliku jest nieokreślona: nie ma czego dalej dekodować. */
        p->decode_error = rc;
        atomic_store(&p->source_done, true);
    }

    atomic_store(&p->refilling, true);
    player_flush(p, p->seek_target);
    atomic_store(&p->ended, false);
}

static gpointer player_thread(gpointer data)
{
    player *p = data;
    const size_t channels = p->format.channels;

    g_mutex_lock(&p->lock);
    p->open_rc = player_open_output(p);
    p->ready = true;
    g_cond_broadcast(&p->cond);
    if (p->open_rc != PLAYER_OK) {
        g_mutex_unlock(&p->lock);
        return NULL;
    }

    while (!p->quit) {
        if (p->seek_pending) {
            player_do_seek(p);
            p->seek_pending = false;
            g_cond_broadcast(&p->cond);
            continue;
        }

        player_watch_output(p);

        /*
         * Nie ma co dekodować albo bufor pełny: czekamy. Z limitem czasu, bo
         * wątek audio zwalnia miejsce bez budzenia nas (nie wolno mu ruszać
         * cond), a utratę urządzenia też trzeba kiedyś zauważyć.
         */
        const bool idle = p->decoder_eof || p->decode_error != 0;
        const size_t space = ringbuf_available_write(p->ring) / channels;
        if (idle || space < PLAYER_CHUNK_FRAMES) {
            const gint64 wait = idle ? 20 * PLAYER_POLL_US : PLAYER_POLL_US;
            g_cond_wait_until(&p->cond, &p->lock, g_get_monotonic_time() + wait);
            continue;
        }

        /* Dekodowanie (I/O) poza blokadą, żeby nie wstrzymywać wątku sterującego. */
        g_mutex_unlock(&p->lock);
        size_t got = 0;
        const int rc = decoder_read(p->dec, p->chunk, PLAYER_CHUNK_FRAMES, &got);
        g_mutex_lock(&p->lock);

        /* W międzyczasie przyszło przewinięcie albo koniec: ten kawałek jest już nieaktualny. */
        if (p->quit || p->seek_pending)
            continue;

        /* Miejsce było sprawdzone, a tylko my piszemy, więc zapis mieści się w całości. */
        ringbuf_write(p->ring, p->chunk, got * channels);
        atomic_store(&p->refilling, false);

        if (rc < 0) {
            p->decode_error = rc;
            atomic_store(&p->source_done, true);
        } else if (got < PLAYER_CHUNK_FRAMES) {
            p->decoder_eof = true;
            atomic_store(&p->source_done, true);
        }
    }

    output_close(p->out);
    p->out = NULL;
    g_mutex_unlock(&p->lock);
    return NULL;
}

int player_open(const char *path, const char *output_backend, player **out)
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
    atomic_init(&p->flush_pos, 0);
    atomic_init(&p->position, 0);
    atomic_init(&p->source_done, false);
    atomic_init(&p->ended, false);
    atomic_init(&p->underruns, 0);
    atomic_init(&p->refilling, true);
    atomic_init(&p->gain_target, 1.0f);
    p->gain_current = -1.0f;

    int rc = decoder_open(path, &p->dec);
    if (rc < 0) {
        player_close(p);
        return rc;
    }
    p->format = *decoder_get_format(p->dec);

    const size_t samples_per_second = (size_t)p->format.sample_rate * p->format.channels;
    size_t capacity = samples_per_second / PLAYER_BUFFER_DIVISOR;
    const size_t min_capacity = (size_t)4 * PLAYER_CHUNK_FRAMES * p->format.channels;
    if (capacity < min_capacity)
        capacity = min_capacity;

    p->backend = output_backend != NULL ? g_strdup(output_backend) : NULL;
    p->chunk = malloc((size_t)PLAYER_CHUNK_FRAMES * p->format.channels * sizeof(float));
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
    ringbuf_free(p->ring);
    free(p->chunk);
    g_free(p->backend);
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

int player_seek(player *p, int64_t frame)
{
    if (p == NULL)
        return PLAYER_ERR_INVAL;

    g_mutex_lock(&p->lock);
    while (p->seek_pending)
        g_cond_wait(&p->cond, &p->lock);

    /*
     * Złe żądanie odrzucamy tutaj, zanim dowie się o nim wątek dekodujący:
     * każde oczekujące przewinięcie unieważnia kawałek, który właśnie dekoduje.
     */
    int invalid = PLAYER_OK;
    if (frame < 0 || (p->format.total_frames >= 0 && frame > p->format.total_frames))
        invalid = PLAYER_ERR_INVAL;
    else if (!p->format.seekable)
        invalid = PLAYER_ERR_SEEK;
    if (invalid != PLAYER_OK) {
        g_mutex_unlock(&p->lock);
        return invalid;
    }

    p->seek_target = frame;
    p->seek_pending = true;
    g_cond_broadcast(&p->cond);
    while (p->seek_pending)
        g_cond_wait(&p->cond, &p->lock);

    const int rc = p->seek_rc;
    g_mutex_unlock(&p->lock);
    return rc;
}

int player_set_volume(player *p, float gain)
{
    /* Zapis w tej postaci odrzuca też NaN. */
    if (p == NULL || !(gain >= 0.0f && gain <= 1.0f))
        return PLAYER_ERR_INVAL;
    atomic_store(&p->gain_target, gain);
    return PLAYER_OK;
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
    g_mutex_unlock(&p->lock);

    int64_t position = atomic_load(&p->position);
    if (p->format.total_frames >= 0 && position > p->format.total_frames)
        position = p->format.total_frames;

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
    status->total_frames = p->format.total_frames;
    status->sample_rate = p->format.sample_rate;
    status->channels = p->format.channels;
    status->bits_per_sample = p->format.bits_per_sample;
    status->codec = p->format.codec;
    status->underruns = atomic_load(&p->underruns);
    return PLAYER_OK;
}
