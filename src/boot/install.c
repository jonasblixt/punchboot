/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The installed source (boot.md 4.5, boot/install.h): the board's data, its
 * check, and the slot's reads, erase and writes. Which step runs when is
 * boot.c's.
 */

#include <arch/arch.h>
#include <boot/image_helpers.h>
#include <boot/install.h>
#include <drivers/partition/static.h>
#include <inttypes.h>
#include <pb/crypto.h>
#include <pb/dma.h>
#include <pb/pb.h>
#include <pb/plat.h>
#include <string.h>
#include <uuid.h>

#ifdef CONFIG_BOOT_INSTALL

#define CHUNK       ((size_t)CONFIG_BOOT_INSTALL_CHUNK_kB * 1024)
#define HEADER_SIZE sizeof(struct bpak_header)

/* Two chunks, in pb's buffers: while one is read, the hash may still read
 * the other (hash_update_async() waits for the chunk before) */
PB_DMA_ARRAY(uint8_t, install_buf, 2 * CHUNK);

/* The board's data once it passed its check, or NULL: nothing is installed */
static const struct boot_install *install_cfg;

static bool block_size_fits(bio_dev_t dev)
{
    ssize_t bs = bio_block_size(dev);

    /* The header is the last 4 KiB in whole blocks, a chunk is whole blocks */
    return bs > 0 && (HEADER_SIZE % (size_t)bs) == 0 && (CHUNK % (size_t)bs) == 0;
}

int boot_install_init(const struct boot_install *install)
{
    uintptr_t base;
    size_t size;
    bio_dev_t slot;

    install_cfg = NULL;

    if (install == NULL || install->parts == NULL || install->parts[0] == NULL)
        return PB_OK;

    if (install->slot == NULL) {
        LOG_ERR("Board data: install has no slot");
        return -PB_ERR_PARAM;
    }

    slot = bio_get_part_by_uu(install->slot);

    if (slot < 0 || static_ptbl_in_place(slot, &base, &size) != PB_OK) {
        LOG_ERR("Board data: the execution slot isn't booted in place");
        return -PB_ERR_PARAM;
    }

    /* Never a candidate, also not for 'boot part' (boot.md 4.5) */
    if (bio_get_flags(slot) & BIO_FLAG_BOOTABLE) {
        LOG_ERR("Board data: the execution slot is bootable");
        return -PB_ERR_PARAM;
    }

    if (!block_size_fits(slot) || size < HEADER_SIZE) {
        LOG_ERR("Board data: the execution slot's blocks don't fit the header or a chunk");
        return -PB_ERR_PARAM;
    }

    /* The erase from the end then starts every unit on one */
    size_t unit = install->erase_size;

    if (unit == 0 || (unit % (size_t)bio_block_size(slot)) != 0 || (size % unit) != 0) {
        LOG_ERR("Board data: the execution slot's erase unit doesn't fit its blocks or the slot");
        return -PB_ERR_PARAM;
    }

    for (const unsigned char *const *uu = install->parts; *uu != NULL; uu++) {
        uintptr_t part_base;
        size_t part_size;

        if (uuid_compare(*uu, install->slot) == 0) {
            LOG_ERR("Board data: the execution slot is installed into itself");
            return -PB_ERR_PARAM;
        }

        /* Its storage failed: it fails as a candidate, the others boot */
        bio_dev_t dev = bio_get_part_by_uu(*uu);

        if (dev < 0)
            continue;

        if (static_ptbl_in_place(dev, &part_base, &part_size) == PB_OK) {
            LOG_ERR("Board data: an installed partition is booted in place");
            return -PB_ERR_PARAM;
        }

        if (!block_size_fits(dev)) {
            LOG_ERR("Board data: an installed partition's blocks don't fit a chunk");
            return -PB_ERR_PARAM;
        }
    }

    install_cfg = install;
    return PB_OK;
}

int boot_install_slot(bio_dev_t candidate, bio_dev_t *slot, uintptr_t *base, size_t *size)
{
    const unsigned char *uu = bio_get_uu(candidate);

    if (install_cfg == NULL || uu == NULL)
        return -PB_ERR_NOT_FOUND;

    for (const unsigned char *const *part = install_cfg->parts; *part != NULL; part++) {
        if (uuid_compare(*part, uu) != 0)
            continue;

        /* The check found it in place: a candidate whose slot is gone isn't
         * loaded instead */
        *slot = bio_get_part_by_uu(install_cfg->slot);

        if (*slot < 0 || static_ptbl_in_place(*slot, base, size) != PB_OK)
            return -PB_ERR_STATE;

        return PB_OK;
    }

    return -PB_ERR_NOT_FOUND;
}

/* A part's bytes on the source: 'offset' from the partition's start, on a
 * block (boot_install_check_parts()) */
static int read_source(bio_dev_t source, uint64_t offset, size_t length, void *buf)
{
    ssize_t bs = bio_block_size(source);

    if (bs <= 0)
        return (bs < 0) ? (int)bs : -PB_ERR_PARAM;

    if ((offset % (uint64_t)bs) != 0 || offset / (uint64_t)bs > UINT32_MAX)
        return -PB_ERR_ALIGN;

    return bio_read(source, (lba_t)(offset / (uint64_t)bs), length, buf);
}

/* The source's header as it is on the storage, with its signature */
static int read_source_header(bio_dev_t source, void *buf)
{
    ssize_t bs = bio_block_size(source);
    int64_t blocks = bio_get_no_of_blocks(source);

    if (bs <= 0 || blocks < 0 || (uint64_t)blocks * (uint64_t)bs < HEADER_SIZE)
        return -PB_ERR_BAD_HEADER;

    return bio_read(
        source, (lba_t)(blocks - (int64_t)(HEADER_SIZE / (size_t)bs)), HEADER_SIZE, buf);
}

bool boot_install_is_installed(bio_dev_t source, uintptr_t base, size_t size)
{
    uintptr_t slot_header = base + size - HEADER_SIZE;

    if (read_source_header(source, install_buf) != PB_OK)
        return false;

    /* As the verification in place reads it: past what the cache holds */
    arch_invalidate_cache_range(slot_header, HEADER_SIZE);

    return memcmp((const void *)slot_header, install_buf, HEADER_SIZE) == 0;
}

/* Where a part is on the source, from the partition's start: bpak's offset
 * counts the header, which is first in the file and last in a partition */
static uint64_t part_source_offset(struct bpak_header *hdr, struct bpak_part_header *p)
{
    return bpak_part_offset(hdr, p) - HEADER_SIZE;
}

int boot_install_check_parts(struct bpak_header *hdr,
                             bio_dev_t source,
                             bio_dev_t slot,
                             uintptr_t base)
{
    /* Not on the stack, as boot_image_verify_parts()'s */
    static struct {
        uint64_t first;
        uint64_t last;
    } used[BPAK_MAX_PARTS];

    ssize_t source_bs = bio_block_size(source);
    ssize_t slot_bs = bio_block_size(slot);
    size_t count = 0;

    if (source_bs <= 0 || slot_bs <= 0)
        return -PB_ERR_PARAM;

    bpak_foreach_part(hdr, p) {
        uint64_t addr;
        uint64_t size = bpak_part_size(p);

        if (!p->id)
            break;

        if (boot_image_load_addr(hdr, p->id, &addr) != PB_OK) {
            LOG_ERR("Could not read pb-entry for part %x", p->id);
            return -PB_ERR_BAD_META;
        }

        if (size == 0)
            continue;

        /* Inside the slot: boot_image_verify_parts_in_place() said so */
        if (addr < base)
            return -PB_ERR_MEM;

        uint64_t offset = addr - base;

        if ((offset % (uint64_t)slot_bs) != 0 ||
            (part_source_offset(hdr, p) % (uint64_t)source_bs) != 0) {
            LOG_ERR("Part 0x%x doesn't start on a block of the slot and of its source", p->id);
            return -PB_ERR_ALIGN;
        }

        /* A part's last block is written whole, padded: no other part's */
        uint64_t first = offset / (uint64_t)slot_bs;
        uint64_t last = (offset + size - 1) / (uint64_t)slot_bs;

        for (size_t i = 0; i < count; i++) {
            if (first <= used[i].last && used[i].first <= last) {
                LOG_ERR("Part 0x%x shares a block of the slot with another part", p->id);
                return -PB_ERR_MEM;
            }
        }

        used[count].first = first;
        used[count].last = last;
        count++;
    }

    return PB_OK;
}

int boot_install_hash_source(struct bpak_header *hdr,
                             bio_dev_t source,
                             uint8_t *digest,
                             size_t digest_size)
{
    unsigned int half = 0;
    hash_t kind;
    size_t length;
    int rc;

    rc = boot_image_hash_kind(hdr, &kind, &length);

    if (rc != PB_OK)
        return rc;

    if (digest_size < length)
        return -PB_ERR_PARAM;

    rc = hash_init(kind);

    if (rc != PB_OK)
        return rc;

    bpak_foreach_part(hdr, p) {
        if (!p->id)
            break;

        uint64_t from = part_source_offset(hdr, p);
        size_t size = bpak_part_size(p);

        for (size_t offset = 0; offset < size;) {
            size_t n = MIN(CHUNK, size - offset);
            uint8_t *buf = &install_buf[half * CHUNK];

            rc = read_source(source, from + offset, n, buf);

            if (rc != PB_OK)
                return rc;

            rc = hash_update_async(buf, n);

            if (rc != PB_OK)
                return rc;

            /* Once per chunk (platform.md 3.3) */
            plat_wdog_kick();
            half ^= 1;
            offset += n;
        }
    }

    return hash_final(digest, digest_size);
}

/* The whole slot: the erase units under the header first, on their own, so
 * that from the first erase on the slot matches no candidate (a driver
 * erases a range from its start). Then the rest, a unit at a time from the
 * end, with a kick of the watchdog per unit. A slot of whole units makes
 * every start a unit's */
static int erase_slot(bio_dev_t slot)
{
    size_t bs = (size_t)bio_block_size(slot);
    size_t unit = install_cfg->erase_size / bs;
    size_t header_blocks = (((HEADER_SIZE / bs) + unit - 1) / unit) * unit;
    int64_t end = bio_get_no_of_blocks(slot);
    int rc;

    if (end < (int64_t)header_blocks)
        return (end < 0) ? (int)end : -PB_ERR_PARAM;

    end -= (int64_t)header_blocks;
    rc = bio_erase(slot, (lba_t)end, header_blocks);

    if (rc != PB_OK) {
        LOG_ERR("Could not erase the execution slot's header (%i)", rc);
        return rc;
    }

    plat_wdog_kick();

    while (end > 0) {
        lba_t first = (lba_t)(end - (int64_t)unit);

        rc = bio_erase(slot, first, unit);

        if (rc != PB_OK) {
            LOG_ERR("Could not erase the execution slot at block %u (%i)", first, rc);
            return rc;
        }

        plat_wdog_kick();
        end = first;
    }

    return PB_OK;
}

static int write_parts(struct bpak_header *hdr, bio_dev_t source, bio_dev_t slot, uintptr_t base)
{
    size_t slot_bs = (size_t)bio_block_size(slot);
    int rc;

    bpak_foreach_part(hdr, p) {
        uint64_t addr;

        if (!p->id)
            break;

        rc = boot_image_load_addr(hdr, p->id, &addr);

        if (rc != PB_OK)
            return rc;

        uint64_t from = part_source_offset(hdr, p);
        size_t size = bpak_part_size(p);
        lba_t lba = (lba_t)((addr - base) / slot_bs);

        for (size_t offset = 0; offset < size;) {
            size_t n = MIN(CHUNK, size - offset);
            /* The last block whole, erased past the part's end: bio would
             * pad it with zeros */
            size_t padded = ((n + slot_bs - 1) / slot_bs) * slot_bs;

            rc = read_source(source, from + offset, n, install_buf);

            if (rc != PB_OK)
                return rc;

            memset(&install_buf[n], 0xff, padded - n);
            rc = bio_write(slot, lba + (lba_t)(offset / slot_bs), padded, install_buf);

            if (rc != PB_OK) {
                LOG_ERR("Could not write part 0x%x into the execution slot (%i)", p->id, rc);
                return rc;
            }

            plat_wdog_kick();
            offset += n;
        }
    }

    return PB_OK;
}

int boot_install_copy(struct bpak_header *hdr, bio_dev_t source, bio_dev_t slot, uintptr_t base)
{
    int64_t blocks = bio_get_no_of_blocks(slot);
    size_t slot_bs = (size_t)bio_block_size(slot);
    uint32_t start = plat_get_us_tick();
    uint32_t erased;
    int rc;

    LOG_INFO("Installing into the execution slot");

    rc = erase_slot(slot);

    if (rc != PB_OK)
        return rc;

    erased = plat_get_us_tick();
    rc = write_parts(hdr, source, slot, base);

    if (rc != PB_OK)
        return rc;

    /* Last, into erased flash: until now the slot matched no candidate */
    rc = read_source_header(source, install_buf);

    if (rc != PB_OK)
        return rc;

    rc = bio_write(
        slot, (lba_t)(blocks - (int64_t)(HEADER_SIZE / slot_bs)), HEADER_SIZE, install_buf);

    if (rc != PB_OK) {
        LOG_ERR("Could not write the header into the execution slot (%i)", rc);
        return rc;
    }

    plat_wdog_kick();
    LOG_INFO("Installed: erase %" PRIu32 " ms, write %" PRIu32 " ms",
             (erased - start) / 1000,
             (plat_get_us_tick() - erased) / 1000);
    return PB_OK;
}

#endif /* CONFIG_BOOT_INSTALL */
