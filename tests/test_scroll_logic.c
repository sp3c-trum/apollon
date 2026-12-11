/* Krzywa wygładzonego przewijania kółkiem (client-gtk/scroll_logic.c). */
#include <math.h>
#include <stdio.h>

#include "scroll_logic.h"

static int failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #cond);                      \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static bool near(double a, double b)
{
    return fabs(a - b) < 1e-6;
}

/* Jeden krok: suma przyrostów = krok, ease-out (pierwsza połowa czasu > połowa drogi). */
static void test_single_step(void)
{
    scroll_logic s;
    scroll_logic_init(&s);
    scroll_logic_add(&s, 90, 1000);
    bool done = false;
    double sum = 0, half = 0;
    int frames = 0;
    for (int64_t t = 1000; !done; t += 8333) {
        sum += scroll_logic_step(&s, t, &done);
        if (t - 1000 <= SCROLL_LOGIC_DURATION_US / 2)
            half = sum;
        frames++;
        CHECK(frames < 100);
    }
    CHECK(near(sum, 90));
    CHECK(half > 45);
    /* 120 ms przy 120 Hz: kilkanaście klatek, nie jedna. */
    CHECK(frames >= 14);
    CHECK(!s.active);
}

/* Żaden przyrost nie jest całym krokiem (to właśnie było „zacięcie”). */
static void test_no_jump(void)
{
    scroll_logic s;
    scroll_logic_init(&s);
    scroll_logic_add(&s, 90, 0);
    bool done = false;
    for (int64_t t = 8333; !done; t += 8333)
        CHECK(scroll_logic_step(&s, t, &done) < 40);
}

/* Krok w trakcie animacji dolicza się do reszty drogi. */
static void test_accumulate(void)
{
    scroll_logic s;
    scroll_logic_init(&s);
    scroll_logic_add(&s, -80, 0);
    bool done = false;
    double sum = scroll_logic_step(&s, 40000, &done);
    CHECK(!done);
    scroll_logic_add(&s, -80, 40000);
    int64_t t = 40000;
    while (!done) {
        t += 8333;
        sum += scroll_logic_step(&s, t, &done);
    }
    CHECK(near(sum, -160));
    /* Koniec liczony od ostatniego kroku. */
    CHECK(t >= 40000 + SCROLL_LOGIC_DURATION_US);
}

static void test_stop_and_step(void)
{
    scroll_logic s;
    scroll_logic_init(&s);
    bool done = false;
    CHECK(scroll_logic_step(&s, 0, &done) == 0 && done);
    scroll_logic_add(&s, 50, 0);
    scroll_logic_stop(&s);
    CHECK(scroll_logic_step(&s, 10000, &done) == 0 && done);
    /* Po stop nowy krok nie dolicza starej reszty. */
    scroll_logic_add(&s, 30, 0);
    CHECK(near(scroll_logic_step(&s, SCROLL_LOGIC_DURATION_US, &done), 30) && done);
    /* Krok jak w GtkScrolledWindow: page_size^(2/3). */
    CHECK(near(scroll_logic_wheel_step(1000), 100));
    CHECK(scroll_logic_wheel_step(0) == 0);
}

int main(void)
{
    test_single_step();
    test_no_jump();
    test_accumulate();
    test_stop_and_step();
    if (failures == 0)
        printf("test_scroll_logic: OK\n");
    return failures == 0 ? 0 : 1;
}
