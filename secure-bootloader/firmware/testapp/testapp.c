/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Test application for the Renode suites (EM-01 to EM-13). Built once per
 * slot and behaviour, linked at the slot base with the 512-byte header,
 * signed by tsnsign. It reports the handoff state the bootloader left
 * (EM-02), checks the boot share (EM-12), links lib/bootstate exactly as
 * repo 3's application does, and then behaves as compiled:
 *   CONFIRM  confirms a trial after its "self-test" and runs (EM-03)
 *   HANG     never kicks the IWDG, so every trial boot is reset (EM-13)
 *   PROG     writes the "PROG" magic to RTC_BKP0R and resets (EM-09)
 *   CYCLE    confirms, then re-installs the other slot, forever (EM-05)
 */
#include <string.h>

#include "bm_flash.h"
#include "bm_regs.h"
#include "bm_sys.h"
#include "bm_uart.h"
#include "boot_share.h"
#include "bootstate.h"
#include "sha256.h"
#include "tsn_layout.h"
#include "tsn_le.h"

#define SCB_VTOR     (*(volatile uint32_t *)0xE000ED08u)
#define NVIC_ISER(i) (*(volatile uint32_t *)(0xE000E100u + 4u * (i)))
#define SCB_AIRCR    (*(volatile uint32_t *)0xE000ED0Cu)

static void out(const char *s)
{
    (void)bm_uart_write(s, strlen(s));
    if (bm_uart_flush(200u) != BM_OK) {
        /* best effort */
    }
}

static void hex(uint32_t v, unsigned digits)
{
    static const char hx[] = "0123456789abcdef";
    char b[9];
    for (unsigned i = 0u; i < digits; i++) {
        b[i] = hx[(v >> (4u * (digits - 1u - i))) & 0xFu];
    }
    b[digits] = '\0';
    out(b);
}

static void kv(const char *k, uint32_t v, unsigned digits)
{
    out(" ");
    out(k);
    out("=");
    hex(v, digits);
}

static void kick(void)
{
    BM_WR(BM_IWDG->KR, BM_IWDG_KEY_REFRESH);
}

static int f_erase(void *ctx, uint32_t addr)
{
    (void)ctx;
    int s = bm_flash_sector_of(addr);
    if ((s < 0) || (bm_flash_unlock() != BM_OK)) {
        return -1;
    }
    bm_err_t e = bm_flash_erase_sector(s);
    bm_flash_lock();
    return (e == BM_OK) ? 0 : -1;
}

static int f_prog(void *ctx, uint32_t addr, const uint32_t *w, size_t n)
{
    (void)ctx;
    if (bm_flash_unlock() != BM_OK) {
        return -1;
    }
    bm_err_t e = bm_flash_program(addr, w, n * 4u);
    bm_flash_lock();
    return (e == BM_OK) ? 0 : -1;
}

static int f_read(void *ctx, uint32_t addr, void *buf, size_t n)
{
    (void)ctx;
    (void)memcpy(buf, (const void *)(uintptr_t)addr, n);
    return 0;
}

static const bs_flash_if_t k_flash = {f_erase, f_prog, f_read, NULL};

static _Noreturn void reset(void)
{
    __asm volatile("dsb");
    SCB_AIRCR = 0x05FA0004u;
    for (;;) {
    }
}

int main(void);
int main(void)
{
    /* Handoff state, read before this image enables anything (EM-02). */
    uint32_t vtor = SCB_VTOR;
    uint32_t nvic = NVIC_ISER(0) | NVIC_ISER(1) | NVIC_ISER(2);
    uint32_t control;
    __asm volatile("mrs %0, control" : "=r"(control));
    uint32_t msp0 = *(volatile uint32_t *)(uintptr_t)vtor;

    bm_uart_cfg_t cfg = {115200u};
    if (bm_uart_init(&cfg, NULL, NULL) != BM_OK) {
        reset();
    }
    const bl_boot_share_t *sh = (const bl_boot_share_t *)(uintptr_t)TSN_BOOT_SHARE_BASE;
    out("\r\nTESTAPP ");
    char sl[2] = {TESTAPP_SLOT, '\0'};
    out(sl);
    out(" v" TESTAPP_VERSION);
    kv("mode", sh->boot_mode, 2u);
    kv("slot", sh->boot_slot, 2u);
    out(measure_check(sh) == 0 ? " share=ok" : " share=BAD");
    kv("vtor", vtor, 8u);
    kv("msp", msp0, 8u);
    kv("nvic", nvic, 8u);
    kv("control", control, 2u);
    kv("events", sh->n_events, 2u);
    kv("seq", sh->meta_seq, 8u);
    kv("ctr", sh->img_sec_counter, 8u);
    kv("floor", sh->sec_floor, 8u);
    kv("rbreason", sh->rollback_reason, 2u);
    kv("agg",
       ((uint32_t)sh->aggregate[0] << 24) | ((uint32_t)sh->aggregate[1] << 16) |
           ((uint32_t)sh->aggregate[2] << 8) | sh->aggregate[3],
       8u);
    out("\r\n");

    if ((bm_flash_init(NULL, 0u) != BM_OK) || (bm_flash_set_psize(BM_FLASH_PSIZE_X32) != BM_OK)) {
        out("FLASH INIT FAILED\r\n");
    }
    bs_state_t st;
    if ((bs_init(&k_flash) == BS_OK) && (bs_read(&st) == BS_OK)) {
        out("STATE");
        kv("active", st.active_slot, 2u);
        kv("trial", st.trial_slot, 2u);
        kv("A", st.state[0], 2u);
        kv("B", st.state[1], 2u);
        kv("G", st.state[2], 2u);
        kv("floor", st.sec_floor, 8u);
        kv("node", bs_node_index(), 2u);
        out("\r\n");
    }

#if defined(TSN_HIL_HOOKS) && (TSN_HIL_HOOKS != 0)
    /* HIL-12: the bootloader locked FLASH_OPTCR until reset; the correct
     * key sequence must not unlock it (RM0090 s3.9.2). */
    {
        volatile uint32_t *optkeyr = (volatile uint32_t *)0x40023C08u;
        volatile uint32_t *optcr = (volatile uint32_t *)0x40023C14u;
        *optkeyr = 0x08192A3Bu;
        *optkeyr = 0x4C5D6E7Fu;
        out("OPTUNLOCK tried=1");
        kv("optlock", *optcr & 1u, 1u);
        out("\r\n");
    }
#endif
#if defined(TESTAPP_MODE_HANG)
    out("HANG\r\n");
    for (;;) {
        /* no IWDG kick: the watchdog resets this trial */
    }
#elif defined(TESTAPP_MODE_CYCLE)
    /* EM-05: every boot writes records. In a trial, request confirmation
     * and reset (the bootloader commits); when confirmed, re-install the
     * other slot's image (EMPTY then PENDING with its digest, the records
     * UDS would write after a download) and reset into its trial. Five
     * records per slot switch; the 4-record test build compacts on almost
     * every boot. */
    kick();
    /* "Boot OK" for SB-REC-06: without it the bootloader counts every one
     * of these short boots as a failure and enters recovery (REASON=3)
     * after five, which is what the first EM-05 run found. */
    bm_bkp_unlock();
    bm_bkp_write(1u, 0u);
    if (sh->boot_mode == 2u) {
        int rc = bs_confirm_current();
        out("CONFIRM");
        kv("rc", (uint32_t)rc, 2u);
        out("\r\n");
    } else if (sh->boot_mode == 1u) {
        uint8_t other = (uint8_t)(1u - sh->boot_slot);
        uint32_t base = (other == 0u) ? TSN_SLOT_A_BASE : TSN_SLOT_B_BASE;
        const uint8_t *img = (const uint8_t *)(uintptr_t)base;
        uint32_t payload = le32(&img[0x08]);
        uint32_t prot = le16(&img[0x10]);
        uint8_t digest[32];
        sha256(img, 512u + payload + prot, digest); /* image-format.md s5 step 5 */
        int e = bs_mark_empty(other);
        int p = bs_mark_pending(other, digest, 0x01000000u);
        out("CYCLE");
        kv("other", other, 2u);
        kv("empty", (uint32_t)e, 2u);
        kv("pending", (uint32_t)p, 2u);
        out("\r\n");
    } else {
        out("CYCLE IDLE\r\n");
        for (;;) {
            kick();
        }
    }
    reset();
#elif defined(TESTAPP_MODE_PROG)
    bm_bkp_unlock();
    bm_bkp_write(1u, 0u);
    bm_bkp_write(0u, 0x50524F47u); /* "PROG": request the bootloader's programming mode */
    out("PROG\r\n");
    reset();
#else
    if (sh->boot_mode == 2u) { /* TRIAL */
        int rc = bs_confirm_current();
        out("CONFIRM");
        kv("rc", (uint32_t)rc, 2u);
        out("\r\n");
    }
    bm_bkp_unlock();
    bm_bkp_write(1u, 0u); /* "boot OK": clears the consecutive-failure counter */
    out("RUNNING\r\n");
    for (uint32_t n = 0u;; n++) {
        kick();
        bm_delay_us(1000u);
        if ((n % 2000u) == 0u) {
            out("ALIVE\r\n");
        }
    }
#endif
    (void)reset;
}
