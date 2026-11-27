/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The MCX N's log 'rom' (src/plat/mcxn/rom_log.c): the decoded text of the
 * registers, and the log as command mode reads it.
 */

#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include <cmocka.h>

#include <pb/crc.h>
#include <pb/errors.h>
#include <pb/log_source.h>
#include <pb/pb.h>
#include <plat/mcxn/rom_log.h>
#include <string.h>

/* PoEtato board 1, 2026-11-27, after a software reset into command mode */
static const struct mcxn_rom_state board1 = {
    .boot_log = { 0x00000000, 0x00000000, 0x00004010, 0x00000000 },
    .srs = 0x00004010,
    .ssrs = 0x00006016,
    .mr0 = 0,
};

static const char board1_text[] = "Boot log (SYSCON ELS_AS_BOOT_LOG0-3): 0x00000000 0x00000000 "
                                  "0x00004010 0x00000000\n"
                                  "  Boot image: internal flash image 0\n"
                                  "  ISP bit 0, last low-power mode 0\n"
                                  "  At boot: none\n"
                                  "  FIPS self-tests failed: none\n"
                                  "  Root of trust key 0, SB4 type 0\n"
                                  "  Reset, the ROM's copy: WARM, SW\n"
                                  "  VBAT events: none\n"
                                  "  CFPA counters: ITRC events 0, authentication failures 0\n"
                                  "Reset (CMC SRS 0x00004010): WARM, SW\n"
                                  "Resets since the last cold reset (CMC SSRS 0x00006016): POR, "
                                  "VD, WARM, WWDT0, SW\n"
                                  "ISPMODE_n at the reset (CMC MR0): 0\n"
                                  "ITRC (STATUS 0x00000000, STATUS1 0x00000000):\n"
                                  "  none\n"
                                  "Voltage detect (SPC VD_STAT 0x00000000): none\n";

static char out[2048];

static void test_board1(void **state)
{
    size_t len = sizeof(out);
    (void)state;

    assert_int_equal(mcxn_rom_log_decode(&board1, out, &len), PB_OK);
    assert_string_equal(out, board1_text);
    assert_int_equal(len, strlen(board1_text));
}

/* Every field set: names where the manuals give them, numbers where not */
static void test_every_field(void **state)
{
    static const struct mcxn_rom_state s = {
        /* ISP, low-power mode 5, every flag of 16:4, recovery SPI image */
        .boot_log = { 0x8501fff4, 0x00000bfd, 0xc0fe0040, 0x00000302 },
        .srs = 0x40000020, /* SECVIO, FATAL */
        .ssrs = 0x00000050, /* WARM and bit 6, which has no name */
        .mr0 = 1,
        .itrc_status = 0x00110201, /* GDET, VDD_CORE glitch, -> IRQ, -> chip reset */
        .itrc_status1 = 0x00040008, /* bit 3 reserved, VDD_CORE HVD */
        .vd_stat = 0x11, /* VDD_CORE LVD and HVD */
    };
    size_t len = sizeof(out);
    (void)state;

    assert_int_equal(mcxn_rom_log_decode(&s, out, &len), PB_OK);

    assert_non_null(strstr(out, "  Boot image: recovery SPI flash image\n"));
    assert_non_null(strstr(out, "  ISP bit 1, last low-power mode 5\n"));
    assert_non_null(strstr(out,
                           "  At boot: CMAC verify, bit 5, ECDSA P-384 verify, bit 7, PRINCE on, "
                           "CSR keys, DICE CDI, TrustZone preset, debug authentication, ITRC "
                           "zeroize handled, digital GDET on, analog GDET on, from deep "
                           "power-down\n"));
    assert_non_null(
        strstr(out, "  FIPS self-tests failed: SHA, AES, ECDSA, DRBG, HMAC, CKDF, HKDF, PUF\n"));
    assert_non_null(strstr(out, "  Root of trust key 1, SB4 type 2\n"));
    /* LOG2: SRS's TAMPER and SECVIO; 7:6 and 23:18 are VBAT's */
    assert_non_null(strstr(out, "  Reset, the ROM's copy: SECVIO, TAMPER\n"));
    assert_non_null(strstr(out, "  VBAT events (STATUSA bits): 0xfc1\n"));
    assert_non_null(strstr(out, "  CFPA counters: ITRC events 3, authentication failures 2\n"));
    assert_non_null(strstr(out, "Reset (CMC SRS 0x40000020): FATAL, SECVIO\n"));
    assert_non_null(
        strstr(out, "Resets since the last cold reset (CMC SSRS 0x00000050): WARM, bit 6\n"));
    assert_non_null(strstr(out, "ISPMODE_n at the reset (CMC MR0): 1\n"));
    assert_non_null(strstr(out, "  GDET, VDD_CORE glitch, -> IRQ, -> chip reset\n"));
    assert_non_null(strstr(out, "  bit 3, VDD_CORE HVD\n"));
    assert_non_null(strstr(out,
                           "Voltage detect (SPC VD_STAT 0x00000011): VDD_CORE LVD, "
                           "VDD_CORE HVD\n"));
}

/* A reserved boot image is its number */
static void test_reserved_image(void **state)
{
    struct mcxn_rom_state s = board1;
    size_t len = sizeof(out);
    (void)state;

    s.boot_log[0] = 0xb;
    assert_int_equal(mcxn_rom_log_decode(&s, out, &len), PB_OK);
    assert_non_null(strstr(out, "  Boot image: 11 (reserved)\n"));
}

/* What doesn't fit is left out in whole lines, and said so */
static void test_too_small(void **state)
{
    char small[120];
    size_t len = sizeof(small);
    (void)state;

    memset(small, 'x', sizeof(small));
    assert_int_equal(mcxn_rom_log_decode(&board1, small, &len), -PB_ERR_BUF_TOO_SMALL);
    assert_int_equal(len, strlen(small));
    assert_true(len < sizeof(small));
    assert_int_equal(small[len - 1], '\n');
    assert_memory_equal(small, board1_text, len);

    len = 0;
    assert_int_equal(mcxn_rom_log_decode(&board1, small, &len), -PB_ERR_BUF_TOO_SMALL);
    assert_int_equal(len, 0);
}

/* The log as command mode reads it: listed, its length its text's, read in
 * pieces */
static void test_log_source(void **state)
{
    const struct log_source *log;
    char buf[64];
    size_t got = 0;
    (void)state;

    assert_int_equal(mcxn_rom_log_init(&board1), PB_OK);
    log = log_source_get(crc32(0, (const uint8_t *)"rom", 3));
    assert_non_null(log);
    assert_int_equal(log->length(), strlen(board1_text));
    assert_int_equal(log->head(), strlen(board1_text));

    while (got < log->length()) {
        size_t n = log->read(got, buf, sizeof(buf));

        assert_true(n > 0);
        assert_memory_equal(buf, board1_text + got, n);
        got += n;
    }

    assert_int_equal(log->read(got, buf, sizeof(buf)), 0);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_board1),         cmocka_unit_test(test_every_field),
        cmocka_unit_test(test_reserved_image), cmocka_unit_test(test_too_small),
        cmocka_unit_test(test_log_source),
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
