/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * NXP MCX N (doc/ports/plat-mcxn.md). pb runs in the Secure state from the
 * SRAM, where the ROM copied it (a load-to-RAM image, the image stage in
 * makefile.mk).
 */

#include <arch/arch.h>
#include <drivers/wdog/nxp_wwdt.h>
#include <pb/console.h>
#include <pb/mmio.h>
#include <pb/mmio_poll.h>
#include <pb/pb.h>
#include <pb/plat.h>
#include <pb/rot.h>
#include <pb/slc.h>
#include <plat/mcxn/mcxn.h>
#include <stdio.h>
#include <string.h>

/* a127747b-03e4-46bf-9693-eed3c29f12bd (platform.md 3.6) */
const char *platform_ns_uuid = "\xa1\x27\x74\x7b\x03\xe4\x46\xbf\x96\x93\xee\xd3\xc2\x9f\x12\xbd";

/* CMC SRS as plat_early_init() read it */
static uint32_t srs;

/* What plat_early_init() and plat_init() recorded (platform.md 3.8). No
 * DRAM: no DRAM filter. The ROM's logs (SYSCON ELS_AS_BOOT_LOG*) aren't
 * read yet */
static struct plat_status status = {
    .tz_dram_filter = PLAT_TZ_DRAM_NONE,
};

void plat_get_status(struct plat_status *out)
{
    *out = status;
}

void mcxn_clock_gate_open(unsigned int reg, unsigned int bit)
{
    mmio_write_32(MCXN_SYSCON_AHBCLKCTRLSET(reg), 1u << bit);
}

int mcxn_clock_enable(unsigned int reg, unsigned int bit)
{
    mcxn_clock_gate_open(reg, bit);
    mmio_write_32(MCXN_SYSCON_PRESETCTRLCLR(reg), 1u << bit);
    return mmio_poll_32(MCXN_SYSCON_PRESETCTRL(reg), 1u << bit, 0, MMIO_POLL_HANDSHAKE);
}

int mcxn_clock_set_div(uintptr_t reg, unsigned int div)
{
    mmio_write_32(reg, MCXN_CLKDIV_RESET | MCXN_CLKDIV_HALT);
    mmio_write_32(reg, MCXN_CLKDIV_DIV(div));
    return mmio_poll_32(reg, MCXN_CLKDIV_UNSTAB, 0, MMIO_POLL_HANDSHAKE);
}

/*
 * The tick: CTIMER0 from FRO_12M, prescaled to 1 MHz. FRO_12M (SIRC) runs
 * from reset; its output to the peripherals is turned on here, so nothing
 * rests on the ROM having done it.
 */
static int tick_init(void)
{
    int rc;

    mmio_setbits_32(MCXN_SCG_SIRCCSR, MCXN_SCG_SIRCCSR_PERIPH_EN);

    rc = mcxn_clock_enable(MCXN_GATE_CTIMER0);
    if (rc != PB_OK)
        return rc;

    mmio_write_32(MCXN_SYSCON_CTIMERCLKSEL(0), MCXN_CTIMERCLKSEL_FRO12M);
    rc = mcxn_clock_set_div(MCXN_SYSCON_CTIMERCLKDIV(0), 0);
    if (rc != PB_OK)
        return rc;
    mmio_setbits_32(MCXN_SYSCON_CTIMERGLOBALSTARTEN, 1u << 0);

    mmio_write_32(MCXN_CTIMER0_BASE + MCXN_CTIMER_TCR, MCXN_CTIMER_TCR_CRST);
    mmio_write_32(MCXN_CTIMER0_BASE + MCXN_CTIMER_PR, 12 - 1);
    mmio_write_32(MCXN_CTIMER0_BASE + MCXN_CTIMER_TCR, MCXN_CTIMER_TCR_CEN);
    return PB_OK;
}

#ifdef CONFIG_ENABLE_WATCHDOG
/*
 * WWDT0 from clk_1m, 1 MHz: its divider is halted out of reset. Locked once
 * armed (nxp_wwdt.h): the next stage finds it running, at the time-out pb
 * set, and kicks it.
 */
static int wdog_init(void)
{
    int rc;

    mmio_setbits_32(MCXN_SYSCON_CLOCK_CTRL, MCXN_CLOCK_CTRL_FRO1MHZ_CLK_ENA);
    mcxn_clock_gate_open(MCXN_GATE_WWDT0);
    /* Started, not waited for: on PoEtato board 1 its UNSTAB didn't clear
     * within the bound, and NXP's drivers don't wait for it either.
     * nxp_wwdt_init() checks that the counter counts */
    mmio_write_32(MCXN_SYSCON_WDT0CLKDIV, MCXN_CLKDIV_RESET | MCXN_CLKDIV_HALT);
    mmio_write_32(MCXN_SYSCON_WDT0CLKDIV, MCXN_CLKDIV_DIV(0));

    rc = nxp_wwdt_init(MCXN_WWDT0_BASE, MCXN_WWDT0_CLK_HZ, CONFIG_WATCHDOG_TIMEOUT);
    if (rc != PB_OK)
        LOG_ERR("WWDT0 not armed (%i)", rc);
    return rc;
}
#endif

int plat_early_init(void)
{
    int rc;

    /* The reset reason. SRS is read only; SSRS, the sticky copy, isn't
     * cleared */
    srs = mmio_read_32(MCXN_CMC_SRS);

    rc = tick_init();
    if (rc != PB_OK)
        return rc;

    status.wdog_armed = false;
#ifdef CONFIG_ENABLE_WATCHDOG
    status.wdog_armed = (wdog_init() == PB_OK);
#endif

    log_time_start();
    return PB_OK;
}

/*
 * The clocks stay as the ROM left them: the core on FIRC. Command mode's
 * USB, the flash and a faster core come with the port's next steps
 * (plat-mcxn.md).
 */
int plat_init(void)
{
    /* No engine of the MCX N's has a driver yet (PKC, ELS): the core sets
     * Mbed TLS up (crypto.md 2, D-086) */
    return PB_OK;
}

void plat_reset(void)
{
    ARM_DSB();
    mmio_write_32(ARMV8M_SCB_AIRCR, ARMV8M_AIRCR_VECTKEY | ARMV8M_AIRCR_SYSRESETREQ);
    ARM_DSB();
    while (1)
        ;
}

uint32_t plat_get_us_tick(void)
{
    return mmio_read_32(MCXN_CTIMER0_BASE + MCXN_CTIMER_TC);
}

void plat_wdog_kick(void)
{
#ifdef CONFIG_ENABLE_WATCHDOG
    if (status.wdog_armed)
        nxp_wwdt_kick(MCXN_WWDT0_BASE);
#endif
}

/* SRS has a bit per cause; the first in this order names it */
int plat_get_boot_reason(struct pb_boot_reason *reason)
{
    static const struct {
        uint32_t bit;
        enum pb_boot_reason_kind kind;
        const char *name;
    } causes[] = {
        { MCXN_CMC_SRS_WWDT0, PB_BOOT_REASON_WDOG, "WWDT0" },
        { MCXN_CMC_SRS_WWDT1, PB_BOOT_REASON_WDOG, "WWDT1" },
        { MCXN_CMC_SRS_CDOG0, PB_BOOT_REASON_WDOG, "CDOG0" },
        { MCXN_CMC_SRS_CDOG1, PB_BOOT_REASON_WDOG, "CDOG1" },
        { MCXN_CMC_SRS_LOCKUP, PB_BOOT_REASON_FAULT, "LOCKUP" },
        { MCXN_CMC_SRS_FATAL, PB_BOOT_REASON_FAULT, "FATAL" },
        { MCXN_CMC_SRS_SECVIO, PB_BOOT_REASON_FAULT, "SECVIO" },
        { MCXN_CMC_SRS_TAMPER, PB_BOOT_REASON_FAULT, "TAMPER" },
        { MCXN_CMC_SRS_DAP, PB_BOOT_REASON_DEBUG, "DAP" },
        { MCXN_CMC_SRS_JTAG, PB_BOOT_REASON_DEBUG, "JTAG" },
        { MCXN_CMC_SRS_SW, PB_BOOT_REASON_SW, "SW" },
        { MCXN_CMC_SRS_POR, PB_BOOT_REASON_POR, "POR" },
        { MCXN_CMC_SRS_VD, PB_BOOT_REASON_POR, "VD" },
        { MCXN_CMC_SRS_PIN, PB_BOOT_REASON_UNKNOWN, "PIN" },
    };

    reason->raw = srs;
    reason->kind = PB_BOOT_REASON_UNKNOWN;
    reason->name = "Unknown";

    for (size_t i = 0; i < ARRAY_SIZE(causes); i++) {
        if (srs & causes[i].bit) {
            reason->kind = causes[i].kind;
            reason->name = causes[i].name;
            break;
        }
    }

    return PB_OK;
}

/*
 * The UUID in bank 0's IFR 1, 16 bytes as they are in memory: the four
 * words in address order, each in the core's (little-endian) byte order
 * (platform.md 3.5). Not hwinfo's order in Zephyr, which swaps each word.
 */
int plat_get_unique_id(uint8_t *output, size_t *length)
{
    if (*length < 16)
        return -PB_ERR_BUF_TOO_SMALL;

    for (unsigned int i = 0; i < 16; i += 4) {
        uint32_t word = mmio_read_32(MCXN_UUID + i);

        output[i] = word & 0xff;
        output[i + 1] = (word >> 8) & 0xff;
        output[i + 2] = (word >> 16) & 0xff;
        output[i + 3] = (word >> 24) & 0xff;
    }

    *length = 16;
    return PB_OK;
}

/* Not told yet: the ROM's ISP and its flash boot aren't told apart
 * (plat-mcxn.md) */
int plat_get_boot_source(struct pb_boot_source *src)
{
    memset(src, 0, sizeof(*src));
    src->kind = PB_BOOT_SOURCE_UNKNOWN;
    return PB_OK;
}

/* Nothing locked yet: the flash remap (NPX REMAP), the flash's access
 * control and the debug access come with the port's later steps
 * (plat-mcxn.md) */
int plat_lockdown(void)
{
    return PB_OK;
}

/*
 * No key's status can be read yet: the ROM's RoT keys and their revocation
 * (CFPA) aren't the port's yet, so no image verifies and command mode's
 * token is refused (rot.c, security.md 4.4). No life cycle: command mode is
 * open (system.md 4).
 */
const struct rot_config plat_rot = {
    .read_key_status = NULL,
    .revoke_slots = 0,
};

const struct slc_ops plat_slc = {
    .read_status = NULL,
};

/* The core's clock: SCG's system clock source, FIRC (48 or 144 MHz) or SIRC
 * (12 MHz), through SYSCON AHBCLKDIV. 0 for a source plat_init() doesn't
 * set up */
int plat_get_info(struct pb_plat_info *info, char *extra, size_t extra_size)
{
    static char rev[8];
    uint32_t dieid = mmio_read_32(MCXN_SYSCON_DIEID);
    uint32_t scs = MCXN_SCG_CSR_SCS(mmio_read_32(MCXN_SCG_CSR));
    uint32_t div = MCXN_CLKDIV_DIV(mmio_read_32(MCXN_SYSCON_AHBCLKDIV)) + 1;
    uint32_t src_hz = 0;

    if (extra_size == 0)
        return -PB_ERR_BUF_TOO_SMALL;
    extra[0] = '\0';

    if (scs == MCXN_SCG_SCS_FIRC)
        src_hz = (mmio_read_32(MCXN_SCG_FIRCCFG) & MCXN_SCG_FIRCCFG_144MHZ) ? 144000000u
                                                                            : 48000000u;
    else if (scs == MCXN_SCG_SCS_SIRC)
        src_hz = 12000000u;

    info->soc = "MCX N";
    /* DIEID's major revision is the letter: 0xa, minor 1 is A1 */
    unsigned int major = (dieid >> 4) & 0xf;

    /* pb's snprintf has no %c */
    rev[0] = (char)(major >= 0xa ? 'A' + (major - 0xa) : '0' + major);
    (void)snprintf(&rev[1], sizeof(rev) - 1, "%u", (unsigned int)(dieid & 0xf));
    info->rev = rev;
    info->cpu_hz = src_hz / div;
    info->mem_hz = 0;
    return PB_OK;
}
