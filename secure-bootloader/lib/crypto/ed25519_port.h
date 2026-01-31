/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Ed25519 (RFC 8032) signature check through Monocypher 4.0.2's optional
 * Ed25519 module, which uses SHA-512 as the RFC requires. Returns a
 * fault-injection hardened value: FIH_SUCCESS or FIH_FAILURE, never 0/1.
 */
#ifndef TSN_ED25519_PORT_H
#define TSN_ED25519_PORT_H

#include <stddef.h>
#include <stdint.h>

#include "fih.h"

uint32_t ed25519_verify(const uint8_t sig[64], const uint8_t pk[32], const uint8_t *msg,
                        size_t len);

#endif /* TSN_ED25519_PORT_H */
