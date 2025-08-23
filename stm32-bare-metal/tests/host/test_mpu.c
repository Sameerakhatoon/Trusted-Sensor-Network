/* SPDX-License-Identifier: Apache-2.0 */
/* UT-MPU-01: RBAR and RASR encoding against hand calculation (ARMv7-M ARM,
 * PMSAv7), the full table, and per-task guard reprogramming. */
#include "unity.h"

#include "bm_mpu.h"
#include "bm_regs.h"
#include "test_support.h"

#define RBAR 0xE000ED9CUL
#define RASR 0xE000EDA0UL
#define CTRL 0xE000ED94UL

void setUp(void)
{
    bm_test_reset();
}

void tearDown(void)
{
}

static void test_UT_MPU_01_encode(void)
{
    bm_mpu_region_t r;
    TEST_ASSERT_EQUAL_UINT32(4, bm_mpu_size_field(32));
    TEST_ASSERT_EQUAL_UINT32(19, bm_mpu_size_field(0x100000));
    TEST_ASSERT_EQUAL_UINT32(28, bm_mpu_size_field(0x20000000));
    /* Flash: 1 MB, RO (AP 110), executable, normal write-through. */
    TEST_ASSERT_EQUAL(BM_OK, bm_mpu_encode(0, 0x08000000UL, 0x100000UL, BM_MPU_AP_RO, false, BM_MPU_MEM_NORMAL_WT,
                                           false, &r));
    TEST_ASSERT_EQUAL_HEX32(0x08000010UL, r.rbar);
    TEST_ASSERT_EQUAL_HEX32(0x06020027UL, r.rasr);
    /* SRAM: 128 KB, full access, XN, write-back, shareable. */
    TEST_ASSERT_EQUAL(BM_OK, bm_mpu_encode(1, 0x20000000UL, 0x20000UL, BM_MPU_AP_FULL, true, BM_MPU_MEM_NORMAL_WB,
                                           true, &r));
    TEST_ASSERT_EQUAL_HEX32(0x20000011UL, r.rbar);
    TEST_ASSERT_EQUAL_HEX32(0x13070021UL, r.rasr);
    /* Peripherals: 512 MB, privileged RW, XN, shareable device. */
    TEST_ASSERT_EQUAL(BM_OK, bm_mpu_encode(3, 0x40000000UL, 0x20000000UL, BM_MPU_AP_PRIV_RW, true,
                                           BM_MPU_MEM_DEVICE, true, &r));
    TEST_ASSERT_EQUAL_HEX32(0x40000013UL, r.rbar);
    TEST_ASSERT_EQUAL_HEX32(0x11050039UL, r.rasr);
    /* Stack guard: 256 B, no access, XN. */
    TEST_ASSERT_EQUAL(BM_OK, bm_mpu_encode(7, 0x1000DF00UL, 256U, BM_MPU_AP_NONE, true, BM_MPU_MEM_NORMAL_WB,
                                           false, &r));
    TEST_ASSERT_EQUAL_HEX32(0x1000DF17UL, r.rbar);
    TEST_ASSERT_EQUAL_HEX32(0x1003000FUL, r.rasr);
    /* NULL guard: 1 KB at 0, strongly ordered, no access. */
    TEST_ASSERT_EQUAL(BM_OK, bm_mpu_encode(6, 0, 1024U, BM_MPU_AP_NONE, true, BM_MPU_MEM_STRONG, false, &r));
    TEST_ASSERT_EQUAL_HEX32(0x00000016UL, r.rbar);
    TEST_ASSERT_EQUAL_HEX32(0x10000013UL, r.rasr);
    /* Refused: not a power of two, below 32 bytes, base not aligned. */
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_mpu_encode(0, 0, 100U, 0, false, BM_MPU_MEM_STRONG, false, &r));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_mpu_encode(0, 0, 16U, 0, false, BM_MPU_MEM_STRONG, false, &r));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_mpu_encode(0, 0x1000DF80UL, 256U, 0, false, BM_MPU_MEM_STRONG, false, &r));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_mpu_encode(8, 0, 32U, 0, false, BM_MPU_MEM_STRONG, false, &r));
}

static void test_UT_MPU_01_init_table(void)
{
    const bm_mpu_layout_t l = {0x20000000UL, 0x1000DF00UL};
    TEST_ASSERT_EQUAL(BM_OK, bm_mpu_init(&l));
    TEST_ASSERT_EQUAL_HEX32(5, bm_fake_get(CTRL)); /* PRIVDEFENA | ENABLE, HFNMIENA 0 */
    TEST_ASSERT_EQUAL(8, bm_fake_log_writes_to(RASR)); /* seven regions plus region 4 off */
    TEST_ASSERT_TRUE(bm_fake_log_find(0, RBAR, 0xFFFFFFFFUL, 0x1000DF17UL) >= 0);
    TEST_ASSERT_TRUE(bm_fake_log_find(0, RBAR, 0xFFFFFFFFUL, 0x20000015UL) >= 0); /* .ramfunc, region 5 */
    /* CTRL is written 0 before the regions and enabled after them. */
    const long off = bm_fake_log_find(0, CTRL, 0xFFFFFFFFUL, 0);
    const long on = bm_fake_log_find(0, CTRL, 0xFFFFFFFFUL, 5);
    const long first_region = bm_fake_log_find(0, RBAR, 0, 0);
    TEST_ASSERT_TRUE(off < first_region && first_region < on);
    TEST_ASSERT_TRUE(bm_mpu_enabled());
    const bm_mpu_layout_t bad = {0x20000200UL, 0x1000DF00UL}; /* .ramfunc not 1 KB aligned */
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_mpu_init(&bad));
}

/* BM-MPU-06: per-task guard for repo 3. */
static void test_UT_MPU_01_task_guard(void)
{
    TEST_ASSERT_EQUAL(BM_OK, bm_mpu_set_guard(7, 0x2000F000UL, 256U));
    TEST_ASSERT_EQUAL_HEX32(0x2000F017UL, bm_fake_get(RBAR));
    TEST_ASSERT_EQUAL_HEX32(0x1003000FUL, bm_fake_get(RASR));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_mpu_set_guard(7, 0x2000F010UL, 256U));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_MPU_01_encode);
    RUN_TEST(test_UT_MPU_01_init_table);
    RUN_TEST(test_UT_MPU_01_task_guard);
    return UNITY_END();
}
