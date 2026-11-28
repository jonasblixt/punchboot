/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The software MD5 (src/drivers/crypto/md5.c, crypto.md 2 and 5), through
 * the crypto API as the device's UUID reaches it: RFC 1321's test suite,
 * every length around its blocks against Mbed TLS's MD5, and the hash
 * tests of the backends' conformance suite (conformance/crypto_conformance.h).
 * The suite's other tests take a backend with SHA-256 and signatures, which
 * this one doesn't have: what they ask of a hash is asked here for MD5.
 *
 * The device's UUID is an MD5 and never changes (system.md 5.5): a build
 * that takes this backend for Mbed TLS's must get the same digests.
 */

#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include <cmocka.h>

#include "conformance/crypto_conformance.h"
#include <drivers/crypto/md5.h>
#include <mbedtls/md5.h>
#include <pb/crypto.h>
#include <pb/pb.h>
#include <string.h>

static int group_setup(void **state)
{
    (void)state;

    if (md5_pb_init() != PB_OK)
        return -1;

    crypto_conformance_hashes = HASH_MD5;
    crypto_conformance_curves = 0;
    return 0;
}

static void md5_of(const void *message, size_t length, size_t first, uint8_t digest[16])
{
    const uint8_t *p = message;

    assert_int_equal(hash_init(HASH_MD5), PB_OK);
    assert_int_equal(hash_update(p, first), PB_OK);
    assert_int_equal(hash_update(p + first, length - first), PB_OK);
    assert_int_equal(hash_final(digest, 16), PB_OK);
}

/* RFC 1321 A.5, the test suite and its digests */
static void test_rfc_1321_test_suite(void **state)
{
    static const struct {
        const char *message;
        uint8_t digest[16];
    } suite[] = {
        { "",
          { 0xd4,
            0x1d,
            0x8c,
            0xd9,
            0x8f,
            0x00,
            0xb2,
            0x04,
            0xe9,
            0x80,
            0x09,
            0x98,
            0xec,
            0xf8,
            0x42,
            0x7e } },
        { "a",
          { 0x0c,
            0xc1,
            0x75,
            0xb9,
            0xc0,
            0xf1,
            0xb6,
            0xa8,
            0x31,
            0xc3,
            0x99,
            0xe2,
            0x69,
            0x77,
            0x26,
            0x61 } },
        { "abc",
          { 0x90,
            0x01,
            0x50,
            0x98,
            0x3c,
            0xd2,
            0x4f,
            0xb0,
            0xd6,
            0x96,
            0x3f,
            0x7d,
            0x28,
            0xe1,
            0x7f,
            0x72 } },
        { "message digest",
          { 0xf9,
            0x6b,
            0x69,
            0x7d,
            0x7c,
            0xb7,
            0x93,
            0x8d,
            0x52,
            0x5a,
            0x2f,
            0x31,
            0xaa,
            0xf1,
            0x61,
            0xd0 } },
        { "abcdefghijklmnopqrstuvwxyz",
          { 0xc3,
            0xfc,
            0xd3,
            0xd7,
            0x61,
            0x92,
            0xe4,
            0x00,
            0x7d,
            0xfb,
            0x49,
            0x6c,
            0xca,
            0x67,
            0xe1,
            0x3b } },
        { "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789",
          { 0xd1,
            0x74,
            0xab,
            0x98,
            0xd2,
            0x77,
            0xd9,
            0xf5,
            0xa5,
            0x61,
            0x1c,
            0x2c,
            0x9f,
            0x41,
            0x9d,
            0x9f } },
        { "1234567890123456789012345678901234567890"
          "1234567890123456789012345678901234567890",
          { 0x57,
            0xed,
            0xf4,
            0xa2,
            0x2b,
            0xe3,
            0xc9,
            0x55,
            0xac,
            0x49,
            0xda,
            0x2e,
            0x21,
            0x07,
            0xb6,
            0x7a } },
    };

    (void)state;

    for (size_t i = 0; i < ARRAY_SIZE(suite); i++) {
        uint8_t digest[16];

        md5_of(suite[i].message, strlen(suite[i].message), 0, digest);
        assert_memory_equal(digest, suite[i].digest, 16);
    }
}

/* Every length from none to past four blocks, in one update and split at
 * every place: the digest is Mbed TLS's. The padding has a case of its own
 * at 55, 56, 63 and 64 bytes into a block */
static void test_every_length_and_split_is_mbedtls(void **state)
{
    static uint8_t message[4 * 64 + 9];
    uint8_t expected[16];
    uint8_t digest[16];

    (void)state;

    for (size_t i = 0; i < sizeof(message); i++)
        message[i] = (uint8_t)(i * 151 + 7);

    for (size_t length = 0; length <= sizeof(message); length++) {
        assert_int_equal(mbedtls_md5(message, length, expected), 0);

        for (size_t first = 0; first <= length; first++) {
            md5_of(message, length, first, digest);
            assert_memory_equal(digest, expected, 16);
        }
    }
}

/* A message of many blocks in pieces that fit no block, and a start that
 * isn't word aligned */
static void test_a_long_message_in_odd_pieces(void **state)
{
    static uint8_t message[100003 + 1];
    uint8_t expected[16];
    uint8_t digest[16];
    const uint8_t *p = &message[1];
    size_t left = sizeof(message) - 1;

    (void)state;

    for (size_t i = 0; i < sizeof(message); i++)
        message[i] = (uint8_t)(i ^ (i >> 8) ^ (i >> 16));

    assert_int_equal(mbedtls_md5(p, left, expected), 0);
    assert_int_equal(hash_init(HASH_MD5), PB_OK);

    for (size_t piece = 1; left != 0; piece = piece * 3 % 977 + 1) {
        size_t n = MIN(piece, left);

        assert_int_equal(hash_update(p, n), PB_OK);
        p += n;
        left -= n;
    }

    assert_int_equal(hash_final(digest, 16), PB_OK);
    assert_memory_equal(digest, expected, 16);
}

/* A hash that was given up leaves nothing in the next one */
static void test_a_new_hash_starts_clean(void **state)
{
    static const char left[] = "left behind, more than a block of it: 0123456789"
                               "0123456789012345678901234567890123456789";
    uint8_t expected[16];
    uint8_t digest[16];

    (void)state;

    assert_true(sizeof(left) - 1 > 64);
    assert_int_equal(hash_init(HASH_MD5), PB_OK);
    assert_int_equal(hash_update(left, sizeof(left) - 1), PB_OK);

    assert_int_equal(mbedtls_md5((const unsigned char *)"abc", 3, expected), 0);
    md5_of("abc", 3, 1, digest);
    assert_memory_equal(digest, expected, 16);
}

/* crypto.md 2, 3.1: the backend has MD5 alone. Another algorithm is
 * -PB_ERR_NOT_SUPPORTED and opens no context */
static void test_only_md5(void **state)
{
    static const hash_t others[] = { HASH_MD5_BROKEN, HASH_SHA256, HASH_SHA384, HASH_SHA512 };
    uint8_t digest[CRYPTO_MD_MAX_SZ];

    (void)state;

    for (size_t i = 0; i < ARRAY_SIZE(others); i++) {
        assert_int_equal(hash_init(others[i]), -PB_ERR_NOT_SUPPORTED);
        assert_int_equal(hash_update("abc", 3), -PB_ERR_STATE);
        assert_int_equal(hash_final(digest, sizeof(digest)), -PB_ERR_STATE);
    }
}

/* crypto.md 3: a call without a context is -PB_ERR_STATE, also after a
 * final, which closes it */
static void test_no_context_after_a_final(void **state)
{
    uint8_t digest[16];

    (void)state;

    md5_of("abc", 3, 0, digest);
    assert_int_equal(hash_update("abc", 3), -PB_ERR_STATE);
    assert_int_equal(hash_final(digest, sizeof(digest)), -PB_ERR_STATE);
}

/* crypto.md 2: an algorithm has one backend. A second registration of MD5
 * is refused, which is what a build with two of them would get */
static void test_md5_is_registered_once(void **state)
{
    (void)state;

    assert_int_not_equal(md5_pb_init(), PB_OK);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_rfc_1321_test_suite),
        cmocka_unit_test(test_every_length_and_split_is_mbedtls),
        cmocka_unit_test(test_a_long_message_in_odd_pieces),
        cmocka_unit_test(test_a_new_hash_starts_clean),
        cmocka_unit_test(test_only_md5),
        cmocka_unit_test(test_no_context_after_a_final),
        cmocka_unit_test(test_md5_is_registered_once),
        /* The suite's tests of a hash, for the algorithms the backend has */
        cmocka_unit_test(crypto_3_known_answers),
        cmocka_unit_test(crypto_3_every_split),
        cmocka_unit_test(crypto_3_5_final_writes_its_room),
    };

    return cmocka_run_group_tests(tests, group_setup, NULL);
}
