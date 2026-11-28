/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * NXP MCX N (doc/ports/plat-mcxn.md). pb runs in the Secure state, in place
 * from the internal flash, where the ROM starts it (platform.md 5.4).
 */

#include <arch/arch.h>
#include <drivers/crypto/nxp_els.h>
#include <drivers/memc/nxp_msf1.h>
#include <drivers/usb/imx_ci_udc.h>
#include <drivers/wdog/nxp_wwdt.h>
#include <pb/console.h>
#include <pb/delay.h>
#include <pb/mmio.h>
#include <pb/mmio_poll.h>
#include <pb/pb.h>
#include <pb/plat.h>
#include <pb/rot.h>
#include <pb/slc.h>
#include <plat/mcxn/ifr.h>
#include <plat/mcxn/mcxn.h>
#include <plat/mcxn/rom_log.h>
#include <stdio.h>
#include <string.h>

/* a127747b-03e4-46bf-9693-eed3c29f12bd (platform.md 3.6) */
const char *platform_ns_uuid = "\xa1\x27\x74\x7b\x03\xe4\x46\xbf\x96\x93\xee\xd3\xc2\x9f\x12\xbd";

/* CMC SRS as plat_early_init() read it */
static uint32_t srs;

/* What plat_early_init() and plat_init() recorded (platform.md 3.8). No
 * DRAM: no DRAM filter. The ROM's log is the log 'rom' (rom_log.c) */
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

/* The FMC's cache and the core's LPCAC, which caches the flash on the code
 * bus: each clear bit is set, then cleared (RM 4.3, 4.6.1.2). After the
 * internal flash driver's commands and the ROM's flash functions */
void mcxn_flash_caches_clear(void)
{
    mmio_setbits_32(MCXN_SYSCON_NVM_CTRL, MCXN_NVM_CTRL_CLR_FLASH_CACHE);
    mmio_clrbits_32(MCXN_SYSCON_NVM_CTRL, MCXN_NVM_CTRL_CLR_FLASH_CACHE);
    mmio_setbits_32(MCXN_SYSCON_LPCAC_CTRL, MCXN_LPCAC_CTRL_CLR_LPCAC);
    mmio_clrbits_32(MCXN_SYSCON_LPCAC_CTRL, MCXN_LPCAC_CTRL_CLR_LPCAC);
}

#ifdef CONFIG_DRIVERS_NXP_MSF1
int mcxn_flash_init(const unsigned char *uuid)
{
    static struct nxp_msf1_config flash = {
        .name = "Internal flash",
        .fmu_base = MCXN_FMU_BASE,
        .map_base = MCXN_FLASH_BASE,
        .size = MCXN_FLASH_SIZE,
        .caches_clear = mcxn_flash_caches_clear,
        /* pb runs in place, from PB_ENTRY: its room and what the ROM's
         * signature has after it, to the end of the sector (platform.md
         * 5.4). With the ROM's remap on, this range of the map is the copy
         * that runs as well (plat-mcxn.md 2) */
        .protected_offset = PB_ENTRY - MCXN_FLASH_BASE,
        .protected_size =
            (PB_SIZE + NXP_MSF1_SECTOR_SIZE - 1) / NXP_MSF1_SECTOR_SIZE * NXP_MSF1_SECTOR_SIZE,
    };

    /* The flash's program and erase timing (NXP's mflash driver does the
     * same; the FMU chapter says nothing of it) */
    mmio_setbits_32(MCXN_SYSCON_CLOCK_CTRL, MCXN_CLOCK_CTRL_FRO12MHZ_ENA);

    flash.uuid = uuid;
    return nxp_msf1_init(&flash);
}
#endif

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

/*
 * The ROM arms the analog glitch detector (the SPC's) and the digital ones
 * (GDET0, GDET1) to reset the chip. NXP recommends turning them off early
 * (SRM Rev. 7, 19.1): they trip on a change of the core voltage, which
 * plat_init() makes, and a GDET must be set up again for a new voltage.
 * As NXP's SystemInit(): out of the ITRC's chip reset, the SPC's disabled
 * and locked, the GDETs disabled. Physical attacks are outside pb's threat
 * model (security.md 5); using them again is the port's (plat-mcxn.md).
 */
static void glitch_detectors_off(void)
{
    const uint32_t sel = MCXN_ITRC_IN_SEL(MCXN_ITRC_IN_AGDET, 3) |
                         MCXN_ITRC_IN_SEL(MCXN_ITRC_IN_GDET, 3);
    const uint32_t off = MCXN_ITRC_IN_SEL(MCXN_ITRC_IN_AGDET, MCXN_ITRC_SEL_OFF) |
                         MCXN_ITRC_IN_SEL(MCXN_ITRC_IN_GDET, MCXN_ITRC_SEL_OFF);

    mmio_clrsetbits_32(MCXN_ITRC_OUT_SEL(MCXN_ITRC_CHIP_RESET, 0), sel, off);
    mmio_clrsetbits_32(MCXN_ITRC_OUT_SEL(MCXN_ITRC_CHIP_RESET, 1), sel, off);

    mmio_setbits_32(MCXN_SPC_ACTIVE_CFG, MCXN_SPC_GLITCH_DETECT_DISABLE);
    mmio_clrbits_32(MCXN_SPC_GLITCH_DETECT_SC, MCXN_SPC_GLITCH_DETECT_SC_LOCK);
    mmio_write_32(MCXN_SPC_GLITCH_DETECT_SC, 0x3c);
    mmio_setbits_32(MCXN_SPC_GLITCH_DETECT_SC, MCXN_SPC_GLITCH_DETECT_SC_LOCK);

    mmio_write_32(MCXN_GDET0_BASE + MCXN_GDET_ENABLE1, 0);
    mmio_write_32(MCXN_GDET1_BASE + MCXN_GDET_ENABLE1, 0);
}

/* The ROM's boot log and the SoC's records of the resets and its events,
 * the log 'rom', before pb changes anything they record. Read, not cleared */
static void rom_log_init(void)
{
    struct mcxn_rom_state state;

    for (unsigned int i = 0; i < ARRAY_SIZE(state.boot_log); i++)
        state.boot_log[i] = mmio_read_32(MCXN_SYSCON_ELS_AS_BOOT_LOG(i));

    state.srs = mmio_read_32(MCXN_CMC_SRS);
    state.ssrs = mmio_read_32(MCXN_CMC_SSRS);
    state.mr0 = mmio_read_32(MCXN_CMC_MR0);
    state.itrc_status = mmio_read_32(MCXN_ITRC_STATUS);
    state.itrc_status1 = mmio_read_32(MCXN_ITRC_STATUS1);
    state.vd_stat = mmio_read_32(MCXN_SPC_VD_STAT);

    status.rom_log = (mcxn_rom_log_init(&state) == PB_OK);
}

int plat_early_init(void)
{
    int rc;

    rom_log_init();
    glitch_detectors_off();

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

#if CONFIG_MCXN_SOSC_HZ != 0
/* PLL0 (APLL) from the crystal: SOSC / N to 6 MHz, * 50, / 2 = 150 MHz, the
 * core's most (data sheet). SELI and SELP are NXP's for these dividers
 * (MCUXpresso SDK) */
#define PLL0_REF_HZ 6000000u
#define PLL0_NDIV   (CONFIG_MCXN_SOSC_HZ / PLL0_REF_HZ)
#define PLL0_MDIV   50u
#define PLL0_PDIV   1u /* / (2 * PDIV) */
_Static_assert(CONFIG_MCXN_SOSC_HZ % PLL0_REF_HZ == 0 && CONFIG_MCXN_SOSC_HZ >= 16000000 &&
                   CONFIG_MCXN_SOSC_HZ < 66000000,
               "CONFIG_MCXN_SOSC_HZ: 16 to 66 MHz, a multiple of 6 MHz");

static int spc_wait(void)
{
    return mmio_poll_32(MCXN_SPC_SC, MCXN_SPC_SC_BUSY, 0, MMIO_POLL_PLL_LOCK);
}

/*
 * The core at 150 MHz from the crystal, in the order RM 37.3.2 gives for a
 * higher frequency: the voltage up first (DCDC and the core LDO to
 * overdrive, 1.2 V), the flash's wait states, the SRAM's voltage, then the
 * clock. The core waits on FRO_12M while the crystal and PLL0 start. The
 * peripherals pb uses run from FRO_12M and clk_1m: their rates don't change.
 */
static int clocks_init(void)
{
    uint32_t sosc_range;
    int rc;

    mmio_clrsetbits_32(MCXN_SPC_ACTIVE_CFG,
                       MCXN_SPC_DCDC_DS_MASK | MCXN_SPC_DCDC_LVL_MASK,
                       MCXN_SPC_DCDC_DS_NORMAL | MCXN_SPC_DCDC_LVL_OD);
    rc = spc_wait();
    if (rc != PB_OK)
        return rc;
    mmio_clrsetbits_32(MCXN_SPC_ACTIVE_CFG,
                       MCXN_SPC_CORELDO_DS_MASK | MCXN_SPC_CORELDO_LVL_MASK,
                       MCXN_SPC_CORELDO_DS_NORMAL | MCXN_SPC_CORELDO_LVL_OD);
    rc = spc_wait();
    if (rc != PB_OK)
        return rc;

    /* 150 MHz at 1.2 V: 3 wait states (NXP's board code for the MCX N94x) */
    mmio_clrsetbits_32(MCXN_FMU_FCTRL, MCXN_FMU_FCTRL_RWSC_MASK, MCXN_FMU_FCTRL_RWSC(3));

    mmio_write_32(MCXN_SPC_SRAMCTL, MCXN_SPC_SRAMCTL_VSM_1V2);
    mmio_write_32(MCXN_SPC_SRAMCTL, MCXN_SPC_SRAMCTL_VSM_1V2 | MCXN_SPC_SRAMCTL_REQ);
    rc = mmio_poll_32(
        MCXN_SPC_SRAMCTL, MCXN_SPC_SRAMCTL_ACK, MCXN_SPC_SRAMCTL_ACK, MMIO_POLL_HANDSHAKE);
    mmio_write_32(MCXN_SPC_SRAMCTL, MCXN_SPC_SRAMCTL_VSM_1V2);
    if (rc != PB_OK)
        return rc;

    /* The core on FRO_12M while its sources change */
    mmio_clrsetbits_32(MCXN_SCG_RCCR, MCXN_SCG_RCCR_SCS(0xf), MCXN_SCG_RCCR_SCS(MCXN_SCG_SCS_SIRC));
    rc = mmio_poll_32(MCXN_SCG_CSR,
                      MCXN_SCG_RCCR_SCS(0xf),
                      MCXN_SCG_RCCR_SCS(MCXN_SCG_SCS_SIRC),
                      MMIO_POLL_HANDSHAKE);
    if (rc != PB_OK)
        return rc;

    /* The crystal (SCG SOSC), with its clock monitor */
    sosc_range = CONFIG_MCXN_SOSC_HZ < 20000000   ? 0
                 : CONFIG_MCXN_SOSC_HZ < 30000000 ? 1
                 : CONFIG_MCXN_SOSC_HZ < 50000000 ? 2
                                                  : 3;
    mmio_write_32(MCXN_SCG_SOSCCSR, MCXN_SCG_SOSCCSR_SOSCERR);
    mmio_setbits_32(MCXN_SCG_LDOCSR, MCXN_SCG_LDOCSR_LDOEN);
    mmio_write_32(MCXN_SCG_SOSCCFG, MCXN_SCG_SOSCCFG_EREFS | MCXN_SCG_SOSCCFG_RANGE(sosc_range));
    mmio_clrbits_32(MCXN_SCG_SOSCCSR, MCXN_SCG_SOSCCSR_LK);
    mmio_setbits_32(MCXN_SCG_SOSCCSR, MCXN_SCG_SOSCCSR_SOSCCM | MCXN_SCG_SOSCCSR_SOSCEN);
    rc = mmio_poll_32(
        MCXN_SCG_SOSCCSR, MCXN_SCG_SOSCCSR_SOSCVLD, MCXN_SCG_SOSCCSR_SOSCVLD, MMIO_POLL_PLL_LOCK);
    if (rc != PB_OK)
        return rc;

    /* PLL0, powered off while it is set up */
    mmio_clrbits_32(MCXN_SCG_APLLCSR, MCXN_SCG_APLLCSR_PWREN | MCXN_SCG_APLLCSR_CLKEN);
    mmio_write_32(MCXN_SCG_APLLCTRL,
                  MCXN_SCG_APLLCTRL_SOURCE_SOSC | MCXN_SCG_APLLCTRL_SELI(27) |
                      MCXN_SCG_APLLCTRL_SELP(13));
    mmio_write_32(MCXN_SCG_APLLNDIV, PLL0_NDIV);
    mmio_write_32(MCXN_SCG_APLLNDIV, PLL0_NDIV | MCXN_SCG_APLL_DIV_REQ);
    mmio_write_32(MCXN_SCG_APLLPDIV, PLL0_PDIV);
    mmio_write_32(MCXN_SCG_APLLPDIV, PLL0_PDIV | MCXN_SCG_APLL_DIV_REQ);
    mmio_write_32(MCXN_SCG_APLLMDIV, PLL0_MDIV);
    mmio_write_32(MCXN_SCG_APLLMDIV, PLL0_MDIV | MCXN_SCG_APLL_DIV_REQ);
    mmio_write_32(MCXN_SCG_APLLSSCG0, 0);
    mmio_write_32(MCXN_SCG_APLLSSCG1, 0);
    /* Its lock time: 500 us of the reference plus 300 of its cycles */
    mmio_write_32(MCXN_SCG_TRIM_LOCK, MCXN_SCG_TRIM_UNLOCK);
    mmio_write_32(MCXN_SCG_APLLLOCK_CNFG, PLL0_REF_HZ / 2000 + 300);
    mmio_setbits_32(MCXN_SCG_APLLCSR, MCXN_SCG_APLLCSR_PWREN | MCXN_SCG_APLLCSR_CLKEN);
    rc = mmio_poll_32(
        MCXN_SCG_APLLCSR, MCXN_SCG_APLLCSR_LOCK, MCXN_SCG_APLLCSR_LOCK, MMIO_POLL_PLL_LOCK);
    if (rc != PB_OK)
        return rc;

    /* The core on PLL0, AHBCLKDIV / 1 */
    mmio_write_32(MCXN_SYSCON_AHBCLKDIV, MCXN_CLKDIV_DIV(0));
    mmio_clrsetbits_32(MCXN_SCG_RCCR, MCXN_SCG_RCCR_SCS(0xf), MCXN_SCG_RCCR_SCS(MCXN_SCG_SCS_APLL));
    return mmio_poll_32(MCXN_SCG_CSR,
                        MCXN_SCG_RCCR_SCS(0xf),
                        MCXN_SCG_RCCR_SCS(MCXN_SCG_SCS_APLL),
                        MMIO_POLL_HANDSHAKE);
}
#endif

/*
 * The core clock: 150 MHz from the board's crystal (CONFIG_MCXN_SOSC_HZ),
 * else as the ROM left it, on FIRC.
 */
/*
 * The crypto engine (crypto.md 2): ELS for what it has, the core sets Mbed
 * TLS up for the rest (D-086). Its clock is on after the ROM; its keystore
 * keeps the ROM's keys (SRM 9.9). An engine that didn't come up is no reason
 * to reset: pb's status says so, and the boot is refused before the load
 * (platform.md 2.3); command mode runs.
 */
static enum plat_crypto_engine crypto_init(void)
{
#ifdef CONFIG_DRIVERS_NXP_ELS
    int rc;

    mcxn_clock_gate_open(MCXN_GATE_ELS);
    rc = nxp_els_init(MCXN_ELS_BASE);

    if (rc != PB_OK) {
        LOG_ERR("ELS init failed (%i)", rc);
        return PLAT_CRYPTO_ENGINE_FAILED;
    }

    return PLAT_CRYPTO_ENGINE_OK;
#else
    return PLAT_CRYPTO_ENGINE_NONE;
#endif
}

int plat_init(void)
{
#if CONFIG_MCXN_SOSC_HZ != 0
    int rc = clocks_init();

    if (rc != PB_OK)
        return rc;
#endif

    status.crypto_engine = crypto_init();
    return PB_OK;
}

#ifdef CONFIG_MCXN_CM_USB1
/*
 * Command mode's USB (platform.md 3.10): USB1, the high-speed controller.
 * Its PHY's PLL makes 480 MHz from the crystal, set up as NXP's
 * CLOCK_EnableUsbhsPhyPllClock() and USB_EhciPhyInit() do (MCUXpresso SDK):
 * the PLL's divider by its multiplier (20 for 24 MHz), the trims the IFR
 * has overridden, low-speed devices through a hub, and NXP's board values
 * for the transmitter's calibration. The controller is the i.MX's ChipIdea
 * (imx_ci_udc), its registers where the i.MX RT has them.
 */
static int usb_pll_div_sel(unsigned int multiplier)
{
    static const uint8_t multipliers[] = { 15, 16, 20, 22, 24, 25, 30, 40 };

    for (unsigned int i = 0; i < ARRAY_SIZE(multipliers); i++) {
        if (multipliers[i] == multiplier)
            return (int)i;
    }

    return -PB_ERR_PARAM;
}

int plat_cm_init(void)
{
    const uintptr_t phy = MCXN_USBPHY_BASE;
    int div_sel = usb_pll_div_sel(480000000u / CONFIG_MCXN_SOSC_HZ);
    int rc;

    if (div_sel < 0 || 480000000u % CONFIG_MCXN_SOSC_HZ != 0)
        return -PB_ERR_PARAM;

    /* The PHY's analog supply: SCG's LDO, on with the crystal */
    rc = mmio_poll_32(
        MCXN_SCG_LDOCSR, MCXN_SCG_LDOCSR_VOUT_OK, MCXN_SCG_LDOCSR_VOUT_OK, MMIO_POLL_HANDSHAKE);
    if (rc != PB_OK)
        return rc;

    mmio_setbits_32(MCXN_SYSCON_CLOCK_CTRL,
                    MCXN_CLOCK_CTRL_CLKIN_ENA | MCXN_CLOCK_CTRL_CLKIN_ENA_FM_USBH_LPT);
    rc = mcxn_clock_enable(MCXN_GATE_USB_HS);
    if (rc != PB_OK)
        return rc;
    rc = mcxn_clock_enable(MCXN_GATE_USB_HS_PHY);
    if (rc != PB_OK)
        return rc;

    mmio_write_32(phy + MCXN_USBPHY_CTRL_CLR, MCXN_USBPHY_CTRL_SFTRST);
    mmio_write_32(phy + MCXN_USBPHY_ANACTRL_SET, MCXN_USBPHY_ANACTRL_LVI_EN);
    mmio_write_32(phy + MCXN_USBPHY_PLL_SIC_SET, MCXN_USBPHY_PLL_REG_ENABLE);
    pb_delay_us(15);
    mmio_write_32(phy + MCXN_USBPHY_PLL_SIC_SET, MCXN_USBPHY_PLL_POWER);
    mmio_clrsetbits_32(
        phy + MCXN_USBPHY_PLL_SIC, MCXN_USBPHY_PLL_DIV_SEL_MASK, MCXN_USBPHY_PLL_DIV_SEL(div_sel));
    mmio_write_32(phy + MCXN_USBPHY_PLL_SIC_CLR, MCXN_USBPHY_PLL_BYPASS);
    mmio_write_32(phy + MCXN_USBPHY_PLL_SIC_SET, MCXN_USBPHY_PLL_EN_USB_CLKS);
    mmio_write_32(phy + MCXN_USBPHY_CTRL_CLR, MCXN_USBPHY_CTRL_CLKGATE);
    mmio_write_32(phy + MCXN_USBPHY_PWD, 0);
    rc = mmio_poll_32(
        phy + MCXN_USBPHY_PLL_SIC, MCXN_USBPHY_PLL_LOCK, MCXN_USBPHY_PLL_LOCK, MMIO_POLL_PLL_LOCK);
    if (rc != PB_OK)
        return rc;

    mmio_write_32(phy + MCXN_USBPHY_TRIM_OVERRIDE_EN, 0x1f);
    mmio_write_32(phy + MCXN_USBPHY_CTRL_SET,
                  MCXN_USBPHY_CTRL_ENUTMILEVEL2 | MCXN_USBPHY_CTRL_ENUTMILEVEL3);
    mmio_write_32(phy + MCXN_USBPHY_PWD, 0);
    mmio_clrsetbits_32(phy + MCXN_USBPHY_TX,
                       MCXN_USBPHY_TX_CAL_MASK,
                       MCXN_USBPHY_TX_D_CAL(4) | MCXN_USBPHY_TX_TXCAL45DP(7) |
                           MCXN_USBPHY_TX_TXCAL45DM(7));

    return imx_ci_udc_init(MCXN_USBHS_BASE);
}
#endif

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

#ifdef CONFIG_PB_COPIES
/*
 * pb's two copies (platform.md 5.5, plat-mcxn.md 2): bank 0's is the one the
 * ROM prefers, both being signed without a version; bank 1's runs while the
 * remap is on. The copies' room is the remap's, (N + 1) x 32 KiB.
 */
int plat_pb_copies(struct plat_pb_copies *out)
{
    const uint32_t *running = (const uint32_t *)PB_ENTRY;
    uint32_t remap = mmio_read_32(MCXN_NPX_REMAP);
    uint32_t cmpa0 = 0;
    uint32_t cfg = 0;
    uint32_t count = 0;
    uint32_t length;
    size_t room;
    size_t need =
        ((size_t)PB_SIZE + NXP_MSF1_SECTOR_SIZE - 1) / NXP_MSF1_SECTOR_SIZE * NXP_MSF1_SECTOR_SIZE;
    int rc;

    rc = mcxn_ifr_fuse_read(&mcxn_ifr_rom_io, MCXN_FUSE_CMPA(0), &cmpa0);

    if (rc == PB_OK)
        rc = mcxn_ifr_fuse_read(&mcxn_ifr_rom_io, MCXN_FUSE_CMPA(MCXN_CMPA_FLASH_CFG), &cfg);

    if (rc == PB_OK)
        rc = mcxn_ifr_fuse_read(
            &mcxn_ifr_rom_io, MCXN_FUSE_CFPA(MCXN_CFPA_ERR_AUTH_FAIL_COUNT), &count);

    if (rc != PB_OK)
        return rc;

    room = (MCXN_CMPA_FLASH_REMAP_SIZE(cfg) + 1u) * MCXN_REMAP_BLOCK;
    length = running[MCXN_IMAGE_LENGTH / 4];

    out->preferred = MCXN_NPX_REMAP_LIM(remap) == 0;
    /* The ROM ignores a CMPA without its header, and a FLASH_REMAP_SIZE of 0
     * is no dual image boot */
    out->configured = (cmpa0 >> 16) == MCXN_CMPA_HEADER && MCXN_CMPA_FLASH_REMAP_SIZE(cfg) != 0 &&
                      room >= need;
    out->length = (length == 0xffffffffu) ? 0 : (size_t)length;
    out->rom_word = count;
    return PB_OK;
}

#ifdef CONFIG_PB_TRIAL_UPDATE
/* The other bank's copy, once: runBootloader() with its image index, 1 from
 * bank 0 (plat-mcxn.md 2). Nothing is stopped: the ROM's boot starts over,
 * and the watchdog runs on, so a copy that hangs is reset */
int plat_pb_copy_start(void)
{
    struct plat_pb_copies f;
    int rc = plat_pb_copies(&f);

    if (rc != PB_OK)
        return rc;

    if (!f.preferred || !f.configured)
        return -PB_ERR_STATE;

    plat_wdog_kick();
    mcxn_rom_run_bootloader(MCXN_RUN_BOOTLOADER_INDEX(1));
    return -PB_ERR;
}
#endif
#endif

/*
 * The flash remap is locked (REMAPLK, plat-mcxn.md 4.3): the next stage
 * can't change which copy of pb is where in the map. The flash's access
 * control and the debug access come with the port's later steps.
 */
int plat_lockdown(void)
{
    mmio_write_32(MCXN_NPX_REMAP, MCXN_NPX_REMAP_LOCK);

    if (!(mmio_read_32(MCXN_NPX_REMAP) & MCXN_NPX_REMAP_REMAPLK)) {
        LOG_ERR("The flash remap didn't lock");
        return -PB_ERR_STATE;
    }

    return PB_OK;
}

/*
 * Key revocation isn't the port's yet (platform.md 4.1): the ROM's RoT keys
 * and their revocation bits are in the CFPA (SRM 9.4.2), which pb doesn't
 * revoke in yet. Every key of the board's is active and none can be revoked,
 * as on a SoC whose revocation pb doesn't support: revoke_key refuses
 * (plat-mcxn.md 4.2).
 */
static int read_key_status(const struct rot_key *key)
{
    (void)key;
    return PB_OK;
}

static int revoke_key(const struct rot_key *key)
{
    (void)key;
    return -PB_ERR_NOT_SUPPORTED;
}

const struct rot_config plat_rot = {
    .revoke_key = revoke_key,
    .read_key_status = read_key_status,
    .revoke_slots = 0,
};

/*
 * The life cycle and the configuration on the CMPA and the CFPA
 * (plat-mcxn.md 4.1, ifr.c). No lock and no EOL yet: they move LC_STATE in
 * the OTP, with a product's provisioning procedure (-PB_ERR_NOT_SUPPORTED)
 */
static slc_t mcxn_slc_read_status(void)
{
    return mcxn_ifr_slc_read_status(&mcxn_ifr_rom_io);
}

static int mcxn_slc_fuse_read(uint32_t index, uint32_t *value)
{
    return mcxn_ifr_fuse_read(&mcxn_ifr_rom_io, index, value);
}

static int mcxn_slc_fuse_write(uint32_t index, uint32_t value)
{
    return mcxn_ifr_fuse_write(&mcxn_ifr_rom_io, index, value);
}

const struct slc_ops plat_slc = {
    .read_status = mcxn_slc_read_status,
    .fuse_read = mcxn_slc_fuse_read,
    .fuse_write = mcxn_slc_fuse_write,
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
#if CONFIG_MCXN_SOSC_HZ != 0
    else if (scs == MCXN_SCG_SCS_APLL)
        src_hz = CONFIG_MCXN_SOSC_HZ / PLL0_NDIV * PLL0_MDIV / (2 * PLL0_PDIV);
#endif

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
