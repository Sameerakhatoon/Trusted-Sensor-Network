/* SPDX-License-Identifier: Apache-2.0 */
#include "cobs.h"

/*
 * Encoding: the output is a sequence of blocks. Each block starts with a
 * code byte c (1 to 255) followed by c - 1 non-zero data bytes. A code
 * below 255 means "and then a zero", except for the last block of the
 * frame; 255 means 254 data bytes with no implied zero. The code byte of
 * the open block is written when the block closes.
 */
size_t cobs_encode(const uint8_t *in, size_t len, uint8_t *out, size_t out_cap)
{
    size_t code_pos = 0u;
    size_t o = 1u;
    uint8_t code = 1u;

    if (out_cap < 1u) {
        return 0u;
    }
    for (size_t i = 0u; i < len; i++) {
        uint8_t b = in[i];
        if (b != 0u) {
            if (o >= out_cap) {
                return 0u;
            }
            out[o] = b;
            o++;
            code++;
        }
        if ((b == 0u) || (code == 0xFFu)) {
            out[code_pos] = code;
            code = 1u;
            code_pos = o;
            /* Open a new block unless a full block ended the input. */
            if ((b == 0u) || ((i + 1u) < len)) {
                if (o >= out_cap) {
                    return 0u;
                }
                o++;
            }
        }
    }
    if (code_pos < o) {
        out[code_pos] = code;
    }
    return o;
}

int cobs_decode(const uint8_t *in, size_t len, uint8_t *out, size_t out_cap, size_t *out_len)
{
    size_t i = 0u;
    size_t o = 0u;

    while (i < len) {
        uint8_t code = in[i];
        if (code == 0u) {
            return COBS_ERR_ZERO;
        }
        i++;
        size_t run = (size_t)code - 1u;
        if (run > (len - i)) {
            return COBS_ERR_CODE;
        }
        for (size_t k = 0u; k < run; k++) {
            if (in[i] == 0u) {
                return COBS_ERR_ZERO;
            }
            if (o >= out_cap) {
                return COBS_ERR_SPACE;
            }
            out[o] = in[i];
            o++;
            i++;
        }
        /* The implied zero, except after a 255 block or at the end. */
        if ((code != 0xFFu) && (i < len)) {
            if (o >= out_cap) {
                return COBS_ERR_SPACE;
            }
            out[o] = 0u;
            o++;
        }
    }
    *out_len = o;
    return COBS_OK;
}
