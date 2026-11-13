/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The generic handover (boot.md 5.4, D-106, boot/generic.h): pb's block in
 * the board's region, with pb's structure in it, and pb's registers. What
 * the next stage reads is boot/pb_handover.h.
 *
 * The block's base is 8-byte aligned, an entry starts at a multiple of 8,
 * and the size is a multiple of 8, the padding zero. The CRC-32 is zlib's
 * over the used bytes, with its own field as 0.
 */

#include <arch/arch.h>
#include <boot/generic.h>
#include <boot/image_helpers.h>
#include <boot/pb_handover.h>
#include <bpak/id.h>
#include <inttypes.h>
#include <pb/crc.h>
#include <pb/pb.h>
#include <string.h>

#if !defined(CONFIG_BOOT_GENERIC_REGION_BASE) || !defined(CONFIG_BOOT_GENERIC_REGION_SIZE)
#error "CONFIG_BOOT_GENERIC needs the block's region: CONFIG_BOOT_GENERIC_REGION_BASE and _SIZE"
#endif

/* The board's region, in 64 bits: nothing wraps where it is checked */
#define HO_BASE        ((uint64_t)CONFIG_BOOT_GENERIC_REGION_BASE)
#define HO_SIZE        ((uint64_t)CONFIG_BOOT_GENERIC_REGION_SIZE)

#define HO_ALIGN_UP(x) (((x) + (PB_HANDOVER_ALIGN - 1)) & ~(uint64_t)(PB_HANDOVER_ALIGN - 1))

/* The block has one entry: its header follows the block's, then its data */
#define HO_DATA_OFFSET (sizeof(struct pb_handover_header) + sizeof(struct pb_handover_entry))
/* The block with pb's structure: what the region holds at least */
#define HO_USED        (HO_DATA_OFFSET + HO_ALIGN_UP(sizeof(struct pb_handover_info)))

/* The block's rules for its memory (boot.md 5.4), and placement's for a
 * range (boot.md 4.3), on the board's two values */
_Static_assert(HO_BASE != 0 && HO_BASE % PB_HANDOVER_ALIGN == 0,
               "CONFIG_BOOT_GENERIC_REGION_BASE is 0 or not 8-byte aligned");
_Static_assert(HO_SIZE % PB_HANDOVER_ALIGN == 0,
               "CONFIG_BOOT_GENERIC_REGION_SIZE is not a multiple of 8");
_Static_assert(HO_SIZE >= HO_USED,
               "CONFIG_BOOT_GENERIC_REGION_SIZE has no room for struct pb_handover_info");
_Static_assert(HO_SIZE <= UINT32_MAX && HO_BASE <= UINTPTR_MAX &&
                   HO_SIZE - 1 <= UINTPTR_MAX - HO_BASE,
               "The region of the generic handover wraps or is above what the arch can address");

/* pb's structure has room for this build's version (boot.md 5.4). That the
 * keystore's keys fit it is checked where the keystore is made (Makefile) */
_Static_assert(sizeof(PB_VERSION) <= sizeof(((struct pb_handover_info *)0)->version),
               "PB_VERSION has no room in struct pb_handover_info");
_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "pb's block is little-endian");
/* pb's status is copied: the core's bits are the structure's (boot.md 5.6) */
_Static_assert(BOOT_INFO_STATUS_WATCHDOG_NOT_ARMED == PB_HANDOVER_STATUS_WATCHDOG_NOT_ARMED &&
                   BOOT_INFO_STATUS_BOARD_DEGRADED == PB_HANDOVER_STATUS_BOARD_DEGRADED,
               "pb's status has other bits in struct pb_handover_info");

/* The least of the entry's part that the hash covers. ARMv7-M: the jump reads
 * the initial stack pointer and the reset vector from it, the vector table's
 * first two words (D-028). ARMv7-A and ARMv8-A: the instruction at the entry
 * is half of that. One rule for all: a part with its padding is empty or 512
 * bytes and more */
#define ENTRY_MIN_SIZE 8

static const struct boot_handover_generic_config *cfg;

int boot_handover_generic_init(const struct boot_handover_generic_config *cfg_in)
{
    if (cfg_in == NULL || cfg_in->entry_bpak_id == 0)
        return -PB_ERR_PARAM;

    cfg = cfg_in;
    return PB_OK;
}

static int entry_address(struct bpak_header *hdr, uintptr_t *entry)
{
    struct bpak_part_header *part;
    uint64_t load_addr;

    if (bpak_get_part(hdr, cfg->entry_bpak_id, &part) != BPAK_OK) {
        LOG_ERR("Boot failed to find jump address");
        return -PB_ERR_BAD_META;
    }

    /* What the jump reads and runs there is in bytes the payload's hash
     * covers (security.md 4.1). bpak_part_size() is what was hashed at the
     * load address, the padding too; an empty part passes the hash with
     * nothing there (F-292) */
    if (bpak_part_size(part) < ENTRY_MIN_SIZE) {
        LOG_ERR("The entry's part %x is empty", part->id);
        return -PB_ERR_BAD_META;
    }

    /* The address the part was hashed at, loaded or in place */
    if (boot_image_load_addr(hdr, part->id, &load_addr) != PB_OK) {
        LOG_ERR("No pb-load-addr for part %x", part->id);
        return -PB_ERR_BAD_META;
    }

    *entry = (uintptr_t)load_addr;
    return PB_OK;
}

/*
 * The region is the handover's, and no part of the image is in it. A part
 * that was loaded can't be: the board's image data regions leave the region
 * out (boot.md 4.3). One that is booted in place is where its partition is
 * mapped, which the board says. Before the block is written, so that what
 * was hashed is what runs.
 */
static int parts_off_region(struct bpak_header *hdr)
{
    const uint64_t region_last = HO_BASE + (HO_SIZE - 1);
    uint64_t addr;

    bpak_foreach_part(hdr, p) {
        if (!p->id)
            break;

        if (boot_image_load_addr(hdr, p->id, &addr) != PB_OK)
            continue;

        uint64_t size = bpak_part_size(p);

        if (size == 0)
            continue;

        uint64_t last = addr + (size - 1);

        if (last < addr || (addr <= region_last && HO_BASE <= last)) {
            LOG_ERR("Part 0x%x is in the generic handover's region", p->id);
            return -PB_ERR_MEM;
        }
    }

    return PB_OK;
}

/* A string of pb's information in a field of pb's structure, which was
 * zeroed: NUL terminated. NULL: empty */
static int set_string(char *field, size_t field_size, const char *value, const char *name)
{
    size_t length;

    if (value == NULL)
        return PB_OK;

    length = strlen(value);

    if (length >= field_size) {
        LOG_ERR("%s doesn't fit pb's structure", name);
        return -PB_ERR_MEM;
    }

    memcpy(field, value, length);
    return PB_OK;
}

/* pb's structure: pb's information, each field as boot.md 5.6 has it */
static int set_info(const struct boot_info *info, struct pb_handover_info *h)
{
    int rc;

    memset(h, 0, sizeof(*h));

    switch (info->boot_mode) {
    case BOOT_POLICY_MODE_NORMAL:
        h->boot_mode = PB_HANDOVER_BOOT_MODE_NORMAL;
        break;
    case BOOT_POLICY_MODE_FALLBACK:
        h->boot_mode = PB_HANDOVER_BOOT_MODE_FALLBACK;
        break;
    case BOOT_POLICY_MODE_SPECULATIVE:
        h->boot_mode = PB_HANDOVER_BOOT_MODE_SPECULATIVE;
        break;
    default:
        LOG_ERR("A boot mode without a value (%i)", (int)info->boot_mode);
        return -PB_ERR_PARAM;
    }

    /* The build has no more keys than the structure has room for (Makefile);
     * a build that wasn't checked doesn't boot with them */
    if (info->no_of_available_keys > ARRAY_SIZE(h->available_keys)) {
        LOG_ERR("%zu keys don't fit pb's structure", info->no_of_available_keys);
        return -PB_ERR_MEM;
    }

    memcpy(h->device_uuid, info->device_uuid, sizeof(h->device_uuid));
    /* All zero: none, 'boot bpak' named no partition */
    memcpy(h->boot_partition_uuid, info->boot_partition_uuid, sizeof(h->boot_partition_uuid));

    /* "A", "B" or "?" from a policy that has systems (A/B), else empty */
    rc = set_string(h->system_name, sizeof(h->system_name), info->system_name, "The system's name");

    if (rc != PB_OK)
        return rc;

    h->slc = info->slc;
    h->active_key = info->active_key;
    h->no_of_available_keys = (uint32_t)info->no_of_available_keys;

    for (size_t i = 0; i < info->no_of_available_keys; i++)
        h->available_keys[i] = info->available_keys[i];

    h->status = info->status;

    return set_string(h->version, sizeof(h->version), info->version, "pb's version");
}

int boot_handover_generic_prepare(struct bpak_header *hdr,
                                  const struct boot_info *info,
                                  struct boot_handover_entry *next)
{
    struct pb_handover_header *ho = (struct pb_handover_header *)(uintptr_t)HO_BASE;
    struct pb_handover_entry *e = (struct pb_handover_entry *)(ho + 1);
    struct pb_handover_info *data = (struct pb_handover_info *)(e + 1);
    const size_t used = (size_t)HO_USED;
    uintptr_t entry;
    int rc;

    if (cfg == NULL)
        return -PB_ERR_STATE;

    rc = parts_off_region(hdr);

    if (rc != PB_OK)
        return rc;

    /* What an earlier candidate left there is no block while this one's is
     * written, and none when it fails */
    memset(ho, 0, sizeof(*ho));

    rc = entry_address(hdr, &entry);

    if (rc != PB_OK)
        return rc;

    rc = set_info(info, data);

    if (rc != PB_OK)
        return rc;

    /* The block ends at a multiple of 8, with the padding after the
     * entry's data, which the CRC covers too */
    memset((uint8_t *)(data + 1), 0, used - (HO_DATA_OFFSET + sizeof(*data)));

    e->tag = PB_HANDOVER_TAG_INFO;
    e->hdr_size = sizeof(*e);
    e->size = sizeof(*data);

    ho->magic = PB_HANDOVER_MAGIC;
    ho->version = PB_HANDOVER_VERSION;
    ho->hdr_size = sizeof(*ho);
    ho->size = (uint32_t)used;
    /* zlib's CRC-32, as GPT's (gpt.c), with its own field as 0 */
    ho->crc32 = 0;
    ho->crc32 = crc32(~0U, (const uint8_t *)ho, (uint32_t)used) ^ ~0U;

    /* The next stage reads it with the cache off */
    arch_clean_cache_range((uintptr_t)ho, used);

    next->entry = entry;
    next->dt = 0;

    /* pb's registers, the same on every arch (boot.md 5.4) */
    next->arg[0] = (uintptr_t)ho;
    next->arg[1] = PB_HANDOVER_MAGIC;
    next->arg[2] = 0;
    next->arg[3] = 0;

    LOG_INFO("Boot entry: 0x%" PRIxPTR, next->entry);
    LOG_DBG("pb's block at 0x%" PRIxPTR ", %zu bytes", (uintptr_t)ho, used);

    return PB_OK;
}

static int handover_init(const void *config)
{
    return boot_handover_generic_init(config);
}

const struct boot_handover_ops boot_handover_generic_ops = {
    .init = handover_init,
    .prepare = boot_handover_generic_prepare,
};
