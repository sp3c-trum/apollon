/*
 * Wyjście audio na miniaudio. Oba backendy z output.h to ta sama ścieżka kodu:
 * "null" wybiera po prostu backend null z miniaudio, który ma własny wątek
 * i odmierza czas jak prawdziwa karta — testy ćwiczą więc to samo co odtwarzanie.
 */
#include "output.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>
#include <miniaudio.h>

/* Po tylu mikrosekundach bez działającego urządzenia uznajemy je za utracone. */
#define OUTPUT_LOST_AFTER_US (1000 * 1000)

struct output {
    ma_context context;
    ma_device device;
    bool context_ready;
    bool device_ready;
    output_render_fn render;
    void *user;
    uint32_t channels;

    /*
     * Czego chce wołający (start/stop), niezależnie od stanu urządzenia:
     * miniaudio samo zatrzymuje i wznawia urządzenie przy zmianie domyślnego
     * wyjścia w systemie, więc „urządzenie działa” nie znaczy „mamy grać”.
     */
    atomic_bool running;
    /* Wątek audio jest właśnie w render; output_stop() czeka, aż wyjdzie. */
    atomic_bool in_render;
    /* Kiedy urządzenie stanęło, choć mieliśmy grać (czas monotoniczny, 0 = działa). */
    _Atomic int64_t stopped_at;
};

/* Wątek audio: żadnych alokacji, locków ani I/O — tylko atomiki i render. */
static void output_data_cb(ma_device *device, void *out, const void *in, ma_uint32 frames)
{
    (void)in;
    output *o = device->pUserData;

    /*
     * Kolejność ma znaczenie: najpierw zgłaszamy wejście, potem pytamy, czy
     * wolno. output_stop() robi odwrotnie (zabrania, potem sprawdza wejście),
     * więc albo my zobaczymy zakaz, albo on zobaczy, że jesteśmy w środku.
     */
    atomic_store(&o->in_render, true);
    if (atomic_load(&o->running))
        o->render(o->user, out, frames);
    else
        memset(out, 0, (size_t)frames * o->channels * sizeof(float));
    atomic_store(&o->in_render, false);
}

/* Wołane przez miniaudio z jego wątków pomocniczych (nie z wątku audio). */
static void output_notification_cb(const ma_device_notification *notification)
{
    output *o = notification->pDevice->pUserData;

    switch (notification->type) {
    case ma_device_notification_type_started:
    case ma_device_notification_type_rerouted:
        atomic_store(&o->stopped_at, 0);
        break;
    case ma_device_notification_type_stopped:
        /* Zatrzymanie, o które sami nie prosiliśmy: zmiana urządzenia albo awaria. */
        if (atomic_load(&o->running))
            atomic_store(&o->stopped_at, g_get_monotonic_time());
        break;
    default:
        break;
    }
}

static int output_map_error(ma_result result)
{
    return result == MA_OUT_OF_MEMORY ? OUTPUT_ERR_NOMEM : OUTPUT_ERR_DEVICE;
}

int output_open(const output_config *config, output **out)
{
    if (out == NULL)
        return OUTPUT_ERR_INVAL;
    *out = NULL;
    if (config == NULL || config->render == NULL || config->sample_rate == 0 ||
        config->channels == 0)
        return OUTPUT_ERR_INVAL;

    /* Poza tym zakresem miniaudio liczy bufory z błędem (zero ramek, przepełnienie). */
    if (config->sample_rate < OUTPUT_MIN_SAMPLE_RATE ||
        config->sample_rate > OUTPUT_MAX_SAMPLE_RATE || config->channels > MA_MAX_CHANNELS)
        return OUTPUT_ERR_UNSUPPORTED;

    bool use_null = false;
    if (config->backend != NULL && strcmp(config->backend, "null") == 0)
        use_null = true;
    else if (config->backend != NULL && strcmp(config->backend, "default") != 0)
        return OUTPUT_ERR_UNSUPPORTED;

    output *o = calloc(1, sizeof(*o));
    if (o == NULL)
        return OUTPUT_ERR_NOMEM;
    o->render = config->render;
    o->user = config->user;
    o->channels = config->channels;
    atomic_init(&o->running, false);
    atomic_init(&o->in_render, false);
    atomic_init(&o->stopped_at, 0);

    /* Bez listy backendów miniaudio samo wybiera najlepszy dla systemu. */
    const ma_backend null_backend[] = {ma_backend_null};
    ma_result result =
        ma_context_init(use_null ? null_backend : NULL, use_null ? 1 : 0, NULL, &o->context);
    if (result != MA_SUCCESS) {
        output_close(o);
        return output_map_error(result);
    }
    o->context_ready = true;

    /*
     * Ostatni na liście miniaudio jest backend null. Gdyby systemowe zawiodły,
     * „default” grałby po cichu w próżnię — to ma być błąd, nie sukces.
     */
    if (!use_null && o->context.backend == ma_backend_null) {
        output_close(o);
        return OUTPUT_ERR_DEVICE;
    }

    /*
     * Prosimy o float32 w formacie utworu; miniaudio przelicza na format
     * urządzenia (tryb współdzielony) i przycina próbki do pełnej skali.
     */
    ma_device_config device_config = ma_device_config_init(ma_device_type_playback);
    device_config.playback.format = ma_format_f32;
    device_config.playback.channels = config->channels;
    device_config.sampleRate = config->sample_rate;
    device_config.dataCallback = output_data_cb;
    device_config.notificationCallback = output_notification_cb;
    device_config.pUserData = o;
    /*
     * Bez pośredniego bufora o stałym rozmiarze: render dostaje dokładnie tyle
     * ramek, ile karta bierze teraz, więc przy pauzie nie przepada okres dźwięku
     * pobrany na zapas.
     */
    device_config.noFixedSizedCallback = MA_TRUE;

    result = ma_device_init(&o->context, &device_config, &o->device);
    if (result != MA_SUCCESS) {
        output_close(o);
        return output_map_error(result);
    }
    o->device_ready = true;

    *out = o;
    return OUTPUT_OK;
}

void output_close(output *o)
{
    if (o == NULL)
        return;
    atomic_store(&o->running, false);
    if (o->device_ready)
        ma_device_uninit(&o->device); /* sam zatrzymuje urządzenie */
    if (o->context_ready)
        ma_context_uninit(&o->context);
    free(o);
}

bool output_is_lost(output *o)
{
    if (o == NULL || !atomic_load(&o->running))
        return false;

    /*
     * Powiadomienie `stopped` nie zawsze przychodzi (miniaudio pomija je, gdy
     * zatrzymanie odłączonej karty samo się nie powiedzie), więc patrzymy też
     * wprost na stan urządzenia i sami notujemy, od kiedy stoi.
     */
    if (ma_device_is_started(&o->device)) {
        atomic_store(&o->stopped_at, 0);
        return false;
    }

    const int64_t now = g_get_monotonic_time();
    int64_t stopped_at = atomic_load(&o->stopped_at);
    if (stopped_at == 0) {
        atomic_store(&o->stopped_at, now);
        stopped_at = now;
    }
    return now - stopped_at > OUTPUT_LOST_AFTER_US;
}

int output_start(output *o)
{
    if (o == NULL)
        return OUTPUT_ERR_INVAL;
    /* Urządzenia, które padło, nie wznawiamy — trzeba otworzyć wyjście od nowa. */
    if (output_is_lost(o))
        return OUTPUT_ERR_DEVICE;

    atomic_store(&o->running, true);
    if (ma_device_is_started(&o->device))
        return OUTPUT_OK;

    const ma_result result = ma_device_start(&o->device);
    if (result != MA_SUCCESS) {
        atomic_store(&o->running, false);
        return output_map_error(result);
    }
    return OUTPUT_OK;
}

int output_stop(output *o)
{
    if (o == NULL)
        return OUTPUT_ERR_INVAL;

    /*
     * Najpierw zakaz, potem urządzenie. Nawet jeśli miniaudio właśnie przełącza
     * urządzenie i za chwilę samo je wznowi, render nie zostanie już zawołane —
     * poleci cisza.
     */
    atomic_store(&o->running, false);
    atomic_store(&o->stopped_at, 0);

    int rc = OUTPUT_OK;
    if (ma_device_is_started(&o->device)) {
        const ma_result result = ma_device_stop(&o->device);
        if (result != MA_SUCCESS)
            rc = output_map_error(result);
    }

    /* Gwarancja z output.h: po powrocie render na pewno się nie wykonuje. */
    while (atomic_load(&o->in_render))
        g_usleep(200);
    return rc;
}
