/* SPDX-License-Identifier: Apache-2.0 */
/*
 * bl_subset: the part of this repo that repo 2's bootloader links (startup,
 * clock, GPIO, UART, CRC, flash, CAN, diag), built at -Os into a 20 KB flash
 * region so the linker fails if it grows past the budget (BM-BLD-06,
 * BLD-SIZE-02). It is never flashed; it exists to be measured.
 */
#include "bm_can.h"
#include "bm_crc.h"
#include "bm_diag.h"
#include "bm_flash.h"
#include "bm_gpio.h"
#include "bm_nvic.h"
#include "bm_time.h"
#include "bm_uart.h"
#include "mb997.h"

static void rx(const uint8_t *d, size_t n, void *ctx)
{
    (void)d;
    (void)n;
    (void)ctx;
}

int main(void)
{
    static const bm_can_filter_t all = {0U, 0U, false, 0U};
    static const uint32_t words[4] = {1U, 2U, 3U, 4U};
    uint32_t crc = 0U;
    bm_nvic_init();
    bm_ignore(bm_time_init());
    bm_ignore(bm_diag_init());
    bm_ignore(bm_gpio_config(bm_board_pin(BM_PIN_USART2_TX)));
    bm_ignore(bm_uart_init(NULL, rx, NULL));
    bm_ignore(bm_crc_hw(words, 4U, &crc));
    bm_ignore(bm_flash_init(NULL, 0U));
    bm_ignore(bm_flash_erase_sector(BM_FLASH_TEST_SECTOR));
    bm_ignore(bm_flash_program(0x080E0000UL, &crc, 4U));
    bm_ignore(bm_can_init(500000U, BM_CAN_MODE_NORMAL, &all, 1U));
    const bm_can_frame_t f = {0x7E8U, false, false, 4U, {1U, 2U, 3U, 4U, 0U, 0U, 0U, 0U}};
    bm_ignore(bm_can_send(&f));
    for (;;) {
        bm_can_frame_t g;
        uint8_t fmi;
        if (bm_can_receive(&g, &fmi)) {
            (void)bm_uart_write(g.data, g.dlc);
        }
    }
}
