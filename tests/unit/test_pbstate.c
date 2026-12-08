/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * libpbstate (tools/pbstate/src/pbstate.c), the OS's side of the A/B state
 * (boot.md 3.5, 3.7), on two files in a temporary directory that stand for
 * the primary and the backup state partitions.
 */

#include <errno.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cmocka.h>

#include <boot/pb_state_blob.h>
#include <pb/crc.h>

#include "pbstate.h"

static char dir[] = "/tmp/test_pbstate.XXXXXX";
static char primary[sizeof(dir) + 16];
static char backup[sizeof(dir) + 16];

/* libc's sync() flushes every file system of the machine: this one counts.
 * The library is linked into the test, so its calls come here */
static unsigned int syncs;

void sync(void)
{
    syncs++;
}

static void write_file(const char *path, const struct pb_boot_state *s)
{
    FILE *f = fopen(path, "wb");

    assert_non_null(f);
    assert_int_equal(fwrite(s, sizeof(*s), 1, f), 1);
    assert_int_equal(fclose(f), 0);
}

static void read_file(const char *path, struct pb_boot_state *s)
{
    FILE *f = fopen(path, "rb");

    assert_non_null(f);
    assert_int_equal(fread(s, sizeof(*s), 1, f), 1);
    assert_int_equal(fclose(f), 0);
}

/* A valid state in both copies, as pb writes it */
static void write_state(uint32_t enable, uint32_t verified, uint32_t attempts, uint32_t error)
{
    struct pb_boot_state s;

    memset(&s, 0, sizeof(s));
    s.magic = PB_STATE_MAGIC;
    s.enable = enable;
    s.verified = verified;
    s.remaining_boot_attempts = attempts;
    s.error = error;
    s.crc = crc32(0, (const uint8_t *)&s, sizeof(s));
    write_file(primary, &s);
    write_file(backup, &s);
}

/* Both copies are valid, the same, and hold these values */
static void assert_state(uint32_t enable, uint32_t verified, uint32_t attempts, uint32_t error)
{
    struct pb_boot_state p, b;
    uint32_t crc;

    read_file(primary, &p);
    read_file(backup, &b);
    assert_memory_equal(&p, &b, sizeof(p));

    crc = p.crc;
    p.crc = 0;
    assert_int_equal(crc, crc32(0, (const uint8_t *)&p, sizeof(p)));
    assert_int_equal(p.magic, PB_STATE_MAGIC);
    assert_int_equal(p.enable, enable);
    assert_int_equal(p.verified, verified);
    assert_int_equal(p.remaining_boot_attempts, attempts);
    assert_int_equal(p.error, error);
}

static int group_setup(void **state)
{
    (void)state;

    if (mkdtemp(dir) == NULL)
        return -1;

    snprintf(primary, sizeof(primary), "%s/primary", dir);
    snprintf(backup, sizeof(backup), "%s/backup", dir);
    return pbstate_init(primary, backup, NULL);
}

static int group_teardown(void **state)
{
    (void)state;
    unlink(primary);
    unlink(backup);
    return rmdir(dir);
}

/* boot.md 3.5, rule 1: the OS confirms the enabled slot's trial, which ends
 * it */
static void test_confirming_the_enabled_slot_ends_its_trial(void **state)
{
    (void)state;

    write_state(PB_STATE_A_ENABLED, 0, 3, 0);
    assert_int_equal(pbstate_set_system_verified(PBSTATE_SYSTEM_A), 0);
    assert_state(PB_STATE_A_ENABLED, PB_STATE_A_VERIFIED, 0, 0);

    write_state(PB_STATE_B_ENABLED, PB_STATE_A_VERIFIED, 2, 0);
    assert_int_equal(pbstate_set_system_verified(PBSTATE_SYSTEM_B), 0);
    assert_state(PB_STATE_B_ENABLED, PB_STATE_A_VERIFIED | PB_STATE_B_VERIFIED, 0, 0);
}

/*
 * boot.md 3.5, rule 3: a trial that failed is tried again on the next boots
 * until its attempts run out. Confirming the other slot, which the fallback
 * boot runs, marks that slot and leaves the trial going (F-180: it ended the
 * trial, and the next boot rolled back)
 */
static void test_confirming_the_other_slot_keeps_the_trial(void **state)
{
    (void)state;

    write_state(PB_STATE_A_ENABLED, 0, 3, 0);
    assert_int_equal(pbstate_set_system_verified(PBSTATE_SYSTEM_B), 0);
    assert_state(PB_STATE_A_ENABLED, PB_STATE_B_VERIFIED, 3, 0);
    assert_int_equal(pbstate_is_system_active(PBSTATE_SYSTEM_A), 1);
    assert_int_equal(pbstate_is_system_verified(PBSTATE_SYSTEM_A), 0);

    write_state(PB_STATE_B_ENABLED, PB_STATE_A_VERIFIED, 2, 0);
    assert_int_equal(pbstate_set_system_verified(PBSTATE_SYSTEM_A), 0);
    assert_state(PB_STATE_B_ENABLED, PB_STATE_A_VERIFIED, 2, 0);
}

/* F-180: no system has no verified state, -EINVAL; it was a copy of the
 * active answer, 1 whenever a system was enabled */
static void test_verified_of_no_system(void **state)
{
    (void)state;

    write_state(PB_STATE_A_ENABLED, PB_STATE_A_VERIFIED, 0, 0);
    assert_int_equal(pbstate_is_system_verified(PBSTATE_SYSTEM_NONE), -EINVAL);
    write_state(0, 0, 0, 0);
    assert_int_equal(pbstate_is_system_verified(PBSTATE_SYSTEM_NONE), -EINVAL);
}

/* A read leaves the file systems alone (F-221: every read ended in sync(),
 * ten of them in 'pbstate -i') */
static void test_a_read_does_not_sync(void **state)
{
    unsigned int attempts;
    uint32_t value;

    (void)state;
    write_state(PB_STATE_A_ENABLED, PB_STATE_A_VERIFIED, 0, 0);
    syncs = 0;

    assert_int_equal(pbstate_is_system_active(PBSTATE_SYSTEM_A), 1);
    assert_int_equal(pbstate_is_system_verified(PBSTATE_SYSTEM_A), 1);
    assert_int_equal(pbstate_get_remaining_boot_attempts(&attempts), 0);
    assert_int_equal(pbstate_get_errors(&value), 0);
    assert_int_equal(pbstate_read_board_reg(0, &value), 0);
    assert_int_equal(syncs, 0);
}

/* What is written is still synced, once per write */
static void test_a_write_syncs(void **state)
{
    (void)state;
    write_state(PB_STATE_A_ENABLED, PB_STATE_A_VERIFIED, 0, 0);
    syncs = 0;

    assert_int_equal(pbstate_write_board_reg(0, 1), 0);
    assert_int_equal(syncs, 1);
    assert_int_equal(pbstate_set_system_verified(PBSTATE_SYSTEM_A), 0);
    assert_int_equal(syncs, 2);
}

/*
 * boot.md 3: a primary that can't be read is as one that is corrupt, the
 * backup is used (F-405: the read's error was returned, where pb boots from
 * a good backup). A write repairs the primary.
 */
static void test_a_primary_that_cannot_be_read_falls_back(void **state)
{
    unsigned int attempts;
    uint32_t value;

    (void)state;

    for (off_t length = 0; length < (off_t)sizeof(struct pb_boot_state); length += 13) {
        write_state(PB_STATE_B_ENABLED, PB_STATE_A_VERIFIED, 2, 0);
        assert_int_equal(truncate(primary, length), 0);

        assert_int_equal(pbstate_is_system_active(PBSTATE_SYSTEM_B), 1);
        assert_int_equal(pbstate_is_system_verified(PBSTATE_SYSTEM_A), 1);
        assert_int_equal(pbstate_get_remaining_boot_attempts(&attempts), 0);
        assert_int_equal(attempts, 2);
        assert_int_equal(pbstate_get_errors(&value), 0);

        assert_int_equal(pbstate_set_system_verified(PBSTATE_SYSTEM_B), 0);
        assert_state(PB_STATE_B_ENABLED, PB_STATE_A_VERIFIED | PB_STATE_B_VERIFIED, 0, 0);
    }
}

/* Both copies bad: the error, and nothing written */
static void test_no_copy_can_be_read(void **state)
{
    struct stat st;

    (void)state;

    write_state(PB_STATE_A_ENABLED, PB_STATE_A_VERIFIED, 0, 0);
    assert_int_equal(truncate(primary, 0), 0);
    assert_int_equal(truncate(backup, 7), 0);

    assert_int_equal(pbstate_is_system_active(PBSTATE_SYSTEM_A), -EIO);
    assert_int_equal(pbstate_set_system_verified(PBSTATE_SYSTEM_B), -EIO);
    assert_int_equal(pbstate_write_board_reg(0, 1), -EIO);

    assert_int_equal(stat(primary, &st), 0);
    assert_int_equal(st.st_size, 0);
    assert_int_equal(stat(backup, &st), 0);
    assert_int_equal(st.st_size, 7);
}

/*
 * boot.md 3.7 (D-110): the state's area is another policy's. A/B's
 * operations are refused, -ENOTSUP, and nothing of the state is taken or
 * written. The board's registers are the board's whatever the policy, and
 * their write keeps the policy's area and its id.
 */
static void test_another_policys_state_is_refused(void **state)
{
    struct pb_boot_state s, after;
    unsigned int attempts = 77;
    uint32_t value = 0;
    (void)state;

    memset(&s, 0, sizeof(s));
    s.magic = PB_STATE_MAGIC;
    s.policy = PB_STATE_POLICY_BOARD + 1;
    s.enable = PB_STATE_A_ENABLED; /* The other policy's own use of the word */
    s.verified = PB_STATE_A_VERIFIED;
    s.policy_rz[sizeof(s.policy_rz) - 1] = 0x5a;
    s.rz[0] = 0xa5;
    s.board_regs[PB_STATE_NO_OF_BOARD_REGS - 1] = 0x11223344;
    s.crc = crc32(0, (const uint8_t *)&s, sizeof(s));
    write_file(primary, &s);
    write_file(backup, &s);
    syncs = 0;

    assert_int_equal(pbstate_is_system_active(PBSTATE_SYSTEM_A), -ENOTSUP);
    assert_int_equal(pbstate_is_system_active(PBSTATE_SYSTEM_NONE), -ENOTSUP);
    assert_int_equal(pbstate_is_system_verified(PBSTATE_SYSTEM_A), -ENOTSUP);
    assert_int_equal(pbstate_get_remaining_boot_attempts(&attempts), -ENOTSUP);
    assert_int_equal(attempts, 77);
    assert_int_equal(pbstate_get_errors(&value), -ENOTSUP);
    assert_int_equal(pbstate_clear_error(0xffffffff), -ENOTSUP);
    assert_int_equal(pbstate_force_rollback(), -ENOTSUP);
    assert_int_equal(pbstate_switch_system(PBSTATE_SYSTEM_B, 3), -ENOTSUP);
    assert_int_equal(pbstate_switch_system(PBSTATE_SYSTEM_NONE, 0), -ENOTSUP);
    assert_int_equal(pbstate_invalidate_system(PBSTATE_SYSTEM_A), -ENOTSUP);
    assert_int_equal(pbstate_set_system_verified(PBSTATE_SYSTEM_A), -ENOTSUP);

    assert_int_equal(syncs, 0);
    read_file(primary, &after);
    assert_memory_equal(&after, &s, sizeof(s));
    read_file(backup, &after);
    assert_memory_equal(&after, &s, sizeof(s));

    assert_int_equal(pbstate_read_board_reg(0, &value), 0);
    assert_int_equal(value, 0x11223344);
    assert_int_equal(pbstate_write_board_reg(1, 0x55667788), 0);
    assert_int_equal(pbstate_clear_set_board_reg(0, 0xff, 0x01), 0);

    s.board_regs[PB_STATE_NO_OF_BOARD_REGS - 1] = 0x11223301;
    s.board_regs[PB_STATE_NO_OF_BOARD_REGS - 2] = 0x55667788;
    s.crc = 0;
    s.crc = crc32(0, (const uint8_t *)&s, sizeof(s));
    read_file(primary, &after);
    assert_memory_equal(&after, &s, sizeof(s));
    read_file(backup, &after);
    assert_memory_equal(&after, &s, sizeof(s));
}

/* The bytes of the block that aren't A/B's four words or the register
 * written are kept by every write: the rest of the policy's area, the
 * reserved bytes and the other registers */
static void test_a_write_keeps_the_rest_of_the_block(void **state)
{
    struct pb_boot_state s, after;
    (void)state;

    memset(&s, 0, sizeof(s));
    s.magic = PB_STATE_MAGIC;
    s.enable = PB_STATE_A_ENABLED;
    s.remaining_boot_attempts = 2;
    memset(s.policy_rz, 0x3c, sizeof(s.policy_rz));
    memset(s.rz, 0xc3, sizeof(s.rz));
    s.board_regs[0] = 0xdeadbeef;
    s.crc = crc32(0, (const uint8_t *)&s, sizeof(s));
    write_file(primary, &s);
    write_file(backup, &s);

    assert_int_equal(pbstate_set_system_verified(PBSTATE_SYSTEM_A), 0);
    assert_int_equal(pbstate_write_board_reg(0, 0x1), 0);

    s.verified = PB_STATE_A_VERIFIED;
    s.remaining_boot_attempts = 0;
    s.board_regs[PB_STATE_NO_OF_BOARD_REGS - 1] = 0x1;
    s.crc = 0;
    s.crc = crc32(0, (const uint8_t *)&s, sizeof(s));
    read_file(primary, &after);
    assert_memory_equal(&after, &s, sizeof(s));
    read_file(backup, &after);
    assert_memory_equal(&after, &s, sizeof(s));
}

/* The operations with every system, and with what isn't one: the answers
 * and the errors of the library before it had a core (2.x's too) */
static void test_the_operations_and_their_errors(void **state)
{
    pbstate_system_t bad = (pbstate_system_t)7;
    (void)state;

    write_state(PB_STATE_A_ENABLED, PB_STATE_A_VERIFIED, 0, 0x3);
    assert_int_equal(pbstate_is_system_active(PBSTATE_SYSTEM_A), 1);
    assert_int_equal(pbstate_is_system_active(PBSTATE_SYSTEM_B), 0);
    assert_int_equal(pbstate_is_system_active(PBSTATE_SYSTEM_NONE), 1);
    assert_int_equal(pbstate_is_system_active(bad), 0);
    assert_int_equal(pbstate_is_system_verified(PBSTATE_SYSTEM_B), 0);
    assert_int_equal(pbstate_is_system_verified(bad), 0);

    /* A verified system isn't rolled back */
    assert_int_equal(pbstate_force_rollback(), -EPERM);
    assert_state(PB_STATE_A_ENABLED, PB_STATE_A_VERIFIED, 0, 0x3);

    assert_int_equal(pbstate_clear_error(0x1), 0);
    assert_state(PB_STATE_A_ENABLED, PB_STATE_A_VERIFIED, 0, 0x2);

    /* A trial of B: not verified, the attempts, and the errors cleared */
    assert_int_equal(pbstate_switch_system(PBSTATE_SYSTEM_B, 3), 0);
    assert_state(PB_STATE_B_ENABLED, PB_STATE_A_VERIFIED, 3, 0);
    assert_int_equal(pbstate_force_rollback(), 0);
    assert_state(PB_STATE_B_ENABLED, PB_STATE_A_VERIFIED, 0, 0);

    /* Without attempts the system is verified at once */
    assert_int_equal(pbstate_switch_system(PBSTATE_SYSTEM_B, 0), 0);
    assert_state(PB_STATE_B_ENABLED, PB_STATE_A_VERIFIED | PB_STATE_B_VERIFIED, 0, 0);

    assert_int_equal(pbstate_invalidate_system(PBSTATE_SYSTEM_A), 0);
    assert_state(PB_STATE_B_ENABLED, PB_STATE_B_VERIFIED, 0, 0);
    assert_int_equal(pbstate_invalidate_system(PBSTATE_SYSTEM_NONE), -EINVAL);
    assert_int_equal(pbstate_invalidate_system(bad), -EINVAL);

    assert_int_equal(pbstate_switch_system(bad, 1), -EINVAL);
    assert_int_equal(pbstate_set_system_verified(bad), -EINVAL);
    assert_int_equal(pbstate_set_system_verified(PBSTATE_SYSTEM_NONE), 0);
    assert_state(PB_STATE_B_ENABLED, PB_STATE_B_VERIFIED, 0, 0);

    assert_int_equal(pbstate_switch_system(PBSTATE_SYSTEM_NONE, 0), 0);
    assert_state(0, PB_STATE_B_VERIFIED, 0, 0);
    assert_int_equal(pbstate_is_system_active(PBSTATE_SYSTEM_NONE), 0);

    assert_int_equal(pbstate_read_board_reg(PB_STATE_NO_OF_BOARD_REGS, NULL), -EINVAL);
    assert_int_equal(pbstate_write_board_reg(PB_STATE_NO_OF_BOARD_REGS, 1), -EINVAL);
    assert_int_equal(pbstate_clear_set_board_reg(PB_STATE_NO_OF_BOARD_REGS, 1, 1), -EINVAL);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_confirming_the_enabled_slot_ends_its_trial),
        cmocka_unit_test(test_confirming_the_other_slot_keeps_the_trial),
        cmocka_unit_test(test_a_read_does_not_sync),
        cmocka_unit_test(test_verified_of_no_system),
        cmocka_unit_test(test_a_write_syncs),
        cmocka_unit_test(test_a_primary_that_cannot_be_read_falls_back),
        cmocka_unit_test(test_no_copy_can_be_read),
        cmocka_unit_test(test_another_policys_state_is_refused),
        cmocka_unit_test(test_a_write_keeps_the_rest_of_the_block),
        cmocka_unit_test(test_the_operations_and_their_errors),
    };

    return cmocka_run_group_tests(tests, group_setup, group_teardown);
}
