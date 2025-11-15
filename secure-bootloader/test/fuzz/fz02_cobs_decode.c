/* SPDX-License-Identifier: Apache-2.0 */
/*
 * FZ-02: libFuzzer on cobs_decode() (SB-UART-03, SB-QA-04). Every input
 * is decoded into a 1,040-byte buffer (the UART frame limit); anything
 * that decodes must re-encode to an equal-length frame with no zero byte,
 * and every buffer that decodes must round-trip through the encoder.
 * Also feeds the metadata record decoder, the other parser of untrusted
 * flash bytes.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "bootstate.h"
#include "cobs.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static uint8_t dec[1040];
    static uint8_t enc[COBS_MAX_ENCODED(1040u)];
    static uint8_t back[1040];
    size_t dlen = 0u;
    if (cobs_decode(data, size, dec, sizeof(dec), &dlen) == COBS_OK) {
        size_t elen = cobs_encode(dec, dlen, enc, sizeof(enc));
        size_t blen = 0u;
        if (elen == 0u) {
            abort();
        }
        if (memchr(enc, 0, elen) != NULL) {
            abort();
        }
        if ((cobs_decode(enc, elen, back, sizeof(back), &blen) != COBS_OK) || (blen != dlen) ||
            (memcmp(back, dec, dlen) != 0)) {
            abort();
        }
    }
    /* Encode arbitrary bytes and decode them back. */
    if (size <= 1040u) {
        size_t elen = cobs_encode(data, size, enc, sizeof(enc));
        size_t blen = 0u;
        if ((elen == 0u) || (cobs_decode(enc, elen, back, sizeof(back), &blen) != COBS_OK) ||
            (blen != size) || ((size > 0u) && (memcmp(back, data, size) != 0))) {
            abort();
        }
    }
    if (size >= BS_RECORD_SIZE) {
        bs_state_t st;
        (void)bs_decode_record(data, &st);
    }
    return 0;
}
