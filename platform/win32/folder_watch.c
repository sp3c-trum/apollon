/*
 * ReadDirectoryChangesW z I/O nakładanym na wspólnym porcie zakończeń (IOCP):
 * wątek czeka w GetQueuedCompletionStatus na zmiany ze wszystkich drzew i na
 * polecenia (PostQueuedCompletionStatus).
 *
 * Otwarty uchwyt katalogu blokowałby bezpieczne wysunięcie dysku USB, dlatego
 * każde drzewo rejestruje się w CM_Register_Notification: na pytanie systemu
 * „czy można odłączyć” wątek zamyka uchwyt, zanim callback wróci.
 */
#include "platform/folder_watch.h"

#include <stdbool.h>
#include <string.h>

#include <glib.h>
#include <windows.h>

#include <cfgmgr32.h>

#define DEFAULT_BUFFER (64 * 1024)
#define FILTER                                                                                     \
    (FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE |  \
     FILE_NOTIFY_CHANGE_SIZE)
/* Najdłużej tyle wstrzymujemy odłączenie dysku, czekając na zamknięcie uchwytu. */
#define RELEASE_TIMEOUT_MS 3000

enum { KEY_IO = 1, KEY_SET, KEY_RELEASE, KEY_QUIT };

typedef struct {
    OVERLAPPED ov; /* pierwsze pole: z niego wraca wskaźnik drzewa */
    platform_folder_watch *w;
    char *root;
    HANDLE dir; /* INVALID_HANDLE_VALUE: drzewa nie ma */
    bool reading;
    bool lost_reported;
    BYTE *buffer; /* wyrównany do DWORD (g_malloc) */
    HCMNOTIFICATION notify;
} tree;

struct platform_folder_watch {
    platform_folder_watch_fn fn;
    void *user;
    size_t buffer_bytes;
    DWORD retry_ms;
    HANDLE port;
    HANDLE applied; /* zdarzenie: KEY_SET wykonane */
    GThread *thread;
    GPtrArray *trees;   /* tree*; tylko wątek */
    char *const *roots; /* argumenty KEY_SET; ważne do `applied` */
    size_t count;
};

/* Prośba z callbacku systemu; callback czeka na `done`, więc leży na jego stosie. */
typedef struct {
    tree *t;
    HANDLE done;
    volatile LONG refs; /* callback i wątek: kto ostatni, zwalnia */
} release_request;

static void release_unref(release_request *r)
{
    if (InterlockedDecrement(&r->refs) == 0) {
        CloseHandle(r->done);
        g_free(r);
    }
}

static DWORD CALLBACK on_device(HCMNOTIFICATION notify, PVOID context, CM_NOTIFY_ACTION action,
                                PCM_NOTIFY_EVENT_DATA data, DWORD size)
{
    (void)notify;
    (void)data;
    (void)size;
    if (action != CM_NOTIFY_ACTION_DEVICEQUERYREMOVE)
        return ERROR_SUCCESS;
    tree *t = context;
    release_request *r = g_new0(release_request, 1);
    r->t = t;
    r->refs = 2;
    r->done = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (r->done == NULL ||
        !PostQueuedCompletionStatus(t->w->port, 0, KEY_RELEASE, (OVERLAPPED *)(void *)r)) {
        if (r->done != NULL)
            CloseHandle(r->done);
        g_free(r);
        return ERROR_SUCCESS;
    }
    WaitForSingleObject(r->done, RELEASE_TIMEOUT_MS);
    release_unref(r);
    return ERROR_SUCCESS;
}

static void emit(tree *t, platform_watch_event event, const char *path)
{
    if (event == PLATFORM_WATCH_LOST) {
        if (t->lost_reported)
            return;
        t->lost_reported = true;
    }
    t->w->fn(t->w->user, event, t->root, path);
}

/* Zleca następny odczyt; false = drzewa już nie ma. */
static bool tree_read(tree *t)
{
    memset(&t->ov, 0, sizeof(t->ov));
    t->reading = ReadDirectoryChangesW(t->dir, t->buffer, (DWORD)t->w->buffer_bytes, TRUE, FILTER,
                                       NULL, &t->ov, NULL) != 0;
    return t->reading;
}

/*
 * Zamyka uchwyt. Przerwany odczyt oddaje jeszcze swój pakiet do portu; dopiero
 * po nim wolno ruszyć bufor (reading = false w on_io).
 */
static void tree_close(tree *t)
{
    if (t->dir == INVALID_HANDLE_VALUE)
        return;
    CancelIoEx(t->dir, &t->ov);
    CloseHandle(t->dir);
    t->dir = INVALID_HANDLE_VALUE;
}

static void tree_unregister(tree *t)
{
    if (t->notify != NULL)
        CM_Unregister_Notification(t->notify);
    t->notify = NULL;
}

static bool tree_open(tree *t)
{
    if (t->reading) /* pakiet przerwanego odczytu jeszcze nie przyszedł */
        return false;
    tree_unregister(t);
    gunichar2 *wide = g_utf8_to_utf16(t->root, -1, NULL, NULL, NULL);
    if (wide == NULL)
        return false;
    t->dir = CreateFileW((const wchar_t *)wide, FILE_LIST_DIRECTORY,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                         OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL);
    g_free(wide);
    if (t->dir == INVALID_HANDLE_VALUE)
        return false;
    if (CreateIoCompletionPort(t->dir, t->w->port, KEY_IO, 0) == NULL || !tree_read(t)) {
        CloseHandle(t->dir);
        t->dir = INVALID_HANDLE_VALUE;
        return false;
    }
    /* Dysk sieciowy tego nie ma: brak rejestracji to nie błąd. */
    CM_NOTIFY_FILTER filter;
    memset(&filter, 0, sizeof(filter));
    filter.cbSize = sizeof(filter);
    filter.FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEHANDLE;
    filter.u.DeviceHandle.hTarget = t->dir;
    if (CM_Register_Notification(&filter, t, on_device, &t->notify) != CR_SUCCESS)
        t->notify = NULL;
    t->lost_reported = false;
    return true;
}

/* Uchwyt musi być już zamknięty, a pakiet odczytu odebrany. */
static void tree_free(tree *t)
{
    tree_unregister(t);
    g_free(t->buffer);
    g_free(t->root);
    g_free(t);
}

static void parse(tree *t, DWORD bytes)
{
    const BYTE *p = t->buffer;
    const BYTE *end = p + bytes;
    const size_t head = offsetof(FILE_NOTIFY_INFORMATION, FileName);
    while (p + head <= end) {
        const FILE_NOTIFY_INFORMATION *info = (const void *)p;
        if (info->FileNameLength > (size_t)(end - p) - head)
            break;
        char *name =
            g_utf16_to_utf8((const gunichar2 *)info->FileName,
                            (glong)(info->FileNameLength / sizeof(WCHAR)), NULL, NULL, NULL);
        if (name != NULL && name[0] != '\0') { /* nazwa spoza UTF-16: skaner też ją pomija */
            g_strdelimit(name, "\\", '/');
            char *path = g_str_has_suffix(t->root, "/") ? g_strconcat(t->root, name, NULL)
                                                        : g_strconcat(t->root, "/", name, NULL);
            platform_watch_event event = PLATFORM_WATCH_MODIFIED;
            if (info->Action == FILE_ACTION_ADDED || info->Action == FILE_ACTION_RENAMED_NEW_NAME)
                event = PLATFORM_WATCH_ADDED;
            else if (info->Action == FILE_ACTION_REMOVED ||
                     info->Action == FILE_ACTION_RENAMED_OLD_NAME)
                event = PLATFORM_WATCH_REMOVED;
            emit(t, event, path);
            g_free(path);
        }
        g_free(name);
        if (info->NextEntryOffset == 0)
            break;
        p += info->NextEntryOffset;
    }
}

static void on_io(platform_folder_watch *w, tree *t, bool ok, DWORD bytes)
{
    t->reading = false;
    if (!g_ptr_array_find(w->trees, t, NULL)) { /* zdjęte z listy, czekało na ten pakiet */
        tree_free(t);
        return;
    }
    if (t->dir == INVALID_HANDLE_VALUE)
        return;
    const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    if (ok && bytes > 0)
        parse(t, bytes);
    /* Odczyt od razu, dopiero potem RESCAN: zmiany w trakcie skanu nie przepadną. */
    const bool overflow = (ok && bytes == 0) || error == ERROR_NOTIFY_ENUM_DIR;
    if ((ok || overflow) && tree_read(t)) {
        if (overflow)
            emit(t, PLATFORM_WATCH_RESCAN, NULL);
        return;
    }
    tree_close(t);
    emit(t, PLATFORM_WATCH_LOST, NULL);
}

/* Drzewo znika z listy; pamięć oddaje on_io, jeśli odczyt jeszcze trwa. */
static void tree_drop(tree *t)
{
    tree_unregister(t);
    tree_close(t);
    if (!t->reading)
        tree_free(t);
}

static void apply_roots(platform_folder_watch *w)
{
    for (guint i = w->trees->len; i-- > 0;) {
        tree *t = g_ptr_array_index(w->trees, i);
        bool keep = false;
        for (size_t k = 0; k < w->count && !keep; k++)
            keep = strcmp(w->roots[k], t->root) == 0;
        if (!keep) {
            g_ptr_array_remove_index(w->trees, i);
            tree_drop(t);
        }
    }
    const guint old = w->trees->len;
    for (size_t k = 0; k < w->count; k++) {
        bool known = false;
        for (guint i = 0; i < old && !known; i++)
            known = strcmp(((tree *)g_ptr_array_index(w->trees, i))->root, w->roots[k]) == 0;
        if (known)
            continue;
        tree *t = g_new0(tree, 1);
        t->w = w;
        t->root = g_strdup(w->roots[k]);
        t->dir = INVALID_HANDLE_VALUE;
        t->buffer = g_malloc(w->buffer_bytes);
        g_ptr_array_add(w->trees, t);
        if (!tree_open(t))
            emit(t, PLATFORM_WATCH_LOST, NULL);
    }
}

static bool any_lost(const platform_folder_watch *w)
{
    for (guint i = 0; i < w->trees->len; i++) {
        if (((const tree *)g_ptr_array_index(w->trees, i))->dir == INVALID_HANDLE_VALUE)
            return true;
    }
    return false;
}

static void reopen_lost(platform_folder_watch *w)
{
    for (guint i = 0; i < w->trees->len; i++) {
        tree *t = g_ptr_array_index(w->trees, i);
        if (t->dir == INVALID_HANDLE_VALUE && tree_open(t))
            emit(t, PLATFORM_WATCH_RESCAN, NULL);
    }
}

static gpointer watch_thread(gpointer data)
{
    platform_folder_watch *w = data;
    ULONGLONG retry_at = 0;
    for (;;) {
        DWORD wait = INFINITE;
        if (any_lost(w)) {
            const ULONGLONG now = GetTickCount64();
            if (retry_at == 0)
                retry_at = now + w->retry_ms;
            if (now >= retry_at) {
                reopen_lost(w);
                retry_at = 0;
                continue;
            }
            wait = (DWORD)(retry_at - now);
        } else {
            retry_at = 0;
        }

        DWORD bytes = 0;
        ULONG_PTR key = 0;
        OVERLAPPED *ov = NULL;
        const bool ok = GetQueuedCompletionStatus(w->port, &bytes, &key, &ov, wait) != 0;
        if (ov == NULL && !ok)
            continue; /* minął czas */
        if (key == KEY_IO) {
            on_io(w, (tree *)(void *)ov, ok, bytes);
        } else if (key == KEY_SET) {
            apply_roots(w);
            SetEvent(w->applied);
        } else if (key == KEY_RELEASE) {
            release_request *r = (release_request *)(void *)ov;
            if (g_ptr_array_find(w->trees, r->t, NULL)) {
                tree_close(r->t);
                emit(r->t, PLATFORM_WATCH_LOST, NULL);
            }
            SetEvent(r->done);
            release_unref(r);
        } else {
            break;
        }
    }

    /* Koniec: przerwane odczyty muszą oddać pakiety, zanim zniknie ich pamięć. */
    guint reading = 0;
    for (guint i = 0; i < w->trees->len; i++) {
        tree *t = g_ptr_array_index(w->trees, i);
        tree_unregister(t);
        tree_close(t);
        reading += t->reading;
    }
    while (reading > 0) {
        DWORD bytes = 0;
        ULONG_PTR key = 0;
        OVERLAPPED *ov = NULL;
        if (!GetQueuedCompletionStatus(w->port, &bytes, &key, &ov, RELEASE_TIMEOUT_MS) &&
            ov == NULL)
            break;
        if (key == KEY_IO && ov != NULL) {
            tree *t = (tree *)(void *)ov;
            t->reading = false;
            if (g_ptr_array_find(w->trees, t, NULL))
                reading--;
            else
                tree_free(t);
        } else if (key == KEY_RELEASE) {
            release_request *r = (release_request *)(void *)ov;
            SetEvent(r->done);
            release_unref(r);
        }
    }
    for (guint i = 0; i < w->trees->len; i++) {
        tree *t = g_ptr_array_index(w->trees, i);
        if (!t->reading) /* inaczej system wciąż mógłby pisać do bufora */
            tree_free(t);
    }
    g_ptr_array_set_size(w->trees, 0);
    return NULL;
}

int platform_folder_watch_new(platform_folder_watch_fn fn, void *user, size_t buffer_bytes,
                              int retry_ms, platform_folder_watch **out)
{
    if (out == NULL)
        return PLATFORM_ERR_INVAL;
    *out = NULL;
    if (fn == NULL || buffer_bytes > DEFAULT_BUFFER)
        return PLATFORM_ERR_INVAL;
    platform_folder_watch *w = g_new0(platform_folder_watch, 1);
    w->fn = fn;
    w->user = user;
    w->buffer_bytes = (buffer_bytes > 0 ? buffer_bytes : DEFAULT_BUFFER) & ~(size_t)3;
    w->retry_ms = (DWORD)(retry_ms > 0 ? retry_ms : PLATFORM_FOLDER_WATCH_RETRY_MS);
    w->trees = g_ptr_array_new();
    w->port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
    w->applied = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (w->port != NULL && w->applied != NULL)
        w->thread = g_thread_try_new("apollon-obserw", watch_thread, w, NULL);
    if (w->thread == NULL) {
        platform_folder_watch_free(w);
        return PLATFORM_ERR_IO;
    }
    *out = w;
    return PLATFORM_OK;
}

int platform_folder_watch_set(platform_folder_watch *w, char *const *roots, size_t count)
{
    if (w == NULL || (roots == NULL && count > 0))
        return PLATFORM_ERR_INVAL;
    w->roots = roots;
    w->count = count;
    if (!PostQueuedCompletionStatus(w->port, 0, KEY_SET, NULL))
        return PLATFORM_ERR_IO;
    WaitForSingleObject(w->applied, INFINITE);
    return PLATFORM_OK;
}

void platform_folder_watch_free(platform_folder_watch *w)
{
    if (w == NULL)
        return;
    if (w->thread != NULL) {
        PostQueuedCompletionStatus(w->port, 0, KEY_QUIT, NULL);
        g_thread_join(w->thread);
    }
    g_ptr_array_free(w->trees, TRUE);
    if (w->applied != NULL)
        CloseHandle(w->applied);
    if (w->port != NULL)
        CloseHandle(w->port);
    g_free(w);
}
