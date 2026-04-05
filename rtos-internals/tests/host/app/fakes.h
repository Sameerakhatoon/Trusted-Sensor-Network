/*
 * fakes.h - a fake flash with the F4 rules (erase to 0xFF, program only
 * clears bits), a fake repo 2 boot state, a fake verifier and a DID table,
 * shared by the UDS, update agent and fuzz tests.
 */
#ifndef FAKES_H
#define FAKES_H

#include <stdbool.h>
#include <stdint.h>

#include "upd.h"
#include "upd_uds.h"

#define FAKE_FLASH_BASE 0x08020000u
#define FAKE_FLASH_SIZE (0x08080000u + UPD_SLOT_SIZE - FAKE_FLASH_BASE)

typedef struct {
    uint8_t mem[FAKE_FLASH_SIZE];
    int erases, programs;
    int fail_program_at; /* 0: never, n: the n-th program call fails */
    uint32_t clock_ms;
} fake_flash_t;

typedef struct {
    upd_boot_info_t info;
    int empties, pendings;
    uint8_t last_empty, last_pending;
    uint8_t pending_digest[32];
    uint32_t pending_version;
} fake_boot_t;

typedef struct {
    uint8_t acc[32];
    uint8_t result;
    upd_image_info_t info;
    int checks;
} fake_verify_t;

extern fake_flash_t ff;
extern fake_boot_t fb;
extern fake_verify_t fv;
extern upd_flash_if_t ff_if;
extern upd_boot_if_t fb_if;
extern upd_verify_if_t fv_if;
extern upd_ctx_t U;
extern upd_uds_t UB;

void fakes_reset(void);
uint32_t fake_now(void);
int fake_read_did(void *ctx, uint16_t did, uint8_t *out, uint16_t cap);
void fake_hash(const uint8_t *p, uint32_t n, uint8_t out[32]);

#endif
