/*
 * test_uds_upd.c - T-HOST-12 (UDS dispatcher: sessions, S3, NRCs, multi-DID
 * 0x22, suppress-positive-response, functional addressing) and T-HOST-13
 * (the update agent through UDS with a fake flash: address and size checks,
 * block counter wrap and repeat, exit length check, 0xFF01 outcomes, aborts).
 * @verifies FW-UDS-01 FW-UDS-02 FW-UDS-03 FW-UDS-04 FW-UDS-05 FW-UDS-06 FW-UDS-07
 * @verifies FW-UDS-08 FW-UPD-01 FW-UPD-02 FW-UPD-03 FW-UPD-04 FW-UPD-05 FW-UPD-06
 * @verifies FW-UPD-07 FW-UPD-08 FW-UPD-09
 */
#include <stdarg.h>
#include <string.h>

#include "fakes.h"
#include "uds.h"
#include "unity.h"

static uds_server_t S;
static uint8_t rsp[4096];
static int rlen;
static uint32_t now;

void setUp(void)
{
    fakes_reset();
    uds_init(&S, fake_read_did, NULL, &UB.ops);
    now = 1000;
}
void tearDown(void) {}

static int req(bool functional, int n, ...)
{
    uint8_t q[16];
    va_list ap;
    va_start(ap, n);
    for (int i = 0; i < n; i++) {
        q[i] = (uint8_t)va_arg(ap, int);
    }
    va_end(ap);
    rlen = uds_handle(&S, q, (uint16_t)n, functional, rsp, sizeof rsp, now);
    return rlen;
}

#define EXPECT(...)                                                                                \
    do {                                                                                           \
        const uint8_t want_[] = {__VA_ARGS__};                                                     \
        TEST_ASSERT_EQUAL_INT((int)sizeof want_, rlen);                                            \
        TEST_ASSERT_EQUAL_HEX8_ARRAY(want_, rsp, sizeof want_);                                    \
    } while (0)

/* RID 0xFF01: response pending first (the check runs past P2), then the
 * result on the continue step. */
static void check_routine(void)
{
    req(false, 4, 0x31, 0x01, 0xFF, 0x01);
    EXPECT(0x7F, 0x31, 0x78);
    TEST_ASSERT_EQUAL_INT(0, fv.checks); /* nothing verified before the 0x78 is out */
    bool done = false;
    rlen = uds_continue(&S, rsp, sizeof rsp, &done, now);
    TEST_ASSERT_TRUE(done);
}

/* ---- T-HOST-12 ------------------------------------------------------------- */

static void test_sessions_and_timing_parameters(void)
{
    req(false, 2, 0x10, 0x03);
    EXPECT(0x50, 0x03, 0x00, 0x32, 0x01, 0xF4); /* P2 50 ms, P2* 5000 ms in 10 ms units */
    req(false, 3, 0x22, 0xF1, 0x86);
    EXPECT(0x62, 0xF1, 0x86, 0x03);
    req(false, 2, 0x10, 0x01);
    EXPECT(0x50, 0x01, 0x00, 0x32, 0x01, 0xF4);
}

static void test_nrc_selection(void)
{
    req(false, 2, 0x10, 0x05);
    EXPECT(0x7F, 0x10, 0x12);
    req(false, 3, 0x10, 0x01, 0x00);
    EXPECT(0x7F, 0x10, 0x13);
    req(false, 1, 0x85);
    EXPECT(0x7F, 0x85, 0x11);
    req(false, 1, 0x10);
    EXPECT(0x7F, 0x10, 0x13);
    req(false, 4, 0x31, 0x01, 0xFF, 0x00); /* download services outside programming */
    EXPECT(0x7F, 0x31, 0x7F);
    req(false, 1, 0x37);
    EXPECT(0x7F, 0x37, 0x7F);
    req(false, 2, 0x11, 0x02);
    EXPECT(0x7F, 0x11, 0x12);
}

static void test_s3_timeout_and_tester_present(void)
{
    req(false, 2, 0x10, 0x03);
    now += 4000;
    req(false, 2, 0x3E, 0x80); /* suppressed positive response, still resets S3 */
    TEST_ASSERT_EQUAL_INT(0, rlen);
    now += 4999;
    uds_tick(&S, now);
    TEST_ASSERT_EQUAL_UINT8(0x03, S.session);
    now += 1;
    uds_tick(&S, now);
    TEST_ASSERT_EQUAL_UINT8(0x01, S.session);
    req(false, 2, 0x3E, 0x00);
    EXPECT(0x7E, 0x00);
}

static void test_multi_did_and_errors(void)
{
    req(false, 5, 0x22, 0xF1, 0x89, 0xF1, 0x86);
    EXPECT(0x62, 0xF1, 0x89, 1, 1, 0, 7, 0xde, 0xad, 0xbe, 0xef, 0xF1, 0x86, 0x01);
    req(false, 3, 0x22, 0x12, 0x34);
    EXPECT(0x7F, 0x22, 0x31);
    req(false, 4, 0x22, 0xF1, 0x89, 0xF1);
    EXPECT(0x7F, 0x22, 0x13);
    req(false, 3, 0x22, 0xFD, 0x22); /* long: goes out over ISO-TP */
    TEST_ASSERT_EQUAL_INT(303, rlen);
}

static void test_functional_addressing(void)
{
    req(true, 2, 0x3E, 0x00);
    EXPECT(0x7E, 0x00);
    req(true, 2, 0x10, 0x01);
    TEST_ASSERT_EQUAL_INT(6, rlen);
    req(true, 3, 0x22, 0xF1, 0x89); /* only 0x3E and 0x10 0x01 functionally */
    TEST_ASSERT_EQUAL_INT(0, rlen);
    req(true, 2, 0x10, 0x03);
    TEST_ASSERT_EQUAL_INT(0, rlen);
    req(true, 2, 0x3E, 0x05); /* NRC 0x12 suppressed for functional requests */
    TEST_ASSERT_EQUAL_INT(0, rlen);
}

static void test_ecu_reset_after_response(void)
{
    req(false, 2, 0x11, 0x01);
    EXPECT(0x51, 0x01);
    TEST_ASSERT_EQUAL_UINT8(0x01, uds_take_reset(&S));
    TEST_ASSERT_EQUAL_UINT8(0x00, uds_take_reset(&S));
    req(false, 2, 0x11, 0x60);
    EXPECT(0x51, 0x60);
    TEST_ASSERT_EQUAL_UINT8(0x60, uds_take_reset(&S));
}

static void test_programming_refused_during_trial(void)
{
    fb.info.trial_unconfirmed = true;
    req(false, 2, 0x10, 0x02);
    EXPECT(0x7F, 0x10, 0x22);
    TEST_ASSERT_EQUAL_UINT8(0x01, S.session);
    fb.info.trial_unconfirmed = false;
    fb.info.lib_version_ok = false; /* bootloader record format differs: refuse */
    req(false, 2, 0x10, 0x02);
    EXPECT(0x7F, 0x10, 0x22);
}

/* ---- T-HOST-13: the update through UDS ------------------------------------- */

static uint8_t image[UPD_SLOT_SIZE];

static void enter_and_erase(void)
{
    req(false, 2, 0x10, 0x02);
    EXPECT(0x50, 0x02, 0x00, 0x32, 0x01, 0xF4);
    TEST_ASSERT_EQUAL(UPD_PROG_SESSION, U.state);
    TEST_ASSERT_EQUAL_UINT8(1, U.slot); /* active A, so B is the target */
    req(false, 4, 0x31, 0x01, 0xFF, 0x00);
    EXPECT(0x7F, 0x31, 0x78);
    TEST_ASSERT_EQUAL(UPD_ERASING, U.state);
    TEST_ASSERT_EQUAL_INT(1, fb.empties); /* slot marked empty before the erase */
    bool done = false;
    int sectors = 0;
    while (!done) {
        rlen = uds_continue(&S, rsp, sizeof rsp, &done, now);
        sectors++;
        if (!done) {
            EXPECT(0x7F, 0x31, 0x78); /* one response pending before each sector */
        }
    }
    EXPECT(0x71, 0x01, 0xFF, 0x00);
    TEST_ASSERT_EQUAL_INT(3, sectors);
    TEST_ASSERT_EQUAL_INT(3, ff.erases);
    TEST_ASSERT_EQUAL_UINT32(1000, U.erase_ms[2]);
    TEST_ASSERT_EQUAL(UPD_ERASED, U.state);
}

static int request_download(uint32_t addr, uint32_t size)
{
    uint8_t q[11] = {0x34, 0x00, 0x44, (uint8_t)(addr >> 24), (uint8_t)(addr >> 16),
                     (uint8_t)(addr >> 8), (uint8_t)addr, (uint8_t)(size >> 24),
                     (uint8_t)(size >> 16), (uint8_t)(size >> 8), (uint8_t)size};
    rlen = uds_handle(&S, q, 11, false, rsp, sizeof rsp, now);
    return rlen;
}

static int transfer(uint8_t bsc, const uint8_t *p, uint16_t n)
{
    static uint8_t q[2 + UPD_BLOCK_DATA];
    q[0] = 0x36;
    q[1] = bsc;
    memcpy(&q[2], p, n);
    rlen = uds_handle(&S, q, (uint16_t)(n + 2u), false, rsp, sizeof rsp, now);
    return rlen;
}

static void test_full_update_and_counter_wrap(void)
{
    const uint32_t blk = 1024, nblk = 300; /* 300 blocks: the counter wraps */
    for (uint32_t i = 0; i < blk * nblk; i++) {
        image[i] = (uint8_t)(i * 7u + (i >> 9));
    }
    enter_and_erase();
    request_download(UPD_SLOT_B_BASE, blk * nblk);
    EXPECT(0x74, 0x20, 0x08, 0x02);
    uint8_t bsc = 1;
    for (uint32_t b = 0; b < nblk; b++) {
        transfer(bsc, &image[b * blk], (uint16_t)blk);
        TEST_ASSERT_EQUAL_INT(2, rlen);
        TEST_ASSERT_EQUAL_HEX8(0x76, rsp[0]);
        if (b == 10u) {
            int before = ff.programs;
            transfer(bsc, &image[b * blk], (uint16_t)blk); /* repeat: ack, no program */
            EXPECT(0x76, bsc);
            TEST_ASSERT_EQUAL_INT(before, ff.programs);
        }
        bsc = (uint8_t)(bsc + 1u); /* 0xFF -> 0x00 */
    }
    TEST_ASSERT_EQUAL_UINT32(1, U.repeats);
    req(false, 1, 0x37);
    EXPECT(0x77);
    TEST_ASSERT_EQUAL_MEMORY(image, &ff.mem[UPD_SLOT_B_BASE - FAKE_FLASH_BASE], blk * nblk);
    check_routine();
    EXPECT(0x71, 0x01, 0xFF, 0x01, 0x00);
    TEST_ASSERT_EQUAL(UPD_READY, U.state);
    TEST_ASSERT_EQUAL_INT(1, fb.pendings);
    TEST_ASSERT_EQUAL_UINT8(1, fb.last_pending);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(fv.info.digest, fb.pending_digest, 32); /* SB-META-04 */
    req(false, 2, 0x11, 0x01);
    EXPECT(0x51, 0x01);
}

static void test_download_rules(void)
{
    req(false, 2, 0x10, 0x02);
    request_download(UPD_SLOT_B_BASE, 1000);
    EXPECT(0x7F, 0x34, 0x22); /* not erased yet */
    setUp();
    enter_and_erase();
    request_download(UPD_SLOT_A_BASE, 1000); /* the running slot */
    EXPECT(0x7F, 0x34, 0x31);
    request_download(UPD_SLOT_B_BASE, UPD_SLOT_SIZE + 4u);
    EXPECT(0x7F, 0x34, 0x31);
    uint8_t bad_alfid[11] = {0x34, 0x00, 0x33, 0x08, 0x08, 0, 0, 0, 0, 0x10, 0};
    rlen = uds_handle(&S, bad_alfid, 11, false, rsp, sizeof rsp, now);
    EXPECT(0x7F, 0x34, 0x31);
    request_download(UPD_SLOT_B_BASE, 4096);
    EXPECT(0x74, 0x20, 0x08, 0x02);
    uint8_t blk[2048] = {0};
    transfer(2, blk, 2048);
    EXPECT(0x7F, 0x36, 0x73); /* must start at 1 */
    transfer(1, blk, 2048);
    EXPECT(0x76, 0x01);
    req(false, 1, 0x37);
    EXPECT(0x7F, 0x37, 0x24); /* 2048 of 4096 received */
    transfer(2, blk, 2048);
    transfer(3, blk, 16);
    EXPECT(0x7F, 0x36, 0x71); /* more than announced: transfer suspended */
}

static void finish_download(uint32_t size)
{
    enter_and_erase();
    request_download(UPD_SLOT_B_BASE, size);
    static uint8_t blk[2048];
    memset(blk, 0x5A, sizeof blk);
    for (uint32_t done = 0, bsc = 1; done < size; done += 2048, bsc++) {
        uint32_t n = size - done < 2048 ? size - done : 2048;
        transfer((uint8_t)bsc, blk, (uint16_t)n);
    }
    req(false, 1, 0x37);
    EXPECT(0x77);
}

static void test_check_failures_invalidate_slot(void)
{
    finish_download(5000);
    fv.result = UPD_CHECK_SIGNATURE;
    int empties = fb.empties;
    check_routine();
    EXPECT(0x71, 0x01, 0xFF, 0x01, 0x01);
    TEST_ASSERT_EQUAL_INT(0, fb.pendings);
    TEST_ASSERT_EQUAL_INT(empties + 1, fb.empties);
    TEST_ASSERT_EQUAL(UPD_IDLE, U.state);

    setUp();
    finish_download(5000);
    fv.info.security_counter = 2; /* below the device floor of 3 */
    check_routine();
    EXPECT(0x71, 0x01, 0xFF, 0x01, 0x02);
    TEST_ASSERT_EQUAL_INT(0, fb.pendings);
}

static void test_program_failure(void)
{
    enter_and_erase();
    request_download(UPD_SLOT_B_BASE, 4096);
    ff.fail_program_at = ff.programs + 1;
    uint8_t blk[2048] = {1};
    transfer(1, blk, 2048);
    EXPECT(0x7F, 0x36, 0x72);
    TEST_ASSERT_EQUAL(UPD_IDLE, U.state);
    TEST_ASSERT_EQUAL_INT(2, fb.empties);
}

static void test_s3_timeout_aborts_download(void)
{
    enter_and_erase();
    request_download(UPD_SLOT_B_BASE, 4096);
    now += UDS_S3_SERVER_MS;
    uds_tick(&S, now);
    TEST_ASSERT_EQUAL_UINT8(0x01, S.session);
    TEST_ASSERT_EQUAL(UPD_IDLE, U.state);
    TEST_ASSERT_EQUAL_INT(2, fb.empties); /* T-FI-09 path: slot invalid */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_sessions_and_timing_parameters);
    RUN_TEST(test_nrc_selection);
    RUN_TEST(test_s3_timeout_and_tester_present);
    RUN_TEST(test_multi_did_and_errors);
    RUN_TEST(test_functional_addressing);
    RUN_TEST(test_ecu_reset_after_response);
    RUN_TEST(test_programming_refused_during_trial);
    RUN_TEST(test_full_update_and_counter_wrap);
    RUN_TEST(test_download_rules);
    RUN_TEST(test_check_failures_invalidate_slot);
    RUN_TEST(test_program_failure);
    RUN_TEST(test_s3_timeout_aborts_download);
    return UNITY_END();
}
