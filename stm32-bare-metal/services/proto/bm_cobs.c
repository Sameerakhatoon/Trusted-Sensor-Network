/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_cobs.h"

size_t bm_cobs_encode(const uint8_t *in, size_t len, uint8_t *out, size_t cap)
{
    if ((out == NULL) || (cap < BM_COBS_MAX_ENCODED(len)) || ((in == NULL) && (len > 0U))) {
        return 0U;
    }
    size_t code_idx = 0U;
    size_t o = 1U;
    uint8_t code = 1U;
    for (size_t i = 0U; i < len; i++) {
        if (in[i] == 0U) {
            out[code_idx] = code;
            code_idx = o++;
            code = 1U;
        } else {
            out[o++] = in[i];
            code++;
            if (code == 0xFFU) {
                out[code_idx] = code;
                code_idx = o++;
                code = 1U;
            }
        }
    }
    out[code_idx] = code;
    return o;
}

bm_err_t bm_cobs_decode(const uint8_t *in, size_t len, uint8_t *out, size_t cap, size_t *out_len)
{
    if ((in == NULL) || (out == NULL) || (out_len == NULL) || (len == 0U)) {
        return BM_ERR_BADARG;
    }
    size_t i = 0U;
    size_t o = 0U;
    while (i < len) {
        const uint8_t code = in[i];
        if (code == 0U) {
            return BM_ERR_BADARG; /* zero inside a frame */
        }
        if ((i + code) > len) {
            return BM_ERR_BADARG; /* truncated block */
        }
        i++;
        for (uint8_t k = 1U; k < code; k++) {
            if (in[i] == 0U) {
                return BM_ERR_BADARG;
            }
            if (o >= cap) {
                return BM_ERR_NOSPACE;
            }
            out[o++] = in[i++];
        }
        /* A code below 0xFF implies a zero, except at the very end. */
        if ((code != 0xFFU) && (i < len)) {
            if (o >= cap) {
                return BM_ERR_NOSPACE;
            }
            out[o++] = 0U;
        }
    }
    *out_len = o;
    return BM_OK;
}
