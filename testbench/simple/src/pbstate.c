/*
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Marks the booted system verified in pb's state, what pbstate's
 * pbstate_set_system_verified() does on Linux, with the code it uses: the
 * state's core (boot/pbstate_core.h), which reads the primary copy, or the
 * backup when the primary is bad, and writes both, and A/B's operations
 * (tools/pbstate's pbstate_ab.h). What is here is the storage, the board's
 * board_state_read() and board_state_write().
 */

#include <boot/pb_state_blob.h>
#include <boot/pbstate_core.h>
#include <pbstate_ab.h>

#include "app.h"

static struct pb_boot_state state __attribute__((aligned(4)));

static int read_copy(void *ctx, unsigned int copy, struct pb_boot_state *block)
{
    (void)ctx;

    return (board_state_read(copy, block, sizeof(*block)) == 0) ? 0 : -1;
}

static int write_copy(void *ctx, unsigned int copy, const struct pb_boot_state *block)
{
    (void)ctx;

    return (board_state_write(copy, block, sizeof(*block)) == 0) ? 0 : -10 - (int)copy;
}

static const struct pbstate_io io = {
    .read = read_copy,
    .write = write_copy,
};

void pbstate_report(void)
{
    const struct pb_ab_state *ab;

    print("MCUTEST STATE ");
    if (pbstate_core_load(&io, &state, NULL) != 0) {
        print("invalid\n");
        return;
    }

    ab = pbstate_core_policy_area(&state, PB_STATE_POLICY_AB);

    /* Another policy's state (boot.md 3.7): nothing of it is A/B's */
    if (ab == NULL) {
        print("policy ");
        print_hex(state.policy);
        print("\n");
        return;
    }

    print("enable ");
    print_hex(ab->enable);
    print(" verified ");
    print_hex(ab->verified);
    print(" attempts ");
    print_dec(ab->remaining_boot_attempts);
    print(" error ");
    print_hex(ab->error);
    print("\n");
}

int pbstate_set_verified(char system)
{
    struct pb_ab_state *ab;
    int rc;

    if (pbstate_core_load(&io, &state, NULL) != 0)
        return -2;

    ab = pbstate_core_policy_area(&state, PB_STATE_POLICY_AB);

    if (ab == NULL)
        return -4;

    (void)pbstate_ab_set_verified(ab, (system == 'A') ? PBSTATE_AB_SYSTEM_A : PBSTATE_AB_SYSTEM_B);

    /* The CRC, the primary, then the backup: -10 or -11 for the copy that
     * couldn't be written */
    rc = pbstate_core_commit(&io, &state);

    if (rc != 0)
        return rc;

    /* Read back what pb will read */
    if (read_copy(NULL, PBSTATE_COPY_PRIMARY, &state) != 0)
        return -3;

    return (pbstate_core_check(&state) == PBSTATE_CHECK_OK) ? 0 : -3;
}
