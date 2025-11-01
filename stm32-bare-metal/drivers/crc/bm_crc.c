/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_crc.h"

#include "bm_cpu.h"
#include "bm_nvic.h"
#include "bm_regs.h"
#include "bm_sys.h"

static volatile uint32_t s_locked;

static bool lock(void)
{
    const uint32_t prev = bm_crit_enter_all();
    const bool ok = (s_locked == 0U);
    if (ok) {
        s_locked = 1U;
    }
    bm_crit_exit_all(prev);
    return ok;
}

static void start(void)
{
    bm_rcc_enable(&BM_RCC->AHB1ENR, BM_RCC_AHB1ENR_CRCEN);
    BM_WR(BM_CRC->CR, BM_CRC_CR_RESET);
}

bm_err_t bm_crc_hw(const uint32_t *words, size_t n_words, uint32_t *out)
{
    return bm_crc_hw_continue(words, n_words, true, out);
}

bm_err_t bm_crc_hw_continue(const uint32_t *words, size_t n_words, bool first, uint32_t *out)
{
    if ((out == NULL) || ((words == NULL) && (n_words > 0U))) {
        return BM_ERR_BADARG;
    }
    if (!lock()) {
        return BM_ERR_BUSY;
    }
    if (first) {
        start();
    }
    for (size_t i = 0U; i < n_words; i++) {
        BM_WR(BM_CRC->DR, words[i]);
    }
    *out = BM_RD(BM_CRC->DR);
    s_locked = 0U;
    return BM_OK;
}

bm_err_t bm_crc_hw_bytes_be(const uint8_t *data, size_t len, uint32_t *out)
{
    if ((out == NULL) || ((data == NULL) && (len > 0U))) {
        return BM_ERR_BADARG;
    }
    if (!lock()) {
        return BM_ERR_BUSY;
    }
    start();
    const size_t whole = len & ~(size_t)3U;
    for (size_t i = 0U; i < whole; i += 4U) {
        const uint32_t w = ((uint32_t)data[i] << 24) | ((uint32_t)data[i + 1U] << 16) | ((uint32_t)data[i + 2U] << 8) |
                           (uint32_t)data[i + 3U];
        BM_WR(BM_CRC->DR, w);
    }
    uint32_t crc = (whole > 0U) ? BM_RD(BM_CRC->DR) : 0xFFFFFFFFUL;
    for (size_t i = whole; i < len; i++) {
        crc ^= (uint32_t)data[i] << 24;
        for (uint32_t b = 0U; b < 8U; b++) {
            crc = ((crc & 0x80000000UL) != 0U) ? ((crc << 1) ^ 0x04C11DB7UL) : (crc << 1);
        }
    }
    *out = crc;
    s_locked = 0U;
    return BM_OK;
}
