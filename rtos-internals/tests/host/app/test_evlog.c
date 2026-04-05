/*
 * test_evlog.c - T-HOST-18: reservation under simulated preemption, wrap
 * and dropped counting, header CRC and .noinit recovery, the DID 0xFD22
 * tail, COBS and CRC-16. It also writes evlog_stream.bin, which the
 * logdec_roundtrip test decodes with tools/logdec/logdec.py.
 * @verifies FW-LOG-01 FW-LOG-02 FW-LOG-03 FW-LOG-04 FW-LOG-07
 */
#include <stdio.h>
#include <string.h>

#include "evlog.h"
#include "events.h"
#include "unity.h"

static evlog_ring_t ring;
static uint32_t clk;
static uint32_t now(void) { return clk; }

static uint32_t crc32_sw(const void *p, size_t n)
{
    const uint8_t *b = p;
    uint32_t c = 0xFFFFFFFFu;
    while (n-- > 0u) {
        c ^= *b++;
        for (int i = 0; i < 8; i++) {
            c = (c & 1u) != 0u ? (c >> 1) ^ 0xEDB88320u : c >> 1;
        }
    }
    return ~c;
}

void setUp(void)
{
    memset(&ring, 0x5A, sizeof ring); /* garbage, as after power-on */
    clk = 1000;
    TEST_ASSERT_FALSE(evlog_attach(&ring, crc32_sw, now));
}
void tearDown(void) {}

static void test_record_layout_is_16_bytes(void)
{
    TEST_ASSERT_EQUAL_UINT(16, sizeof(evlog_rec_t));
    evlog_rec_t r = {0x01020304u, 0x0506, 7, 8, 0x090A0B0Cu, 0x0D0E0F10u};
    uint8_t o[16];
    evlog_pack(&r, o);
    const uint8_t want[16] = {4, 3, 2, 1, 6, 5, 7, 8, 0x0C, 0x0B, 0x0A, 9, 0x10, 0x0F, 0x0E, 0x0D};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, o, 16);
}

static void test_put_get_in_order(void)
{
    for (uint32_t i = 0; i < 10; i++) {
        clk++;
        evlog_put(&ring, EV_OVERRUN, EVL_WARN, 3, i, i * 2u);
    }
    evlog_rec_t r;
    uint32_t dropped = 0;
    for (uint32_t i = 0; i < 10; i++) {
        TEST_ASSERT_TRUE(evlog_get(&ring, &r, &dropped));
        TEST_ASSERT_EQUAL_UINT32(i, r.arg0);
        TEST_ASSERT_EQUAL_UINT32(1001u + i, r.ts_ms);
    }
    TEST_ASSERT_FALSE(evlog_get(&ring, &r, &dropped));
    TEST_ASSERT_EQUAL_UINT32(0, dropped);
}

/* A writer reserves a slot, is preempted, and a higher-priority writer
 * reserves and completes the next one: the reader must stop at the
 * unfinished slot and must not return a half-written record. */
static void test_reservation_under_preemption(void)
{
    uint32_t s = __atomic_fetch_add(&ring.wr, 1u, __ATOMIC_RELAXED); /* low writer reserved */
    ring.seq[s % EVLOG_RECORDS] = 0u;
    evlog_put(&ring, EV_DEADLINE_MISS, EVL_ERROR, 5, 77, 0); /* preempting writer */
    evlog_rec_t r;
    TEST_ASSERT_FALSE(evlog_get(&ring, &r, NULL)); /* slot s not complete */
    ring.rec[s] = (evlog_rec_t){clk, EV_OVERRUN, EVL_WARN, 2, 11, 0};
    ring.seq[s % EVLOG_RECORDS] = s + 1u; /* the low writer finishes */
    TEST_ASSERT_TRUE(evlog_get(&ring, &r, NULL));
    TEST_ASSERT_EQUAL_UINT32(11, r.arg0);
    TEST_ASSERT_TRUE(evlog_get(&ring, &r, NULL));
    TEST_ASSERT_EQUAL_UINT32(77, r.arg0);
}

static void test_wrap_counts_dropped(void)
{
    for (uint32_t i = 0; i < EVLOG_RECORDS + 40u; i++) {
        evlog_put(&ring, EV_STOP_ENTER, EVL_DEBUG, 0, i, 0);
    }
    evlog_rec_t r;
    uint32_t dropped = 0;
    TEST_ASSERT_TRUE(evlog_get(&ring, &r, &dropped));
    TEST_ASSERT_EQUAL_UINT32(40, dropped); /* FW-LOG-07 */
    TEST_ASSERT_EQUAL_UINT32(40, r.arg0);  /* the oldest that survived */
}

static void test_recovery_after_warm_reset(void)
{
    evlog_put(&ring, EV_WDG_STARVED, EVL_FATAL, 6, 6, 1234);
    evlog_put(&ring, EV_FAULT_RECORD, EVL_FATAL, 6, 7, 0x08021234u);
    evlog_seal(&ring);
    /* reset: the RAM keeps its contents, attach must keep the records */
    TEST_ASSERT_TRUE(evlog_attach(&ring, crc32_sw, now));
    evlog_rec_t r;
    TEST_ASSERT_TRUE(evlog_get(&ring, &r, NULL));
    TEST_ASSERT_EQUAL_HEX16(EV_WDG_STARVED, r.id);
    /* a corrupted header starts a new ring */
    ring.hdr_crc ^= 1u;
    TEST_ASSERT_FALSE(evlog_attach(&ring, crc32_sw, now));
    TEST_ASSERT_FALSE(evlog_get(&ring, &r, NULL));
}

static void test_did_tail(void)
{
    for (uint32_t i = 0; i < 5; i++) {
        evlog_put(&ring, EV_SESSION, EVL_INFO, 5, 1, 2 + i);
    }
    uint8_t out[2048];
    uint16_t n = evlog_tail(&ring, out, sizeof out);
    TEST_ASSERT_EQUAL_UINT16(4u + 5u * 16u, n);
    TEST_ASSERT_EQUAL_UINT8(1, out[0]);
    TEST_ASSERT_EQUAL_UINT8(5, out[1]);
    TEST_ASSERT_EQUAL_HEX8(0x10, out[4 + 4]); /* first record's event ID, low byte */
    n = evlog_tail(&ring, out, 4u + 2u * 16u);
    TEST_ASSERT_EQUAL_UINT8(2, out[1]); /* only the newest that fit */
}

static void test_crc16_and_cobs(void)
{
    TEST_ASSERT_EQUAL_HEX16(0x29B1, evlog_crc16((const uint8_t *)"123456789", 9)); /* catalogue */
    const uint8_t in[4] = {0x11, 0x00, 0x22, 0x00};
    uint8_t out[16];
    size_t n = evlog_frame(in, 4, out);
    TEST_ASSERT_EQUAL_UINT8(0x00, out[n - 1]);
    for (size_t i = 0; i + 1u < n; i++) {
        TEST_ASSERT_NOT_EQUAL(0, out[i]); /* no zero inside a frame */
    }
}

/* Write a stream the Python decoder must read back exactly. */
static void test_write_stream_for_logdec(void)
{
    FILE *f = fopen("evlog_stream.bin", "wb");
    TEST_ASSERT_NOT_NULL(f);
    const evlog_rec_t recs[3] = {
        {1500, EV_BOOT, EVL_INFO, 0, 2, 0x01020300u},
        {2750, EV_DEADLINE_MISS, EVL_ERROR, 3, 3, 12},
        {4000, EV_CAN_BUSOFF, EVL_ERROR, 4, 255, 0},
    };
    for (int i = 0; i < 3; i++) {
        uint8_t p[16], fr[32];
        evlog_pack(&recs[i], p);
        size_t n = evlog_frame(p, 16, fr);
        TEST_ASSERT_EQUAL_size_t(n, fwrite(fr, 1, n, f));
        if (i == 1) {
            const uint8_t junk[5] = {0x03, 0x41, 0x42, 0x43, 0x00}; /* bad CRC */
            fwrite(junk, 1, sizeof junk, f);
        }
    }
    fclose(f);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_record_layout_is_16_bytes);
    RUN_TEST(test_put_get_in_order);
    RUN_TEST(test_reservation_under_preemption);
    RUN_TEST(test_wrap_counts_dropped);
    RUN_TEST(test_recovery_after_warm_reset);
    RUN_TEST(test_did_tail);
    RUN_TEST(test_crc16_and_cobs);
    RUN_TEST(test_write_stream_for_logdec);
    return UNITY_END();
}
