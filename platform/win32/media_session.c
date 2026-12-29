/*
 * System Media Transport Controls (nakładka multimediów Windows) przez surowe
 * COM/WinRT w C — interfejsy C z nagłówków mingw-w64 (windows.media.h itd.).
 *
 * Proces bez okna (apollond) dostaje SMTC przez
 * ISystemMediaTransportControlsInterop::GetForWindow na ukrytym oknie
 * najwyższego poziomu (okno HWND_MESSAGE nie działa). Okno, COM i całe
 * sterowanie SMTC żyją w jednym wątku sesji; settery tylko zapisują
 * „skrzynkę” (ostatni stan + flagi zmian) i budzą go komunikatem WM_APP.
 *
 * Nazwę i ikonę w nakładce Windows bierze z zasobów exe (VERSIONINFO
 * FileDescription, ICON) — proces nie ustawia AppUserModelID.
 *
 * Przyciski (także klawisze multimedialne) przychodzą z puli wątków WinRT
 * do delegatów (obiekty COM w C niżej). Delegat trzyma referencję do
 * „węzła poleceń” (cmd_hub), nie do sesji: WinRT może zwolnić delegat
 * po platform_media_session_free(), a wtedy węzeł jeszcze istnieje.
 */
#include "platform/media_session.h"

#include <stdbool.h>

#include <initguid.h>

#include <windows.h>

#include <objidl.h>
#include <roapi.h>
#include <shcore.h>
#include <systemmediatransportcontrolsinterop.h>
#include <windows.foundation.h>
#include <windows.media.h>
#include <windows.storage.streams.h>
#include <winstring.h>

#include <glib.h>

typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControls smtc_t;
typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControls2 smtc2_t;
typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControlsDisplayUpdater updater_t;
typedef __x_ABI_CWindows_CMedia_CIMusicDisplayProperties music_t;
typedef __x_ABI_CWindows_CMedia_CIMusicDisplayProperties2 music2_t;
typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControlsTimelineProperties timeline_t;
typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControlsButtonPressedEventArgs button_args_t;
typedef __x_ABI_CWindows_CMedia_CIPlaybackPositionChangeRequestedEventArgs seek_args_t;
typedef __x_ABI_CWindows_CMedia_CIShuffleEnabledChangeRequestedEventArgs shuffle_args_t;
typedef __x_ABI_CWindows_CMedia_CIAutoRepeatModeChangeRequestedEventArgs repeat_args_t;
typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStreamReferenceStatics
    stream_ref_statics_t;
typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStreamReference stream_ref_t;
typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStream ras_t;
typedef __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CSystemMediaTransportControlsButtonPressedEventArgs
    button_handler_t;
typedef __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CPlaybackPositionChangeRequestedEventArgs
    seek_handler_t;
typedef __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CShuffleEnabledChangeRequestedEventArgs
    shuffle_handler_t;
typedef __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CAutoRepeatModeChangeRequestedEventArgs
    repeat_handler_t;

#define WM_SESSION_UPDATE (WM_APP + 1)
#define WM_SESSION_QUIT (WM_APP + 2)

static const wchar_t window_class[] = L"apollon-media-session";

/* TimeSpan w WinRT liczy w jednostkach 100 ns. */
#define TICKS_PER_MS 10000

/* ---- węzeł poleceń: wspólny dla sesji i delegatów ---------------------- */

typedef struct {
    volatile LONG refs;
    SRWLOCK lock; /* współdzielona: wywołanie on_command; wyłączna: zamknięcie */
    bool closed;
    platform_media_command_fn on_command;
    void *user;
} cmd_hub;

static void hub_unref(cmd_hub *hub)
{
    if (InterlockedDecrement(&hub->refs) == 0)
        g_free(hub);
}

static void hub_send(cmd_hub *hub, platform_media_button button, int64_t value)
{
    AcquireSRWLockShared(&hub->lock);
    if (!hub->closed && hub->on_command != NULL)
        hub->on_command(hub->user, button, value);
    ReleaseSRWLockShared(&hub->lock);
}

/* ---- delegaty (ITypedEventHandler) w C --------------------------------- */

typedef struct {
    const void *vtbl; /* jeden z *_handler_t: musi być pierwsze */
    volatile LONG refs;
    const IID *iid;
    cmd_hub *hub;
} delegate;

static HRESULT delegate_query(delegate *d, REFIID riid, void **out)
{
    if (out == NULL)
        return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IAgileObject) ||
        IsEqualIID(riid, d->iid)) {
        InterlockedIncrement(&d->refs);
        *out = d;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG delegate_add_ref(delegate *d)
{
    return (ULONG)InterlockedIncrement(&d->refs);
}

static ULONG delegate_release(delegate *d)
{
    const LONG refs = InterlockedDecrement(&d->refs);
    if (refs == 0) {
        hub_unref(d->hub);
        g_free(d);
    }
    return (ULONG)refs;
}

static HRESULT STDMETHODCALLTYPE button_query(button_handler_t *self, REFIID riid, void **out)
{
    return delegate_query((delegate *)self, riid, out);
}

static ULONG STDMETHODCALLTYPE button_add_ref(button_handler_t *self)
{
    return delegate_add_ref((delegate *)self);
}

static ULONG STDMETHODCALLTYPE button_release(button_handler_t *self)
{
    return delegate_release((delegate *)self);
}

static HRESULT STDMETHODCALLTYPE button_invoke(button_handler_t *self, smtc_t *sender,
                                               button_args_t *args)
{
    (void)sender;
    __x_ABI_CWindows_CMedia_CSystemMediaTransportControlsButton button;
    if (args == NULL || FAILED(args->lpVtbl->get_Button(args, &button)))
        return S_OK;
    platform_media_button ours;
    switch (button) {
    case SystemMediaTransportControlsButton_Play:
        ours = PLATFORM_MEDIA_BUTTON_PLAY;
        break;
    case SystemMediaTransportControlsButton_Pause:
        ours = PLATFORM_MEDIA_BUTTON_PAUSE;
        break;
    case SystemMediaTransportControlsButton_Stop:
        ours = PLATFORM_MEDIA_BUTTON_STOP;
        break;
    case SystemMediaTransportControlsButton_Next:
        ours = PLATFORM_MEDIA_BUTTON_NEXT;
        break;
    case SystemMediaTransportControlsButton_Previous:
        ours = PLATFORM_MEDIA_BUTTON_PREV;
        break;
    default:
        return S_OK;
    }
    hub_send(((delegate *)self)->hub, ours, 0);
    return S_OK;
}

static const struct
    __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CSystemMediaTransportControlsButtonPressedEventArgsVtbl
        button_vtbl = {
            .QueryInterface = button_query,
            .AddRef = button_add_ref,
            .Release = button_release,
            .Invoke = button_invoke,
};

static HRESULT STDMETHODCALLTYPE seek_query(seek_handler_t *self, REFIID riid, void **out)
{
    return delegate_query((delegate *)self, riid, out);
}

static ULONG STDMETHODCALLTYPE seek_add_ref(seek_handler_t *self)
{
    return delegate_add_ref((delegate *)self);
}

static ULONG STDMETHODCALLTYPE seek_release(seek_handler_t *self)
{
    return delegate_release((delegate *)self);
}

static HRESULT STDMETHODCALLTYPE seek_invoke(seek_handler_t *self, smtc_t *sender,
                                             seek_args_t *args)
{
    (void)sender;
    __x_ABI_CWindows_CFoundation_CTimeSpan at;
    if (args == NULL || FAILED(args->lpVtbl->get_RequestedPlaybackPosition(args, &at)))
        return S_OK;
    const int64_t ms = at.Duration > 0 ? (int64_t)(at.Duration / TICKS_PER_MS) : 0;
    hub_send(((delegate *)self)->hub, PLATFORM_MEDIA_BUTTON_SEEK, ms);
    return S_OK;
}

static const struct
    __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CPlaybackPositionChangeRequestedEventArgsVtbl
        seek_vtbl = {
            .QueryInterface = seek_query,
            .AddRef = seek_add_ref,
            .Release = seek_release,
            .Invoke = seek_invoke,
};

static HRESULT STDMETHODCALLTYPE shuffle_query(shuffle_handler_t *self, REFIID riid, void **out)
{
    return delegate_query((delegate *)self, riid, out);
}

static ULONG STDMETHODCALLTYPE shuffle_add_ref(shuffle_handler_t *self)
{
    return delegate_add_ref((delegate *)self);
}

static ULONG STDMETHODCALLTYPE shuffle_release(shuffle_handler_t *self)
{
    return delegate_release((delegate *)self);
}

static HRESULT STDMETHODCALLTYPE shuffle_invoke(shuffle_handler_t *self, smtc_t *sender,
                                                shuffle_args_t *args)
{
    (void)sender;
    boolean on;
    if (args != NULL && SUCCEEDED(args->lpVtbl->get_RequestedShuffleEnabled(args, &on)))
        hub_send(((delegate *)self)->hub, PLATFORM_MEDIA_BUTTON_SHUFFLE, on ? 1 : 0);
    return S_OK;
}

static const struct
    __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CShuffleEnabledChangeRequestedEventArgsVtbl
        shuffle_vtbl = {
            .QueryInterface = shuffle_query,
            .AddRef = shuffle_add_ref,
            .Release = shuffle_release,
            .Invoke = shuffle_invoke,
};

static HRESULT STDMETHODCALLTYPE repeat_query(repeat_handler_t *self, REFIID riid, void **out)
{
    return delegate_query((delegate *)self, riid, out);
}

static ULONG STDMETHODCALLTYPE repeat_add_ref(repeat_handler_t *self)
{
    return delegate_add_ref((delegate *)self);
}

static ULONG STDMETHODCALLTYPE repeat_release(repeat_handler_t *self)
{
    return delegate_release((delegate *)self);
}

static HRESULT STDMETHODCALLTYPE repeat_invoke(repeat_handler_t *self, smtc_t *sender,
                                               repeat_args_t *args)
{
    (void)sender;
    __x_ABI_CWindows_CMedia_CMediaPlaybackAutoRepeatMode mode;
    if (args == NULL || FAILED(args->lpVtbl->get_RequestedAutoRepeatMode(args, &mode)))
        return S_OK;
    const platform_media_repeat ours =
        mode == MediaPlaybackAutoRepeatMode_Track  ? PLATFORM_MEDIA_REPEAT_ONE
        : mode == MediaPlaybackAutoRepeatMode_List ? PLATFORM_MEDIA_REPEAT_ALL
                                                   : PLATFORM_MEDIA_REPEAT_OFF;
    hub_send(((delegate *)self)->hub, PLATFORM_MEDIA_BUTTON_REPEAT, ours);
    return S_OK;
}

static const struct
    __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CAutoRepeatModeChangeRequestedEventArgsVtbl
        repeat_vtbl = {
            .QueryInterface = repeat_query,
            .AddRef = repeat_add_ref,
            .Release = repeat_release,
            .Invoke = repeat_invoke,
};

static delegate *delegate_new(const void *vtbl, const IID *iid, cmd_hub *hub)
{
    delegate *d = g_new0(delegate, 1);
    d->vtbl = vtbl;
    d->refs = 1;
    d->iid = iid;
    d->hub = hub;
    InterlockedIncrement(&hub->refs);
    return d;
}

/* ---- sesja ------------------------------------------------------------- */

typedef struct {
    bool state_dirty, track_dirty, timeline_dirty, modes_dirty;
    platform_media_state state;
    char *title, *artist, *album, *cover_path;
    int64_t position_ms, duration_ms;
    bool shuffle;
    platform_media_repeat repeat;
} mailbox;

struct platform_media_session {
    cmd_hub *hub;
    GThread *thread;

    GMutex lock; /* chroni box, hwnd i quit */
    mailbox box;
    HWND hwnd; /* NULL, dopóki wątek nie ma okna (albo nie udało się) */
    bool quit;
};

/* Obiekty COM: tylko w wątku sesji. */
typedef struct {
    smtc_t *smtc;
    smtc2_t *smtc2;
    updater_t *updater;
    stream_ref_statics_t *stream_refs;
    EventRegistrationToken button_token, seek_token, shuffle_token, repeat_token;
    bool button_added, seek_added, shuffle_added, repeat_added;
} winrt;

static void warn_hr(const char *what, HRESULT hr)
{
    g_warning("SMTC: %s nie powiodło się (0x%08lx)", what, (unsigned long)hr);
}

/* HSTRING z UTF-8; NULL i pusty napis dają NULL (pusty HSTRING). */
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

static int winrt_open(winrt *w, HWND hwnd, cmd_hub *hub)
{
    ISystemMediaTransportControlsInterop *interop = NULL;
    HRESULT hr = factory(RuntimeClass_Windows_Media_SystemMediaTransportControls,
                         &IID_ISystemMediaTransportControlsInterop, (void **)&interop);
    if (FAILED(hr)) {
        warn_hr("RoGetActivationFactory(SystemMediaTransportControls)", hr);
        return -1;
    }
    hr = interop->lpVtbl->GetForWindow(interop, hwnd,
                                       &IID___x_ABI_CWindows_CMedia_CISystemMediaTransportControls,
                                       (void **)&w->smtc);
    interop->lpVtbl->Release(interop);
    if (FAILED(hr)) {
        w->smtc = NULL;
        warn_hr("GetForWindow", hr);
        return -1;
    }

    smtc_t *s = w->smtc;
    s->lpVtbl->put_IsEnabled(s, FALSE);
    s->lpVtbl->put_IsPlayEnabled(s, TRUE);
    s->lpVtbl->put_IsPauseEnabled(s, TRUE);
    s->lpVtbl->put_IsStopEnabled(s, TRUE);
    s->lpVtbl->put_IsNextEnabled(s, TRUE);
    s->lpVtbl->put_IsPreviousEnabled(s, TRUE);
    s->lpVtbl->put_PlaybackStatus(s, MediaPlaybackStatus_Closed);

    hr = s->lpVtbl->get_DisplayUpdater(s, &w->updater);
    if (FAILED(hr)) {
        w->updater = NULL;
        warn_hr("DisplayUpdater", hr);
    }

    delegate *on_button = delegate_new(
        &button_vtbl,
        &IID___FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CSystemMediaTransportControlsButtonPressedEventArgs,
        hub);
    hr = s->lpVtbl->add_ButtonPressed(s, (button_handler_t *)on_button, &w->button_token);
    w->button_added = SUCCEEDED(hr);
    if (FAILED(hr))
        warn_hr("add_ButtonPressed", hr);
    delegate_release(on_button);

    if (SUCCEEDED(s->lpVtbl->QueryInterface(
            s, &IID___x_ABI_CWindows_CMedia_CISystemMediaTransportControls2, (void **)&w->smtc2))) {
        delegate *on_seek = delegate_new(
            &seek_vtbl,
            &IID___FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CPlaybackPositionChangeRequestedEventArgs,
            hub);
        hr = w->smtc2->lpVtbl->add_PlaybackPositionChangeRequested(
            w->smtc2, (seek_handler_t *)on_seek, &w->seek_token);
        w->seek_added = SUCCEEDED(hr);
        if (FAILED(hr))
            warn_hr("add_PlaybackPositionChangeRequested", hr);
        delegate_release(on_seek);

        delegate *on_shuffle = delegate_new(
            &shuffle_vtbl,
            &IID___FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CShuffleEnabledChangeRequestedEventArgs,
            hub);
        hr = w->smtc2->lpVtbl->add_ShuffleEnabledChangeRequested(
            w->smtc2, (shuffle_handler_t *)on_shuffle, &w->shuffle_token);
        w->shuffle_added = SUCCEEDED(hr);
        if (FAILED(hr))
            warn_hr("add_ShuffleEnabledChangeRequested", hr);
        delegate_release(on_shuffle);

        delegate *on_repeat = delegate_new(
            &repeat_vtbl,
            &IID___FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CAutoRepeatModeChangeRequestedEventArgs,
            hub);
        hr = w->smtc2->lpVtbl->add_AutoRepeatModeChangeRequested(
            w->smtc2, (repeat_handler_t *)on_repeat, &w->repeat_token);
        w->repeat_added = SUCCEEDED(hr);
        if (FAILED(hr))
            warn_hr("add_AutoRepeatModeChangeRequested", hr);
        delegate_release(on_repeat);
    } else {
        w->smtc2 = NULL;
    }

    if (FAILED(factory(RuntimeClass_Windows_Storage_Streams_RandomAccessStreamReference,
                       &IID___x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStreamReferenceStatics,
                       (void **)&w->stream_refs)))
        w->stream_refs = NULL;
    return 0;
}

static void winrt_close(winrt *w)
{
    if (w->smtc != NULL) {
        w->smtc->lpVtbl->put_IsEnabled(w->smtc, FALSE);
        if (w->button_added)
            w->smtc->lpVtbl->remove_ButtonPressed(w->smtc, w->button_token);
    }
    if (w->smtc2 != NULL) {
        if (w->seek_added)
            w->smtc2->lpVtbl->remove_PlaybackPositionChangeRequested(w->smtc2, w->seek_token);
        if (w->shuffle_added)
            w->smtc2->lpVtbl->remove_ShuffleEnabledChangeRequested(w->smtc2, w->shuffle_token);
        if (w->repeat_added)
            w->smtc2->lpVtbl->remove_AutoRepeatModeChangeRequested(w->smtc2, w->repeat_token);
        w->smtc2->lpVtbl->Release(w->smtc2);
    }
    if (w->updater != NULL)
        w->updater->lpVtbl->Release(w->updater);
    if (w->stream_refs != NULL)
        w->stream_refs->lpVtbl->Release(w->stream_refs);
    if (w->smtc != NULL)
        w->smtc->lpVtbl->Release(w->smtc);
    memset(w, 0, sizeof(*w));
}

/* Obrazek z pliku jako strumień w pamięci (synchronicznie, bez StorageFile). */
static stream_ref_t *thumbnail_from_file(winrt *w, const char *path)
{
    if (w->stream_refs == NULL || path == NULL)
        return NULL;
    gchar *data = NULL;
    gsize len = 0;
    if (!g_file_get_contents(path, &data, &len, NULL) || len == 0 || len > G_MAXUINT32) {
        g_free(data);
        return NULL;
    }
    IStream *stream = NULL;
    ras_t *ras = NULL;
    stream_ref_t *ref = NULL;
    HRESULT hr = CreateStreamOnHGlobal(NULL, TRUE, &stream);
    ULONG written = 0;
    if (SUCCEEDED(hr))
        hr = stream->lpVtbl->Write(stream, data, (ULONG)len, &written);
    if (SUCCEEDED(hr)) {
        LARGE_INTEGER zero = {0};
        hr = stream->lpVtbl->Seek(stream, zero, STREAM_SEEK_SET, NULL);
    }
    if (SUCCEEDED(hr))
        hr = CreateRandomAccessStreamOverStream(
            stream, BSOS_DEFAULT, &IID___x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStream,
            (void **)&ras);
    if (SUCCEEDED(hr))
        hr = w->stream_refs->lpVtbl->CreateFromStream(w->stream_refs, ras, &ref);
    if (FAILED(hr)) {
        warn_hr("okładka", hr);
        ref = NULL;
    }
    if (ras != NULL)
        ras->lpVtbl->Release(ras);
    if (stream != NULL)
        stream->lpVtbl->Release(stream);
    g_free(data);
    return ref;
}

static void apply_track(winrt *w, const mailbox *m)
{
    updater_t *u = w->updater;
    if (u == NULL)
        return;
    u->lpVtbl->ClearAll(u);
    u->lpVtbl->put_Type(u, MediaPlaybackType_Music);
    music_t *music = NULL;
    if (SUCCEEDED(u->lpVtbl->get_MusicProperties(u, &music)) && music != NULL) {
        HSTRING title = hstring_from_utf8(m->title);
        HSTRING artist = hstring_from_utf8(m->artist);
        music->lpVtbl->put_Title(music, title);
        music->lpVtbl->put_Artist(music, artist);
        WindowsDeleteString(title);
        WindowsDeleteString(artist);
        music2_t *music2 = NULL;
        if (SUCCEEDED(music->lpVtbl->QueryInterface(
                music, &IID___x_ABI_CWindows_CMedia_CIMusicDisplayProperties2, (void **)&music2))) {
            HSTRING album = hstring_from_utf8(m->album);
            music2->lpVtbl->put_AlbumTitle(music2, album);
            WindowsDeleteString(album);
            music2->lpVtbl->Release(music2);
        }
        music->lpVtbl->Release(music);
    }
    stream_ref_t *thumb = thumbnail_from_file(w, m->cover_path);
    u->lpVtbl->put_Thumbnail(u, thumb);
    if (thumb != NULL)
        thumb->lpVtbl->Release(thumb);
    const HRESULT hr = u->lpVtbl->Update(u);
    if (FAILED(hr))
        warn_hr("DisplayUpdater.Update", hr);
}

static void apply_state(winrt *w, platform_media_state state)
{
    smtc_t *s = w->smtc;
    __x_ABI_CWindows_CMedia_CMediaPlaybackStatus status;
    switch (state) {
    case PLATFORM_MEDIA_PLAYING:
        status = MediaPlaybackStatus_Playing;
        break;
    case PLATFORM_MEDIA_PAUSED:
        status = MediaPlaybackStatus_Paused;
        break;
    case PLATFORM_MEDIA_STOPPED:
        status = MediaPlaybackStatus_Stopped;
        break;
    default:
        status = MediaPlaybackStatus_Closed;
        break;
    }
    s->lpVtbl->put_PlaybackStatus(s, status);
    s->lpVtbl->put_IsEnabled(s, state != PLATFORM_MEDIA_NONE);
}

static void apply_timeline(winrt *w, int64_t position_ms, int64_t duration_ms)
{
    if (w->smtc2 == NULL)
        return;
    HSTRING name =
        hstring_literal(RuntimeClass_Windows_Media_SystemMediaTransportControlsTimelineProperties);
    IInspectable *object = NULL;
    HRESULT hr = name != NULL ? RoActivateInstance(name, &object) : E_OUTOFMEMORY;
    WindowsDeleteString(name);
    timeline_t *t = NULL;
    if (SUCCEEDED(hr))
        hr = object->lpVtbl->QueryInterface(
            object, &IID___x_ABI_CWindows_CMedia_CISystemMediaTransportControlsTimelineProperties,
            (void **)&t);
    if (object != NULL)
        object->lpVtbl->Release(object);
    if (FAILED(hr)) {
        warn_hr("TimelineProperties", hr);
        return;
    }
    const int64_t end = duration_ms > 0 ? duration_ms : 0;
    int64_t pos = position_ms > 0 ? position_ms : 0;
    if (end > 0 && pos > end)
        pos = end;
    const __x_ABI_CWindows_CFoundation_CTimeSpan zero = {0};
    const __x_ABI_CWindows_CFoundation_CTimeSpan end_ts = {.Duration = end * TICKS_PER_MS};
    const __x_ABI_CWindows_CFoundation_CTimeSpan pos_ts = {.Duration = pos * TICKS_PER_MS};
    t->lpVtbl->put_StartTime(t, zero);
    t->lpVtbl->put_EndTime(t, end_ts);
    t->lpVtbl->put_MinSeekTime(t, zero);
    t->lpVtbl->put_MaxSeekTime(t, end_ts);
    t->lpVtbl->put_Position(t, pos_ts);
    hr = w->smtc2->lpVtbl->UpdateTimelineProperties(w->smtc2, t);
    if (FAILED(hr))
        warn_hr("UpdateTimelineProperties", hr);
    t->lpVtbl->Release(t);
}

static void apply_modes(winrt *w, bool shuffle, platform_media_repeat repeat)
{
    if (w->smtc2 == NULL)
        return;
    const __x_ABI_CWindows_CMedia_CMediaPlaybackAutoRepeatMode mode =
        repeat == PLATFORM_MEDIA_REPEAT_ONE   ? MediaPlaybackAutoRepeatMode_Track
        : repeat == PLATFORM_MEDIA_REPEAT_ALL ? MediaPlaybackAutoRepeatMode_List
                                              : MediaPlaybackAutoRepeatMode_None;
    HRESULT hr = w->smtc2->lpVtbl->put_ShuffleEnabled(w->smtc2, shuffle);
    if (SUCCEEDED(hr))
        hr = w->smtc2->lpVtbl->put_AutoRepeatMode(w->smtc2, mode);
    if (FAILED(hr))
        warn_hr("tryby odtwarzania", hr);
}

static void mailbox_clear_track(mailbox *m)
{
    g_free(m->title);
    g_free(m->artist);
    g_free(m->album);
    g_free(m->cover_path);
    m->title = m->artist = m->album = m->cover_path = NULL;
}

/* Zabiera zmiany ze skrzynki (pod blokadą) i wysyła je do SMTC (bez niej). */
static void apply_pending(platform_media_session *s, winrt *w)
{
    mailbox m = {0};
    g_mutex_lock(&s->lock);
    m = s->box;
    s->box.title = s->box.artist = s->box.album = s->box.cover_path = NULL;
    s->box.state_dirty = s->box.track_dirty = s->box.timeline_dirty = false;
    s->box.modes_dirty = false;
    g_mutex_unlock(&s->lock);

    if (w->smtc != NULL) {
        if (m.track_dirty)
            apply_track(w, &m);
        if (m.timeline_dirty)
            apply_timeline(w, m.position_ms, m.duration_ms);
        if (m.modes_dirty)
            apply_modes(w, m.shuffle, m.repeat);
        if (m.state_dirty)
            apply_state(w, m.state);
    }
    mailbox_clear_track(&m);
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

static gpointer session_thread(gpointer data)
{
    platform_media_session *s = data;
    const HRESULT init = RoInitialize(RO_INIT_MULTITHREADED);
    if (FAILED(init))
        warn_hr("RoInitialize", init);

    HINSTANCE instance = GetModuleHandleW(NULL);
    const WNDCLASSEXW wc = {
        .cbSize = sizeof(wc),
        .lpfnWndProc = window_proc,
        .hInstance = instance,
        .lpszClassName = window_class,
    };
    if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        g_warning("SMTC: RegisterClassEx nie powiodło się (%lu)", (unsigned long)GetLastError());
    /* Okno najwyższego poziomu, nigdy niepokazane: tylko uchwyt dla GetForWindow. */
    HWND hwnd = CreateWindowExW(0, window_class, L"apollon", WS_OVERLAPPED, 0, 0, 0, 0, NULL, NULL,
                                instance, NULL);
    if (hwnd == NULL)
        g_warning("SMTC: CreateWindowEx nie powiodło się (%lu)", (unsigned long)GetLastError());

    winrt w = {0};
    if (hwnd != NULL && SUCCEEDED(init))
        winrt_open(&w, hwnd, s->hub);

    g_mutex_lock(&s->lock);
    s->hwnd = hwnd;
    const bool quit = s->quit || hwnd == NULL;
    g_mutex_unlock(&s->lock);

    if (!quit) {
        apply_pending(s, &w); /* to, co przyszło przed oknem */
        MSG msg;
        while (GetMessageW(&msg, NULL, 0, 0) > 0) {
            if (msg.message == WM_SESSION_QUIT)
                break;
            if (msg.message == WM_SESSION_UPDATE) {
                apply_pending(s, &w);
                continue;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    winrt_close(&w);
    if (hwnd != NULL)
        DestroyWindow(hwnd);
    UnregisterClassW(window_class, instance); /* zawodzi, gdy inna sesja ma okno — bez szkody */
    if (SUCCEEDED(init))
        RoUninitialize();
    return NULL;
}

/* Pod blokadą: obudź wątek, jeśli już ma okno (inaczej zabierze skrzynkę po starcie). */
static void wake_locked(platform_media_session *s)
{
    if (s->hwnd != NULL)
        PostMessageW(s->hwnd, WM_SESSION_UPDATE, 0, 0);
}

int platform_media_session_new(platform_media_command_fn on_command, void *user,
                               platform_media_session **out)
{
    if (out == NULL)
        return PLATFORM_ERR_INVAL;
    *out = NULL;
    platform_media_session *s = g_new0(platform_media_session, 1);
    s->hub = g_new0(cmd_hub, 1);
    s->hub->refs = 1;
    InitializeSRWLock(&s->hub->lock);
    s->hub->on_command = on_command;
    s->hub->user = user;
    g_mutex_init(&s->lock);
    s->box.duration_ms = -1;
    s->box.modes_dirty = true; /* wyłączone: system wie od razu, że tryby są obsługiwane */
    s->thread = g_thread_try_new("media-session", session_thread, s, NULL);
    if (s->thread == NULL) {
        g_mutex_clear(&s->lock);
        hub_unref(s->hub);
        g_free(s);
        return PLATFORM_ERR_IO;
    }
    *out = s;
    return PLATFORM_OK;
}

int platform_media_session_set_state(platform_media_session *s, platform_media_state state)
{
    if (s == NULL || state < PLATFORM_MEDIA_NONE || state > PLATFORM_MEDIA_PAUSED)
        return PLATFORM_ERR_INVAL;
    g_mutex_lock(&s->lock);
    s->box.state = state;
    s->box.state_dirty = true;
    wake_locked(s);
    g_mutex_unlock(&s->lock);
    return PLATFORM_OK;
}

int platform_media_session_set_track(platform_media_session *s, const char *title,
                                     const char *artist, const char *album, const char *cover_path)
{
    if (s == NULL)
        return PLATFORM_ERR_INVAL;
    g_mutex_lock(&s->lock);
    mailbox_clear_track(&s->box);
    s->box.title = g_strdup(title);
    s->box.artist = g_strdup(artist);
    s->box.album = g_strdup(album);
    s->box.cover_path = g_strdup(cover_path);
    s->box.track_dirty = true;
    wake_locked(s);
    g_mutex_unlock(&s->lock);
    return PLATFORM_OK;
}

int platform_media_session_set_timeline(platform_media_session *s, int64_t position_ms,
                                        int64_t duration_ms)
{
    if (s == NULL)
        return PLATFORM_ERR_INVAL;
    g_mutex_lock(&s->lock);
    s->box.position_ms = position_ms;
    s->box.duration_ms = duration_ms;
    s->box.timeline_dirty = true;
    wake_locked(s);
    g_mutex_unlock(&s->lock);
    return PLATFORM_OK;
}

int platform_media_session_set_modes(platform_media_session *s, bool shuffle,
                                     platform_media_repeat repeat)
{
    if (s == NULL || repeat < PLATFORM_MEDIA_REPEAT_OFF || repeat > PLATFORM_MEDIA_REPEAT_ONE)
        return PLATFORM_ERR_INVAL;
    g_mutex_lock(&s->lock);
    s->box.shuffle = shuffle;
    s->box.repeat = repeat;
    s->box.modes_dirty = true;
    wake_locked(s);
    g_mutex_unlock(&s->lock);
    return PLATFORM_OK;
}

void platform_media_session_free(platform_media_session *s)
{
    if (s == NULL)
        return;
    /* Najpierw koniec poleceń: czeka na trwające on_command. */
    AcquireSRWLockExclusive(&s->hub->lock);
    s->hub->closed = true;
    ReleaseSRWLockExclusive(&s->hub->lock);

    g_mutex_lock(&s->lock);
    s->quit = true;
    if (s->hwnd != NULL)
        PostMessageW(s->hwnd, WM_SESSION_QUIT, 0, 0);
    g_mutex_unlock(&s->lock);
    g_thread_join(s->thread);

    mailbox_clear_track(&s->box);
    g_mutex_clear(&s->lock);
    hub_unref(s->hub);
    g_free(s);
}
