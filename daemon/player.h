/*
 * player — odtwarzanie jednego pliku: dekoder -> ring buffer -> wyjście audio.
 *
 * Ma własny wątek dekodujący, który czyta plik i dosypuje próbki do ring
 * buffera; wątek audio wyjścia tylko je stamtąd wyjmuje. Funkcje poniżej woła
 * się z wątku sterującego — są bezpieczne względem obu wątków wewnętrznych,
 * ale jednego odtwarzacza nie należy sterować z kilku wątków naraz.
 */
#ifndef APOLLON_PLAYER_H
#define APOLLON_PLAYER_H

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
};

typedef struct player player;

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
} player_status;

/*
 * Otwiera plik (ścieżka w UTF-8) i wyjście audio (`output_backend` jak
 * w output.h: "default", "null" albo NULL). Odtwarzacz startuje wstrzymany
 * i od razu buforuje początek utworu, więc player_play() daje dźwięk bez zwłoki.
 * Przy sukcesie *out trzeba zwolnić przez player_close().
 */
int player_open(const char *path, const char *output_backend, player **out);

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

/* Bieżący stan; wolno wołać dowolnie często. */
int player_get_status(player *p, player_status *status);

#endif
