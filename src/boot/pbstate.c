/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * pb's state on two partitions (boot/pbstate.h, boot.md 3.7). What is done
 * with the block and its copies is the core's (pbstate_core.c), shared with
 * the OS's side; here are the block devices, the buffers and the log.
 */

#include <boot/pbstate.h>
#include <boot/pbstate_core.h>
#include <pb/bio.h>
#include <pb/dma.h>
#include <pb/pb.h>
#include <stdio.h>

/* The copies' partitions, by PBSTATE_COPY_* */
static bio_dev_t parts[2];
/* Read by a device: each owns its cache lines (bio.md 3.1). In .bss, not
 * PB_DMA_BUFFER()'s .no_init: after a set up that found no partitions the
 * state is read with no copy read into it, and is zeros, as it always was */
PB_STATIC_ASSERT(sizeof(struct pb_boot_state) % PB_DMA_ALIGN == 0, "whole lines");
/* Read by the boot and command mode, after plat_init() */
static struct pb_boot_state boot_state __aligned(PB_DMA_ALIGN) __dram_bss;
static struct pb_boot_state boot_state_backup __aligned(PB_DMA_ALIGN) __dram_bss;
/*
 * How far the set up got (F-393): after one that failed, every function is
 * safe to call.
 *
 * parts_found: the state partitions are in the table and the two handles
 * are theirs. Without it nothing is read or written.
 *
 * state_known: the state in memory is the one that was read, or the
 * defaults for a state that was read and is bad. When a copy couldn't be
 * read and no good one was found it isn't: no policy gets its area and
 * nothing of memory is written over the copy on the disk, but by the host's
 * repair, pbstate_policy_install() and a commit (board.md 2.1).
 */
static bool parts_found;
static bool state_known;
/* The board has a state: a set up was asked for with its data */
static bool configured;

static int read_copy(void *ctx, unsigned int copy, struct pb_boot_state *state)
{
    (void)ctx;
    return bio_read(parts[copy], 0, sizeof(struct pb_boot_state), state);
}

/* On a medium that only clears bits when it is written (NOR) bio_write()
 * erases the state's blocks first, and pads the last one: the state is 512
 * bytes, a part of one block or several (bio.md 3.2, 3.3) */
static int write_copy(void *ctx, unsigned int copy, const struct pb_boot_state *state)
{
    (void)ctx;
    return bio_write(parts[copy], 0, sizeof(struct pb_boot_state), state);
}

static const struct pbstate_io io = {
    .read = read_copy,
    .write = write_copy,
};

static void log_copy(const char *name, int rc, enum pbstate_check check)
{
    if (rc != PB_OK) {
        LOG_ERR("%s boot state can't be read (%i)", name, rc);
    } else if (check == PBSTATE_CHECK_MAGIC) {
        LOG_ERR("%s boot state data corrupt: incorrect magic", name);
    } else if (check == PBSTATE_CHECK_CRC) {
        LOG_ERR("%s boot state data corrupt: CRC failed", name);
    }
}

int pbstate_setup(const struct pbstate_config *config)
{
    struct pbstate_report report;
    int rc;

    /* Until this set up has them: no handle and no state of a set up
     * before it, or of none. In memory nothing is enabled */
    parts_found = false;
    state_known = false;
    configured = (config != NULL);
    pbstate_core_defaults(&boot_state);

    if (config == NULL)
        return -PB_ERR_PARAM;

    parts[PBSTATE_COPY_PRIMARY] = bio_get_part_by_uu(config->primary_part_uu);

    if (parts[PBSTATE_COPY_PRIMARY] < 0) {
        LOG_ERR("Primary boot state partition not found");
    }

    parts[PBSTATE_COPY_BACKUP] = bio_get_part_by_uu(config->backup_part_uu);

    if (parts[PBSTATE_COPY_BACKUP] < 0) {
        LOG_ERR("Backup boot state partition not found");
    }

    /* No read or write with a handle that isn't one */
    if (parts[PBSTATE_COPY_PRIMARY] < 0)
        return parts[PBSTATE_COPY_PRIMARY];

    if (parts[PBSTATE_COPY_BACKUP] < 0)
        return parts[PBSTATE_COPY_BACKUP];

    parts_found = true;

    rc = pbstate_core_load_repair(&io, &boot_state, &boot_state_backup, &report);

    log_copy("Primary", report.primary_rc, report.primary_check);
    log_copy("Backup", report.backup_rc, report.backup_check);

    state_known = report.known;

    if (!state_known) {
        LOG_ERR("No valid state found, and a copy can't be read");
        return rc;
    }

    switch (report.repair) {
    case PBSTATE_REPAIR_DEFAULTS:
        LOG_ERR("No valid state found, installing default");
        break;
    case PBSTATE_REPAIR_BACKUP:
        LOG_ERR("Backup state corrupt, repairing");
        break;
    case PBSTATE_REPAIR_PRIMARY:
        LOG_ERR("Primary state corrupt, repairing");
        break;
    case PBSTATE_REPAIR_BACKUP_BEHIND:
        LOG_ERR("Backup state differs from the primary, updating");
        break;
    default:
        LOG_INFO("Boot state loaded");
        break;
    }

    if (report.repair != PBSTATE_REPAIR_NONE) {
        if (report.write_rc != PB_OK) {
            LOG_ERR("Could not write boot state (%i)", report.write_rc);
        } else {
            LOG_INFO("Boot state written");
        }
    }

    return rc;
}

bool pbstate_configured(void)
{
    return configured;
}

bool pbstate_writable(void)
{
    return parts_found;
}

void *pbstate_policy_area(uint32_t policy)
{
    if (!state_known)
        return NULL;

    return pbstate_core_policy_claim(&boot_state, policy);
}

void *pbstate_policy_install(uint32_t policy)
{
    void *area;

    if (!parts_found)
        return NULL;

    /* A state that isn't known is the defaults in memory: an area of
     * zeros, which the policy takes */
    area = pbstate_core_policy_claim(&boot_state, policy);

    if (area == NULL)
        area = pbstate_core_policy_reset(&boot_state, policy);

    return area;
}

int pbstate_commit(void)
{
    int rc;

    if (!parts_found)
        return -PB_ERR_STATE;

    rc = pbstate_core_commit(&io, &boot_state);

    if (rc != PB_OK) {
        LOG_ERR("Could not write boot state");
    } else {
        LOG_INFO("Boot state written");
        /* The host's repair of a state that couldn't be read (board.md
         * 2.1): what was written is the state from here */
        state_known = true;
    }

    return rc;
}

int pbstate_read_board_reg(unsigned int index, uint32_t *value)
{
    if (pbstate_core_read_board_reg(&boot_state, index, value) != 0)
        return -PB_ERR_PARAM;

    return PB_OK;
}

int pbstate_write_board_reg(unsigned int index, uint32_t value)
{
    uint32_t unused;

    if (pbstate_core_read_board_reg(&boot_state, index, &unused) != 0)
        return -PB_ERR_PARAM;

    /* Not set up, or a state that couldn't be read: the register isn't
     * written with the rest of what memory holds over the copy on the disk */
    if (!state_known)
        return -PB_ERR_STATE;

    (void)pbstate_core_write_board_reg(&boot_state, index, value);
    return pbstate_commit();
}
