/* SPDX-License-Identifier: Apache-2.0 */
/*
 * FZ-01: libFuzzer on image_parse() (SB-IMG-03, SB-QA-04). The input is
 * placed at the start of a slot-sized buffer whose remainder is 0xFF, the
 * way an erased slot looks, and is also parsed as a golden image. ASan
 * catches any read outside the slot; the asserts check that parsed
 * offsets stay inside it.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"
#include "tsn_layout.h"

static uint8_t slot[TSN_SLOT_AB_SIZE];

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    image_parsed_t p;
    size_t n = (size > sizeof(slot)) ? sizeof(slot) : size;
    (void)memset(slot, 0xFF, sizeof(slot));
    (void)memcpy(slot, data, n);
    if (image_parse(slot, TSN_SLOT_AB_SIZE, TSN_SLOT_A_BASE, 0u, &p) == RSN_OK) {
        if ((p.end_off > TSN_SLOT_AB_SIZE) || (p.unprot_off >= p.end_off) ||
            (p.prot_off >= p.unprot_off)) {
            abort();
        }
    }
    /* A 128 KB view exercises the golden size limits on the same bytes. */
    slot[0x12] = IMG_TYPE_GOLDEN;
    slot[0x13] = TSN_SLOT_GOLDEN;
    (void)image_parse(slot, TSN_GOLDEN_SIZE, TSN_GOLDEN_BASE, TSN_SLOT_GOLDEN, &p);
    /* Also feed the key certificate decoder. */
    if (size >= KCRT_SIZE) {
        keycert_t kc;
        (void)keycert_parse(data, &kc);
    }
    return 0;
}
