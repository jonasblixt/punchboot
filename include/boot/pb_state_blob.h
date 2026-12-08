/**
 * Punch BOOT
 *
 * Copyright (C) 2023 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * pb's state (boot.md 3.7): one block of 512 bytes in two partitions, a
 * primary and a backup, which pb and the OS (pbstate) both read and write.
 * Its format is fixed (boot.md 7): no byte of it moves.
 *
 * The block has three owners:
 *
 *   The block's own   magic, crc, and the reserve 'rz'
 *   The board's       board_regs, four registers whose meaning is between
 *                     the board and its OS
 *   The policy's      256 bytes from offset 4, the boot source policy's to
 *                     lay out. 'policy' says whose layout they hold
 *
 * A/B is policy 0, so every state written before the policy id existed is
 * A/B's. Its area is struct pb_ab_state, whose four words are the fields
 * 'enable' to 'error' below, where they always were.
 *
 * The CRC is over the 512 bytes with the crc field zero. A reader keeps what
 * it doesn't know: it writes the block back as it read it, but for the
 * fields it changes.
 */

#ifndef INCLUDE_BOOT_PB_STATE_BLOB_H
#define INCLUDE_BOOT_PB_STATE_BLOB_H

/**
 * Note 1: board_regs
 * Board regs are accessed in reverse order to allow future expansion. If the
 * reserved array is further split, consider carving of another reserved space
 * to make sure it's possible to grow the board_regs.
 */

#include <stdint.h>

#define PB_STATE_MAGIC              0x026d4a65

#define PB_STATE_NO_OF_BOARD_REGS   4

/* The policy's area: its place in the block and its size */
#define PB_STATE_POLICY_AREA_OFFSET 4
#define PB_STATE_POLICY_AREA_SIZE   256

/*
 * Whose layout the policy's area holds. An id is never reused. Those below
 * PB_STATE_POLICY_BOARD are pb's and are given out here; from it on they
 * are a board's own policy's.
 */
#define PB_STATE_POLICY_AB          0
#define PB_STATE_POLICY_BOARD       0x80000000

struct pb_boot_state /* 512 bytes */
{
    uint32_t magic; /*!< PB boot state magic number */
    /* The policy's area starts here. A/B's (struct pb_ab_state): */
    uint32_t enable; /*!< Boot partition enable bits */
    uint32_t verified; /*!< Boot partition verified bits */
    uint32_t remaining_boot_attempts; /*!< Rollback boot counter */
    uint32_t error; /*!< Rollback error bits */
    uint8_t policy_rz[240]; /*!< The rest of the policy's area */
    uint32_t policy; /*!< Whose the area is: PB_STATE_POLICY_* */
    uint8_t rz[228]; /*!< Reserved, set to zero */
    uint32_t board_regs[PB_STATE_NO_OF_BOARD_REGS]; /*!< Board specific registers */
    uint32_t crc; /*!< State checksum */
} __attribute__((packed));

/** The area of policy 0, A/B. What is left of the area is zero */
struct pb_ab_state {
    uint32_t enable; /*!< PB_STATE_A_ENABLED, PB_STATE_B_ENABLED */
    uint32_t verified; /*!< PB_STATE_A_VERIFIED, PB_STATE_B_VERIFIED */
    uint32_t remaining_boot_attempts; /*!< The enabled slot's trial */
    uint32_t error; /*!< PB_STATE_ERROR_A_ROLLBACK, PB_STATE_ERROR_B_ROLLBACK */
} __attribute__((packed));

#define PB_STATE_A_ENABLED        (1 << 0)
#define PB_STATE_B_ENABLED        (1 << 1)
#define PB_STATE_A_VERIFIED       (1 << 0)
#define PB_STATE_B_VERIFIED       (1 << 1)

#define PB_STATE_ERROR_A_ROLLBACK (1 << 0)
#define PB_STATE_ERROR_B_ROLLBACK (1 << 1)

#endif
