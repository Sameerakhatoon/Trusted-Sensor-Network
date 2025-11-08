/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Log-structured boot state store (spec s6.5).
 *
 * Layout of each sector (S2 at 0x08008000, S3 at 0x0800C000, 16 KB):
 *   0x0000  sector header (64 bytes): magic "BSEC", erase count, format
 *           version, CRC-32 at 0x3C
 *   0x0040  record 0 ... record N-1, 64 bytes each (N = 255)
 *
 * Two record types share one sequence space:
 *   STATE  magic "BSTR", the full boot state (s6.5.2)
 *   CONFIG magic "BCFG", the device configuration (node number)
 *
 * Invariants the code keeps, and FI-01 checks after every cut:
 *   1. A record is programmed only into a location that reads all 0xFF,
 *      in ascending order, words 0 to 14 first and the CRC word last.
 *   2. The sector holding the newest STATE record is never erased.
 *   3. Before a record is written into a sector, that sector already holds
 *      a copy of the newest record of the other type (carry-forward), so
 *      erasing the other sector later can never lose the CONFIG record.
 */
#include "bootstate.h"

#include <string.h>

#include "crc32.h"
#include "tsn_layout.h"

#define REC_TYPE_NONE   0u
#define REC_TYPE_STATE  1u
#define REC_TYPE_CONFIG 2u
#define NO_SECTOR       0xFFu
#define MAX_RETRIES     3u
#define TOP_N           4u

typedef struct {
    bool     hdr_valid;
    uint32_t erase_count;
    uint16_t next_idx;     /* first location after the last non-blank one */
    bool     has_cfg_copy; /* holds a CONFIG record equal to the newest */
} sector_info_t;

static const bs_flash_if_t *g_flash;
static bs_state_t g_state;
static uint8_t g_cfg_rec[BS_RECORD_SIZE];
static bs_config_t g_cfg;
static sector_info_t g_sec[2];
static uint8_t g_state_sector;   /* sector of the newest STATE record */
static uint8_t g_cfg_sector;     /* sector of the newest CONFIG record */
static uint32_t g_next_seq;
static uint32_t g_writes;

static const uint32_t k_sector_base[2] = {TSN_BS_SECTOR_A, TSN_BS_SECTOR_B};

/* ---- little-endian helpers ------------------------------------------- */

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static uint32_t loc_addr(uint8_t sector, uint16_t idx)
{
    return k_sector_base[sector] + BS_RECORD_SIZE + ((uint32_t)idx * BS_RECORD_SIZE);
}

static bool is_blank(const uint8_t *p, size_t n)
{
    for (size_t i = 0u; i < n; i++) {
        if (p[i] != 0xFFu) {
            return false;
        }
    }
    return true;
}

static bool valid_state_byte(uint8_t s)
{
    return (s == BS_ST_EMPTY) || (s == BS_ST_PENDING) || (s == BS_ST_TRIAL) ||
           (s == BS_ST_CONFIRMED) || (s == BS_ST_BAD);
}

/* ---- record codec ------------------------------------------------------ */

void bs_default_state(bs_state_t *out)
{
    (void)memset(out, 0, sizeof(*out));
    out->active_slot = TSN_SLOT_NONE;
    out->trial_slot = TSN_SLOT_NONE;
    out->state[0] = BS_ST_EMPTY;
    out->state[1] = BS_ST_EMPTY;
    out->state[2] = BS_ST_EMPTY;
    (void)memset(out->digest_prefix, 0xFF, sizeof(out->digest_prefix));
    out->version[0] = 0xFFFFFFFFu;
    out->version[1] = 0xFFFFFFFFu;
    out->valid = false;
}

void bs_encode_record(const bs_state_t *st, uint8_t event, uint8_t reason,
                      uint8_t out[BS_RECORD_SIZE])
{
    (void)memset(out, 0xFF, BS_RECORD_SIZE);
    put32(&out[0x00], BS_REC_MAGIC);
    put32(&out[0x04], st->seq);
    out[0x08] = BS_REC_VERSION;
    out[0x09] = st->active_slot;
    out[0x0A] = st->trial_slot;
    out[0x0B] = st->trial_attempts;
    out[0x0C] = st->state[0];
    out[0x0D] = st->state[1];
    out[0x0E] = st->state[2];
    out[0x0F] = (uint8_t)((st->flags & BS_FLAGS_DEFINED) | (uint8_t)~BS_FLAGS_DEFINED);
    put32(&out[0x10], st->sec_floor);
    put32(&out[0x14], st->golden_sec_floor);
    put16(&out[0x18], st->key_serial_floor);
    out[0x1A] = st->root_revoked_mask;
    out[0x1B] = event;
    out[0x1C] = reason;
    /* 0x1D to 0x1F reserved, 0xFF */
    (void)memcpy(&out[0x20], st->digest_prefix[0], 8u);
    (void)memcpy(&out[0x28], st->digest_prefix[1], 8u);
    put32(&out[0x30], st->version[0]);
    put32(&out[0x34], st->version[1]);
    put32(&out[0x38], st->boot_count);
    put32(&out[0x3C], crc32(out, 60u));
}

bool bs_decode_record(const uint8_t in[BS_RECORD_SIZE], bs_state_t *st)
{
    if ((get32(&in[0x00]) != BS_REC_MAGIC) || (in[0x08] != BS_REC_VERSION)) {
        return false;
    }
    if (get32(&in[0x3C]) != crc32(in, 60u)) {
        return false;
    }
    /* A CRC-valid record with an impossible field is treated as corrupt. */
    if ((in[0x09] > TSN_SLOT_GOLDEN) && (in[0x09] != TSN_SLOT_NONE)) {
        return false;
    }
    if ((in[0x0A] > TSN_SLOT_B) && (in[0x0A] != TSN_SLOT_NONE)) {
        return false;
    }
    if (!valid_state_byte(in[0x0C]) || !valid_state_byte(in[0x0D]) || !valid_state_byte(in[0x0E])) {
        return false;
    }
    st->seq = get32(&in[0x04]);
    st->active_slot = in[0x09];
    st->trial_slot = in[0x0A];
    st->trial_attempts = in[0x0B];
    st->state[0] = in[0x0C];
    st->state[1] = in[0x0D];
    st->state[2] = in[0x0E];
    st->flags = (uint8_t)(in[0x0F] & BS_FLAGS_DEFINED);
    st->sec_floor = get32(&in[0x10]);
    st->golden_sec_floor = get32(&in[0x14]);
    st->key_serial_floor = get16(&in[0x18]);
    st->root_revoked_mask = in[0x1A];
    st->last_event = in[0x1B];
    st->last_reason = in[0x1C];
    (void)memcpy(st->digest_prefix[0], &in[0x20], 8u);
    (void)memcpy(st->digest_prefix[1], &in[0x28], 8u);
    st->version[0] = get32(&in[0x30]);
    st->version[1] = get32(&in[0x34]);
    st->boot_count = get32(&in[0x38]);
    st->valid = true;
    return true;
}

static void encode_config(uint8_t node_number, uint8_t out[BS_RECORD_SIZE])
{
    (void)memset(out, 0xFF, BS_RECORD_SIZE);
    put32(&out[0x00], BS_CFG_MAGIC);
    out[0x08] = BS_REC_VERSION;
    out[0x09] = node_number;
}

static bool config_valid(const uint8_t in[BS_RECORD_SIZE])
{
    return (get32(&in[0x00]) == BS_CFG_MAGIC) && (in[0x08] == BS_REC_VERSION) &&
           (get32(&in[0x3C]) == crc32(in, 60u));
}

static uint8_t record_type(const uint8_t in[BS_RECORD_SIZE])
{
    bs_state_t tmp;
    uint8_t type = REC_TYPE_NONE;
    if (bs_decode_record(in, &tmp)) {
        type = REC_TYPE_STATE;
    } else if (config_valid(in)) {
        type = REC_TYPE_CONFIG;
    } else {
        type = REC_TYPE_NONE;
    }
    return type;
}

/* Two records carry the same information if bytes 0x08 to 0x3B match
 * (the sequence number and CRC differ between copies). */
static bool same_content(const uint8_t *a, const uint8_t *b)
{
    return (memcmp(&a[0x08], &b[0x08], 0x34u) == 0) && (memcmp(a, b, 4u) == 0);
}

static void encode_header(uint32_t erase_count, uint8_t out[BS_RECORD_SIZE])
{
    (void)memset(out, 0xFF, BS_RECORD_SIZE);
    put32(&out[0x00], BS_SEC_MAGIC);
    put32(&out[0x04], erase_count);
    put16(&out[0x08], (uint16_t)BS_SEC_FORMAT);
    put32(&out[0x3C], crc32(out, 60u));
}

static bool header_valid(const uint8_t in[BS_RECORD_SIZE], uint32_t *erase_count)
{
    if ((get32(&in[0x00]) != BS_SEC_MAGIC) || (get16(&in[0x08]) != (uint16_t)BS_SEC_FORMAT)) {
        return false;
    }
    if (get32(&in[0x3C]) != crc32(in, 60u)) {
        return false;
    }
    *erase_count = get32(&in[0x04]);
    return true;
}

/* ---- scan -------------------------------------------------------------- */

typedef struct {
    uint32_t seq;
    bool used;
} top_t;

static void top_insert(top_t top[TOP_N], uint32_t seq)
{
    for (uint32_t i = 0u; i < TOP_N; i++) {
        if (!top[i].used || (seq > top[i].seq)) {
            for (uint32_t j = TOP_N - 1u; j > i; j--) {
                top[j] = top[j - 1u];
            }
            top[i].seq = seq;
            top[i].used = true;
            return;
        }
    }
}

/* The highest sequence number that passes the plausibility rule: a
 * newest record may not exceed the next one by more than 2^20. A record
 * that does is garbage that happened to pass its CRC (s6.5.6 item 2). */
static bool plausible_max(const top_t top[TOP_N], uint32_t *max_seq)
{
    for (uint32_t i = 0u; i < TOP_N; i++) {
        if (!top[i].used) {
            return false;
        }
        if (((i + 1u) >= TOP_N) || !top[i + 1u].used ||
            ((top[i].seq - top[i + 1u].seq) <= BS_SEQ_MAX_JUMP)) {
            *max_seq = top[i].seq;
            return true;
        }
    }
    return false;
}

static bs_err_t read_loc(uint32_t addr, uint8_t buf[BS_RECORD_SIZE])
{
    return (g_flash->read(g_flash->ctx, addr, buf, BS_RECORD_SIZE) == 0) ? BS_OK : BS_ERR_FLASH;
}

static bs_err_t scan(void)
{
    uint8_t buf[BS_RECORD_SIZE];
    top_t top[TOP_N];
    uint32_t max_seq = 0u;
    uint32_t best_state = 0u;
    uint32_t best_cfg = 0u;
    bool have_state = false;
    bool have_cfg = false;

    (void)memset(top, 0, sizeof(top));
    bs_default_state(&g_state);
    (void)memset(&g_cfg, 0, sizeof(g_cfg));
    g_cfg.node_number = 0xFFu;
    g_state_sector = NO_SECTOR;
    g_cfg_sector = NO_SECTOR;

    /* Pass 1: headers, fill level, and the top sequence numbers. */
    for (uint8_t s = 0u; s < 2u; s++) {
        sector_info_t *si = &g_sec[s];
        si->has_cfg_copy = false;
        si->next_idx = 0u;
        if (read_loc(k_sector_base[s], buf) != BS_OK) {
            return BS_ERR_FLASH;
        }
        si->hdr_valid = header_valid(buf, &si->erase_count);
        if (!si->hdr_valid) {
            si->erase_count = 0u;
        }
        for (uint16_t i = 0u; i < (uint16_t)TSN_BS_RECORDS_PER_SECTOR; i++) {
            if (read_loc(loc_addr(s, i), buf) != BS_OK) {
                return BS_ERR_FLASH;
            }
            if (!is_blank(buf, BS_RECORD_SIZE)) {
                si->next_idx = (uint16_t)(i + 1u);
            }
            if (record_type(buf) != REC_TYPE_NONE) {
                top_insert(top, get32(&buf[0x04]));
            }
        }
    }
    if (!plausible_max(top, &max_seq)) {
        g_next_seq = 1u;
        return BS_OK; /* no valid record: unprovisioned */
    }
    g_next_seq = max_seq + 1u;

    /* Pass 2: newest STATE and newest CONFIG at or below max_seq. */
    for (uint8_t s = 0u; s < 2u; s++) {
        for (uint16_t i = 0u; i < g_sec[s].next_idx; i++) {
            if (read_loc(loc_addr(s, i), buf) != BS_OK) {
                return BS_ERR_FLASH;
            }
            uint8_t type = record_type(buf);
            uint32_t seq = get32(&buf[0x04]);
            if ((type == REC_TYPE_NONE) || (seq > max_seq)) {
                continue;
            }
            if ((type == REC_TYPE_STATE) && (!have_state || (seq > best_state))) {
                (void)bs_decode_record(buf, &g_state);
                best_state = seq;
                have_state = true;
                g_state_sector = s;
            }
            if ((type == REC_TYPE_CONFIG) && (!have_cfg || (seq > best_cfg))) {
                (void)memcpy(g_cfg_rec, buf, BS_RECORD_SIZE);
                best_cfg = seq;
                have_cfg = true;
                g_cfg_sector = s;
            }
        }
    }
    if (have_cfg) {
        g_cfg.valid = true;
        g_cfg.seq = best_cfg;
        g_cfg.node_number = g_cfg_rec[0x09];
        /* Pass 3: which sectors already hold a copy of the newest CONFIG. */
        for (uint8_t s = 0u; s < 2u; s++) {
            for (uint16_t i = 0u; i < g_sec[s].next_idx; i++) {
                if (read_loc(loc_addr(s, i), buf) != BS_OK) {
                    return BS_ERR_FLASH;
                }
                if ((record_type(buf) == REC_TYPE_CONFIG) && (get32(&buf[0x04]) <= max_seq) &&
                    same_content(buf, g_cfg_rec)) {
                    g_sec[s].has_cfg_copy = true;
                }
            }
        }
    }
    return BS_OK;
}

/* ---- writing ------------------------------------------------------------ */

static uint8_t active_sector(void)
{
    return (g_state_sector != NO_SECTOR) ? g_state_sector : g_cfg_sector;
}

static bs_err_t program_record(uint32_t addr, const uint8_t rec[BS_RECORD_SIZE])
{
    uint32_t words[16];
    for (uint32_t i = 0u; i < 16u; i++) {
        words[i] = get32(&rec[i * 4u]);
    }
    /* Words 0 to 14, then the CRC word last (SB-META-03). */
    if (g_flash->program_words(g_flash->ctx, addr, words, 15u) != 0) {
        return BS_ERR_FLASH;
    }
    if (g_flash->program_words(g_flash->ctx, addr + 60u, &words[15], 1u) != 0) {
        return BS_ERR_FLASH;
    }
    return BS_OK;
}

/* Erase sector t (unless already blank) and write its header. */
static bs_err_t start_sector(uint8_t t)
{
    uint8_t buf[BS_RECORD_SIZE];
    bool blank = true;
    uint32_t ec_base = g_sec[t].hdr_valid
                           ? g_sec[t].erase_count
                           : ((g_sec[0].erase_count > g_sec[1].erase_count) ? g_sec[0].erase_count
                                                                           : g_sec[1].erase_count);

    for (uint32_t off = 0u; off < TSN_BS_SECTOR_SIZE; off += BS_RECORD_SIZE) {
        if (read_loc(k_sector_base[t] + off, buf) != BS_OK) {
            return BS_ERR_FLASH;
        }
        if (!is_blank(buf, BS_RECORD_SIZE)) {
            blank = false;
            break;
        }
    }
    if (!blank) {
        if (g_flash->erase_sector(g_flash->ctx, k_sector_base[t]) != 0) {
            return BS_ERR_FLASH;
        }
    }
    g_sec[t].hdr_valid = false;
    g_sec[t].next_idx = 0u;
    g_sec[t].has_cfg_copy = false;
    if (t == g_cfg_sector) {
        g_cfg_sector = NO_SECTOR; /* cannot happen while invariant 3 holds */
    }
    encode_header(ec_base + 1u, buf);
    if (program_record(k_sector_base[t], buf) != BS_OK) {
        return BS_ERR_FLASH;
    }
    g_sec[t].hdr_valid = true;
    g_sec[t].erase_count = ec_base + 1u;
    return BS_OK;
}

/* Write one record (seq and CRC filled here) into sector t, at the next
 * blank location, skipping locations that are not blank or fail to read
 * back. Returns BS_ERR_FULL if the sector runs out. */
static bs_err_t write_into(uint8_t t, uint8_t rec[BS_RECORD_SIZE])
{
    uint8_t buf[BS_RECORD_SIZE];
    uint32_t tries = 0u;

    while (g_sec[t].next_idx < (uint16_t)TSN_BS_RECORDS_PER_SECTOR) {
        uint32_t addr = loc_addr(t, g_sec[t].next_idx);
        g_sec[t].next_idx++;
        if (read_loc(addr, buf) != BS_OK) {
            return BS_ERR_FLASH;
        }
        if (!is_blank(buf, BS_RECORD_SIZE)) {
            continue; /* SB-META-03: never program over anything */
        }
        put32(&rec[0x04], g_next_seq);
        put32(&rec[0x3C], crc32(rec, 60u));
        if (program_record(addr, rec) != BS_OK) {
            return BS_ERR_FLASH;
        }
        g_writes++;
        if (read_loc(addr, buf) != BS_OK) {
            return BS_ERR_FLASH;
        }
        if (memcmp(buf, rec, BS_RECORD_SIZE) == 0) {
            g_next_seq++;
            return BS_OK;
        }
        /* Read-back mismatch: skip this location, at most three times. The
         * sequence number is consumed so a weak copy can never tie. */
        g_next_seq++;
        tries++;
        if (tries >= MAX_RETRIES) {
            return BS_ERR_FLASH;
        }
    }
    return BS_ERR_FULL;
}

static void note_written(uint8_t t, uint8_t type, const uint8_t rec[BS_RECORD_SIZE])
{
    if (type == REC_TYPE_STATE) {
        (void)bs_decode_record(rec, &g_state);
        g_state_sector = t;
    } else {
        (void)memcpy(g_cfg_rec, rec, BS_RECORD_SIZE);
        g_cfg.valid = true;
        g_cfg.seq = get32(&rec[0x04]);
        g_cfg.node_number = rec[0x09];
        g_cfg_sector = t;
        g_sec[t].has_cfg_copy = true;
        g_sec[(uint8_t)(1u - t)].has_cfg_copy = false;
    }
}

/* Carry-forward copies so that sector t holds the newest record of the
 * type we are not writing (invariant 3). */
static bs_err_t carry_forward(uint8_t t, uint8_t type)
{
    uint8_t copy[BS_RECORD_SIZE];
    bs_err_t err = BS_OK;

    if ((type == REC_TYPE_STATE) && g_cfg.valid && !g_sec[t].has_cfg_copy) {
        (void)memcpy(copy, g_cfg_rec, BS_RECORD_SIZE);
        err = write_into(t, copy);
        if (err == BS_OK) {
            note_written(t, REC_TYPE_CONFIG, copy);
        }
    } else if ((type == REC_TYPE_CONFIG) && g_state.valid && (g_state_sector != t)) {
        bs_encode_record(&g_state, g_state.last_event, g_state.last_reason, copy);
        err = write_into(t, copy);
        if (err == BS_OK) {
            note_written(t, REC_TYPE_STATE, copy);
        }
    } else {
        err = BS_OK;
    }
    return err;
}

static bs_err_t append(uint8_t rec[BS_RECORD_SIZE], uint8_t type)
{
    uint8_t t = active_sector();

    for (uint32_t attempt = 0u; attempt < 2u; attempt++) {
        bool usable = (t != NO_SECTOR) && g_sec[t].hdr_valid &&
                      (g_sec[t].next_idx < (uint16_t)TSN_BS_RECORDS_PER_SECTOR);
        if (!usable) {
            /* Compaction: erase the sector that does not hold the newest
             * STATE record; by construction it holds only older records
             * (SB-META-05). */
            t = (g_state_sector == NO_SECTOR)
                    ? ((g_cfg_sector == NO_SECTOR) ? 0u : (uint8_t)(1u - g_cfg_sector))
                    : (uint8_t)(1u - g_state_sector);
            if (start_sector(t) != BS_OK) {
                return BS_ERR_FLASH;
            }
        }
        bs_err_t err = carry_forward(t, type);
        if (err == BS_OK) {
            err = write_into(t, rec);
        }
        if (err == BS_OK) {
            note_written(t, type, rec);
            return BS_OK;
        }
        if (err != BS_ERR_FULL) {
            return err;
        }
        /* Ran out of room part way (skipped locations): compact once more. */
        g_sec[t].next_idx = (uint16_t)TSN_BS_RECORDS_PER_SECTOR;
    }
    return BS_ERR_FULL;
}

static bs_err_t append_state(const bs_state_t *st, uint8_t event, uint8_t reason)
{
    uint8_t rec[BS_RECORD_SIZE];
    bs_encode_record(st, event, reason, rec);
    return append(rec, REC_TYPE_STATE);
}

/* ---- public API ------------------------------------------------------- */

bs_err_t bs_init(const bs_flash_if_t *flash)
{
    if ((flash == NULL) || (flash->erase_sector == NULL) || (flash->program_words == NULL) ||
        (flash->read == NULL)) {
        return BS_ERR_ARG;
    }
    g_flash = flash;
    g_writes = 0u;
    return scan();
}

bs_err_t bs_read(bs_state_t *out)
{
    if ((g_flash == NULL) || (out == NULL)) {
        return BS_ERR_ARG;
    }
    *out = g_state;
    return BS_OK;
}

bs_err_t bs_get_config(bs_config_t *out)
{
    if ((g_flash == NULL) || (out == NULL)) {
        return BS_ERR_ARG;
    }
    *out = g_cfg;
    return BS_OK;
}

uint8_t bs_node_index(void)
{
    uint8_t idx = 0u;
    if (g_cfg.valid && (g_cfg.node_number >= 1u) && (g_cfg.node_number <= 8u)) {
        idx = (uint8_t)(g_cfg.node_number - 1u);
    }
    return idx;
}

void bs_get_stats(bs_stats_t *out)
{
    uint8_t a = active_sector();
    out->writes_since_init = g_writes;
    out->erase_count[0] = g_sec[0].erase_count;
    out->erase_count[1] = g_sec[1].erase_count;
    out->active_sector = a;
    out->free_records = (a == NO_SECTOR)
                            ? 0u
                            : (uint16_t)((uint16_t)TSN_BS_RECORDS_PER_SECTOR - g_sec[a].next_idx);
}

static uint8_t running_slot(const bs_state_t *st)
{
    return (st->trial_slot != TSN_SLOT_NONE) ? st->trial_slot : st->active_slot;
}

bs_err_t bs_mark_empty(uint8_t slot)
{
    bs_state_t next;
    if (g_flash == NULL) {
        return BS_ERR_ARG;
    }
    if (slot > TSN_SLOT_B) {
        return BS_ERR_ARG;
    }
    if (!g_state.valid || (slot == running_slot(&g_state))) {
        return BS_ERR_STATE;
    }
    if ((slot == g_state.active_slot) && (g_state.state[slot] == BS_ST_CONFIRMED)) {
        return BS_ERR_STATE; /* T10: never the active CONFIRMED slot */
    }
    if ((g_state.state[slot] == BS_ST_EMPTY) && is_blank(g_state.digest_prefix[slot], 8u)) {
        return BS_OK; /* already EMPTY: no write */
    }
    next = g_state;
    next.state[slot] = BS_ST_EMPTY;
    (void)memset(next.digest_prefix[slot], 0xFF, 8u);
    next.version[slot] = 0xFFFFFFFFu;
    return append_state(&next, BS_EV_ERASE, 0u);
}

bs_err_t bs_mark_pending(uint8_t slot, const uint8_t digest[32], uint32_t version)
{
    bs_state_t next;
    if ((g_flash == NULL) || (digest == NULL) || (slot > TSN_SLOT_B)) {
        return BS_ERR_ARG;
    }
    if (!g_state.valid || (slot == running_slot(&g_state)) ||
        (g_state.state[slot] != BS_ST_EMPTY)) {
        return BS_ERR_STATE;
    }
    next = g_state;
    next.state[slot] = BS_ST_PENDING;
    (void)memcpy(next.digest_prefix[slot], digest, 8u);
    next.version[slot] = version;
    return append_state(&next, BS_EV_INSTALL, 0u);
}

bs_err_t bs_confirm_current(void)
{
    bs_state_t next;
    if (g_flash == NULL) {
        return BS_ERR_ARG;
    }
    if (!g_state.valid || (g_state.trial_slot > TSN_SLOT_B) ||
        (g_state.state[g_state.trial_slot] != BS_ST_TRIAL)) {
        return BS_ERR_STATE;
    }
    if ((g_state.flags & BS_FLAG_CONFIRM_REQ) != 0u) {
        return BS_OK; /* already requested */
    }
    next = g_state;
    next.flags = (uint8_t)(next.flags | BS_FLAG_CONFIRM_REQ);
    return append_state(&next, BS_EV_CONFIRM_REQ, 0u);
}

bs_err_t bs_set_node_number(uint8_t node_number)
{
    uint8_t rec[BS_RECORD_SIZE];
    if ((g_flash == NULL) || (node_number < 1u) || (node_number > 8u)) {
        return BS_ERR_ARG;
    }
    if (g_cfg.valid && (g_cfg.node_number == node_number)) {
        return BS_OK;
    }
    encode_config(node_number, rec);
    return append(rec, REC_TYPE_CONFIG);
}

#if defined(TSN_BOOTLOADER)
bs_err_t bs_boot_transition(const bs_state_t *next, uint8_t event, uint8_t reason)
{
    bs_state_t st;
    if ((g_flash == NULL) || (next == NULL)) {
        return BS_ERR_ARG;
    }
    st = *next;
    st.boot_count = g_state.boot_count + 1u;
    return append_state(&st, event, reason);
}
#endif
