/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The MCX N's life cycle and configuration (plat-mcxn.md 4.1): plat_slc's
 * read_status, fuse_read and fuse_write on the CMPA and the CFPA, the pages
 * in bank 0's IFR 0. The rules are here, the hardware is the caller's
 * (struct mcxn_ifr_io): the platform's, or a model in the unit tests.
 */

#ifndef INCLUDE_PLAT_MCXN_IFR_H
#define INCLUDE_PLAT_MCXN_IFR_H

#include <pb/slc.h>
#include <stdint.h>

/* A page of the CMPA or the CFPA: 512 bytes */
#define MCXN_IFR_PAGE_WORDS      128

/* The CMPA (SRM 9.4.1, the IFR map) */
#define MCXN_CMPA_HEADER         0x5963u /* Word 0, bits 31:16 */
/* The CFPA (SRM 9.4.2, the IFR map) */
#define MCXN_CFPA_HEADER         0x9635u /* Word 0, bits 31:16 */
#define MCXN_CFPA_VERSION_WORD   1
#define MCXN_CFPA_VERSION_MASK   0x00ffffffu /* Bits 31:24: IMG_UPD, CMPA_UPD, DICE_UPD */
/* Both pages: the CRC32 and the CMAC, which the ROM computes */
#define MCXN_IFR_CRC_WORD        0x7b /* 0x1ec */
#define MCXN_IFR_CMAC_WORD       0x7c /* 0x1f0 to 0x1ff */

/* LC_STATE (SRM 5.1.3, Table 11) */
#define MCXN_LC_DEVELOP          0x03
#define MCXN_LC_DEVELOP2         0x07
#define MCXN_LC_IN_FIELD         0x0f
#define MCXN_LC_IN_FIELD_LOCKED  0xcf
#define MCXN_LC_FIELD_RETURN_OEM 0x1f

enum mcxn_ifr_page {
    MCXN_IFR_CMPA,
    MCXN_IFR_CFPA_PING,
    MCXN_IFR_CFPA_PONG,
};

/**
 * The hardware. Reads can't fail: the pages are in the memory map. A write
 * returns PB_OK or the ROM's failure as -PB_ERR_IO.
 */
struct mcxn_ifr_io {
    /** The page's 128 words as the flash holds them */
    void (*read_page)(enum mcxn_ifr_page page, uint32_t words[MCXN_IFR_PAGE_WORDS]);
    /** The CMPA, erased and programmed (ffr_cust_factory_page_write) */
    int (*write_cmpa)(const uint32_t words[MCXN_IFR_PAGE_WORDS]);
    /** The CFPA's page that isn't active (ffr_infield_page_write) */
    int (*write_cfpa)(const uint32_t words[MCXN_IFR_PAGE_WORDS]);
    /** SYSCON ELS_OTP_LC_STATE and ELS_OTP_LC_STATE_DP, bits 7:0 */
    uint32_t (*read_lc_state)(void);
    uint32_t (*read_lc_state_dp)(void);
};

/** The hardware: the memory map and the ROM's flash driver (ifr_rom.c) */
extern const struct mcxn_ifr_io mcxn_ifr_rom_io;

/**
 * The life cycle (plat-mcxn.md 4.1)
 *
 * @return An enum slc, or -PB_ERR_STATE for a state pb doesn't know or
 *         an LC_STATE whose duplicate differs: no boot (system.md 4)
 */
slc_t mcxn_ifr_slc_read_status(const struct mcxn_ifr_io *io);

/**
 * A word of the configuration: index MCXN_FUSE_CMPA(w) or MCXN_FUSE_CFPA(w).
 * A CMPA that is erased, and a CFPA without a page with its header, read 0.
 *
 * @return PB_OK, or -PB_ERR_PARAM for an index that isn't one
 */
int mcxn_ifr_fuse_read(const struct mcxn_ifr_io *io, uint32_t index, uint32_t *value);

/**
 * Sets the value's bits in a word of the configuration: the page is read,
 * the word set and the page written, then the word read back.
 *
 * @return PB_OK; -PB_ERR_PARAM for an index that isn't one or a word pb
 *         never writes (the CRC, the CMAC, the CFPA's version, a CFPA_LC_STATE),
 *         nothing written; -PB_ERR_IO when the ROM failed or a bit isn't
 *         there after the write
 */
int mcxn_ifr_fuse_write(const struct mcxn_ifr_io *io, uint32_t index, uint32_t value);

#endif
