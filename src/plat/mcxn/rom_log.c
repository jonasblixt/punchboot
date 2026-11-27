/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The MCX N's log 'rom' (include/plat/mcxn/rom_log.h). The registers and
 * their fields:
 *
 *  - SYSCON ELS_AS_BOOT_LOG0 to 3: the ROM's boot log (SRM Rev. 7,
 *    11.4.1.131 to 134). LOG2 holds the ROM's copy of CMC SRS at SRS's own
 *    bit positions, with VBAT STATUSA's events in bits 7:6 and 23:18.
 *  - CMC SRS, SSRS and MR0 (RM Rev. 7, 38.7.1).
 *  - ITRC STATUS and STATUS1 (SRM 20.6.1.2 and 3): which inputs fired and
 *    what the ITRC did; they keep their bits over every reset but POR.
 *  - SPC VD_STAT (RM 37.7.1): the low and high voltage detectors' flags.
 *
 * A bit without a name here is printed as its number.
 */

#include <pb/errors.h>
#include <pb/log_source.h>
#include <pb/pb.h>
#include <plat/mcxn/rom_log.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

struct bit_name {
    unsigned int bit;
    const char *name;
};

/* CMC SRS and SSRS: the same bits */
static const struct bit_name reset_bits[] = {
    { 0, "WAKEUP" }, { 1, "POR" },    { 2, "VD" },      { 4, "WARM" },    { 5, "FATAL" },
    { 8, "PIN" },    { 9, "DAP" },    { 10, "RSTACK" }, { 11, "LPACK" },  { 12, "SCG" },
    { 13, "WWDT0" }, { 14, "SW" },    { 15, "LOCKUP" }, { 24, "VBAT" },   { 25, "WWDT1" },
    { 26, "CDOG0" }, { 27, "CDOG1" }, { 28, "JTAG" },   { 30, "SECVIO" }, { 31, "TAMPER" },
};

/* ELS_AS_BOOT_LOG0, the flags of 16:4 */
static const struct bit_name boot_bits[] = {
    { 4, "CMAC verify" },
    { 6, "ECDSA P-384 verify" },
    { 8, "PRINCE on" },
    { 9, "CSR keys" },
    { 10, "DICE CDI" },
    { 11, "TrustZone preset" },
    { 12, "debug authentication" },
    { 13, "ITRC zeroize handled" },
    { 14, "digital GDET on" },
    { 15, "analog GDET on" },
    { 16, "from deep power-down" },
};

/* ELS_AS_BOOT_LOG1 9:2: a set bit is a self-test that failed */
static const struct bit_name fips_bits[] = {
    { 2, "SHA" },  { 3, "AES" },  { 4, "ECDSA" }, { 5, "DRBG" },
    { 6, "HMAC" }, { 7, "CKDF" }, { 8, "HKDF" },  { 9, "PUF" },
};

static const char *const boot_images[16] = {
    [0x0] = "internal flash image 0",
    [0x1] = "internal flash image 1",
    [0x4] = "recovery SPI flash image",
    [0x5] = "serial boot (ISP write-memory and execute)",
    [0x6] = "SB3 with SB_JUMP",
    [0x7] = "customer SBL or recovery image (bank 1 IFR0)",
    [0x8] = "NXP MAD recovery image (bank 1 IFR0)",
};

/* ITRC STATUS: inputs 0 to 15, outputs in 22:16 */
static const struct bit_name itrc_bits[] = {
    { 0, "GDET" },
    { 1, "TDET tamper" },
    { 2, "CDOG0" },
    { 3, "VBAT voltage tamper" },
    { 4, "VDD_CORE LVD" },
    { 5, "WWDT0" },
    { 6, "flash ECC" },
    { 7, "secure bus access" },
    { 8, "ELS error" },
    { 9, "VDD_CORE glitch" },
    { 10, "PKC error" },
    { 11, "CDOG1" },
    { 12, "WWDT1" },
    { 13, "FREQME" },
    { 14, "software 0" },
    { 15, "software 1" },
    { 16, "-> IRQ" },
    { 17, "-> ELS reset" },
    { 18, "-> PUF zeroize" },
    { 19, "-> RAM zeroize" },
    { 20, "-> chip reset" },
    { 21, "-> TMPR_OUT0" },
    { 22, "-> TMPR_OUT1" },
};

/* ITRC STATUS1: inputs 16 to 37 */
static const struct bit_name itrc1_bits[] = {
    { 0, "VDD_SYS LVD" },         { 1, "VDD_IO LVD" },          { 4, "VBAT clock tamper" },
    { 5, "interrupt monitor 0" }, { 6, "interrupt monitor 1" }, { 7, "interrupt monitor 2" },
    { 8, "interrupt monitor 3" }, { 9, "flash trim ECC 0" },    { 10, "flash trim ECC 1" },
    { 11, "flash trim ECC 2" },   { 12, "flash trim ECC 3" },   { 13, "flash trim ECC 4" },
    { 14, "flash trim ECC 5" },   { 15, "flash trim ECC 6" },   { 16, "flash trim ECC 7" },
    { 17, "GDET SFR error" },     { 18, "VDD_CORE HVD" },       { 19, "VDD_SYS HVD" },
    { 20, "VDD_IO HVD" },         { 21, "FlexSPI GCM error" },
};

static const struct bit_name vd_bits[] = {
    { 0, "VDD_CORE LVD" }, { 1, "VDD_SYS LVD" }, { 2, "VDD_IO LVD" },
    { 4, "VDD_CORE HVD" }, { 5, "VDD_SYS HVD" }, { 6, "VDD_IO HVD" },
};

/* LOG2's bits that are SRS's own */
#define BOOT_LOG2_SRS_MASK 0xff01ff3fu

/* The firmware's snprintf: %s, %u, %x, %0Nx and no field widths. A line is
 * at most this, and goes in only whole */
#define LINE_MAX           320

struct text {
    char *buf;
    size_t size;
    size_t len;
    bool truncated;
};

static void add(struct text *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void add(struct text *t, const char *fmt, ...)
{
    char line[LINE_MAX];
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);

    if (t->truncated || n < 0 || (size_t)n >= sizeof(line) || t->len + (size_t)n + 1 > t->size) {
        t->truncated = true;
        return;
    }

    memcpy(t->buf + t->len, line, (size_t)n + 1);
    t->len += (size_t)n;
}

/* The names of the bits set in 'value' among 'mask', "none" for none */
static const char *
flags(char *out, size_t size, uint32_t value, const struct bit_name *names, size_t n)
{
    size_t len = 0;

    out[0] = '\0';

    for (unsigned int bit = 0; bit < 32; bit++) {
        const char *name = NULL;
        char number[12];

        if (!(value & (1u << bit)))
            continue;

        for (size_t i = 0; i < n; i++) {
            if (names[i].bit == bit)
                name = names[i].name;
        }

        if (name == NULL) {
            snprintf(number, sizeof(number), "bit %u", bit);
            name = number;
        }

        int w = snprintf(out + len, size - len, "%s%s", len ? ", " : "", name);

        if (w < 0 || (size_t)w >= size - len)
            break;

        len += (size_t)w;
    }

    return len ? out : "none";
}

int mcxn_rom_log_decode(const struct mcxn_rom_state *s, char *out, size_t *out_len)
{
    struct text t = { .buf = out, .size = *out_len };
    const char *image = boot_images[s->boot_log[0] & 0xf];
    uint32_t log2 = s->boot_log[2];
    uint32_t vbat = ((log2 >> 6) & 0x3) | (((log2 >> 18) & 0x3f) << 6);
    char f[LINE_MAX - 40];

    if (*out_len == 0)
        return -PB_ERR_BUF_TOO_SMALL;

    out[0] = '\0';

    add(&t,
        "Boot log (SYSCON ELS_AS_BOOT_LOG0-3): 0x%08x 0x%08x 0x%08x 0x%08x\n",
        s->boot_log[0],
        s->boot_log[1],
        s->boot_log[2],
        s->boot_log[3]);

    if (image != NULL)
        add(&t, "  Boot image: %s\n", image);
    else
        add(&t, "  Boot image: %u (reserved)\n", s->boot_log[0] & 0xf);

    add(&t,
        "  ISP bit %u, last low-power mode %u\n",
        s->boot_log[0] >> 31,
        (s->boot_log[0] >> 24) & 0xf);
    add(&t,
        "  At boot: %s\n",
        flags(f, sizeof(f), s->boot_log[0] & 0x1fff0, boot_bits, ARRAY_SIZE(boot_bits)));
    add(&t,
        "  FIPS self-tests failed: %s\n",
        flags(f, sizeof(f), s->boot_log[1] & 0x3fc, fips_bits, ARRAY_SIZE(fips_bits)));
    add(&t,
        "  Root of trust key %u, SB4 type %u\n",
        s->boot_log[1] & 0x3,
        (s->boot_log[1] >> 10) & 0x3);
    add(&t,
        "  Reset, the ROM's copy: %s\n",
        flags(f, sizeof(f), log2 & BOOT_LOG2_SRS_MASK, reset_bits, ARRAY_SIZE(reset_bits)));

    if (vbat != 0)
        add(&t, "  VBAT events (STATUSA bits): 0x%x\n", vbat);
    else
        add(&t, "  VBAT events: none\n");

    add(&t,
        "  CFPA counters: ITRC events %u, authentication failures %u\n",
        (s->boot_log[3] >> 8) & 0xff,
        s->boot_log[3] & 0xff);

    add(&t,
        "Reset (CMC SRS 0x%08x): %s\n",
        s->srs,
        flags(f, sizeof(f), s->srs, reset_bits, ARRAY_SIZE(reset_bits)));
    add(&t,
        "Resets since the last cold reset (CMC SSRS 0x%08x): %s\n",
        s->ssrs,
        flags(f, sizeof(f), s->ssrs, reset_bits, ARRAY_SIZE(reset_bits)));
    add(&t, "ISPMODE_n at the reset (CMC MR0): %u\n", s->mr0 & 1);

    add(&t, "ITRC (STATUS 0x%08x, STATUS1 0x%08x):\n", s->itrc_status, s->itrc_status1);
    add(&t, "  %s\n", flags(f, sizeof(f), s->itrc_status, itrc_bits, ARRAY_SIZE(itrc_bits)));
    if (s->itrc_status1 != 0)
        add(&t, "  %s\n", flags(f, sizeof(f), s->itrc_status1, itrc1_bits, ARRAY_SIZE(itrc1_bits)));

    add(&t,
        "Voltage detect (SPC VD_STAT 0x%08x): %s\n",
        s->vd_stat,
        flags(f, sizeof(f), s->vd_stat, vd_bits, ARRAY_SIZE(vd_bits)));

    *out_len = t.len;
    return t.truncated ? -PB_ERR_BUF_TOO_SMALL : PB_OK;
}

static struct mcxn_rom_state rom_state;
/* About fifteen lines, most of them short */
static char rom_text[2048];
static size_t rom_text_len;
static bool rom_decoded;

/* Decoded at the first read */
static size_t rom_length(void)
{
    if (!rom_decoded) {
        rom_text_len = sizeof(rom_text);
        /* A truncated log still has what fits */
        (void)mcxn_rom_log_decode(&rom_state, rom_text, &rom_text_len);
        rom_decoded = true;
    }

    return rom_text_len;
}

static uint32_t rom_head(void)
{
    return (uint32_t)rom_length();
}

static size_t rom_read(size_t offset, void *buf, size_t length)
{
    size_t size = rom_length();

    if (offset >= size)
        return 0;

    length = MIN(length, size - offset);
    memcpy(buf, &rom_text[offset], length);
    return length;
}

static const struct log_source rom_log = {
    .name = "rom",
    .description = "The ROM's boot log, the resets and the SoC's events",
    .head = rom_head,
    .length = rom_length,
    .read = rom_read,
};

int mcxn_rom_log_init(const struct mcxn_rom_state *state)
{
    rom_state = *state;
    rom_decoded = false;
    return log_source_register(&rom_log);
}
