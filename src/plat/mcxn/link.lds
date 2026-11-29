/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Where pb and its buffers are is the board's, from its makefile.mk
 * (platform.md 5.1): PB_ENTRY, PB_SIZE, PB_BUFFERS_BASE and _SIZE. The
 * addresses here are the SoC's, at their Secure aliases. No DRAM.
 */

/* The SRAM, to MCXN_SRAM_END, which the build gives by the part's RAM
 * (CONFIG_MCXN_RAM_*, makefile.mk; RM Table 17). With 512 KB: RAMA to RAMH,
 * to 0x30068000. With 352 KB: RAMA to RAME, to 0x30040000. The last block
 * of each, RAMH or RAME1, holds the ECC of RAMB and RAMX out of reset and
 * is a bus fault then (Table 16, note 3): the load stub turns that ECC off
 * before it copies pb, and plat_early_init() does for a pb without it */
MCXN_SRAM_BASE = 0x30000000;

/* The ROM's load window: the SRAM above what the ROM's ISP and IAP code
 * keep for themselves (RM 14.2.4.2, Table 173: 0x20008000 to 0x20017fff,
 * here at its Secure alias; the 8 KiB after it only while the ROM's
 * recovery runs an SB file), to the SRAM's end. pb is linked there */
MCXN_LOAD_BASE = 0x30018000;

/* pb has the window from PB_ENTRY to its end, or PB_SIZE of it. The length
 * is written out in MEMORY (as the i.MX RT's link.lds), from what the
 * command line gives */
MEMORY
{
    ram (rw)  : ORIGIN = PB_ENTRY,
                LENGTH = (PB_SIZE != 0 ? PB_ENTRY + PB_SIZE : MCXN_SRAM_END) - PB_ENTRY
    buffers (rw)  : ORIGIN = PB_BUFFERS_BASE, LENGTH = PB_BUFFERS_SIZE
}

PB_REGION_END = ORIGIN(ram) + LENGTH(ram);

ASSERT(PB_ENTRY >= MCXN_LOAD_BASE && PB_ENTRY < MCXN_SRAM_END,
       "PB_ENTRY is not in the SRAM the MCX N's ROM loads pb to")

ASSERT(PB_REGION_END > PB_ENTRY && PB_REGION_END <= MCXN_SRAM_END,
       "PB_SIZE ends pb's region after the part's SRAM (CONFIG_MCXN_RAM_*)")

ASSERT(PB_BUFFERS_BASE >= MCXN_SRAM_BASE && PB_BUFFERS_BASE + PB_BUFFERS_SIZE <= MCXN_SRAM_END,
       "pb's buffers (PB_BUFFERS_BASE, _SIZE) are not in the SRAM")

ASSERT(ORIGIN(buffers) + LENGTH(buffers) <= ORIGIN(ram) ||
       ORIGIN(buffers) >= ORIGIN(ram) + LENGTH(ram),
       "pb's buffers (PB_BUFFERS_BASE, _SIZE) overlap pb")

/* The Firmware Handoff region is the board's too (CONFIG_BOOT_FH): in the
 * SRAM. src/boot/fh.lds keeps it off pb and the buffers */
BOOT_FH_REGION_END = DEFINED(BOOT_FH_REGION_BASE) ? BOOT_FH_REGION_BASE + BOOT_FH_REGION_SIZE : 0;
ASSERT(DEFINED(BOOT_FH_REGION_BASE) ?
       (BOOT_FH_REGION_BASE >= MCXN_SRAM_BASE && BOOT_FH_REGION_END <= MCXN_SRAM_END) : 1,
       "The Firmware Handoff region (CONFIG_BOOT_FH_REGION_BASE, _SIZE) is not in the SRAM")
