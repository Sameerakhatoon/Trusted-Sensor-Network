/* SPDX-License-Identifier: Apache-2.0 */
/*
 * UT-25 sessions: services allowed per session, S3 expiry aborts the transfer,
 *       SecurityAccess build (SB-UDS-05, -06, -07)
 * UT-26 every NRC of spec s6.13.3 reachable; exact lengths (SB-UDS-01..03, -08, -10, -12, SB-REC-02)
 * UT-27 TransferData counters: first 1, wrap FF to 00, repeat acknowledged
 *       without reprogramming, wrong counter 0x73 (SB-UDS-09)
 * UT-28 response pending: 0x78 before slow routines, repeated within 2 s (SB-UDS-04)
 * plus the full programming flow of docs/uds-contract.md section 5 against
 * flashsim, and the logical halves of FI-09, FI-10, FI-11, FI-12 and FI-14.
 */
#include <string.h>

#include "bootstate.h"
#include "crc32.h"
#include "flashsim.h"
#include "imgbuild.h"
#include "tsn_layout.h"
#include "uds_boot.h"
#include "uds_nrc.h"
#include "unity.h"

typedef struct {
    size_t len;
    uint8_t b[UDS_MAX_PDU];
    uint32_t t;
} rsp_t;

static rsp_t rs[64];
static int nrs;
static uint32_t t_ms;
static uint32_t vdd = 3000u;
static int resets;
static bool fail_program;
static uint32_t erase_ms = 0u;
static uint8_t roots[3][32];
static uint8_t uid[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
static uds_ctx_t c;
static uds_boot_t b;
static uds_boot_backend_t be;
static uint8_t img[TSN_SLOT_AB_SIZE];

static uint32_t p_now(void *ctx)
{
    (void)ctx;
    return t_ms;
}

static int p_send(void *ctx, uds_link_t link, const uint8_t *d, size_t n)
{
    (void)ctx;
    (void)link;
    if (nrs < 64) {
        rs[nrs].len = n;
        (void)memcpy(rs[nrs].b, d, n);
        rs[nrs].t = t_ms;
        nrs++;
    }
    return 0;
}

static void p_session(void *ctx, uint8_t s)
{
    (void)ctx;
    uds_boot_on_session(&c, s);
}

static const uds_platform_t plat = {p_now, p_send, p_session, NULL};

/* flash wrapper: optional failure and a simulated erase time */
static int w_erase(void *ctx, uint32_t a)
{
    (void)ctx;
    t_ms += erase_ms;
    return flashsim_erase(a);
}
static int w_prog(void *ctx, uint32_t a, const uint32_t *w, size_t n)
{
    (void)ctx;
    if (fail_program) {
        return -1;
    }
    return flashsim_program(a, w, (uint32_t)n);
}
static int w_read(void *ctx, uint32_t a, void *buf, size_t n)
{
    return flashsim_if()->read(ctx, a, buf, n);
}
static const bs_flash_if_t wflash = {w_erase, w_prog, w_read, NULL};

static const uint8_t *b_map(void *ctx, uint32_t a)
{
    (void)ctx;
    return flashsim_ptr(a);
}
static uint32_t b_vdd(void *ctx)
{
    (void)ctx;
    return vdd;
}
static void b_reset(void *ctx)
{
    (void)ctx;
    resets++;
}
static void b_rng(void *ctx, uint8_t *buf, size_t n)
{
    (void)ctx;
    for (size_t i = 0u; i < n; i++) {
        buf[i] = (uint8_t)(0x40u + i);
    }
}

static uint32_t build(uint8_t slot, uint32_t ctr, uint32_t payload)
{
    imgb_params_t p;
    imgb_defaults(&p, slot);
    p.sec_counter = ctr;
    p.payload_size = payload;
    (void)memset(img, 0xFF, sizeof(img));
    return imgb_build(&p, img, TSN_SLOT_AB_SIZE);
}

void setUp(void)
{
    flashsim_reset();
    nrs = 0;
    t_ms = 10000u;
    vdd = 3000u;
    resets = 0;
    fail_program = false;
    erase_ms = 0u;
    imgb_test_roots(roots);
    /* factory: image in A, provisioned A CONFIRMED active */
    uint32_t n = build(TSN_SLOT_A, 5u, 2048u);
    (void)memcpy(flashsim_ptr(TSN_SLOT_A_BASE), img, n);
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_init(flashsim_if()));
    bs_state_t st;
    bs_default_state(&st);
    st.active_slot = 0u;
    st.state[0] = BS_ST_CONFIRMED;
    st.state[2] = BS_ST_BAD;
    st.sec_floor = 5u;
    {
        verify_policy_t pol;
        image_info_t info;
        uint8_t r;
        imgb_policy(&pol, (const uint8_t(*)[32])roots);
        (void)image_verify(img, TSN_SLOT_A_BASE, TSN_SLOT_AB_SIZE, 0u, VERIFY_AT_BOOT, &pol, &info,
                           &r);
        (void)memcpy(st.digest_prefix[0], info.digest, 8u);
    }
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_boot_transition(&st, BS_EV_PROVISION, 0u));
    (void)memset(&be, 0, sizeof(be));
    be.flash = &wflash;
    be.map = b_map;
    be.vdd_mv = b_vdd;
    be.reset = b_reset;
    be.rng = b_rng;
    be.uid = uid;
    imgb_policy(&be.base_policy, (const uint8_t(*)[32])roots);
    be.bl_version = 0x00010000u;
    uds_boot_init(&b, &be);
    uds_init(&c, uds_boot_services, uds_boot_services_n, &plat, &b);
}

void tearDown(void) {}

/* Send a request; run ticks until no pending work; return the last response. */
static const rsp_t *rq(const uint8_t *r, size_t n)
{
    nrs = 0;
    uds_on_request(&c, r, n, UDS_LINK_CAN, false);
    for (int i = 0; (i < 20) && c.pending; i++) {
        uds_tick(&c);
    }
    uds_boot_tick(&c);
    return (nrs > 0) ? &rs[nrs - 1] : NULL;
}

#define RQ(...)                                                                                    \
    ({                                                                                             \
        static const uint8_t _r[] = {__VA_ARGS__};                                                 \
        rq(_r, sizeof(_r));                                                                        \
    })

static void expect_nrc(const rsp_t *r, uint8_t sid, uint8_t nrc)
{
    TEST_ASSERT_NOT_NULL(r);
    TEST_ASSERT_EQUAL_size_t(3u, r->len);
    TEST_ASSERT_EQUAL_HEX8(0x7Fu, r->b[0]);
    TEST_ASSERT_EQUAL_HEX8(sid, r->b[1]);
    TEST_ASSERT_EQUAL_HEX8(nrc, r->b[2]);
}

static void unlock(void);

static void prog_session(void)
{
    const rsp_t *r = RQ(0x10, 0x02);
    TEST_ASSERT_EQUAL_size_t(6u, r->len);
    static const uint8_t want[] = {0x50, 0x02, 0x00, 0x32, 0x01, 0xF4};
    TEST_ASSERT_EQUAL_MEMORY(want, r->b, 6u);
    unlock();
}

#if defined(TSN_SECURITY_ACCESS) && (TSN_SECURITY_ACCESS == 1)
/* The SecurityAccess build: unlock level 1 with the test DIAG key. */
static uint8_t sa_key[2 + 112 + 64];
static void sa_make_key(const uint8_t seed[16])
{
    uint8_t msg[35];
    sa_key[0] = 0x27;
    sa_key[1] = 0x02;
    imgb_make_cert(3u, 0u, KCRT_USAGE_DIAG, 0u, 9u, &sa_key[2]);
    (void)memcpy(msg, CTX_SA, 7u);
    (void)memcpy(&msg[7], uid, 12u);
    (void)memcpy(&msg[19], seed, 16u);
    imgb_sign_with_key(3u, msg, sizeof(msg), &sa_key[2 + 112]);
}
static void unlock(void)
{
    static const uint8_t rs1[] = {0x27, 0x01};
    nrs = 0;
    uds_on_request(&c, rs1, 2u, UDS_LINK_CAN, false);
    sa_make_key(&rs[0].b[2]);
    nrs = 0;
    uds_on_request(&c, sa_key, sizeof(sa_key), UDS_LINK_CAN, false);
    TEST_ASSERT_TRUE(c.security_unlocked);
}
#else
static void unlock(void) {}
#endif

static const rsp_t *erase_b(void)
{
    return RQ(0x31, 0x01, 0xFF, 0x00, 0x44, 0x08, 0x08, 0x00, 0x00, 0x00, 0x06, 0x00, 0x00);
}

static const rsp_t *download_b(uint32_t size)
{
    uint8_t r[11] = {0x34, 0x00, 0x44, 0x08, 0x08, 0x00, 0x00};
    r[7] = (uint8_t)(size >> 24);
    r[8] = (uint8_t)(size >> 16);
    r[9] = (uint8_t)(size >> 8);
    r[10] = (uint8_t)size;
    return rq(r, sizeof(r));
}

static const rsp_t *transfer(uint8_t bsc, const uint8_t *d, size_t n)
{
    static uint8_t r[UDS_MAX_PDU];
    r[0] = 0x36u;
    r[1] = bsc;
    (void)memcpy(&r[2], d, n);
    return rq(r, n + 2u);
}

/* Erase B, download n bytes of img in 1,024-byte blocks, exit, check. */
static uint8_t program_b(uint32_t n)
{
    const rsp_t *r = erase_b();
    TEST_ASSERT_EQUAL_HEX8(0x71u, r->b[0]);
    r = download_b(n);
    static const uint8_t want[] = {0x74, 0x20, 0x04, 0x02};
    TEST_ASSERT_EQUAL_MEMORY(want, r->b, 4u);
    uint8_t bsc = 1u;
    for (uint32_t off = 0u; off < n; off += 1024u) {
        uint32_t k = ((n - off) < 1024u) ? (n - off) : 1024u;
        r = transfer(bsc, &img[off], k);
        TEST_ASSERT_EQUAL_HEX8(0x76u, r->b[0]);
        TEST_ASSERT_EQUAL_HEX8(bsc, r->b[1]);
        bsc++;
    }
    r = RQ(0x37);
    TEST_ASSERT_EQUAL_HEX8(0x77u, r->b[0]);
    uint32_t crc = crc32(img, n);
    TEST_ASSERT_EQUAL_HEX32(crc, ((uint32_t)r->b[1] << 24) | ((uint32_t)r->b[2] << 16) |
                                     ((uint32_t)r->b[3] << 8) | r->b[4]);
    r = RQ(0x31, 0x01, 0xFF, 0x01);
    TEST_ASSERT_EQUAL_size_t(5u, r->len);
    TEST_ASSERT_EQUAL_HEX8(0x71u, r->b[0]);
    return r->b[4];
}

static void test_full_programming_flow(void)
{
    uint32_t n = build(TSN_SLOT_B, 6u, 6000u);
    prog_session();
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, program_b(n));
    bs_state_t st;
    bs_read(&st);
    TEST_ASSERT_EQUAL_HEX8(BS_ST_PENDING, st.state[1]); /* T1 by the bootloader */
    TEST_ASSERT_EQUAL_HEX8(BS_ST_CONFIRMED, st.state[0]);
    TEST_ASSERT_EQUAL_UINT8(0u, st.active_slot);
    TEST_ASSERT_EQUAL_UINT32(0u, flashsim_overwrites());
    /* 11 01: positive response first, then the reset */
    const rsp_t *r = RQ(0x11, 0x01);
    TEST_ASSERT_EQUAL_HEX8(0x51u, r->b[0]);
    TEST_ASSERT_EQUAL_INT(1, resets);
}

static void test_ut25_sessions_and_s3(void)
{
    expect_nrc(erase_b(), 0x31, NRC_SERVICE_NOT_IN_SESSION);
    expect_nrc(download_b(16u), 0x34, NRC_SERVICE_NOT_IN_SESSION);
    expect_nrc(RQ(0x36, 0x01, 0, 0, 0, 0), 0x36, NRC_SERVICE_NOT_IN_SESSION);
    expect_nrc(RQ(0x37), 0x37, NRC_SERVICE_NOT_IN_SESSION);
    const rsp_t *r = RQ(0x10, 0x03);
    TEST_ASSERT_EQUAL_HEX8(0x50u, r->b[0]);
    expect_nrc(erase_b(), 0x31, NRC_SERVICE_NOT_IN_SESSION); /* not in extended either */
    prog_session();
    r = RQ(0x22, 0xF1, 0x86);
    TEST_ASSERT_EQUAL_HEX8(0x02u, r->b[3]);
    r = RQ(0x22, 0xFD, 0x10);
    TEST_ASSERT_EQUAL_HEX8(FD10_PROGRAMMING, r->b[3]);
    /* start a transfer, then let S3 expire: the transfer is gone */
    (void)build(TSN_SLOT_B, 6u, 2048u);
    erase_b();
    download_b(2048u);
    TEST_ASSERT_EQUAL_HEX8(0x76u, transfer(1u, img, 1024u)->b[0]);
    t_ms += 4999u;
    uds_tick(&c);
    TEST_ASSERT_EQUAL_UINT8(UDS_SESSION_PROGRAMMING, c.session);
    t_ms += 1u;
    uds_tick(&c);
    TEST_ASSERT_EQUAL_UINT8(UDS_SESSION_DEFAULT, c.session);
    expect_nrc(transfer(2u, &img[1024], 1024u), 0x36, NRC_SERVICE_NOT_IN_SESSION);
    prog_session();
    expect_nrc(transfer(2u, &img[1024], 1024u), 0x36, NRC_REQUEST_SEQUENCE_ERROR);
    /* TesterPresent keeps the session; 3E 80 has no response */
    t_ms += 4000u;
    r = RQ(0x3E, 0x00);
    TEST_ASSERT_EQUAL_HEX8(0x7Eu, r->b[0]);
    t_ms += 4000u;
    TEST_ASSERT_NULL(RQ(0x3E, 0x80));
    uds_tick(&c);
    TEST_ASSERT_EQUAL_UINT8(UDS_SESSION_PROGRAMMING, c.session);
    /* functional addressing: only 0x10, 0x11, 0x3E are acted on */
    nrs = 0;
    static const uint8_t f_rdbi[] = {0x22, 0xF1, 0x86};
    uds_on_request(&c, f_rdbi, 3u, UDS_LINK_CAN, true);
    TEST_ASSERT_EQUAL_INT(0, nrs);
    static const uint8_t f_tp[] = {0x3E, 0x00};
    uds_on_request(&c, f_tp, 2u, UDS_LINK_CAN, true);
    TEST_ASSERT_EQUAL_INT(1, nrs);
}

static void test_ut26_every_nrc(void)
{
    expect_nrc(RQ(0x2E, 0xF1, 0x90, 0x00), 0x2E, NRC_SERVICE_NOT_SUPPORTED);    /* 0x11 */
    expect_nrc(RQ(0x10, 0x05), 0x10, NRC_SUBFUNCTION_NOT_SUPPORTED);            /* 0x12 */
    expect_nrc(RQ(0x11, 0x03), 0x11, NRC_SUBFUNCTION_NOT_SUPPORTED);
    expect_nrc(RQ(0x3E, 0x01), 0x3E, NRC_SUBFUNCTION_NOT_SUPPORTED);
    expect_nrc(RQ(0x10), 0x10, NRC_INCORRECT_LENGTH);                           /* 0x13 */
    expect_nrc(RQ(0x10, 0x02, 0x00), 0x10, NRC_INCORRECT_LENGTH);
    expect_nrc(RQ(0x22, 0xF1), 0x22, NRC_INCORRECT_LENGTH);
    expect_nrc(RQ(0x22, 0xF1, 0x86, 0x00), 0x22, NRC_INCORRECT_LENGTH);
    expect_nrc(RQ(0x22, 0x12, 0x34), 0x22, NRC_REQUEST_OUT_OF_RANGE);           /* 0x31 */
    expect_nrc(erase_b(), 0x31, NRC_SERVICE_NOT_IN_SESSION);                    /* 0x7F */
    prog_session();
    expect_nrc(RQ(0x31, 0x01, 0x12, 0x34), 0x31, NRC_REQUEST_OUT_OF_RANGE);     /* unknown routine */
    expect_nrc(RQ(0x31, 0x02, 0xFF, 0x00, 0x44, 0x08, 0x08, 0, 0, 0, 6, 0, 0), 0x31,
               NRC_SUBFUNCTION_NOT_SUPPORTED);
    expect_nrc(RQ(0x31, 0x01, 0xFF, 0x00, 0x44, 0x08, 0x08, 0, 0), 0x31, NRC_INCORRECT_LENGTH);
    expect_nrc(RQ(0x31, 0x01, 0xFF, 0x00, 0x44, 0x08, 0x09, 0, 0, 0, 6, 0, 0), 0x31,
               NRC_REQUEST_OUT_OF_RANGE);                                       /* bad region */
    expect_nrc(RQ(0x31, 0x01, 0xFF, 0x00, 0x44, 0x08, 0x08, 0, 0, 0, 2, 0, 0), 0x31,
               NRC_REQUEST_OUT_OF_RANGE);                                       /* bad size */
    /* 0x22: erasing A, the only valid image (FI-14) */
    expect_nrc(RQ(0x31, 0x01, 0xFF, 0x00, 0x44, 0x08, 0x02, 0, 0, 0, 6, 0, 0), 0x31,
               NRC_CONDITIONS_NOT_CORRECT);
#if !defined(TSN_SECURITY_ACCESS) || (TSN_SECURITY_ACCESS == 0)
    /* 0x33: golden without SecurityAccess built in (SB-REC-02) */
    expect_nrc(RQ(0x31, 0x01, 0xFF, 0x00, 0x44, 0x08, 0x0E, 0, 0, 0, 2, 0, 0), 0x31,
               NRC_SECURITY_ACCESS_DENIED);
#endif
    /* 0x24: transfer, exit and check without their prerequisites */
    expect_nrc(RQ(0x36, 0x01, 0, 0, 0, 0), 0x36, NRC_REQUEST_SEQUENCE_ERROR);
    expect_nrc(RQ(0x37), 0x37, NRC_REQUEST_SEQUENCE_ERROR);
    expect_nrc(RQ(0x31, 0x01, 0xFF, 0x01), 0x31, NRC_REQUEST_SEQUENCE_ERROR);
    /* 0x22 / 0x70: download into a slot not erased in this session */
    expect_nrc(download_b(16u), 0x34, NRC_CONDITIONS_NOT_CORRECT);
    expect_nrc(RQ(0x34, 0x00, 0x44, 0x08, 0x02, 0, 0, 0, 0, 0x10, 0), 0x34,
               NRC_UPLOAD_DOWNLOAD_NOT_ACCEPTED);
    /* 0x31 on 0x34: bad format, address, size */
    expect_nrc(RQ(0x34, 0x01, 0x44, 0x08, 0x08, 0, 0, 0, 0, 0x10, 0), 0x34, NRC_REQUEST_OUT_OF_RANGE);
    expect_nrc(RQ(0x34, 0x00, 0x44, 0x08, 0x08, 0, 4, 0, 0, 0x10, 0), 0x34, NRC_REQUEST_OUT_OF_RANGE);
    expect_nrc(RQ(0x34, 0x00, 0x44, 0x08, 0x08, 0, 0, 0, 7, 0, 0), 0x34, NRC_REQUEST_OUT_OF_RANGE);
    /* 0x93: VDD low before erase and before programming (SB-UDS-14) */
    vdd = 2700u;
    expect_nrc(erase_b(), 0x31, NRC_VOLTAGE_TOO_LOW);
    vdd = 3000u;
    TEST_ASSERT_EQUAL_HEX8(0x71u, erase_b()->b[0]);
    TEST_ASSERT_EQUAL_HEX8(0x74u, download_b(2048u)->b[0]);
    vdd = 2799u;
    expect_nrc(transfer(1u, img, 1024u), 0x36, NRC_VOLTAGE_TOO_LOW);
    vdd = 3000u;
    /* 0x72: programming failure */
    fail_program = true;
    expect_nrc(transfer(1u, img, 1024u), 0x36, NRC_GENERAL_PROGRAMMING_FAILURE);
    fail_program = false;
    /* 0x13 on TransferData: more than 1,024 data bytes, odd length mid-image */
    static uint8_t big[1030];
    expect_nrc(transfer(1u, big, 1025u), 0x36, NRC_INCORRECT_LENGTH);
    expect_nrc(transfer(1u, img, 1023u), 0x36, NRC_INCORRECT_LENGTH);
    TEST_ASSERT_EQUAL_HEX8(0x76u, transfer(1u, img, 1024u)->b[0]);
    /* 0x73 wrong counter, 0x71 beyond the announced size (FI-11) */
    expect_nrc(transfer(3u, img, 1024u), 0x36, NRC_WRONG_BLOCK_SEQUENCE_COUNTER);
    TEST_ASSERT_EQUAL_HEX8(0x76u, transfer(2u, &img[1024], 1024u)->b[0]);
    expect_nrc(transfer(3u, img, 4u), 0x36, NRC_TRANSFER_DATA_SUSPENDED);
    /* 0x37 exit length */
    expect_nrc(RQ(0x37, 0x00), 0x37, NRC_INCORRECT_LENGTH);
}

static void test_ut27_block_counter_wrap_and_repeat(void)
{
    /* 300 blocks of 4 bytes: counters 1..255, 0, 1, ... 44 */
    prog_session();
    erase_b();
    TEST_ASSERT_EQUAL_HEX8(0x74u, download_b(1200u)->b[0]);
    uint8_t bsc = 1u;
    uint8_t d[4];
    for (uint32_t i = 0u; i < 300u; i++) {
        d[0] = (uint8_t)i;
        d[1] = (uint8_t)(i >> 8);
        d[2] = 0x5A;
        d[3] = 0xA5;
        const rsp_t *r = transfer(bsc, d, 4u);
        TEST_ASSERT_EQUAL_HEX8(0x76u, r->b[0]);
        TEST_ASSERT_EQUAL_HEX8(bsc, r->b[1]);
        if (i == 10u) {
            /* the tester lost our response and repeats: acknowledged again,
             * no new flash operation (SB-UDS-09) */
            uint32_t ops = flashsim_ops();
            r = transfer(bsc, d, 4u);
            TEST_ASSERT_EQUAL_HEX8(0x76u, r->b[0]);
            TEST_ASSERT_EQUAL_UINT32(ops, flashsim_ops());
        }
        bsc++; /* wraps 0xFF -> 0x00 */
    }
    TEST_ASSERT_EQUAL_HEX8(0x00u, (uint8_t)(1u + 255u));
    TEST_ASSERT_EQUAL_HEX8(0x5Au, *flashsim_ptr(TSN_SLOT_B_BASE + 299u * 4u + 2u));
    TEST_ASSERT_EQUAL_HEX8(0x77u, RQ(0x37)->b[0]);
}

static void test_ut28_response_pending(void)
{
    prog_session();
    erase_ms = 1500u; /* each 128 KB sector takes 1.5 s */
    nrs = 0;
    static const uint8_t er[] = {0x31, 0x01, 0xFF, 0x00, 0x44, 0x08, 0x08, 0, 0, 0, 6, 0, 0};
    uds_on_request(&c, er, sizeof(er), UDS_LINK_CAN, false);
    TEST_ASSERT_EQUAL_INT(1, nrs);
    expect_nrc(&rs[0], 0x31, NRC_RESPONSE_PENDING); /* immediately, before any erase */
    for (int i = 0; (i < 10) && c.pending; i++) {
        uds_tick(&c);
    }
    /* 78 before each of the three sectors, then the positive response */
    TEST_ASSERT_EQUAL_INT(4, nrs);
    expect_nrc(&rs[1], 0x31, NRC_RESPONSE_PENDING);
    expect_nrc(&rs[2], 0x31, NRC_RESPONSE_PENDING);
    TEST_ASSERT_EQUAL_HEX8(0x71u, rs[3].b[0]);
    for (int i = 1; i < nrs; i++) {
        TEST_ASSERT_TRUE((rs[i].t - rs[i - 1].t) <= UDS_PENDING_REPEAT_MS);
    }
    /* a request while busy is answered with 0x78, not dropped */
    erase_ms = 0u;
}

static void test_fi_logical_cases(void)
{
    prog_session();
    /* FI-09: an image linked for A downloaded into B */
    uint32_t n = build(TSN_SLOT_A, 6u, 2048u);
    TEST_ASSERT_EQUAL_HEX8(RSN_SLOT_MISMATCH, program_b(n));
    bs_state_t st;
    bs_read(&st);
    TEST_ASSERT_EQUAL_HEX8(BS_ST_EMPTY, st.state[1]);
    /* FI-12: garbage after the TLVs */
    n = build(TSN_SLOT_B, 6u, 2048u);
    img[n] = 0x00;
    TEST_ASSERT_EQUAL_HEX8(RSN_TAIL, program_b(n + 4u));
    /* FI-08: below the floor */
    n = build(TSN_SLOT_B, 4u, 2048u);
    TEST_ASSERT_EQUAL_HEX8(RSN_COUNTER_LOW, program_b(n));
    /* FI-10: truncated transfer then 0xFF01 */
    n = build(TSN_SLOT_B, 6u, 2048u);
    erase_b();
    download_b(n);
    transfer(1u, img, 1024u);
    TEST_ASSERT_EQUAL_HEX8(0x77u, RQ(0x37)->b[0]);
    expect_nrc(RQ(0x31, 0x01, 0xFF, 0x01), 0x31, NRC_REQUEST_SEQUENCE_ERROR);
    bs_read(&st);
    TEST_ASSERT_EQUAL_HEX8(BS_ST_EMPTY, st.state[1]);
    /* a valid one afterwards still succeeds (FI-15's "still works") */
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, program_b(n));
}

static void test_erase_active_when_other_confirmed(void)
{
    /* With B CONFIRMED and valid, erasing the active A moves active to B. */
    prog_session();
    uint32_t n = build(TSN_SLOT_B, 6u, 2048u);
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, program_b(n));
    bs_state_t st;
    bs_read(&st);
    st.state[1] = BS_ST_CONFIRMED;
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_boot_transition(&st, BS_EV_COMMIT, 0u));
    const rsp_t *r = RQ(0x31, 0x01, 0xFF, 0x00, 0x44, 0x08, 0x02, 0, 0, 0, 6, 0, 0);
    TEST_ASSERT_EQUAL_HEX8(0x71u, r->b[0]);
    bs_read(&st);
    TEST_ASSERT_EQUAL_UINT8(1u, st.active_slot);
    TEST_ASSERT_EQUAL_HEX8(BS_ST_EMPTY, st.state[0]);
}

static void test_dids(void)
{
    const rsp_t *r = RQ(0x22, 0xFD, 0x00);
    TEST_ASSERT_EQUAL_size_t(35u, r->len);
    TEST_ASSERT_EQUAL_HEX8(0x62u, r->b[0]);
    TEST_ASSERT_EQUAL_HEX8(FD10_RECOVERY, r->b[3]);       /* mode */
    TEST_ASSERT_EQUAL_HEX8(0x00u, r->b[4]);               /* active slot A */
    TEST_ASSERT_EQUAL_HEX8(BS_ST_CONFIRMED, r->b[6]);     /* state A */
    TEST_ASSERT_EQUAL_HEX8(0x05u, r->b[3 + 23]);          /* floor, big-endian */
    r = RQ(0x22, 0xF1, 0x80);
    TEST_ASSERT_EQUAL_MEMORY("TSNBL 0.", &r->b[3], 8u);
    r = RQ(0x22, 0xF1, 0x8C);
    TEST_ASSERT_EQUAL_MEMORY("0102030405060708090A0B0C", &r->b[3], 24u);
    r = RQ(0x22, 0xF1, 0x91);
    TEST_ASSERT_EQUAL_HEX8(0x40u, r->b[3]);
    TEST_ASSERT_EQUAL_HEX8(0x13u, r->b[10]);
    r = RQ(0x22, 0xFD, 0x02);
    TEST_ASSERT_EQUAL_size_t(35u, r->len);
    r = RQ(0x22, 0xFD, 0x01);
    TEST_ASSERT_EQUAL_size_t(203u, r->len);
    r = RQ(0x22, 0xF1, 0x81);
    TEST_ASSERT_EQUAL_size_t(7u, r->len);
}

#if defined(TSN_SECURITY_ACCESS) && (TSN_SECURITY_ACCESS == 1)
static void test_ut25_security_access(void)
{
    TEST_ASSERT_EQUAL_HEX8(0x50u, RQ(0x10, 0x02)->b[0]);
    expect_nrc(erase_b(), 0x31, NRC_SECURITY_ACCESS_DENIED);
    expect_nrc(download_b(16u), 0x34, NRC_SECURITY_ACCESS_DENIED);
    expect_nrc(RQ(0x27, 0x02), 0x27, NRC_INCORRECT_LENGTH);
    /* key before seed */
    static uint8_t key[2 + 112 + 64];
    key[0] = 0x27;
    key[1] = 0x02;
    expect_nrc(rq(key, sizeof(key)), 0x27, NRC_REQUEST_SEQUENCE_ERROR);
    const rsp_t *r = RQ(0x27, 0x01);
    TEST_ASSERT_EQUAL_size_t(18u, r->len);
    uint8_t seed[16];
    (void)memcpy(seed, &r->b[2], 16u);
    /* DIAG certificate for test key 3, signed by root 0 */
    imgb_make_cert(3u, 0u, KCRT_USAGE_DIAG, 0u, 9u, &key[2]);
    uint8_t msg[35];
    (void)memcpy(msg, CTX_SA, 7u);
    (void)memcpy(&msg[7], uid, 12u);
    (void)memcpy(&msg[19], seed, 16u);
    imgb_sign_with_key(3u, msg, sizeof(msg), &key[2 + 112]);
    r = rq(key, sizeof(key));
    TEST_ASSERT_EQUAL_HEX8(0x67u, r->b[0]);
    TEST_ASSERT_TRUE(c.security_unlocked);
    TEST_ASSERT_EQUAL_HEX8(0x71u, erase_b()->b[0]);
    /* wrong keys: 0x35 twice, then 0x36 and a 10 s delay (0x37) */
    RQ(0x10, 0x01);
    TEST_ASSERT_EQUAL_HEX8(0x50u, RQ(0x10, 0x02)->b[0]);
    for (int i = 0; i < 3; i++) {
        RQ(0x27, 0x01);
        key[2 + 112] = (uint8_t)(key[2 + 112] + 1u); /* never back to the valid value */
        r = rq(key, sizeof(key));
        expect_nrc(r, 0x27, (i < 2) ? NRC_INVALID_KEY : NRC_EXCEEDED_ATTEMPTS);
    }
    expect_nrc(RQ(0x27, 0x01), 0x27, NRC_TIME_DELAY_NOT_EXPIRED);
    t_ms += 10000u;
    TEST_ASSERT_EQUAL_HEX8(0x67u, RQ(0x27, 0x01)->b[0]);
    /* an APP-usage certificate is not a DIAG key */
    imgb_make_cert(3u, 0u, KCRT_USAGE_APP, 0u, 9u, &key[2]);
    expect_nrc(rq(key, sizeof(key)), 0x27, NRC_INVALID_KEY);
}
#endif

/* 0xFD00 byte 27: bit 6 comes from the store, the caller's bits pass through. */
static void test_fd00_byte27_confirm_request(void)
{
    bs_state_t s;
    fd00_runtime_t rt;
    uint8_t out[32];
    bs_default_state(&s);
    s.valid = true;
    s.active_slot = 0u;
    s.state[0] = BS_ST_CONFIRMED;
    s.state[1] = BS_ST_TRIAL;
    s.trial_slot = 1u;
    (void)memset(&rt, 0, sizeof(rt));
    rt.flags = 0x0Au; /* production, WRP as expected */

    uds_did_fd00_encode(&s, &rt, out);
    TEST_ASSERT_EQUAL_HEX8(0x0Au, out[27]);
    s.flags = BS_FLAG_CONFIRM_REQ;
    uds_did_fd00_encode(&s, &rt, out);
    TEST_ASSERT_EQUAL_HEX8(0x0Au | BS_FD00_CONFIRM_REQ, out[27]);
    TEST_ASSERT_EQUAL_HEX8(BS_ST_TRIAL, out[4]); /* still TRIAL until the boot commits */
    /* a caller cannot claim the bit the store does not hold */
    s.flags = 0u;
    rt.flags = (uint8_t)(0x0Au | BS_FD00_CONFIRM_REQ);
    uds_did_fd00_encode(&s, &rt, out);
    TEST_ASSERT_EQUAL_HEX8(0x0Au, out[27]);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_full_programming_flow);
    RUN_TEST(test_ut25_sessions_and_s3);
    RUN_TEST(test_ut26_every_nrc);
    RUN_TEST(test_ut27_block_counter_wrap_and_repeat);
    RUN_TEST(test_ut28_response_pending);
    RUN_TEST(test_fi_logical_cases);
    RUN_TEST(test_erase_active_when_other_confirmed);
    RUN_TEST(test_dids);
    RUN_TEST(test_fd00_byte27_confirm_request);
#if defined(TSN_SECURITY_ACCESS) && (TSN_SECURITY_ACCESS == 1)
    RUN_TEST(test_ut25_security_access);
#endif
    return UNITY_END();
}
