/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Assert strategy (section 6.26).
 *
 * BM_ASSERT is enabled in every build. A failure captures the PC (from the
 * inline mov), the caller's LR and __LINE__, with no file-name strings, and
 * calls bm_assert_failed(), which writes a crash record with reason ASSERT and
 * resets (services/diag). Asserts are for programmer errors only; anything
 * that can happen in the field returns a bm_err_t (BM-AST-03).
 *
 * The expression must have no side effects: clang-tidy's
 * bugprone-assert-side-effect is configured for BM_ASSERT (BM-AST-05).
 */
#ifndef BM_ASSERT_H
#define BM_ASSERT_H

#include <stdint.h>

#include "bm_cpu.h"

_Noreturn void bm_assert_failed(uint32_t pc, uint32_t lr, uint32_t line);

#define BM_ASSERT(expr)                                                                                                \
    do {                                                                                                               \
        if (!(expr)) {                                                                                                 \
            bm_assert_failed(bm_get_pc(), (uint32_t)(uintptr_t)__builtin_return_address(0), __LINE__);                 \
        }                                                                                                              \
    } while (0)

#define BM_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)

#endif /* BM_ASSERT_H */
