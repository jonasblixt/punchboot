/**
 * \file install.h
 *
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The installed source (boot.md 4.5, board.md 2.10, D-100): a board's
 * systems are kept on storage nothing runs from, and the one booted is
 * copied into an execution slot, a partition that is booted in place, and
 * runs there. The flow is boot.c's (load_auth_verify_installed()); this is
 * the board's data, its check, and the reads and writes of the slot.
 *
 * With CONFIG_BOOT_INSTALL only, which speculative mode excludes
 * (boot.md 3.6, item 8).
 */

#ifndef INCLUDE_BOOT_INSTALL_H
#define INCLUDE_BOOT_INSTALL_H

#include <pb/bio.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* No <bpak/bpak.h>: pb/board.h includes this, and a board that asks for
 * nothing of the image's format gets nothing of it (D-047) */
struct bpak_header;

/**
 * The board's data (board.md 2.10)
 */
struct boot_install {
    /* The execution slot: a partition of the board's mapped static table
     * that is booted in place (STATIC_PART_FLAG_IN_PLACE), on a device that
     * erases, and that no policy makes bootable */
    const unsigned char *slot;
    /* The slot's erase unit in bytes: the header's units are erased first,
     * on their own, then one unit at a time. The slot is whole units, a unit
     * is whole blocks */
    size_t erase_size;
    /* The partitions installed into it, by UUID, ended by NULL: on another
     * device, not booted in place. Empty or NULL: none is installed */
    const unsigned char *const *parts;
};

/**
 * Check the board's data (board.md 3) and keep it
 *
 * After the partition table and the policy, which marks its candidates
 * bootable. An installed partition that doesn't exist isn't checked: its
 * storage failed, and it fails as a candidate.
 *
 * @param[in] install The board's, or NULL: none
 *
 * @return PB_OK, also for NULL and for an empty list
 *        -PB_ERR_PARAM, the data breaks a rule of board.md 2.10
 */
int boot_install_init(const struct boot_install *install);

/**
 * The execution slot of an installed candidate
 *
 * @param[in] candidate The candidate's partition
 * @param[out] slot The slot's partition
 * @param[out] base Address of the slot's first byte
 * @param[out] size The slot's size in bytes
 *
 * @return PB_OK when 'candidate' is installed
 *        -PB_ERR_NOT_FOUND when it isn't: it is loaded
 *        -PB_ERR_STATE when it is and its slot can't be found
 */
int boot_install_slot(bio_dev_t candidate, bio_dev_t *slot, uintptr_t *base, size_t *size);

/**
 * Whether the slot holds the candidate already (boot.md 4.5, step 2): its
 * header, read through the map, is the source's, byte for byte. The
 * source's header is read again, as it is on the storage: the caller's copy
 * was authenticated, which clears its signature.
 *
 * @param[in] source The candidate's partition
 * @param[in] base Address of the slot's first byte
 * @param[in] size The slot's size in bytes
 *
 * @return true when the headers are equal; false when they aren't, and when
 *  the source's can't be read
 */
bool boot_install_is_installed(bio_dev_t source, uintptr_t base, size_t size);

/**
 * What the copy needs of the image (boot.md 4.5, step 3), before anything
 * is read: each part starts on a block of the slot and on a block of the
 * source, and no two parts share a block of the slot. That the parts are in
 * the slot without its header is boot_image_verify_parts_in_place()'s.
 *
 * @param[in] hdr The candidate's authenticated header
 * @param[in] source The candidate's partition
 * @param[in] slot The slot's partition
 * @param[in] base Address of the slot's first byte
 *
 * @return PB_OK
 *        -PB_ERR_BAD_META, a part without a load address
 *        -PB_ERR_ALIGN, a part that doesn't start on a block
 *        -PB_ERR_MEM, two parts in one block of the slot
 */
int boot_install_check_parts(struct bpak_header *hdr,
                             bio_dev_t source,
                             bio_dev_t slot,
                             uintptr_t base);

/**
 * Hash the parts as they are on the source (boot.md 4.5, step 3): read into
 * pb's buffers, a chunk at a time with a kick of the watchdog per chunk, and
 * written nowhere.
 *
 * @param[in] hdr The candidate's authenticated header
 * @param[in] source The candidate's partition
 * @param[out] digest The payload's hash
 * @param[in] digest_size The room for it
 *
 * @return PB_OK, or the read's or the hash's error
 */
int boot_install_hash_source(struct bpak_header *hdr,
                             bio_dev_t source,
                             uint8_t *digest,
                             size_t digest_size);

/**
 * Copy the candidate into the slot (boot.md 4.5, step 4). The whole slot is
 * erased, the erase units under the header first and on their own, then the
 * rest from the end a unit at a time; then
 * each part is written at its load address; then the source's header, read
 * again, is written into the slot's last 4 KiB, which the erase left
 * erased. A kick of the watchdog per erase unit and per chunk written.
 *
 * @param[in] hdr The candidate's authenticated header
 * @param[in] source The candidate's partition
 * @param[in] slot The slot's partition
 * @param[in] base Address of the slot's first byte
 *
 * @return PB_OK, or the read's, erase's or write's error. After an error
 *  the slot may hold no valid header: the next attempt copies again
 */
int boot_install_copy(struct bpak_header *hdr, bio_dev_t source, bio_dev_t slot, uintptr_t base);

#endif // INCLUDE_BOOT_INSTALL_H
