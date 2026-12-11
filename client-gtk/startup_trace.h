/*
 * Oś czasu startu GUI (bez GTK). Przy APOLLON_STARTUP_TRACE=1 każdy
 * startup_trace_mark() wypisuje na stderr wiersz
 *   apollon-start: <ms od wejścia do main> <nazwa>
 * a przy APOLLON_STARTUP_TRACE=exit program po znaczniku „gotowe” sam się
 * kończy (test gui-startup-perf). APOLLON_STARTUP_TRACE_FILE=<plik>: wiersze
 * dopisywane do pliku zamiast na stderr (GUI podpina się pod konsolę rodzica,
 * więc potok stderr nie dostaje wyjścia). Bez zmiennej nic nie kosztuje.
 */
#ifndef APOLLON_GUI_STARTUP_TRACE_H
#define APOLLON_GUI_STARTUP_TRACE_H

#include <glib.h>

/* Pierwsza instrukcja main(): zapamiętuje chwilę startu, czyta zmienną. */
void startup_trace_init(void);

gboolean startup_trace_enabled(void);
gboolean startup_trace_exit_when_ready(void);

/* Czas od startu w ms; wypisuje wiersz, gdy włączone. */
double startup_trace_mark(const char *name);

#endif
