/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The software crypto backends are the core's (crypto.md 2, D-086): set up
 * the same on every platform, right after plat_init(), each behind its
 * driver's option. The SoC's engine stays the platform's (platform.md 2.2).
 */

#include <pb/crypto.h>
#include <pb/pb.h>

#ifdef CONFIG_DRIVERS_CRYPTO_MBEDTLS
#include <drivers/crypto/mbedtls.h>
#endif

#ifdef CONFIG_DRIVERS_CRYPTO_MD5
#include <drivers/crypto/md5.h>
#endif

static enum crypto_sw_state state = CRYPTO_SW_NONE;

#if defined(CONFIG_DRIVERS_CRYPTO_MBEDTLS) || defined(CONFIG_DRIVERS_CRYPTO_MD5)
/* Command mode can start without a backend, so a failure isn't main()'s
 * reset: it is recorded, and the boot's preconditions refuse the boot
 * (platform.md 2.3). One backend that failed is the state, whatever the
 * others did */
static void record(const char *name, int rc)
{
    if (rc != PB_OK) {
        LOG_ERR("%s init failed (%i)", name, rc);
        state = CRYPTO_SW_FAILED;
    } else if (state == CRYPTO_SW_NONE) {
        state = CRYPTO_SW_OK;
    }
}
#endif

void crypto_sw_init(void)
{
    state = CRYPTO_SW_NONE;

#ifdef CONFIG_DRIVERS_CRYPTO_MBEDTLS
    record("Mbed TLS", mbedtls_pb_init());
#endif

#ifdef CONFIG_DRIVERS_CRYPTO_MD5
    record("MD5", md5_pb_init());
#endif
}

enum crypto_sw_state crypto_sw_state(void)
{
    return state;
}
