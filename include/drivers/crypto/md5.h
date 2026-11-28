/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * MD5 in software, a hash backend with HASH_MD5 alone
 * (src/drivers/crypto/md5.c, crypto.md 2). With
 * CONFIG_DRIVERS_CRYPTO_MD5.
 */

#ifndef INCLUDE_DRIVERS_CRYPTO_MD5_H
#define INCLUDE_DRIVERS_CRYPTO_MD5_H

/**
 * Registers the backend's hash. Called by the core, as every software
 * backend's set-up (crypto_sw_init(), crypto.md 2).
 *
 * @return PB_OK, or hash_add_ops()'s error: another backend has MD5
 */
int md5_pb_init(void);

#endif // INCLUDE_DRIVERS_CRYPTO_MD5_H
