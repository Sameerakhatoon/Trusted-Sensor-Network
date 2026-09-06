/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Types of the table-driven CAN decoder (GW-TEL-01). The tables themselves
 * are generated into gen/can_table.c from repo 3's can_ids.yaml by
 * gen/gen_can_table.py; never edit the generated file.
 */
#ifndef GW_CAN_TABLE_H
#define GW_CAN_TABLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum sig_order { SIG_INTEL = 0, SIG_MOTOROLA = 1 };

struct can_signal {
	const char *name;
	uint16_t start_bit; /* DBC convention for the byte order */
	uint8_t length;	    /* 1..32 */
	enum sig_order order;
	bool is_signed;
	double scale;
	double offset;
	const char *unit;
	uint16_t signal_id; /* stable id used in the store */
	bool has_na;	    /* the contract reserves a "not available" value */
	int64_t na_raw;	    /* that raw value (all ones, or the signed maximum) */
};

struct can_msg_def {
	const char *name;
	uint32_t base_id; /* per-node frames: id = base_id + node number */
	bool per_node;
	bool from_node; /* sent by nodes (decoded) or by the gateway */
	uint8_t dlc;
	uint16_t period_ms; /* 0 = event-driven */
	bool e2e;	    /* byte 6: status << 4 | counter, byte 7: CRC-8 */
	const struct can_signal *signals;
	size_t n_signals;
};

/* E2E profile from the contract (ADR-008 in repo 3). */
struct can_e2e_profile {
	uint8_t counter_bits;
	uint8_t crc_poly;
	uint8_t crc_init;
	uint8_t crc_xorout;
	uint8_t status_byte;
	uint8_t crc_byte;
};

/* UDS addressing and timing from the same contract. */
struct can_uds_contract {
	uint32_t functional_id;
	uint32_t phys_req_base;
	uint32_t phys_resp_base;
	uint8_t isotp_padding;
	uint16_t p2_ms;
	uint16_t p2star_ms;
	uint16_t isotp_max_len;
};

extern const struct can_msg_def can_msgs[];
extern const size_t can_n_msgs;
extern const struct can_e2e_profile can_e2e;
extern const struct can_uds_contract can_uds;
extern const uint8_t can_node_min;
extern const uint8_t can_node_max;
extern const unsigned int can_contract_version;

/* Find the definition for an identifier; *node gets the node number for
 * per-node frames and 0 otherwise. NULL if the identifier is unknown. */
const struct can_msg_def *can_table_lookup(uint32_t can_id, uint8_t *node);

#endif /* GW_CAN_TABLE_H */
