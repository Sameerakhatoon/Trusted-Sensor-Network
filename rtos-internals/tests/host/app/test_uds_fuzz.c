/*
 * test_uds_fuzz.c - T-FI-10 (host part): one million random and malformed
 * requests through the UDS server and the update agent, in every session,
 * physical and functional. Each answer must be nothing, a positive response
 * (SID + 0x40) or 7F SID NRC; ASan and UBSan catch any memory error. Half of
 * the requests are mutations of valid ones so the deep paths are reached.
 * @verifies FW-UDS-07
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fakes.h"
#include "uds.h"
#include "unity.h"

#ifndef FUZZ_CASES
#define FUZZ_CASES 1000000u
#endif

static uds_server_t S;
static uint8_t rsp[4096];
static uint32_t rng = 0x12345678u;

static uint32_t rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

void setUp(void) {}
void tearDown(void) {}

static const uint8_t seeds[][11] = {
    {0x10, 0x02}, {0x10, 0x03}, {0x10, 0x01}, {0x3E, 0x00}, {0x22, 0xF1, 0x89},
    {0x31, 0x01, 0xFF, 0x00}, {0x31, 0x01, 0xFF, 0x01}, {0x34, 0x00, 0x44, 0x08, 0x08, 0, 0, 0, 0, 0x10, 0},
    {0x36, 0x01, 0xAA, 0xBB}, {0x37}, {0x11, 0x01}, {0x27, 0x01}, {0x31, 0x01, 0xF0, 0xF0, 1, 2, 0, 0, 0, 5}};
static const uint8_t seed_len[] = {2, 2, 2, 2, 3, 4, 4, 11, 4, 1, 2, 2, 10};

static void test_fuzz_only_nrcs(void)
{
    fakes_reset();
    uds_init(&S, fake_read_did, NULL, &UB.ops);
    uint32_t now = 0, positives = 0, negatives = 0, silent = 0;
    uint8_t q[64];
    for (uint32_t i = 0; i < FUZZ_CASES; i++) {
        uint16_t n;
        if ((rnd() & 1u) != 0u) {
            uint32_t s = rnd() % (sizeof seed_len);
            n = seed_len[s];
            memcpy(q, seeds[s], n);
            uint32_t flips = rnd() % 3u;
            for (uint32_t f = 0; f < flips; f++) {
                q[rnd() % n] ^= (uint8_t)(1u << (rnd() % 8u));
            }
            if ((rnd() % 8u) == 0u) {
                n = (uint16_t)(rnd() % 64u); /* wrong length, extra bytes */
                for (uint16_t k = seed_len[s]; k < n; k++) {
                    q[k] = (uint8_t)rnd();
                }
            }
        } else {
            n = (uint16_t)(rnd() % 64u);
            for (uint16_t k = 0; k < n; k++) {
                q[k] = (uint8_t)rnd();
            }
        }
        bool functional = (rnd() % 10u) == 0u;
        int len = uds_handle(&S, q, n, functional, rsp, sizeof rsp, now);
        if (len == 3 && rsp[0] == 0x7Fu && rsp[2] == 0x78u) {
            bool done = false;
            for (int k = 0; k < 8 && !done; k++) {
                len = uds_continue(&S, rsp, sizeof rsp, &done, now);
            }
            TEST_ASSERT_TRUE(done);
        }
        TEST_ASSERT_TRUE(len >= 0 && len <= (int)sizeof rsp);
        if (len == 0) {
            silent++;
        } else if (rsp[0] == 0x7Fu) {
            TEST_ASSERT_EQUAL_INT(3, len);
            TEST_ASSERT_EQUAL_HEX8(q[0], rsp[1]);
            negatives++;
        } else {
            TEST_ASSERT_EQUAL_HEX8((uint8_t)(q[0] + 0x40u), rsp[0]);
            positives++;
        }
        (void)uds_take_reset(&S);
        now += 1u + rnd() % 300u;
        uds_tick(&S, now);
        if ((i % 20000u) == 0u) {
            fakes_reset(); /* a fresh device now and then, like a reset */
            uds_init(&S, fake_read_did, NULL, &UB.ops);
        }
    }
    printf("fuzz: %u cases, %u positive, %u negative, %u silent\n", FUZZ_CASES, positives,
           negatives, silent);
    TEST_ASSERT_TRUE(positives > 1000u && negatives > 1000u);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_fuzz_only_nrcs);
    return UNITY_END();
}
