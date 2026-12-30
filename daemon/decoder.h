/*
 * decoder — wspólny interfejs dekoderów audio.
 *
 * Każdy dekoder (FLAC, MP3, Opus) oddaje dźwięk w jednym formacie:
 * float32, kanały przeplecione, w częstotliwości i układzie kanałów pliku.
 * Pełna skala to [-1.0, 1.0). Próbki całkowite do 24 bitów mieszczą się we
 * float32 bez strat.
 *
 * Kodeki stratne mogą oddawać próbki nieco poza pełną skalą (głośny materiał
 * po dekodowaniu MP3 miewa szczyty powyżej 1.0). Dekoder ich nie przycina, bo
 * po ściszeniu (głośność, ReplayGain) są poprawne — przycina dopiero wyjście.
 *
 * Dekoder nie jest bezpieczny wątkowo: jeden obiekt obsługuje jeden wątek
 * (wątek dekodujący). Nie wolno go wołać z callbacka audio — alokuje i robi I/O.
 */
#ifndef APOLLON_DECODER_H
#define APOLLON_DECODER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    DECODER_OK = 0,
    DECODER_ERR_INVAL = -1,       /* błędny argument */
    DECODER_ERR_NOMEM = -2,       /* brak pamięci */
    DECODER_ERR_IO = -3,          /* nie da się otworzyć albo odczytać pliku */
    DECODER_ERR_UNSUPPORTED = -4, /* żaden dekoder nie obsługuje tego pliku */
    DECODER_ERR_FORMAT = -5,      /* plik uszkodzony albo nie jest tym, na co wygląda */
    DECODER_ERR_SEEK = -6,        /* przewijanie nieobsługiwane albo nieudane */
};

typedef struct decoder decoder;

typedef struct decoder_format {
    uint32_t sample_rate;     /* Hz */
    uint32_t channels;        /* liczba kanałów, >= 1 */
    uint32_t bits_per_sample; /* głębia źródła; 0 dla kodeków stratnych */
    /*
     * Długość w ramkach; -1, gdy nieznana. Pochodzi z nagłówka albo z przeglądu
     * pliku, więc dla uszkodzonego pliku bywa zawyżona: odczyt może skończyć się
     * wcześniej (końcem strumienia albo błędem).
     */
    int64_t total_frames;
    bool seekable;     /* false np. dla strumienia bez indeksu */
    const char *codec; /* krótka nazwa, np. "flac"; żyje tak długo jak dekoder */
} decoder_format;

/* Czy po rozszerzeniu nazwy albo ścieżki to plik, który gramy. Tego słucha też skaner. */
bool decoder_supports(const char *name);

/*
 * Otwiera plik (ścieżka w UTF-8) i wybiera dekoder. Przy sukcesie *out wskazuje
 * nowy dekoder, który trzeba zwolnić przez decoder_close(); przy błędzie *out = NULL.
 */
int decoder_open(const char *path, decoder **out);

/* Zwalnia dekoder i zamyka plik. NULL jest dozwolony. */
void decoder_close(decoder *d);

/* Format strumienia; wskaźnik jest ważny do decoder_close(). */
const decoder_format *decoder_get_format(const decoder *d);

/*
 * Dekoduje do `frames` ramek (ramka = po jednej próbce na kanał) do `out`,
 * który musi pomieścić frames * channels wartości float.
 *
 * Bufor jest wypełniany w całości, chyba że skończy się strumień: krótszy odczyt
 * oznacza koniec utworu, a kolejne wywołania zwracają 0 i *frames_read == 0.
 *
 * Przy błędzie (< 0) *frames_read mówi, ile poprawnych ramek zdążyło trafić do
 * `out`. Po błędzie kolejne odczyty zwracają ten sam błąd, dopóki nie uda się
 * decoder_seek().
 */
int decoder_read(decoder *d, float *out, size_t frames, size_t *frames_read);

/*
 * Przewija tak, że następny decoder_read() zaczyna od ramki `frame`
 * (0 <= frame <= total_frames; frame == total_frames ustawia koniec strumienia).
 * Po nieudanym przewinięciu pozycja jest nieokreślona: decoder_read() zwraca
 * błąd, dopóki kolejny decoder_seek() się nie powiedzie.
 */
int decoder_seek(decoder *d, int64_t frame);

#endif
