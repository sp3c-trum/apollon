/*
 * platform/startup — to, co program musi zrobić na starcie inaczej na każdym
 * systemie: argumenty w UTF-8 i konsola rozumiejąca UTF-8.
 * Implementacje: platform/win32/startup.c i platform/posix/startup.c.
 */
#ifndef APOLLON_PLATFORM_STARTUP_H
#define APOLLON_PLATFORM_STARTUP_H

#include <stdbool.h>

#include "platform/error.h"

/*
 * Oddaje argumenty programu w UTF-8: *out to nowa tablica zakończona NULL-em,
 * *out_argc liczba jej elementów. Zwalnia wołający przez g_strfreev().
 * Przy błędzie *out = NULL.
 *
 * Na Windowsie argv z main() jest już przekodowane na stronę kodową systemu
 * i znaki spoza niej są stracone, dlatego argumenty są pobierane od systemu
 * na nowo, a argc i argv są pomijane. Liczba argumentów może się przy tym
 * różnić od argc z main() — dalej trzeba używać *out_argc.
 *
 * Argument, którego nie da się zapisać w UTF-8 (uszkodzona nazwa pliku), daje
 * PLATFORM_ERR_ENCODING.
 */
int platform_args_utf8(int argc, char **argv, int *out_argc, char ***out);

/*
 * Jeśli program pisze na konsolę, przestawia ją tak, żeby tekst UTF-8 z printf
 * wyświetlał się poprawnie, i przywraca jej ustawienie przy wyjściu (także po
 * Ctrl+C). Wołać raz, na początku main(). Gdy standardowe wyjście i wyjście
 * błędów idą do pliku albo potoku, nic nie robi.
 *
 * Ustawienie należy do okna konsoli, nie do procesu: dwa programy apollon
 * piszące naraz w tym samym oknie mogą sobie je nawzajem przywrócić za wcześnie.
 */
void platform_console_init(void);

/*
 * Dla programów bez okna konsoli (apollond): daje standardowym strumieniom
 * konsolę, gdy jej nie mają.
 *
 * Gdy stdout albo stderr już dokądś prowadzą (plik, potok, konsola), nic nie
 * robi i zwraca PLATFORM_OK — przekierowane wyjście (testy, `> plik`) zostaje
 * nietknięte. W przeciwnym razie podłącza się do konsoli procesu rodzica
 * (okno terminala, z którego uruchomiono program), a gdy jej nie ma i
 * `allow_new` — otwiera nowe okno konsoli. Potem stdin, stdout i stderr
 * prowadzą do tej konsoli, a jej strona kodowa jest ustawiona na UTF-8
 * (jak w platform_console_init()).
 *
 * PLATFORM_ERR_NOT_FOUND: konsoli nie było i nie wolno było jej otworzyć.
 * Na systemach bez tego rozróżnienia (POSIX) nic nie robi.
 */
int platform_console_attach(bool allow_new);

/*
 * Ctrl+C (i Ctrl+Break) nie kończy już procesu, tylko woła fn(user).
 * fn jest wołana z innego wątku (Windows) albo z obsługi sygnału (POSIX), więc
 * może tylko ustawić flagę albo przerwać blokującą operację, np.
 * platform_ipc_conn_shutdown(). Zamknięcie okna konsoli działa jak dawniej.
 * Kolejne wywołanie zastępuje poprzednią funkcję; fn == NULL przywraca
 * domyślną obsługę.
 */
void platform_on_interrupt(void (*fn)(void *user), void *user);

/*
 * Czy standardowe wyjście to okno terminala (a nie plik albo potok). Linię
 * postępu nadpisywaną przez '\r' ma sens pisać tylko wtedy.
 */
bool platform_stdout_is_terminal(void);

#endif
