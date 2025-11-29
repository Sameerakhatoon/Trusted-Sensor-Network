/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The two UDS links of the bootloader (ADR-09): ISO-TP on CAN1 and the
 * COBS-framed USART2. links_poll() moves bytes and frames and hands every
 * complete UDS request to the callback with the link it came from.
 */
#ifndef TSN_LINKS_H
#define TSN_LINKS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "uds_server.h"

typedef void (*links_req_cb_t)(const uint8_t *req, size_t len, uds_link_t link, bool functional,
                               void *ctx);

void links_init(uint8_t node_index, links_req_cb_t cb, void *ctx);
void links_poll(void);
int  links_send(uds_link_t link, const uint8_t *d, size_t n);
void links_log(const char *s);
void links_banner(const uint8_t *d, size_t n);
bool links_tx_idle(void);
uint32_t links_isotp_overruns(void);
uint32_t links_cobs_discards(void);

#endif /* TSN_LINKS_H */
