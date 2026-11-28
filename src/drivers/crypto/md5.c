/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * MD5 in software, as a hash backend with HASH_MD5 alone (crypto.md 2, 5):
 * for a build whose engine has no MD5 and that needs no other software
 * crypto. The device's UUID is computed with MD5 (platform.md 3.7), and
 * nothing else uses it: this is no security use.
 *
 * Written from RFC 1321, for small code and not for speed: one loop over
 * the 64 steps, the four rounds told apart inside it.
 */

#include <drivers/crypto/md5.h>
#include <pb/crypto.h>
#include <pb/pb.h>
#include <string.h>

#define MD5_BLOCK  64
#define MD5_DIGEST 16

static struct {
    uint32_t state[4];
    uint64_t length; /* The message's bytes so far */
    uint8_t block[MD5_BLOCK]; /* The bytes that don't fill a block yet */
} md5;

/* RFC 1321 3.4: T[i] is the integer part of 2^32 * abs(sin(i + 1)) */
static const uint32_t md5_t[64] = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
    0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
    0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
    0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
    0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
    0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
};

/* The rotations of each round's four steps, which repeat four times */
static const uint8_t md5_s[4][4] = {
    { 7, 12, 17, 22 },
    { 5, 9, 14, 20 },
    { 4, 11, 16, 23 },
    { 6, 10, 15, 21 },
};

static uint32_t rol32(uint32_t x, unsigned int n)
{
    return (x << n) | (x >> (32 - n));
}

/* One block of 64 bytes into the state (RFC 1321 3.4) */
static void md5_transform(const uint8_t *p)
{
    uint32_t x[16];
    uint32_t a = md5.state[0];
    uint32_t b = md5.state[1];
    uint32_t c = md5.state[2];
    uint32_t d = md5.state[3];

    /* The block's words, little-endian */
    for (unsigned int i = 0; i < 16; i++) {
        x[i] = (uint32_t)p[4 * i] | ((uint32_t)p[4 * i + 1] << 8) | ((uint32_t)p[4 * i + 2] << 16) |
               ((uint32_t)p[4 * i + 3] << 24);
    }

    for (unsigned int i = 0; i < 64; i++) {
        uint32_t f;
        unsigned int k;
        uint32_t t;

        switch (i / 16) {
        case 0: /* F(b, c, d), the words in order */
            f = (b & c) | (~b & d);
            k = i;
            break;
        case 1: /* G(b, c, d) */
            f = (b & d) | (c & ~d);
            k = (5 * i + 1) % 16;
            break;
        case 2: /* H(b, c, d) */
            f = b ^ c ^ d;
            k = (3 * i + 5) % 16;
            break;
        default: /* I(b, c, d) */
            f = c ^ (b | ~d);
            k = (7 * i) % 16;
            break;
        }

        t = d;
        d = c;
        c = b;
        b += rol32(a + f + x[k] + md5_t[i], md5_s[i / 16][i % 4]);
        a = t;
    }

    md5.state[0] += a;
    md5.state[1] += b;
    md5.state[2] += c;
    md5.state[3] += d;
}

static int md5_init(hash_t alg)
{
    if (alg != HASH_MD5)
        return -PB_ERR_NOT_SUPPORTED;

    /* RFC 1321 3.3 */
    md5.state[0] = 0x67452301;
    md5.state[1] = 0xefcdab89;
    md5.state[2] = 0x98badcfe;
    md5.state[3] = 0x10325476;
    md5.length = 0;
    return PB_OK;
}

static int md5_update(const void *buf, size_t length)
{
    const uint8_t *p = buf;
    size_t fill = (size_t)(md5.length % MD5_BLOCK);

    md5.length += length;

    /* Fill the block that was begun, first */
    if (fill != 0) {
        size_t n = MIN(MD5_BLOCK - fill, length);

        memcpy(&md5.block[fill], p, n);
        p += n;
        length -= n;

        if (fill + n < MD5_BLOCK)
            return PB_OK;

        md5_transform(md5.block);
    }

    for (; length >= MD5_BLOCK; p += MD5_BLOCK, length -= MD5_BLOCK)
        md5_transform(p);

    if (length != 0)
        memcpy(md5.block, p, length);

    return PB_OK;
}

static int md5_final(uint8_t *digest_out, size_t length)
{
    uint64_t bits = md5.length * 8;
    size_t fill = (size_t)(md5.length % MD5_BLOCK);

    if (length < MD5_DIGEST)
        return -PB_ERR_BUF_TOO_SMALL;

    /* RFC 1321 3.1, 3.2: a 1 bit, zeros up to 56 bytes of a block, then the
     * message's length in bits, 64 bits little-endian */
    md5.block[fill++] = 0x80;

    if (fill > MD5_BLOCK - 8) {
        memset(&md5.block[fill], 0, MD5_BLOCK - fill);
        md5_transform(md5.block);
        fill = 0;
    }

    memset(&md5.block[fill], 0, MD5_BLOCK - 8 - fill);

    for (unsigned int i = 0; i < 8; i++)
        md5.block[MD5_BLOCK - 8 + i] = (uint8_t)(bits >> (8 * i));

    md5_transform(md5.block);

    /* RFC 1321 3.5: the state's words, little-endian */
    for (unsigned int i = 0; i < MD5_DIGEST; i++)
        digest_out[i] = (uint8_t)(md5.state[i / 4] >> (8 * (i % 4)));

    return PB_OK;
}

int md5_pb_init(void)
{
    static const struct hash_ops md5_ops = {
        .name = "md5",
        .alg_bits = HASH_MD5,
        .init = md5_init,
        .update = md5_update,
        .final = md5_final,
    };

    return hash_add_ops(&md5_ops);
}
