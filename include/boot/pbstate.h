/**
 * \file pbstate.h
 *
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * pb's state (boot.md 3.7): one block in two partitions, a primary and a
 * backup, that survives a reset. pb's side of pbstate; the OS's side is the
 * tool and the library of the same name (tools/pbstate), and both are built
 * on one core (boot/pbstate_core.h).
 *
 * The state holds two things. The board's four registers, whose meaning is
 * between the board and its OS. And an area for the board's boot source
 * policy, which the policy lays out: A/B keeps its slots' bits and a
 * trial's attempts there (boot/policy_ab.h). This module knows the block
 * and its copies and nothing of what a policy keeps.
 *
 * After a set up that failed every function is safe to call: without the
 * state partitions nothing is read or written, and after a state that
 * couldn't be read nothing of what memory holds is written over the copy
 * on the storage, but by the host's repair (pbstate_policy_install()).
 */

#ifndef INCLUDE_BOOT_PBSTATE_H
#define INCLUDE_BOOT_PBSTATE_H

#include <boot/pb_state_blob.h>
#include <stdbool.h>
#include <stdint.h>

/**
 * The board's data for the state (board.md 2.10): the two partitions that
 * hold it.
 */
struct pbstate_config {
    const unsigned char *primary_part_uu;
    const unsigned char *backup_part_uu;
};

/** A board's state (board.state): the primary and the backup partition's UUID */
#define PBSTATE(_primary, _backup)     \
    {                                  \
        .primary_part_uu = (_primary), \
        .backup_part_uu = (_backup),   \
    }

/**
 * Sets the state up: finds the two partitions, reads both copies, and
 * writes a copy that is bad or behind from the other one (boot.md 3.7). It
 * can run more than once: each run starts over.
 *
 * @param[in] config The board's data. NULL: -PB_ERR_PARAM
 *
 * @return PB_OK with a state,
 *        -PB_ERR_PARAM without a configuration,
 *         the lookup's error for a partition that isn't in the table
 *         (-PB_ERR_NOT_FOUND),
 *         the read's error when no good copy was found and one couldn't be
 *         read: the state isn't known then,
 *         or the error of a repair's write
 */
int pbstate_setup(const struct pbstate_config *config);

/**
 * Does the board have a state: was pbstate_setup() given one, whatever came
 * of it? A policy that needs the state asks at its own set up.
 */
bool pbstate_configured(void);

/**
 * Can the state be written: were its partitions found? Not whether it is
 * known.
 */
bool pbstate_writable(void);

/**
 * The policy's area of the state, PB_STATE_POLICY_AREA_SIZE bytes, for the
 * policy with the id 'policy' (PB_STATE_POLICY_*). What the policy changes
 * there is written by pbstate_commit().
 *
 * An area of all zeros is nobody's and becomes the asking policy's. That is
 * how a blank state is taken.
 *
 * @return The area, or NULL when the state isn't known, or when the area
 *         holds another policy's data: the policy has no state then, and
 *         hands out nothing from it (-PB_ERR_STATE)
 */
void *pbstate_policy_area(uint32_t policy);

/**
 * The area for the host's repair ('boot activate'), which writes a state
 * where none could be read, and replaces what another policy left: the
 * policy's own area as it is, or a fresh one of zeros with the policy's id.
 * The caller fills it and commits.
 *
 * @return The area, or NULL without the state partitions
 */
void *pbstate_policy_install(uint32_t policy);

/**
 * Writes the state: the primary first, then the backup. After a write that
 * succeeded the state in memory is the state.
 *
 * @return PB_OK,
 *        -PB_ERR_STATE without the state partitions,
 *         or the write's error (-PB_ERR_IO)
 */
int pbstate_commit(void);

/**
 * Reads a board register, from the state in memory
 *
 * @param[in] index The register, 0 to PB_STATE_NO_OF_BOARD_REGS - 1
 * @param[out] value The register. Zero for a state that isn't known
 *
 * @return PB_OK, or -PB_ERR_PARAM for an index the state doesn't have
 */
int pbstate_read_board_reg(unsigned int index, uint32_t *value);

/**
 * Writes a board register, and the state with it
 *
 * @param[in] index The register, 0 to PB_STATE_NO_OF_BOARD_REGS - 1
 * @param[in] value The value
 *
 * @return PB_OK,
 *        -PB_ERR_PARAM for an index the state doesn't have,
 *        -PB_ERR_STATE when the state isn't set up or isn't known: nothing
 *         is written,
 *         or the write's error
 */
int pbstate_write_board_reg(unsigned int index, uint32_t value);

#endif
