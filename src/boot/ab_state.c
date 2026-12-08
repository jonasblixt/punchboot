/**
 * Punch BOOT
 *
 * Copyright (C) 2023 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include <boot/ab_state.h>
#include <boot/boot.h>
#include <boot/pb_state_blob.h>
#include <boot/pbstate.h>
#include <pb/bio.h>
#include <pb/pb.h>
#include <stdio.h>
#include <string.h>
#include <uuid.h>

static const struct boot_ab_state_config *cfg;
/* A/B's area of pb's state (boot/pbstate.h), while a function that has
 * asked for it runs */
static struct pb_ab_state *ab;
/* This boot's candidates: how many were handed out, and the first one */
static unsigned int handed_out;
static const unsigned char *first_slot;
static enum boot_policy_mode mode;

int boot_ab_state_init(const struct boot_ab_state_config *state_cfg)
{
    struct pbstate_config state_parts;
    bio_dev_t dev;

    cfg = state_cfg;
    handed_out = 0;
    first_slot = NULL;
    mode = BOOT_POLICY_MODE_NORMAL;

    /* Until this init has it: no state of an init before it, or of none */
    (void)pbstate_setup(NULL);

    if (cfg == NULL)
        return -PB_ERR_PARAM;

    dev = bio_get_part_by_uu(cfg->sys_a_uu);

    if (dev < 0)
        return dev;

    bio_clear_set_flags(dev, 0, BIO_FLAG_BOOTABLE);

    dev = bio_get_part_by_uu(cfg->sys_b_uu);

    if (dev < 0)
        return dev;

    bio_clear_set_flags(dev, 0, BIO_FLAG_BOOTABLE);

    state_parts.primary_part_uu = cfg->primary_state_part_uu;
    state_parts.backup_part_uu = cfg->backup_state_part_uu;

    return pbstate_setup(&state_parts);
}

/*
 * boot.md 3.6: Kconfig is speculative mode's only switch, and it carries the
 * watchdog dependency. A constant, so that both builds compile all of it.
 */
#ifdef CONFIG_BOOT_AB_SPECULATIVE
static const bool speculative = true;
#else
static const bool speculative = false;
#endif

/*
 * Speculative mode's first candidate (boot.md 3.6, rules 1, 3 and 4): A/B has
 * no viable candidate by its state, so 'slot' is enabled, and the caller
 * writes that before the load. The next boot finds it enabled, not confirmed
 * and without attempts, and enables the other one: a hang and the watchdog
 * lead there. Nothing else of the state changes, but a counter that was left
 * behind with nothing enabled: no attempts are counted.
 */
static void speculative_enable(uint32_t slot)
{
    ab->enable = slot;
    ab->remaining_boot_attempts = 0;
}

/*
 * The first candidate of a boot (boot.md 3.5, rules 1 and 2): the enabled
 * slot when it is verified or on trial with attempts left, else the slot it
 * rolls back to. With speculative mode a boot without such a candidate has
 * one (boot.md 3.6): the other slot, or A when nothing is enabled. What the
 * decision changes is written before it returns.
 *
 * A write that fails decides only where skipping it would be unsafe (boot.md
 * 3.2): a rollback or speculative mode's slot is handed out all the same. A
 * trial isn't started while the other slot is verified, which is handed out
 * instead, mode fallback; with nothing else to boot the trial is handed out
 * uncounted.
 */
static int first_candidate(const unsigned char **part_uu, enum boot_policy_mode *how)
{
    int rc;
    const unsigned char *boot_part_uu = NULL;
    const unsigned char *trial_other_uu = NULL;
    uint32_t trial_other_verified = 0;
    bool commit = false;

    LOG_DBG("A/B boot load state %u %u %u", ab->enable, ab->verified, ab->error);

    *how = BOOT_POLICY_MODE_NORMAL;

    if (ab->enable & PB_STATE_A_ENABLED) {
        if (!(ab->verified & PB_STATE_A_VERIFIED) && ab->remaining_boot_attempts > 0) {
            ab->remaining_boot_attempts--;
            commit = true; /* Update state data */
            boot_part_uu = cfg->sys_a_uu;
            trial_other_uu = cfg->sys_b_uu;
            trial_other_verified = PB_STATE_B_VERIFIED;
        } else if (!(ab->verified & PB_STATE_A_VERIFIED)) {
            if (!(ab->verified & PB_STATE_B_VERIFIED)) {
                if (!speculative) {
                    LOG_ERR("A system out of attempts, B system not verified, failing");
                    return -PB_ERR_NOT_FOUND;
                }

                LOG_ERR("B system not verified: speculative mode");
                speculative_enable(PB_STATE_B_ENABLED);
                commit = true;
                *how = BOOT_POLICY_MODE_SPECULATIVE;
                boot_part_uu = cfg->sys_b_uu;
            } else {
                LOG_ERR("Rollback to B system");
                commit = true;
                ab->enable = PB_STATE_B_ENABLED;
                ab->error |= PB_STATE_ERROR_A_ROLLBACK;
                boot_part_uu = cfg->sys_b_uu;
            }
        } else {
            boot_part_uu = cfg->sys_a_uu;
        }
    } else if (ab->enable & PB_STATE_B_ENABLED) {
        if (!(ab->verified & PB_STATE_B_VERIFIED) && ab->remaining_boot_attempts > 0) {
            ab->remaining_boot_attempts--;
            commit = true; /* Update state data */
            boot_part_uu = cfg->sys_b_uu;
            trial_other_uu = cfg->sys_a_uu;
            trial_other_verified = PB_STATE_A_VERIFIED;
        } else if (!(ab->verified & PB_STATE_B_VERIFIED)) {
            if (!(ab->verified & PB_STATE_A_VERIFIED)) {
                if (!speculative) {
                    LOG_ERR("B system out of attempts, A system not verified, failing");
                    return -PB_ERR_NOT_FOUND;
                }

                LOG_ERR("A system not verified: speculative mode");
                speculative_enable(PB_STATE_A_ENABLED);
                commit = true;
                *how = BOOT_POLICY_MODE_SPECULATIVE;
                boot_part_uu = cfg->sys_a_uu;
            } else {
                LOG_ERR("Rollback to A system");
                commit = true;
                ab->enable = PB_STATE_A_ENABLED;
                ab->error |= PB_STATE_ERROR_B_ROLLBACK;
                boot_part_uu = cfg->sys_a_uu;
            }
        } else {
            boot_part_uu = cfg->sys_b_uu;
        }
    } else if (speculative) {
        /* Nothing enabled: A first (boot.md 3.6, rule 1, D-040) */
        LOG_ERR("No system enabled: speculative mode");
        speculative_enable(PB_STATE_A_ENABLED);
        commit = true;
        *how = BOOT_POLICY_MODE_SPECULATIVE;
        boot_part_uu = cfg->sys_a_uu;
    } else {
        boot_part_uu = NULL;
    }

    if (commit) {
        rc = pbstate_commit();

        if (rc != PB_OK && (ab->verified & trial_other_verified)) {
            /* The trial isn't started, so no attempt of it is spent */
            LOG_ERR("Boot state not written (%i): no trial, system %s for this boot",
                    rc,
                    boot_ab_part_uu_to_name((unsigned char *)trial_other_uu));
            ab->remaining_boot_attempts++;
            boot_part_uu = trial_other_uu;
            *how = BOOT_POLICY_MODE_FALLBACK;
        } else if (rc != PB_OK) {
            LOG_ERR("Boot state not written (%i), system %s all the same",
                    rc,
                    boot_ab_part_uu_to_name((unsigned char *)boot_part_uu));
        }
    }

    if (boot_part_uu == NULL)
        return -PB_ERR_NOT_FOUND;

    *part_uu = boot_part_uu;
    return PB_OK;
}

/*
 * The candidate after the first one failed in this boot: the other slot,
 * for this boot only. When it is verified: boot.md 3.5, rule 3, mode
 * fallback. When it isn't, there is none, but with speculative mode, which
 * tries it (boot.md 3.6, rule 1's second case and rule 3). Nothing is
 * written either way: the next boot starts from the state again.
 */
static int fallback_candidate(const unsigned char **part_uu, enum boot_policy_mode *how)
{
    const unsigned char *other;
    uint32_t other_verified;

    if (first_slot == cfg->sys_a_uu) {
        other = cfg->sys_b_uu;
        other_verified = PB_STATE_B_VERIFIED;
    } else if (first_slot == cfg->sys_b_uu) {
        other = cfg->sys_a_uu;
        other_verified = PB_STATE_A_VERIFIED;
    } else {
        return -PB_ERR_NOT_FOUND;
    }

    if (ab->verified & other_verified)
        *how = BOOT_POLICY_MODE_FALLBACK;
    else if (speculative)
        *how = BOOT_POLICY_MODE_SPECULATIVE;
    else
        return -PB_ERR_NOT_FOUND;

    *part_uu = other;
    return PB_OK;
}

static int policy_ab_next(uuid_t part_uu)
{
    const unsigned char *candidate = NULL;
    enum boot_policy_mode how = BOOT_POLICY_MODE_NORMAL;
    int rc;

    /* Not set up, a state that couldn't be read, or one whose area is
     * another policy's: no candidate from what memory holds, and no write
     * of it */
    ab = (cfg != NULL) ? pbstate_policy_area(PB_STATE_POLICY_AB) : NULL;

    if (ab == NULL)
        return -PB_ERR_STATE;

    switch (handed_out) {
    case 0:
        rc = first_candidate(&candidate, &how);
        first_slot = candidate;
        mode = BOOT_POLICY_MODE_NORMAL;
        break;
    case 1:
        rc = fallback_candidate(&candidate, &how);
        if (rc == PB_OK) {
            LOG_ERR("System %s failed, trying %s for this boot",
                    boot_ab_part_uu_to_name((unsigned char *)first_slot),
                    boot_ab_part_uu_to_name((unsigned char *)candidate));
        }
        break;
    default:
        rc = -PB_ERR_NOT_FOUND;
    }

    if (rc != PB_OK) {
        /* This boot has no more: the next one starts over */
        handed_out = 0;
        return rc;
    }

    mode = how;
    handed_out++;
    uuid_copy(part_uu, candidate);
    return PB_OK;
}

static void policy_ab_report(const uuid_t part_uu, int result)
{
    (void)part_uu;

    /* Nothing is persisted on a failure. The boot goes on with a candidate
     * that succeeded: the next boot starts over. The mode stays, the
     * handover reads it */
    if (result == PB_OK)
        handed_out = 0;
}

static enum boot_policy_mode policy_ab_mode(void)
{
    return mode;
}

int boot_ab_state_set_boot_partition(uuid_t part_uu)
{
    uint32_t enable;

    /* Without the state partitions there is nothing to write to */
    if (cfg == NULL || !pbstate_writable())
        return -PB_ERR_STATE;

    if (uuid_compare(part_uu, cfg->sys_a_uu) == 0) {
        enable = PB_STATE_A_ENABLED;
    } else if (uuid_compare(part_uu, cfg->sys_b_uu) == 0) {
        enable = PB_STATE_B_ENABLED;
    } else if (uuid_is_null(part_uu)) {
        enable = 0;
    } else {
        /* Not a slot: nothing changes (boot.md 3.4) */
        return -PB_ERR_PART_NOT_BOOTABLE;
    }

    /* The host's repair of a state that couldn't be read (board.md 2.1),
     * and of one that another policy left: A/B's area as it is, or a fresh
     * one */
    ab = pbstate_policy_install(PB_STATE_POLICY_AB);

    if (ab == NULL)
        return -PB_ERR_STATE;

    /* The slot's enable and verified bits are the same bit */
    ab->enable = enable;
    ab->verified = enable;
    ab->error = 0;

    return pbstate_commit();
}

void boot_ab_state_get_boot_partition(uuid_t part_uu)
{
    /* A state that isn't known, or isn't A/B's, has nothing enabled */
    ab = (cfg != NULL) ? pbstate_policy_area(PB_STATE_POLICY_AB) : NULL;

    if (ab == NULL) {
        uuid_clear(part_uu);
        return;
    }

    switch (ab->enable) {
    case PB_STATE_A_ENABLED:
        uuid_copy(part_uu, cfg->sys_a_uu);
        break;
    case PB_STATE_B_ENABLED:
        uuid_copy(part_uu, cfg->sys_b_uu);
        break;
    default:
        uuid_clear(part_uu);
    }
}

const char *boot_ab_part_uu_to_name(uuid_t part_uu)
{
    if (cfg == NULL)
        return "?";

    if (uuid_compare(part_uu, cfg->sys_a_uu) == 0) {
        return "A";
    } else if (uuid_compare(part_uu, cfg->sys_b_uu) == 0) {
        return "B";
    } else {
        return "?";
    }
}

int boot_ab_state_read_board_reg(unsigned int index, uint32_t *value)
{
    return pbstate_read_board_reg(index, value);
}

int boot_ab_state_write_board_reg(unsigned int index, uint32_t value)
{
    return pbstate_write_board_reg(index, value);
}

static int policy_ab_init(const struct boot_policy *policy)
{
    return boot_ab_state_init(policy->config);
}

const struct boot_policy_ops boot_policy_ab_ops = {
    .init = policy_ab_init,
    .next = policy_ab_next,
    .report = policy_ab_report,
    .mode = policy_ab_mode,
    .activate = boot_ab_state_set_boot_partition,
    .status = boot_ab_state_get_boot_partition,
    .system_name = boot_ab_part_uu_to_name,
};
