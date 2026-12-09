/*
 * Szczegóły platform/win32/ipc.c dla innych plików z platform/win32/.
 */
#ifndef APOLLON_PLATFORM_WIN32_IPC_WIN32_H
#define APOLLON_PLATFORM_WIN32_IPC_WIN32_H

#include <windows.h>

#include "platform/ipc.h"

/* Uchwyt pipe połączenia (należy do połączenia, nie zamykać). */
HANDLE platform_ipc_conn_win32_handle(platform_ipc_conn *c);

#endif
