/*
 * Toasty Windows przez surowe COM/WinRT w C (interfejsy C z nagłówków
 * mingw-w64: windows.ui.notifications.h, windows.data.xml.dom.h).
 *
 * Aplikacja bez MSIX: CreateToastNotifierWithId wymaga AppUserModelID
 * zarejestrowanego w HKCU\Software\Classes\AppUserModelId\<id>
 * (DisplayName, IconUri). Klucz zakłada pierwsze pokazanie; wartości są
 * zapisywane tylko, gdy się różnią (np. exe przeniesiony). Proces nie
 * ustawia sobie AppUserModelID (nakładka SMTC z M5.1 tego nie potrzebuje).
 *
 * Cały COM żyje w wątku notifiera (MTA). show() tylko odkłada ostatnie
 * powiadomienie do skrzynki. Kliknięcie przychodzi z puli wątków do
 * delegata (obiekt COM w C), który trzyma „węzeł” (hub), nie notifier —
 * WinRT może zwolnić delegat po platform_notifier_free().
 */
#include "platform/notify.h"

#include <stdbool.h>
#include <string.h>

#include <initguid.h>

#include <windows.h>

#include <objidl.h>
#include <roapi.h>
#include <windows.data.xml.dom.h>
#include <windows.foundation.h>
#include <windows.ui.notifications.h>
#include <winstring.h>

#include <glib.h>

typedef __x_ABI_CWindows_CUI_CNotifications_CIToastNotificationManagerStatics manager_t;
typedef __x_ABI_CWindows_CUI_CNotifications_CIToastNotifier notifier_t;
typedef __x_ABI_CWindows_CUI_CNotifications_CIToastNotificationFactory toast_factory_t;
typedef __x_ABI_CWindows_CUI_CNotifications_CIToastNotification toast_t;
typedef __x_ABI_CWindows_CUI_CNotifications_CIToastNotification2 toast2_t;
typedef __x_ABI_CWindows_CData_CXml_CDom_CIXmlDocument xml_doc_t;
typedef __x_ABI_CWindows_CData_CXml_CDom_CIXmlDocumentIO xml_io_t;
typedef __x_ABI_CWindows_CFoundation_CIPropertyValueStatics prop_statics_t;
typedef __FITypedEventHandler_2_Windows__CUI__CNotifications__CToastNotification_IInspectable
    activated_handler_t;

/* Wszystkie toasty mają ten sam tag i grupę: nowy zastępuje poprzedni. */
static const wchar_t toast_tag[] = L"track";
static const wchar_t toast_group[] = L"apollon";

/* DateTime w WinRT: jednostki 100 ns od 1601-01-01 (jak FILETIME). */
#define TICKS_PER_MS 10000

/* ---- węzeł kliknięć: wspólny dla notifiera i delegatów ------------------ */

typedef struct {
    volatile LONG refs;
    SRWLOCK lock; /* współdzielona: wywołanie activated; wyłączna: zamknięcie */
    bool closed;
    platform_notify_activated_fn activated;
    void *user;
} hub;

static void hub_unref(hub *h)
{
    if (InterlockedDecrement(&h->refs) == 0)
        g_free(h);
}

typedef struct {
    const void *vtbl; /* musi być pierwsze */
    volatile LONG refs;
    hub *hub;
} delegate;

static HRESULT STDMETHODCALLTYPE activated_query(activated_handler_t *self, REFIID riid, void **out)
{
    if (out == NULL)
        return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IAgileObject) ||
        IsEqualIID(
            riid,
            &IID___FITypedEventHandler_2_Windows__CUI__CNotifications__CToastNotification_IInspectable)) {
        InterlockedIncrement(&((delegate *)self)->refs);
        *out = self;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE activated_add_ref(activated_handler_t *self)
{
    return (ULONG)InterlockedIncrement(&((delegate *)self)->refs);
}

static ULONG STDMETHODCALLTYPE activated_release(activated_handler_t *self)
{
    delegate *d = (delegate *)self;
    const LONG refs = InterlockedDecrement(&d->refs);
    if (refs == 0) {
        hub_unref(d->hub);
        g_free(d);
    }
    return (ULONG)refs;
}

static HRESULT STDMETHODCALLTYPE activated_invoke(activated_handler_t *self, toast_t *sender,
                                                  IInspectable *args)
{
    (void)sender;
    (void)args;
    hub *h = ((delegate *)self)->hub;
    AcquireSRWLockShared(&h->lock);
    if (!h->closed && h->activated != NULL)
        h->activated(h->user);
    ReleaseSRWLockShared(&h->lock);
    return S_OK;
}

static const struct
    __FITypedEventHandler_2_Windows__CUI__CNotifications__CToastNotification_IInspectableVtbl
        activated_vtbl = {
            .QueryInterface = activated_query,
            .AddRef = activated_add_ref,
            .Release = activated_release,
            .Invoke = activated_invoke,
};

static activated_handler_t *delegate_new(hub *h)
{
    delegate *d = g_new0(delegate, 1);
    d->vtbl = &activated_vtbl;
    d->refs = 1;
    d->hub = h;
    InterlockedIncrement(&h->refs);
    return (activated_handler_t *)d;
}

/* ---- notifier ---------------------------------------------------------- */

typedef struct {
    char *title, *body, *image_path;
    int64_t expire_ms;
} message;

static void message_free(message *m)
{
    if (m == NULL)
        return;
    g_free(m->title);
    g_free(m->body);
    g_free(m->image_path);
    g_free(m);
}

struct platform_notifier {
    hub *hub;
    char *app_id, *display_name, *icon_path;
    GThread *thread;

    GMutex lock; /* chroni pending i quit */
    GCond wake;
    message *pending;
    bool quit;
    volatile LONG shown;
};

/* Obiekty COM: tylko w wątku notifiera. */
typedef struct {
    bool tried; /* otwarcie robione raz; po błędzie toastów nie ma */
    manager_t *manager;
    notifier_t *notifier;
    toast_factory_t *toasts;
    prop_statics_t *props;
    toast_t *last; /* ostatni toast: trzymany, żeby kliknięcie doszło */
    EventRegistrationToken last_token;
    bool last_has_token;
} winrt;

/* Jednorazowo do dziennika: g_warning jest w testach fatalne, a to nie błąd programu. */
static void log_hr(const char *what, HRESULT hr)
{
    g_message("powiadomienia: %s nie powiodło się (0x%08lx)", what, (unsigned long)hr);
}

static HSTRING hstring_from_utf8(const char *text)
{
    if (text == NULL || text[0] == '\0')
        return NULL;
    glong len = 0;
    gunichar2 *wide = g_utf8_to_utf16(text, -1, NULL, &len, NULL);
    HSTRING h = NULL;
    if (wide != NULL && FAILED(WindowsCreateString((const wchar_t *)wide, (UINT32)len, &h)))
        h = NULL;
    g_free(wide);
    return h;
}

static HSTRING hstring_literal(const wchar_t *text)
{
    HSTRING h = NULL;
    if (FAILED(WindowsCreateString(text, (UINT32)wcslen(text), &h)))
        return NULL;
    return h;
}

static HRESULT factory(const wchar_t *class_name, REFIID iid, void **out)
{
    HSTRING name = hstring_literal(class_name);
    if (name == NULL)
        return E_OUTOFMEMORY;
    const HRESULT hr = RoGetActivationFactory(name, iid, out);
    WindowsDeleteString(name);
    return hr;
}

/* ---- rejestracja AppUserModelID (HKCU) ---------------------------------- */

/* Ustawia REG_SZ, gdy wartość jest inna albo jej nie ma. */
static bool reg_set_if_different(HKEY key, const wchar_t *name, const wchar_t *value)
{
    wchar_t current[1024];
    DWORD size = sizeof(current);
    DWORD type = 0;
    const LSTATUS got = RegQueryValueExW(key, name, NULL, &type, (BYTE *)current, &size);
    if (got == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) &&
        size >= sizeof(wchar_t)) {
        current[size / sizeof(wchar_t) - 1] = L'\0';
        if (wcscmp(current, value) == 0)
            return true;
    }
    const DWORD bytes = (DWORD)((wcslen(value) + 1) * sizeof(wchar_t));
    return RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)value, bytes) == ERROR_SUCCESS;
}

static bool register_app_id(const platform_notifier *n)
{
    char *path = g_strconcat("Software\\Classes\\AppUserModelId\\", n->app_id, NULL);
    gunichar2 *wpath = g_utf8_to_utf16(path, -1, NULL, NULL, NULL);
    gunichar2 *wname = g_utf8_to_utf16(n->display_name, -1, NULL, NULL, NULL);
    gunichar2 *wicon =
        n->icon_path != NULL ? g_utf8_to_utf16(n->icon_path, -1, NULL, NULL, NULL) : NULL;
    g_free(path);

    bool ok = false;
    HKEY key = NULL;
    if (wpath != NULL && wname != NULL &&
        RegCreateKeyExW(HKEY_CURRENT_USER, (const wchar_t *)wpath, 0, NULL, 0,
                        KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &key, NULL) == ERROR_SUCCESS) {
        ok = reg_set_if_different(key, L"DisplayName", (const wchar_t *)wname);
        if (ok && wicon != NULL)
            ok = reg_set_if_different(key, L"IconUri", (const wchar_t *)wicon);
        RegCloseKey(key);
    }
    if (!ok)
        g_message("powiadomienia: nie udało się zarejestrować %s w HKCU", n->app_id);
    g_free(wpath);
    g_free(wname);
    g_free(wicon);
    return ok;
}

static void winrt_open(winrt *w, const platform_notifier *n)
{
    w->tried = true;
    if (!register_app_id(n))
        return;
    HRESULT hr = factory(RuntimeClass_Windows_UI_Notifications_ToastNotificationManager,
                         &IID___x_ABI_CWindows_CUI_CNotifications_CIToastNotificationManagerStatics,
                         (void **)&w->manager);
    if (FAILED(hr)) {
        w->manager = NULL;
        log_hr("ToastNotificationManager", hr);
        return;
    }
    HSTRING id = hstring_from_utf8(n->app_id);
    hr = w->manager->lpVtbl->CreateToastNotifierWithId(w->manager, id, &w->notifier);
    WindowsDeleteString(id);
    if (FAILED(hr)) {
        w->notifier = NULL;
        log_hr("CreateToastNotifierWithId", hr);
        return;
    }
    hr = factory(RuntimeClass_Windows_UI_Notifications_ToastNotification,
                 &IID___x_ABI_CWindows_CUI_CNotifications_CIToastNotificationFactory,
                 (void **)&w->toasts);
    if (FAILED(hr)) {
        w->toasts = NULL;
        log_hr("ToastNotification", hr);
    }
    hr = factory(RuntimeClass_Windows_Foundation_PropertyValue,
                 &IID___x_ABI_CWindows_CFoundation_CIPropertyValueStatics, (void **)&w->props);
    if (FAILED(hr))
        w->props = NULL; /* bez wygasania, toasty działają */
}

static void drop_last(winrt *w)
{
    if (w->last == NULL)
        return;
    if (w->last_has_token)
        w->last->lpVtbl->remove_Activated(w->last, w->last_token);
    w->last->lpVtbl->Release(w->last);
    w->last = NULL;
    w->last_has_token = false;
}

static void winrt_close(winrt *w)
{
    drop_last(w);
    if (w->props != NULL)
        w->props->lpVtbl->Release(w->props);
    if (w->toasts != NULL)
        w->toasts->lpVtbl->Release(w->toasts);
    if (w->notifier != NULL)
        w->notifier->lpVtbl->Release(w->notifier);
    if (w->manager != NULL)
        w->manager->lpVtbl->Release(w->manager);
    memset(w, 0, sizeof(*w));
}

/* Tekst do XML (ucieczka &, <, > i cudzysłowów). g_free(). */
static char *xml_text(const char *s)
{
    return g_markup_escape_text(s != NULL ? s : "", -1);
}

static char *toast_xml(const message *m)
{
    GString *x = g_string_new("<toast><visual><binding template=\"ToastGeneric\">");
    char *t = xml_text(m->title);
    g_string_append_printf(x, "<text>%s</text>", t);
    g_free(t);
    if (m->body != NULL && m->body[0] != '\0') {
        char *b = xml_text(m->body);
        g_string_append_printf(x, "<text>%s</text>", b);
        g_free(b);
    }
    if (m->image_path != NULL) {
        /* file:///C:/…, znaki spoza ASCII (np. „ł” w profilu) zakodowane w %XX. */
        char *uri = g_filename_to_uri(m->image_path, NULL, NULL);
        if (uri != NULL) {
            char *src = xml_text(uri);
            g_string_append_printf(x, "<image placement=\"appLogoOverride\" src=\"%s\"/>", src);
            g_free(src);
            g_free(uri);
        }
    }
    /* Bez dźwięku: toast pojawia się, gdy gra muzyka. */
    g_string_append(x, "</binding></visual><audio silent=\"true\"/></toast>");
    return g_string_free(x, FALSE);
}

static xml_doc_t *load_xml(const char *text)
{
    IInspectable *object = NULL;
    HSTRING name = hstring_literal(RuntimeClass_Windows_Data_Xml_Dom_XmlDocument);
    HRESULT hr = RoActivateInstance(name, &object);
    WindowsDeleteString(name);
    if (FAILED(hr)) {
        log_hr("XmlDocument", hr);
        return NULL;
    }
    xml_doc_t *doc = NULL;
    xml_io_t *io = NULL;
    hr = object->lpVtbl->QueryInterface(object, &IID___x_ABI_CWindows_CData_CXml_CDom_CIXmlDocument,
                                        (void **)&doc);
    if (SUCCEEDED(hr))
        hr = object->lpVtbl->QueryInterface(
            object, &IID___x_ABI_CWindows_CData_CXml_CDom_CIXmlDocumentIO, (void **)&io);
    object->lpVtbl->Release(object);
    if (SUCCEEDED(hr)) {
        HSTRING xml = hstring_from_utf8(text);
        hr = io->lpVtbl->LoadXml(io, xml);
        WindowsDeleteString(xml);
    }
    if (io != NULL)
        io->lpVtbl->Release(io);
    if (FAILED(hr)) {
        log_hr("LoadXml", hr);
        if (doc != NULL)
            doc->lpVtbl->Release(doc);
        return NULL;
    }
    return doc;
}

static void set_expiration(winrt *w, toast_t *toast, int64_t expire_ms)
{
    if (expire_ms <= 0 || w->props == NULL)
        return;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    const int64_t ticks = (int64_t)(((uint64_t)now.dwHighDateTime << 32) | now.dwLowDateTime);
    __x_ABI_CWindows_CFoundation_CDateTime at = {.UniversalTime = ticks + expire_ms * TICKS_PER_MS};
    IInspectable *boxed = NULL;
    __FIReference_1_DateTime *ref = NULL;
    HRESULT hr = w->props->lpVtbl->CreateDateTime(w->props, at, &boxed);
    if (SUCCEEDED(hr)) {
        hr = boxed->lpVtbl->QueryInterface(boxed, &IID___FIReference_1_DateTime, (void **)&ref);
        boxed->lpVtbl->Release(boxed);
    }
    if (SUCCEEDED(hr)) {
        hr = toast->lpVtbl->put_ExpirationTime(toast, ref);
        ref->lpVtbl->Release(ref);
    }
    if (FAILED(hr))
        log_hr("ExpirationTime", hr);
}

static void set_tag(toast_t *toast)
{
    toast2_t *t2 = NULL;
    if (FAILED(toast->lpVtbl->QueryInterface(
            toast, &IID___x_ABI_CWindows_CUI_CNotifications_CIToastNotification2, (void **)&t2)))
        return;
    HSTRING tag = hstring_literal(toast_tag);
    HSTRING group = hstring_literal(toast_group);
    t2->lpVtbl->put_Tag(t2, tag);
    t2->lpVtbl->put_Group(t2, group);
    WindowsDeleteString(tag);
    WindowsDeleteString(group);
    t2->lpVtbl->Release(t2);
}

static void show_now(platform_notifier *n, winrt *w, const message *m)
{
    if (!w->tried)
        winrt_open(w, n);
    if (w->notifier == NULL || w->toasts == NULL)
        return;
    char *text = toast_xml(m);
    xml_doc_t *doc = load_xml(text);
    g_free(text);
    if (doc == NULL)
        return;
    toast_t *toast = NULL;
    HRESULT hr = w->toasts->lpVtbl->CreateToastNotification(w->toasts, doc, &toast);
    doc->lpVtbl->Release(doc);
    if (FAILED(hr)) {
        log_hr("CreateToastNotification", hr);
        return;
    }
    set_tag(toast);
    set_expiration(w, toast, m->expire_ms);

    activated_handler_t *handler = delegate_new(n->hub);
    EventRegistrationToken token = {0};
    const bool has_token = SUCCEEDED(toast->lpVtbl->add_Activated(toast, handler, &token));
    handler->lpVtbl->Release(handler);

    hr = w->notifier->lpVtbl->Show(w->notifier, toast);
    if (FAILED(hr)) {
        /* Np. powiadomienia aplikacji wyłączone w Ustawieniach Windows. */
        log_hr("Show", hr);
        if (has_token)
            toast->lpVtbl->remove_Activated(toast, token);
        toast->lpVtbl->Release(toast);
        return;
    }
    InterlockedIncrement(&n->shown);
    drop_last(w);
    w->last = toast;
    w->last_token = token;
    w->last_has_token = has_token;
}

static gpointer notifier_thread(gpointer data)
{
    platform_notifier *n = data;
    const HRESULT init = RoInitialize(RO_INIT_MULTITHREADED);
    if (FAILED(init))
        log_hr("RoInitialize", init);
    winrt w = {0};
    for (;;) {
        g_mutex_lock(&n->lock);
        while (n->pending == NULL && !n->quit)
            g_cond_wait(&n->wake, &n->lock);
        message *m = n->pending;
        n->pending = NULL;
        const bool quit = n->quit;
        g_mutex_unlock(&n->lock);
        if (quit) {
            message_free(m);
            break;
        }
        if (SUCCEEDED(init))
            show_now(n, &w, m);
        message_free(m);
    }
    winrt_close(&w);
    if (SUCCEEDED(init))
        RoUninitialize();
    return NULL;
}

int platform_notifier_new(const char *app_id, const char *display_name, const char *icon_path,
                          platform_notify_activated_fn activated, void *user,
                          platform_notifier **out)
{
    if (out == NULL)
        return PLATFORM_ERR_INVAL;
    *out = NULL;
    if (app_id == NULL || app_id[0] == '\0' || display_name == NULL)
        return PLATFORM_ERR_INVAL;
    platform_notifier *n = g_new0(platform_notifier, 1);
    n->hub = g_new0(hub, 1);
    n->hub->refs = 1;
    InitializeSRWLock(&n->hub->lock);
    n->hub->activated = activated;
    n->hub->user = user;
    n->app_id = g_strdup(app_id);
    n->display_name = g_strdup(display_name);
    n->icon_path = g_strdup(icon_path);
    g_mutex_init(&n->lock);
    g_cond_init(&n->wake);
    n->thread = g_thread_try_new("notify", notifier_thread, n, NULL);
    if (n->thread == NULL) {
        platform_notifier_free(n);
        return PLATFORM_ERR_IO;
    }
    *out = n;
    return PLATFORM_OK;
}

int platform_notifier_show(platform_notifier *n, const platform_notification *m)
{
    if (n == NULL || m == NULL || m->title == NULL)
        return PLATFORM_ERR_INVAL;
    message *copy = g_new0(message, 1);
    copy->title = g_strdup(m->title);
    copy->body = g_strdup(m->body);
    copy->image_path = g_strdup(m->image_path);
    copy->expire_ms = m->expire_ms;
    g_mutex_lock(&n->lock);
    message_free(n->pending); /* niewysłane starsze: zastąpione */
    n->pending = copy;
    g_cond_signal(&n->wake);
    g_mutex_unlock(&n->lock);
    return PLATFORM_OK;
}

unsigned platform_notifier_shown(platform_notifier *n)
{
    return n != NULL ? (unsigned)InterlockedCompareExchange(&n->shown, 0, 0) : 0;
}

void platform_notifier_free(platform_notifier *n)
{
    if (n == NULL)
        return;
    /* Najpierw koniec kliknięć: czeka na trwające wywołanie activated. */
    AcquireSRWLockExclusive(&n->hub->lock);
    n->hub->closed = true;
    ReleaseSRWLockExclusive(&n->hub->lock);

    if (n->thread != NULL) {
        g_mutex_lock(&n->lock);
        n->quit = true;
        g_cond_signal(&n->wake);
        g_mutex_unlock(&n->lock);
        g_thread_join(n->thread);
    }
    message_free(n->pending);
    g_mutex_clear(&n->lock);
    g_cond_clear(&n->wake);
    hub_unref(n->hub);
    g_free(n->app_id);
    g_free(n->display_name);
    g_free(n->icon_path);
    g_free(n);
}
