/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

OUTPUT_FORMAT("elf32-littlearm", "elf32-littlearm", "elf32-littlearm")
OUTPUT_ARCH("arm")

/* The table pb writes to VTOR at its entry (entry.c) is aligned to a power
 * of two at least 4 times the number of exceptions the core has, and to 128
 * bytes at least (ARMv8-M ARM D1.2.269): 1024 covers 16 system exceptions
 * and up to 240 interrupts, the MCX N has fewer. PB_ENTRY gives it */
ASSERT((init_vector % 1024) == 0, "init_vector, pb's vector table, is not aligned to 1024 bytes")

/* MSPLIM's bits [2:0] are RES0 (entry.c) */
ASSERT((_stack_start % 8) == 0, "_stack_start is not aligned to 8 bytes, MSPLIM's")
