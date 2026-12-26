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

/* Sztuczne urządzenia backendu null (output_null_set_devices). */
static GMutex fake_lock;
static output_device *fake_devices;
static size_t fake_count;

struct output {
    char *fake_id; /* sztuczne urządzenie, na którym otwarto; NULL poza testami */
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

void output_devices_free(output_device *devices, size_t count)
{
    for (size_t i = 0; devices != NULL && i < count; i++) {
        g_free(devices[i].id);
        g_free(devices[i].name);
    }
    g_free(devices);
}

static output_device *devices_copy(const output_device *devices, size_t count)
{
    if (devices == NULL || count == 0)
        return NULL;
    output_device *copy = g_new0(output_device, count);
    for (size_t i = 0; i < count; i++) {
        copy[i].id = g_strdup(devices[i].id);
        copy[i].name = g_strdup(devices[i].name);
        copy[i].is_default = devices[i].is_default;
    }
    return copy;
}

void output_null_set_devices(const output_device *devices, size_t count)
{
    output_device *copy = devices_copy(devices, count);
    g_mutex_lock(&fake_lock);
    output_devices_free(fake_devices, fake_count);
    fake_devices = copy;
    fake_count = copy != NULL ? count : 0;
    g_mutex_unlock(&fake_lock);
}

static bool fake_present(const char *id)
{
    bool found = false;
    g_mutex_lock(&fake_lock);
    for (size_t i = 0; i < fake_count && !found; i++)
        found = strcmp(fake_devices[i].id, id) == 0;
    g_mutex_unlock(&fake_lock);
    return found;
}

/* id urządzenia jako napis UTF-8; NULL, gdy tego backendu nie umiemy zapisać. */
static char *device_id_text(ma_backend backend, const ma_device_id *id)
{
    switch (backend) {
    case ma_backend_wasapi: {
        glong len = 0;
        while (len < (glong)G_N_ELEMENTS(id->wasapi) && id->wasapi[len] != 0)
            len++;
        return g_utf16_to_utf8((const gunichar2 *)id->wasapi, len, NULL, NULL, NULL);
    }
    case ma_backend_pulseaudio:
        return g_strndup(id->pulse, sizeof(id->pulse));
    case ma_backend_alsa:
        return g_strndup(id->alsa, sizeof(id->alsa));
    default:
        return NULL;
    }
}

/* Backend z output_config; false = nieznana nazwa. */
static bool parse_backend(const char *name, bool *use_null)
{
    *use_null = name != NULL && strcmp(name, "null") == 0;
    return name == NULL || *use_null || strcmp(name, "default") == 0;
}

int output_devices(const char *backend, output_device **out, size_t *count)
{
    if (out == NULL || count == NULL)
        return OUTPUT_ERR_INVAL;
    *out = NULL;
    *count = 0;
    bool use_null = false;
    if (!parse_backend(backend, &use_null))
        return OUTPUT_ERR_UNSUPPORTED;
    if (use_null) {
        g_mutex_lock(&fake_lock);
        *out = devices_copy(fake_devices, fake_count);
        *count = fake_count;
        g_mutex_unlock(&fake_lock);
        return OUTPUT_OK;
    }

    ma_context context;
    ma_result result = ma_context_init(NULL, 0, NULL, &context);
    if (result != MA_SUCCESS)
        return output_map_error(result);

    ma_device_info *infos = NULL;
    ma_uint32 info_count = 0;
    if (context.backend != ma_backend_null)
        result = ma_context_get_devices(&context, &infos, &info_count, NULL, NULL);
    if (result == MA_SUCCESS && info_count > 0) {
        output_device *list = g_new0(output_device, info_count);
        size_t used = 0;
        for (ma_uint32 i = 0; i < info_count; i++) {
            char *id = device_id_text(context.backend, &infos[i].id);
            if (id == NULL || id[0] == '\0') {
                g_free(id);
                continue;
            }
            list[used].id = id;
            list[used].name = g_utf8_make_valid(infos[i].name, -1);
            list[used].is_default = infos[i].isDefault != MA_FALSE;
            used++;
        }
        *out = list;
        *count = used;
    }
    ma_context_uninit(&context);
    return result == MA_SUCCESS ? OUTPUT_OK : output_map_error(result);
}

/* Szuka urządzenia o id zapisanym jako napis (device_id_text). */
static int find_device(ma_context *context, const char *device, ma_device_id *id)
{
    ma_device_info *infos = NULL;
    ma_uint32 count = 0;
    const ma_result result = ma_context_get_devices(context, &infos, &count, NULL, NULL);
    if (result != MA_SUCCESS)
        return output_map_error(result);
    for (ma_uint32 i = 0; i < count; i++) {
        char *text = device_id_text(context->backend, &infos[i].id);
        const bool same = g_strcmp0(text, device) == 0;
        g_free(text);
        if (same) {
            *id = infos[i].id;
            return OUTPUT_OK;
        }
    }
    return OUTPUT_ERR_NO_DEVICE;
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
    if (!parse_backend(config->backend, &use_null))
        return OUTPUT_ERR_UNSUPPORTED;
    if (use_null && config->device != NULL && !fake_present(config->device))
        return OUTPUT_ERR_NO_DEVICE;

    output *o = calloc(1, sizeof(*o));
    if (o == NULL)
        return OUTPUT_ERR_NOMEM;
    o->render = config->render;
    o->user = config->user;
    o->channels = config->channels;
    atomic_init(&o->running, false);
    atomic_init(&o->in_render, false);
    atomic_init(&o->stopped_at, 0);
    if (use_null)
        o->fake_id = g_strdup(config->device);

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

    ma_device_id device_id;
    if (!use_null && config->device != NULL) {
        const int rc = find_device(&o->context, config->device, &device_id);
        if (rc != OUTPUT_OK) {
            output_close(o);
            return rc;
        }
    }

    /*
     * Prosimy o float32 w formacie utworu; miniaudio przelicza na format
     * urządzenia (tryb współdzielony) i przycina próbki do pełnej skali.
     */
    ma_device_config device_config = ma_device_config_init(ma_device_type_playback);
    if (!use_null && config->device != NULL)
        device_config.playback.pDeviceID = &device_id;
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
    g_free(o->fake_id);
    free(o);
}

bool output_is_lost(output *o)
{
    if (o == NULL || !atomic_load(&o->running))
        return false;
    if (o->fake_id != NULL && !fake_present(o->fake_id))
        return true;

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
    if (output_is_lost(o) || (o->fake_id != NULL && !fake_present(o->fake_id)))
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
