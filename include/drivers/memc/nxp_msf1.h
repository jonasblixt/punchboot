/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * NXP's on-chip flash, the flash memory unit (FMU, IP name MSF1), as on the
 * MCX N (RM Rev. 7, chapter 8). One block device of the whole flash, in
 * blocks of 4 KiB, read through the map and erased and programmed with the
 * FMU's commands.
 *
 * The block is half the erase unit, a sector of 8 KiB, so that a bpak
 * header, a partition's last 4 KiB, starts on a block (bio.md 2.3). An
 * erase covers whole sectors: an even number of blocks from an even block,
 * or it is refused (-PB_ERR_PARAM) and nothing is erased (bio.md 3.3).
 *
 * The longest time per unit (drivers.md 3), the MCX N data sheet's maxima
 * (Rev. 8.2, Table 42) with the margin of NXP_MSF1_*_TIMEOUT_us: two
 * blocks' erase is one Erase Sector (22 ms), a block's write 32 Program
 * Page (750 us each), a read a copy from the map. Every wait returns -PB_ERR_TIMEOUT at
 * its bound.
 *
 * A write programs only pages that were erased: a page that doesn't read
 * as erased, with data that isn't all ones, is refused (-PB_ERR_IO), since
 * programming bits twice without an erase overstresses the flash (RM 8.2).
 * Pages of all ones aren't programmed.
 *
 * The FMU's command timing runs on a clock of the SoC's (on the MCX N,
 * FRO_12M through SYSCON CLOCK_CTRL), which the platform turns on before
 * nxp_msf1_init(): without it a program or an erase never ends.
 *
 * What it leaves behind (bio.md 5): no command in flight, also after a
 * timeout, which aborts the command (FCTRL ABTREQ); the caches in front of
 * the flash cleared after each change. Nothing changes for good
 * but the flash's content.
 */

#ifndef INCLUDE_DRIVERS_MEMC_NXP_MSF1_H
#define INCLUDE_DRIVERS_MEMC_NXP_MSF1_H

#include <stddef.h>
#include <stdint.h>

#define NXP_MSF1_SECTOR_SIZE 8192 /* The erase unit */
#define NXP_MSF1_BLOCK_SIZE  4096 /* The block, half a sector */
#define NXP_MSF1_PAGE_SIZE   128 /* The program unit */

struct nxp_msf1_config {
    const char *name;
    const unsigned char *uuid; /*!< The board's for the device (board.md 8) */
    uintptr_t fmu_base; /*!< The FMU's registers */
    uintptr_t map_base; /*!< Where the flash is mapped: its reads, and the
                             writes a program or an erase takes */
    size_t size; /*!< Bytes, whole sectors */
    /** Clears what caches the flash in front of the core, after an erase or
     *  a program and before the flash is read again (RM 4.6.1.2). The
     *  platform's; NULL: there is nothing */
    void (*caches_clear)(void);
    /** A range no write and no erase is taken for, from 'protected_offset'
     *  in the flash, whole sectors: where pb runs in place, pb itself
     *  (platform.md 5.4). 0 bytes: none */
    uintptr_t protected_offset;
    size_t protected_size;
};

/**
 * Register the flash as a block device
 *
 * The flash is writable and visible, with BIO_FLAG_ERASE_BEFORE_WRITE.
 * The configuration is kept, not copied.
 *
 * @return PB_OK,
 *        -PB_ERR_PARAM for a size of 0 or one that isn't whole sectors,
 *        -PB_ERR_IO when the FMU reports that it didn't initialise (FSTAT
 *         FAIL with CCIF set: it takes no commands, RM 8.5),
 *        -PB_ERR_TIMEOUT when its initialisation doesn't end,
 *         or bio's error
 */
int nxp_msf1_init(const struct nxp_msf1_config *config);

#endif
