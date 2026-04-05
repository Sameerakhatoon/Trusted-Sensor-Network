/*
 * blinky.c - M1 demo: two tk tasks blink two LEDs at different rates. On the
 * board the trace pins PE8 to PE10 show every switch (capture
 * captures/m1-first-switch.sr, T-LA-01 style); in Renode the console lines
 * and the LED GPIO writes are checked.
 */
#include "board.h"
#include "tk.h"
#include "ttest.h"

static tk_tcb_t green_tcb, orange_tcb, report_tcb;
static uint32_t green_stack[256] __attribute__((aligned(32)));
static uint32_t orange_stack[256] __attribute__((aligned(32)));
static uint32_t report_stack[384] __attribute__((aligned(32)));
static volatile uint32_t leds, green_toggles, orange_toggles;

static void set_led(uint32_t bit, bool on)
{
    tk_crit_enter();
    leds = on ? (leds | bit) : (leds & ~bit);
    board_leds(leds);
    tk_crit_exit();
}

static void green(void *arg)
{
    (void)arg;
    uint32_t last = tk_now();
    for (bool on = true;; on = !on) {
        set_led(1u, on);
        green_toggles++;
        tk_delay_until(&last, 250);
    }
}

static void orange(void *arg)
{
    (void)arg;
    uint32_t last = tk_now();
    for (bool on = true;; on = !on) {
        set_led(2u, on);
        orange_toggles++;
        tk_delay_until(&last, 400);
    }
}

static void report(void *arg)
{
    (void)arg;
    for (uint32_t s = 1;; s++) {
        tk_delay(1000);
        T_PRINT("blinky t=%us green=%u orange=%u\n", s, green_toggles, orange_toggles);
        if (s == 3u) {
            tk_stats_dump(ttest_putc);
            T_CHECK(green_toggles >= 12u && green_toggles <= 13u);
            T_CHECK(orange_toggles >= 8u && orange_toggles <= 9u);
            ttest_end();
        }
    }
}

int main(void)
{
    board_init();
    T_BEGIN("tk_blinky");
    tk_init();
    (void)tk_task_create(&green_tcb, "green", green, NULL, green_stack, 256, 3);
    (void)tk_task_create(&orange_tcb, "orange", orange, NULL, orange_stack, 256, 3);
    (void)tk_task_create(&report_tcb, "report", report, NULL, report_stack, 384, 5);
    tk_start();
    return 0;
}
