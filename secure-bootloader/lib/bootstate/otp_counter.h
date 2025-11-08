/* SPDX-License-Identifier: Apache-2.0 */
/*
 * OTP thermometer counters (spec s6.6.2, production profile only).
 *
 * RM0090 s3.8: 16 blocks of 32 bytes at 0x1FFF7800 plus a 16-byte lock
 * block at 0x1FFF7A00. OTP cannot be erased; programming can only clear
 * bits. Each increment programs one more byte to 0x00, so the stored value
 * can only grow.
 *
 * Builds without TSN_OTP_COUNTERS (the dev profile) get stubs that read 0
 * and never write: the dev image contains no OTP write path at all
 * (SB-CTR-07, checked by CI-02 on the symbol table).
 */
#ifndef TSN_OTP_COUNTER_H
#define TSN_OTP_COUNTER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { OTP_CTR_APP = 0, OTP_CTR_GOLDEN, OTP_CTR_KEYSERIAL, OTP_CTR_ROOTREV } otp_ctr_id_t;

typedef struct {
    int (*read)(void *ctx, uint32_t addr, void *buf, size_t n);
    int (*program_byte)(void *ctx, uint32_t addr, uint8_t value);
    void *ctx;
} otp_if_t;

#define OTP_CTR_OK         0
#define OTP_CTR_SATURATED  1   /* value above capacity: flash stays authoritative */
#define OTP_CTR_ERR       (-1)

/* Capacity of each counter in increments (ROOTREV: number of roots). */
uint32_t otp_ctr_capacity(otp_ctr_id_t id);

void     otp_ctr_init(const otp_if_t *otp);
/* Thermometer value (ROOTREV: revoked-root bitmask). *tamper is set when a
 * counter block is locked or the bytes are not a clean prefix. */
uint32_t otp_ctr_read(otp_ctr_id_t id, bool *tamper);
/* Program bytes until the counter reads at least value; also completes any
 * partially programmed byte below it. Idempotent. */
int      otp_ctr_raise_to(otp_ctr_id_t id, uint32_t value);

#endif /* TSN_OTP_COUNTER_H */
