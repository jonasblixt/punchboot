/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The core's software crypto backends (src/crypto_sw.c, crypto.md 2, D-086),
 * with a fake Mbed TLS and a fake MD5. Built three times: with
 * CONFIG_DRIVERS_CRYPTO_MBEDTLS, as the host's configuration has it;
 * without (test_crypto_sw_no_mbedtls); and with CONFIG_DRIVERS_CRYPTO_MD5
 * beside it (test_crypto_sw_md5).
 */

#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include <cmocka.h>

#include <pb/crypto.h>
#include <pb/pb.h>

static int mbedtls_rc;
static unsigned int mbedtls_inits;

int mbedtls_pb_init(void)
{
    mbedtls_inits++;
    return mbedtls_rc;
}

static int md5_rc;
static unsigned int md5_inits;

int md5_pb_init(void);

int md5_pb_init(void)
{
    md5_inits++;
    return md5_rc;
}

/* Before the set up nothing is: the boot's preconditions read none */
static void test_none_before_the_init(void **state)
{
    (void)state;

    assert_int_equal(crypto_sw_state(), CRYPTO_SW_NONE);
}

/* With the option Mbed TLS is set up once per call, and its result is the
 * state; without it nothing is, and the state stays none */
static void test_init(void **state)
{
    (void)state;

    mbedtls_rc = -PB_ERR_MEM;
    crypto_sw_init();
#ifdef CONFIG_DRIVERS_CRYPTO_MBEDTLS
    assert_int_equal(mbedtls_inits, 1);
    assert_int_equal(crypto_sw_state(), CRYPTO_SW_FAILED);
#else
    assert_int_equal(mbedtls_inits, 0);
    assert_int_equal(crypto_sw_state(), CRYPTO_SW_NONE);
#endif

    mbedtls_rc = PB_OK;
    crypto_sw_init();
#ifdef CONFIG_DRIVERS_CRYPTO_MBEDTLS
    assert_int_equal(mbedtls_inits, 2);
    assert_int_equal(crypto_sw_state(), CRYPTO_SW_OK);
#else
    assert_int_equal(mbedtls_inits, 0);
    assert_int_equal(crypto_sw_state(), CRYPTO_SW_NONE);
#endif
}

/* Each backend the build has is set up at every call, and one that failed
 * is the state, whatever the other did */
static void test_two_backends(void **state)
{
    (void)state;

#if defined(CONFIG_DRIVERS_CRYPTO_MBEDTLS) && defined(CONFIG_DRIVERS_CRYPTO_MD5)
    static const struct {
        int mbedtls;
        int md5;
        enum crypto_sw_state state;
    } cases[] = {
        { PB_OK, PB_OK, CRYPTO_SW_OK },           { -PB_ERR_MEM, PB_OK, CRYPTO_SW_FAILED },
        { PB_OK, -PB_ERR_MEM, CRYPTO_SW_FAILED }, { -PB_ERR_MEM, -PB_ERR_MEM, CRYPTO_SW_FAILED },
        { PB_OK, PB_OK, CRYPTO_SW_OK },
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        unsigned int mbedtls_before = mbedtls_inits;
        unsigned int md5_before = md5_inits;

        mbedtls_rc = cases[i].mbedtls;
        md5_rc = cases[i].md5;
        crypto_sw_init();
        assert_int_equal(mbedtls_inits, mbedtls_before + 1);
        assert_int_equal(md5_inits, md5_before + 1);
        assert_int_equal(crypto_sw_state(), cases[i].state);
    }
#else
    /* Without the MD5 backend it is never set up */
    md5_rc = -PB_ERR_MEM;
    mbedtls_rc = PB_OK;
    crypto_sw_init();
    assert_int_equal(md5_inits, 0);
#endif
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_none_before_the_init),
        cmocka_unit_test(test_init),
        cmocka_unit_test(test_two_backends),
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
