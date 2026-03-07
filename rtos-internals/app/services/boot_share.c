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
    out->csr_top = p[15];
    out->rollback_reason = p[16];
    out->img_version = le32(p + 20);
    out->flags = le32(p + 44);
    return true;
}

uint8_t reset_cause_from_csr(uint32_t csr)
{
    if ((csr & (1u << 30)) != 0u) {
        return RESET_CAUSE_WWDG;
    }
    if ((csr & (1u << 29)) != 0u) {
        return RESET_CAUSE_IWDG;
    }
    if ((csr & (1u << 31)) != 0u) {
        return RESET_CAUSE_LOW_POWER;
    }
    if ((csr & (1u << 28)) != 0u) {
        return RESET_CAUSE_SOFTWARE;
    }
    if ((csr & (1u << 27)) != 0u) {
        return RESET_CAUSE_POWER_ON;
    }
    if ((csr & (1u << 25)) != 0u) {
        return RESET_CAUSE_BROWN_OUT;
    }
    if ((csr & (1u << 26)) != 0u) {
        return RESET_CAUSE_PIN;
    }
    return RESET_CAUSE_UNKNOWN;
}
