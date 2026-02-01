/*
 * test_can_frames.c - T-HOST-14: every frame packs and unpacks to the golden
 * vectors that repo 4's tests also use; CRC-8 catalogue value; E2E failure
 * on a corrupted byte or a wrong identifier.
 * @verifies FW-CAN-03 FW-CAN-05
 */
#include <string.h>

#include "can_frames.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static can_frame_t from_golden(uint32_t i)
{
    can_frame_t f;
    f.id = can_golden[i].id;
    f.dlc = 8;
    memcpy(f.data, can_golden[i].data, 8);
    return f;
}

static void test_crc_catalogue_value(void)
{
    TEST_ASSERT_EQUAL_HEX8(0x4B, can_crc8((const uint8_t *)"123456789", 9));
    TEST_ASSERT_EQUAL_HEX8(CAN_CRC8_CHECK, can_crc8((const uint8_t *)"123456789", 9));
}

static void test_golden_crcs_pass(void)
{
    for (uint32_t i = 0; i < CAN_GOLDEN_COUNT; i++) {
        can_frame_t f = from_golden(i);
        TEST_ASSERT_TRUE(can_e2e_check(&f));
        f.data[3] ^= 0x10u;
        TEST_ASSERT_FALSE(can_e2e_check(&f));
        f = from_golden(i);
        f.id ^= 1u; /* the same payload under another ID must fail (misrouting) */
        TEST_ASSERT_FALSE(can_e2e_check(&f));
    }
}

/* Unpack each golden frame, pack it again with the same node, status and
 * counter, and require identical bytes. */
static void test_round_trip_every_frame(void)
{
    for (uint32_t i = 0; i < CAN_GOLDEN_COUNT; i++) {
        can_frame_t g = from_golden(i), f;
        uint16_t id = g.id;
        uint8_t st = can_e2e_status(&g), ctr = can_e2e_counter(&g);
        if (id == CAN_ID_GW_HEARTBEAT) {
            gw_heartbeat_t v;
            TEST_ASSERT_TRUE(can_unpack_gw_heartbeat(&g, &v));
            can_pack_gw_heartbeat(&f, &v);
        } else if (id > CAN_ID_NODE_FAULT_BASE && id <= CAN_ID_NODE_FAULT_BASE + 8u) {
            node_fault_t v;
            can_unpack_node_fault(&g, &v);
            can_pack_node_fault(&f, (uint8_t)(id - CAN_ID_NODE_FAULT_BASE), &v);
        } else if (id > CAN_ID_ACC_SUMMARY_BASE && id <= CAN_ID_ACC_SUMMARY_BASE + 8u) {
            acc_summary_t v;
            can_unpack_acc_summary(&g, &v);
            can_pack_acc_summary(&f, (uint8_t)(id - CAN_ID_ACC_SUMMARY_BASE), &v);
        } else if (id > CAN_ID_ACC_VIB_BASE && id <= CAN_ID_ACC_VIB_BASE + 8u) {
            acc_vib_t v;
            can_unpack_acc_vib(&g, &v);
            can_pack_acc_vib(&f, (uint8_t)(id - CAN_ID_ACC_VIB_BASE), &v);
        } else if (id > CAN_ID_ENV_BASE && id <= CAN_ID_ENV_BASE + 8u) {
            env_frame_t v;
            can_unpack_env(&g, &v);
            can_pack_env(&f, (uint8_t)(id - CAN_ID_ENV_BASE), &v);
        } else if (id > CAN_ID_NODE_STATUS_BASE && id <= CAN_ID_NODE_STATUS_BASE + 8u) {
            node_status_t v;
            can_unpack_node_status(&g, &v);
            can_pack_node_status(&f, (uint8_t)(id - CAN_ID_NODE_STATUS_BASE), &v);
        } else if (id > CAN_ID_TIMING_STATS_BASE && id <= CAN_ID_TIMING_STATS_BASE + 8u) {
            timing_stats_t v;
            can_unpack_timing_stats(&g, &v);
            can_pack_timing_stats(&f, (uint8_t)(id - CAN_ID_TIMING_STATS_BASE), &v);
        } else {
            TEST_FAIL_MESSAGE("golden frame with unknown ID");
            return;
        }
        can_e2e_seal(&f, st, ctr);
        TEST_ASSERT_EQUAL_HEX16(id, f.id);
        TEST_ASSERT_EQUAL_HEX8_ARRAY(g.data, f.data, 8);
    }
}

static void test_not_available_values(void)
{
    can_frame_t f;
    env_frame_t e = {(int16_t)CAN_SIG_ENV_TEMPERATURE_NA, (uint16_t)CAN_SIG_ENV_HUMIDITY_NA,
                     (uint16_t)CAN_SIG_ENV_PRESSURE_NA};
    can_pack_env(&f, 1, &e);
    can_e2e_seal(&f, CAN_STATUS_ENV_ENV_DEGRADED, 0);
    TEST_ASSERT_EQUAL_HEX8(0xFF, f.data[0]);
    TEST_ASSERT_EQUAL_HEX8(0x7F, f.data[1]);
    TEST_ASSERT_EQUAL_HEX8(0xFF, f.data[2]);
    TEST_ASSERT_EQUAL_HEX8(0xFF, f.data[3]);
    TEST_ASSERT_EQUAL_HEX8(0x10, f.data[6]);
    TEST_ASSERT_EQUAL_HEX16(0x181, f.id);
}

static void test_node_status_bitfields(void)
{
    can_frame_t f;
    node_status_t s = {.state = NODE_STATE_TRIAL, .active_slot = 1, .trial = true,
                       .confirmed = false, .reset_cause = RESET_CAUSE_IWDG, .uptime_min = 0x1234,
                       .busoff = 3, .degraded = 0x5};
    can_pack_node_status(&f, 8, &s);
    TEST_ASSERT_EQUAL_HEX16(0x208, f.id);
    TEST_ASSERT_EQUAL_HEX8(0x02, f.data[0]);
    TEST_ASSERT_EQUAL_HEX8((2u << 3) | 0x3u, f.data[1]);
    TEST_ASSERT_EQUAL_HEX8(0x34, f.data[2]);
    TEST_ASSERT_EQUAL_HEX8(0x12, f.data[3]);
    TEST_ASSERT_EQUAL_UINT8(0xFE, can_sat8(1000));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_crc_catalogue_value);
    RUN_TEST(test_golden_crcs_pass);
    RUN_TEST(test_round_trip_every_frame);
    RUN_TEST(test_not_available_values);
    RUN_TEST(test_node_status_bitfields);
    return UNITY_END();
}
