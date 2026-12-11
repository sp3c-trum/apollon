/*
 * gain — wzmocnienie próbek z płynną zmianą głośności.
 *
 * Czysta arytmetyka bez stanu, alokacji, blokad i I/O: wolno ją wołać
 * z wątku audio.
 */
#ifndef APOLLON_GAIN_H
#define APOLLON_GAIN_H

#include <stddef.h>

/*
 * Mnoży `frames` ramek (po `channels` próbek, przeplatanych) przez wzmocnienie
 * przechodzące liniowo od `from` do `to`: ramka i (od 0) dostaje
 * from + (to - from) * (i + 1) / frames. Ostatnia ramka ma więc dokładnie
 * `to` i następny bufor może zacząć od tej wartości bez skoku.
 *
 * Gdy from == to, każda próbka jest mnożona przez tę samą wartość, a przy 1.0
 * bufor zostaje nietknięty.
 */
void gain_apply_ramp(float *buf, size_t frames, size_t channels, float from, float to);

/*
 * Wzmocnienie dla głośności z protokołu (0–100, poza zakresem przycinane):
 * krzywa percepcyjna (volume / 100)³ — 50 to ok. −18 dB, 30 ok. −31 dB,
 * 0 to cisza. Suwak brzmi równomiernie, a ciche poziomy mają drobne kroki.
 */
float gain_from_volume(int volume);

#endif
