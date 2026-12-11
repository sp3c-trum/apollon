/*
 * Transport IPC na named pipe.
 *
 * Wszystkie uchwyty są otwierane z FILE_FLAG_OVERLAPPED wyłącznie po to, żeby
 * czekanie dało się przerwać: każda operacja czeka naraz na swoje zdarzenie
 * i na zdarzenie "stop" ustawiane przez *_shutdown().
 */
#include "platform/ipc.h"
#include "platform/win32/ipc_win32.h"
#include "platform/win32/process_win32.h"

#include <stdbool.h>
#include <string.h>

#include <glib.h>
#include <windows.h>

#include <lmcons.h>
#include <sddl.h>

#define PIPE_PREFIX "\\\\.\\pipe\\"
#define PIPE_BUFFER_SIZE 65536
#define NAME_MAX_BYTES 200
#define DEFAULT_NAME_PREFIX "apollon-"

/* Ile co najmniej czekać, gdy serwer działa, ale nie ma wolnej instancji pipe. */
#define BUSY_WAIT_MS 2000
#define CONNECT_POLL_MS 10
#define WRITE_CHUNK ((size_t)1 << 20)

struct platform_ipc_server {
    wchar_t *path;
    PSECURITY_DESCRIPTOR security; /* LocalFree() */
    HANDLE listening;              /* instancja czekająca na klienta albo INVALID_HANDLE_VALUE */
    HANDLE stop_event;
    HANDLE io_event;
    OVERLAPPED connect_io;
    bool connect_pending; /* ConnectNamedPipe trwa (także między wywołaniami accept) */
    HANDLE ready_event;   /* Local\\apollon-ready-<nazwa>, ustawione po utworzeniu potoku */
};

struct platform_ipc_conn {
    HANDLE pipe;
    HANDLE stop_event;      /* przerywa zapis */
    HANDLE read_stop_event; /* przerywa odczyt; ustawiane także razem ze stop_event */
    HANDLE read_event;
    HANDLE write_event;
};

HANDLE platform_ipc_conn_win32_handle(platform_ipc_conn *c)
{
    return c != NULL ? c->pipe : INVALID_HANDLE_VALUE;
}

static bool name_valid(const char *name)
{
    if (name == NULL || name[0] == '\0')
        return false;

    size_t len = strlen(name);
    if (len > NAME_MAX_BYTES || !g_utf8_validate(name, (gssize)len, NULL))
        return false;
    for (const unsigned char *p = (const unsigned char *)name; *p != '\0'; p++) {
        if (*p < 0x20 || *p == 0x7f || *p == '\\' || *p == '/')
            return false;
    }
    return true;
}

static int pipe_path_utf8(const char *name, char **out)
{
    if (!name_valid(name))
        return PLATFORM_ERR_INVAL;
    *out = g_strconcat(PIPE_PREFIX, name, NULL);
    return PLATFORM_OK;
}

static int pipe_path(const char *name, wchar_t **out)
{
    char *utf8 = NULL;
    int rc = pipe_path_utf8(name, &utf8);
    if (rc != PLATFORM_OK)
        return rc;

    *out = (wchar_t *)g_utf8_to_utf16(utf8, -1, NULL, NULL, NULL);
    g_free(utf8);
    return *out != NULL ? PLATFORM_OK : PLATFORM_ERR_ENCODING;
}

#define READY_PREFIX "Local\\apollon-ready-"

/* Nazwane zdarzenie gotowości (manual-reset); NULL przy błędzie. */
static HANDLE ready_event_open(const char *name, PSECURITY_DESCRIPTOR security)
{
    if (!name_valid(name))
        return NULL;
    char *utf8 = g_strconcat(READY_PREFIX, name, NULL);
    wchar_t *wide = (wchar_t *)g_utf8_to_utf16(utf8, -1, NULL, NULL, NULL);
    g_free(utf8);
    if (wide == NULL)
        return NULL;
    SECURITY_ATTRIBUTES sa = {sizeof(sa), security, FALSE};
    HANDLE ev = CreateEventW(security != NULL ? &sa : NULL, TRUE, FALSE, wide);
    g_free(wide);
    return ev;
}

int platform_ipc_default_name(char **out)
{
    if (out == NULL)
        return PLATFORM_ERR_INVAL;
    *out = NULL;

    wchar_t wide[UNLEN + 1];
    DWORD size = G_N_ELEMENTS(wide);
    if (!GetUserNameW(wide, &size))
        return PLATFORM_ERR_IO;

    char *user = g_utf16_to_utf8((const gunichar2 *)wide, -1, NULL, NULL, NULL);
    if (user == NULL)
        return PLATFORM_ERR_ENCODING;

    /* Nazwa pipe przyjmuje dowolne znaki poza '\'; resztę zostawiamy bez zmian. */
    for (unsigned char *p = (unsigned char *)user; *p != '\0'; p++) {
        if (*p < 0x20 || *p == 0x7f || *p == '\\' || *p == '/')
            *p = '_';
    }

    char *name = g_strconcat(DEFAULT_NAME_PREFIX, user, NULL);
    g_free(user);
    if (!name_valid(name)) {
        g_free(name);
        return PLATFORM_ERR_IO;
    }
    *out = name;
    return PLATFORM_OK;
}

int platform_ipc_describe(const char *name, char **out)
{
    if (out == NULL)
        return PLATFORM_ERR_INVAL;
    *out = NULL;
    return pipe_path_utf8(name, out);
}

/* Deskryptor bezpieczeństwa: pełny dostęp dla użytkownika procesu, nikt inny. */
static int owner_only_security(PSECURITY_DESCRIPTOR *out)
{
    HANDLE token = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return PLATFORM_ERR_IO;

    int rc = PLATFORM_ERR_IO;
    TOKEN_USER *user = NULL;
    char *sid = NULL;
    char *sddl = NULL;

    DWORD size = 0;
    GetTokenInformation(token, TokenUser, NULL, 0, &size);
    if (size == 0)
        goto out;
    user = g_try_malloc(size);
    if (user == NULL) {
        rc = PLATFORM_ERR_NOMEM;
        goto out;
    }
    if (!GetTokenInformation(token, TokenUser, user, size, &size))
        goto out;
    if (!ConvertSidToStringSidA(user->User.Sid, &sid))
        goto out;

    /* D:P — lista chroniona przed dziedziczeniem; jedyny wpis: GENERIC_ALL dla tego SID. */
    sddl = g_strdup_printf("D:P(A;;GA;;;%s)", sid);
    if (ConvertStringSecurityDescriptorToSecurityDescriptorA(sddl, SDDL_REVISION_1, out, NULL))
        rc = PLATFORM_OK;

out:
    g_free(sddl);
    if (sid != NULL)
        LocalFree(sid);
    g_free(user);
    CloseHandle(token);
    return rc;
}

static int create_instance(platform_ipc_server *s, bool first, HANDLE *out)
{
    SECURITY_ATTRIBUTES attrs = {
        .nLength = sizeof(attrs),
        .lpSecurityDescriptor = s->security,
        .bInheritHandle = FALSE,
    };
    DWORD open_mode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED;
    if (first)
        open_mode |= FILE_FLAG_FIRST_PIPE_INSTANCE;

    HANDLE pipe = CreateNamedPipeW(
        s->path, open_mode,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        PIPE_UNLIMITED_INSTANCES, PIPE_BUFFER_SIZE, PIPE_BUFFER_SIZE, 0, &attrs);
    if (pipe == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        /* Z flagą FIRST_PIPE_INSTANCE istniejąca nazwa daje ACCESS_DENIED. */
        if (first && (err == ERROR_ACCESS_DENIED || err == ERROR_PIPE_BUSY))
            return PLATFORM_ERR_BUSY;
        return PLATFORM_ERR_IO;
    }
    *out = pipe;
    return PLATFORM_OK;
}

static int conn_new(HANDLE pipe, platform_ipc_conn **out)
{
    platform_ipc_conn *c = g_try_malloc0(sizeof(*c));
    if (c == NULL)
        return PLATFORM_ERR_NOMEM;

    c->pipe = INVALID_HANDLE_VALUE;
    c->stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    c->read_stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    c->read_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    c->write_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (c->stop_event == NULL || c->read_stop_event == NULL || c->read_event == NULL ||
        c->write_event == NULL) {
        platform_ipc_conn_free(c);
        return PLATFORM_ERR_IO;
    }
    c->pipe = pipe; /* dopiero teraz: przy porażce wyżej uchwyt zostaje u wołającego */
    *out = c;
    return PLATFORM_OK;
}

int platform_ipc_server_new(const char *name, platform_ipc_server **out)
{
    if (out == NULL)
        return PLATFORM_ERR_INVAL;
    *out = NULL;

    wchar_t *path = NULL;
    int rc = pipe_path(name, &path);
    if (rc != PLATFORM_OK)
        return rc;

    platform_ipc_server *s = g_try_malloc0(sizeof(*s));
    if (s == NULL) {
        g_free(path);
        return PLATFORM_ERR_NOMEM;
    }
    s->path = path;
    s->listening = INVALID_HANDLE_VALUE;

    rc = owner_only_security(&s->security);
    if (rc == PLATFORM_OK) {
        s->stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
        s->io_event = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (s->stop_event == NULL || s->io_event == NULL)
            rc = PLATFORM_ERR_IO;
    }
    if (rc == PLATFORM_OK)
        rc = create_instance(s, true, &s->listening);
    if (rc != PLATFORM_OK) {
        platform_ipc_server_free(s);
        return rc;
    }
    /* Potok przyjmuje już połączenia: klient czekający na start może się łączyć. */
    s->ready_event = ready_event_open(name, s->security);
    if (s->ready_event != NULL)
        SetEvent(s->ready_event);

    *out = s;
    return PLATFORM_OK;
}

static void close_listening(platform_ipc_server *s)
{
    if (s->listening == INVALID_HANDLE_VALUE)
        return;
    if (s->connect_pending) {
        /* System pisze do connect_io do końca operacji, więc trzeba na niego poczekać. */
        DWORD ignored = 0;
        CancelIoEx(s->listening, &s->connect_io);
        GetOverlappedResult(s->listening, &s->connect_io, &ignored, TRUE);
        s->connect_pending = false;
    }
    CloseHandle(s->listening);
    s->listening = INVALID_HANDLE_VALUE;
}

int platform_ipc_server_accept(platform_ipc_server *s, int timeout_ms, platform_ipc_conn **out)
{
    if (out == NULL)
        return PLATFORM_ERR_INVAL;
    *out = NULL;
    if (s == NULL)
        return PLATFORM_ERR_INVAL;

    for (;;) {
        if (WaitForSingleObject(s->stop_event, 0) == WAIT_OBJECT_0)
            return PLATFORM_ERR_CLOSED;

        if (s->listening == INVALID_HANDLE_VALUE) {
            int rc = create_instance(s, false, &s->listening);
            if (rc != PLATFORM_OK)
                return rc;
        }

        bool connected = false;
        if (!s->connect_pending) {
            memset(&s->connect_io, 0, sizeof(s->connect_io));
            s->connect_io.hEvent = s->io_event;
            ResetEvent(s->io_event);

            if (ConnectNamedPipe(s->listening, &s->connect_io)) {
                connected = true;
            } else {
                DWORD err = GetLastError();
                if (err == ERROR_IO_PENDING) {
                    s->connect_pending = true;
                } else if (err == ERROR_PIPE_CONNECTED) {
                    connected = true; /* klient połączył się, zanim zaczęliśmy czekać */
                } else if (err == ERROR_NO_DATA) {
                    close_listening(s); /* połączył się i od razu rozłączył */
                    continue;
                } else {
                    return PLATFORM_ERR_IO;
                }
            }
        }

        if (s->connect_pending) {
            HANDLE handles[2] = {s->stop_event, s->io_event};
            DWORD waited = WaitForMultipleObjects(2, handles, FALSE,
                                                  timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms);
            if (waited == WAIT_OBJECT_0)
                return PLATFORM_ERR_CLOSED;
            if (waited == WAIT_TIMEOUT)
                return PLATFORM_ERR_TIMEOUT; /* operacja trwa dalej do następnego accept */
            if (waited != WAIT_OBJECT_0 + 1)
                return PLATFORM_ERR_IO;

            s->connect_pending = false;
            DWORD ignored = 0;
            if (!GetOverlappedResult(s->listening, &s->connect_io, &ignored, FALSE)) {
                close_listening(s);
                continue;
            }
            connected = true;
        }

        if (connected) {
            HANDLE pipe = s->listening;
            s->listening = INVALID_HANDLE_VALUE;
            /*
             * Następna instancja powstaje, zanim oddamy połączoną: kolejni
             * klienci nie trafiają w pustkę. Gdyby się nie udało, spróbuje
             * jeszcze raz następne accept (nazwę trzyma połączona instancja).
             */
            (void)create_instance(s, false, &s->listening);

            int rc = conn_new(pipe, out);
            if (rc != PLATFORM_OK)
                CloseHandle(pipe);
            return rc;
        }
    }
}

void platform_ipc_server_shutdown(platform_ipc_server *s)
{
    if (s != NULL)
        SetEvent(s->stop_event);
}

void platform_ipc_server_free(platform_ipc_server *s)
{
    if (s == NULL)
        return;

    close_listening(s);
    if (s->stop_event != NULL)
        CloseHandle(s->stop_event);
    if (s->io_event != NULL)
        CloseHandle(s->io_event);
    if (s->ready_event != NULL) {
        ResetEvent(s->ready_event); /* inni mogą trzymać zdarzenie dłużej niż serwer */
        CloseHandle(s->ready_event);
    }
    if (s->security != NULL)
        LocalFree(s->security);
    g_free(s->path);
    g_free(s);
}

struct platform_ipc_ready {
    HANDLE event;
};

int platform_ipc_ready_open(const char *name, platform_ipc_ready **out)
{
    if (out == NULL)
        return PLATFORM_ERR_INVAL;
    *out = NULL;
    PSECURITY_DESCRIPTOR security = NULL;
    int rc = owner_only_security(&security);
    if (rc != PLATFORM_OK)
        return rc;
    HANDLE ev = ready_event_open(name, security);
    LocalFree(security);
    if (ev == NULL)
        return name_valid(name) ? PLATFORM_ERR_IO : PLATFORM_ERR_INVAL;
    /* Zostałe po serwerze, który już się skończył (ktoś trzymał zdarzenie). */
    ResetEvent(ev);
    platform_ipc_ready *r = g_new0(platform_ipc_ready, 1);
    r->event = ev;
    *out = r;
    return PLATFORM_OK;
}

int platform_ipc_ready_wait(platform_ipc_ready *r, platform_process *proc, int timeout_ms)
{
    if (r == NULL)
        return PLATFORM_ERR_INVAL;
    HANDLE handles[2] = {r->event, platform_process_win32_handle(proc)};
    const DWORD n = handles[1] != NULL ? 2 : 1;
    const DWORD w =
        WaitForMultipleObjects(n, handles, FALSE, timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms);
    if (w == WAIT_OBJECT_0)
        return PLATFORM_OK;
    if (n == 2 && w == WAIT_OBJECT_0 + 1)
        return PLATFORM_ERR_CLOSED;
    return w == WAIT_TIMEOUT ? PLATFORM_ERR_TIMEOUT : PLATFORM_ERR_IO;
}

void platform_ipc_ready_free(platform_ipc_ready *r)
{
    if (r == NULL)
        return;
    CloseHandle(r->event);
    g_free(r);
}

int platform_ipc_connect(const char *name, int timeout_ms, platform_ipc_conn **out)
{
    if (out == NULL)
        return PLATFORM_ERR_INVAL;
    *out = NULL;

    wchar_t *path = NULL;
    int rc = pipe_path(name, &path);
    if (rc != PLATFORM_OK)
        return rc;

    const ULONGLONG start = GetTickCount64();
    const ULONGLONG appear_limit = timeout_ms > 0 ? (ULONGLONG)timeout_ms : 0;
    const ULONGLONG busy_limit = appear_limit > BUSY_WAIT_MS ? appear_limit : BUSY_WAIT_MS;

    for (;;) {
        /*
         * SECURITY_IDENTIFICATION: serwer może sprawdzić, kim jesteśmy, ale nie
         * może działać w naszym imieniu (gdyby pod nazwą siedział ktoś obcy).
         */
        HANDLE pipe = CreateFileW(
            path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
        if (pipe != INVALID_HANDLE_VALUE) {
            rc = conn_new(pipe, out);
            if (rc != PLATFORM_OK)
                CloseHandle(pipe);
            break;
        }

        DWORD err = GetLastError();
        const ULONGLONG elapsed = GetTickCount64() - start;
        if (err == ERROR_FILE_NOT_FOUND) {
            if (elapsed >= appear_limit) {
                rc = PLATFORM_ERR_NOT_FOUND;
                break;
            }
            Sleep(CONNECT_POLL_MS);
        } else if (err == ERROR_PIPE_BUSY) {
            if (elapsed >= busy_limit) {
                rc = PLATFORM_ERR_TIMEOUT;
                break;
            }
            WaitNamedPipeW(path, 50);
        } else {
            rc = PLATFORM_ERR_IO;
            break;
        }
    }

    g_free(path);
    return rc;
}

static int map_error(DWORD err)
{
    switch (err) {
    case ERROR_BROKEN_PIPE:
    case ERROR_PIPE_NOT_CONNECTED:
    case ERROR_NO_DATA:
    case ERROR_HANDLE_EOF:
    case ERROR_OPERATION_ABORTED:
        return PLATFORM_ERR_CLOSED;
    default:
        return PLATFORM_ERR_IO;
    }
}

/*
 * Doprowadza do końca operację zaczętą przez ReadFile/WriteFile: czeka na nią,
 * na zdarzenie `stop` albo na limit czasu. `started` i `start_error` to wynik
 * samego wywołania ReadFile/WriteFile.
 */
static int finish_io(platform_ipc_conn *c, HANDLE stop, OVERLAPPED *io, BOOL started,
                     DWORD start_error, DWORD timeout, DWORD *transferred)
{
    *transferred = 0;

    int interrupted = PLATFORM_OK;
    if (!started) {
        if (start_error != ERROR_IO_PENDING)
            return map_error(start_error);

        HANDLE handles[2] = {stop, io->hEvent};
        DWORD waited = WaitForMultipleObjects(2, handles, FALSE, timeout);
        if (waited != WAIT_OBJECT_0 + 1) {
            if (waited == WAIT_OBJECT_0)
                interrupted = PLATFORM_ERR_CLOSED;
            else if (waited == WAIT_TIMEOUT)
                interrupted = PLATFORM_ERR_TIMEOUT;
            else
                interrupted = PLATFORM_ERR_IO;
            CancelIoEx(c->pipe, io);
        }
    }

    /* Także po anulowaniu: system pisze do `io` do samego końca operacji. */
    BOOL ok = GetOverlappedResult(c->pipe, io, transferred, TRUE);
    if (interrupted != PLATFORM_OK)
        return interrupted;
    return ok ? PLATFORM_OK : map_error(GetLastError());
}

static bool is_set(HANDLE event)
{
    return WaitForSingleObject(event, 0) == WAIT_OBJECT_0;
}

int platform_ipc_conn_read(platform_ipc_conn *c, void *buf, size_t cap, size_t *n)
{
    if (n == NULL)
        return PLATFORM_ERR_INVAL;
    *n = 0;
    if (c == NULL || buf == NULL || cap == 0)
        return PLATFORM_ERR_INVAL;

    const DWORD want = cap > WRITE_CHUNK ? (DWORD)WRITE_CHUNK : (DWORD)cap;
    for (;;) {
        if (is_set(c->read_stop_event))
            return PLATFORM_ERR_CLOSED;

        OVERLAPPED io = {0};
        io.hEvent = c->read_event;
        ResetEvent(c->read_event);

        BOOL started = ReadFile(c->pipe, buf, want, NULL, &io);
        DWORD got = 0;
        int rc = finish_io(c, c->read_stop_event, &io, started, started ? 0 : GetLastError(),
                           INFINITE, &got);
        if (rc != PLATFORM_OK)
            return rc;
        if (got > 0) { /* zapis zera bajtów po drugiej stronie nie jest końcem strumienia */
            *n = got;
            return PLATFORM_OK;
        }
    }
}

int platform_ipc_conn_write(platform_ipc_conn *c, const void *buf, size_t len, int timeout_ms)
{
    if (c == NULL || (buf == NULL && len > 0))
        return PLATFORM_ERR_INVAL;

    const ULONGLONG start = GetTickCount64();
    const unsigned char *data = buf;
    size_t sent = 0;

    while (sent < len) {
        if (is_set(c->stop_event))
            return PLATFORM_ERR_CLOSED;

        DWORD wait = INFINITE;
        if (timeout_ms >= 0) {
            const ULONGLONG elapsed = GetTickCount64() - start;
            if (elapsed >= (ULONGLONG)timeout_ms)
                return PLATFORM_ERR_TIMEOUT;
            wait = (DWORD)((ULONGLONG)timeout_ms - elapsed);
        }

        OVERLAPPED io = {0};
        io.hEvent = c->write_event;
        ResetEvent(c->write_event);

        const size_t left = len - sent;
        const DWORD chunk = left > WRITE_CHUNK ? (DWORD)WRITE_CHUNK : (DWORD)left;
        BOOL started = WriteFile(c->pipe, data + sent, chunk, NULL, &io);
        DWORD written = 0;
        int rc =
            finish_io(c, c->stop_event, &io, started, started ? 0 : GetLastError(), wait, &written);
        if (rc != PLATFORM_OK)
            return rc;
        sent += written;
    }
    return PLATFORM_OK;
}

void platform_ipc_conn_shutdown(platform_ipc_conn *c)
{
    if (c != NULL) {
        SetEvent(c->stop_event);
        SetEvent(c->read_stop_event);
    }
}

void platform_ipc_conn_shutdown_read(platform_ipc_conn *c)
{
    if (c != NULL)
        SetEvent(c->read_stop_event);
}

void platform_ipc_conn_free(platform_ipc_conn *c)
{
    if (c == NULL)
        return;

    /*
     * Samo CloseHandle, bez DisconnectNamedPipe: druga strona może jeszcze
     * doczytać to, co zostało wysłane (np. odpowiedź na "quit").
     */
    if (c->pipe != INVALID_HANDLE_VALUE && c->pipe != NULL)
        CloseHandle(c->pipe);
    if (c->stop_event != NULL)
        CloseHandle(c->stop_event);
    if (c->read_stop_event != NULL)
        CloseHandle(c->read_stop_event);
    if (c->read_event != NULL)
        CloseHandle(c->read_event);
    if (c->write_event != NULL)
        CloseHandle(c->write_event);
    g_free(c);
}
