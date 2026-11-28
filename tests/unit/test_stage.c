/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The trial update's record (src/lib/stage.c, boot.md 2.2): the record's and
 * the slots' bytes, which are fixed once released (boot.md 7), the record
 * area's place in its partition, each slot written once into erased flash,
 * and the image hashed in pb's other copy.
 */

#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include <cmocka.h>

#include <pb/crc.h>
#include <pb/stage.h>
#include <string.h>

#define RECORD_SIZE (4 * 1024) /* The record partition: larger than its area */
#define BLOCK       512
#define UNIT        512
#define ROOM        (32 * 1024)
#define AREA        (RECORD_SIZE - 4 * 512)

static uint8_t flash[RECORD_SIZE]; /* The record partition */
static uint8_t copy[ROOM]; /* pb's other copy */
static uint8_t scratch[4096];
static uint8_t hash_state[32];
static size_t hash_pos;
static unsigned int erases; /* Counted, to tell the order of a begin's */
static unsigned int record_erased_at;
static unsigned int copy_erased_at;

static int f_read(void *ctx, size_t offset, void *buf, size_t length)
{
    (void)ctx;
    if (offset + length > sizeof(flash) || (offset % BLOCK) || (length % BLOCK))
        return -1;
    memcpy(buf, &flash[offset], length);
    return 0;
}

static int c_read(void *ctx, size_t offset, void *buf, size_t length)
{
    (void)ctx;
    if (offset + length > sizeof(copy) || (offset % BLOCK) || (length % BLOCK))
        return -1;
    memcpy(buf, &copy[offset], length);
    return 0;
}

static int c_erase(void *ctx, size_t offset, size_t length)
{
    (void)ctx;
    if (offset + length > sizeof(copy) || (offset % UNIT) || (length % UNIT))
        return -1;
    if (offset == 0)
        copy_erased_at = ++erases;
    memset(&copy[offset], 0xff, length);
    return 0;
}

/* As a flash with ECC: a block is written once, into erased bytes */
static int f_write(void *ctx, size_t offset, const void *buf, size_t length)
{
    (void)ctx;
    if (offset + length > sizeof(flash) || (offset % BLOCK) || (length % BLOCK))
        return -1;
    for (size_t i = 0; i < length; i++) {
        if (flash[offset + i] != 0xff)
            return -1;
    }
    memcpy(&flash[offset], buf, length);
    return 0;
}

static int f_erase(void *ctx, size_t offset, size_t length)
{
    (void)ctx;
    if (offset + length > sizeof(flash) || (offset % UNIT) || (length % UNIT))
        return -1;
    if (offset == 0)
        record_erased_at = ++erases;
    memset(&flash[offset], 0xff, length);
    return 0;
}

/* Not SHA-256: the library only compares what the caller's hash gives */
static int h_init(void *ctx)
{
    (void)ctx;
    memset(hash_state, 0, sizeof(hash_state));
    hash_pos = 0;
    return 0;
}

static int h_update(void *ctx, const void *buf, size_t length)
{
    const uint8_t *p = buf;
    (void)ctx;
    for (size_t i = 0; i < length; i++, hash_pos++)
        hash_state[hash_pos % 32] = (uint8_t)(hash_state[hash_pos % 32] * 31 + p[i] + 1);
    return 0;
}

static int h_final(void *ctx, uint8_t digest[32])
{
    (void)ctx;
    memcpy(digest, hash_state, 32);
    return 0;
}

static struct pb_stage_io io = {
    .size = RECORD_SIZE,
    .block_size = BLOCK,
    .erase_size = UNIT,
    .read = f_read,
    .write = f_write,
    .erase = f_erase,
    .copy_size = ROOM,
    .copy_block_size = BLOCK,
    .copy_erase_size = UNIT,
    .copy_read = c_read,
    .copy_erase = c_erase,
    .sha256_init = h_init,
    .sha256_update = h_update,
    .sha256_final = h_final,
    .buf = scratch,
    .buf_size = sizeof(scratch),
};

#define LENGTH 5000u

static void digest_of_image(uint8_t digest[32])
{
    h_init(NULL);
    h_update(NULL, copy, LENGTH);
    h_final(NULL, digest);
}

static int setup(void **state)
{
    (void)state;
    memset(flash, 0x00, sizeof(flash));
    memset(copy, 0x00, sizeof(copy));
    erases = 0;
    assert_int_equal(pb_stage_begin(&io), PB_STAGE_OK);
    for (size_t i = 0; i < LENGTH; i++)
        copy[i] = (uint8_t)(i * 7);
    return 0;
}

static void commit(void)
{
    uint8_t digest[32];

    digest_of_image(digest);
    assert_int_equal(pb_stage_commit(&io, LENGTH, digest), PB_STAGE_OK);
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void test_the_record_area_is_the_last_units(void **state)
{
    struct pb_stage_io big = io;

    (void)state;
    assert_true(pb_stage_geometry_ok(&io));
    assert_int_equal(pb_stage_slot_size(&io), 512);
    assert_int_equal(pb_stage_area_offset(&io), AREA);

    /* Slots of at least 256 bytes: four of a 128-byte block in two 512 */
    big.block_size = 128;
    assert_true(pb_stage_geometry_ok(&big));
    assert_int_equal(pb_stage_slot_size(&big), 256);
    assert_int_equal(pb_stage_area_offset(&big), RECORD_SIZE - 1024);

    /* 4 KiB blocks in 8 KiB units: four slots, two units, and a partition
     * that is its record area alone */
    big.block_size = 4096;
    big.erase_size = 8192;
    big.size = 16 * 1024;
    big.copy_block_size = 4096;
    big.copy_size = 160 * 1024;
    assert_true(pb_stage_geometry_ok(&big));
    assert_int_equal(pb_stage_slot_size(&big), 4096);
    assert_int_equal(pb_stage_area_offset(&big), 0);

    /* One unit short of its record area */
    big.size = 8 * 1024;
    assert_false(pb_stage_geometry_ok(&big));

    /* A room that isn't whole blocks */
    big.size = 16 * 1024;
    big.copy_size = 160 * 1024 + 512;
    assert_false(pb_stage_geometry_ok(&big));
}

static void test_begin_erases_the_record_before_the_copy(void **state)
{
    (void)state;

    /* setup() began: the record partition's first unit, then the copy's */
    assert_int_equal(record_erased_at, 1);
    assert_int_equal(copy_erased_at, 2);
    for (size_t i = 0; i < sizeof(flash); i++)
        assert_int_equal(flash[i], 0xff);
    for (size_t i = LENGTH; i < sizeof(copy); i++)
        assert_int_equal(copy[i], 0xff);
}

static void test_the_records_bytes(void **state)
{
    const uint8_t *r = &flash[AREA];
    uint8_t digest[32];

    (void)state;
    commit();
    digest_of_image(digest);

    assert_memory_equal(r, "PBSR", 4);
    assert_int_equal(r[4] | (r[5] << 8), 1); /* The record's version */
    assert_int_equal(r[6] | (r[7] << 8), 0); /* One image, as the ROM boots it */
    assert_int_equal(le32(&r[8]), 0); /* Its offset */
    assert_int_equal(le32(&r[12]), LENGTH);
    assert_memory_equal(&r[16], digest, 32);
    for (size_t i = 48; i < 252; i++)
        assert_int_equal(r[i], 0);
    assert_int_equal(le32(&r[252]), crc32(0, r, 252));
    /* The rest of the slot zero, the progress slots erased */
    for (size_t i = 256; i < 512; i++)
        assert_int_equal(r[i], 0);
    for (size_t i = 512; i < 4 * 512; i++)
        assert_int_equal(r[i], 0xff);
}

static void test_the_progress_slots_bytes(void **state)
{
    const uint8_t *a = &flash[AREA];
    struct pb_stage_failure f = {
        .cause = 3, .reason_kind = 2, .reason_raw = 0x2010, .rom_word = 7
    };

    (void)state;
    commit();
    assert_int_equal(pb_stage_mark_started(&io, 0x12345678), PB_STAGE_OK);
    assert_int_equal(pb_stage_mark_kept(&io), PB_STAGE_OK);
    assert_int_equal(pb_stage_mark_failed(&io, &f), PB_STAGE_OK);

    assert_memory_equal(&a[512], "PBTS", 4);
    assert_int_equal(le32(&a[516]), 0x12345678);
    assert_int_equal(le32(&a[520]), crc32(0, &a[512], 8));
    assert_memory_equal(&a[1024], "PBTK", 4);
    assert_int_equal(le32(&a[1028]), crc32(0, &a[1024], 4));
    assert_memory_equal(&a[1536], "PBTF", 4);
    assert_int_equal(le32(&a[1540]), 3);
    assert_int_equal(le32(&a[1544]), 2);
    assert_int_equal(le32(&a[1548]), 0x2010);
    assert_int_equal(le32(&a[1552]), 7);
    assert_int_equal(le32(&a[1556]), crc32(0, &a[1536], 20));
}

static void test_the_states(void **state)
{
    enum pb_stage_state st;
    struct pb_stage_failure f = { .cause = 1 };
    struct pb_stage_failure out;

    (void)state;
    assert_int_equal(pb_stage_status(&io, &st, NULL), PB_STAGE_OK);
    assert_int_equal(st, PB_STAGE_NONE);

    commit();
    assert_int_equal(pb_stage_status(&io, &st, NULL), PB_STAGE_OK);
    assert_int_equal(st, PB_STAGE_REQUEST);

    assert_int_equal(pb_stage_mark_started(&io, 1), PB_STAGE_OK);
    assert_int_equal(pb_stage_status(&io, &st, NULL), PB_STAGE_OK);
    assert_int_equal(st, PB_STAGE_STARTED);

    /* Each slot once */
    assert_int_equal(pb_stage_mark_started(&io, 1), -PB_STAGE_ERR_STATE);

    assert_int_equal(pb_stage_mark_failed(&io, &f), PB_STAGE_OK);
    assert_int_equal(pb_stage_status(&io, &st, &out), PB_STAGE_OK);
    assert_int_equal(st, PB_STAGE_FAILED);
    assert_int_equal(out.cause, 1);
}

static void test_a_torn_slot_is_written(void **state)
{
    struct pb_stage_info info;
    uint8_t *started = &flash[AREA + 512];

    (void)state;
    commit();
    started[100] = 0x00;

    assert_int_equal(pb_stage_read(&io, &info), PB_STAGE_OK);
    assert_true(info.started);
    assert_false(info.started_valid);
    assert_int_equal(pb_stage_state_of(&info), PB_STAGE_STARTED);
}

static void test_a_record_that_fails_its_crc_is_none(void **state)
{
    enum pb_stage_state st;

    (void)state;
    commit();
    flash[AREA + 20] ^= 1;

    assert_int_equal(pb_stage_status(&io, &st, NULL), PB_STAGE_OK);
    assert_int_equal(st, PB_STAGE_NONE);
}

static void test_commit_refuses(void **state)
{
    uint8_t digest[32];

    (void)state;
    digest_of_image(digest);
    /* A length that is none, or over a copy's room */
    assert_int_equal(pb_stage_commit(&io, 0, digest), -PB_STAGE_ERR_PARAM);
    assert_int_equal(pb_stage_commit(&io, ROOM + 1, digest), -PB_STAGE_ERR_PARAM);
    digest[0] ^= 1;
    assert_int_equal(pb_stage_commit(&io, LENGTH, digest), -PB_STAGE_ERR_VERIFY);

    /* Without a begin: the record area isn't erased */
    commit();
    digest[0] ^= 1;
    assert_int_equal(pb_stage_commit(&io, LENGTH, digest), -PB_STAGE_ERR_STATE);
}

static void test_a_record_over_the_room_is_none(void **state)
{
    struct pb_stage_io small = io;
    enum pb_stage_state st;

    (void)state;
    commit();

    /* The same record read with a room its image doesn't fit */
    small.copy_size = 4096;
    assert_int_equal(pb_stage_status(&small, &st, NULL), PB_STAGE_OK);
    assert_int_equal(st, PB_STAGE_NONE);
}

static void test_verify(void **state)
{
    struct pb_stage_info info;

    (void)state;
    commit();
    assert_int_equal(pb_stage_read(&io, &info), PB_STAGE_OK);
    assert_int_equal(pb_stage_verify(&io, &info.record), PB_STAGE_OK);
    copy[4000] ^= 1;
    assert_int_equal(pb_stage_verify(&io, &info.record), -PB_STAGE_ERR_VERIFY);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test_setup(test_the_record_area_is_the_last_units, setup),
        cmocka_unit_test_setup(test_begin_erases_the_record_before_the_copy, setup),
        cmocka_unit_test_setup(test_the_records_bytes, setup),
        cmocka_unit_test_setup(test_the_progress_slots_bytes, setup),
        cmocka_unit_test_setup(test_the_states, setup),
        cmocka_unit_test_setup(test_a_torn_slot_is_written, setup),
        cmocka_unit_test_setup(test_a_record_that_fails_its_crc_is_none, setup),
        cmocka_unit_test_setup(test_commit_refuses, setup),
        cmocka_unit_test_setup(test_a_record_over_the_room_is_none, setup),
        cmocka_unit_test_setup(test_verify, setup),
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
