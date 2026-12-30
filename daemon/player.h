/*
 * player — odtwarzanie pliku: dekoder -> ring buffer -> wyjście audio.
 *
 * Gapless: player_set_next() przygotowuje następny utwór; jego próbki trafiają
 * do tego samego bufora zaraz po ostatniej próbce bieżącego, więc wyjście gra
 * dalej bez przerwy. Działa tylko przy tej samej częstotliwości i liczbie kanałów.
 *
 * Ma własny wątek dekodujący, który czyta plik i dosypuje próbki do ring
 * buffera; wątek audio wyjścia tylko je stamtąd wyjmuje. Funkcje poniżej woła
 * się z wątku sterującego — są bezpieczne względem obu wątków wewnętrznych,
 * ale jednego odtwarzacza nie należy sterować z kilku wątków naraz.
 */
#ifndef APOLLON_PLAYER_H
#define APOLLON_PLAYER_H

#include <stdbool.h>
#include <stdint.h>

enum {
    PLAYER_OK = 0,
    PLAYER_ERR_INVAL = -1,       /* błędny argument */
    PLAYER_ERR_NOMEM = -2,       /* brak pamięci */
    PLAYER_ERR_IO = -3,          /* nie da się otworzyć albo odczytać pliku */
    PLAYER_ERR_UNSUPPORTED = -4, /* nieobsługiwany plik, backend albo format dźwięku */
    PLAYER_ERR_FORMAT = -5,      /* plik uszkodzony */
    PLAYER_ERR_SEEK = -6,        /* przewijanie nieudane */
    PLAYER_ERR_OUTPUT = -7,      /* nie da się otworzyć albo uruchomić wyjścia audio */
    PLAYER_ERR_NEXT = -8,        /* następnego utworu nie da się dołączyć bez przerwy */
    PLAYER_ERR_NO_DEVICE = -9,   /* urządzenia o podanym id nie ma w systemie */
};

typedef struct player player;

/*
 * Wzmocnienie utworu (ReplayGain), mnożnik > 0. Odtwarzacz stosuje je do próbek
 * przed buforem, więc zmiana między utworami wypada dokładnie na ich granicy;
 * głośność (player_set_volume) działa osobno.
 *
 * probe (może być NULL): wołane najwyżej raz z wątku dekodującego, zanim
 * pierwsza próbka utworu trafi do bufora — wolno w nim czytać plik. Jego wynik
 * zastępuje `gain`, chyba że w międzyczasie przyszło player_set_gains().
 *
 * release (może być NULL): odtwarzacz przejmuje `user` od chwili wywołania
 * player_open_on() / player_set_next(), także nieudanego, i oddaje go dokładnie
 * raz, z dowolnego wątku.
 */
typedef struct player_gain {
    float gain;
    float (*probe)(void *user, const char *path);
    void (*release)(void *user);
    void *user;
} player_gain;

typedef enum player_state {
    PLAYER_PAUSED,  /* stoi; po otwarciu pliku odtwarzacz jest w tym stanie */
    PLAYER_PLAYING, /* gra */
    PLAYER_ENDED,   /* utwór dograł do końca */
    PLAYER_FAILED,  /* odtwarzanie przerwane błędem, patrz player_status.error */
} player_state;

typedef struct player_status {
    player_state state;
    int error;               /* PLAYER_OK albo powód stanu PLAYER_FAILED */
    int64_t position_frames; /* ile ramek od początku utworu trafiło do wyjścia */
    int64_t total_frames;    /* długość utworu; -1, gdy nieznana */
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t bits_per_sample; /* 0 dla kodeków stratnych */
    const char *codec;        /* np. "flac"; ważne do player_close() */
    uint64_t underruns;       /* ile razy wyjściu zabrakło próbek w trakcie grania */
    /*
     * Ile razy odtwarzanie przeszło bez przerwy do następnego utworu. Zmienia
     * się razem z pozycją: pola formatu, długości i pozycji opisują zawsze
     * utwór, który właśnie słychać.
     */
    uint64_t track_serial;
    int64_t previous_end_frames; /* pozycja, na której skończył się poprzedni utwór */
    /*
     * Wybranego urządzenia (player_open_on, player_set_device) już nie ma:
     * odtwarzacz sam przeszedł na domyślne systemu. Kasuje to player_set_device().
     */
    bool device_lost;
} player_status;

/* Podgląd buforów oddawanych wyjściu; patrz player_set_tap(). */
typedef void (*player_tap_fn)(void *user, const float *buf, size_t frames);

/*
 * Otwiera plik (ścieżka w UTF-8) i wyjście audio (`output_backend` jak
 * w output.h: "default", "null" albo NULL). Odtwarzacz startuje wstrzymany
 * i od razu buforuje początek utworu, więc player_play() daje dźwięk bez zwłoki.
 * Przy sukcesie *out trzeba zwolnić przez player_close().
 */
int player_open(const char *path, const char *output_backend, player **out);

/*
 * Jak player_open(), na wybranym urządzeniu (id z output_devices(); NULL =
 * domyślne systemu). Gdy go nie ma — także później, w trakcie grania —
 * odtwarzacz przechodzi na domyślne i ustawia player_status.device_lost.
 * `gain` jak w player_gain; NULL = bez zmiany (1.0).
 */
int player_open_on(const char *path, const char *output_backend, const char *device,
                   const player_gain *gain, player **out);

/*
 * Przenosi dźwięk na inne urządzenie (NULL = domyślne systemu), w trakcie
 * grania albo na pauzie: pozycja, bufor i przygotowany następny zostają,
 * słychać najwyżej krótką ciszę. Przy błędzie (PLAYER_ERR_NO_DEVICE,
 * PLAYER_ERR_OUTPUT) zostaje poprzednie.
 */
int player_set_device(player *p, const char *device);

/* Zatrzymuje odtwarzanie, kończy wątek dekodujący i zwalnia wszystko. NULL dozwolony. */
void player_close(player *p);

/* Rusza albo wznawia odtwarzanie. Na grającym odtwarzaczu nic nie robi. */
int player_play(player *p);

/*
 * Wstrzymuje; zbuforowany dźwięk zostaje i wznowienie zaczyna od tego miejsca
 * (z dokładnością do tego, co karta dźwiękowa zdążyła już pobrać).
 */
int player_pause(player *p);

/*
 * Przewija do ramki `frame` (0 <= frame <= total_frames) i wraca, gdy stary
 * dźwięk jest już wyrzucony z bufora. Działa w trakcie grania, na pauzie i po
 * końcu utworu (odtwarzanie rusza wtedy dalej od nowego miejsca).
 */
int player_seek(player *p, int64_t frame);

/*
 * Ustawia wzmocnienie: 0.0 (cisza) do 1.0 (bez zmiany, domyślne). Zmiana w trakcie
 * grania jest rozkładana liniowo na jeden bufor wyjścia, więc nie daje trzasku.
 * Ustawione przed pierwszym player_play() obowiązuje od pierwszej próbki.
 * PLAYER_ERR_INVAL: wartość spoza zakresu albo NaN.
 */
int player_set_volume(player *p, float gain);

/*
 * Osobny mnożnik obok głośności i wzmocnienia utworu (wyciszanie wyłącznika
 * czasowego): 0.0–1.0, domyślnie 1.0. Zmiana jest rozkładana na bufor jak przy
 * głośności; na pauzie obowiązuje od wznowienia.
 */
int player_set_fade(player *p, float fade);

/*
 * Zatrzymanie na granicy utworu: przy `hold` odtwarzacz dogrywa bieżący co do
 * próbki i przechodzi w PLAYER_ENDED, choć następny jest przygotowany (a może
 * i zbuforowany); żadna jego próbka nie trafia do wyjścia. Dalej prowadzi
 * player_skip_to_next(). Wolno zmieniać w każdej chwili przed granicą, bez
 * wpływu na dźwięk; zdjęte przed nią daje zwykłe przejście bez przerwy.
 */
int player_set_hold(player *p, bool hold);

/*
 * Następny utwór do zagrania bez przerwy po bieżącym. Plik otwiera się
 * w wątku wołającego (I/O jak w player_open()) i trafia do wątku dekodującego.
 *
 * PLAYER_ERR_NEXT: inna częstotliwość albo liczba kanałów, następny jest już
 * ustawiony albo bieżący utwór jest już cały zdekodowany (wtedy skończy się
 * zwyczajnie). Błędy pliku jak w player_open(). Po błędzie nic się nie zmienia.
 * `gain` jak w player_gain; NULL = bez zmiany (1.0).
 */
int player_set_next(player *p, const char *path, const player_gain *gain);

/*
 * Zmienia wzmocnienie utworu, który słychać, i przygotowanego następnego (<= 0
 * albo NaN: to zostaje bez zmian). Bieżący brzmi inaczej od razu, bez czekania na
 * opróżnienie bufora, z rampą na jeden bufor wyjścia jak przy głośności.
 *
 * `serial` to player_status.track_serial, dla którego policzono wartości:
 * PLAYER_ERR_NEXT, gdy odtwarzacz przeszedł już dalej (nic się nie zmienia).
 */
int player_set_gains(player *p, uint64_t serial, float current, float next);

/*
 * Odwołuje przygotowany następny utwór. Jeśli jego początek był już w buforze,
 * bufor jest wyrzucany i dekodowanie bieżącego wraca do miejsca, które słychać.
 * PLAYER_OK także, gdy nic nie było przygotowane; PLAYER_ERR_NEXT, gdy
 * przejście do przygotowanego już nastąpiło.
 */
int player_clear_next(player *p);

/*
 * Przechodzi do przygotowanego następnego utworu od razu (ręczne "next"):
 * to samo wyjście, bez zamykania urządzenia. PLAYER_ERR_NEXT, gdy następnego
 * nie ma albo przejście właśnie nastąpiło samo.
 */
int player_skip_to_next(player *p);

/*
 * Dla testów: `fn` dostaje każdy bufor oddany wyjściu (po głośności, z ciszą
 * włącznie). Wołana z wątku audio: zero malloc, zero locków, zero I/O.
 * Ustawiać przed pierwszym player_play(); NULL wyłącza.
 */
void player_set_tap(player *p, player_tap_fn fn, void *user);

/* Opis kodu błędu po polsku, do komunikatów i dziennika. */
const char *player_error_text(int code);

/* Bieżący stan; wolno wołać dowolnie często. */
int player_get_status(player *p, player_status *status);

#endif
