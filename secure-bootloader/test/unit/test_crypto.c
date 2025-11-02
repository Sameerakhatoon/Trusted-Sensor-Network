/* SPDX-License-Identifier: Apache-2.0 */
/*
 * UT-05 SHA-256: NIST CAVP SHA256ShortMsg and SHA256LongMsg byte vectors
 *       (SB-CRY-02); the 10,000-case differential half against hashlib
 *       runs in test/py/test_differential.py through the host library.
 * UT-06 Ed25519 wrapper: RFC 8032 s7.1 and Wycheproof ed25519_test.json,
 *       including non-canonical S (SB-CRY-03).
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ed25519_port.h"
#include "sha256.h"
#include "test_util.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static int run_cavp(const char *file)
{
    size_t len = 0u;
    char *txt = tu_read_file(file, &len);
    TEST_ASSERT_NOT_NULL_MESSAGE(txt, file);
    static uint8_t msg[20000];
    uint8_t md[32];
    uint8_t got[32];
    long bits = -1;
    long mlen = 0;
    int n = 0;
    char *save = NULL;
    for (char *ln = strtok_r(txt, "\r\n", &save); ln != NULL; ln = strtok_r(NULL, "\r\n", &save)) {
        if (strncmp(ln, "Len = ", 6) == 0) {
            bits = strtol(ln + 6, NULL, 10);
        } else if (strncmp(ln, "Msg = ", 6) == 0) {
            mlen = tu_unhex(ln + 6, msg, sizeof(msg));
            TEST_ASSERT_TRUE(mlen >= 0);
        } else if (strncmp(ln, "MD = ", 5) == 0) {
            TEST_ASSERT_EQUAL_INT(32, tu_unhex(ln + 5, md, sizeof(md)));
            /* Len = 0 still carries "Msg = 00" in the CAVP files. */
            size_t use = (size_t)(bits / 8);
            sha256(msg, use, got);
            TEST_ASSERT_EQUAL_MEMORY(md, got, 32u);
            /* Same input fed in odd-sized pieces through the stream API. */
            sha256_ctx_t c;
            sha256_init(&c);
            size_t off = 0u;
            size_t step = 1u;
            while (off < use) {
                size_t k = ((use - off) < step) ? (use - off) : step;
                sha256_update(&c, &msg[off], k);
                off += k;
                step = (step * 7u) % 97u + 1u;
            }
            sha256_final(&c, got);
            TEST_ASSERT_EQUAL_MEMORY(md, got, 32u);
            n++;
        }
    }
    (void)mlen;
    free(txt);
    return n;
}

static void test_ut05_sha256_cavp_short(void)
{
    TEST_ASSERT_EQUAL_INT(65, run_cavp(TSN_VECTOR_DIR "/cavp/SHA256ShortMsg.rsp"));
}

static void test_ut05_sha256_cavp_long(void)
{
    TEST_ASSERT_EQUAL_INT(64, run_cavp(TSN_VECTOR_DIR "/cavp/SHA256LongMsg.rsp"));
}

static void test_ut05_sha256_million_a(void)
{
    /* FIPS 180-4 example: one million 'a'. */
    static uint8_t a[1000];
    uint8_t got[32];
    uint8_t want[32];
    (void)memset(a, 'a', sizeof(a));
    sha256_ctx_t c;
    sha256_init(&c);
    for (int i = 0; i < 1000; i++) {
        sha256_update(&c, a, sizeof(a));
    }
    sha256_final(&c, got);
    (void)tu_unhex("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", want, 32u);
    TEST_ASSERT_EQUAL_MEMORY(want, got, 32u);
}

static void test_ut06_ed25519_rfc8032(void)
{
    char *txt = tu_read_file(TSN_VECTOR_DIR "/ed25519_rfc8032.txt", NULL);
    TEST_ASSERT_NOT_NULL(txt);
    static char f[4][4000];
    static uint8_t msg[2000];
    uint8_t pk[32];
    uint8_t sig[64];
    int n = 0;
    char *save = NULL;
    for (char *ln = strtok_r(txt, "\n", &save); ln != NULL; ln = strtok_r(NULL, "\n", &save)) {
        if (ln[0] == '#') {
            continue;
        }
        TEST_ASSERT_EQUAL_INT(4, sscanf(ln, "%3999s %3999s %3999s %3999s", f[0], f[1], f[2], f[3]));
        TEST_ASSERT_EQUAL_INT(32, tu_unhex(f[1], pk, 32u));
        long mlen = (strcmp(f[2], "-") == 0) ? 0 : tu_unhex(f[2], msg, sizeof(msg));
        TEST_ASSERT_EQUAL_INT(64, tu_unhex(f[3], sig, 64u));
        TEST_ASSERT_EQUAL_HEX32(FIH_SUCCESS, ed25519_verify(sig, pk, msg, (size_t)mlen));
        sig[10] ^= 0x01u;
        TEST_ASSERT_EQUAL_HEX32(FIH_FAILURE, ed25519_verify(sig, pk, msg, (size_t)mlen));
        n++;
    }
    free(txt);
    TEST_ASSERT_EQUAL_INT(5, n);
}

static void test_ut06_ed25519_wycheproof(void)
{
    char *txt = tu_read_file(TSN_VECTOR_DIR "/ed25519_wycheproof.txt", NULL);
    TEST_ASSERT_NOT_NULL(txt);
    static char res[16], pkh[200], msgh[4000], sigh[400];
    static uint8_t msg[2000];
    uint8_t pk[32];
    uint8_t sig[64];
    int id = 0;
    int n = 0;
    int nvalid = 0;
    int nfail = 0;
    int n_by_design = 0;
    char *save = NULL;
    for (char *ln = strtok_r(txt, "\n", &save); ln != NULL; ln = strtok_r(NULL, "\n", &save)) {
        if (ln[0] == '#') {
            continue;
        }
        TEST_ASSERT_EQUAL_INT(5, sscanf(ln, "%d %15s %199s %3999s %399s", &id, res, pkh, msgh, sigh));
        bool valid = (strcmp(res, "valid") == 0);
        long pkl = tu_unhex(pkh, pk, sizeof(pk));
        long ml = (strcmp(msgh, "-") == 0) ? 0 : tu_unhex(msgh, msg, sizeof(msg));
        long sl = (strcmp(sigh, "-") == 0) ? 0 : tu_unhex(sigh, sig, sizeof(sig));
        uint32_t got = FIH_FAILURE;
        /* Wrong-length keys or signatures never reach the verifier: the
         * TLV parser fixes both lengths before Ed25519 runs. */
        if ((pkl == 32) && (sl == 64) && (ml >= 0)) {
            got = ed25519_verify(sig, pk, msg, (size_t)ml);
        }
        /* tcId 160 to 180 use mixed-order public keys (prime-order point
         * plus torsion). Monocypher's equation is cofactored ([8](sB - R -
         * hA) = O), so it accepts them by design. Such keys never reach the
         * device verifier: roots are compiled in and `tsnsign cert` refuses
         * any key that is not of prime order (TOOL-01). The test pins the
         * exact list so a change in either Monocypher or Wycheproof shows. */
        bool by_design = (id >= 160) && (id <= 180);
        if (by_design) {
            TEST_ASSERT_FALSE(valid);
            TEST_ASSERT_EQUAL_HEX32(FIH_SUCCESS, got);
            n_by_design++;
        } else if (got != (valid ? FIH_SUCCESS : FIH_FAILURE)) {
            (void)printf("wycheproof tcId %d: expected %s\n", id, res);
            nfail++;
        } else {
            /* agrees with Wycheproof */
        }
        n++;
        nvalid += valid ? 1 : 0;
    }
    free(txt);
    TEST_ASSERT_EQUAL_INT(210, n);
    TEST_ASSERT_TRUE(nvalid > 0);
    TEST_ASSERT_EQUAL_INT(0, nfail);
    TEST_ASSERT_EQUAL_INT(21, n_by_design);
    (void)printf("wycheproof: %d vectors, %d agree, %d accepted by design (mixed-order keys)\n", n,
                 n - n_by_design, n_by_design);
}

static void test_ut06_noncanonical_s_rejected(void)
{
    /* Take RFC 8032 TEST 1 and add the group order L to S: the same point
     * equation holds, but S >= L must be refused (RFC 8032 s5.1.7 step 1). */
    static const uint8_t l[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58,
                                  0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10};
    uint8_t pk[32];
    uint8_t sig[64];
    (void)tu_unhex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", pk, 32u);
    (void)tu_unhex("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a3"
                   "3bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b",
                   sig, 64u);
    TEST_ASSERT_EQUAL_HEX32(FIH_SUCCESS, ed25519_verify(sig, pk, NULL, 0u));
    unsigned carry = 0u;
    for (int i = 0; i < 32; i++) {
        unsigned s = (unsigned)sig[32 + i] + l[i] + carry;
        sig[32 + i] = (uint8_t)s;
        carry = s >> 8;
    }
    TEST_ASSERT_EQUAL_HEX32(FIH_FAILURE, ed25519_verify(sig, pk, NULL, 0u));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ut05_sha256_cavp_short);
    RUN_TEST(test_ut05_sha256_cavp_long);
    RUN_TEST(test_ut05_sha256_million_a);
    RUN_TEST(test_ut06_ed25519_rfc8032);
    RUN_TEST(test_ut06_ed25519_wycheproof);
    RUN_TEST(test_ut06_noncanonical_s_rejected);
    return UNITY_END();
}
