/*
 * platform/ipc — transport IPC między apollond a klientami: strumień bajtów
 * pod nazwą widoczną tylko dla bieżącego użytkownika.
 *
 * Windows: named pipe \\.\pipe\<nazwa> (platform/win32/ipc.c).
 * POSIX: na razie sam szkielet, każda funkcja zwraca PLATFORM_ERR_UNSUPPORTED
 * (platform/posix/ipc.c); docelowo gniazdo Unix.
 *
 * Ta warstwa nie zna protokołu ani wątków: daje blokujące accept/read/write,
 * które da się przerwać z innego wątku. Sesje i wątki są w daemon/ipc_server.c.
 */
#ifndef APOLLON_PLATFORM_IPC_H
#define APOLLON_PLATFORM_IPC_H

#include <stddef.h>

#include "platform/error.h"
#include "platform/process.h"

typedef struct platform_ipc_server platform_ipc_server;
typedef struct platform_ipc_conn platform_ipc_conn;

/*
 * Nazwa logiczna to np. "apollon-mikołaj": niepusty UTF-8 bez '\', '/' i znaków
 * sterujących, najwyżej 200 bajtów. Pełny adres (\\.\pipe\...) składa
 * implementacja.
 */

/* Domyślna nazwa: "apollon-<nazwa użytkownika>". *out zwalnia g_free(). */
int platform_ipc_default_name(char **out);

/* Adres w postaci do pokazania człowiekowi, np. "\\.\pipe\apollon-ola". g_free(). */
int platform_ipc_describe(const char *name, char **out);

/*
 * Zaczyna nasłuch. Dostęp ma wyłącznie użytkownik, który uruchomił proces.
 * PLATFORM_ERR_BUSY: ktoś już słucha pod tą nazwą (drugi apollond).
 */
int platform_ipc_server_new(const char *name, platform_ipc_server **out);

/*
 * Czeka na klienta. timeout_ms < 0 = bez limitu. Wołać z jednego wątku.
 *   PLATFORM_OK          — *out to nowe połączenie (zwalnia platform_ipc_conn_free())
 *   PLATFORM_ERR_TIMEOUT — nikt się nie połączył; można wołać ponownie
 *   PLATFORM_ERR_CLOSED  — wywołano platform_ipc_server_shutdown()
 */
int platform_ipc_server_accept(platform_ipc_server *s, int timeout_ms, platform_ipc_conn **out);

/* Przerywa trwające i wszystkie następne accept. Wolno wołać z dowolnego wątku. */
void platform_ipc_server_shutdown(platform_ipc_server *s);

/* Kończy nasłuch i zwalnia nazwę. Żaden wątek nie może już być w accept. NULL dozwolony. */
void platform_ipc_server_free(platform_ipc_server *s);

/*
 * Gotowość serwera po starcie — bez odpytywania. Windows: nazwane zdarzenie
 * Local\apollon-ready-<nazwa> (manual-reset, dostęp tylko dla właściciela);
 * platform_ipc_server_new ustawia je, gdy pierwsza instancja potoku już
 * przyjmuje połączenia. Klient otwiera je (i zeruje) PRZED uruchomieniem
 * serwera, więc nie przegapi sygnału, i czeka na nie razem z uchwytem procesu:
 *   PLATFORM_OK          — serwer słucha (połącz się; zdarzenie mógł też ustawić
 *                          inny serwer o tej nazwie, więc połączenie może jeszcze
 *                          zawieść — wtedy zwykłe ponawianie)
 *   PLATFORM_ERR_CLOSED  — proces skończył się wcześniej (kod: platform_process_exited)
 *   PLATFORM_ERR_TIMEOUT — upłynęło timeout_ms
 * posix: open zwraca PLATFORM_ERR_UNSUPPORTED — wołający ponawia połączenie.
 */
typedef struct platform_ipc_ready platform_ipc_ready;
int platform_ipc_ready_open(const char *name, platform_ipc_ready **out);
int platform_ipc_ready_wait(platform_ipc_ready *r, platform_process *proc, int timeout_ms);
void platform_ipc_ready_free(platform_ipc_ready *r); /* NULL dozwolony */

/*
 * Łączy się z serwerem. timeout_ms mówi, ile czekać na jego pojawienie się:
 * 0 = wcale (PLATFORM_ERR_NOT_FOUND, gdy nikt nie słucha). Gdy serwer działa,
 * ale chwilowo nie ma wolnego miejsca, funkcja czeka co najmniej 2 s
 * (PLATFORM_ERR_TIMEOUT).
 */
int platform_ipc_connect(const char *name, int timeout_ms, platform_ipc_conn **out);

/*
 * Połączenie: jeden wątek może czytać i jeden pisać, także jednocześnie.
 *
 * read: czeka na dane i oddaje 1..cap bajtów (*n > 0) albo PLATFORM_ERR_CLOSED,
 * gdy druga strona się rozłączyła lub wywołano platform_ipc_conn_shutdown().
 *
 * write: wysyła wszystkie `len` bajtów. timeout_ms < 0 = bez limitu. Po
 * PLATFORM_ERR_TIMEOUT (odbiorca nie czyta) część danych mogła już pójść, więc
 * połączenie nadaje się tylko do zamknięcia.
 */
int platform_ipc_conn_read(platform_ipc_conn *c, void *buf, size_t cap, size_t *n);
int platform_ipc_conn_write(platform_ipc_conn *c, const void *buf, size_t len, int timeout_ms);

/* Przerywa trwające i następne read/write (PLATFORM_ERR_CLOSED). Z dowolnego wątku. */
void platform_ipc_conn_shutdown(platform_ipc_conn *c);

/*
 * Przerywa tylko odczyt: trwające i następne read zwracają PLATFORM_ERR_CLOSED,
 * a zapis działa dalej. Tak kończy się sesję, której trzeba jeszcze dosłać
 * odpowiedź. Z dowolnego wątku.
 */
void platform_ipc_conn_shutdown_read(platform_ipc_conn *c);

/*
 * Zamyka połączenie. Dane już wysłane druga strona nadal może doczytać.
 * Żaden wątek nie może być w read/write. NULL dozwolony.
 */
void platform_ipc_conn_free(platform_ipc_conn *c);

#endif
