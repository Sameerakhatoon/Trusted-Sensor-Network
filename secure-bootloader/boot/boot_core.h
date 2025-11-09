/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Boot core: steps 7 to 11 of the boot sequence (spec s6.3.2) over
 * abstract flash and OTP interfaces, so the same code runs in the
 * bootloader and in the host FI-01 campaign.
 */
#ifndef TSN_BOOT_CORE_H
#define TSN_BOOT_CORE_H

#include "boot_fsm.h"
#include "flash_if.h"
#include "otp_counter.h"

typedef struct {
    const bs_flash_if_t *flash;
    const otp_if_t *otp;        /* NULL in the dev profile */
    boot_env_t env;
    boot_inputs_t in;           /* button, magic, catch, fail count, prot mismatch */
} boot_platform_t;

typedef struct {
    int      bs_init_rc;
    int      write_rc;
    int      otp_rc;
    uint32_t meta_seq;          /* sequence number after the boot */
} boot_result_t;

/* Scan metadata, read OTP floors, decide, append the record, catch OTP up
 * with the flash floors (flash first, then OTP: SB-CTR-05). */
void boot_run(boot_platform_t *p, boot_decision_t *d, boot_result_t *res);

#endif /* TSN_BOOT_CORE_H */
