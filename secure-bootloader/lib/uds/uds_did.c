/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Data identifiers of the bootloader (spec s6.13.4, docs/uds-contract.md
 * section 4). Values are big-endian on the wire.
 */
#include <string.h>

#include "tsn_layout.h"
#include "uds_boot.h"

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

void uds_did_fd00_encode(const bs_state_t *st, const fd00_runtime_t *rt, uint8_t out[32])
{
    (void)memset(out, 0, 32u);
    out[0] = rt->mode;
    out[1] = st->active_slot;
    out[2] = rt->running_slot;
    out[3] = st->state[0];
    out[4] = st->state[1];
    out[5] = st->state[2];
    out[6] = st->trial_attempts;
    out[7] = st->last_reason;
    put32(&out[8], st->version[0]);
    put32(&out[12], st->version[1]);
    put32(&out[16], rt->golden_version);
    put32(&out[20], st->sec_floor);
    put16(&out[24], st->key_serial_floor);
    out[26] = st->root_revoked_mask;
    out[27] = rt->flags;
    put32(&out[28], st->seq);
}

static uint32_t counter(const uds_boot_t *b, int which)
{
    return (b->be->counter != NULL) ? b->be->counter(b->be->ctx, which) : 0u;
}

int uds_did_read(uds_ctx_t *c, uint16_t did, uint8_t *out, size_t cap)
{
    const uds_boot_t *b = (const uds_boot_t *)c->app;
    const uds_boot_backend_t *be = b->be;
    bs_state_t st;
    int n = -1;
    (void)bs_read(&st);
    if (cap < 200u) {
        return -1;
    }
    switch (did) {
    case 0xF180u: {
        static const char hex[] = "0123456789";
        (void)memset(out, 0, 16u);
        (void)memcpy(out, "TSNBL ", 6u);
        uint32_t v = be->bl_version;
        uint8_t parts[3] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)v};
        size_t o = 6u;
        for (uint8_t i = 0u; i < 3u; i++) {
            if (parts[i] >= 10u) {
                out[o++] = (uint8_t)hex[parts[i] / 10u];
            }
            out[o++] = (uint8_t)hex[parts[i] % 10u];
            if (i < 2u) {
                out[o++] = (uint8_t)'.';
            }
        }
        n = 16;
        break;
    }
    case 0xF181u: {
        uint32_t v = 0xFFFFFFFFu;
        if (st.valid && (st.active_slot <= TSN_SLOT_B)) {
            v = st.version[st.active_slot];
        }
        put32(out, v);
        n = 4;
        break;
    }
    case 0xF186u:
        out[0] = c->session;
        n = 1;
        break;
    case 0xF18Cu: {
        static const char hx[] = "0123456789ABCDEF";
        for (uint8_t i = 0u; i < 12u; i++) {
            out[2u * i] = (uint8_t)hx[be->uid[i] >> 4];
            out[2u * i + 1u] = (uint8_t)hx[be->uid[i] & 0x0Fu];
        }
        n = 24;
        break;
    }
    case 0xF191u:
        put16(&out[0], be->base_policy.board_id);
        put16(&out[2], be->base_policy.board_rev);
        put16(&out[4], be->base_policy.flash_kb);
        put16(&out[6], (uint16_t)TSN_MCU_DEV_ID);
        n = 8;
        break;
    case 0xFD00u: {
        fd00_runtime_t rt;
        rt.mode = uds_boot_mode(c);
        rt.running_slot = TSN_SLOT_NONE; /* in the bootloader nothing else runs */
        rt.golden_version = 0xFFFFFFFFu;
        rt.flags = be->flags_fd00;
        uds_did_fd00_encode(&st, &rt, out);
        out[7] = (st.last_reason != 0u) ? st.last_reason : be->recovery_reason;
        n = 32;
        break;
    }
    case 0xFD01u:
        if (be->boot_share != NULL) {
            (void)memcpy(out, be->boot_share, 200u);
        } else {
            (void)memset(out, 0, 200u);
        }
        n = 200;
        break;
    case 0xFD02u: {
        bs_stats_t s;
        bs_get_stats(&s);
        put32(&out[0], st.seq);
        put32(&out[4], s.writes_since_init);
        put32(&out[8], s.erase_count[0]);
        put32(&out[12], s.erase_count[1]);
        put32(&out[16], counter(b, CTR_ISOTP_OVERRUN));
        put32(&out[20], counter(b, CTR_COBS_DISCARD));
        put32(&out[24], counter(b, CTR_BUSOFF));
        put32(&out[28], (b->last_verify_us != 0u) ? b->last_verify_us : counter(b, CTR_VERIFY_US));
        n = 32;
        break;
    }
    case 0xFD10u:
        out[0] = uds_boot_mode(c);
        n = 1;
        break;
    default:
        n = -1;
        break;
    }
    return n;
}
