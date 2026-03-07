/*
 * boot_share.h - repo 2's boot share (its docs/image-format.md section 8,
 * 0x2001F800, 1 KB, read-only for the application) and the reset-cause
 * decoding shared with the HAL. Pure: host tested (T-HOST, boot share).
 *
 * Repo 2's bootloader reads RCC_CSR, clears the flags (RMVF) and stores the
 * top byte in the share, so under the bootloader the application finds
 * RCC_CSR empty and must take the cause from here.
 */
#ifndef BOOT_SHARE_H
#define BOOT_SHARE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BOOT_SHARE_ADDR  0x2001F800u
#define BOOT_SHARE_MAGIC 0x52485342u /* "BSHR" */
#define BOOT_SHARE_SIZE  268u        /* sizeof(bl_boot_share_t), version 1 */

typedef struct {
    uint32_t bl_version;
    uint8_t boot_mode; /* NORMAL 1, TRIAL 2, ROLLBACK 3, GOLDEN 4 */
    uint8_t boot_slot;
    uint8_t trial_attempt;
    uint8_t csr_top; /* RCC_CSR bits 31..24 as the bootloader read them */
    uint8_t rollback_reason;
    uint32_t img_version;
    uint32_t flags;
} boot_share_t;

typedef uint32_t (*boot_share_crc_fn)(const uint8_t *p, size_t n); /* zlib CRC-32 */

/* True when magic, version, size and CRC agree; fills out. */
bool boot_share_parse(const uint8_t *p, boot_share_crc_fn crc, boot_share_t *out);

/* RESET_CAUSE_* from an RCC_CSR value (RM0090 7.3.21); RESET_CAUSE_UNKNOWN
 * when no flag is set. Priority: WWDG, IWDG, low power, software, power-on,
 * brown-out, pin (a POR also sets PIN and BOR). */
uint8_t reset_cause_from_csr(uint32_t csr);

#endif /* BOOT_SHARE_H */
