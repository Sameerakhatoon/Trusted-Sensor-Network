/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Fault-injection hardening helpers (spec s6.8.5, SB-CRY-07).
 *
 * The idea follows MCUboot's fault_injection_hardening.h: a single
 * skipped instruction or a zeroed register must not turn a failure into
 * a success. So:
 *   - results are fih_int values with large Hamming distance between
 *     success and failure, never 0 or 1;
 *   - every mandatory check adds a distinct constant to a control-flow
 *     counter, and the jump requires the exact expected sum;
 *   - critical comparisons happen twice through different code, with a
 *     random delay before each so a glitch cannot hit both at a fixed
 *     offset.
 * This raises the cost of the cheapest single-skip attack. It is not a
 * claim of glitch resistance (NG-3).
 *
 * The header lives in lib/ rather than boot/ because lib/image uses it
 * and lib/ may not include boot/ (architecture rule, spec s5.3).
 */
#ifndef TSN_FIH_H
#define TSN_FIH_H

#include <stdint.h>

typedef volatile uint32_t fih_int;

#define FIH_SUCCESS 0x3CA5965Au
#define FIH_FAILURE 0xC35A69A5u

/* Control-flow counter steps, one per mandatory check of image_verify().
 * Distinct odd constants so that skipping one check or running one twice
 * both change the sum. */
#define FIH_CF_HEADER   0x00010003u
#define FIH_CF_TLV      0x00020005u
#define FIH_CF_HWID     0x00040009u
#define FIH_CF_COUNTER  0x00080011u
#define FIH_CF_VECTOR   0x00100021u
#define FIH_CF_HASH     0x00200041u
#define FIH_CF_CERT     0x00400081u
#define FIH_CF_CERTSIG  0x00800101u
#define FIH_CF_IMGSIG   0x01000201u
#define FIH_CF_TAIL     0x02000401u

#define FIH_CF_BOOT_EXPECTED                                                                  \
    (FIH_CF_HEADER + FIH_CF_TLV + FIH_CF_HWID + FIH_CF_COUNTER + FIH_CF_VECTOR + FIH_CF_HASH + \
     FIH_CF_CERT + FIH_CF_CERTSIG + FIH_CF_IMGSIG)
#define FIH_CF_INSTALL_EXPECTED (FIH_CF_BOOT_EXPECTED + FIH_CF_TAIL)

/* Platform hook: a random 8-bit value. The target uses the RNG peripheral;
 * host builds supply a deterministic generator. */
uint8_t fih_rand8(void);

/* Busy-wait 0 to 255 iterations chosen at random. */
void fih_delay(void);

/* Two comparisons through different code paths. Returns FIH_SUCCESS only
 * if a == FIH_SUCCESS both times. */
uint32_t fih_eq_success(fih_int a);

/* Test hook for UT-42: when set to N, the Nth following fih_eq_success()
 * behaves as if its first comparison was skipped by a glitch. Compiled
 * only in host test builds (TSN_FIH_TEST_HOOKS). */
#if defined(TSN_FIH_TEST_HOOKS)
extern volatile uint32_t fih_test_skip_first;
#endif

#endif /* TSN_FIH_H */
