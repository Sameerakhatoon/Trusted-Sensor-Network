/* boot_share.c - see boot_share.h. */
#include "boot_share.h"

#include "can_ids.h"

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

bool boot_share_parse(const uint8_t *p, boot_share_crc_fn crc, boot_share_t *out)
{
    if (le32(p) != BOOT_SHARE_MAGIC || le16(p + 4) != 1u || le16(p + 6) != BOOT_SHARE_SIZE) {
        return false;
    }
    if (crc(p, BOOT_SHARE_SIZE - 4u) != le32(p + BOOT_SHARE_SIZE - 4u)) {
        return false;
    }
    out->bl_version = le32(p + 8);
    out->boot_mode = p[12];
    out->boot_slot = p[13];
    out->trial_attempt = p[14];
    out->reset_cause = p[15];
    out->rollback_reason = p[16];
    out->img_version = le32(p + 20);
    out->flags = le32(p + 44);
    out->csr_flags = p[49];
    return true;
}

uint8_t reset_cause_from_bshr(uint8_t bshr)
{
    /* index: BSHR_RESET_* (repo 1's bm_reset_cause_t) */
    static const uint8_t map[] = {
        RESET_CAUSE_UNKNOWN,   /* 0 unknown */
        RESET_CAUSE_POWER_ON,  /* 1 power-on */
        RESET_CAUSE_BROWN_OUT, /* 2 brown-out */
        RESET_CAUSE_IWDG,      /* 3 IWDG */
        RESET_CAUSE_WWDG,      /* 4 WWDG */
        RESET_CAUSE_LOW_POWER, /* 5 low-power */
        RESET_CAUSE_SOFTWARE,  /* 6 software */
        RESET_CAUSE_PIN,       /* 7 pin */
        RESET_CAUSE_LOW_POWER, /* 8 standby wake: no contract value of its own */
    };
    return bshr < sizeof map ? map[bshr] : (uint8_t)RESET_CAUSE_UNKNOWN;
}

uint8_t reset_cause_from_csr(uint32_t csr)
{
    static const struct {
        uint8_t bit;
        uint8_t cause;
    } order[] = {
        {27, RESET_CAUSE_POWER_ON}, {25, RESET_CAUSE_BROWN_OUT}, {29, RESET_CAUSE_IWDG},
        {30, RESET_CAUSE_WWDG},     {31, RESET_CAUSE_LOW_POWER}, {28, RESET_CAUSE_SOFTWARE},
        {26, RESET_CAUSE_PIN},
    };
    for (size_t i = 0; i < sizeof order / sizeof order[0]; i++) {
        if ((csr & (1u << order[i].bit)) != 0u) {
            return order[i].cause;
        }
    }
    return RESET_CAUSE_UNKNOWN;
}
