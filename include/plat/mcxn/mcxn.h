/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * NXP MCX N (N24x, N54x, N94x): the registers the platform and its boards
 * use, at their Secure aliases (bit 28 set), as pb runs in the Secure state.
 * Sources: MCX N Reference Manual (RM) Rev. 7 and NXP's device headers
 * (MCUXpresso SDK, MCXN247).
 */

#ifndef INCLUDE_PLAT_MCXN_MCXN_H
#define INCLUDE_PLAT_MCXN_MCXN_H

/* System memory map (RM Table 16), Secure aliases */
#define MCXN_FLASH_BASE                       0x10000000 /* 2 MiB, two 1 MiB banks */
#define MCXN_FLASH_SIZE                       0x200000
#define MCXN_FLASH_NS_BASE                    0x00000000 /* The same flash, Non-secure */
#define MCXN_IFR0_BANK0_BASE                  0x11000000 /* Flash bank 0 IFR 0, 32 KiB */
#define MCXN_IFR1_BANK0_BASE                  0x11100000 /* Flash bank 0 IFR 1, 8 KiB */
#define MCXN_ROM_API_TREE                     0x1303fc00 /* The ROM's API table (SRM 6.2.1) */
#define MCXN_SRAM_BASE                        0x30000000 /* RAMA up */
#define MCXN_SRAM_END                         CONFIG_MCXN_SRAM_END /* By the part's RAM (Kconfig) */

/* The device's 128-bit UUID, in bank 0's IFR 1 (RM 13.2.2.11, ffr_get_uuid) */
#define MCXN_UUID                             MCXN_IFR1_BANK0_BASE

/* The protected flash region in bank 0's IFR 0 (RM 8.5, SRM 9.4): the CFPA's
 * ping and pong pages and the CMPA, 512 bytes each */
#define MCXN_CFPA_PING                        (MCXN_IFR0_BANK0_BASE + 0x0000)
#define MCXN_CFPA_PONG                        (MCXN_IFR0_BANK0_BASE + 0x2000)
#define MCXN_CMPA                             (MCXN_IFR0_BANK0_BASE + 0x4000)

/*
 * The fuse index of plat_slc (platform.md 4.2, plat-mcxn.md 4.1): a word of
 * the CMPA or of the CFPA's newer page. pb writes no OTP word. The RKTH is
 * the CMPA's words 0x18 to 0x1f (0x0100_4060, SHA-256), its bytes in the
 * hash's order: a word is the hash's bytes 4n to 4n + 3, little-endian.
 */
#define MCXN_FUSE_CMPA(w)                     (0x10000u | (w))
#define MCXN_FUSE_CFPA(w)                     (0x20000u | (w))
#define MCXN_FUSE_SRK(n)                      MCXN_FUSE_CMPA(0x18u + (n))

/* NPX0 (SRM 24.6.1.5): for the ROM's dual image boot, REMAP's LIM is the
 * CMPA's FLASH_REMAP_SIZE while the remap is on, and 0 while it is off. A
 * write of 0xXXXXC3C3 sets REMAPLK, sticky until a reset */
#define MCXN_NPX0_BASE                        0x500cc000
#define MCXN_NPX_REMAP                        (MCXN_NPX0_BASE + 0x20)
#define MCXN_NPX_REMAP_LIM(v)                 (((v) >> 16) & 0x1fu)
#define MCXN_NPX_REMAP_REMAPLK                (1u << 0)
#define MCXN_NPX_REMAP_LOCK                   0x0000c3c3u

/* SYSCON0 */
#define MCXN_SYSCON_BASE                      0x50000000
#define MCXN_SYSCON_PRESETCTRLCLR(n)          (MCXN_SYSCON_BASE + 0x140 + 4 * (n))
#define MCXN_SYSCON_PRESETCTRL(n)             (MCXN_SYSCON_BASE + 0x100 + 4 * (n))
#define MCXN_SYSCON_AHBCLKCTRLSET(n)          (MCXN_SYSCON_BASE + 0x220 + 4 * (n))
#define MCXN_SYSCON_CTIMERCLKSEL(n)           (MCXN_SYSCON_BASE + 0x26c + 4 * (n))
#define MCXN_SYSCON_FCCLKSEL(n)               (MCXN_SYSCON_BASE + 0x2b0 + 4 * (n))
#define MCXN_SYSCON_AHBCLKDIV                 (MCXN_SYSCON_BASE + 0x380)
#define MCXN_SYSCON_NVM_CTRL                  (MCXN_SYSCON_BASE + 0x400)
#define MCXN_NVM_CTRL_CLR_FLASH_CACHE         (1u << 5)
#define MCXN_SYSCON_FLEXSPICLKSEL             (MCXN_SYSCON_BASE + 0x4a8)
#define MCXN_SYSCON_FLEXSPICLKDIV             (MCXN_SYSCON_BASE + 0x4ac)
#define MCXN_SYSCON_LPCAC_CTRL                (MCXN_SYSCON_BASE + 0x824)
#define MCXN_LPCAC_CTRL_CLR_LPCAC             (1u << 1)
#define MCXN_SYSCON_WDT0CLKDIV                (MCXN_SYSCON_BASE + 0x38c) /* Halted out of reset */
#define MCXN_SYSCON_CTIMERCLKDIV(n)           (MCXN_SYSCON_BASE + 0x3d0 + 4 * (n))
#define MCXN_SYSCON_FLEXCOMMCLKDIV(n)         (MCXN_SYSCON_BASE + 0x850 + 4 * (n))
#define MCXN_SYSCON_CLOCK_CTRL                (MCXN_SYSCON_BASE + 0xa18)
#define MCXN_CLOCK_CTRL_FRO1MHZ_CLK_ENA       (1u << 6) /* clk_1m to the clock generation */
#define MCXN_CLOCK_CTRL_CLKIN_ENA             (1u << 5)
#define MCXN_CLOCK_CTRL_FRO12MHZ_ENA          (1u << 3) /* FRO_12M to the flash, the LPTMRs */
#define MCXN_CLOCK_CTRL_CLKIN_ENA_FM_USBH_LPT (1u << 1)
#define MCXN_SYSCON_CTIMERGLOBALSTARTEN       (MCXN_SYSCON_BASE + 0xe40)
/* The RAM blocks' ECC (RM 4.4.1, 17.4.1.128), 0x3 out of reset. RAMA's is
 * its own; the others' bits take RAM blocks: RAMB's and RAMX's take RAMH,
 * or RAME1 on a part with 352 KB */
#define MCXN_SYSCON_ECC_ENABLE_CTRL           (MCXN_SYSCON_BASE + 0xe44)
#define MCXN_ECC_ENABLE_RAMA                  (1u << 0)
#define MCXN_ECC_ENABLE_RAMB_RAMX             (1u << 1)
#define MCXN_SYSCON_DEVICE_ID0                (MCXN_SYSCON_BASE + 0xff8)
#define MCXN_SYSCON_DIEID                     (MCXN_SYSCON_BASE + 0xffc)
#define MCXN_SYSCON_ELS_AS_BOOT_LOG(n)        (MCXN_SYSCON_BASE + 0x9e8 + 4 * (n)) /* The ROM's */
#define MCXN_SYSCON_ELS_OTP_LC_STATE          (MCXN_SYSCON_BASE + 0x980) /* SRM 11.4.1.117 */
#define MCXN_SYSCON_ELS_OTP_LC_STATE_DP       (MCXN_SYSCON_BASE + 0x984)

/* A clock divider (SYSCON *CLKDIV): DIV + 1, held in reset or halted */
#define MCXN_CLKDIV_DIV(x)                    ((x) & 0xff)
#define MCXN_CLKDIV_RESET                     (1u << 29)
#define MCXN_CLKDIV_HALT                      (1u << 30)
#define MCXN_CLKDIV_UNSTAB                    (1u << 31)

/* A block's clock gate and its reset have the same register index and bit
 * (AHBCLKCTRLn, PRESETCTRLn): mcxn_clock_enable() opens one and releases the
 * other */
#define MCXN_GATE_PORT0                       0, 13
#define MCXN_GATE_PORT1                       0, 14
#define MCXN_GATE_PORT3                       0, 16
#define MCXN_GATE_PORT4                       0, 17
#define MCXN_GATE_GPIO(n)                     0, (19 + (n)) /* GPIO0 to GPIO4 */
#define MCXN_GATE_FLEXSPI                     0, 11
#define MCXN_GATE_LP_FLEXCOMM(n)              1, (11 + (n))
#define MCXN_GATE_CTIMER0                     1, 26
#define MCXN_GATE_USB_HS                      2, 16
#define MCXN_GATE_USB_HS_PHY                  2, 17
/* A gate without a reset of its own: mcxn_clock_gate_open() */
#define MCXN_GATE_WWDT0                       0, 28

/* Clock selects */
#define MCXN_CTIMERCLKSEL_FRO12M              4
#define MCXN_FCCLKSEL_FRO12M                  2
#define MCXN_FLEXSPICLKSEL_NONE               0
#define MCXN_FLEXSPICLKSEL_PLL0               1

/* ELS (S50): its registers, its clock gate (SYSCON AHBCLKCTRL2 bit 18) */
#define MCXN_ELS_BASE                         0x50054000
#define MCXN_GATE_ELS                         2, 18

/* FlexSPI0: the registers; its IP commands need no AHB window */
#define MCXN_FLEXSPI0_BASE                    0x500c8000

/* SCG0: the system clock generator */
#define MCXN_SCG_BASE                         0x50044000
#define MCXN_SCG_CSR                          (MCXN_SCG_BASE + 0x010)
#define MCXN_SCG_CSR_SCS(x)                   (((x) >> 24) & 0xf)
#define MCXN_SCG_SCS_SIRC                     2
#define MCXN_SCG_SCS_FIRC                     3
#define MCXN_SCG_SIRCCSR                      (MCXN_SCG_BASE + 0x200)
#define MCXN_SCG_SIRCCSR_PERIPH_EN            (1u << 5) /* FRO_12M to the peripherals */
#define MCXN_SCG_FIRCCFG                      (MCXN_SCG_BASE + 0x308)
#define MCXN_SCG_FIRCCFG_144MHZ               (1u << 0) /* else 48 MHz */

#define MCXN_SCG_TRIM_LOCK                    (MCXN_SCG_BASE + 0x008)
#define MCXN_SCG_TRIM_UNLOCK                  0x5a5a0001
#define MCXN_SCG_RCCR                         (MCXN_SCG_BASE + 0x014)
#define MCXN_SCG_RCCR_SCS(x)                  (((x) & 0xf) << 24)
#define MCXN_SCG_SCS_APLL                     5
#define MCXN_SCG_SOSCCSR                      (MCXN_SCG_BASE + 0x100)
#define MCXN_SCG_SOSCCSR_SOSCEN               (1u << 0)
#define MCXN_SCG_SOSCCSR_SOSCCM               (1u << 16) /* The clock monitor */
#define MCXN_SCG_SOSCCSR_LK                   (1u << 23)
#define MCXN_SCG_SOSCCSR_SOSCVLD              (1u << 24)
#define MCXN_SCG_SOSCCSR_SOSCERR              (1u << 26)
#define MCXN_SCG_SOSCCFG                      (MCXN_SCG_BASE + 0x108)
#define MCXN_SCG_SOSCCFG_EREFS                (1u << 2) /* A crystal, not an external clock */
#define MCXN_SCG_SOSCCFG_RANGE(x)             (((x) & 0x3) << 4)
#define MCXN_SCG_APLLCSR                      (MCXN_SCG_BASE + 0x500)
#define MCXN_SCG_APLLCSR_PWREN                (1u << 0)
#define MCXN_SCG_APLLCSR_CLKEN                (1u << 1)
#define MCXN_SCG_APLLCSR_LOCK                 (1u << 24)
#define MCXN_SCG_APLLCTRL                     (MCXN_SCG_BASE + 0x504)
#define MCXN_SCG_APLLCTRL_SELI(x)             (((x) & 0x3f) << 4)
#define MCXN_SCG_APLLCTRL_SELP(x)             (((x) & 0x1f) << 10)
#define MCXN_SCG_APLLCTRL_SOURCE_SOSC         (0u << 25)
#define MCXN_SCG_APLLNDIV                     (MCXN_SCG_BASE + 0x50c)
#define MCXN_SCG_APLLMDIV                     (MCXN_SCG_BASE + 0x510)
#define MCXN_SCG_APLLPDIV                     (MCXN_SCG_BASE + 0x514)
#define MCXN_SCG_APLL_DIV_REQ                 (1u << 31) /* Latches NDIV, MDIV, PDIV */
#define MCXN_SCG_APLLLOCK_CNFG                (MCXN_SCG_BASE + 0x518)
#define MCXN_SCG_APLLSSCG0                    (MCXN_SCG_BASE + 0x524)
#define MCXN_SCG_APLLSSCG1                    (MCXN_SCG_BASE + 0x528)
#define MCXN_SCG_LDOCSR                       (MCXN_SCG_BASE + 0x800)
#define MCXN_SCG_LDOCSR_LDOEN                 (1u << 0)
#define MCXN_SCG_LDOCSR_VOUT_OK               (1u << 31)

/* SPC0: the regulators (RM 37) */
#define MCXN_SPC_BASE                         0x50045000
#define MCXN_SPC_SC                           (MCXN_SPC_BASE + 0x010)
#define MCXN_SPC_SC_BUSY                      (1u << 0)
#define MCXN_SPC_SRAMCTL                      (MCXN_SPC_BASE + 0x040)
#define MCXN_SPC_SRAMCTL_VSM_1V2              0x3
#define MCXN_SPC_SRAMCTL_REQ                  (1u << 30)
#define MCXN_SPC_SRAMCTL_ACK                  (1u << 31)
#define MCXN_SPC_ACTIVE_CFG                   (MCXN_SPC_BASE + 0x100)
#define MCXN_SPC_CORELDO_DS_MASK              (0x1u << 0)
#define MCXN_SPC_CORELDO_DS_NORMAL            (0x1u << 0)
#define MCXN_SPC_CORELDO_LVL_MASK             (0x3u << 2)
#define MCXN_SPC_CORELDO_LVL_OD               (0x3u << 2) /* Overdrive, 1.2 V */
#define MCXN_SPC_DCDC_DS_MASK                 (0x3u << 8)
#define MCXN_SPC_DCDC_DS_NORMAL               (0x2u << 8)
#define MCXN_SPC_DCDC_LVL_MASK                (0x3u << 10)
#define MCXN_SPC_DCDC_LVL_OD                  (0x3u << 10) /* Overdrive, 1.2 V */

#define MCXN_SPC_GLITCH_DETECT_DISABLE        (1u << 12) /* In ACTIVE_CFG */
#define MCXN_SPC_GLITCH_DETECT_SC             (MCXN_SPC_BASE + 0x144)
#define MCXN_SPC_VD_STAT                      (MCXN_SPC_BASE + 0x130)
#define MCXN_SPC_GLITCH_DETECT_SC_LOCK        (1u << 16)

/* The glitch detectors' reset (SRM Rev. 7, 19.1, the ITRC's IN0 and IN9):
 * the ITRC's CHIP_RESET output (OUT_SEL[4][0..1]), GDET0 and GDET1 */
#define MCXN_ITRC_BASE                        0x50026000
#define MCXN_ITRC_STATUS                      (MCXN_ITRC_BASE + 0x0)
#define MCXN_ITRC_STATUS1                     (MCXN_ITRC_BASE + 0x4)
#define MCXN_ITRC_OUT_SEL(o, y)               (MCXN_ITRC_BASE + 0x8 + 8 * (o) + 4 * (y))
#define MCXN_ITRC_CHIP_RESET                  4
#define MCXN_ITRC_IN_SEL(in, x)               (((x) & 0x3u) << (2 * (in)))
#define MCXN_ITRC_IN_GDET                     0 /* GDET0 and GDET1 */
#define MCXN_ITRC_IN_AGDET                    9 /* The SPC's VDD_CORE glitch detect */
#define MCXN_ITRC_SEL_OFF                     2 /* NXP's SystemInit() */
#define MCXN_GDET0_BASE                       0x50024000
#define MCXN_GDET1_BASE                       0x50025000
#define MCXN_GDET_ENABLE1                     0x8

/* FMU0: the flash's wait states */
#define MCXN_FMU_BASE                         0x50043000
#define MCXN_FMU_FCTRL                        (MCXN_FMU_BASE + 0x008)
#define MCXN_FMU_FCTRL_RWSC(x)                ((x) & 0xf)
#define MCXN_FMU_FCTRL_RWSC_MASK              0xf

/* CMC0: the core mode controller, the reset's cause */
#define MCXN_CMC_BASE                         0x50048000
#define MCXN_CMC_SRS                          (MCXN_CMC_BASE + 0x080)
#define MCXN_CMC_SSRS                 (MCXN_CMC_BASE + 0x088) /* Since the last cold reset */
#define MCXN_CMC_MR0                  (MCXN_CMC_BASE + 0x0a0) /* ISPMODE_n at the reset */
#define MCXN_CMC_SRS_POR              (1u << 1)
#define MCXN_CMC_SRS_VD               (1u << 2)
#define MCXN_CMC_SRS_WARM             (1u << 4)
#define MCXN_CMC_SRS_FATAL            (1u << 5)
#define MCXN_CMC_SRS_PIN              (1u << 8)
#define MCXN_CMC_SRS_DAP              (1u << 9)
#define MCXN_CMC_SRS_WWDT0            (1u << 13)
#define MCXN_CMC_SRS_SW               (1u << 14)
#define MCXN_CMC_SRS_LOCKUP           (1u << 15)
#define MCXN_CMC_SRS_WWDT1            (1u << 25)
#define MCXN_CMC_SRS_CDOG0            (1u << 26)
#define MCXN_CMC_SRS_CDOG1            (1u << 27)
#define MCXN_CMC_SRS_JTAG             (1u << 28)
#define MCXN_CMC_SRS_SECVIO           (1u << 30)
#define MCXN_CMC_SRS_TAMPER           (1u << 31)

/* USB1, the high-speed controller (a ChipIdea) and its PHY */
#define MCXN_USBHS_BASE               0x5010b000
#define MCXN_USBPHY_BASE              0x5010a000
#define MCXN_USBPHY_PWD               0x000
#define MCXN_USBPHY_TX                0x010
#define MCXN_USBPHY_TX_D_CAL(x)       ((x) & 0xf)
#define MCXN_USBPHY_TX_TXCAL45DM(x)   (((x) & 0xf) << 8)
#define MCXN_USBPHY_TX_TXCAL45DP(x)   (((x) & 0xf) << 16)
#define MCXN_USBPHY_TX_CAL_MASK       0x000f0f0f
#define MCXN_USBPHY_CTRL_SET          0x034
#define MCXN_USBPHY_CTRL_CLR          0x038
#define MCXN_USBPHY_CTRL_ENUTMILEVEL2 (1u << 14)
#define MCXN_USBPHY_CTRL_ENUTMILEVEL3 (1u << 15)
#define MCXN_USBPHY_CTRL_CLKGATE      (1u << 30)
#define MCXN_USBPHY_CTRL_SFTRST       (1u << 31)
#define MCXN_USBPHY_VERSION           0x080
#define MCXN_USBPHY_PLL_SIC           0x0a0
#define MCXN_USBPHY_PLL_SIC_SET       0x0a4
#define MCXN_USBPHY_PLL_SIC_CLR       0x0a8
#define MCXN_USBPHY_PLL_EN_USB_CLKS   (1u << 6)
#define MCXN_USBPHY_PLL_POWER         (1u << 12)
#define MCXN_USBPHY_PLL_BYPASS        (1u << 16)
#define MCXN_USBPHY_PLL_REG_ENABLE    (1u << 21)
#define MCXN_USBPHY_PLL_DIV_SEL(x)    (((x) & 0x7) << 22)
#define MCXN_USBPHY_PLL_DIV_SEL_MASK  (0x7u << 22)
#define MCXN_USBPHY_PLL_LOCK          (1u << 31)
#define MCXN_USBPHY_ANACTRL_SET       0x104
#define MCXN_USBPHY_ANACTRL_LVI_EN    (1u << 1)
#define MCXN_USBPHY_TRIM_OVERRIDE_EN  0x130

/* WWDT0, from clk_1m (FRO_1M) through WDT0CLKDIV (RM Figure 147) */
#define MCXN_WWDT0_BASE               0x50016000
#define MCXN_WWDT0_CLK_HZ             1000000

/* CTIMER0, pb's tick */
#define MCXN_CTIMER0_BASE             0x5000c000
#define MCXN_CTIMER_TCR               0x04
#define MCXN_CTIMER_TCR_CEN           (1u << 0)
#define MCXN_CTIMER_TCR_CRST          (1u << 1)
#define MCXN_CTIMER_TC                0x08
#define MCXN_CTIMER_PR                0x0c

/* PORTn: pin control */
#define MCXN_PORT_BASE(n)             (0x50116000 + 0x1000 * (n))
#define MCXN_PORT_PCR(n, pin)         (MCXN_PORT_BASE(n) + 0x80 + 4 * (pin))
#define MCXN_PCR_PS_UP                (1u << 0)
#define MCXN_PCR_PE                   (1u << 1)
#define MCXN_PCR_SRE                  (1u << 3) /* Slow slew rate; 0: fast */
#define MCXN_PCR_DSE                  (1u << 6) /* High drive; 0: low */
#define MCXN_PCR_MUX(x)               (((x) & 0xf) << 8)
#define MCXN_PCR_IBE                  (1u << 12) /* Input buffer: off out of reset */

/* GPIOn, n 0 to 4: the pins' data, one bit per pin (RM, RGPIO) */
#define MCXN_GPIO_BASE(n)             (0x50096000 + 0x2000 * (n))
#define MCXN_GPIO_PSOR(n)             (MCXN_GPIO_BASE(n) + 0x44) /* Set */
#define MCXN_GPIO_PCOR(n)             (MCXN_GPIO_BASE(n) + 0x48) /* Clear */
#define MCXN_GPIO_PTOR(n)             (MCXN_GPIO_BASE(n) + 0x4c) /* Toggle */
#define MCXN_GPIO_PDDR(n)             (MCXN_GPIO_BASE(n) + 0x54) /* 1: output */

/* LP_FLEXCOMMn: the LPUART's registers at the base, PSELID at 0xff8 */
#define MCXN_LP_FLEXCOMM_BASE(n) \
    ((n) < 4 ? 0x50092000 + 0x1000 * (n) : 0x500b4000 + 0x1000 * ((n) - 4))
#define MCXN_LP_FLEXCOMM_PSELID 0xff8
#define MCXN_PSELID_UART        1

#ifndef __ASSEMBLER__
#include <stdbool.h>
#include <stdint.h>

/**
 * Opens a block's clock gate and releases its reset, which the block has
 * from a power on (SYSCON AHBCLKCTRLn, PRESETCTRLn). For a board's blocks
 * too: its console's LP_FLEXCOMM and PORT.
 *
 * @return PB_OK, or -PB_ERR_TIMEOUT when the reset doesn't release
 */
int mcxn_clock_enable(unsigned int reg, unsigned int bit);

/** Opens a block's clock gate only (SYSCON AHBCLKCTRLn) */
void mcxn_clock_gate_open(unsigned int reg, unsigned int bit);

/**
 * Sets a SYSCON clock divider to 'div' (the clock / (div + 1)) and lets it
 * run.
 *
 * @return PB_OK, or -PB_ERR_TIMEOUT when the divider doesn't settle
 */
int mcxn_clock_set_div(uintptr_t reg, unsigned int div);

/**
 * Registers the internal flash, MCXN_FLASH_SIZE from MCXN_FLASH_BASE, as a
 * block device of 8 KiB sectors (drivers/memc/nxp_msf1.h), with the board's
 * UUID for it. FRO_12M to the flash is turned on first: its program and
 * erase run on it (SYSCON CLOCK_CTRL, RM 17.4.1.108). The caches in front of it, the FMC's and the
 * LPCAC, are cleared after each erase and program.
 *
 * @return nxp_msf1_init()'s result
 */
int mcxn_flash_init(const unsigned char *uuid);

/** Clears the FMC's cache and the LPCAC, after a write to the flash */
void mcxn_flash_caches_clear(void);

/**
 * Whether pb runs from the copy the ROM doesn't prefer, bank 1's: the ROM's
 * dual image boot found bank 0's copy failing its check (plat-mcxn.md 2,
 * D-103). The platform logs it. For a board, which reports it to the next
 * stage with board_report_degraded() and says why in its status(): whoever
 * updates pb then writes bank 0's copy again.
 *
 * Valid from plat_early_init(): the ROM sets the remap before it starts pb.
 */
bool mcxn_pb_fallback_copy(void);
#endif

#endif
