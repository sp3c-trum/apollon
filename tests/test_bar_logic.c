/*
 * Logika paska odtwarzania bez widżetów (client-gtk/bar_logic.h): suwak
 * pozycji (przeciąganie, trzymanie celu po seek, stare zdarzenia), seek
 * z klawiatury, ogranicznik set_volume, wyciszenie z zapamiętaniem w gui.ini
 * (także po „restarcie”), ikony głośności. Zegar podawany ręcznie.
 */
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "bar_logic.h"
#include "gui_settings.h"
#include "platform/startup.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

static void test_seek_drag(void)
{
    bar_seek s;
    bar_seek_init(&s);
    CHECK(!bar_seek_enabled(&s));
    CHECK(bar_seek_position(&s, 1000, 200000, 0) && s.shown_ms == 1000);
    CHECK(bar_seek_enabled(&s));

    /* W trakcie przeciągania zdarzenia nie ruszają suwaka. */
    bar_seek_drag_begin(&s);
    bar_seek_drag_move(&s, 90000);
    CHECK(!bar_seek_position(&s, 1250, 200000, 250));
    CHECK(!bar_seek_position(&s, 1500, 200000, 500));
    CHECK(s.shown_ms == 90000);

    /* Puszczenie: jeden seek na pozycję z ręki. */
    CHECK(bar_seek_drag_end(&s, 100000, 600) == 100000);
    CHECK(s.shown_ms == 100000);

    /* Stare position (sprzed seek) po puszczeniu: suwak nie skacze. */
    CHECK(!bar_seek_position(&s, 1750, 200000, 700));
    CHECK(!bar_seek_position(&s, 2000, 200000, 1000));
    CHECK(s.shown_ms == 100000);

    /* Potwierdzenie (≤ 1 s od celu) — dalej zwykłe zdarzenia. */
    CHECK(bar_seek_position(&s, 100400, 200000, 1100) && s.shown_ms == 100400);
    CHECK(bar_seek_position(&s, 100650, 200000, 1350) && s.shown_ms == 100650);
}

static void test_seek_timeout(void)
{
    bar_seek s;
    bar_seek_init(&s);
    bar_seek_position(&s, 5000, 200000, 0);
    bar_seek_drag_begin(&s);
    bar_seek_drag_end(&s, 150000, 1000);
    /* Demon nie potwierdza (np. seek odrzucony): po 1 s zdarzenia znów rządzą. */
    CHECK(!bar_seek_position(&s, 5250, 200000, 1999));
    CHECK(bar_seek_position(&s, 5500, 200000, 2000) && s.shown_ms == 5500);
}

static void test_seek_unknown_and_reset(void)
{
    bar_seek s;
    bar_seek_init(&s);
    bar_seek_position(&s, 3000, -1, 0);
    CHECK(!bar_seek_enabled(&s));
    /* Klik w tor bez przeciągania = jeden seek (begin + end). */
    bar_seek_position(&s, 3000, 60000, 0);
    bar_seek_drag_begin(&s);
    CHECK(bar_seek_drag_end(&s, 30000, 10) == 30000);
    /* Nowy utwór kończy trzymanie: position od zera przyjęte od razu. */
    bar_seek_reset(&s, 120000);
    CHECK(s.shown_ms == 0 && s.duration_ms == 120000);
    CHECK(bar_seek_position(&s, 250, 120000, 20) && s.shown_ms == 250);
}

/* Seria zmian co 10 ms przez 200 ms; zwraca liczbę wysyłek, sprawdza odstępy. */
static int run_series(int64_t interval, int64_t *last_value)
{
    bar_throttle t;
    bar_throttle_init(&t, interval);
    int sent = 0;
    int64_t last_at = -1000, value = 0, wait = 0;
    for (int64_t now = 0; now <= 200; now += 10) {
        const int64_t v = now / 10 + 1;
        /* Termin oczekującej (timer w GUI) przed nową wartością. */
        if (bar_throttle_due(&t, now, &value, &wait)) {
            CHECK(now - last_at >= interval);
            last_at = now;
            sent++;
            *last_value = value;
        }
        if (bar_throttle_push(&t, v, now, &wait)) {
            CHECK(now - last_at >= interval);
            last_at = now;
            sent++;
            *last_value = v;
        } else {
            CHECK(wait > 0 && wait <= interval);
        }
    }
    /* Puszczenie suwaka: ostatnia wartość zawsze wysłana. */
    if (bar_throttle_flush(&t, 205, &value)) {
        sent++;
        *last_value = value;
    }
    CHECK(!bar_throttle_flush(&t, 206, &value));
    return sent;
}

static void test_throttle(void)
{
    int64_t last = 0;
    const int volume = run_series(BAR_VOLUME_THROTTLE_MS, &last);
    CHECK(volume >= 4 && volume <= 6);
    CHECK(last == 21);
    const int seek = run_series(BAR_SEEK_THROTTLE_MS, &last);
    CHECK(seek >= 2 && seek <= 4);
    CHECK(last == 21);

    /* Pojedyncza zmiana po przerwie idzie od razu. */
    bar_throttle t;
    bar_throttle_init(&t, BAR_VOLUME_THROTTLE_MS);
    int64_t wait = -1, value = 0;
    CHECK(bar_throttle_push(&t, 40, 0, &wait) && wait == 0);
    CHECK(bar_throttle_push(&t, 41, 500, &wait));
    CHECK(!bar_throttle_due(&t, 510, &value, &wait)); /* nic nie czeka */
    /* Oczekująca dochodzi w terminie, nie wcześniej. */
    CHECK(!bar_throttle_push(&t, 42, 520, &wait) && wait == 30);
    CHECK(!bar_throttle_due(&t, 540, &value, &wait) && wait == 10);
    CHECK(bar_throttle_due(&t, 550, &value, &wait) && value == 42);
}

static void test_volume_hold(void)
{
    /* Po set_volume echo starszej wartości nie cofa suwaka. */
    bar_hold h;
    bar_hold_init(&h, 0, BAR_VOLUME_HOLD_MS);
    CHECK(bar_hold_accept(&h, 80, 0));
    bar_hold_set(&h, 45, 100);
    CHECK(!bar_hold_accept(&h, 40, 120));
    CHECK(bar_hold_accept(&h, 45, 130));
    CHECK(bar_hold_accept(&h, 70, 140)); /* zmiana z innego klienta */
}

static void test_mute(const char *base)
{
    char *ini = g_build_filename(base, "gui.ini", NULL);
    gui_settings s;

    /* Wycisz przy 65: zapamiętane i zapisane w gui.ini. */
    int saved = 0;
    CHECK(bar_mute_toggle(65, &saved) == 0 && saved == 65);
    const gui_settings out = {.volume_before_mute = saved};
    CHECK(gui_settings_save(ini, &out) == 0);

    /* „Restart”: nowy stan z pliku, przywrócenie = zapamiętana. */
    gui_settings_load(ini, &s);
    int restored = s.volume_before_mute;
    gui_settings_clear(&s);
    CHECK(bar_mute_toggle(0, &restored) == 65);

    /* Brak zapisu → 30, nigdy 100. */
    g_remove(ini);
    gui_settings_load(ini, &s);
    int none = s.volume_before_mute;
    gui_settings_clear(&s);
    CHECK(bar_mute_toggle(0, &none) == BAR_UNMUTE_DEFAULT && BAR_UNMUTE_DEFAULT == 30);

    /* Zapamiętane 0 (np. ręcznie zjechane do zera) też → 30. */
    int zero = 0;
    CHECK(bar_mute_toggle(0, &zero) == 30);
    g_free(ini);
}

static void test_icons(void)
{
    CHECK(strcmp(bar_volume_icon(0), "audio-volume-muted-symbolic") == 0);
    CHECK(strcmp(bar_volume_icon(1), "audio-volume-low-symbolic") == 0);
    CHECK(strcmp(bar_volume_icon(33), "audio-volume-low-symbolic") == 0);
    CHECK(strcmp(bar_volume_icon(34), "audio-volume-medium-symbolic") == 0);
    CHECK(strcmp(bar_volume_icon(66), "audio-volume-medium-symbolic") == 0);
    CHECK(strcmp(bar_volume_icon(67), "audio-volume-high-symbolic") == 0);
    CHECK(strcmp(bar_volume_icon(100), "audio-volume-high-symbolic") == 0);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);
    char *base = g_dir_make_tmp("apollon-pasek-XXXXXX", NULL);
    if (base == NULL)
        return 1;

    test_seek_drag();
    test_seek_timeout();
    test_seek_unknown_and_reset();
    test_throttle();
    test_volume_hold();
    test_mute(base);
    test_icons();

    g_rmdir(base);
    g_free(base);
    if (!failed)
        printf("test_bar_logic: OK\n");
    return failed;
}
