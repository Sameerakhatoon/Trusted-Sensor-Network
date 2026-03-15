/*
 * boot_dids.h - the bootloader DIDs the application mirrors (shared
 * contract 00-index.md, resolved conflict 1; repo 2 docs/uds-contract.md):
 * 0xFD00 to 0xFD02 and 0xFD10 answer with repo 2's layouts, so a tester has
 * one parser whichever side answers. 0xFD00 is boot_glue_did_fd00(); the
 * rest are packed here. Pure: host tested (test_boot_dids).
 */
#ifndef BOOT_DIDS_H
#define BOOT_DIDS_H

#include <stdint.h>

/* 0xFD10 execution mode: 0x00 application, 0x01 bootloader recovery,
 * 0x02 bootloader programming. */
#define BOOT_DID_MODE_APPLICATION 0x00u
#define BOOT_DID_FD01_LEN         200u
#define BOOT_DID_FD02_LEN         32u

/* 0xFD02 counters and health, repo 2's layout: eight u32, big-endian. */
typedef struct {
    uint32_t meta_seq;       /* sequence number of the newest boot-state record */
    uint32_t meta_writes;    /* records written since reset */
    uint32_t erase_s2;       /* erase counts of the two store sectors */
    uint32_t erase_s3;
    uint32_t isotp_overruns; /* ISO-TP receive overflows */
    uint32_t cobs_discards;  /* always 0 in the application: no COBS input */
    uint32_t busoff;         /* CAN bus-off count */
    uint32_t last_verify_us; /* duration of the last image check since reset, us; 0 if none */
} boot_fd02_t;

/* Each returns the length written, or -1 when cap is too small. */
int boot_did_fd10(uint8_t *out, uint16_t cap);
/* The first 200 bytes of the boot share, or zeros when there is none
 * (share NULL), as repo 2 answers. */
int boot_did_fd01(const uint8_t *share, uint8_t *out, uint16_t cap);
int boot_did_fd02(const boot_fd02_t *in, uint8_t *out, uint16_t cap);

#endif /* BOOT_DIDS_H */
