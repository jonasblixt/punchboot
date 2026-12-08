/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The core of pbstate (boot/pbstate_core.h). Freestanding: it is built into
 * pb, into the OS's library and into bare metal applications, and uses
 * nothing but pb's crc32().
 */

#include <boot/pbstate_core.h>
#include <pb/crc.h>
#include <stddef.h>

/* The layout the format fixes (boot.md 3.7, 7) */
typedef char pbstate_size_is_512[(sizeof(struct pb_boot_state) == 512) ? 1 : -1];
typedef char
    pbstate_area_at_4[(offsetof(struct pb_boot_state, enable) == PB_STATE_POLICY_AREA_OFFSET) ? 1
                                                                                              : -1];
typedef char pbstate_id_after_area[(offsetof(struct pb_boot_state, policy) ==
                                    PB_STATE_POLICY_AREA_OFFSET + PB_STATE_POLICY_AREA_SIZE)
                                       ? 1
                                       : -1];
typedef char pbstate_regs_at_492[(offsetof(struct pb_boot_state, board_regs) == 492) ? 1 : -1];
typedef char pbstate_crc_at_508[(offsetof(struct pb_boot_state, crc) == 508) ? 1 : -1];
typedef char pbstate_ab_fits[(sizeof(struct pb_ab_state) <= PB_STATE_POLICY_AREA_SIZE) ? 1 : -1];

/* No C library: these are all the core needs of one */
static void copy_state(struct pb_boot_state *to, const struct pb_boot_state *from)
{
    const uint8_t *s = (const uint8_t *)from;
    uint8_t *d = (uint8_t *)to;

    for (size_t i = 0; i < sizeof(*to); i++)
        d[i] = s[i];
}

static bool same_state(const struct pb_boot_state *a, const struct pb_boot_state *b)
{
    const uint8_t *x = (const uint8_t *)a;
    const uint8_t *y = (const uint8_t *)b;

    for (size_t i = 0; i < sizeof(*a); i++) {
        if (x[i] != y[i])
            return false;
    }

    return true;
}

static void clear(uint8_t *p, size_t length)
{
    for (size_t i = 0; i < length; i++)
        p[i] = 0;
}

static uint8_t *area_of(struct pb_boot_state *state)
{
    return (uint8_t *)state + PB_STATE_POLICY_AREA_OFFSET;
}

/* The CRC is over the block with its crc field zero: the bytes before the
 * field, then four zeros in its place. The field is the block's last */
static uint32_t crc_of(const struct pb_boot_state *state)
{
    static const uint8_t zeros[sizeof(state->crc)];
    uint32_t crc;

    crc = crc32(0, (const uint8_t *)state, offsetof(struct pb_boot_state, crc));
    return crc32(crc, zeros, sizeof(zeros));
}

enum pbstate_check pbstate_core_check(const struct pb_boot_state *state)
{
    if (state->magic != PB_STATE_MAGIC)
        return PBSTATE_CHECK_MAGIC;

    if (state->crc != crc_of(state))
        return PBSTATE_CHECK_CRC;

    return PBSTATE_CHECK_OK;
}

void pbstate_core_defaults(struct pb_boot_state *state)
{
    clear((uint8_t *)state, sizeof(*state));
    state->magic = PB_STATE_MAGIC;
}

static void clear_report(struct pbstate_report *report)
{
    report->primary_rc = 0;
    report->backup_rc = 0;
    report->primary_check = PBSTATE_CHECK_OK;
    report->backup_check = PBSTATE_CHECK_OK;
    report->backup_read = false;
    report->repair = PBSTATE_REPAIR_NONE;
    report->write_rc = 0;
    report->known = false;
}

int pbstate_core_load(const struct pbstate_io *io,
                      struct pb_boot_state *state,
                      struct pbstate_report *report)
{
    struct pbstate_report local;

    if (report == NULL)
        report = &local;

    clear_report(report);

    report->primary_rc = io->read(io->ctx, PBSTATE_COPY_PRIMARY, state);

    if (report->primary_rc == 0) {
        report->primary_check = pbstate_core_check(state);

        /* The backup isn't looked at: a write replaces it anyway */
        if (report->primary_check == PBSTATE_CHECK_OK) {
            report->known = true;
            return 0;
        }
    }

    report->backup_read = true;
    report->backup_rc = io->read(io->ctx, PBSTATE_COPY_BACKUP, state);

    if (report->backup_rc != 0)
        return report->backup_rc;

    report->backup_check = pbstate_core_check(state);

    if (report->backup_check != PBSTATE_CHECK_OK)
        return PBSTATE_CORE_ERR_NO_STATE;

    report->known = true;
    return 0;
}

int pbstate_core_commit(const struct pbstate_io *io, struct pb_boot_state *state)
{
    int rc;

    state->crc = crc_of(state);

    rc = io->write(io->ctx, PBSTATE_COPY_PRIMARY, state);

    if (rc != 0)
        return rc;

    return io->write(io->ctx, PBSTATE_COPY_BACKUP, state);
}

int pbstate_core_load_repair(const struct pbstate_io *io,
                             struct pb_boot_state *state,
                             struct pb_boot_state *scratch,
                             struct pbstate_report *report)
{
    bool primary_ok = false;
    bool backup_ok = false;
    int read_rc;

    clear_report(report);

    /* A copy that can't be read isn't a corrupt one */
    report->primary_rc = io->read(io->ctx, PBSTATE_COPY_PRIMARY, state);

    if (report->primary_rc == 0) {
        report->primary_check = pbstate_core_check(state);
        primary_ok = (report->primary_check == PBSTATE_CHECK_OK);
    }

    report->backup_read = true;
    report->backup_rc = io->read(io->ctx, PBSTATE_COPY_BACKUP, scratch);

    if (report->backup_rc == 0) {
        report->backup_check = pbstate_core_check(scratch);
        backup_ok = (report->backup_check == PBSTATE_CHECK_OK);
    }

    read_rc = (report->primary_rc != 0) ? report->primary_rc : report->backup_rc;

    if (!primary_ok && !backup_ok && read_rc != 0) {
        /* The copy that wasn't read may be a good one: nothing is written
         * over it. In memory nothing is enabled, and the state isn't known */
        pbstate_core_defaults(state);
        return read_rc;
    }

    /* From here the state in memory is a state that was read, or the
     * defaults for one that was read and is bad, also when it can't be
     * written */
    report->known = true;

    if (!primary_ok && !backup_ok) {
        report->repair = PBSTATE_REPAIR_DEFAULTS;
        pbstate_core_defaults(state);
        report->write_rc = pbstate_core_commit(io, state);
        return report->write_rc;
    }

    if (primary_ok && !backup_ok) {
        /* The state is the primary's, as it was read, with its CRC. The
         * primary is the one good copy and isn't written: a commit would
         * write it first, and power lost in that write leaves it torn
         * beside the backup that was to be repaired */
        report->repair = PBSTATE_REPAIR_BACKUP;
        report->write_rc = io->write(io->ctx, PBSTATE_COPY_BACKUP, state);
        return report->write_rc;
    }

    if (!primary_ok) {
        report->repair = PBSTATE_REPAIR_PRIMARY;
        copy_state(state, scratch);
        report->write_rc = pbstate_core_commit(io, state);
        return report->write_rc;
    }

    if (!same_state(state, scratch)) {
        /* Both are valid and they differ: a commit was cut between its two
         * writes. The primary is written first, so it has the newer state,
         * and the backup gets it; the primary stays as it is. A backup that
         * is left behind comes back when the primary goes bad. The state is
         * the primary's also when the backup can't be written */
        report->repair = PBSTATE_REPAIR_BACKUP_BEHIND;
        report->write_rc = io->write(io->ctx, PBSTATE_COPY_BACKUP, state);
    }

    return 0;
}

/* In reverse, so that the registers can grow downwards */
static bool board_reg_index(unsigned int index, unsigned int *at)
{
    if (index > (PB_STATE_NO_OF_BOARD_REGS - 1))
        return false;

    *at = PB_STATE_NO_OF_BOARD_REGS - index - 1;
    return true;
}

int pbstate_core_read_board_reg(const struct pb_boot_state *state,
                                unsigned int index,
                                uint32_t *value)
{
    unsigned int at;

    if (!board_reg_index(index, &at))
        return PBSTATE_CORE_ERR_PARAM;

    *value = state->board_regs[at];
    return 0;
}

int pbstate_core_write_board_reg(struct pb_boot_state *state, unsigned int index, uint32_t value)
{
    unsigned int at;

    if (!board_reg_index(index, &at))
        return PBSTATE_CORE_ERR_PARAM;

    state->board_regs[at] = value;
    return 0;
}

void *pbstate_core_policy_area(struct pb_boot_state *state, uint32_t policy)
{
    if (state->policy != policy)
        return NULL;

    return area_of(state);
}

void *pbstate_core_policy_claim(struct pb_boot_state *state, uint32_t policy)
{
    const uint8_t *area = area_of(state);

    if (state->policy == policy)
        return area_of(state);

    for (size_t i = 0; i < PB_STATE_POLICY_AREA_SIZE; i++) {
        if (area[i] != 0)
            return NULL;
    }

    state->policy = policy;
    return area_of(state);
}

void *pbstate_core_policy_reset(struct pb_boot_state *state, uint32_t policy)
{
    clear(area_of(state), PB_STATE_POLICY_AREA_SIZE);
    state->policy = policy;
    return area_of(state);
}
