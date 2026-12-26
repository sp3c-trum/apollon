/*
 * output — wyjście audio.
 *
 * Wyjście samo woła funkcję `render` z własnego wątku audio, gdy potrzebuje
 * kolejnych próbek. Dla `render` obowiązują zasady wątku audio: zero malloc,
 * zero locków, zero I/O — dane tylko z ring buffera i atomików.
 *
 * Backendy:
 *   "default" (albo NULL) — domyślne urządzenie systemu (Windows: WASAPI
 *                           w trybie współdzielonym, przez miniaudio),
 *   "null"                — bez karty dźwiękowej: próbki są pobierane w tempie
 *                           prawdziwego odtwarzania i wyrzucane. Dla testów.
 */
#ifndef APOLLON_OUTPUT_H
#define APOLLON_OUTPUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Zakres częstotliwości próbkowania, jaki wyjście przyjmuje. */
#define OUTPUT_MIN_SAMPLE_RATE 8000u
#define OUTPUT_MAX_SAMPLE_RATE 384000u

enum {
    OUTPUT_OK = 0,
    OUTPUT_ERR_INVAL = -1,       /* błędny argument */
    OUTPUT_ERR_NOMEM = -2,       /* brak pamięci */
    OUTPUT_ERR_UNSUPPORTED = -3, /* nieznany backend albo format poza zakresem */
    OUTPUT_ERR_DEVICE = -4,      /* nie ma urządzenia albo nie dało się go otworzyć/uruchomić */
    OUTPUT_ERR_NO_DEVICE = -5,   /* urządzenia o podanym id nie ma teraz w systemie */
};

typedef struct output output;

/*
 * Wypełnia `out` dokładnie `frames` ramkami float32 (kanały przeplecione,
 * frames * channels wartości). Gdy danych brakuje, resztę trzeba wypełnić ciszą.
 * Wołana z wątku audio. Próbki poza [-1.0, 1.0] wyjście przycina samo.
 */
typedef void (*output_render_fn)(void *user, float *out, size_t frames);

typedef struct output_config {
    const char *backend; /* "default", "null" albo NULL (= "default") */
    /*
     * id z output_devices() albo NULL = domyślne systemu. Domyślne podąża za
     * zmianą w systemie (przepina je miniaudio); wybrane wprost — nie.
     */
    const char *device;
    uint32_t sample_rate; /* Hz; system sam przelicza na format urządzenia */
    uint32_t channels;
    output_render_fn render;
    void *user; /* przekazywane do render bez zmian */
} output_config;

/* Urządzenie wyjściowe systemu; napisy w UTF-8. */
typedef struct output_device {
    char *id; /* stałe dla danej karty, także po ponownym podłączeniu */
    char *name;
    bool is_default; /* domyślne urządzenie systemu w tej chwili */
} output_device;

/*
 * Urządzenia, które są teraz w systemie. *out (może być NULL przy *count == 0)
 * zwalnia output_devices_free(). `backend` jak w output_config; "null" nie ma
 * żadnych, chyba że test podstawił je przez output_null_set_devices().
 */
int output_devices(const char *backend, output_device **out, size_t *count);
void output_devices_free(output_device *devices, size_t count);

/*
 * Do testów: sztuczne urządzenia backendu "null" (kopiuje listę; count == 0
 * usuwa wszystkie). Otwarcie id spoza listy daje OUTPUT_ERR_NO_DEVICE, a wyjście
 * otwarte na urządzeniu, które z listy zniknęło, jest utracone — jak karta
 * odłączona w trakcie grania. Bezpieczne wątkowo.
 */
void output_null_set_devices(const output_device *devices, size_t count);

/*
 * Otwiera wyjście w stanie zatrzymanym. Przy sukcesie *out trzeba zwolnić
 * przez output_close(); przy błędzie *out = NULL.
 *
 * output_open() i output_close() trzeba wołać z tego samego wątku: na Windowsie
 * otwarcie inicjuje COM w wątku wołającego, a zamknięcie go tam zwalnia.
 */
int output_open(const output_config *config, output **out);

/* Zatrzymuje i zwalnia wyjście. NULL jest dozwolony. */
void output_close(output *o);

/*
 * Uruchamia wołanie render. Na już uruchomionym wyjściu nic nie robi.
 * Zwraca OUTPUT_ERR_DEVICE, gdy urządzenie zostało utracone (output_is_lost()).
 */
int output_start(output *o);

/*
 * Zatrzymuje wołanie render i czeka, aż wątek audio skończy bieżące wywołanie:
 * po powrocie render na pewno nie jest wykonywane. Nie wolno wołać z render.
 * Na zatrzymanym wyjściu nic nie robi.
 */
int output_stop(output *o);

/*
 * Czy urządzenie przestało działać, mimo że wyjście miało grać — np. odłączono
 * jedyną kartę albo zmieniono jej format w ustawieniach systemu. Krótkie
 * przerwy przy przełączaniu domyślnego urządzenia nie są utratą: system sam
 * przenosi dźwięk. Utraconego wyjścia nie da się wznowić; trzeba je zamknąć
 * i otworzyć od nowa. Wolno pytać z dowolnego wątku.
 */
bool output_is_lost(output *o);

#endif
