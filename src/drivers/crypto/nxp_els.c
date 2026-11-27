/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * NXP ELS (include/drivers/crypto/nxp_els.h). A command, SRM Rev. 7 13.4.1
 * and 13.4.2: wait until ELS isn't busy, clear its errors, set the
 * command's registers and CMDCFG0, start it with CTRL, wait until it isn't
 * busy, read its result.
 *
 * Endianness (SRM 13.4.3): CTRL BYTE_ORDER is 1 (bytes big endian), and
 * with ECVFY's REVF the 32-bit words are big endian too, so that a message,
 * a digest, r, s and the key's x and y are the byte strings the standards
 * write. HASH reads its message with big endian blocks and words.
 */

#include <drivers/crypto/nxp_els.h>
#include <pb/crypto.h>
#include <pb/delay.h>
#include <pb/der_helpers.h>
#include <pb/errors.h>
#include <pb/mmio.h>
#include <pb/pb.h>
#include <string.h>

#define ELS_STATUS          0x00
#define ELS_CTRL            0x04
#define ELS_CMDCFG0         0x08
#define ELS_DMA_SRC0        0x20
#define ELS_DMA_SRC0_LEN    0x24
#define ELS_DMA_SRC1        0x28
#define ELS_DMA_RES0        0x38
#define ELS_DMA_RES0_LEN    0x3c
#define ELS_INT_STATUS_CLR  0x44
#define ELS_ERR_STATUS      0x4c
#define ELS_ERR_STATUS_CLR  0x50
#define ELS_VERSION         0x54

#define STATUS_BUSY         BIT(0)
#define STATUS_ERR          BIT(2)
#define STATUS_VFY(x)       (((x) >> 4) & 0x3)
#define VFY_FAILED          1
#define VFY_PASSED          2

#define CTRL_EN             BIT(0)
#define CTRL_START          BIT(1)
#define CTRL_CMD(x)         (((x) & 0x1f) << 3)
#define CTRL_BYTE_ORDER_BIG BIT(8)

#define ERR_CLR             BIT(0)
#define INT_CLR             BIT(0)

#define CMD_ECVFY           5
#define CMD_HASH            20

/* HASH's CMDCFG0 (SRM Table 267) */
#define HASH_HASHINI        BIT(2)
#define HASH_HASHLD         BIT(3)
#define HASH_MD(x)          (((x) & 0x3) << 4)
#define HASH_MD_SHA256      0
#define HASH_MD_SHA384      2
#define HASH_MD_SHA512      3
#define HASH_HASHOE         BIT(6)

/* ECVFY's CMDCFG0 (SRM Table 238): a digest (ECHASHCHL 0), big endian
 * words, the key from memory */
#define ECVFY_REVF          BIT(4)
#define ECVFY_EXTKEY        BIT(13)

/*
 * The bound on a command and on ELS's start-up (drivers.md 3). A command is
 * at most one update's whole blocks, a chunk of the boot's load (4 KiB and
 * up), or one verification; the SRM gives no times. A bound, not a
 * measurement: the board's log has the measured times.
 */
#define NXP_ELS_TIMEOUT_us  (1000 * 1000)

#define SHA_MAX_BLOCK       128
#define SHA_MAX_STATE       64

static uintptr_t base;
static bool els_ready;

static struct {
    bool open;
    bool failed; /* An error: no digest at the final */
    bool started; /* The state is in hash_state, HASHLD */
    uint32_t md;
    size_t block;
    size_t digest_len;
    uint64_t total;
    size_t tail_len;
} ctx;

/* What the engine reads and writes, word aligned. The message's last
 * blocks and their padding fit two blocks */
static uint8_t hash_tail[SHA_MAX_BLOCK] __aligned(4);
static uint8_t hash_pad[2 * SHA_MAX_BLOCK] __aligned(4);
static uint8_t hash_state[SHA_MAX_STATE] __aligned(4);

/* ECVFY: r || s || x || y, the digest, the r it computes */
static uint8_t vfy_in[4 * 32] __aligned(4);
static uint8_t vfy_md[32] __aligned(4);
static uint8_t vfy_r[32] __aligned(4);

static uint32_t els_read(unsigned int reg)
{
    return mmio_read_32(base + reg);
}

static void els_write(unsigned int reg, uint32_t value)
{
    mmio_write_32(base + reg, value);
}

/* Until ELS isn't busy, then its error: an error leaves the error state at
 * once, so that the next command starts (SRM 13.4.13) */
static int els_wait(const char *what)
{
    struct pb_timeout to;
    uint32_t err;

    pb_timeout_init_us(&to, NXP_ELS_TIMEOUT_us);

    while (els_read(ELS_STATUS) & STATUS_BUSY) {
        if (pb_timeout_has_expired(&to)) {
            LOG_ERR("Timeout, %s", what);
            return -PB_ERR_TIMEOUT;
        }
    }

    err = els_read(ELS_ERR_STATUS);

    if ((els_read(ELS_STATUS) & STATUS_ERR) || err != 0) {
        LOG_ERR("%s: ERR_STATUS 0x%x", what, err);
        els_write(ELS_ERR_STATUS_CLR, ERR_CLR);
        return -PB_ERR_IO;
    }

    return PB_OK;
}

static int els_run(unsigned int cmd, uint32_t cmdcfg0, const char *what)
{
    int rc;

    /* From an idle engine, without an error of before */
    rc = els_wait("idle");

    if (rc != PB_OK)
        return rc;

    els_write(ELS_CMDCFG0, cmdcfg0);
    els_write(ELS_CTRL, CTRL_EN | CTRL_BYTE_ORDER_BIG | CTRL_CMD(cmd) | CTRL_START);

    return els_wait(what);
}

#ifdef CONFIG_DRIVERS_NXP_ELS_HASH
/* 'length' bytes of whole blocks from 'msg', word aligned */
static int hash_blocks(const void *msg, size_t length)
{
    uint32_t cfg = HASH_MD(ctx.md) | HASH_HASHOE | (ctx.started ? HASH_HASHLD : HASH_HASHINI);
    int rc;

    els_write(ELS_DMA_SRC0, (uint32_t)(uintptr_t)msg);
    els_write(ELS_DMA_SRC0_LEN, (uint32_t)length);
    els_write(ELS_DMA_SRC1, (uint32_t)(uintptr_t)hash_state);
    els_write(ELS_DMA_RES0, (uint32_t)(uintptr_t)hash_state);
    els_write(ELS_DMA_RES0_LEN, SHA_MAX_STATE);

    rc = els_run(CMD_HASH, cfg, "HASH");

    if (rc != PB_OK) {
        ctx.failed = true;
        return rc;
    }

    ctx.started = true;
    return PB_OK;
}

static int els_hash_init(hash_t alg)
{
    memset(&ctx, 0, sizeof(ctx));

    if (!els_ready)
        return -PB_ERR_STATE;

    switch (alg) {
    case HASH_SHA256:
        ctx.md = HASH_MD_SHA256;
        ctx.block = 64;
        ctx.digest_len = 32;
        break;
    case HASH_SHA384:
        ctx.md = HASH_MD_SHA384;
        ctx.block = 128;
        ctx.digest_len = 48;
        break;
    case HASH_SHA512:
        ctx.md = HASH_MD_SHA512;
        ctx.block = 128;
        ctx.digest_len = 64;
        break;
    default:
        return -PB_ERR_NOT_SUPPORTED;
    }

    ctx.open = true;
    return PB_OK;
}

static int els_hash_update(const void *buf, size_t length)
{
    const uint8_t *p = buf;
    int rc;

    if (!ctx.open)
        return -PB_ERR_STATE;
    if (ctx.failed)
        return -PB_ERR_IO;

    ctx.total += length;

    /* A block begun by an earlier update first */
    if (ctx.tail_len > 0) {
        size_t n = ctx.block - ctx.tail_len;

        if (n > length)
            n = length;

        memcpy(hash_tail + ctx.tail_len, p, n);
        ctx.tail_len += n;
        p += n;
        length -= n;

        if (ctx.tail_len < ctx.block)
            return PB_OK;

        rc = hash_blocks(hash_tail, ctx.block);

        if (rc != PB_OK)
            return rc;

        ctx.tail_len = 0;
    }

    /* The whole blocks where they are, the engine reads them; a buffer that
     * isn't word aligned through the block buffer */
    if (((uintptr_t)p & 3) == 0) {
        size_t whole = length - (length % ctx.block);

        if (whole > 0) {
            rc = hash_blocks(p, whole);

            if (rc != PB_OK)
                return rc;

            p += whole;
            length -= whole;
        }
    } else {
        while (length >= ctx.block) {
            memcpy(hash_tail, p, ctx.block);
            rc = hash_blocks(hash_tail, ctx.block);

            if (rc != PB_OK)
                return rc;

            p += ctx.block;
            length -= ctx.block;
        }
    }

    memcpy(hash_tail, p, length);
    ctx.tail_len = length;
    return PB_OK;
}

/* FIPS 180-4 5.1: 0x80, zeros, the length in bits big endian, 8 bytes for
 * the 64-byte block and 16 for the 128-byte one */
static int els_hash_final(uint8_t *digest_out, size_t length)
{
    size_t len_bytes = (ctx.block == 64) ? 8 : 16;
    size_t padded;
    uint64_t bits;
    int rc;

    if (!ctx.open)
        return -PB_ERR_STATE;

    ctx.open = false;

    if (ctx.failed)
        return -PB_ERR_IO;
    if (length < ctx.digest_len)
        return -PB_ERR_BUF_TOO_SMALL;

    padded = ctx.tail_len + 1 + len_bytes;
    padded = (padded + ctx.block - 1) / ctx.block * ctx.block;

    memset(hash_pad, 0, sizeof(hash_pad));
    memcpy(hash_pad, hash_tail, ctx.tail_len);
    hash_pad[ctx.tail_len] = 0x80;

    bits = ctx.total * 8;
    for (unsigned int i = 0; i < 8; i++)
        hash_pad[padded - 1 - i] = (uint8_t)(bits >> (8 * i));

    rc = hash_blocks(hash_pad, padded);

    if (rc != PB_OK)
        return rc;

    /* The state is the digest after the last block, copied to the user
     * (crypto.md 3.5) */
    memcpy(digest_out, hash_state, ctx.digest_len);
    return PB_OK;
}
#endif

#ifdef CONFIG_DRIVERS_NXP_ELS_ECDSA
static int els_ecdsa_verify(const uint8_t *der_signature,
                            size_t sig_length,
                            const uint8_t *der_key,
                            size_t key_length,
                            hash_t md_alg,
                            uint8_t *md,
                            size_t md_length,
                            bool *verified)
{
    dsa_t key_kind;
    uint32_t vfy;
    int rc;

    (void)md_alg;
    *verified = false;

    if (!els_ready)
        return -PB_ERR_STATE;

    memset(vfy_in, 0, sizeof(vfy_in));

    rc = der_ec_public_key_data(der_key, key_length, vfy_in + 64, 64, &key_kind);

    /* A curve no backend has, or a key that can't be parsed (crypto.md 4) */
    if (rc == -PB_ERR_NOT_IMPLEMENTED)
        return -PB_ERR_NOT_SUPPORTED;
    if (rc != PB_OK)
        return -PB_ERR_ASN1;
    if (key_kind != DSA_EC_SECP256r1)
        return -PB_ERR_NOT_SUPPORTED;

    rc = der_ecsig_to_rs(der_signature, sig_length, vfy_in, vfy_in + 32, 32);

    /* An r or s larger than the curve's order is no valid signature for this
     * key, as the software backend answers it (crypto.md 4) */
    if (rc == -PB_ERR_BUF_TOO_SMALL)
        return -PB_ERR_SIGNATURE;
    if (rc != PB_OK)
        return rc;

    /* The digest's leftmost 256 bits (FIPS 186-4 6.4) */
    if (md_length < sizeof(vfy_md))
        return -PB_ERR_PARAM;

    memcpy(vfy_md, md, sizeof(vfy_md));

    /* Nothing of an earlier verification: the r it computes is compared */
    memset(vfy_r, 0, sizeof(vfy_r));

    els_write(ELS_DMA_SRC0, (uint32_t)(uintptr_t)vfy_md);
    els_write(ELS_DMA_SRC1, (uint32_t)(uintptr_t)vfy_in);
    els_write(ELS_DMA_RES0, (uint32_t)(uintptr_t)vfy_r);

    rc = els_run(CMD_ECVFY, ECVFY_REVF | ECVFY_EXTKEY, "ECVFY");

    if (rc != PB_OK)
        return rc;

    vfy = STATUS_VFY(els_read(ELS_STATUS));

    /* Both the engine's verdict and its r: the r of the signature is
     * recomputed only by this verification (SRM Table 238) */
    if (vfy == VFY_PASSED && memcmp(vfy_r, vfy_in, sizeof(vfy_r)) == 0) {
        *verified = true;
        return PB_OK;
    }

    if (vfy == VFY_PASSED || vfy == VFY_FAILED)
        return -PB_ERR_SIGNATURE;

    LOG_ERR("ECVFY: no verdict (%u)", vfy);
    return -PB_ERR_IO;
}
#endif

int nxp_els_init(uintptr_t els_base)
{
    struct pb_timeout to;
    int rc;

    base = els_base;
    els_ready = false;

    /* Off after the ROM: enabling it starts it up, the keystore kept
     * (SRM 13.4.7) */
    if (!(els_read(ELS_CTRL) & CTRL_EN))
        els_write(ELS_CTRL, CTRL_EN);

    pb_timeout_init_us(&to, NXP_ELS_TIMEOUT_us);

    while (els_read(ELS_STATUS) & STATUS_BUSY) {
        if (pb_timeout_has_expired(&to)) {
            LOG_ERR("Timeout, start-up");
            return -PB_ERR_TIMEOUT;
        }
    }

    /* An error the ROM left: the error state ends with ERR_CLR */
    if (els_read(ELS_STATUS) & STATUS_ERR) {
        els_write(ELS_ERR_STATUS_CLR, ERR_CLR);

        if (els_read(ELS_STATUS) & STATUS_ERR) {
            LOG_ERR("ELS stays in its error state (ERR_STATUS 0x%x)", els_read(ELS_ERR_STATUS));
            return -PB_ERR_IO;
        }
    }

    /* The start-up's interrupt flag; no interrupt is enabled */
    els_write(ELS_INT_STATUS_CLR, INT_CLR);

    LOG_INFO("ELS version 0x%08x", els_read(ELS_VERSION));
    els_ready = true;

#ifdef CONFIG_DRIVERS_NXP_ELS_HASH
    static const struct hash_ops els_hash_ops = {
        .name = "els-hash",
        .alg_bits = HASH_SHA256 | HASH_SHA384 | HASH_SHA512,
        .init = els_hash_init,
        .update = els_hash_update,
        .final = els_hash_final,
    };

    rc = hash_add_ops(&els_hash_ops);

    if (rc != PB_OK) {
        els_ready = false;
        return rc;
    }
#endif

#ifdef CONFIG_DRIVERS_NXP_ELS_ECDSA
    static const struct dsa_ops els_dsa_ops = {
        .name = "els-dsa",
        .alg_bits = DSA_EC_SECP256r1,
        .verify = els_ecdsa_verify,
    };

    rc = dsa_add_ops(&els_dsa_ops);

    if (rc != PB_OK) {
#ifdef CONFIG_DRIVERS_NXP_ELS_HASH
        /* Nothing of a backend that failed stays registered (crypto.md 2) */
        (void)hash_remove_ops(&els_hash_ops);
#endif
        els_ready = false;
        return rc;
    }
#endif

    (void)rc;
    return PB_OK;
}
