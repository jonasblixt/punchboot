/**
 * \file policy.h
 *
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The boot source policy (boot.md 3): which partitions a boot tries, in
 * which order, and the state that decides it. One per board:
 * board.boot_policy is the object of the policy the board chose, the
 * policy's functions and the board's data for it, made by the policy's
 * macro: BOOT_POLICY_FIXED() (boot/policy_fixed.h), BOOT_POLICY_CHAIN()
 * (boot/policy_chain.h), BOOT_POLICY_AB() (boot/policy_ab.h).
 *
 * The core calls the board's policy through boot_policy_*() below. A policy
 * implements the functions of struct boot_policy_ops.
 */

#ifndef INCLUDE_BOOT_POLICY_H
#define INCLUDE_BOOT_POLICY_H

#include <stddef.h>
#include <uuid.h>

/**
 * How the candidate that is booted was chosen. The next stage reads it from
 * the handover (boot.md 5.6): "normal", "fallback" or "speculative" in the
 * device tree's pb,boot-mode, and boot_mode in pb's structure, whose values
 * these are. It says whether the system that runs is the one the policy's
 * configuration or state names, or one that was booted in its place.
 *
 * Every image is verified the same way, whatever the mode.
 *
 * BOOT_POLICY_MODE_NORMAL: the policy's first candidate of this boot.
 *   - The fixed policy's partition, always.
 *   - A chain's first partition.
 *   - A/B's enabled slot, verified or on trial with attempts left. The slot
 *     a rollback just enabled as well: the state names it now.
 *   - A partition a host named ('boot part <uuid>') and an image a host sent
 *     ('boot bpak'). The policy isn't asked for those: the core says normal.
 *
 * BOOT_POLICY_MODE_FALLBACK: another candidate, because the first couldn't
 * be booted in this boot. Nothing is written for it, so the next boot
 * starts with the first one again.
 *   - A chain's second partition, after the first didn't load or verify,
 *     and every partition after it.
 *   - A/B: System A is enabled and doesn't verify, System B is verified
 *     (confirmed by the OS) and is booted.
 *   - A/B: the verified slot, booted in a trial's place because the trial's
 *     attempt couldn't be written (boot.md 3.2).
 *
 * BOOT_POLICY_MODE_SPECULATIVE: A/B only, with BOOT_AB_SPECULATIVE (boot.md
 * 3.6). No slot is viable, and a slot the OS hasn't confirmed is booted to
 * keep the device reachable for an update.
 *   - Nothing is enabled (a blank or lost state): System A, then the slots
 *     take turns, one per boot.
 *   - The enabled slot is a trial without attempts left and the other slot
 *     isn't verified: the other slot.
 *   - The enabled slot failed in this boot and the other isn't verified:
 *     the other slot, for this boot only.
 */
enum boot_policy_mode {
    BOOT_POLICY_MODE_NORMAL = 0, /*!< The first candidate of the boot */
    BOOT_POLICY_MODE_FALLBACK = 1, /*!< Another one, the first failed */
    BOOT_POLICY_MODE_SPECULATIVE = 2, /*!< A/B's speculative mode */
};

struct boot_policy;

struct boot_policy_ops {
    /**
     * Sets the policy up from the board's data: marks the partitions the
     * board named for it as boot sources (BIO_FLAG_BOOTABLE), and a policy
     * with state reads it. It can run more than once.
     */
    int (*init)(const struct boot_policy *policy);

    /**
     * The next candidate of this boot. A policy with state writes what the
     * decision changes before it returns. A boot's candidates start over
     * after a candidate was reported with PB_OK and after 'next' returned
     * an error.
     *
     * @return PB_OK with a candidate in 'part_uu',
     *        -PB_ERR_NOT_FOUND when none is left,
     *        -PB_ERR_STATE when the policy isn't set up or its state
     *         couldn't be read. Not the error of a state write that failed
     *         (boot.md 3.2)
     */
    int (*next)(uuid_t part_uu);

    /**
     * The result of the attempt with the candidate that 'next' handed out
     * last. The core calls it once for every candidate, after the attempt:
     * the load, the verification and the handover's prepare (boot.md 2). It
     * isn't called for a partition a host named or an image a host sent.
     *
     * PB_OK: this candidate is the one that is booted. The core asks for no
     * more, and the candidates start over: the next call of 'next' is
     * another boot's first. What comes after it (late_boot(), the lockdown,
     * the jump) isn't reported. Anything else is the attempt's error, and
     * the core calls 'next' again.
     *
     * A chain of two partitions whose first doesn't verify:
     *
     *   next()                  PB_OK, the first partition, mode normal
     *   report(first, error)    it failed
     *   next()                  PB_OK, the second, mode fallback
     *   report(second, PB_OK)   it is booted
     *
     * And when the second fails too: report(second, error), then next()
     * answers -PB_ERR_NOT_FOUND, and the boot fails with the first
     * candidate's error.
     *
     * The policies in the tree write nothing here. A/B writes what a
     * decision changes in 'next', before the load, so that a hang during
     * the load counts (boot.md 3.2). A policy that keeps something per
     * candidate, a count of failures for example, writes it here (boot.md
     * 3.3).
     *
     * @param[in] part_uu The candidate
     * @param[in] result PB_OK, or the attempt's error
     */
    void (*report)(const uuid_t part_uu, int result);

    /** How the candidate that 'next' handed out last was chosen */
    enum boot_policy_mode (*mode)(void);

    /**
     * Command mode's 'boot activate'
     *
     * @return -PB_ERR_NOT_SUPPORTED where the policy has nothing to activate
     */
    int (*activate)(uuid_t part_uu);

    /** Command mode's 'boot status': the partition, or the null UUID */
    void (*status)(uuid_t part_uu);

    /**
     * Optional: the name of the system in 'part_uu', for the handover
     * (boot.md 5.6). Any UUID is asked for, the policy's candidates and what
     * a host named: one that isn't a system of the policy's has the
     * policy's name for that ("?"). NULL, the function or its answer: no name
     */
    const char *(*system_name)(uuid_t part_uu);
};

struct boot_policy {
    const struct boot_policy_ops *ops; /*!< NULL: no boot from storage */
    const void *config; /*!< The policy's: its configuration or its list */
    size_t length; /*!< A list: the number of partitions */
};

/**
 * The policy the functions below call: the board's. boot_init() sets it,
 * and boot_policy_init() does.
 *
 * @param[in] policy The board's policy. NULL, or one without ops: none
 */
void boot_policy_set(const struct boot_policy *policy);

/**
 * Sets the board's policy up (boot.md 3.1). Called by board_setup(), after
 * the partition table.
 *
 * @param[in] policy The board's data for the policy
 *
 * @return PB_OK, also without a policy, or the policy's error
 */
int boot_policy_init(const struct boot_policy *policy);

/**
 * The next candidate of this boot (boot.md 3.2)
 *
 * @param[out] part_uu The candidate's partition
 *
 * @return PB_OK with a candidate,
 *        -PB_ERR_NOT_FOUND when none is left,
 *        -PB_ERR_NOT_SUPPORTED without a policy,
 *        -PB_ERR_STATE from a policy that isn't set up, or whose state
 *         couldn't be read (A/B).
 *         A state write that fails is no error of its own: the policy
 *         decides what is handed out then (boot.md 3.2)
 */
int boot_policy_next(uuid_t part_uu);

/** The result of the attempt with 'part_uu' (boot.md 3.3) */
void boot_policy_report(const uuid_t part_uu, int result);

/**
 * How the candidate the policy handed out last was chosen (boot.md 3.4)
 *
 * This is the policy's answer, not the boot's: a boot of a partition that
 * was named or of the host's stream never asks the policy, and after a
 * fallback that failed the policy still says fallback. The boot's mode is
 * the core's to keep (boot.c, struct boot_info): normal for those two, and
 * this for a candidate, asked when the policy handed it out.
 */
enum boot_policy_mode boot_policy_mode(void);

/**
 * The name of the system in 'part_uu', for the handover (boot.md 5.6)
 *
 * @param[in] part_uu A candidate's partition, or the UUID a host named
 *
 * @return The policy's name for it: A/B's "A", "B", or "?" for a partition
 *         that isn't one of its systems. NULL without a policy, and where
 *         the policy has no names (fixed, staggered chain)
 */
const char *boot_policy_system_name(uuid_t part_uu);

/**
 * Command mode's 'boot activate' (boot.md 3.4)
 *
 * @return -PB_ERR_NOT_SUPPORTED without a policy, or where the policy has
 *         nothing to activate
 */
int boot_policy_activate(uuid_t part_uu);

/** Command mode's 'boot status' (boot.md 3.4). The null UUID without a policy */
void boot_policy_status(uuid_t part_uu);

#endif // INCLUDE_BOOT_POLICY_H
