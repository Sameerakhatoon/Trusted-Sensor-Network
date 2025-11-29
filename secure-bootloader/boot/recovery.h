/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Recovery mode (spec s6.14, SB-REC-04, SB-REC-05): UDS on CAN and UART at
 * the same time, a banner frame, the red LED at 2 Hz (blue in the
 * programming session), IWDG kicked, and no timeout to a reset unless an
 * image is bootable and recovery was only requested.
 */
#ifndef TSN_RECOVERY_H
#define TSN_RECOVERY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "uds_boot.h"

typedef struct {
    uint8_t reason;           /* REC_* */
    bool image_bootable;
    const uint8_t *first_req; /* a request caught in the boot-catch window */
    size_t first_len;
    uds_link_t first_link;
} recovery_args_t;

_Noreturn void recovery_run(const recovery_args_t *a, uds_boot_backend_t *be);

#endif /* TSN_RECOVERY_H */
