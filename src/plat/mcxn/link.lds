/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * pb runs in place (src/link_inplace.lds): its code in the internal flash,
 * where the ROM starts it, its data in the SRAM. Where they are is the
 * board's, from its makefile.mk (platform.md 5.1): PB_ENTRY and PB_SIZE in
 * the flash, PB_RAM_BASE and _SIZE, PB_BUFFERS_BASE and _SIZE. The
 * addresses here are the SoC's, at their Secure aliases. No DRAM.
 */

/* The ROM starts the image at the internal flash's offset 0, and the one at
 * bank 1's start remapped to it (plat-mcxn.md 2) */
MCXN_FLASH_BASE = 0x10000000;

/* The SRAM out of reset, to MCXN_SRAM_END, which the build gives by the
 * part's RAM (CONFIG_MCXN_RAM_*, makefile.mk; RM Table 17). With 512 KB:
 * RAMA to RAMG, to 0x30060000; RAMH, to 0x30067fff, holds the ECC of RAMB
 * and RAMX and isn't RAM then, an access is a bus fault (Table 16, note 3).
 * With 352 KB: RAMA to RAME0, to 0x30038000; that ECC takes RAME1 */
MCXN_SRAM_BASE = 0x30000000;

/* The lengths are written out in MEMORY (as the i.MX RT's link.lds), from
 * what the command line gives */
MEMORY
{
    rom (rx)  : ORIGIN = PB_ENTRY, LENGTH = PB_SIZE
    ram (rw)  : ORIGIN = PB_RAM_BASE, LENGTH = PB_RAM_SIZE
    buffers (rw)  : ORIGIN = PB_BUFFERS_BASE, LENGTH = PB_BUFFERS_SIZE
}

ASSERT(PB_ENTRY == MCXN_FLASH_BASE,
       "PB_ENTRY is not 0x10000000, where the MCX N's ROM starts pb")

ASSERT(PB_SIZE != 0, "PB_SIZE is not set: pb's place in the flash, without the ROM's signature")

ASSERT(PB_RAM_BASE >= MCXN_SRAM_BASE && PB_RAM_BASE + PB_RAM_SIZE <= MCXN_SRAM_END,
       "pb's RAM (PB_RAM_BASE, _SIZE) is not in the part's SRAM (CONFIG_MCXN_RAM_*)")

ASSERT(PB_BUFFERS_BASE >= MCXN_SRAM_BASE && PB_BUFFERS_BASE + PB_BUFFERS_SIZE <= MCXN_SRAM_END,
       "pb's buffers (PB_BUFFERS_BASE, _SIZE) are not in the SRAM")

ASSERT(ORIGIN(buffers) + LENGTH(buffers) <= ORIGIN(ram) ||
       ORIGIN(buffers) >= ORIGIN(ram) + LENGTH(ram),
       "pb's buffers (PB_BUFFERS_BASE, _SIZE) overlap pb's RAM")

/* The Firmware Handoff region is the board's too (CONFIG_BOOT_FH): in the
 * SRAM. src/boot/fh.lds keeps it off pb and the buffers */
BOOT_FH_REGION_END = DEFINED(BOOT_FH_REGION_BASE) ? BOOT_FH_REGION_BASE + BOOT_FH_REGION_SIZE : 0;
ASSERT(DEFINED(BOOT_FH_REGION_BASE) ?
       (BOOT_FH_REGION_BASE >= MCXN_SRAM_BASE && BOOT_FH_REGION_END <= MCXN_SRAM_END) : 1,
       "The Firmware Handoff region (CONFIG_BOOT_FH_REGION_BASE, _SIZE) is not in the SRAM")
