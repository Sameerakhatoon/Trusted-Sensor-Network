/* SPDX-License-Identifier: Apache-2.0 */
/* UT-RING-01, UT-RING-02: SPSC ring: wrap, full, empty, argument checks and
 * clamping, and a producer and consumer on two threads moving 10 million
 * bytes with no loss or duplication. */
#include <pthread.h>
#include <stdatomic.h>
#include <string.h>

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

/* UT-RING-02 (BM-UART-04): the ring behind the UART refuses a bad buffer,
 * clamps every transfer to what is there (put to the free space, get and
 * consume to the count), and the zero-copy view stops at the buffer end
 * or at the last byte, whichever comes first. */
static void test_UT_RING_02_limits(void)
{
    uint8_t mem[16];
    bm_ring_t r;
    TEST_ASSERT_FALSE(bm_ring_init(NULL, mem, 16));
    TEST_ASSERT_FALSE(bm_ring_init(&r, NULL, 16));
    TEST_ASSERT_FALSE(bm_ring_init(&r, mem, 0));
    TEST_ASSERT_FALSE(bm_ring_init(&r, mem, 1));
    TEST_ASSERT_TRUE(bm_ring_init(&r, mem, 2)); /* smallest legal ring */
    TEST_ASSERT_EQUAL_UINT32(2, bm_ring_size(&r));
    TEST_ASSERT_TRUE(bm_ring_init(&r, mem, 16));
    TEST_ASSERT_EQUAL_UINT32(16, bm_ring_size(&r));

    const uint8_t in[20] = {10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29};
    uint8_t out[20];
    memset(out, 0xEE, sizeof out);
    /* Empty ring: get and the zero-copy view return nothing. */
    TEST_ASSERT_EQUAL_UINT32(0, bm_ring_get(&r, out, sizeof out));
    TEST_ASSERT_EQUAL_HEX8(0xEE, out[0]);
    const uint8_t *p = NULL;
    TEST_ASSERT_EQUAL_UINT32(0, bm_ring_peek_contig(&r, &p));
    TEST_ASSERT_EQUAL_UINT32(0, bm_ring_put(&r, in, 0));

    /* Partial put, no wrap: the view stops at the last byte, not the end. */
    TEST_ASSERT_EQUAL_UINT32(5, bm_ring_put(&r, in, 5));
    TEST_ASSERT_EQUAL_UINT32(5, bm_ring_peek_contig(&r, &p));
    TEST_ASSERT_EQUAL_PTR(&mem[0], p);
    /* Consuming more than the count consumes the count. */
    bm_ring_consume(&r, 9);
    TEST_ASSERT_EQUAL_UINT32(0, bm_ring_count(&r));
    TEST_ASSERT_EQUAL_UINT32(16, bm_ring_space(&r));
    bm_ring_consume(&r, 1); /* on an empty ring: no effect */
    TEST_ASSERT_EQUAL_UINT32(0, bm_ring_count(&r));

    /* A put that wraps (11 to the end, 3 at the start) and a get asking
     * for more than the 14 bytes there. */
    TEST_ASSERT_EQUAL_UINT32(14, bm_ring_put(&r, in, 14));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(in, &mem[5], 11);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(&in[11], &mem[0], 3);
    TEST_ASSERT_EQUAL_UINT32(2, bm_ring_space(&r));
    TEST_ASSERT_EQUAL_UINT32(11, bm_ring_peek_contig(&r, &p)); /* up to the end */
    TEST_ASSERT_EQUAL_PTR(&mem[5], p);
    /* Put of 20 into 2 free bytes takes 2. */
    TEST_ASSERT_EQUAL_UINT32(2, bm_ring_put(&r, &in[14], 20 - 14));
    TEST_ASSERT_EQUAL_UINT32(0, bm_ring_space(&r));
    TEST_ASSERT_EQUAL_UINT32(16, bm_ring_get(&r, out, sizeof out));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(in, out, 16);
    TEST_ASSERT_EQUAL_HEX8(0xEE, out[16]); /* nothing copied past the count */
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
    RUN_TEST(test_UT_RING_02_limits);
    RUN_TEST(test_UT_RING_01_threads);
    return UNITY_END();
}
