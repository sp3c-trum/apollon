#include "gain.h"

float gain_from_volume(int volume)
{
    if (volume <= 0)
        return 0.0f;
    if (volume >= 100)
        return 1.0f;
    const float v = (float)volume / 100.0f;
    return v * v * v;
}

void gain_apply_ramp(float *buf, size_t frames, size_t channels, float from, float to)
{
    if (buf == NULL || frames == 0 || channels == 0)
        return;

    if (from == to) {
        if (to == 1.0f)
            return;
        const size_t samples = frames * channels;
        for (size_t i = 0; i < samples; i++)
            buf[i] *= to;
        return;
    }

    const float step = (to - from) / (float)frames;
    for (size_t i = 0; i + 1 < frames; i++) {
        const float g = from + step * (float)(i + 1);
        for (size_t ch = 0; ch < channels; ch++)
            buf[i * channels + ch] *= g;
    }
    /* Ostatnia ramka dokładnie `to`, bez błędu zaokrągleń. */
    for (size_t ch = 0; ch < channels; ch++)
        buf[(frames - 1) * channels + ch] *= to;
}
