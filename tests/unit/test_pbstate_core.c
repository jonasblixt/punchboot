/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The core of pbstate (src/boot/pbstate_core.c, boot.md 3.7) on two copies
 * in memory: what a copy is, how a reader and how pb take the state, the
 * order of a commit, the board registers, and whose the policy's area is.
 */

#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include <cmocka.h>

#include <boot/pb_state_blob.h>
#include <boot/pbstate_core.h>
#include <pb/crc.h>
#include <string.h>

#define ERR_READ   (-71)
#define ERR_WRITE  (-72)
#define POLICY_X   7
#define MAX_WRITES 8

struct copies {
    struct pb_boot_state copy[2];
    int read_rc[2];
    int write_rc[2];
    unsigned int reads[2];
    unsigned int written[MAX_WRITES]; /* The copies, in the order they were written */
    unsigned int writes;
};

static int read_copy(void *ctx, unsigned int copy, struct pb_boot_state *state)
{
    struct copies *c = ctx;

    c->reads[copy]++;

    if (c->read_rc[copy] != 0) {
        /* Nothing of a failed read is used: leave something behind */
        memset(state, 0xa5, sizeof(*state));
        return c->read_rc[copy];
    }

    memcpy(state, &c->copy[copy], sizeof(*state));
    return 0;
}

static int write_copy(void *ctx, unsigned int copy, const struct pb_boot_state *state)
{
    struct copies *c = ctx;

    assert_true(c->writes < MAX_WRITES);
    c->written[c->writes++] = copy;

    if (c->write_rc[copy] != 0)
        return c->write_rc[copy];

    memcpy(&c->copy[copy], state, sizeof(*state));
    return 0;
}

static struct copies copies;
static const struct pbstate_io io = {
    .read = read_copy,
    .write = write_copy,
    .ctx = &copies,
};

/* The CRC as 2.7.1 computes it: over the block with the field zero */
static uint32_t crc_2_7_1(const struct pb_boot_state *state)
{
    struct pb_boot_state s = *state;

    s.crc = 0;
    return crc32(0, (const uint8_t *)&s, sizeof(s));
}

/* A state as 2.7.1 writes it: A enabled and verified, the rest zero */
static void make_state(struct pb_boot_state *state, uint32_t attempts)
{
    memset(state, 0, sizeof(*state));
    state->magic = PB_STATE_MAGIC;
    state->enable = PB_STATE_A_ENABLED;
    state->verified = PB_STATE_A_VERIFIED;
    state->remaining_boot_attempts = attempts;
    state->crc = crc_2_7_1(state);
}

static int setup(void **state)
{
    (void)state;
    memset(&copies, 0, sizeof(copies));
    make_state(&copies.copy[PBSTATE_COPY_PRIMARY], 0);
    make_state(&copies.copy[PBSTATE_COPY_BACKUP], 0);
    return 0;
}

static void corrupt(unsigned int copy)
{
    copies.copy[copy].enable ^= 0x100;
}

/* The format's layout (boot.md 3.7), by its bytes */
static void test_layout(void **state)
{
    struct pb_boot_state s;
    uint8_t *bytes = (uint8_t *)&s;

    (void)state;

    assert_int_equal(sizeof(s), 512);
    assert_int_equal(offsetof(struct pb_boot_state, enable), PB_STATE_POLICY_AREA_OFFSET);
    assert_int_equal(offsetof(struct pb_boot_state, policy), 260);
    assert_int_equal(offsetof(struct pb_boot_state, rz), 264);
    assert_int_equal(offsetof(struct pb_boot_state, board_regs), 492);
    assert_int_equal(offsetof(struct pb_boot_state, crc), 508);
    assert_int_equal(offsetof(struct pb_ab_state, enable), 0);
    assert_int_equal(offsetof(struct pb_ab_state, verified), 4);
    assert_int_equal(offsetof(struct pb_ab_state, remaining_boot_attempts), 8);
    assert_int_equal(offsetof(struct pb_ab_state, error), 12);

    make_state(&s, 3);

    /* A/B's area is the block's four words after the magic */
    struct pb_ab_state *ab = pbstate_core_policy_area(&s, PB_STATE_POLICY_AB);
    assert_ptr_equal(ab, bytes + 4);
    assert_int_equal(ab->enable, PB_STATE_A_ENABLED);
    assert_int_equal(ab->verified, PB_STATE_A_VERIFIED);
    assert_int_equal(ab->remaining_boot_attempts, 3);
    assert_int_equal(ab->error, 0);
}

static void test_check(void **state)
{
    struct pb_boot_state s, before;

    (void)state;

    make_state(&s, 2);
    before = s;
    assert_int_equal(pbstate_core_check(&s), PBSTATE_CHECK_OK);
    assert_memory_equal(&s, &before, sizeof(s));

    s.magic ^= 1;
    assert_int_equal(pbstate_core_check(&s), PBSTATE_CHECK_MAGIC);
    s.magic ^= 1;

    s.rz[10] = 1;
    assert_int_equal(pbstate_core_check(&s), PBSTATE_CHECK_CRC);
    s.rz[10] = 0;

    s.crc ^= 1;
    assert_int_equal(pbstate_core_check(&s), PBSTATE_CHECK_CRC);

    memset(&s, 0, sizeof(s));
    assert_int_equal(pbstate_core_check(&s), PBSTATE_CHECK_MAGIC);
    memset(&s, 0xff, sizeof(s));
    assert_int_equal(pbstate_core_check(&s), PBSTATE_CHECK_MAGIC);
}

static void test_defaults(void **state)
{
    struct pb_boot_state s, zeros;

    (void)state;

    memset(&s, 0xff, sizeof(s));
    pbstate_core_defaults(&s);
    assert_int_equal(s.magic, PB_STATE_MAGIC);
    assert_int_equal(s.policy, PB_STATE_POLICY_AB);
    s.magic = 0;
    memset(&zeros, 0, sizeof(zeros));
    assert_memory_equal(&s, &zeros, sizeof(s));
}

/* A reader: the primary, or the backup when the primary is no state */
static void test_load(void **state)
{
    struct pb_boot_state s;
    struct pbstate_report report;

    (void)state;

    make_state(&copies.copy[PBSTATE_COPY_BACKUP], 5);

    assert_int_equal(pbstate_core_load(&io, &s, &report), 0);
    assert_int_equal(s.remaining_boot_attempts, 0);
    assert_true(report.known);
    assert_false(report.backup_read);
    assert_int_equal(copies.reads[PBSTATE_COPY_BACKUP], 0);

    /* Without a report */
    assert_int_equal(pbstate_core_load(&io, &s, NULL), 0);

    corrupt(PBSTATE_COPY_PRIMARY);
    assert_int_equal(pbstate_core_load(&io, &s, &report), 0);
    assert_int_equal(s.remaining_boot_attempts, 5);
    assert_int_equal(report.primary_check, PBSTATE_CHECK_CRC);
    assert_true(report.backup_read);
    assert_true(report.known);

    copies.read_rc[PBSTATE_COPY_PRIMARY] = ERR_READ;
    assert_int_equal(pbstate_core_load(&io, &s, &report), 0);
    assert_int_equal(s.remaining_boot_attempts, 5);
    assert_int_equal(report.primary_rc, ERR_READ);

    corrupt(PBSTATE_COPY_BACKUP);
    assert_int_equal(pbstate_core_load(&io, &s, &report), PBSTATE_CORE_ERR_NO_STATE);
    assert_false(report.known);

    copies.read_rc[PBSTATE_COPY_BACKUP] = ERR_READ - 1;
    assert_int_equal(pbstate_core_load(&io, &s, &report), ERR_READ - 1);
    assert_false(report.known);

    assert_int_equal(copies.writes, 0);
}

static void test_load_repair_good(void **state)
{
    struct pb_boot_state s, scratch;
    struct pbstate_report report;

    (void)state;

    assert_int_equal(pbstate_core_load_repair(&io, &s, &scratch, &report), 0);
    assert_true(report.known);
    assert_int_equal(report.repair, PBSTATE_REPAIR_NONE);
    assert_int_equal(copies.writes, 0);
    assert_memory_equal(&s, &copies.copy[PBSTATE_COPY_PRIMARY], sizeof(s));
}

static void test_load_repair_defaults(void **state)
{
    struct pb_boot_state s, scratch, defaults;
    struct pbstate_report report;

    (void)state;

    memset(&copies.copy, 0xff, sizeof(copies.copy));

    assert_int_equal(pbstate_core_load_repair(&io, &s, &scratch, &report), 0);
    assert_true(report.known);
    assert_int_equal(report.repair, PBSTATE_REPAIR_DEFAULTS);
    assert_int_equal(report.primary_check, PBSTATE_CHECK_MAGIC);
    assert_int_equal(report.backup_check, PBSTATE_CHECK_MAGIC);
    assert_int_equal(copies.writes, 2);
    assert_int_equal(copies.written[0], PBSTATE_COPY_PRIMARY);
    assert_int_equal(copies.written[1], PBSTATE_COPY_BACKUP);

    pbstate_core_defaults(&defaults);
    defaults.crc = crc_2_7_1(&defaults);
    assert_memory_equal(&copies.copy[PBSTATE_COPY_PRIMARY], &defaults, sizeof(defaults));
    assert_memory_equal(&copies.copy[PBSTATE_COPY_BACKUP], &defaults, sizeof(defaults));

    /* The write's error is the load's, and the state is known all the same */
    setup(NULL);
    memset(&copies.copy, 0, sizeof(copies.copy));
    copies.write_rc[PBSTATE_COPY_PRIMARY] = ERR_WRITE;
    assert_int_equal(pbstate_core_load_repair(&io, &s, &scratch, &report), ERR_WRITE);
    assert_true(report.known);
    assert_int_equal(report.write_rc, ERR_WRITE);
    assert_int_equal(copies.writes, 1);
}

/* The backup is bad or can't be read: it gets the primary's state, and the
 * primary, the one good copy, isn't written */
static void test_load_repair_backup(void **state)
{
    struct pb_boot_state s, scratch;
    struct pbstate_report report;

    (void)state;

    for (int unreadable = 0; unreadable < 2; unreadable++) {
        setup(NULL);
        make_state(&copies.copy[PBSTATE_COPY_PRIMARY], 4);

        if (unreadable)
            copies.read_rc[PBSTATE_COPY_BACKUP] = ERR_READ;
        else
            corrupt(PBSTATE_COPY_BACKUP);

        assert_int_equal(pbstate_core_load_repair(&io, &s, &scratch, &report), 0);
        assert_true(report.known);
        assert_int_equal(report.repair, PBSTATE_REPAIR_BACKUP);
        assert_int_equal(copies.writes, 1);
        assert_int_equal(copies.written[0], PBSTATE_COPY_BACKUP);
        assert_int_equal(s.remaining_boot_attempts, 4);
        assert_memory_equal(
            &copies.copy[PBSTATE_COPY_BACKUP], &copies.copy[PBSTATE_COPY_PRIMARY], sizeof(s));
    }

    /* A repair that can't be written is the load's error */
    setup(NULL);
    corrupt(PBSTATE_COPY_BACKUP);
    copies.write_rc[PBSTATE_COPY_BACKUP] = ERR_WRITE;
    assert_int_equal(pbstate_core_load_repair(&io, &s, &scratch, &report), ERR_WRITE);
    assert_true(report.known);
}

/* The primary is bad or can't be read: the state is the backup's, to both */
static void test_load_repair_primary(void **state)
{
    struct pb_boot_state s, scratch;
    struct pbstate_report report;

    (void)state;

    for (int unreadable = 0; unreadable < 2; unreadable++) {
        setup(NULL);
        make_state(&copies.copy[PBSTATE_COPY_BACKUP], 6);

        if (unreadable)
            copies.read_rc[PBSTATE_COPY_PRIMARY] = ERR_READ;
        else
            corrupt(PBSTATE_COPY_PRIMARY);

        assert_int_equal(pbstate_core_load_repair(&io, &s, &scratch, &report), 0);
        assert_true(report.known);
        assert_int_equal(report.repair, PBSTATE_REPAIR_PRIMARY);
        assert_int_equal(copies.writes, 2);
        assert_int_equal(copies.written[0], PBSTATE_COPY_PRIMARY);
        assert_int_equal(copies.written[1], PBSTATE_COPY_BACKUP);
        assert_int_equal(s.remaining_boot_attempts, 6);
        assert_int_equal(copies.copy[PBSTATE_COPY_PRIMARY].remaining_boot_attempts, 6);
        assert_int_equal(pbstate_core_check(&copies.copy[PBSTATE_COPY_PRIMARY]), PBSTATE_CHECK_OK);
    }
}

/* Two good copies that differ: the primary is the newer one. A backup that
 * can't be written is reported and is no error */
static void test_load_repair_backup_behind(void **state)
{
    struct pb_boot_state s, scratch;
    struct pbstate_report report;

    (void)state;

    make_state(&copies.copy[PBSTATE_COPY_PRIMARY], 2);
    make_state(&copies.copy[PBSTATE_COPY_BACKUP], 3);

    assert_int_equal(pbstate_core_load_repair(&io, &s, &scratch, &report), 0);
    assert_int_equal(report.repair, PBSTATE_REPAIR_BACKUP_BEHIND);
    assert_int_equal(copies.writes, 1);
    assert_int_equal(copies.written[0], PBSTATE_COPY_BACKUP);
    assert_int_equal(s.remaining_boot_attempts, 2);
    assert_int_equal(copies.copy[PBSTATE_COPY_BACKUP].remaining_boot_attempts, 2);

    setup(NULL);
    make_state(&copies.copy[PBSTATE_COPY_PRIMARY], 2);
    make_state(&copies.copy[PBSTATE_COPY_BACKUP], 3);
    copies.write_rc[PBSTATE_COPY_BACKUP] = ERR_WRITE;

    assert_int_equal(pbstate_core_load_repair(&io, &s, &scratch, &report), 0);
    assert_true(report.known);
    assert_int_equal(report.write_rc, ERR_WRITE);
    assert_int_equal(s.remaining_boot_attempts, 2);
}

/* No good copy and one that couldn't be read: it may be a good one, so
 * nothing is written, and the state isn't known */
static void test_load_repair_unknown(void **state)
{
    struct pb_boot_state s, scratch, defaults;
    struct pbstate_report report;

    (void)state;

    pbstate_core_defaults(&defaults);

    for (int which = 0; which < 3; which++) {
        setup(NULL);

        switch (which) {
        case 0: /* The primary can't be read, the backup is bad */
            copies.read_rc[PBSTATE_COPY_PRIMARY] = ERR_READ;
            corrupt(PBSTATE_COPY_BACKUP);
            break;
        case 1: /* The other way round */
            corrupt(PBSTATE_COPY_PRIMARY);
            copies.read_rc[PBSTATE_COPY_BACKUP] = ERR_READ;
            break;
        default: /* Neither can be read: the primary's error */
            copies.read_rc[PBSTATE_COPY_PRIMARY] = ERR_READ;
            copies.read_rc[PBSTATE_COPY_BACKUP] = ERR_READ - 1;
            break;
        }

        assert_int_equal(pbstate_core_load_repair(&io, &s, &scratch, &report), ERR_READ);
        assert_false(report.known);
        assert_int_equal(copies.writes, 0);
        assert_memory_equal(&s, &defaults, sizeof(s));
    }
}

static void test_commit(void **state)
{
    struct pb_boot_state s;

    (void)state;

    make_state(&s, 9);
    s.crc = 0;

    assert_int_equal(pbstate_core_commit(&io, &s), 0);
    assert_int_equal(copies.writes, 2);
    assert_int_equal(copies.written[0], PBSTATE_COPY_PRIMARY);
    assert_int_equal(copies.written[1], PBSTATE_COPY_BACKUP);
    assert_int_equal(s.crc, crc_2_7_1(&s));
    assert_memory_equal(&copies.copy[PBSTATE_COPY_PRIMARY], &s, sizeof(s));
    assert_memory_equal(&copies.copy[PBSTATE_COPY_BACKUP], &s, sizeof(s));

    /* The backup isn't written after a primary that failed */
    setup(NULL);
    copies.write_rc[PBSTATE_COPY_PRIMARY] = ERR_WRITE;
    assert_int_equal(pbstate_core_commit(&io, &s), ERR_WRITE);
    assert_int_equal(copies.writes, 1);

    setup(NULL);
    copies.write_rc[PBSTATE_COPY_BACKUP] = ERR_WRITE - 1;
    assert_int_equal(pbstate_core_commit(&io, &s), ERR_WRITE - 1);
    assert_int_equal(copies.writes, 2);
}

/* Register 0 is the block's last word before the CRC: they grow downwards */
static void test_board_regs(void **state)
{
    struct pb_boot_state s;
    uint32_t value = 0;

    (void)state;

    make_state(&s, 0);

    for (unsigned int i = 0; i < PB_STATE_NO_OF_BOARD_REGS; i++)
        assert_int_equal(pbstate_core_write_board_reg(&s, i, 0x1000 + i), 0);

    assert_int_equal(s.board_regs[3], 0x1000);
    assert_int_equal(s.board_regs[0], 0x1003);

    for (unsigned int i = 0; i < PB_STATE_NO_OF_BOARD_REGS; i++) {
        assert_int_equal(pbstate_core_read_board_reg(&s, i, &value), 0);
        assert_int_equal(value, 0x1000 + i);
    }

    value = 0x55;
    assert_int_equal(pbstate_core_read_board_reg(&s, PB_STATE_NO_OF_BOARD_REGS, &value),
                     PBSTATE_CORE_ERR_PARAM);
    assert_int_equal(value, 0x55);
    assert_int_equal(pbstate_core_write_board_reg(&s, PB_STATE_NO_OF_BOARD_REGS, 1),
                     PBSTATE_CORE_ERR_PARAM);
    assert_int_equal(pbstate_core_write_board_reg(&s, 0xffffffff, 1), PBSTATE_CORE_ERR_PARAM);

    /* Nothing of the policy's area or the reserve was touched */
    assert_int_equal(s.enable, PB_STATE_A_ENABLED);
    assert_int_equal(s.policy, PB_STATE_POLICY_AB);
}

/* Whose the area is: the id's. Every state without an id is A/B's */
static void test_policy_area(void **state)
{
    struct pb_boot_state s;
    uint8_t *bytes = (uint8_t *)&s;

    (void)state;

    make_state(&s, 0);

    assert_ptr_equal(pbstate_core_policy_area(&s, PB_STATE_POLICY_AB), bytes + 4);
    assert_null(pbstate_core_policy_area(&s, POLICY_X));

    /* A/B's data is in it: another policy doesn't get it */
    assert_null(pbstate_core_policy_claim(&s, POLICY_X));
    assert_int_equal(s.policy, PB_STATE_POLICY_AB);
    assert_int_equal(s.enable, PB_STATE_A_ENABLED);
    assert_ptr_equal(pbstate_core_policy_claim(&s, PB_STATE_POLICY_AB), bytes + 4);

    /* An area of zeros is nobody's: the one that asks gets it, and its id */
    pbstate_core_defaults(&s);
    assert_null(pbstate_core_policy_area(&s, POLICY_X));
    assert_ptr_equal(pbstate_core_policy_claim(&s, POLICY_X), bytes + 4);
    assert_int_equal(s.policy, POLICY_X);
    assert_int_equal(bytes[260], POLICY_X);
    assert_ptr_equal(pbstate_core_policy_area(&s, POLICY_X), bytes + 4);
    assert_null(pbstate_core_policy_area(&s, PB_STATE_POLICY_AB));

    /* And back, while it is still zeros */
    assert_ptr_equal(pbstate_core_policy_claim(&s, PB_STATE_POLICY_AB), bytes + 4);
    assert_int_equal(s.policy, PB_STATE_POLICY_AB);

    /* The last byte of the area counts, the id's own bytes don't */
    assert_ptr_equal(pbstate_core_policy_claim(&s, POLICY_X), bytes + 4);
    bytes[4 + PB_STATE_POLICY_AREA_SIZE - 1] = 1;
    assert_null(pbstate_core_policy_claim(&s, PB_STATE_POLICY_AB));
    assert_int_equal(s.policy, POLICY_X);

    /* The host's repair replaces what is there, and nothing else */
    s.board_regs[0] = 0x1234;
    s.rz[0] = 0x77;
    assert_ptr_equal(pbstate_core_policy_reset(&s, PB_STATE_POLICY_AB), bytes + 4);
    assert_int_equal(s.policy, PB_STATE_POLICY_AB);

    for (size_t i = 0; i < PB_STATE_POLICY_AREA_SIZE; i++)
        assert_int_equal(bytes[4 + i], 0);

    assert_int_equal(s.magic, PB_STATE_MAGIC);
    assert_int_equal(s.board_regs[0], 0x1234);
    assert_int_equal(s.rz[0], 0x77);
}

/* A state of 2.7.1 through a load, a change by A/B and a commit: the bytes
 * that weren't changed are the ones that were read, the reserve included */
static void test_unknown_bytes_survive(void **state)
{
    struct pb_boot_state s, scratch, before;
    struct pbstate_report report;
    struct pb_ab_state *ab;

    (void)state;

    make_state(&before, 0);
    before.policy_rz[17] = 0x11; /* What a later release may keep there */
    before.rz[100] = 0x22;
    before.board_regs[2] = 0x33;
    before.crc = crc_2_7_1(&before);
    copies.copy[PBSTATE_COPY_PRIMARY] = before;
    copies.copy[PBSTATE_COPY_BACKUP] = before;

    assert_int_equal(pbstate_core_load_repair(&io, &s, &scratch, &report), 0);
    assert_int_equal(report.repair, PBSTATE_REPAIR_NONE);

    ab = pbstate_core_policy_claim(&s, PB_STATE_POLICY_AB);
    assert_non_null(ab);
    ab->remaining_boot_attempts = 3;
    assert_int_equal(pbstate_core_commit(&io, &s), 0);

    before.remaining_boot_attempts = 3;
    before.crc = crc_2_7_1(&before);
    assert_memory_equal(&copies.copy[PBSTATE_COPY_PRIMARY], &before, sizeof(before));
    assert_memory_equal(&copies.copy[PBSTATE_COPY_BACKUP], &before, sizeof(before));
}

#define CORE_TEST(f) cmocka_unit_test_setup(f, setup)

int main(void)
{
    const struct CMUnitTest tests[] = {
        CORE_TEST(test_layout),
        CORE_TEST(test_check),
        CORE_TEST(test_defaults),
        CORE_TEST(test_load),
        CORE_TEST(test_load_repair_good),
        CORE_TEST(test_load_repair_defaults),
        CORE_TEST(test_load_repair_backup),
        CORE_TEST(test_load_repair_primary),
        CORE_TEST(test_load_repair_backup_behind),
        CORE_TEST(test_load_repair_unknown),
        CORE_TEST(test_commit),
        CORE_TEST(test_board_regs),
        CORE_TEST(test_policy_area),
        CORE_TEST(test_unknown_bytes_survive),
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
