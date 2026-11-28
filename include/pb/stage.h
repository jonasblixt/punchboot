/**
 * \file stage.h
 *
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The trial update's record (boot.md 2.2, D-102). A new pb is written into
 * pb's other copy, as the ROM boots it, and committed with a record in the
 * record partition. That partition's last erase units are the record area:
 * the record, which the writer writes once, then three progress slots that
 * pb writes once each, into erased flash.
 *
 * Freestanding: <stdint.h>, <stddef.h>, <stdbool.h> and <string.h>, and
 * crc32() (src/lib/crc.c). pb, libpbstate and the next stage's update use
 * the same code (boot.md 3.7), with their own flash access and SHA-256,
 * given in struct pb_stage_io. The layout is fixed once released
 * (boot.md 7).
 *
 * The other copy is written only while pb runs from the copy the ROM
 * prefers (boot.md 2.2). This code can't tell: its user checks before it
 * begins.
 */

#ifndef INCLUDE_PB_STAGE_H
#define INCLUDE_PB_STAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PB_STAGE_SLOT_MIN   256u /* A slot's least size; its fields are in these bytes */
#define PB_STAGE_SLOTS      4u /* The record, started, kept, failed */
#define PB_STAGE_RECORD_VER 1u
#define PB_STAGE_FORMAT_ROM 0u /* One image, as the ROM boots it */

/** The library's results: 0, or one of these negated */
enum pb_stage_err {
    PB_STAGE_OK = 0,
    PB_STAGE_ERR_PARAM = 1, /*!< The geometry or an argument */
    PB_STAGE_ERR_IO = 2, /*!< The caller's read, write, erase or hash failed */
    PB_STAGE_ERR_VERIFY = 3, /*!< The image doesn't have the expected hash */
    PB_STAGE_ERR_STATE = 4, /*!< A slot to write isn't erased */
    PB_STAGE_ERR_NOT_FOUND = 5, /*!< No valid record */
};

/** The causes in the failed slot (boot.md 2.2) */
enum pb_stage_cause {
    PB_STAGE_CAUSE_IMAGE = 1, /*!< The other copy's image doesn't have the record's hash */
    PB_STAGE_CAUSE_START = 2, /*!< The platform didn't start the other copy */
    PB_STAGE_CAUSE_NOT_KEPT = 3, /*!< The new pb started and the old one runs again */
};

/** What pb_stage_status() reports, as pb-stage-status sends it */
enum pb_stage_state {
    PB_STAGE_NONE = 0, /*!< No valid record */
    PB_STAGE_REQUEST = 1, /*!< A record, no progress */
    PB_STAGE_STARTED = 2, /*!< Started, no outcome yet */
    PB_STAGE_KEPT = 3,
    PB_STAGE_FAILED = 4,
};

/**
 * The record partition and pb's other copy as their user reaches them.
 * Offsets are from the partition's start, and from the copy's. A read gets
 * whole blocks at a block, 'write' whole blocks at a block, an erase whole
 * erase units at a unit. The hash callbacks are SHA-256's. 'buf' is scratch
 * room for the library: at least one slot (the larger of 'block_size' and
 * PB_STAGE_SLOT_MIN) and one block of the copy, and the larger it is, the
 * fewer the reads of a hash.
 *
 * The image itself is written by the user, with its own write of the copy.
 */
struct pb_stage_io {
    void *ctx;
    size_t size; /*!< The record partition's bytes: whole erase units */
    size_t block_size; /*!< Its write unit: each slot takes whole ones */
    size_t erase_size; /*!< Its erase unit: whole blocks */
    int (*read)(void *ctx, size_t offset, void *buf, size_t length);
    int (*write)(void *ctx, size_t offset, const void *buf, size_t length);
    int (*erase)(void *ctx, size_t offset, size_t length);
    size_t copy_size; /*!< A copy's room in bytes: whole erase units */
    size_t copy_block_size; /*!< The other copy's block: what a read takes */
    size_t copy_erase_size; /*!< The other copy's erase unit; for a begin */
    int (*copy_read)(void *ctx, size_t offset, void *buf, size_t length);
    int (*copy_erase)(void *ctx, size_t offset, size_t length); /*!< For a begin */
    int (*sha256_init)(void *ctx);
    int (*sha256_update)(void *ctx, const void *buf, size_t length);
    int (*sha256_final)(void *ctx, uint8_t digest[32]);
    void *buf;
    size_t buf_size;
};

/** The record (slot 0) */
struct pb_stage_record {
    uint16_t version;
    uint16_t format;
    uint32_t offset; /*!< The image's offset in the copy */
    uint32_t length; /*!< The image's bytes */
    uint8_t sha256[32];
};

/** The failed slot's fields */
struct pb_stage_failure {
    uint32_t cause; /*!< enum pb_stage_cause */
    uint32_t reason_kind; /*!< enum pb_boot_reason_kind (platform.md 3.4) */
    uint32_t reason_raw; /*!< The platform's raw reason */
    uint32_t rom_word; /*!< The platform's word when it failed */
};

/** The record partition as read: the record and the progress */
struct pb_stage_info {
    bool record_valid;
    struct pb_stage_record record;
    bool started; /*!< Written, a torn one too */
    bool started_valid; /*!< Its CRC holds: 'started_word' can be read */
    uint32_t started_word; /*!< The platform's word at the start */
    bool kept;
    bool failed;
    bool failed_valid;
    struct pb_stage_failure failure;
};

/** The slot size: whole blocks of the record partition, at least
 * PB_STAGE_SLOT_MIN */
size_t pb_stage_slot_size(const struct pb_stage_io *io);

/**
 * Whether the library can work with the geometry 'io' gives: the record
 * partition holds its record area in whole erase units, and the copy's room
 * is whole blocks.
 */
bool pb_stage_geometry_ok(const struct pb_stage_io *io);

/**
 * Where the record area starts: the record partition's last whole erase
 * units that hold the four slots. 0 when the partition is the area. With a
 * geometry that pb_stage_geometry_ok() takes.
 */
size_t pb_stage_area_offset(const struct pb_stage_io *io);

/**
 * Begin (boot.md 2.2, step 1): erase the record partition, then the other
 * copy's room from its start, a unit at a time. The record goes first, so
 * that no record describes a copy that was written after it.
 *
 * @return PB_STAGE_OK or a negated enum pb_stage_err
 */
int pb_stage_begin(const struct pb_stage_io *io);

/**
 * Commit (boot.md 2.2, step 3): hash 'length' bytes from the other copy's
 * start, compare with 'sha256', and write the record when they are equal
 * and 'length' fits a copy's room.
 *
 * @return PB_STAGE_OK; -PB_STAGE_ERR_PARAM for a length that doesn't fit;
 *         -PB_STAGE_ERR_VERIFY for another hash; -PB_STAGE_ERR_STATE when
 *         the record area isn't erased; -PB_STAGE_ERR_IO
 */
int pb_stage_commit(const struct pb_stage_io *io, uint32_t length, const uint8_t sha256[32]);

/**
 * Read the record and the progress slots. A record that isn't valid gives
 * record_valid false and no progress: pb starts nothing.
 *
 * @return PB_STAGE_OK, or -PB_STAGE_ERR_IO, -PB_STAGE_ERR_PARAM
 */
int pb_stage_read(const struct pb_stage_io *io, struct pb_stage_info *info);

/**
 * The state pb_stage_read() gives, as one value (enum pb_stage_state)
 */
enum pb_stage_state pb_stage_state_of(const struct pb_stage_info *info);

/**
 * The outcome for the writer (updates.md 7): the state, and the
 * failure's fields when it failed (zero otherwise)
 *
 * @return PB_STAGE_OK, or -PB_STAGE_ERR_IO, -PB_STAGE_ERR_PARAM
 */
int pb_stage_status(const struct pb_stage_io *io,
                    enum pb_stage_state *state,
                    struct pb_stage_failure *failure);

/**
 * Hash the record's image as it is in the other copy and compare
 *
 * @return PB_STAGE_OK when it has the record's hash, -PB_STAGE_ERR_VERIFY
 *         when not, -PB_STAGE_ERR_IO
 */
int pb_stage_verify(const struct pb_stage_io *io, const struct pb_stage_record *record);

/** pb's writes of the progress slots: each once, into erased flash.
 * -PB_STAGE_ERR_STATE when the slot is written already */
int pb_stage_mark_started(const struct pb_stage_io *io, uint32_t rom_word);
int pb_stage_mark_kept(const struct pb_stage_io *io);
int pb_stage_mark_failed(const struct pb_stage_io *io, const struct pb_stage_failure *failure);

#ifdef __cplusplus
}
#endif

#endif // INCLUDE_PB_STAGE_H
