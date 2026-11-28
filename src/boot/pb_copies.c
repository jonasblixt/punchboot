/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * pb's two copies and its trial update (boot.md 2.1, 2.2, boot/pb_copies.h):
 * the board's data, the step, the request, and command mode's pb-stage and
 * pb-stage-status. The trial update's record is the shared core's
 * (pb/stage.h).
 */

#include <boot/pb_copies.h>
#include <inttypes.h>
#include <pb/bio.h>
#include <pb/command.h>
#include <pb/crypto.h>
#include <pb/dma.h>
#include <pb/pb.h>
#include <pb/plat.h>
#include <pb/stage.h>
#include <string.h>

#ifdef CONFIG_PB_COPIES

#define CHUNK ((size_t)CONFIG_PB_COPIES_CHUNK_kB * 1024)

/* Two halves: the compare reads one copy into each, a write uses the first.
 * In pb's buffers, as the install's */
PB_DMA_ARRAY(uint8_t, copies_buf, 2 * CHUNK);

/* The board's data once it passed its check, or NULL: no copies */
static const struct boot_pb_copies *cfg;
static bio_dev_t running_dev;
static bio_dev_t other_dev;
static size_t block_size;
static size_t room;

/* Reads 'length' bytes from 'offset' of a partition: whole blocks, the last
 * one read whole. 'offset' is on a block */
static int read_part(bio_dev_t dev, size_t offset, void *buf, size_t length)
{
    size_t whole = ((length + block_size - 1) / block_size) * block_size;

    return bio_read(dev, (lba_t)(offset / block_size), whole, buf);
}

/*
 * Whether 'a' from 'a_off' and 'b' from 'b_off' hold the same 'length'
 * bytes. 1 equal, 0 not, or a read's error.
 */
static int compare(bio_dev_t a, size_t a_off, bio_dev_t b, size_t b_off, size_t length)
{
    uint8_t *x = &copies_buf[0];
    uint8_t *y = &copies_buf[CHUNK];
    int rc;

    for (size_t done = 0; done < length;) {
        size_t n = MIN(CHUNK, length - done);

        rc = read_part(a, a_off + done, x, n);

        if (rc != PB_OK)
            return rc;

        rc = read_part(b, b_off + done, y, n);

        if (rc != PB_OK)
            return rc;

        plat_wdog_kick();

        if (memcmp(x, y, n) != 0)
            return 0;

        done += n;
    }

    return 1;
}

/* Bytes [from, to) of the source into the other copy, a chunk at a time.
 * 'from' is on a block; the last block is padded with erased bytes */
static int write_range(bio_dev_t src, size_t src_off, size_t from, size_t to)
{
    int rc;

    for (size_t offset = from; offset < to;) {
        size_t n = MIN(CHUNK, to - offset);
        size_t padded = ((n + block_size - 1) / block_size) * block_size;

        rc = read_part(src, src_off + offset, copies_buf, n);

        if (rc != PB_OK)
            return rc;

        memset(&copies_buf[n], 0xff, padded - n);
        rc = bio_write(other_dev, (lba_t)(offset / block_size), padded, copies_buf);

        if (rc != PB_OK) {
            LOG_ERR("Could not write pb's other copy at %zu (%i)", offset, rc);
            return rc;
        }

        plat_wdog_kick();
        offset += n;
    }

    return PB_OK;
}

/*
 * The other copy from 'length' bytes of the source (boot.md 2.1, step 2):
 * its first erase unit, with the ROM's header, erased first and on its own,
 * then the rest of the room; the bytes from the second unit on written
 * first, then the first unit, its first block last. Then compared.
 */
static int write_copy(bio_dev_t src, size_t src_off, size_t length)
{
    size_t unit = cfg->erase_size;
    size_t first_end = MIN(unit, length);
    uint32_t start = plat_get_us_tick();
    int rc;

    rc = bio_erase(other_dev, 0, unit / block_size);

    if (rc != PB_OK) {
        LOG_ERR("Could not erase the other copy's header (%i)", rc);
        return rc;
    }

    plat_wdog_kick();

    for (size_t offset = unit; offset < room; offset += unit) {
        rc = bio_erase(other_dev, (lba_t)(offset / block_size), unit / block_size);

        if (rc != PB_OK) {
            LOG_ERR("Could not erase the other copy at %zu (%i)", offset, rc);
            return rc;
        }

        plat_wdog_kick();
    }

    if (length > unit) {
        rc = write_range(src, src_off, unit, length);

        if (rc != PB_OK)
            return rc;
    }

    if (first_end > block_size) {
        rc = write_range(src, src_off, block_size, first_end);

        if (rc != PB_OK)
            return rc;
    }

    /* Last: the block with the ROM's header */
    rc = write_range(src, src_off, 0, MIN(block_size, length));

    if (rc != PB_OK)
        return rc;

    rc = compare(src, src_off, other_dev, 0, length);

    if (rc != 1) {
        LOG_ERR("pb's other copy differs after its write (%i)", rc);
        return (rc < 0) ? rc : -PB_ERR_IO;
    }

    LOG_INFO("pb's other copy written, %zu bytes, %" PRIu32 " ms",
             length,
             (plat_get_us_tick() - start) / 1000);
    return PB_OK;
}

/* The platform's facts, checked against the board's room */
static int copies_facts(struct plat_pb_copies *f)
{
    int rc = plat_pb_copies(f);

    if (rc != PB_OK) {
        LOG_ERR("pb's copies: the platform can't tell (%i)", rc);
        return rc;
    }

    if (f->length == 0 || f->length > room) {
        LOG_ERR("pb's copies: the running copy's length %zu doesn't fit the room", f->length);
        return -PB_ERR_PARAM;
    }

    return PB_OK;
}

#ifdef CONFIG_PB_TRIAL_UPDATE
/* The record partition (boot.md 2.2), or -1: no trial update */
static bio_dev_t record_dev = -1;
static size_t record_block_size;

static int record_read(void *ctx, size_t offset, void *buf, size_t length)
{
    (void)ctx;
    plat_wdog_kick();
    return bio_read(record_dev, (lba_t)(offset / record_block_size), length, buf);
}

static int record_write(void *ctx, size_t offset, const void *buf, size_t length)
{
    (void)ctx;
    return bio_write(record_dev, (lba_t)(offset / record_block_size), length, buf);
}

static int record_erase(void *ctx, size_t offset, size_t length)
{
    (void)ctx;
    plat_wdog_kick();
    return bio_erase(record_dev, (lba_t)(offset / record_block_size), length / record_block_size);
}

/* The other copy, where a new pb's image is: read for its hash */
static int other_read(void *ctx, size_t offset, void *buf, size_t length)
{
    (void)ctx;
    plat_wdog_kick();
    return bio_read(other_dev, (lba_t)(offset / block_size), length, buf);
}

static int stage_sha256_init(void *ctx)
{
    (void)ctx;
    return hash_init(HASH_SHA256);
}

static int stage_sha256_update(void *ctx, const void *buf, size_t length)
{
    (void)ctx;
    return hash_update(buf, length);
}

static int stage_sha256_final(void *ctx, uint8_t digest[32])
{
    (void)ctx;
    return hash_final(digest, 32);
}

/* No copy_erase: pb begins nothing. A host erases the record partition and
 * the other copy with its own commands (command-mode.md 5.6) */
static struct pb_stage_io stage_io = {
    .read = record_read,
    .write = record_write,
    .erase = record_erase,
    .copy_read = other_read,
    .sha256_init = stage_sha256_init,
    .sha256_update = stage_sha256_update,
    .sha256_final = stage_sha256_final,
    .buf = copies_buf,
    .buf_size = sizeof(copies_buf),
};

static int stage_err(int rc)
{
    switch (rc) {
    case PB_STAGE_OK:
        return PB_OK;
    case -PB_STAGE_ERR_PARAM:
        return -PB_ERR_PARAM;
    case -PB_STAGE_ERR_VERIFY:
        return -PB_ERR_BAD_PAYLOAD;
    case -PB_STAGE_ERR_STATE:
        return -PB_ERR_STATE;
    case -PB_STAGE_ERR_NOT_FOUND:
        return -PB_ERR_NOT_FOUND;
    default:
        return -PB_ERR_IO;
    }
}

static int record_init(void)
{
    ssize_t bs;
    int64_t blocks;

    record_dev = -1;

    if (cfg->record == NULL)
        return PB_OK;

    bio_dev_t dev = bio_get_part_by_uu(cfg->record);

    /* Its storage failed: no trial, the copies are kept all the same */
    if (dev < 0) {
        LOG_ERR("pb's record partition isn't there: no trial update");
        return PB_OK;
    }

    if (dev == running_dev || dev == other_dev) {
        LOG_ERR("Board data: pb's record partition is one of its copies");
        return -PB_ERR_PARAM;
    }

    if (!(bio_get_flags(dev) & BIO_FLAG_WRITABLE) || (bio_get_flags(dev) & BIO_FLAG_BOOTABLE)) {
        LOG_ERR("Board data: pb's record partition must be writable and not bootable");
        return -PB_ERR_PARAM;
    }

    bs = bio_block_size(dev);
    blocks = bio_get_no_of_blocks(dev);

    if (bs <= 0 || blocks <= 0) {
        LOG_ERR("Board data: pb's record partition has no blocks");
        return -PB_ERR_PARAM;
    }

    stage_io.block_size = (size_t)bs;
    stage_io.erase_size = cfg->record_erase_size;
    stage_io.size = (size_t)blocks * (size_t)bs;
    stage_io.copy_size = room;
    stage_io.copy_block_size = block_size;

    /* Its record area in whole erase units (board.md 2.11), and a slot and
     * a block of a copy in the buffer */
    if (!pb_stage_geometry_ok(&stage_io)) {
        LOG_ERR("Board data: pb's record partition doesn't hold its record area");
        return -PB_ERR_PARAM;
    }

    record_block_size = (size_t)bs;
    record_dev = dev;
    return PB_OK;
}

/* The running copy's SHA-256 over 'length' bytes, hashed once: the copy
 * that runs doesn't change */
static uint8_t running_digest[32];
static size_t running_digest_length;

static int running_sha256(size_t length, const uint8_t **digest)
{
    int rc;

    if (running_digest_length == length) {
        *digest = running_digest;
        return PB_OK;
    }

    rc = hash_init(HASH_SHA256);

    if (rc != PB_OK)
        return rc;

    for (size_t done = 0; done < length;) {
        size_t n = MIN(CHUNK, length - done);

        rc = read_part(running_dev, done, copies_buf, n);

        if (rc != PB_OK)
            return rc;

        rc = hash_update(copies_buf, n);

        if (rc != PB_OK)
            return rc;

        plat_wdog_kick();
        done += n;
    }

    rc = hash_final(running_digest, sizeof(running_digest));

    if (rc != PB_OK)
        return rc;

    running_digest_length = length;
    *digest = running_digest;
    return PB_OK;
}

/* 1 when the running copy is the record's image (boot.md 2.2): the record's
 * length and SHA-256. 0 when not, or an error */
static int running_is_image(const struct plat_pb_copies *f, const struct pb_stage_record *r)
{
    const uint8_t *digest;
    int rc;

    if (r->offset != 0 || f->length != r->length)
        return 0;

    rc = running_sha256(f->length, &digest);

    if (rc != PB_OK)
        return rc;

    return memcmp(digest, r->sha256, 32) == 0 ? 1 : 0;
}

/* Record a trial that stopped (boot.md 2.2): this boot's reason, the ROM's
 * word now */
static void trial_failed(uint32_t cause, uint32_t rom_word)
{
    struct pb_boot_reason reason;
    struct pb_stage_failure failure = {
        .cause = cause,
        .rom_word = rom_word,
    };
    int rc;

    if (plat_get_boot_reason(&reason) == PB_OK) {
        failure.reason_kind = (uint32_t)reason.kind;
        failure.reason_raw = reason.raw;
    }

    LOG_ERR("pb's trial update failed, cause %" PRIu32, cause);
    rc = pb_stage_mark_failed(&stage_io, &failure);

    if (rc != PB_STAGE_OK)
        LOG_ERR("Could not record the trial's failure (%i)", rc);
}

/* The request (boot.md 2.2's table, the first row that fits) */
void boot_pb_trial_request(void)
{
    struct plat_pb_copies f;
    struct pb_stage_info info;
    int rc;

    if (cfg == NULL || record_dev < 0)
        return;

    if (copies_facts(&f) != PB_OK)
        return;

    rc = pb_stage_read(&stage_io, &info);

    if (rc != PB_STAGE_OK) {
        LOG_ERR("Could not read pb's record (%i)", rc);
        return;
    }

    /* No valid record, or an outcome: nothing */
    switch (pb_stage_state_of(&info)) {
    case PB_STAGE_REQUEST:
    case PB_STAGE_STARTED:
        break;
    default:
        return;
    }

    /* The new pb runs: its step writes "kept" */
    rc = running_is_image(&f, &info.record);

    if (rc < 0) {
        LOG_ERR("Could not hash pb's running copy (%i)", rc);
        return;
    }

    if (rc == 1)
        return;

    /* The new pb was started, and the old one runs again */
    if (info.started) {
        trial_failed(PB_STAGE_CAUSE_NOT_KEPT, f.rom_word);
        return;
    }

    /* A request, which pb takes only from the copy the ROM prefers: from
     * the other one the step repairs the preferred copy first */
    if (!f.preferred) {
        LOG_INFO("pb's trial update waits: pb runs from the copy the ROM doesn't prefer");
        return;
    }

    LOG_INFO("pb's trial update: %" PRIu32 " bytes", info.record.length);

    /* A copy that changed after its commit is never started */
    rc = pb_stage_verify(&stage_io, &info.record);

    if (rc == -PB_STAGE_ERR_VERIFY) {
        trial_failed(PB_STAGE_CAUSE_IMAGE, f.rom_word);
        return;
    } else if (rc != PB_STAGE_OK) {
        /* A read that failed: the request stays for the next boot */
        LOG_ERR("Could not read pb's other copy (%i)", rc);
        return;
    }

    /* Before the start: a request starts one trial at most */
    rc = pb_stage_mark_started(&stage_io, f.rom_word);

    if (rc != PB_STAGE_OK) {
        LOG_ERR("Could not record the trial's start (%i): not started", rc);
        return;
    }

    LOG_INFO("Starting pb's other copy once");
    rc = plat_pb_copy_start();

    LOG_ERR("The platform didn't start pb's other copy (%i)", rc);
    trial_failed(PB_STAGE_CAUSE_START, f.rom_word);
}

/* Whether a request waits (boot.md 2.1): the other copy then holds a new pb
 * before its trial, and the step leaves it alone. From the copy the ROM
 * doesn't prefer nothing waits: the step repairs the preferred copy */
static bool request_waits(const struct plat_pb_copies *f)
{
    struct pb_stage_info info;

    if (record_dev < 0 || !f->preferred)
        return false;

    if (pb_stage_read(&stage_io, &info) != PB_STAGE_OK)
        return false;

    if (pb_stage_state_of(&info) != PB_STAGE_REQUEST)
        return false;

    return running_is_image(f, &info.record) == 0;
}

/* The trial's outcome in the step (boot.md 2.1, step 4): the new pb, the
 * other copy equal to it now, keeps itself. "Started" isn't asked for: a
 * new pb that the ROM fell back to before its trial is kept the same way */
static void trial_outcome(const struct plat_pb_copies *f)
{
    struct pb_stage_info info;
    int rc;

    if (record_dev < 0)
        return;

    rc = pb_stage_read(&stage_io, &info);

    if (rc != PB_STAGE_OK)
        return;

    switch (pb_stage_state_of(&info)) {
    case PB_STAGE_REQUEST:
    case PB_STAGE_STARTED:
        break;
    default:
        return;
    }

    if (running_is_image(f, &info.record) != 1)
        return;

    rc = pb_stage_mark_kept(&stage_io);

    if (rc != PB_STAGE_OK)
        LOG_ERR("Could not record that the new pb is kept (%i)", rc);
    else
        LOG_INFO("pb's trial update: the new pb is kept");
}
#else
void boot_pb_trial_request(void)
{
}
#endif /* CONFIG_PB_TRIAL_UPDATE */

int boot_pb_copies_init(const struct boot_pb_copies *copies)
{
    ssize_t bs;
    int64_t blocks;

    cfg = NULL;

    /* None: no data, or data without its copies (a board that names them
     * at run time) */
    if (copies == NULL || (copies->running == NULL && copies->other == NULL))
        return PB_OK;

    if (copies->running == NULL || copies->other == NULL) {
        LOG_ERR("Board data: pb's copies need both partitions");
        return -PB_ERR_PARAM;
    }

    running_dev = bio_get_part_by_uu(copies->running);
    other_dev = bio_get_part_by_uu(copies->other);

    if (running_dev < 0 || other_dev < 0) {
        LOG_ERR("Board data: pb's copies aren't partitions");
        return -PB_ERR_PARAM;
    }

    /* Never a candidate (board.md 2.11) */
    if ((bio_get_flags(running_dev) | bio_get_flags(other_dev)) & BIO_FLAG_BOOTABLE) {
        LOG_ERR("Board data: a copy of pb is bootable");
        return -PB_ERR_PARAM;
    }

    /* Who writes the copies is the core's to set, whatever the device's
     * flags they inherit (board.md 2.11): nothing writes the running one
     * (platform.md 5.4), and without the trial update only pb the other */
    (void)bio_clear_set_flags(running_dev, BIO_FLAG_WRITABLE, 0);
    (void)bio_clear_set_flags(other_dev, BIO_FLAG_WRITABLE, 0);

    bs = bio_block_size(running_dev);
    blocks = bio_get_no_of_blocks(running_dev);

    if (bs <= 0 || blocks <= 0 || bs != bio_block_size(other_dev) ||
        blocks != bio_get_no_of_blocks(other_dev)) {
        LOG_ERR("Board data: pb's copies aren't the same size");
        return -PB_ERR_PARAM;
    }

    block_size = (size_t)bs;
    room = (size_t)blocks * block_size;

    if ((CHUNK % block_size) != 0 || copies->erase_size == 0 ||
        (copies->erase_size % block_size) != 0 || (room % copies->erase_size) != 0) {
        LOG_ERR("Board data: pb's copies' erase unit doesn't fit their blocks or room");
        return -PB_ERR_PARAM;
    }

    cfg = copies;

#ifdef CONFIG_PB_TRIAL_UPDATE
    struct plat_pb_copies f;
    int rc = record_init();

    if (rc != PB_OK) {
        cfg = NULL;
        return rc;
    }

    running_digest_length = 0;

    /* A host writes a new pb into the other copy, and only while pb runs
     * from the copy the ROM prefers (boot.md 2.2): from the other one, the
     * other copy is the preferred one, which the ROM boots with no trial */
    if (record_dev >= 0 && plat_pb_copies(&f) == PB_OK && f.preferred)
        (void)bio_clear_set_flags(other_dev, 0, BIO_FLAG_WRITABLE);
#endif

    return PB_OK;
}

void boot_pb_copies_step(void)
{
    struct plat_pb_copies f;
    int rc;

    if (cfg == NULL)
        return;

    if (copies_facts(&f) != PB_OK)
        return;

#ifdef CONFIG_PB_TRIAL_UPDATE
    if (request_waits(&f)) {
        LOG_INFO("pb's other copy holds a new pb that waits for its trial");
        return;
    }
#endif

    rc = compare(running_dev, 0, other_dev, 0, f.length);

    if (rc < 0) {
        LOG_ERR("Could not compare pb's copies (%i)", rc);
        return;
    }

    if (rc == 0) {
        LOG_INFO("pb's other copy differs: written from the running one");

        /* A failure boots: the other copy is availability alone */
        if (write_copy(running_dev, 0, f.length) != PB_OK)
            return;
    }

#ifdef CONFIG_PB_TRIAL_UPDATE
    trial_outcome(&f);
#endif
}

#ifdef CONFIG_PB_TRIAL_UPDATE_CM
static uint32_t get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

/* pb-stage (command-mode.md 5.6): the length and the SHA-256, 36 bytes */
static int
cmd_pb_stage(const uint8_t *request, size_t request_size, uint8_t *response, size_t *response_size)
{
    struct plat_pb_copies f;

    (void)response;
    *response_size = 0;

    if (cfg == NULL || record_dev < 0)
        return -PB_ERR_NOT_SUPPORTED;

    if (request_size != 36)
        return -PB_ERR_PARAM;

    /* Only while the copy the ROM prefers runs (boot.md 2.2) */
    if (plat_pb_copies(&f) != PB_OK || !f.preferred)
        return -PB_ERR_STATE;

    int rc = pb_stage_commit(&stage_io, get_le32(request), &request[4]);

    if (rc == PB_STAGE_OK)
        LOG_INFO("The new pb is committed: a trial at the next boot");
    else
        LOG_ERR("The new pb isn't committed (%i)", rc);

    return stage_err(rc);
}

DEFINE_COMMAND("pb-stage",
               "Commits a new pb in pb's other copy: <length, 4 bytes LE><SHA-256>",
               cmd_pb_stage);

/* pb-stage-status (command-mode.md 5.6): 52 bytes */
static int cmd_pb_stage_status(const uint8_t *request,
                               size_t request_size,
                               uint8_t *response,
                               size_t *response_size)
{
    struct pb_stage_info info;
    size_t room_out = *response_size;
    int rc;

    (void)request;
    (void)request_size;
    *response_size = 0;

    if (cfg == NULL || record_dev < 0)
        return -PB_ERR_NOT_SUPPORTED;

    if (room_out < 52)
        return -PB_ERR_BUF_TOO_SMALL;

    rc = pb_stage_read(&stage_io, &info);

    if (rc != PB_STAGE_OK)
        return stage_err(rc);

    memset(response, 0, 52);
    put_le32(&response[0], (uint32_t)pb_stage_state_of(&info));

    if (info.failed_valid) {
        put_le32(&response[4], info.failure.cause);
        put_le32(&response[8], info.failure.reason_kind);
        put_le32(&response[12], info.failure.reason_raw);
        put_le32(&response[16], info.failure.rom_word);
    }

    if (info.record_valid)
        memcpy(&response[20], info.record.sha256, 32);

    *response_size = 52;
    return PB_OK;
}

DEFINE_COMMAND("pb-stage-status",
               "pb's trial update: state, cause, reason kind, raw, ROM word, SHA-256",
               cmd_pb_stage_status);
#endif /* CONFIG_PB_TRIAL_UPDATE_CM */

#endif /* CONFIG_PB_COPIES */
