/* SPDX-License-Identifier: Apache-2.0 */
/* UT-HEAP-01: _sbrk grows to __heap_limit, then returns ENOMEM. */
#include <errno.h>

#include "unity.h"

#include "bm_sbrk.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_UT_HEAP_01_limit(void)
{
    bm_heap_t h = {0x2001C100UL, 0x2001C100UL, 0x2001C500UL}; /* 1 KB heap */
    TEST_ASSERT_EQUAL_PTR((void *)0x2001C100UL, bm_heap_sbrk(&h, 512));
    TEST_ASSERT_EQUAL_PTR((void *)0x2001C300UL, bm_heap_sbrk(&h, 512));
    TEST_ASSERT_EQUAL_PTR((void *)0x2001C500UL, bm_heap_sbrk(&h, 0)); /* exactly at the limit */
    errno = 0;
    TEST_ASSERT_EQUAL_PTR((void *)-1, bm_heap_sbrk(&h, 1));
    TEST_ASSERT_EQUAL(ENOMEM, errno);
    TEST_ASSERT_EQUAL_UINT32(0x2001C500UL, (uint32_t)h.brk); /* unchanged */
    TEST_ASSERT_EQUAL_PTR((void *)0x2001C500UL, bm_heap_sbrk(&h, -1024));
    TEST_ASSERT_EQUAL_PTR((void *)-1, bm_heap_sbrk(&h, -1));      /* below the start */
    bm_heap_t empty = {0x2001C000UL, 0x2001C000UL, 0x2001C000UL}; /* the default 0-byte heap */
    TEST_ASSERT_EQUAL_PTR((void *)-1, bm_heap_sbrk(&empty, 8));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_HEAP_01_limit);
    return UNITY_END();
}
