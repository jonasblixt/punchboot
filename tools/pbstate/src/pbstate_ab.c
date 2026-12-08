/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The OS's operations on A/B's area of pb's state (pbstate_ab.h).
 * Freestanding: no C library.
 */

#include "pbstate_ab.h"

/* The enabled and the verified bit of a system; false for what isn't one */
static int bits_of(unsigned int system, uint32_t *enabled, uint32_t *verified)
{
    switch (system) {
    case PBSTATE_AB_SYSTEM_A:
        *enabled = PB_STATE_A_ENABLED;
        *verified = PB_STATE_A_VERIFIED;
        return 1;
    case PBSTATE_AB_SYSTEM_B:
        *enabled = PB_STATE_B_ENABLED;
        *verified = PB_STATE_B_VERIFIED;
        return 1;
    default:
        return 0;
    }
}

int pbstate_ab_is_active(const struct pb_ab_state *ab, unsigned int system)
{
    uint32_t enabled, verified;

    if (system == PBSTATE_AB_SYSTEM_NONE)
        return ab->enable != 0;

    if (!bits_of(system, &enabled, &verified))
        return 0;

    return (ab->enable & enabled) != 0;
}

int pbstate_ab_is_verified(const struct pb_ab_state *ab, unsigned int system)
{
    uint32_t enabled, verified;

    /* No system has no verified state: a wrong question (F-180) */
    if (system == PBSTATE_AB_SYSTEM_NONE)
        return PBSTATE_AB_ERR_PARAM;

    if (!bits_of(system, &enabled, &verified))
        return 0;

    return (ab->verified & verified) != 0;
}

int pbstate_ab_switch(struct pb_ab_state *ab, unsigned int system, uint32_t boot_attempts)
{
    uint32_t enabled, verified;

    if (system == PBSTATE_AB_SYSTEM_NONE) {
        ab->enable = 0;
        ab->remaining_boot_attempts = 0;
        return 0;
    }

    if (!bits_of(system, &enabled, &verified))
        return PBSTATE_AB_ERR_PARAM;

    ab->enable = enabled;

    if (boot_attempts > 0)
        ab->verified &= ~verified;
    else
        ab->verified |= verified;

    ab->remaining_boot_attempts = boot_attempts;
    ab->error = 0;
    return 0;
}

int pbstate_ab_set_verified(struct pb_ab_state *ab, unsigned int system)
{
    uint32_t enabled, verified;

    if (system == PBSTATE_AB_SYSTEM_NONE)
        return 0;

    if (!bits_of(system, &enabled, &verified))
        return PBSTATE_AB_ERR_PARAM;

    ab->verified |= verified;

    if (ab->enable & enabled)
        ab->remaining_boot_attempts = 0;

    return 0;
}

int pbstate_ab_invalidate(struct pb_ab_state *ab, unsigned int system)
{
    uint32_t enabled, verified;

    if (!bits_of(system, &enabled, &verified))
        return PBSTATE_AB_ERR_PARAM;

    ab->enable &= ~enabled;
    ab->verified &= ~verified;
    return 0;
}

int pbstate_ab_force_rollback(struct pb_ab_state *ab)
{
    /* Rolling back a verified system is not allowed */
    if ((ab->enable & PB_STATE_A_ENABLED) && (ab->verified & PB_STATE_A_VERIFIED))
        return PBSTATE_AB_ERR_VERIFIED;

    if ((ab->enable & PB_STATE_B_ENABLED) && (ab->verified & PB_STATE_B_VERIFIED))
        return PBSTATE_AB_ERR_VERIFIED;

    ab->remaining_boot_attempts = 0;
    return 0;
}
