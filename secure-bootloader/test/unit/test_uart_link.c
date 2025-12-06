/* SPDX-License-Identifier: Apache-2.0 */
/*
 * UT-01 (link half): the UART frame format of spec s6.11 end to end:
 * a delimiter on both sides, COBS, zlib CRC-32; the largest UDS PDU
 * (TransferData, 1,026 bytes); resynchronisation after plain text and
 * after a corrupted byte; oversize, bad-COBS and bad-CRC frames dropped
 * and counted (SB-UART-02, SB-UART-03).
 */
#include <string.h>

#include "crc32.h"
#include "uart_link.h"
#include "unity.h"

static uint8_t wire[4096];
static size_t wire_n;
static uint8_t got_type;
static uint8_t got[1100];
static size_t got_n;
static int frames;
static uart_link_t l;

static void tx(const uint8_t *d, size_t n, void *ctx)
{
    (void)ctx;
    (void)memcpy(&wire[wire_n], d, n);
    wire_n += n;
}

static void rx(uint8_t type, const uint8_t *data, size_t len, void *ctx)
{
    (void)ctx;
    got_type = type;
    (void)memcpy(got, data, len);
    got_n = len;
    frames++;
}

void setUp(void)
{
    wire_n = 0u;
    frames = 0;
    uart_link_init(&l, rx, tx, NULL);
}

void tearDown(void) {}

static void test_ut01_link_roundtrip_largest_pdu(void)
{
    static uint8_t pdu[1026];
    for (size_t i = 0u; i < sizeof(pdu); i++) {
        pdu[i] = (uint8_t)((i % 3u) ? 0xFFu : i); /* zeros and long 0xFF runs */
    }
    TEST_ASSERT_EQUAL_INT(0, uart_link_send(&l, LINK_TYPE_UDS, pdu, sizeof(pdu)));
    TEST_ASSERT_EQUAL_HEX8(0x00u, wire[0]);          /* leading delimiter */
    TEST_ASSERT_EQUAL_HEX8(0x00u, wire[wire_n - 1u]); /* trailing delimiter */
    TEST_ASSERT_NULL(memchr(&wire[1], 0, wire_n - 2u));
    uart_link_feed(&l, wire, wire_n);
    TEST_ASSERT_EQUAL_INT(1, frames);
    TEST_ASSERT_EQUAL_HEX8(LINK_TYPE_UDS, got_type);
    TEST_ASSERT_EQUAL_size_t(sizeof(pdu), got_n);
    TEST_ASSERT_EQUAL_MEMORY(pdu, got, sizeof(pdu));
    TEST_ASSERT_EQUAL_UINT32(0u, l.discards);
}

static void test_ut01_link_resync_after_text_and_noise(void)
{
    static const uint8_t pdu[] = {0x22, 0xFD, 0x00};
    /* An application printed text (no zero byte) before the bootloader's
     * first frame: the leading delimiter closes it off as one bad frame. */
    static const char text[] = "TESTAPP A running\r\nPROG\r\n";
    uart_link_feed(&l, (const uint8_t *)text, sizeof(text) - 1u);
    TEST_ASSERT_EQUAL_INT(0, uart_link_send(&l, LINK_TYPE_UDS, pdu, sizeof(pdu)));
    uart_link_feed(&l, wire, wire_n);
    TEST_ASSERT_EQUAL_INT(1, frames);
    TEST_ASSERT_EQUAL_UINT32(1u, l.discards);
    /* A corrupted byte: CRC failure, dropped, the next frame still decodes. */
    wire_n = 0u;
    TEST_ASSERT_EQUAL_INT(0, uart_link_send(&l, LINK_TYPE_LOG, pdu, sizeof(pdu)));
    wire[3] ^= 0x40u;
    uart_link_feed(&l, wire, wire_n);
    TEST_ASSERT_EQUAL_INT(1, frames);
    TEST_ASSERT_EQUAL_UINT32(2u, l.discards);
    wire_n = 0u;
    TEST_ASSERT_EQUAL_INT(0, uart_link_send(&l, LINK_TYPE_BANNER, pdu, sizeof(pdu)));
    uart_link_feed(&l, wire, wire_n);
    TEST_ASSERT_EQUAL_INT(2, frames);
    TEST_ASSERT_EQUAL_HEX8(LINK_TYPE_BANNER, got_type);
}

static void test_ut01_link_rejects_oversize_and_short(void)
{
    static uint8_t junk[1200];
    (void)memset(junk, 0x41, sizeof(junk));
    uart_link_feed(&l, junk, sizeof(junk)); /* longer than any frame */
    uint8_t z = 0u;
    uart_link_feed(&l, &z, 1u);
    TEST_ASSERT_EQUAL_UINT32(1u, l.discards);
    static const uint8_t tiny[] = {0x02, 0x01, 0x00}; /* decodes to 1 byte: no CRC */
    uart_link_feed(&l, tiny, sizeof(tiny));
    TEST_ASSERT_EQUAL_UINT32(2u, l.discards);
    static const uint8_t bad_cobs[] = {0x05, 0x01, 0x00};
    uart_link_feed(&l, bad_cobs, sizeof(bad_cobs));
    TEST_ASSERT_EQUAL_UINT32(3u, l.discards);
    /* back-to-back delimiters are empty frames, not errors */
    static const uint8_t zeros[] = {0, 0, 0};
    uart_link_feed(&l, zeros, sizeof(zeros));
    TEST_ASSERT_EQUAL_UINT32(3u, l.discards);
    TEST_ASSERT_EQUAL_INT(0, frames);
    /* the encoder refuses a PDU that would exceed the frame limit */
    TEST_ASSERT_EQUAL_INT(-1, uart_link_send(&l, LINK_TYPE_UDS, junk, 1040u));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ut01_link_roundtrip_largest_pdu);
    RUN_TEST(test_ut01_link_resync_after_text_and_noise);
    RUN_TEST(test_ut01_link_rejects_oversize_and_short);
    return UNITY_END();
}
