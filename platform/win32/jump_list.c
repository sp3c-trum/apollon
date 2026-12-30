/*
 * Lista skoków przez ICustomDestinationList. Pozycje to skróty (IShellLinkW)
 * do tego samego exe z argumentem --action=…; tytuł idzie przez PKEY_Title.
 *
 * Windows nie przyjmie w kategorii pozycji, którą użytkownik usunął od
 * poprzedniego zapisu (AppendCategory odrzuca wtedy całą kategorię), a przy
 * wyłączonych „ostatnio otwieranych” — żadnej (E_ACCESSDENIED).
 */
#include "platform/jump_list.h"

#include <string.h>

#include <initguid.h>

#include <windows.h>

#include <objidl.h>
#include <propkey.h>
#include <propsys.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <glib.h>

#include "platform/process.h"

static void log_hr(const char *what, HRESULT hr)
{
    g_message("lista skoków: %s nie powiodło się (0x%08lx)", what, (unsigned long)hr);
}

static wchar_t *wide(const char *text)
{
    return (wchar_t *)g_utf8_to_utf16(text, -1, NULL, NULL, NULL);
}

/* Wątek z puli GTask bywa już zainicjowany inaczej: wtedy COM też działa. */
static bool com_enter(void)
{
    return SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
}

int platform_app_id_set(const char *app_id)
{
    wchar_t *w = app_id != NULL ? wide(app_id) : NULL;
    if (w == NULL)
        return PLATFORM_ERR_INVAL;
    const HRESULT hr = SetCurrentProcessExplicitAppUserModelID(w);
    g_free(w);
    if (SUCCEEDED(hr))
        return PLATFORM_OK;
    log_hr("SetCurrentProcessExplicitAppUserModelID", hr);
    return PLATFORM_ERR_IO;
}

static HRESULT set_title(IShellLinkW *link, wchar_t *title)
{
    IPropertyStore *props = NULL;
    HRESULT hr = link->lpVtbl->QueryInterface(link, &IID_IPropertyStore, (void **)&props);
    if (FAILED(hr))
        return hr;
    /* SetValue kopiuje napis. */
    PROPVARIANT value;
    memset(&value, 0, sizeof(value));
    value.vt = VT_LPWSTR;
    value.pwszVal = title;
    hr = props->lpVtbl->SetValue(props, &PKEY_Title, &value);
    if (SUCCEEDED(hr))
        hr = props->lpVtbl->Commit(props);
    props->lpVtbl->Release(props);
    return hr;
}

static HRESULT add_link(IObjectCollection *to, const wchar_t *exe, const platform_jump_item *item)
{
    IShellLinkW *link = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW,
                                  (void **)&link);
    if (FAILED(hr))
        return hr;
    wchar_t *title = wide(item->title), *args = wide(item->arguments);
    hr = title != NULL && args != NULL ? link->lpVtbl->SetPath(link, exe) : E_INVALIDARG;
    if (SUCCEEDED(hr))
        hr = link->lpVtbl->SetArguments(link, args);
    if (SUCCEEDED(hr))
        hr = link->lpVtbl->SetIconLocation(link, exe, 0);
    if (SUCCEEDED(hr))
        hr = set_title(link, title);
    if (SUCCEEDED(hr))
        hr = to->lpVtbl->AddObject(to, (IUnknown *)link);
    g_free(title);
    g_free(args);
    link->lpVtbl->Release(link);
    return hr;
}

static HRESULT collect(const wchar_t *exe, const platform_jump_item *items, size_t count,
                       char *const *skip, IObjectArray **out)
{
    *out = NULL;
    IObjectCollection *list = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_EnumerableObjectCollection, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_IObjectCollection, (void **)&list);
    for (size_t i = 0; SUCCEEDED(hr) && i < count; i++) {
        if (skip == NULL || !g_strv_contains((const char *const *)skip, items[i].arguments))
            hr = add_link(list, exe, &items[i]);
    }
    UINT n = 0;
    if (SUCCEEDED(hr))
        hr = list->lpVtbl->GetCount(list, &n);
    if (SUCCEEDED(hr) && n > 0) /* pusta kategoria to dla systemu błąd */
        hr = list->lpVtbl->QueryInterface(list, &IID_IObjectArray, (void **)out);
    if (list != NULL)
        list->lpVtbl->Release(list);
    return hr;
}

static char **removed_arguments(IObjectArray *removed)
{
    GPtrArray *all = g_ptr_array_new();
    UINT n = 0;
    removed->lpVtbl->GetCount(removed, &n);
    for (UINT i = 0; i < n; i++) {
        IShellLinkW *link = NULL;
        wchar_t args[1024] = L"";
        if (FAILED(removed->lpVtbl->GetAt(removed, i, &IID_IShellLinkW, (void **)&link)))
            continue;
        if (SUCCEEDED(link->lpVtbl->GetArguments(link, args, G_N_ELEMENTS(args)))) {
            char *text = g_utf16_to_utf8((const gunichar2 *)args, -1, NULL, NULL, NULL);
            if (text != NULL)
                g_ptr_array_add(all, text);
        }
        link->lpVtbl->Release(link);
    }
    g_ptr_array_add(all, NULL);
    return (char **)g_ptr_array_free(all, FALSE);
}

static HRESULT write_list(ICustomDestinationList *dest, const wchar_t *exe,
                          const platform_jump_list *list, char ***removed)
{
    IObjectArray *gone = NULL, *recent = NULL, *tasks = NULL;
    wchar_t *app_id = wide(list->app_id), *category = wide(list->category);
    HRESULT hr =
        app_id != NULL && category != NULL ? dest->lpVtbl->SetAppID(dest, app_id) : E_INVALIDARG;
    UINT slots = 0;
    if (SUCCEEDED(hr))
        hr = dest->lpVtbl->BeginList(dest, &slots, &IID_IObjectArray, (void **)&gone);
    const bool begun = SUCCEEDED(hr);
    if (begun) {
        *removed = removed_arguments(gone);
        hr = collect(exe, list->recent, list->recent_count, *removed, &recent);
    }
    if (SUCCEEDED(hr) && recent != NULL) {
        const HRESULT added = dest->lpVtbl->AppendCategory(dest, category, recent);
        if (FAILED(added)) /* zostają zadania */
            log_hr("AppendCategory", added);
    }
    if (SUCCEEDED(hr))
        hr = collect(exe, list->tasks, list->task_count, NULL, &tasks);
    if (SUCCEEDED(hr) && tasks != NULL)
        hr = dest->lpVtbl->AddUserTasks(dest, tasks);
    if (SUCCEEDED(hr))
        hr = dest->lpVtbl->CommitList(dest);
    else if (begun)
        dest->lpVtbl->AbortList(dest);
    if (gone != NULL)
        gone->lpVtbl->Release(gone);
    if (recent != NULL)
        recent->lpVtbl->Release(recent);
    if (tasks != NULL)
        tasks->lpVtbl->Release(tasks);
    g_free(app_id);
    g_free(category);
    return hr;
}

int platform_jump_list_write(void *user, const platform_jump_list *list, char ***removed)
{
    (void)user;
    *removed = NULL;
    char *self = NULL;
    if (platform_self_path(&self) != PLATFORM_OK)
        return PLATFORM_ERR_IO;
    wchar_t *exe = wide(self);
    g_free(self);
    if (exe == NULL)
        return PLATFORM_ERR_ENCODING;
    for (wchar_t *c = exe; *c != L'\0'; c++) {
        if (*c == L'/')
            *c = L'\\';
    }
    const bool com = com_enter();
    ICustomDestinationList *dest = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_DestinationList, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_ICustomDestinationList, (void **)&dest);
    if (SUCCEEDED(hr)) {
        hr = write_list(dest, exe, list, removed);
        dest->lpVtbl->Release(dest);
    }
    if (com)
        CoUninitialize();
    g_free(exe);
    if (FAILED(hr)) {
        log_hr("zapis", hr);
        return PLATFORM_ERR_IO;
    }
    return PLATFORM_OK;
}

int platform_jump_list_delete(const char *app_id)
{
    wchar_t *w = wide(app_id);
    if (w == NULL)
        return PLATFORM_ERR_INVAL;
    const bool com = com_enter();
    ICustomDestinationList *dest = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_DestinationList, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_ICustomDestinationList, (void **)&dest);
    if (SUCCEEDED(hr)) {
        hr = dest->lpVtbl->DeleteList(dest, w);
        dest->lpVtbl->Release(dest);
    }
    if (com)
        CoUninitialize();
    g_free(w);
    return SUCCEEDED(hr) ? PLATFORM_OK : PLATFORM_ERR_IO;
}
