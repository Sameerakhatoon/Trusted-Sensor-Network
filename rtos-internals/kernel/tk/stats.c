/*
 * stats.c - measurement hooks and the console report (spec 6.10).
 *
 * Per-task run time comes from the port's 64-bit cycle counter read at every
 * switch (TK-MEAS-01). The switch routine itself stamps tk_sw_stamp[0] on
 * entry and tk_sw_stamp[1] just before it returns to the next task; the
 * difference of the previous switch is folded into min, max and mean at the
 * next switch (TK-MEAS-02), so the stamping costs only two stores.
 */
#include <stdarg.h>

#include "tk_internal.h"

volatile uint32_t tk_sw_stamp[2];
static uint32_t sw_seen;

void tk_stats_switch(tk_tcb_t *out, tk_tcb_t *in)
{
    uint32_t now = (uint32_t)tk_port_cycles();
    uint32_t ran = now - out->stats.last_in;
    out->stats.run_cycles += ran;
    out->stats.job_cycles += ran;
    in->stats.last_in = now;
    in->stats.switches_in++;

    uint32_t t0 = tk_sw_stamp[0];
    uint32_t t1 = tk_sw_stamp[1];
    if (sw_seen != 0u && t1 != t0) {
        uint32_t d = t1 - t0;
        tk_kstats_t *k = &tk_sched.k;
        k->sw_count++;
        k->sw_sum += d;
        if (d < k->sw_min) {
            k->sw_min = d;
        }
        if (d > k->sw_max) {
            k->sw_max = d;
        }
    }
    sw_seen = 1u;
}

/* Job accounting for the overrun experiments: the running task's own cycles
 * between job_begin and job_end, preemption excluded (TA-RTA-01). */
void tk_job_begin(void)
{
    tk_crit_enter();
    tk_tcb_t *c = tk_current;
    uint32_t now = (uint32_t)tk_port_cycles();
    c->stats.run_cycles += now - c->stats.last_in;
    c->stats.last_in = now;
    c->stats.job_cycles = 0u;
    tk_crit_exit();
}

void tk_job_end(void)
{
    tk_crit_enter();
    tk_tcb_t *c = tk_current;
    uint32_t now = (uint32_t)tk_port_cycles();
    uint32_t ran = now - c->stats.last_in;
    c->stats.run_cycles += ran;
    c->stats.last_in = now;
    c->stats.job_cycles += ran;
    if (c->stats.job_cycles > c->stats.max_job_cycles) {
        c->stats.max_job_cycles = c->stats.job_cycles;
    }
    tk_crit_exit();
}

/* ---- a tiny printf: %s %c %d %u %x %llu, width and zero pad ------------- */

static void out_str(tk_putc_t out, const char *s, int width)
{
    int n = 0;
    for (const char *p = s; *p != '\0'; p++) {
        n++;
    }
    for (; n < width; n++) {
        out(' ');
    }
    while (*s != '\0') {
        out(*s++);
    }
}

static void out_num(tk_putc_t out, uint64_t v, uint32_t base, bool neg, int width, char pad)
{
    char buf[24];
    int i = 0;
    do {
        uint32_t d = (uint32_t)(v % base);
        buf[i++] = (char)(d < 10u ? '0' + d : 'a' + d - 10u);
        v /= base;
    } while (v != 0u && i < 22);
    if (neg) {
        buf[i++] = '-';
    }
    for (int n = i; n < width; n++) {
        out(pad);
    }
    while (i > 0) {
        out(buf[--i]);
    }
}

void tk_print(tk_putc_t out, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    for (const char *f = fmt; *f != '\0'; f++) {
        if (*f != '%') {
            out(*f);
            continue;
        }
        f++;
        char pad = ' ';
        int width = 0;
        int longs = 0;
        if (*f == '0') {
            pad = '0';
            f++;
        }
        while (*f >= '0' && *f <= '9') {
            width = width * 10 + (*f - '0');
            f++;
        }
        while (*f == 'l') {
            longs++;
            f++;
        }
        if (*f == '\0') {
            break; /* a lone % at the end prints nothing */
        }
        switch (*f) {
        case 's': {
            const char *s = va_arg(ap, const char *);
            out_str(out, s != NULL ? s : "(null)", width);
            break;
        }
        case 'c':
            out((char)va_arg(ap, int));
            break;
        case 'd': {
            int64_t v = longs >= 2 ? va_arg(ap, long long) : (int64_t)va_arg(ap, int);
            out_num(out, (uint64_t)(v < 0 ? -v : v), 10u, v < 0, width, pad);
            break;
        }
        case 'u':
        case 'x': {
            uint64_t v = longs >= 2 ? va_arg(ap, unsigned long long)
                                    : (uint64_t)va_arg(ap, unsigned int);
            out_num(out, v, *f == 'u' ? 10u : 16u, false, width, pad);
            break;
        }
        case '%':
            out('%');
            break;
        default:
            out('?');
            break;
        }
        if (*f == '\0') {
            break;
        }
    }
    va_end(ap);
}

static const char *state_name(uint8_t s)
{
    static const char *const names[] = {"ready", "run", "block", "susp", "dead"};
    return s < 5u ? names[s] : "?";
}

/* TK-MEAS-04: name, priority, state, CPU share, switches, stack high-water
 * mark, and the kernel switch-time statistics. */
void tk_stats_dump(tk_putc_t out)
{
    uint64_t total = 0u;
    for (uint32_t i = 0; i < tk_sched.ntasks; i++) {
        total += tk_sched.tasks[i]->stats.run_cycles;
    }
    tk_print(out, "task          prio  state  cpu%%  switches  stack_free\n");
    for (uint32_t i = 0; i < tk_sched.ntasks; i++) {
        const tk_tcb_t *t = tk_sched.tasks[i];
        uint32_t pct10 =
            total != 0u ? (uint32_t)((t->stats.run_cycles * 1000u) / total) : 0u;
        tk_print(out, "%12s  %2u/%2u %6s %3u.%u  %8u  %6u\n", t->name, t->eff_prio, t->base_prio,
                 state_name(t->state), pct10 / 10u, pct10 % 10u, t->stats.switches_in,
                 tk_stack_hwm(t));
    }
    const tk_kstats_t *k = &tk_sched.k;
    uint32_t mean = k->sw_count != 0u ? (uint32_t)(k->sw_sum / k->sw_count) : 0u;
    tk_print(out, "switch cycles: n=%u min=%u max=%u mean=%u\n", k->sw_count,
             k->sw_count != 0u ? k->sw_min : 0u, k->sw_max, mean);
    tk_print(out, "msp free words: %u, overflows: %u\n", tk_msp_hwm(), k->overflows);
}
