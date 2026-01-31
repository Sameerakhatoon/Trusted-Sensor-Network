/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Default random source for fih_delay(): a small xorshift, so a consumer
 * of lib/image (repo 3's pre-check, the host tools) links without
 * providing one. The bootloader overrides it with the RNG peripheral
 * (hal/hal_rng.c). Weak linkage is a GCC and Clang extension, accepted as
 * a documented deviation in docs/misra-deviations.md.
 */
#include "fih.h"

__attribute__((weak)) uint8_t fih_rand8(void)
{
    static uint32_t s = 0x2545F491u;
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return (uint8_t)s;
}
