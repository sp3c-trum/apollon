/*
 * cover_cache — miniatury okładek dla GUI: pliki
 * <katalog bazy>/covers/<hash>_<256|512>.jpg (docs/DATABASE.md, Miniatury),
 * dekodowane w wątku tła (GTask), trzymane w LRU z budżetem bajtów.
 *
 * - To samo żądanie (hash, rozmiar) w toku nie jest dublowane.
 * - cover_cache_cancel() (unbind karty) odwołuje swoje żądanie; gdy nikt już
 *   nie czeka, dekodowanie jest anulowane.
 * - Brak pliku nie jest zapamiętywany: następne żądanie czyta dysk od nowa
 *   (miniatury dochodzą w trakcie skanu).
 *
 * Tylko z wątku, który stworzył pamięć (wątek GTK).
 */
#ifndef APOLLON_GUI_COVER_CACHE_H
#define APOLLON_GUI_COVER_CACHE_H

#include <gtk/gtk.h>

/*
 * Budżet automatyczny: 2 × bajty tekstur kart dowiązanych teraz do okładek
 * (zapas na przewijanie wstecz), w granicach MIN…MAX. Siatka GTK trzyma ok.
 * 250 dowiązanych kart, a stały budżet 96 MB przy 512 px (1 MB na okładkę)
 * wyrzucał okładki, które za chwilę znów były potrzebne.
 */
#define COVER_CACHE_BUDGET_AUTO 0u
#define COVER_CACHE_BUDGET_MIN (64u * 1024u * 1024u)
#define COVER_CACHE_BUDGET_MAX (192u * 1024u * 1024u)

typedef struct cover_cache cover_cache;

/*
 * covers_dir: katalog miniatur (UTF-8). budget: bajty tekstur (RGBA) albo
 * COVER_CACHE_BUDGET_AUTO.
 */
cover_cache *cover_cache_new(const char *covers_dir, gsize budget);

/* Budżet automatyczny dla held_bytes bajtów tekstur dowiązanych kart. */
gsize cover_cache_budget_for(gsize held_bytes);

/*
 * Karta pokazująca okładki rozmiaru size: hold przy bind, release przy unbind
 * (z tym samym size). Steruje budżetem automatycznym.
 */
void cover_cache_hold(cover_cache *c, int size);
void cover_cache_release(cover_cache *c, int size);

/* Bieżący budżet w bajtach. */
gsize cover_cache_budget(cover_cache *c);
/* Anuluje wszystkie żądania (ich callbacki już nie przyjdą). NULL dozwolony. */
void cover_cache_free(cover_cache *c);

/* Rozmiar miniatury dla współczynnika skali ekranu: 256, a od 2 — 512. */
int cover_cache_size_for_scale(int scale);

/* Plik miniatury: <katalog okładek>/<hash>_<size>.jpg (daemon/covers.c). g_free(). */
char *cover_cache_path(cover_cache *c, const char *hash, int size);

/* Trafienie w pamięci (nowa referencja) albo NULL; trafienie odświeża pozycję w LRU. */
GdkTexture *cover_cache_lookup(cover_cache *c, const char *hash, int size);

/* texture: NULL, gdy pliku nie ma albo nie da się go odczytać (bez referencji). */
typedef void (*cover_cache_fn)(GdkTexture *texture, gpointer user);

/*
 * Wczytuje w tle; fn przyjdzie później z pętli głównej, chyba że żądanie
 * zostanie odwołane. Zwraca numer żądania (> 0) do cover_cache_cancel().
 */
guint cover_cache_request(cover_cache *c, const char *hash, int size, cover_cache_fn fn,
                          gpointer user);
/* 0 i numer już zakończonego żądania są ignorowane. */
void cover_cache_cancel(cover_cache *c, guint id);

/* Do testów: tekstury w pamięci, ich bajty, rozpoczęte dekodowania. */
guint cover_cache_count(cover_cache *c);
gsize cover_cache_bytes(cover_cache *c);
guint cover_cache_decodes(cover_cache *c);
guint cover_cache_pending(cover_cache *c);

#endif
