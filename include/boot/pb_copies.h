/**
 * \file pb_copies.h
 *
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * pb's two copies and its trial update (boot.md 2.1, 2.2, board.md 2.11,
 * D-102): for a SoC whose ROM boots one of two copies of pb. The board names
 * the copies and the trial update's record partition; the platform tells
 * which copy runs and starts the other one (platform.md 5.5). This is the
 * core's side: the step that makes the other copy equal to the running one,
 * the trial's request, and command mode's pb-stage and pb-stage-status.
 *
 * With CONFIG_PB_COPIES only; the record partition with
 * CONFIG_PB_TRIAL_UPDATE.
 */

#ifndef INCLUDE_BOOT_PB_COPIES_H
#define INCLUDE_BOOT_PB_COPIES_H

#include <config.h>
#include <stddef.h>

/**
 * The board's data (board.md 2.11)
 */
struct boot_pb_copies {
    /* The copy that runs, where it is in the map: pb's own partition */
    const unsigned char *running;
    /* The copy that doesn't. Not bootable; the core sets who writes it */
    const unsigned char *other;
    /* The copies' erase unit in bytes: whole blocks, the room whole units */
    size_t erase_size;
#ifdef CONFIG_PB_TRIAL_UPDATE
    /* The record partition: writable, not bootable, outside both copies,
     * with its record area in its last erase units */
    const unsigned char *record;
    /* The record partition's erase unit in bytes */
    size_t record_erase_size;
#endif
};

/**
 * Check the board's data (board.md 3) and keep it. After the policy. It
 * clears both copies' WRITABLE, and with the trial update sets the other
 * copy's while pb runs from the copy the ROM prefers.
 *
 * A record partition whose storage failed isn't checked: there is no trial
 * then, and the copies are kept all the same.
 *
 * @param[in] copies The board's, or NULL: none
 *
 * @return PB_OK, also for NULL; -PB_ERR_PARAM when the data breaks a rule of
 *         board.md 2.11
 */
int boot_pb_copies_init(const struct boot_pb_copies *copies);

/**
 * The trial update's request (boot.md 2.2), after early_boot() in a boot
 * that command mode didn't start: a request may start the other copy, and
 * doesn't return then. What fails is logged and recorded in the record
 * partition; the boot goes on.
 */
void boot_pb_trial_request(void);

/**
 * The step (boot.md 2.1), after a candidate's attempt succeeded and before
 * late_boot(): the other copy made equal to the running one, then the
 * trial's outcome. A request that waits is left alone. A failure is logged;
 * the boot goes on.
 */
void boot_pb_copies_step(void);

#endif // INCLUDE_BOOT_PB_COPIES_H
