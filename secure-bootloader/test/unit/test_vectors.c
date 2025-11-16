/* SPDX-License-Identifier: Apache-2.0 */
/*
 * TOOL-03 (C half): images produced by tsnsign with the dev keys parse in
 * C and give exactly the reason code recorded in expected.txt, which the
 * Python verifier also reproduces (SB-CTR-01, SB-IMG-01, -02, SB-TOOL-02).
 * Also checks that the dev root table compiled into the bootloader is the
 * one in keys/dev/roots.json (SB-KEY-01).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"
#include "root_keys.h"
#include "test_util.h"
#include "tsn_layout.h"
#include "unity.h"

static uint8_t slot[TSN_SLOT_AB_SIZE];

void setUp(void) {}
void tearDown(void) {}

static uint8_t slot_id(const char *s)
{
    return (strcmp(s, "A") == 0) ? 0u : (strcmp(s, "B") == 0) ? 1u : 2u;
}

static void test_tool03_shared_vectors(void)
{
    char *txt = tu_read_file(TSN_VECTOR_DIR "/images/expected.txt", NULL);
    TEST_ASSERT_NOT_NULL(txt);
    int n = 0;
    char *save = NULL;
    for (char *ln = strtok_r(txt, "\n", &save); ln != NULL; ln = strtok_r(NULL, "\n", &save)) {
        char file[64];
        char sl[16];
        unsigned reason, app, gold, ks, mask, prod;
        if (ln[0] == '#') {
            continue;
        }
        TEST_ASSERT_EQUAL_INT(8, sscanf(ln, "%63s %15s %u %u %u %u %u %u", file, sl, &reason, &app,
                                        &gold, &ks, &mask, &prod));
        char path[256];
        (void)snprintf(path, sizeof(path), "%s/images/%s", TSN_VECTOR_DIR, file);
        size_t len = 0u;
        char *img = tu_read_file(path, &len);
        TEST_ASSERT_NOT_NULL(img);
        uint8_t id = slot_id(sl);
        uint32_t size = tsn_slot_size(id);
        TEST_ASSERT_TRUE(len <= size);
        (void)memset(slot, 0xFF, sizeof(slot));
        (void)memcpy(slot, img, len);
        free(img);
        verify_policy_t pol;
        (void)memset(&pol, 0, sizeof(pol));
        pol.roots = tsn_root_keys;
        pol.board_id = TSN_BOARD_ID;
        pol.board_rev = 1u;
        pol.flash_kb = 1024u;
        pol.app_floor = app;
        pol.golden_floor = gold;
        pol.key_serial_floor = (uint16_t)ks;
        pol.root_revoked_mask = (uint8_t)mask;
        pol.production = (prod != 0u);
        image_info_t info;
        uint8_t got = 0xEEu;
        (void)image_verify(slot, tsn_slot_base(id), size, id, VERIFY_AT_INSTALL, &pol, &info, &got);
        TEST_ASSERT_EQUAL_HEX8_MESSAGE((uint8_t)reason, got, file);
        n++;
    }
    free(txt);
    TEST_ASSERT_EQUAL_INT(17, n);
}

static void test_dev_root_table_matches_roots_json(void)
{
    char *txt = tu_read_file(TSN_SOURCE_DIR "/keys/dev/roots.json", NULL);
    TEST_ASSERT_NOT_NULL(txt);
    for (unsigned i = 0u; i < TSN_ROOT_COUNT; i++) {
        char hex[65];
        for (unsigned k = 0u; k < 32u; k++) {
            (void)snprintf(&hex[2u * k], 3u, "%02x", tsn_root_keys[i][k]);
        }
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(txt, hex), "root missing from roots.json");
    }
    TEST_ASSERT_EQUAL_STRING("dev", tsn_root_profile);
    free(txt);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tool03_shared_vectors);
    RUN_TEST(test_dev_root_table_matches_roots_json);
    return UNITY_END();
}
