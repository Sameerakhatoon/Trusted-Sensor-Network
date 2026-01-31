/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Test-side TSN1 image builder. It signs with throwaway *test* keys
 * (deterministic seeds below), not the committed dev keys, so the unit
 * tests can mint any malformed image they need. The Python signer and the
 * shared vectors in test/vectors/ are the independent second
 * implementation (TOOL-02, TOOL-03).
 */
#ifndef TSN_IMGBUILD_H
#define TSN_IMGBUILD_H

#include <stdbool.h>
#include <stdint.h>

#include "image.h"

typedef struct {
    uint8_t  slot;
    uint8_t  image_type;
    uint32_t payload_size;
    uint32_t payload_seed;
    uint8_t  sv_major, sv_minor;
    uint16_t sv_patch;
    uint32_t sv_build;
    uint32_t sec_counter;
    uint16_t hw_board, hw_rev_min, hw_rev_max, hw_flash_kb;
    int32_t  min_key_serial;   /* -1: absent */
    int32_t  revoke_roots;     /* -1: absent */
    int32_t  trial_deadline;   /* -1: absent */
    bool     build_id;
    uint16_t extra_tlv_type;   /* 0: none */
    uint16_t extra_tlv_len;
    uint8_t  root_index;       /* root that signs the certificate */
    int8_t   cert_signer_key;  /* -1: the root; else an image key signs it (FI-07) */
    uint8_t  key_index;        /* which image key is certified and signs */
    uint8_t  key_usage;
    uint8_t  cert_flags;
    uint16_t key_serial;
    uint16_t cert_board;
    uint32_t hdr_flags;
    uint32_t msp;
    uint32_t reset_off;        /* reset vector = load_addr + reset_off, Thumb bit added */
} imgb_params_t;

#define IMGB_N_KEYS 4u

void imgb_defaults(imgb_params_t *p, uint8_t slot);
/* Writes the image at the start of slot_buf (which the caller fills with
 * 0xFF) and returns its length in bytes. */
uint32_t imgb_build(const imgb_params_t *p, uint8_t *slot_buf, uint32_t slot_size);
/* Recompute the SHA256 TLV and the signature after editing hashed bytes. */
void imgb_resign(const imgb_params_t *p, uint8_t *slot_buf, uint32_t slot_size);
void imgb_test_roots(uint8_t roots[TSN_ROOT_COUNT][32]);
void imgb_policy(verify_policy_t *pol, const uint8_t (*roots)[32]);
/* Sign arbitrary data with image key k (SecurityAccess tests). */
void imgb_sign_with_key(uint8_t k, const uint8_t *msg, uint32_t len, uint8_t sig[64]);
void imgb_key_pub(uint8_t k, uint8_t pub[32]);
/* A key certificate for key k signed by root r. */
void imgb_make_cert(uint8_t k, uint8_t r, uint8_t usage, uint8_t flags, uint16_t serial,
                    uint8_t out[KCRT_SIZE]);

#endif /* TSN_IMGBUILD_H */
