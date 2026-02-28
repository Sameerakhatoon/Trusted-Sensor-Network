/*
 * node_hal.c - interim register-level access for the node (see node_hal.h).
 * Register maps from RM0090: RCC section 7, GPIO 8, EXTI 12, I2C 27, SPI
 * 28, bxCAN 32, IWDG 21, RTC 26, PWR 5, DBGMCU 38; Cortex-M4 DWT from the
 * ARMv7-M ARM C1.8. Sensor registers from the LIS3DSH, LIS302DL and BME280
 * datasheets.
 */
#include "node_hal.h"

#include <stddef.h>

#include "bm_wdg.h"
#include "can_ids.h"

#define R32(a) (*(volatile uint32_t *)(a))
#define RCC 0x40023800u
#define RCC_AHB1ENR R32(RCC + 0x30u)
#define RCC_APB1ENR R32(RCC + 0x40u)
#define RCC_APB2ENR R32(RCC + 0x44u)
#define RCC_BDCR R32(RCC + 0x70u)
#define RCC_CSR R32(RCC + 0x74u)
#define GPIOA 0x40020000u
#define GPIOB 0x40020400u
#define GPIOD 0x40020C00u
#define GPIOE 0x40021000u
#define MODER(p) R32((p) + 0x00u)
#define OTYPER(p) R32((p) + 0x04u)
#define OSPEEDR(p) R32((p) + 0x08u)
#define PUPDR(p) R32((p) + 0x0Cu)
#define IDR(p) R32((p) + 0x10u)
#define BSRR(p) R32((p) + 0x18u)
#define AFR(p, n) R32((p) + 0x20u + 4u * ((n) / 8u))
#define NVIC_ISER(n) R32(0xE000E100u + 4u * (n))
#define NVIC_IPR(n) (*(volatile uint8_t *)(0xE000E400u + (n)))
#define SCB_AIRCR R32(0xE000ED0Cu)
#define SCB_SCR R32(0xE000ED10u)
#define DEMCR R32(0xE000EDFCu)
#define DWT_CTRL R32(0xE0001000u)
#define DWT_CYCCNT R32(0xE0001004u)

static void pin_mode(uint32_t port, uint32_t pin, uint32_t mode, uint32_t af)
{
    MODER(port) = (MODER(port) & ~(3u << (2u * pin))) | (mode << (2u * pin));
    if (mode == 2u) {
        uint32_t sh = 4u * (pin % 8u);
        AFR(port, pin) = (AFR(port, pin) & ~(0xFu << sh)) | (af << sh);
    }
}

/* ---- pins and trace ---------------------------------------------------- */

static uint32_t isr_depth;

void hal_pins_init(void)
{
    RCC_AHB1ENR |= (1u << 0) | (1u << 1) | (1u << 3) | (1u << 4) | (1u << 18); /* A B D E BKPSRAM */
    __asm volatile("dsb");
    for (uint32_t p = 8; p <= 13; p++) {
        pin_mode(GPIOE, p, 1u, 0u); /* trace PE8..PE13 */
    }
    OSPEEDR(GPIOE) |= 0xFFFu << 16;
    for (uint32_t p = 12; p <= 15; p++) {
        pin_mode(GPIOD, p, 1u, 0u); /* LEDs */
    }
    pin_mode(GPIOD, 4, 1u, 0u); /* CS43L22 reset held low (FW-PWR-05) */
    BSRR(GPIOD) = 1u << (4 + 16);
    pin_mode(GPIOA, 0, 0u, 0u); /* user button, polled */
}

void hal_trace_task(uint8_t id)
{
    BSRR(GPIOE) = ((uint32_t)(id & 7u) << 8) | ((~(uint32_t)id & 7u) << (8 + 16));
}

void hal_trace_isr(bool on)
{
    if (on) {
        if (isr_depth++ == 0u) {
            BSRR(GPIOE) = 1u << 11;
        }
    } else if (isr_depth > 0u && --isr_depth == 0u) {
        BSRR(GPIOE) = 1u << (11 + 16);
    }
}

void hal_trace_tick(void)
{
    BSRR(GPIOE) = 1u << 12;
    BSRR(GPIOE) = 1u << (12 + 16);
}

void hal_trace_sleep(bool asleep) { BSRR(GPIOE) = asleep ? 1u << (12 + 16) : 1u << 12; }
void hal_marker(bool on) { BSRR(GPIOE) = on ? 1u << 13 : 1u << (13 + 16); }

void hal_leds(uint32_t set, uint32_t clear)
{
    BSRR(GPIOD) = ((set & 0xFu) << 12) | ((clear & 0xFu) << (12 + 16));
}

/* ---- core ------------------------------------------------------------- */

void hal_dwt_init(void)
{
    DEMCR |= 1u << 24; /* TRCENA */
    DWT_CYCCNT = 0u;
    DWT_CTRL |= 1u;
}

uint32_t hal_cycles32(void) { return DWT_CYCCNT; }

static uint8_t reset_cause = RESET_CAUSE_UNKNOWN;

/* RCC_CSR flags (RM0090 7.3.21): read once, then clear with RMVF. */
static void latch_reset_cause(void)
{
    uint32_t csr = RCC_CSR;
    if ((csr & (1u << 30)) != 0u) {
        reset_cause = RESET_CAUSE_WWDG;
    } else if ((csr & (1u << 29)) != 0u) {
        reset_cause = RESET_CAUSE_IWDG;
    } else if ((csr & (1u << 31)) != 0u) {
        reset_cause = RESET_CAUSE_LOW_POWER;
    } else if ((csr & (1u << 28)) != 0u) {
        reset_cause = RESET_CAUSE_SOFTWARE;
    } else if ((csr & (1u << 27)) != 0u) {
        reset_cause = RESET_CAUSE_POWER_ON;
    } else if ((csr & (1u << 25)) != 0u) {
        reset_cause = RESET_CAUSE_BROWN_OUT;
    } else if ((csr & (1u << 26)) != 0u) {
        reset_cause = RESET_CAUSE_PIN;
    }
    RCC_CSR |= 1u << 24; /* RMVF */
}

uint8_t hal_reset_cause(void)
{
    if (reset_cause == RESET_CAUSE_UNKNOWN) {
        latch_reset_cause();
    }
    return reset_cause;
}

void hal_unique_id(uint8_t out[12])
{
    const volatile uint8_t *uid = (const volatile uint8_t *)0x1FFF7A10u; /* RM0090 39.1 */
    for (int i = 0; i < 12; i++) {
        out[i] = uid[i];
    }
}

void hal_reset(uint8_t kind)
{
    if (kind == UDS_RESET_BOOTLOADER_RECOVERY) {
        /* The "PROG" magic in BKP0R asks repo 2's bootloader for recovery. */
        RCC_APB1ENR |= 1u << 28; /* PWR */
        R32(0x40007000u) |= 1u << 8; /* PWR_CR.DBP */
        R32(0x40002850u) = 0x50524F47u; /* RTC_BKP0R */
    }
    __asm volatile("dsb");
    SCB_AIRCR = (0x05FAu << 16) | (SCB_AIRCR & 0x700u) | (1u << 2); /* SYSRESETREQ */
    __asm volatile("dsb");
    for (;;) {
    }
}

/* FW-OS-02: the boot-time check of the interrupt priority map. */
bool hal_nvic_priorities_ok(void)
{
    if (((SCB_AIRCR >> 8) & 7u) > 3u) {
        return false; /* PRIGROUP must leave the 4 implemented bits as preemption */
    }
    static const struct {
        uint8_t irq, prio;
    } map[] = {{20, 5u << 4}, {22, 5u << 4}, {3, 11u << 4}};
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) {
        if ((NVIC_IPR(map[i].irq) & 0xF0u) != map[i].prio) {
            return false;
        }
    }
    return true;
}

/* ---- IWDG through repo 1 (FW-WDG-04) ---------------------------------------
 * The timeout is chosen at the fastest LSI, 47 kHz (DS8626): 5.5 s there,
 * about 15 s at the slowest 17 kHz. bm_iwdg_calc picks prescaler and reload. */

void hal_iwdg_start(void)
{
#ifdef NODE_DEBUG
    bm_wdg_debug_freeze(true); /* DBG_IWDG_STOP: frozen under a debugger (FW-WDG-05) */
#endif
    bm_iwdg_set_lsi_hz(47000u);
    if (bm_iwdg_start(5500u) != BM_OK) {
        /* keep going: the supervisor still runs, and the reset cause after a
         * hang will show it */
    }
}

void hal_iwdg_kick(void) { bm_iwdg_refresh(); }

/* ---- bxCAN ------------------------------------------------------------- */

#define CAN1 0x40006400u
#define CAN_MCR R32(CAN1 + 0x000u)
#define CAN_MSR R32(CAN1 + 0x004u)
#define CAN_TSR R32(CAN1 + 0x008u)
#define CAN_RF0R R32(CAN1 + 0x00Cu)
#define CAN_IER R32(CAN1 + 0x014u)
#define CAN_ESR R32(CAN1 + 0x018u)
#define CAN_BTR R32(CAN1 + 0x01Cu)
#define CAN_TIR(i) R32(CAN1 + 0x180u + 0x10u * (i))
#define CAN_TDTR(i) R32(CAN1 + 0x184u + 0x10u * (i))
#define CAN_TDLR(i) R32(CAN1 + 0x188u + 0x10u * (i))
#define CAN_TDHR(i) R32(CAN1 + 0x18Cu + 0x10u * (i))
#define CAN_RI0R R32(CAN1 + 0x1B0u)
#define CAN_RDT0R R32(CAN1 + 0x1B4u)
#define CAN_RDL0R R32(CAN1 + 0x1B8u)
#define CAN_RDH0R R32(CAN1 + 0x1BCu)
#define CAN_FMR R32(CAN1 + 0x200u)
#define CAN_FM1R R32(CAN1 + 0x204u)
#define CAN_FS1R R32(CAN1 + 0x20Cu)
#define CAN_FFA1R R32(CAN1 + 0x214u)
#define CAN_FA1R R32(CAN1 + 0x21Cu)
#define CAN_FR(b, r) R32(CAN1 + 0x240u + 8u * (b) + 4u * (r))

static hal_can_rx_fn can_rx;
static volatile uint32_t busoffs;

int hal_can_init(uint8_t node_index, hal_can_rx_fn rx)
{
    can_rx = rx;
    RCC_APB1ENR |= 1u << 25;
    __asm volatile("dsb");
    pin_mode(GPIOD, 0, 2u, 9u); /* CAN1_RX AF9 */
    pin_mode(GPIOD, 1, 2u, 9u); /* CAN1_TX AF9 */
    CAN_MCR = (CAN_MCR & ~(1u << 1)) | 1u; /* leave sleep, request init */
    for (uint32_t i = 0; (CAN_MSR & 1u) == 0u; i++) {
        if (i > 100000u) {
            return -1;
        }
    }
    /* TXFP: chronological order so ISO-TP frames sharing an ID cannot
     * reorder (shared contract); ABOM: automatic bus-off recovery. */
    CAN_MCR |= (1u << 2) | (1u << 6);
    CAN_BTR = 0x001A0005u; /* 42 MHz / 6 = 7 MHz, 1 + 11 + 2 tq: 500 kbit/s, 85.7 % */
    /* Filters (FW-CAN-07): bank 0 in 16-bit list mode, four IDs, FIFO 0. */
    CAN_FMR |= 1u;
    CAN_FA1R &= ~1u;
    CAN_FS1R &= ~1u;
    CAN_FM1R |= 1u;
    CAN_FFA1R &= ~1u;
    uint32_t phys = UDS_ID_PHYS_REQ_BASE + node_index;
    CAN_FR(0, 0) = ((uint32_t)UDS_ID_FUNCTIONAL << 21) | ((uint32_t)CAN_ID_GW_HEARTBEAT << 5);
    CAN_FR(0, 1) = (phys << 21) | (phys << 5);
    CAN_FA1R |= 1u;
    CAN_FMR &= ~1u;
    CAN_IER = (1u << 1) | (1u << 10) | (1u << 15); /* FMPIE0, BOFIE, ERRIE */
    NVIC_IPR(20) = 5u << 4; /* CAN1_RX0: kernel-aware band, most urgent (6.13 table) */
    NVIC_IPR(22) = 5u << 4; /* CAN1_SCE */
    NVIC_ISER(0) = (1u << 20) | (1u << 22);
    CAN_MCR &= ~1u; /* leave init */
    for (uint32_t i = 0; (CAN_MSR & 1u) != 0u; i++) {
        if (i > 100000u) {
            return -1; /* no bus: the node runs on, sends nothing */
        }
    }
    return 0;
}

int hal_can_send(const can_frame_t *f)
{
    uint32_t tsr = CAN_TSR;
    for (uint32_t i = 0; i < 3u; i++) {
        if ((tsr & (1u << (26 + i))) != 0u) { /* TMEi: mailbox empty */
            CAN_TDTR(i) = f->dlc & 0xFu;
            CAN_TDLR(i) = (uint32_t)f->data[0] | ((uint32_t)f->data[1] << 8) |
                          ((uint32_t)f->data[2] << 16) | ((uint32_t)f->data[3] << 24);
            CAN_TDHR(i) = (uint32_t)f->data[4] | ((uint32_t)f->data[5] << 8) |
                          ((uint32_t)f->data[6] << 16) | ((uint32_t)f->data[7] << 24);
            CAN_TIR(i) = ((uint32_t)f->id << 21) | 1u; /* standard ID, TXRQ */
            return 0;
        }
    }
    return -1;
}

bool hal_can_tx_pending(void) { return (CAN_TSR & (7u << 26)) != (7u << 26); }
uint32_t hal_can_busoff_count(void) { return busoffs; }

/* CAN1_RX0: copy frames out of the 3-deep FIFO and nothing more (FW-ISOTP-06). */
void CAN1_RX0_IRQHandler(void)
{
    hal_trace_isr(true);
    bool woken = false;
    while ((CAN_RF0R & 3u) != 0u) {
        can_frame_t f;
        uint32_t ri = CAN_RI0R, lo = CAN_RDL0R, hi = CAN_RDH0R;
        f.id = (uint16_t)(ri >> 21);
        f.dlc = (uint8_t)(CAN_RDT0R & 0xFu);
        for (int k = 0; k < 4; k++) {
            f.data[k] = (uint8_t)(lo >> (8 * k));
            f.data[4 + k] = (uint8_t)(hi >> (8 * k));
        }
        CAN_RF0R = 1u << 5; /* RFOM0: release */
        if ((ri & 4u) == 0u && can_rx != NULL) {
            can_rx(&f, &woken);
        }
    }
    hal_trace_isr(false);
    extern void node_yield_from_isr(bool woken);
    node_yield_from_isr(woken);
}

void CAN1_SCE_IRQHandler(void)
{
    if ((CAN_ESR & (1u << 2)) != 0u) { /* BOFF; ABOM recovers by itself */
        busoffs++;
    }
    CAN_MSR = 1u << 2; /* ERRI */
}

/* ---- sensors over polled SPI1 and I2C1 ----------------------------------- */

#define SPI1 0x40013000u
#define SPI_CR1 R32(SPI1 + 0x00u)
#define SPI_SR R32(SPI1 + 0x08u)
#define SPI_DR R32(SPI1 + 0x0Cu)

static uint8_t acc_part;

static int spi_xfer(uint8_t out, uint8_t *in)
{
    for (uint32_t i = 0; (SPI_SR & 2u) == 0u; i++) {
        if (i > 10000u) {
            return -1;
        }
    }
    SPI_DR = out;
    for (uint32_t i = 0; (SPI_SR & 1u) == 0u; i++) {
        if (i > 10000u) {
            return -1;
        }
    }
    *in = (uint8_t)SPI_DR;
    return 0;
}

static int acc_rw(uint8_t reg, uint8_t *buf, uint32_t n, bool read)
{
    uint8_t dummy;
    BSRR(GPIOE) = 1u << (3 + 16); /* CS low */
    uint8_t cmd = reg | (read ? 0x80u : 0u) | (n > 1u && acc_part == 0x3Bu ? 0x40u : 0u);
    int rc = spi_xfer(cmd, &dummy);
    for (uint32_t i = 0; rc == 0 && i < n; i++) {
        rc = spi_xfer(read ? 0u : buf[i], read ? &buf[i] : &dummy);
    }
    BSRR(GPIOE) = 1u << 3;
    return rc;
}

int hal_acc_init(uint8_t *who)
{
    RCC_APB2ENR |= 1u << 12;
    __asm volatile("dsb");
    pin_mode(GPIOA, 5, 2u, 5u);
    pin_mode(GPIOA, 6, 2u, 5u);
    pin_mode(GPIOA, 7, 2u, 5u);
    pin_mode(GPIOE, 3, 1u, 0u);
    BSRR(GPIOE) = 1u << 3;
    SPI_CR1 = (1u << 9) | (1u << 8) | (3u << 3) | (1u << 2) | 3u | (1u << 6); /* /16, mode 3 */
    *who = 0;
    if (acc_rw(0x0F, who, 1, true) != 0) {
        return -1;
    }
    acc_part = *who;
    uint8_t v;
    if (*who == 0x3Fu) { /* LIS3DSH: 400 Hz, XYZ on; auto-increment */
        v = 0x77;
        (void)acc_rw(0x20, &v, 1, false);
        v = 0x10;
        return acc_rw(0x25, &v, 1, false);
    }
    if (*who == 0x3Bu) { /* LIS302DL: 400 Hz, power on, XYZ */
        v = 0xC7;
        return acc_rw(0x20, &v, 1, false);
    }
    return -1;
}

int hal_acc_read(int16_t *x, int16_t *y, int16_t *z)
{
    uint8_t b[6];
    if (acc_part == 0x3Fu) {
        if (acc_rw(0x28, b, 6, true) != 0) {
            return -1;
        }
        /* +-2 g: 0.06 mg per digit */
        *x = (int16_t)(((int16_t)(b[0] | (b[1] << 8)) * 6) / 100);
        *y = (int16_t)(((int16_t)(b[2] | (b[3] << 8)) * 6) / 100);
        *z = (int16_t)(((int16_t)(b[4] | (b[5] << 8)) * 6) / 100);
        return 0;
    }
    if (acc_part == 0x3Bu) {
        if (acc_rw(0x29, b, 5, true) != 0) {
            return -1;
        }
        *x = (int16_t)((int8_t)b[0] * 18); /* 18 mg per digit */
        *y = (int16_t)((int8_t)b[2] * 18);
        *z = (int16_t)((int8_t)b[4] * 18);
        return 0;
    }
    return -1;
}

#define I2C1 0x40005400u
#define I2C_CR1 R32(I2C1 + 0x00u)
#define I2C_CR2 R32(I2C1 + 0x04u)
#define I2C_DR R32(I2C1 + 0x10u)
#define I2C_SR1 R32(I2C1 + 0x14u)
#define I2C_SR2 R32(I2C1 + 0x18u)
#define I2C_CCR R32(I2C1 + 0x1Cu)
#define I2C_TRISE R32(I2C1 + 0x20u)

static uint8_t bme_addr;

static int i2c_wait(uint32_t mask)
{
    for (uint32_t i = 0; (I2C_SR1 & mask) == 0u; i++) {
        if ((I2C_SR1 & (1u << 10)) != 0u || i > 20000u) { /* AF (NACK) or timeout */
            I2C_SR1 &= ~(1u << 10);
            I2C_CR1 |= 1u << 9; /* STOP */
            return -1;
        }
    }
    return 0;
}

static int i2c_read(uint8_t addr, uint8_t reg, uint8_t *buf, uint32_t n)
{
    I2C_CR1 |= 1u << 8; /* START */
    if (i2c_wait(1u) != 0) {
        return -1;
    }
    I2C_DR = (uint32_t)addr << 1;
    if (i2c_wait(2u) != 0) {
        return -1;
    }
    (void)I2C_SR2;
    I2C_DR = reg;
    if (i2c_wait(1u << 2) != 0) { /* BTF */
        return -1;
    }
    I2C_CR1 |= (1u << 8) | (1u << 10); /* repeated START, ACK */
    if (i2c_wait(1u) != 0) {
        return -1;
    }
    I2C_DR = ((uint32_t)addr << 1) | 1u;
    if (i2c_wait(2u) != 0) {
        return -1;
    }
    if (n == 1u) {
        I2C_CR1 &= ~(1u << 10);
    }
    (void)I2C_SR2;
    for (uint32_t i = 0; i < n; i++) {
        if (i + 1u == n) {
            I2C_CR1 = (I2C_CR1 & ~(1u << 10)) | (1u << 9); /* NACK the last byte, STOP */
        }
        if (i2c_wait(1u << 6) != 0) { /* RXNE */
            return -1;
        }
        buf[i] = (uint8_t)I2C_DR;
    }
    return 0;
}

static int i2c_write(uint8_t addr, uint8_t reg, uint8_t v)
{
    I2C_CR1 |= 1u << 8;
    if (i2c_wait(1u) != 0) {
        return -1;
    }
    I2C_DR = (uint32_t)addr << 1;
    if (i2c_wait(2u) != 0) {
        return -1;
    }
    (void)I2C_SR2;
    I2C_DR = reg;
    if (i2c_wait(1u << 7) != 0) {
        return -1;
    }
    I2C_DR = v;
    if (i2c_wait(1u << 2) != 0) {
        return -1;
    }
    I2C_CR1 |= 1u << 9;
    return 0;
}

int hal_env_init(uint8_t *chip_id, uint8_t calib_a[26], uint8_t calib_b[7])
{
    RCC_APB1ENR |= 1u << 21;
    __asm volatile("dsb");
    pin_mode(GPIOB, 6, 2u, 4u);
    pin_mode(GPIOB, 9, 2u, 4u);
    OTYPER(GPIOB) |= (1u << 6) | (1u << 9); /* open drain */
    PUPDR(GPIOB) = (PUPDR(GPIOB) & ~((3u << 12) | (3u << 18))) | (1u << 12) | (1u << 18);
    I2C_CR1 = 1u << 15; /* SWRST */
    I2C_CR1 = 0u;
    I2C_CR2 = 42u;   /* APB1 42 MHz */
    I2C_CCR = 210u;  /* 100 kHz standard mode */
    I2C_TRISE = 43u; /* 1000 ns rise */
    I2C_CR1 = 1u;    /* PE */
    *chip_id = 0;
    for (uint8_t a = 0x76; a <= 0x77; a++) {
        if (i2c_read(a, 0xD0, chip_id, 1) == 0) {
            bme_addr = a;
            break;
        }
    }
    if (bme_addr == 0u || *chip_id != 0x60u) {
        return -1; /* absent, or 0x58: a BMP280 sold as a BME280 (FW-ENV-01) */
    }
    if (i2c_read(bme_addr, 0x88, calib_a, 26) != 0 || i2c_read(bme_addr, 0xE1, calib_b, 7) != 0) {
        return -1;
    }
    (void)i2c_write(bme_addr, 0xF5, 0x00); /* IIR off: filtering is done in firmware */
    return i2c_write(bme_addr, 0xF2, 0x01); /* humidity x1 */
}

int hal_env_start(void)
{
    return i2c_write(bme_addr, 0xF4, 0x25); /* T x1, P x1, forced mode */
}

int hal_env_fetch(int32_t *adc_t, int32_t *adc_p, int32_t *adc_h)
{
    uint8_t d[8];
    if (i2c_read(bme_addr, 0xF7, d, 8) != 0) {
        return -1;
    }
    *adc_p = (int32_t)(((uint32_t)d[0] << 12) | ((uint32_t)d[1] << 4) | (d[2] >> 4));
    *adc_t = (int32_t)(((uint32_t)d[3] << 12) | ((uint32_t)d[4] << 4) | (d[5] >> 4));
    *adc_h = (int32_t)(((uint32_t)d[6] << 8) | d[7]);
    return 0;
}

/* ---- RTC wakeup and Stop ------------------------------------------------- */

#define PWR_CR R32(0x40007000u)
#define RTC_BASE 0x40002800u
#define RTC_CR R32(RTC_BASE + 0x08u)
#define RTC_ISR R32(RTC_BASE + 0x0Cu)
#define RTC_PRER R32(RTC_BASE + 0x10u)
#define RTC_WUTR R32(RTC_BASE + 0x14u)
#define RTC_WPR R32(RTC_BASE + 0x24u)
#define RTC_SSR R32(RTC_BASE + 0x28u)
#define EXTI_IMR R32(0x40013C00u)
#define EXTI_RTSR R32(0x40013C08u)
#define EXTI_PR R32(0x40013C14u)

void hal_rtc_init(void)
{
    RCC_APB1ENR |= 1u << 28;
    PWR_CR |= 1u << 8; /* DBP */
    RCC_BDCR |= 1u;    /* LSEON: needs the 32.768 kHz crystal at X3 (ADR-004) */
    uint32_t i = 0;
    while ((RCC_BDCR & 2u) == 0u && i++ < 200000u) {
    }
    if ((RCC_BDCR & 2u) == 0u) { /* no crystal fitted: LSI, 17 to 47 kHz */
        RCC_CSR |= 1u;
        while ((RCC_CSR & 2u) == 0u && i++ < 400000u) {
        }
        RCC_BDCR = (RCC_BDCR & ~(3u << 8)) | (2u << 8) | (1u << 15);
    } else {
        RCC_BDCR = (RCC_BDCR & ~(3u << 8)) | (1u << 8) | (1u << 15);
    }
    RTC_WPR = 0xCAu;
    RTC_WPR = 0x53u;
    EXTI_IMR |= 1u << 22; /* RTC wakeup on EXTI line 22, rising */
    EXTI_RTSR |= 1u << 22;
    NVIC_IPR(3) = 11u << 4; /* RTC_WKUP: wakes the core, never calls the kernel */
    NVIC_ISER(0) = 1u << 3;
}

void RTC_WKUP_IRQHandler(void)
{
    RTC_ISR &= ~(1u << 10); /* WUTF */
    EXTI_PR = 1u << 22;
}

uint32_t hal_stop_sleep(uint32_t ms)
{
    /* Wakeup clock RTCCLK/16 = 2048 Hz with the LSE: 0.49 ms per count. */
    uint32_t counts = ms * 2048u / 1000u;
    if (counts == 0u) {
        return 0u;
    }
    RTC_CR &= ~(1u << 10); /* WUTE off */
    while ((RTC_ISR & (1u << 2)) == 0u) { /* WUTWF */
    }
    RTC_WUTR = counts - 1u;
    RTC_CR = (RTC_CR & ~7u) | (1u << 14) | (1u << 10); /* /16, WUTIE, WUTE */
    PWR_CR = (PWR_CR & ~(1u << 1)) | 1u;              /* Stop, low-power regulator */
    SCB_SCR |= 1u << 2;                               /* SLEEPDEEP */
    hal_trace_sleep(true);
    __asm volatile("dsb\n wfi\n isb");
    hal_trace_sleep(false);
    SCB_SCR &= ~(1u << 2);
    bool timer = (RTC_ISR & (1u << 10)) != 0u || (EXTI_PR & (1u << 22)) != 0u;
    RTC_CR &= ~(1u << 10);
    /* Woken early by another interrupt: the wakeup counter cannot be read,
     * so count the time as half the request (conservative tick correction;
     * on the board RTC_SSR gives the exact value, see the report). */
    return timer ? ms : ms / 2u;
}
