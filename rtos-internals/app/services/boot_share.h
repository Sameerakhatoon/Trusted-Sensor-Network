/*
 * boot_share.h - repo 2's boot share (its docs/image-format.md section 8,
 * 0x2001F800, 1 KB, read-only for the application) and the reset-cause
 * decoding shared with the HAL. Pure: host tested (test_boot_share).
 *
 * Repo 2's bootloader reads RCC_CSR and clears the flags (RMVF), so under
 * the bootloader the application finds RCC_CSR empty. The share carries the
 * cause decoded with repo 1's bm_reset_cause_t values (reset_cause) and the
 * raw RCC_CSR[31:24] (csr_flags, repo 2 contract v0.2.0).
 *
 * NODE_STATUS reset_cause keeps the published CAN contract's encoding
 * (v0.1.0: POWER_ON 0 ... LOW_POWER 6, UNKNOWN 31); reset_cause_from_bshr()
 * is the one table between the two.
 */
#ifndef BOOT_SHARE_H
#define BOOT_SHARE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BOOT_SHARE_ADDR  0x2001F800u
#define BOOT_SHARE_MAGIC 0x52485342u /* "BSHR" */
#define BOOT_SHARE_SIZE  268u        /* sizeof(bl_boot_share_t), version 1 */

/* repo 1's bm_reset_cause_t, as repo 2 writes it into reset_cause */
#define BSHR_RESET_UNKNOWN      0u
#define BSHR_RESET_POR          1u
#define BSHR_RESET_BOR          2u
#define BSHR_RESET_IWDG         3u
#define BSHR_RESET_WWDG         4u
#define BSHR_RESET_LOWPOWER     5u
#define BSHR_RESET_SOFTWARE     6u
#define BSHR_RESET_PIN          7u
#define BSHR_RESET_STANDBY_WAKE 8u

typedef struct {
    uint32_t bl_version;
    uint8_t boot_mode; /* NORMAL 1, TRIAL 2, ROLLBACK 3, GOLDEN 4 */
    uint8_t boot_slot;
    uint8_t trial_attempt;
    uint8_t reset_cause; /* BSHR_RESET_* */
    uint8_t rollback_reason;
    uint8_t csr_flags; /* RCC_CSR bits 31..24 as the bootloader read them */
    uint32_t img_version;
    uint32_t flags;
} boot_share_t;

typedef uint32_t (*boot_share_crc_fn)(const uint8_t *p, size_t n); /* zlib CRC-32 */

/* True when magic, version, size and CRC agree; fills out. */
bool boot_share_parse(const uint8_t *p, boot_share_crc_fn crc, boot_share_t *out);

/* The contract's RESET_CAUSE_* for a BSHR_RESET_* value; unknown values give
 * RESET_CAUSE_UNKNOWN. STANDBY_WAKE has no contract value of its own and is
 * reported as LOW_POWER (the node never enters Standby). */
uint8_t reset_cause_from_bshr(uint8_t bshr);

/* The contract's RESET_CAUSE_* from a live RCC_CSR value (RM0090 7.3.21),
 * with repo 1's priority (bm_reset_resolve): power-on wins over every other
 * flag, then brown-out, IWDG, WWDG, low-power, software, pin;
 * RESET_CAUSE_UNKNOWN when no flag is set. */
uint8_t reset_cause_from_csr(uint32_t csr);

#endif /* BOOT_SHARE_H */
