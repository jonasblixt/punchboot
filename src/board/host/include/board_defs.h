/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef BOARD_HOST_H
#define BOARD_HOST_H

/* Emulated RAM, mapped at a fixed address by the host platform. Kept below
 * 0x7fff8000, where AddressSanitizer's shadow memory starts on x86-64. */
#define BOARD_RAM_SIZE       (512 * 1024 * 1024ul)
#define BOARD_RAM_BASE       (0x40000000)
#define BOARD_RAM_END        (BOARD_RAM_BASE + BOARD_RAM_SIZE)

/* A memory mapped flash, with --nor: off the RAM and below ASan's shadow */
#define BOARD_NOR_SIZE       (512 * 1024ul)
#define BOARD_NOR_BASE       (0x70000000)

/* pb's two copies in the flash, with --pb-copies (boot.md 2.1): the running
 * one, then the other one, then the trial update's record partition, after
 * the flash's three test partitions. The record partition is larger than
 * its record area, which is its last four blocks. The host's ROM image:
 * "HPB0", its length (LE) at 4, and its last 32 bytes the SHA-256 of the
 * rest: what the tests' ROM checks */
#define BOARD_PB_COPY_OFFSET (324 * 1024ul)
#define BOARD_PB_COPY_SIZE   (32 * 1024ul)
#define BOARD_PB_RECORD_SIZE (4 * 1024ul)

#endif
