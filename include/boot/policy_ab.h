/**
 * \file policy_ab.h
 *
 * Punch BOOT
 *
 * Copyright (C) 2023 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The A/B boot source policy (boot.md 3.5): two slots, System A and B. An
 * update is booted on trial, and rolled back when the OS doesn't confirm
 * it. With CONFIG_BOOT_AB_SPECULATIVE a device without a viable slot boots
 * one the OS hasn't confirmed (boot.md 3.6).
 *
 * A/B keeps what it decides from in pb's state: the board has one
 * (board.state, PBSTATE(), boot/pbstate.h). The OS's side is pbstate.
 */
#ifndef INCLUDE_BOOT_POLICY_AB_H
#define INCLUDE_BOOT_POLICY_AB_H

#include <boot/policy.h>
#include <pb/utils_def.h>

/**
 * The board's configuration for A/B (board.md 2.5): the two slots'
 * partitions. Speculative mode (boot.md 3.6) isn't the board's to switch:
 * CONFIG_BOOT_AB_SPECULATIVE is its only switch.
 */
struct boot_policy_ab_config {
    const unsigned char *sys_a_uu;
    const unsigned char *sys_b_uu;
};

/*
 * The policy's functions (boot.md 3.1 to 3.4), which the core calls through
 * boot_policy_*() (boot/policy.h):
 *
 * init         Marks the two slots as boot sources. -PB_ERR_PARAM without a
 *              configuration or on a board without a state, the lookup's
 *              error for a slot that isn't in the table.
 * next         The candidates of boot.md 3.5 and 3.6. -PB_ERR_STATE when
 *              the state isn't known, or its area holds another policy's
 *              data.
 * activate     The slot is enabled and marked verified, the other slot's
 *              verified bit and the error bits are cleared; the null UUID
 *              disables both. It also writes a state where none could be
 *              read. -PB_ERR_PART_NOT_BOOTABLE for a partition that is
 *              neither slot: nothing changes.
 * status       The enabled slot, or the null UUID.
 * system_name  "A" or "B" for a slot's partition, "?" for any other.
 */
extern const struct boot_policy_ops boot_policy_ab_ops;

/**
 * A board's boot source policy (board.boot_policy): A/B, with '_config', a
 * const struct boot_policy_ab_config *.
 */
#define BOOT_POLICY_AB(_config)                                           \
    {                                                                     \
        .ops = &boot_policy_ab_ops,                                       \
        .config = PB_CONFIG(_config, const struct boot_policy_ab_config), \
    }

#endif
