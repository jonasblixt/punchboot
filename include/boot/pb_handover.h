/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * What the next stage gets with the generic handover (boot.md 5.4, D-106):
 * the registers, pb's block and its entries. Shared by pb and the next
 * stage, in C or C++: it needs <stdint.h> and <stddef.h>, nothing else of
 * pb's. A next stage may copy it.
 *
 * The registers at the next stage's entry, the same on every arch (x0 to x3
 * on AArch64, r0 to r3 on AArch32 and ARMv7-M):
 *
 *  a0 = the block, a1 = PB_HANDOVER_MAGIC, a2 = 0, a3 = 0
 *
 * A C entry gets the block and the magic as its first two arguments.
 *
 * The block: a header (struct pb_handover_header), then entries, each a
 * header (struct pb_handover_entry) and its data, each starting at a
 * multiple of 8 from the block's start. Little-endian, no pointers, so the
 * next stage may move it. The CRC-32 covers the header, with 'crc32' taken
 * as 0, and the entries and their padding: zlib's, the one GPT uses.
 *
 * A receiver checks the magic, the version, that 'size' lies inside the
 * region it knows and the CRC-32; then walks the entries, skips a tag it
 * doesn't know and reads of an entry the fields its 'size' covers. It
 * clears 'magic' once it has read the block, where it can write it, so that
 * a next stage started without pb finds no block rather than an old one.
 */

#ifndef INCLUDE_BOOT_PB_HANDOVER_H
#define INCLUDE_BOOT_PB_HANDOVER_H

#include <stddef.h>
#include <stdint.h>

/** The block's magic, and a1's value: "PBHO" in memory */
#define PB_HANDOVER_MAGIC   UINT32_C(0x4f484250)
/** The container's version. It changes only if a receiver of this version
 * couldn't read the block, which boot.md 7 rules out: refuse another */
#define PB_HANDOVER_VERSION 1
/** An entry starts at a multiple of this from the block's start */
#define PB_HANDOVER_ALIGN   8

/** The block's header, at the region's start */
struct pb_handover_header {
    uint32_t magic; /*!< PB_HANDOVER_MAGIC */
    uint16_t version; /*!< PB_HANDOVER_VERSION */
    uint16_t hdr_size; /*!< sizeof(struct pb_handover_header), 16: the first
                            entry starts here */
    uint32_t size; /*!< The header and the entries with their padding: a
                        multiple of 8 */
    uint32_t crc32; /*!< zlib's CRC-32 of the 'size' bytes, with this field
                         as 0 */
};

/** An entry's header. The data follows it; the next entry starts at the
 * next multiple of 8 after the data, the padding zero */
struct pb_handover_entry {
    uint16_t tag; /*!< PB_HANDOVER_TAG_* */
    uint16_t hdr_size; /*!< sizeof(struct pb_handover_entry), 8: the data
                            starts here. It may grow */
    uint32_t size; /*!< The data's bytes, without the padding after it */
};

/** The tags. 0 is never used; 1 to 0x7fff are pb's, never reused; a board
 * has 0x8000 to 0xffff for its own entries */
#define PB_HANDOVER_TAG_INFO                  1 /*!< pb's structure; once, the first entry */
#define PB_HANDOVER_TAG_BOARD_FIRST           0x8000
#define PB_HANDOVER_TAG_BOARD_LAST            0xffff

/** boot_mode: how the boot was chosen (boot.md 5.6) */
#define PB_HANDOVER_BOOT_MODE_NORMAL          0 /*!< The first candidate of the boot */
#define PB_HANDOVER_BOOT_MODE_FALLBACK        1 /*!< Another one, the first failed */
#define PB_HANDOVER_BOOT_MODE_SPECULATIVE     2 /*!< A/B's speculative mode */

/** status: what pb couldn't do and booted anyway, a bit each (boot.md
 * 5.6). 0: nothing. A bit keeps its meaning and new ones are appended:
 * ignore the bits you don't know */
#define PB_HANDOVER_STATUS_WATCHDOG_NOT_ARMED (UINT32_C(1) << 0) /*!< The watchdog didn't arm */
/** The board reported a failure the boot went on without */
#define PB_HANDOVER_STATUS_BOARD_DEGRADED     (UINT32_C(1) << 1)

/** slc of a device without a security life cycle */
#define PB_HANDOVER_NO_SLC                    (-1)

/** The keys pb's structure has room for */
#define PB_HANDOVER_MAX_KEYS                  16

/**
 * pb's structure (boot.md 5.4): pb's information (boot.md 5.6), the data of
 * the entry PB_HANDOVER_TAG_INFO.
 *
 * Fields are only appended, and the structure has no size or version of its
 * own: the entry's size is its size, so read the fields that size covers. A
 * field that isn't there was added after the pb that booted the image.
 */
struct pb_handover_info {
    uint32_t boot_mode; /*!< PB_HANDOVER_BOOT_MODE_* */
    uint8_t device_uuid[16]; /*!< The bytes in the order of the UUID's string */
    uint8_t boot_partition_uuid[16]; /*!< All zero: none, the host named no partition */
    char system_name[8]; /*!< "A", "B", "?" or empty; NUL terminated */
    int32_t slc; /*!< The wire's pb_slc values; PB_HANDOVER_NO_SLC without an SLC */
    uint32_t active_key; /*!< The id of the key the image is signed with */
    uint32_t no_of_available_keys;
    uint32_t available_keys[PB_HANDOVER_MAX_KEYS]; /*!< The ids of the keys not revoked */
    uint32_t status; /*!< What pb booted without, PB_HANDOVER_STATUS_*; 0: nothing */
    char version[32]; /*!< pb's version, NUL terminated */
};

/* The layouts, checked where the header is compiled: C has _Static_assert,
 * a next stage in C++ static_assert. PB_STATIC_ASSERT is pb's
 * (pb/utils_def.h); it is defined here too, the same, because a next stage
 * has this header and nothing else of pb's */
#ifndef PB_STATIC_ASSERT
#ifdef __cplusplus
#define PB_STATIC_ASSERT(_condition, _message) static_assert(_condition, _message)
#else
#define PB_STATIC_ASSERT(_condition, _message) _Static_assert(_condition, _message)
#endif
#endif

PB_STATIC_ASSERT(sizeof(struct pb_handover_header) == 16, "pb_handover_header size");
PB_STATIC_ASSERT(offsetof(struct pb_handover_header, version) == 4, "pb_handover_header layout");
PB_STATIC_ASSERT(offsetof(struct pb_handover_header, hdr_size) == 6, "pb_handover_header layout");
PB_STATIC_ASSERT(offsetof(struct pb_handover_header, size) == 8, "pb_handover_header layout");
PB_STATIC_ASSERT(offsetof(struct pb_handover_header, crc32) == 12, "pb_handover_header layout");
PB_STATIC_ASSERT(sizeof(struct pb_handover_entry) == 8, "pb_handover_entry size");
PB_STATIC_ASSERT(offsetof(struct pb_handover_entry, hdr_size) == 2, "pb_handover_entry layout");
PB_STATIC_ASSERT(offsetof(struct pb_handover_entry, size) == 4, "pb_handover_entry layout");
PB_STATIC_ASSERT(offsetof(struct pb_handover_info, device_uuid) == 4, "pb_handover_info layout");
PB_STATIC_ASSERT(offsetof(struct pb_handover_info, boot_partition_uuid) == 20,
                 "pb_handover_info layout");
PB_STATIC_ASSERT(offsetof(struct pb_handover_info, system_name) == 36, "pb_handover_info layout");
PB_STATIC_ASSERT(offsetof(struct pb_handover_info, slc) == 44, "pb_handover_info layout");
PB_STATIC_ASSERT(offsetof(struct pb_handover_info, active_key) == 48, "pb_handover_info layout");
PB_STATIC_ASSERT(offsetof(struct pb_handover_info, no_of_available_keys) == 52,
                 "pb_handover_info layout");
PB_STATIC_ASSERT(offsetof(struct pb_handover_info, available_keys) == 56,
                 "pb_handover_info layout");
PB_STATIC_ASSERT(offsetof(struct pb_handover_info, status) == 120, "pb_handover_info layout");
PB_STATIC_ASSERT(offsetof(struct pb_handover_info, version) == 124, "pb_handover_info layout");
PB_STATIC_ASSERT(sizeof(struct pb_handover_info) == 156, "pb_handover_info size");

#endif /* INCLUDE_BOOT_PB_HANDOVER_H */
