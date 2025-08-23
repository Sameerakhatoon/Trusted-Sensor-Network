/* SPDX-License-Identifier: Apache-2.0 */
/* UT-RING-01: SPSC ring: wrap, full, empty, and a producer and consumer on
 * two threads moving 10 million bytes with no loss or duplication. */
#include <pthread.h>
#include <stdatomic.h>

#include "unity.h"

#include "bm_ring.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_UT_RING_01_basic(void)
{
    uint8_t mem[8];
    bm_ring_t r;
    TEST_ASSERT_FALSE(bm_ring_init(&r, mem, 6));
    TEST_ASSERT_TRUE(bm_ring_init(&r, mem, 8));
    TEST_ASSERT_EQUAL_UINT32(0, bm_ring_count(&r));
    TEST_ASSERT_EQUAL_UINT32(8, bm_ring_space(&r));
    const uint8_t in[10] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    TEST_ASSERT_EQUAL_UINT32(8, bm_ring_put(&r, in, 10)); /* full: 8 of 10 */
    TEST_ASSERT_EQUAL_UINT32(0, bm_ring_put(&r, in, 1));
    uint8_t out[10];
    TEST_ASSERT_EQUAL_UINT32(5, bm_ring_get(&r, out, 5));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(in, out, 5);
    TEST_ASSERT_EQUAL_UINT32(4, bm_ring_put(&r, &in[5], 4)); /* wraps */
    const uint8_t *p = NULL;
    TEST_ASSERT_EQUAL_UINT32(3, bm_ring_peek_contig(&r, &p)); /* 5, 6, 7 up to the end */
    TEST_ASSERT_EQUAL_UINT8(5, p[0]);
    bm_ring_consume(&r, 3);
    TEST_ASSERT_EQUAL_UINT32(4, bm_ring_get(&r, out, 10));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(&in[5], out, 4);
    TEST_ASSERT_EQUAL_UINT32(0, bm_ring_count(&r));
    /* Free-running indices across 2^32. */
    r.head = r.tail = 0xFFFFFFFCUL;
    TEST_ASSERT_EQUAL_UINT32(8, bm_ring_put(&r, in, 8));
    TEST_ASSERT_EQUAL_UINT32(8, bm_ring_get(&r, out, 8));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(in, out, 8);
    bm_ring_put(&r, in, 3);
    bm_ring_flush(&r);
    TEST_ASSERT_EQUAL_UINT32(0, bm_ring_count(&r));
}

#define TOTAL 10000000UL
static uint8_t s_mem[256];
static bm_ring_t s_ring;
static atomic_ulong s_bad;

static void *producer(void *arg)
{
    (void)arg;
    unsigned long sent = 0;
    uint8_t chunk[37];
    while (sent < TOTAL) {
        unsigned long n = sizeof chunk;
        if (n > TOTAL - sent) {
            n = TOTAL - sent;
        }
        for (unsigned long i = 0; i < n; i++) {
            chunk[i] = (uint8_t)((sent + i) * 31UL);
        }
        unsigned long done = 0;
        while (done < n) {
            done += bm_ring_put(&s_ring, &chunk[done], (uint32_t)(n - done));
        }
        sent += n;
    }
    return NULL;
}

static void *consumer(void *arg)
{
    (void)arg;
    unsigned long got = 0;
    uint8_t buf[53];
    while (got < TOTAL) {
        const uint32_t n = bm_ring_get(&s_ring, buf, sizeof buf);
        for (uint32_t i = 0; i < n; i++) {
            if (buf[i] != (uint8_t)((got + i) * 31UL)) {
                atomic_fetch_add(&s_bad, 1UL);
            }
        }
        got += n;
    }
    return NULL;
}

static void test_UT_RING_01_threads(void)
{
    TEST_ASSERT_TRUE(bm_ring_init(&s_ring, s_mem, sizeof s_mem));
    pthread_t p, c;
    TEST_ASSERT_EQUAL(0, pthread_create(&c, NULL, consumer, NULL));
    TEST_ASSERT_EQUAL(0, pthread_create(&p, NULL, producer, NULL));
    pthread_join(p, NULL);
    pthread_join(c, NULL);
    TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)atomic_load(&s_bad));
    TEST_ASSERT_EQUAL_UINT32(0, bm_ring_count(&s_ring));
    TEST_ASSERT_EQUAL_UINT32((uint32_t)TOTAL, s_ring.head);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_RING_01_basic);
    RUN_TEST(test_UT_RING_01_threads);
    return UNITY_END();
}
