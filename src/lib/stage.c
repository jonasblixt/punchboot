/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The trial update's record (boot.md 2.2, pb/stage.h): the record and the
 * progress slots, shared by pb, libpbstate and the next stage's update.
 * Freestanding: it reaches the record partition, pb's other copy and
 * SHA-256 only through the caller's struct pb_stage_io.
 */

#include <pb/crc.h>
#include <pb/stage.h>
#include <string.h>

#define MAGIC_RECORD  "PBSR"
#define MAGIC_STARTED "PBTS"
#define MAGIC_KEPT    "PBTK"
#define MAGIC_FAILED  "PBTF"

enum slot {
    SLOT_RECORD = 0,
    SLOT_STARTED = 1,
    SLOT_KEPT = 2,
    SLOT_FAILED = 3,
};

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

size_t pb_stage_slot_size(const struct pb_stage_io *io)
{
    size_t bs = io->block_size;

    if (bs == 0)
        return 0;

    /* Whole blocks, at least PB_STAGE_SLOT_MIN */
    return ((PB_STAGE_SLOT_MIN + bs - 1) / bs) * bs;
}

/* The record area's bytes: the four slots, in whole erase units */
static size_t area_size(const struct pb_stage_io *io)
{
    size_t area = PB_STAGE_SLOTS * pb_stage_slot_size(io);

    return ((area + io->erase_size - 1) / io->erase_size) * io->erase_size;
}

bool pb_stage_geometry_ok(const struct pb_stage_io *io)
{
    size_t slot = pb_stage_slot_size(io);

    if (io->read == NULL || io->buf == NULL || slot == 0 || io->buf_size < slot)
        return false;

    if (io->erase_size == 0 || (io->erase_size % io->block_size) != 0)
        return false;

    /* The record partition: whole erase units, the record area in it */
    if (io->size == 0 || (io->size % io->erase_size) != 0 || area_size(io) > io->size)
        return false;

    /* The copy's room: whole blocks, one of which fits the scratch room */
    if (io->copy_block_size == 0 || io->buf_size < io->copy_block_size)
        return false;

    return io->copy_size != 0 && (io->copy_size % io->copy_block_size) == 0;
}

size_t pb_stage_area_offset(const struct pb_stage_io *io)
{
    return io->size - area_size(io);
}

static size_t slot_offset(const struct pb_stage_io *io, enum slot slot)
{
    return pb_stage_area_offset(io) + (size_t)slot * pb_stage_slot_size(io);
}

/* The slot's bytes into io->buf */
static int read_slot(const struct pb_stage_io *io, enum slot slot)
{
    if (io->read(io->ctx, slot_offset(io, slot), io->buf, pb_stage_slot_size(io)) != 0)
        return -PB_STAGE_ERR_IO;

    return PB_STAGE_OK;
}

/* A slot is written when its first PB_STAGE_SLOT_MIN bytes aren't all
 * erased, a torn one too (boot.md 2.2) */
static bool slot_written(const uint8_t *p)
{
    for (size_t i = 0; i < PB_STAGE_SLOT_MIN; i++) {
        if (p[i] != 0xff)
            return true;
    }

    return false;
}

static bool crc_holds(const uint8_t *p, size_t n)
{
    return crc32(0, p, (uint32_t)n) == get32(&p[n]);
}

/* Write io->buf, which the caller filled from its start, into an erased
 * slot: the rest of the slot zero, the CRC at 'n' */
static int write_slot(const struct pb_stage_io *io, enum slot slot, size_t n)
{
    uint8_t *p = io->buf;
    size_t size = pb_stage_slot_size(io);

    if (io->write == NULL)
        return -PB_STAGE_ERR_PARAM;

    put32(&p[n], crc32(0, p, (uint32_t)n));
    memset(&p[n + 4], 0, size - n - 4);

    if (io->write(io->ctx, slot_offset(io, slot), p, size) != 0)
        return -PB_STAGE_ERR_IO;

    return PB_STAGE_OK;
}

/* That the slot is still erased, read now: a slot is written only once */
static int slot_erased(const struct pb_stage_io *io, enum slot slot)
{
    int rc = read_slot(io, slot);

    if (rc != PB_STAGE_OK)
        return rc;

    return slot_written(io->buf) ? -PB_STAGE_ERR_STATE : PB_STAGE_OK;
}

int pb_stage_begin(const struct pb_stage_io *io)
{
    if (!pb_stage_geometry_ok(io) || io->erase == NULL || io->copy_erase == NULL)
        return -PB_STAGE_ERR_PARAM;

    if (io->copy_erase_size == 0 || (io->copy_size % io->copy_erase_size) != 0)
        return -PB_STAGE_ERR_PARAM;

    /* The record first: no record then describes a copy written after it */
    for (size_t offset = 0; offset < io->size; offset += io->erase_size) {
        if (io->erase(io->ctx, offset, io->erase_size) != 0)
            return -PB_STAGE_ERR_IO;
    }

    /* From the copy's start: the unit with the ROM's header goes first */
    for (size_t offset = 0; offset < io->copy_size; offset += io->copy_erase_size) {
        if (io->copy_erase(io->ctx, offset, io->copy_erase_size) != 0)
            return -PB_STAGE_ERR_IO;
    }

    return PB_STAGE_OK;
}

/* Hash 'length' bytes of the other copy from 'offset', a chunk of whole
 * blocks at a time */
static int hash_image(const struct pb_stage_io *io, size_t offset, size_t length, uint8_t digest[32])
{
    size_t chunk = (io->buf_size / io->copy_block_size) * io->copy_block_size;

    if (io->copy_read == NULL || io->sha256_init == NULL || io->sha256_update == NULL ||
        io->sha256_final == NULL)
        return -PB_STAGE_ERR_PARAM;

    if (io->sha256_init(io->ctx) != 0)
        return -PB_STAGE_ERR_IO;

    for (size_t done = 0; done < length;) {
        size_t n = length - done;
        size_t read;

        if (n > chunk)
            n = chunk;

        /* The last chunk is read in whole blocks and hashed to its end */
        read = ((n + io->copy_block_size - 1) / io->copy_block_size) * io->copy_block_size;

        if (io->copy_read(io->ctx, offset + done, io->buf, read) != 0)
            return -PB_STAGE_ERR_IO;

        if (io->sha256_update(io->ctx, io->buf, n) != 0)
            return -PB_STAGE_ERR_IO;

        done += n;
    }

    if (io->sha256_final(io->ctx, digest) != 0)
        return -PB_STAGE_ERR_IO;

    return PB_STAGE_OK;
}

/* Constant time isn't needed: the hash is no secret */
static bool digest_equal(const uint8_t *a, const uint8_t *b)
{
    return memcmp(a, b, 32) == 0;
}

int pb_stage_commit(const struct pb_stage_io *io, uint32_t length, const uint8_t sha256[32])
{
    uint8_t digest[32];
    uint8_t *p;
    int rc;

    if (!pb_stage_geometry_ok(io) || sha256 == NULL || length == 0 || length > io->copy_size)
        return -PB_STAGE_ERR_PARAM;

    rc = hash_image(io, 0, length, digest);

    if (rc != PB_STAGE_OK)
        return rc;

    if (!digest_equal(digest, sha256))
        return -PB_STAGE_ERR_VERIFY;

    /* Every slot erased: a begin that was done, and no record of before */
    for (enum slot s = SLOT_RECORD; s <= SLOT_FAILED; s++) {
        rc = slot_erased(io, s);

        if (rc != PB_STAGE_OK)
            return rc;
    }

    p = io->buf;
    memset(p, 0, PB_STAGE_SLOT_MIN);
    memcpy(&p[0], MAGIC_RECORD, 4);
    put16(&p[4], PB_STAGE_RECORD_VER);
    put16(&p[6], PB_STAGE_FORMAT_ROM);
    put32(&p[8], 0);
    put32(&p[12], length);
    memcpy(&p[16], sha256, 32);
    return write_slot(io, SLOT_RECORD, 252);
}

static bool record_parse(const struct pb_stage_io *io, const uint8_t *p, struct pb_stage_record *r)
{
    if (memcmp(p, MAGIC_RECORD, 4) != 0 || !crc_holds(p, 252))
        return false;

    r->version = get16(&p[4]);
    r->format = get16(&p[6]);
    r->offset = get32(&p[8]);
    r->length = get32(&p[12]);
    memcpy(r->sha256, &p[16], 32);

    if (r->version != PB_STAGE_RECORD_VER || r->format != PB_STAGE_FORMAT_ROM)
        return false;

    /* The image inside a copy's room */
    if (r->length == 0 || r->offset > io->copy_size || r->length > io->copy_size - r->offset)
        return false;

    /* At a block: it is read in whole blocks */
    return (r->offset % io->copy_block_size) == 0;
}

int pb_stage_read(const struct pb_stage_io *io, struct pb_stage_info *info)
{
    const uint8_t *p = io->buf;
    int rc;

    memset(info, 0, sizeof(*info));

    if (!pb_stage_geometry_ok(io))
        return -PB_STAGE_ERR_PARAM;

    rc = read_slot(io, SLOT_RECORD);

    if (rc != PB_STAGE_OK)
        return rc;

    info->record_valid = record_parse(io, p, &info->record);

    /* Without a record there is no trial, and no progress to read */
    if (!info->record_valid)
        return PB_STAGE_OK;

    rc = read_slot(io, SLOT_STARTED);

    if (rc != PB_STAGE_OK)
        return rc;

    info->started = slot_written(p);
    info->started_valid = info->started && memcmp(p, MAGIC_STARTED, 4) == 0 && crc_holds(p, 8);

    if (info->started_valid)
        info->started_word = get32(&p[4]);

    rc = read_slot(io, SLOT_KEPT);

    if (rc != PB_STAGE_OK)
        return rc;

    info->kept = slot_written(p);

    rc = read_slot(io, SLOT_FAILED);

    if (rc != PB_STAGE_OK)
        return rc;

    info->failed = slot_written(p);
    info->failed_valid = info->failed && memcmp(p, MAGIC_FAILED, 4) == 0 && crc_holds(p, 20);

    if (info->failed_valid) {
        info->failure.cause = get32(&p[4]);
        info->failure.reason_kind = get32(&p[8]);
        info->failure.reason_raw = get32(&p[12]);
        info->failure.rom_word = get32(&p[16]);
    }

    return PB_STAGE_OK;
}

enum pb_stage_state pb_stage_state_of(const struct pb_stage_info *info)
{
    if (!info->record_valid)
        return PB_STAGE_NONE;

    /* An outcome is final: failed before the start has no "started" */
    if (info->failed)
        return PB_STAGE_FAILED;

    if (info->kept)
        return PB_STAGE_KEPT;

    if (info->started)
        return PB_STAGE_STARTED;

    return PB_STAGE_REQUEST;
}

int pb_stage_status(const struct pb_stage_io *io,
                    enum pb_stage_state *state,
                    struct pb_stage_failure *failure)
{
    struct pb_stage_info info;
    int rc = pb_stage_read(io, &info);

    if (rc != PB_STAGE_OK)
        return rc;

    *state = pb_stage_state_of(&info);

    if (failure != NULL)
        *failure = info.failure;

    return PB_STAGE_OK;
}

int pb_stage_verify(const struct pb_stage_io *io, const struct pb_stage_record *record)
{
    uint8_t digest[32];
    int rc;

    if (!pb_stage_geometry_ok(io))
        return -PB_STAGE_ERR_PARAM;

    rc = hash_image(io, record->offset, record->length, digest);

    if (rc != PB_STAGE_OK)
        return rc;

    return digest_equal(digest, record->sha256) ? PB_STAGE_OK : -PB_STAGE_ERR_VERIFY;
}

int pb_stage_mark_started(const struct pb_stage_io *io, uint32_t rom_word)
{
    uint8_t *p = io->buf;
    int rc;

    if (!pb_stage_geometry_ok(io))
        return -PB_STAGE_ERR_PARAM;

    rc = slot_erased(io, SLOT_STARTED);

    if (rc != PB_STAGE_OK)
        return rc;

    memcpy(&p[0], MAGIC_STARTED, 4);
    put32(&p[4], rom_word);
    return write_slot(io, SLOT_STARTED, 8);
}

int pb_stage_mark_kept(const struct pb_stage_io *io)
{
    uint8_t *p = io->buf;
    int rc;

    if (!pb_stage_geometry_ok(io))
        return -PB_STAGE_ERR_PARAM;

    rc = slot_erased(io, SLOT_KEPT);

    if (rc != PB_STAGE_OK)
        return rc;

    memcpy(&p[0], MAGIC_KEPT, 4);
    return write_slot(io, SLOT_KEPT, 4);
}

int pb_stage_mark_failed(const struct pb_stage_io *io, const struct pb_stage_failure *failure)
{
    uint8_t *p = io->buf;
    int rc;

    if (!pb_stage_geometry_ok(io))
        return -PB_STAGE_ERR_PARAM;

    rc = slot_erased(io, SLOT_FAILED);

    if (rc != PB_STAGE_OK)
        return rc;

    memcpy(&p[0], MAGIC_FAILED, 4);
    put32(&p[4], failure->cause);
    put32(&p[8], failure->reason_kind);
    put32(&p[12], failure->reason_raw);
    put32(&p[16], failure->rom_word);
    return write_slot(io, SLOT_FAILED, 20);
}
