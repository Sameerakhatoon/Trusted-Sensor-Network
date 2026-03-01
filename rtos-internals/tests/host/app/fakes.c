#include "fakes.h"

#include <string.h>

#include "can_ids.h"

fake_flash_t ff;
fake_boot_t fb;
fake_verify_t fv;
upd_ctx_t U;
upd_uds_t UB;

uint32_t fake_now(void) { return ff.clock_ms; }

static int f_erase(void *ctx, uint32_t addr)
{
    (void)ctx;
    if (addr < FAKE_FLASH_BASE || addr + UPD_SECTOR_SIZE > FAKE_FLASH_BASE + FAKE_FLASH_SIZE ||
        (addr - FAKE_FLASH_BASE) % UPD_SECTOR_SIZE != 0u) {
        return -1;
    }
    memset(&ff.mem[addr - FAKE_FLASH_BASE], 0xFF, UPD_SECTOR_SIZE);
    ff.erases++;
    ff.clock_ms += 1000u; /* a typical 128 KB erase (DS8626) */
    return 0;
}

static int f_program(void *ctx, uint32_t addr, const uint8_t *p, uint32_t n)
{
    (void)ctx;
    ff.programs++;
    if (ff.fail_program_at != 0 && ff.programs == ff.fail_program_at) {
        return -1;
    }
    if (addr < FAKE_FLASH_BASE || addr + n > FAKE_FLASH_BASE + FAKE_FLASH_SIZE) {
        return -1;
    }
    for (uint32_t i = 0; i < n; i++) {
        ff.mem[addr - FAKE_FLASH_BASE + i] &= p[i]; /* flash can only clear bits */
    }
    return 0;
}

static int f_read(void *ctx, uint32_t addr, uint8_t *p, uint32_t n)
{
    (void)ctx;
    if (addr < FAKE_FLASH_BASE || addr + n > FAKE_FLASH_BASE + FAKE_FLASH_SIZE) {
        return -1;
    }
    memcpy(p, &ff.mem[addr - FAKE_FLASH_BASE], n);
    return 0;
}

static int b_read(void *ctx, upd_boot_info_t *out)
{
    (void)ctx;
    *out = fb.info;
    return 0;
}

static int b_empty(void *ctx, uint8_t slot)
{
    (void)ctx;
    fb.empties++;
    fb.last_empty = slot;
    return 0;
}

static int b_pending(void *ctx, uint8_t slot, const uint8_t d[32], uint32_t version)
{
    (void)ctx;
    fb.pendings++;
    fb.last_pending = slot;
    memcpy(fb.pending_digest, d, 32);
    fb.pending_version = version;
    return 0;
}

void fake_hash(const uint8_t *p, uint32_t n, uint8_t out[32])
{
    memset(out, 0, 32);
    for (uint32_t i = 0; i < n; i++) {
        out[i % 32u] = (uint8_t)(out[i % 32u] * 31u + p[i] + 1u);
    }
}

static void v_init(void *ctx)
{
    (void)ctx;
    memset(fv.acc, 0, 32);
}

static uint32_t v_pos;
static void v_update(void *ctx, const uint8_t *p, uint32_t n)
{
    (void)ctx;
    for (uint32_t i = 0; i < n; i++, v_pos++) {
        fv.acc[v_pos % 32u] = (uint8_t)(fv.acc[v_pos % 32u] * 31u + p[i] + 1u);
    }
}

static void v_final(void *ctx, uint8_t d[32])
{
    (void)ctx;
    memcpy(d, fv.acc, 32);
}

static uint8_t v_check(void *ctx, uint32_t base, uint32_t size, const uint8_t d[32],
                       upd_image_info_t *info)
{
    (void)ctx;
    (void)d;
    (void)base;
    (void)size;
    fv.checks++;
    *info = fv.info;
    return fv.result;
}

upd_flash_if_t ff_if = {f_erase, f_program, f_read, NULL};
upd_boot_if_t fb_if = {b_read, b_empty, b_pending, NULL};
upd_verify_if_t fv_if = {v_init, v_update, v_final, v_check, NULL};

void fakes_reset(void)
{
    memset(&ff, 0xFF, sizeof ff.mem);
    ff.erases = ff.programs = ff.fail_program_at = 0;
    ff.clock_ms = 0;
    memset(&fb, 0, sizeof fb);
    fb.info.active_slot = 0;
    fb.info.lib_version_ok = true;
    fb.info.security_floor = 3;
    memset(&fv, 0, sizeof fv);
    fv.result = UPD_CHECK_OK;
    fv.info.version = 0x01010000u;
    fv.info.security_counter = 3;
    memset(fv.info.digest, 0xD1, sizeof fv.info.digest); /* the image digest, not the transfer hash */
    v_pos = 0;
    upd_init(&U, &ff_if, &fb_if, &fv_if, fake_now);
    UB.upd = &U;
    UB.inject = NULL;
    UB.reset = NULL;
    upd_uds_bind(&UB);
}

int fake_read_did(void *ctx, uint16_t did, uint8_t *out, uint16_t cap)
{
    (void)ctx;
    if (did == UDS_DID_APP_VERSION) {
        static const uint8_t v[8] = {1, 1, 0, 7, 0xde, 0xad, 0xbe, 0xef};
        if (cap < 8u) {
            return -0x14;
        }
        memcpy(out, v, 8);
        return 8;
    }
    if (did == UDS_DID_EVENT_LOG_TAIL) {
        if (cap < 300u) {
            return -0x14;
        }
        for (int i = 0; i < 300; i++) {
            out[i] = (uint8_t)i;
        }
        return 300;
    }
    return -(int)UDS_NRC_REQUEST_OUT_OF_RANGE;
}
