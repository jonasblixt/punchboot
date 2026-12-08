/**
 * \file pbstate_core.h
 *
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The core of pbstate: what pb and the OS's side both do with pb's state
 * (boot.md 3.7, boot/pb_state_blob.h). It knows the block, its two copies
 * and its three owners, and nothing of what a policy keeps in its area.
 *
 * It is freestanding: no allocation, no C library, no logging, and it
 * reaches the copies through two callbacks. pb's module (boot/pbstate.h)
 * gives it block devices, the OS's library (tools/pbstate) files, a bare
 * metal application whatever it has.
 *
 * Errors: a function that reads or writes returns 0, a negative number that
 * is a callback's own error, passed on as it came, or a positive
 * PBSTATE_CORE_* of its own.
 */

#ifndef INCLUDE_BOOT_PBSTATE_CORE_H
#define INCLUDE_BOOT_PBSTATE_CORE_H

#include <boot/pb_state_blob.h>
#include <stdbool.h>
#include <stdint.h>

/* The copies. The primary is written first, the backup second */
#define PBSTATE_COPY_PRIMARY      0
#define PBSTATE_COPY_BACKUP       1

/* No copy holds a state: each was read and is bad */
#define PBSTATE_CORE_ERR_NO_STATE 1
/* An argument the state has no place for */
#define PBSTATE_CORE_ERR_PARAM    2

/**
 * How the core reaches the copies. A callback reads or writes the whole
 * block, sizeof(struct pb_boot_state) bytes, and returns 0 or a negative
 * error of its own. Nothing of a read that failed is used.
 */
struct pbstate_io {
    int (*read)(void *ctx, unsigned int copy, struct pb_boot_state *state);
    int (*write)(void *ctx, unsigned int copy, const struct pb_boot_state *state);
    void *ctx; /*!< The callbacks' own */
};

/** What a copy that was read is */
enum pbstate_check {
    PBSTATE_CHECK_OK = 0,
    PBSTATE_CHECK_MAGIC, /*!< Not a state: another magic */
    PBSTATE_CHECK_CRC, /*!< A state whose CRC doesn't match */
};

/** What pbstate_core_load_repair() wrote */
enum pbstate_repair {
    PBSTATE_REPAIR_NONE = 0, /*!< Two good copies that agree */
    PBSTATE_REPAIR_DEFAULTS, /*!< Both were bad: the defaults, to both */
    PBSTATE_REPAIR_BACKUP, /*!< The backup was bad: the primary's state to it */
    PBSTATE_REPAIR_PRIMARY, /*!< The primary was bad: the backup's state to both */
    PBSTATE_REPAIR_BACKUP_BEHIND, /*!< Both good, they differed: the primary's to the backup */
};

/** What a load found and did, for the caller's log and decisions */
struct pbstate_report {
    int primary_rc; /*!< The read's result */
    int backup_rc; /*!< The read's result; 0 when the backup wasn't read */
    enum pbstate_check primary_check; /*!< When primary_rc is 0 */
    enum pbstate_check backup_check; /*!< When backup_rc is 0 and it was read */
    bool backup_read; /*!< The backup was asked for */
    enum pbstate_repair repair;
    int write_rc; /*!< The repair's write */
    /* The state in memory is one that was read, or the defaults for a
     * state that was read and is bad. Not when a copy couldn't be read and
     * no good one was found: nothing may be written over that copy then */
    bool known;
};

/** A copy as it was read: is it a state? The block isn't changed */
enum pbstate_check pbstate_core_check(const struct pb_boot_state *state);

/** The defaults: the magic and zeros. Policy 0 with nothing enabled */
void pbstate_core_defaults(struct pb_boot_state *state);

/**
 * The state as a reader takes it: the primary, or the backup when the
 * primary can't be read or is bad. Nothing is written.
 *
 * @param[in] io The copies
 * @param[out] state The state
 * @param[out] report What was found. NULL: not wanted
 *
 * @return 0 with a state,
 *         the backup's read error when neither gave one,
 *         PBSTATE_CORE_ERR_NO_STATE when the backup was read and is bad too
 */
int pbstate_core_load(const struct pbstate_io *io,
                      struct pb_boot_state *state,
                      struct pbstate_report *report);

/**
 * The state as pb takes it at set up: both copies are read, and a copy that
 * is bad or behind is written from the other one.
 *
 * - Both bad: the defaults, written to both.
 * - The backup bad or unreadable: it gets the primary's state. The primary,
 *   the one good copy, isn't written.
 * - The primary bad or unreadable: the state is the backup's, written to
 *   both.
 * - Both good and they differ: a commit was cut between its two writes. The
 *   primary has the newer state, and the backup gets it. A failure of that
 *   write is reported and isn't an error.
 * - Neither is good and one couldn't be read: nothing is written, the state
 *   in memory is the defaults and isn't known (the report's 'known').
 *
 * @param[in] io The copies
 * @param[out] state The state
 * @param[in] scratch Room for the backup
 * @param[out] report What was found and written
 *
 * @return 0, the first read error when the state isn't known, or the
 *         repair's write error
 */
int pbstate_core_load_repair(const struct pbstate_io *io,
                             struct pb_boot_state *state,
                             struct pb_boot_state *scratch,
                             struct pbstate_report *report);

/**
 * Writes the state: its CRC is computed, then the primary is written, then
 * the backup.
 *
 * @return 0, or the error of the first write that failed. The backup isn't
 *         written after a primary that failed
 */
int pbstate_core_commit(const struct pbstate_io *io, struct pb_boot_state *state);

/**
 * Reads a board register from the state in memory
 *
 * @param[in] state The state
 * @param[in] index 0 to PB_STATE_NO_OF_BOARD_REGS - 1
 * @param[out] value The register
 *
 * @return 0, or PBSTATE_CORE_ERR_PARAM for an index the state doesn't have
 */
int pbstate_core_read_board_reg(const struct pb_boot_state *state,
                                unsigned int index,
                                uint32_t *value);

/**
 * Sets a board register in the state in memory. The caller commits it
 *
 * @return 0, or PBSTATE_CORE_ERR_PARAM for an index the state doesn't have
 */
int pbstate_core_write_board_reg(struct pb_boot_state *state, unsigned int index, uint32_t value);

/**
 * The policy's area, for the policy whose it is
 *
 * @param[in] state The state
 * @param[in] policy The asking policy's id, PB_STATE_POLICY_*
 *
 * @return PB_STATE_POLICY_AREA_SIZE bytes, or NULL when the area is another
 *         policy's
 */
void *pbstate_core_policy_area(struct pb_boot_state *state, uint32_t policy);

/**
 * The same for pb's policy, which also takes an area that is nobody's: one
 * of all zeros has nothing of another policy to lose, and gets the asking
 * policy's id, in memory. A blank state is taken this way.
 *
 * @return The area, or NULL when it holds another policy's data
 */
void *pbstate_core_policy_claim(struct pb_boot_state *state, uint32_t policy);

/**
 * A fresh area for a policy: zeros, and the policy's id. For the host's
 * repair ('boot activate'), which may replace what another policy left.
 *
 * @return The area
 */
void *pbstate_core_policy_reset(struct pb_boot_state *state, uint32_t policy);

#endif
