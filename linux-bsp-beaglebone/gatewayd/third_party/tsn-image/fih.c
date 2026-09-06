/* SPDX-License-Identifier: Apache-2.0 */
#include "fih.h"

#if defined(TSN_FIH_TEST_HOOKS)
volatile uint32_t fih_test_skip_first;
#endif

void fih_delay(void)
{
    volatile uint32_t n = fih_rand8();
    while (n != 0u) {
        n--;
    }
}

uint32_t fih_eq_success(fih_int a)
{
    /* volatile results: each comparison's outcome must be stored where it
     * stands in the source, so the random delay really separates the two.
     * With plain locals GCC -Os loaded `a` before the second delay but did
     * both comparisons after it, two instructions apart (found by CI-07,
     * tools/ci/fih_check.py). */
    volatile uint32_t first = FIH_FAILURE;
    volatile uint32_t second = FIH_FAILURE;

    fih_delay();
#if defined(TSN_FIH_TEST_HOOKS)
    if ((fih_test_skip_first != 0u) && (--fih_test_skip_first == 0u)) {
        /* A glitch skipped the first compare of this (the Nth) call: its
         * result is whatever the register held, here "success". */
        first = FIH_SUCCESS;
    } else
#endif
    {
        if (a == FIH_SUCCESS) {
            first = FIH_SUCCESS;
        }
    }
    fih_delay();
    /* Second path: XOR against the complement of failure, so the compiler
     * cannot fold it into the first comparison. */
    if ((a ^ FIH_FAILURE) == (FIH_SUCCESS ^ FIH_FAILURE)) {
        second = FIH_SUCCESS;
    }
    return ((first == FIH_SUCCESS) && (second == FIH_SUCCESS)) ? FIH_SUCCESS : FIH_FAILURE;
}
