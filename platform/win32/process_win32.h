/*
 * Szczegóły platform/win32/process.c dla innych plików z platform/win32/.
 */
#ifndef APOLLON_PLATFORM_WIN32_PROCESS_WIN32_H
#define APOLLON_PLATFORM_WIN32_PROCESS_WIN32_H

#include <windows.h>

#include "platform/process.h"

/* Uchwyt procesu (należy do platform_process, nie zamykać). */
HANDLE platform_process_win32_handle(platform_process *p);

#endif
