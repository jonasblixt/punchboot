/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The MCX N's life cycle and configuration (src/plat/mcxn/ifr.c,
 * plat-mcxn.md 4.1) on a model of the ROM: the CMPA, the CFPA's two pages
 * and SYSCON's LC_STATE. The configuration goes through the core's
 * slc_set_configuration(), as `slc configure` does.
 */

#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include <cmocka.h>

#include <pb/errors.h>
#include <pb/slc.h>
#include <plat/mcxn/ifr.h>
#include <plat/mcxn/mcxn.h>
#include <string.h>

#define WORDS MCXN_IFR_PAGE_WORDS

/* The model */
static uint32_t cmpa[WORDS], ping[WORDS], pong[WORDS];
static uint32_t lc, lc_dp;
static unsigned int writes;
static unsigned int fail_at; /* The write that fails, from 1; 0: none */
static uint32_t drop_bits; /* Bits the next CMPA write loses */

static void read_page(enum mcxn_ifr_page page, uint32_t words[WORDS])
{
    const uint32_t *src = page == MCXN_IFR_CMPA ? cmpa : page == MCXN_IFR_CFPA_PING ? ping : pong;
    memcpy(words, src, sizeof(cmpa));
}

static int rom_write(void)
{
    writes++;
    return (fail_at && writes >= fail_at) ? -PB_ERR_IO : PB_OK;
}

/* The ROM erases and programs the page, and computes the CRC */
static int write_cmpa(const uint32_t words[WORDS])
{
    int rc = rom_write();

    if (rc != PB_OK)
        return rc;
    memcpy(cmpa, words, sizeof(cmpa));
    for (unsigned int n = 0; n < WORDS; n++)
        cmpa[n] &= ~drop_bits;
    cmpa[MCXN_IFR_CRC_WORD] = 0xc0c0c0c0;
    return PB_OK;
}

static int valid(const uint32_t *p)
{
    return (p[0] >> 16) == MCXN_CFPA_HEADER;
}

/* The ROM writes the page that isn't active: the active one is the valid
 * page with the higher version, ping when neither is valid */
static int write_cfpa(const uint32_t words[WORDS])
{
    int ping_active;
    int rc = rom_write();

    if (rc != PB_OK)
        return rc;
    if (valid(ping) && valid(pong))
        ping_active = (ping[1] & 0xffffff) >= (pong[1] & 0xffffff);
    else
        ping_active = valid(ping) || !valid(pong);
    memcpy(ping_active ? pong : ping, words, sizeof(ping));
    return PB_OK;
}

static uint32_t read_lc(void)
{
    return lc;
}

static uint32_t read_lc_dp(void)
{
    return lc_dp;
}

/* The page the ROM boots by: the valid one with the higher version. Which
 * one the ROM writes first isn't known; the tests don't depend on it */
static uint32_t *newer_cfpa(void)
{
    if (valid(ping) && (!valid(pong) || (ping[1] & 0xffffff) > (pong[1] & 0xffffff)))
        return ping;
    return valid(pong) ? pong : NULL;
}

static const struct mcxn_ifr_io io = {
    .read_page = read_page,
    .write_cmpa = write_cmpa,
    .write_cfpa = write_cfpa,
    .read_lc_state = read_lc,
    .read_lc_state_dp = read_lc_dp,
};

/* plat_slc as plat.c binds it */
static slc_t ops_read_status(void)
{
    return mcxn_ifr_slc_read_status(&io);
}

static int ops_fuse_read(uint32_t index, uint32_t *value)
{
    return mcxn_ifr_fuse_read(&io, index, value);
}

static int ops_fuse_write(uint32_t index, uint32_t value)
{
    return mcxn_ifr_fuse_write(&io, index, value);
}

static const struct slc_ops ops = {
    .read_status = ops_read_status,
    .fuse_read = ops_fuse_read,
    .fuse_write = ops_fuse_write,
};

/* The RoT test keys' hash (PoEtato, fw/poetato/punchboot/keys/rot-test) */
static const uint8_t rkth[32] = {
    0xbb, 0x83, 0xba, 0x78, 0xf5, 0x1d, 0x19, 0x71, 0xe8, 0x70, 0xe0, 0x67, 0x67, 0x38, 0x63, 0xe4,
    0xba, 0x72, 0xfa, 0x99, 0x29, 0xef, 0x7d, 0x44, 0x74, 0x28, 0x6e, 0x8f, 0xb5, 0x15, 0xca, 0x25,
};

#define BOOT_CFG    ((MCXN_CMPA_HEADER << 16) | (5u << 4)) /* ISP_BOOT_IF USB1 */
#define SEC_BOOT_EN 3u /* ECDSA only */

/* PoEtato's list: the CFPA's header first, the CMPA's word 0 last */
static struct slc_fuse fuses[] = {
    { MCXN_FUSE_CFPA(0), 0x9635ff00 }, { MCXN_FUSE_SRK(0), 0 },
    { MCXN_FUSE_SRK(1), 0 },           { MCXN_FUSE_SRK(2), 0 },
    { MCXN_FUSE_SRK(3), 0 },           { MCXN_FUSE_SRK(4), 0 },
    { MCXN_FUSE_SRK(5), 0 },           { MCXN_FUSE_SRK(6), 0 },
    { MCXN_FUSE_SRK(7), 0 },           { MCXN_FUSE_CMPA(0x14), SEC_BOOT_EN },
    { MCXN_FUSE_CMPA(0), BOOT_CFG },
};

/* Board 1 as read on 2026-11-27: Develop, the CMPA erased, the CFPA's ping
 * erased but its CMAC, the pong erased */
static int setup(void **state)
{
    (void)state;
    memset(cmpa, 0xff, sizeof(cmpa));
    memset(ping, 0xff, sizeof(ping));
    memset(pong, 0xff, sizeof(pong));
    ping[0x7c] = 0x9388dd72;
    ping[0x7d] = 0xd60b362d;
    ping[0x7e] = 0xb7549b6b;
    ping[0x7f] = 0x6ca87ac7;
    lc = lc_dp = MCXN_LC_DEVELOP;
    writes = 0;
    fail_at = 0;
    drop_bits = 0;

    for (unsigned int n = 0; n < 8; n++)
        memcpy(&fuses[1 + n].value, &rkth[4 * n], 4);
    assert_int_equal(slc_init(&ops, fuses, sizeof(fuses) / sizeof(fuses[0])), PB_OK);
    return 0;
}

static void test_board1(void **state)
{
    uint32_t v;
    (void)state;

    assert_int_equal(slc_read_status(), SLC_NOT_CONFIGURED);
    assert_int_equal(mcxn_ifr_fuse_read(&io, MCXN_FUSE_CMPA(0), &v), PB_OK);
    assert_int_equal(v, 0);
    assert_int_equal(mcxn_ifr_fuse_read(&io, MCXN_FUSE_SRK(7), &v), PB_OK);
    assert_int_equal(v, 0);
    /* A page without its header reads 0, the CMAC the ROM wrote too */
    assert_int_equal(mcxn_ifr_fuse_read(&io, MCXN_FUSE_CFPA(0x7c), &v), PB_OK);
    assert_int_equal(v, 0);
}

static void test_life_cycle(void **state)
{
    static const struct {
        uint32_t lc;
        slc_t slc;
    } cases[] = {
        { MCXN_LC_DEVELOP2, SLC_CONFIGURATION_LOCKED },
        { MCXN_LC_IN_FIELD, SLC_CONFIGURATION_LOCKED },
        { MCXN_LC_IN_FIELD_LOCKED, SLC_CONFIGURATION_LOCKED },
        { MCXN_LC_FIELD_RETURN_OEM, SLC_EOL },
        { 0x7f, -PB_ERR_STATE }, /* Failure analysis, NXP's */
        { 0xff, -PB_ERR_STATE }, /* Bricked */
        { 0x00, -PB_ERR_STATE },
    };

    (void)state;

    for (size_t n = 0; n < sizeof(cases) / sizeof(cases[0]); n++) {
        lc = lc_dp = cases[n].lc;
        assert_int_equal(mcxn_ifr_slc_read_status(&io), cases[n].slc);
    }

    /* The duplicate disagrees: unknown, no boot */
    lc = MCXN_LC_DEVELOP;
    lc_dp = MCXN_LC_IN_FIELD;
    assert_int_equal(mcxn_ifr_slc_read_status(&io), -PB_ERR_STATE);
}

/* The ROM acts on CFPA_LC_STATE over the OTP's, so does read_status */
static void test_cfpa_lc_state(void **state)
{
    (void)state;

    memset(ping, 0, sizeof(ping));
    ping[0] = (MCXN_CFPA_HEADER << 16) | (0xf0u << 8) | MCXN_LC_IN_FIELD;
    ping[1] = 1;
    assert_int_equal(mcxn_ifr_slc_read_status(&io), SLC_CONFIGURATION_LOCKED);
}

static void test_configure(void **state)
{
    uint32_t expect[WORDS] = { 0 };
    (void)state;

    assert_int_equal(slc_set_configuration(), PB_OK);
    assert_int_equal(writes, 11);
    assert_int_equal(slc_read_status(), SLC_CONFIGURATION);

    /* The CMPA as SPSDK's pfr export writes it for the same fields
     * (2026-11-27), with ISP_BOOT_IF USB1; the CRC is the ROM's */
    expect[0] = BOOT_CFG;
    expect[0x14] = SEC_BOOT_EN;
    memcpy(&expect[0x18], rkth, sizeof(rkth));
    expect[MCXN_IFR_CRC_WORD] = 0xc0c0c0c0;
    assert_memory_equal(cmpa, expect, sizeof(cmpa));
    assert_memory_equal((const uint8_t *)cmpa + 0x60, rkth, sizeof(rkth));

    /* The CFPA: its header, page version 1, nothing else */
    memset(expect, 0, sizeof(expect));
    expect[0] = 0x9635ff00;
    expect[1] = 1;
    assert_non_null(newer_cfpa());
    assert_memory_equal(newer_cfpa(), expect, sizeof(ping));

    /* Again: every bit is set, nothing is written */
    writes = 0;
    assert_int_equal(slc_set_configuration(), PB_OK);
    assert_int_equal(writes, 0);
}

/* A reset part way: until the CMPA's word 0 the ROM's secure boot stays
 * off, and configure again completes it */
static void test_configure_cut_short(void **state)
{
    (void)state;

    for (unsigned int cut = 1; cut <= 11; cut++) {
        setup(NULL);
        fail_at = cut;
        assert_int_equal(slc_set_configuration(), -PB_ERR_IO);
        assert_int_equal(slc_read_status(), SLC_NOT_CONFIGURED);
        assert_int_equal(cmpa[0] == 0xffffffff || (cmpa[0] >> 16) != MCXN_CMPA_HEADER, 1);

        fail_at = 0;
        assert_int_equal(slc_set_configuration(), PB_OK);
        assert_int_equal(slc_read_status(), SLC_CONFIGURATION);
        assert_memory_equal((const uint8_t *)cmpa + 0x60, rkth, sizeof(rkth));
    }
}

static void test_never_written(void **state)
{
    static const struct {
        uint32_t index;
        uint32_t value;
    } refused[] = {
        { MCXN_FUSE_CMPA(MCXN_IFR_CRC_WORD), 1 },
        { MCXN_FUSE_CMPA(0x7c), 1 },
        { MCXN_FUSE_CMPA(0x7f), 1 },
        { MCXN_FUSE_CFPA(MCXN_IFR_CRC_WORD), 1 },
        { MCXN_FUSE_CFPA(0x7f), 1 },
        { MCXN_FUSE_CFPA(1), 1 }, /* The page version */
        { MCXN_FUSE_CFPA(1), 0x28000000 }, /* CMPA_UPD 0b101: In-field */
        { MCXN_FUSE_CFPA(0), 0x9635ff0f }, /* CFPA_LC_STATE In-field */
        { MCXN_FUSE_CFPA(0), 0x96350000 }, /* Its inverse not 0xff */
        { MCXN_FUSE_CFPA(5), 0x2 }, /* Before the CFPA's header */
        { MCXN_FUSE_CMPA(WORDS), 1 },
        { 0x30000u, 1 }, /* No such page */
        { 0x0u, 1 },
    };

    uint32_t v;
    (void)state;

    for (size_t n = 0; n < sizeof(refused) / sizeof(refused[0]); n++)
        assert_int_equal(mcxn_ifr_fuse_write(&io, refused[n].index, refused[n].value),
                         -PB_ERR_PARAM);
    assert_int_equal(writes, 0);

    assert_int_equal(mcxn_ifr_fuse_read(&io, 0x30000u, &v), -PB_ERR_PARAM);
    assert_int_equal(mcxn_ifr_fuse_read(&io, MCXN_FUSE_CFPA(WORDS), &v), -PB_ERR_PARAM);
}

/* The CFPA's pages in turn, each a version higher, the newer one read */
static void test_cfpa_ping_pong(void **state)
{
    uint32_t *first, *second;
    uint32_t v;
    (void)state;

    assert_int_equal(mcxn_ifr_fuse_write(&io, MCXN_FUSE_CFPA(0), 0x9635ff00), PB_OK);
    first = newer_cfpa();
    assert_non_null(first);
    assert_int_equal(first[1], 1);
    assert_int_equal(mcxn_ifr_fuse_write(&io, MCXN_FUSE_CFPA(5), 0x2), PB_OK);
    second = newer_cfpa();
    assert_ptr_not_equal(second, first);
    assert_int_equal(second[1], 2);
    assert_int_equal(second[0], 0x9635ff00);
    assert_int_equal(second[5], 0x2);
    assert_int_equal(mcxn_ifr_fuse_write(&io, MCXN_FUSE_CFPA(0x20), 0x10), PB_OK);
    assert_ptr_equal(newer_cfpa(), first);
    assert_int_equal(first[1], 3);
    assert_int_equal(first[5], 0x2);

    assert_int_equal(mcxn_ifr_fuse_read(&io, MCXN_FUSE_CFPA(0x20), &v), PB_OK);
    assert_int_equal(v, 0x10);
    assert_int_equal(mcxn_ifr_fuse_read(&io, MCXN_FUSE_CFPA(1), &v), PB_OK);
    assert_int_equal(v, 3);
}

/* The core refuses a word that has a bit its value lacks, before a write */
static void test_word_with_other_bits(void **state)
{
    (void)state;

    memset(cmpa, 0, sizeof(cmpa));
    cmpa[0x14] = 0x10; /* LP_SEC_BOOT */
    assert_int_equal(slc_set_configuration(), -PB_ERR_STATE);
    assert_int_equal(writes, 0);
}

static void test_read_back(void **state)
{
    (void)state;

    drop_bits = 0x2;
    assert_int_equal(mcxn_ifr_fuse_write(&io, MCXN_FUSE_CMPA(0x14), 0x3), -PB_ERR_IO);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test_setup(test_board1, setup),
        cmocka_unit_test_setup(test_life_cycle, setup),
        cmocka_unit_test_setup(test_cfpa_lc_state, setup),
        cmocka_unit_test_setup(test_configure, setup),
        cmocka_unit_test_setup(test_configure_cut_short, setup),
        cmocka_unit_test_setup(test_never_written, setup),
        cmocka_unit_test_setup(test_cfpa_ping_pong, setup),
        cmocka_unit_test_setup(test_word_with_other_bits, setup),
        cmocka_unit_test_setup(test_read_back, setup),
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
