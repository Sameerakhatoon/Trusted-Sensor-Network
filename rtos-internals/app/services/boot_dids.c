/* boot_dids.c - see boot_dids.h. */
#include "boot_dids.h"

#include <string.h>

static void put32be(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

int boot_did_fd10(uint8_t *out, uint16_t cap)
{
    if (cap < 1u) {
        return -1;
    }
    out[0] = BOOT_DID_MODE_APPLICATION;
    return 1;
}

int boot_did_fd01(const uint8_t *share, uint8_t *out, uint16_t cap)
{
    if (cap < BOOT_DID_FD01_LEN) {
        return -1;
    }
    if (share != NULL) {
        memcpy(out, share, BOOT_DID_FD01_LEN);
    } else {
        memset(out, 0, BOOT_DID_FD01_LEN);
    }
    return (int)BOOT_DID_FD01_LEN;
}

int boot_did_fd02(const boot_fd02_t *in, uint8_t *out, uint16_t cap)
{
    if (cap < BOOT_DID_FD02_LEN) {
        return -1;
    }
    const uint32_t v[8] = {in->meta_seq,       in->meta_writes,    in->erase_s2, in->erase_s3,
                           in->isotp_overruns, in->cobs_discards, in->busoff,   in->last_verify_us};
    for (unsigned i = 0; i < 8u; i++) {
        put32be(&out[4u * i], v[i]);
    }
    return (int)BOOT_DID_FD02_LEN;
}
