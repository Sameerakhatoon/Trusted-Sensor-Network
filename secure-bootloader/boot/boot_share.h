/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Boot share (spec s6.15.2): the record the bootloader leaves at
 * 0x2001F800 for the application, with the measured-boot event log.
 * Repo 3 includes this header and treats the struct as read-only; it
 * answers DID 0xFD01 with the struct bytes unchanged (SB-MEAS-03).
 */
#ifndef TSN_BOOT_SHARE_H
#define TSN_BOOT_SHARE_H

#include <stdint.h>

#define BSHR_MAGIC    0x52485342u /* "BSHR" */
#define BSHR_VERSION  1u
#define BSHR_EVENTS   5u

#define BSHR_EV_BOOTLOADER 1u
#define BSHR_EV_OPTBYTES   2u
#define BSHR_EV_METADATA   3u
#define BSHR_EV_IMAGE      4u
#define BSHR_EV_KEYCERT    5u

/* flags: same bits as DID 0xFD00 byte 27 */
#define BSHR_FLAG_OTP_TAMPER    0x01u
#define BSHR_FLAG_PRODUCTION    0x02u
#define BSHR_FLAG_RDP1          0x04u
#define BSHR_FLAG_WRP_OK        0x08u
#define BSHR_FLAG_PROT_MISMATCH 0x10u
#define BSHR_FLAG_TRIAL         0x20u

typedef struct {
    uint8_t type;
    uint8_t rsvd[3];
    uint8_t digest[32];
} bshr_event_t;

typedef struct {
    uint32_t magic;
    uint16_t version, size;
    uint32_t bl_version;
    uint8_t  boot_mode;
    uint8_t  boot_slot;
    uint8_t  trial_attempt;
    uint8_t  reset_cause;
    uint8_t  rollback_reason;
    uint8_t  root_index;
    uint16_t key_serial;
    uint32_t img_version, img_sec_counter;
    uint32_t sec_floor;
    uint16_t key_serial_floor;
    uint16_t trial_deadline_s;
    uint32_t meta_seq;
    uint32_t boot_time_us;
    uint32_t flags;
    uint8_t  n_events;
    uint8_t  reserved[3];
    bshr_event_t event[BSHR_EVENTS];
    uint8_t  aggregate[32];
    uint32_t crc32;
} bl_boot_share_t;

_Static_assert(sizeof(bl_boot_share_t) <= 1024u, "boot share exceeds its 1 KB region");

/* Measured boot (SB-MEAS-01, -02). Host-testable (UT-43). */
void measure_begin(bl_boot_share_t *s);
void measure_add(bl_boot_share_t *s, uint8_t type, const uint8_t digest[32]);
void measure_seal(bl_boot_share_t *s);        /* computes the CRC over everything before it */
int  measure_check(const bl_boot_share_t *s); /* 0 if magic, size, aggregate and CRC agree */

#endif /* TSN_BOOT_SHARE_H */
