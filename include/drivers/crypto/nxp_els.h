/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * NXP's EdgeLock Secure Subsystem (ELS, S50), as on the MCX N (SRM Rev. 7,
 * chapter 13): a crypto backend (crypto.md) with its HASH command for
 * SHA-256, -384 and -512 (CONFIG_DRIVERS_NXP_ELS_HASH) and its ECVFY
 * command for ECDSA on P-256 (CONFIG_DRIVERS_NXP_ELS_ECDSA). The other
 * curves are another backend's.
 *
 * The engine reads the message, the digest, the signature and the key by
 * DMA, from memory its bus master reaches, and writes the hash state and
 * the recomputed r to the driver's own buffers. A message buffer that isn't
 * 32-bit aligned is hashed through the driver's block buffer.
 *
 * The keys the ROM leaves in the ELS keystore stay (SRM 9.9): the driver
 * enables ELS when it is off, which doesn't clear the keystore, and never
 * resets it. After an error it leaves the error state with ERR_CLR; an
 * error of level 2 (a fault, an integrity error) has deleted the keys
 * already (SRM 13.4.13).
 *
 * The longest time per unit (drivers.md 3): each command is waited for with
 * a bound of NXP_ELS_TIMEOUT_us, the engine's start too. A hash update is
 * one command for the whole blocks it is given. A verification is one
 * command.
 *
 * What it leaves at the jump (crypto.md 6): no command running, ELS
 * enabled, its keystore as the ROM left it.
 */

#ifndef INCLUDE_DRIVERS_CRYPTO_NXP_ELS_H
#define INCLUDE_DRIVERS_CRYPTO_NXP_ELS_H

#include <stdint.h>

/**
 * Enables ELS, waits for its start-up and registers its algorithms
 *
 * @param[in] base The ELS's registers
 *
 * @return PB_OK,
 *        -PB_ERR_TIMEOUT when ELS stays busy,
 *        -PB_ERR_IO when it stays in its error state,
 *         or hash_add_ops()'s and dsa_add_ops()'s error: then nothing of
 *         the driver's is registered
 */
int nxp_els_init(uintptr_t base);

#endif
