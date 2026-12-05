/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef INCLUDE_BOOT_GENERIC_H
#define INCLUDE_BOOT_GENERIC_H

#include <boot/handover.h>
#include <bpak/bpak.h>
#include <pb/utils_def.h>

/**
 * The generic handover (boot.md 5.4, D-106): pb's own block. For a next
 * stage that takes no device tree: an RTOS, an application, a hypervisor,
 * on any arch pb runs on. What the next stage reads is in
 * boot/pb_handover.h: the registers, the block and pb's structure in it.
 * A next stage that takes a device tree uses the image handover
 * (boot/image.h).
 *
 * The entry is the load address (pb-load-addr) of the part 'entry_bpak_id',
 * the address pb hashed the part at: where pb loaded it, or in place (the
 * boot partition has STATIC_PART_FLAG_IN_PLACE in the board's static
 * partition table) its address in the map. The part starts with the entry:
 * the image's vector table on ARMv7-M, its first instruction on ARMv7-A and
 * ARMv8-A.
 *
 * The block is in the board's region, CONFIG_BOOT_GENERIC_REGION_BASE and
 * CONFIG_BOOT_GENERIC_REGION_SIZE: memory that works after plat_init(), is
 * no image data region's and none of pb's, with a base that is 8-byte
 * aligned and a size that is a multiple of 8. It is part of the board's
 * interface to image authors: the image's memory map keeps it free until
 * the next stage has read or moved the block.
 *
 * The image starts as every next stage does (include/pb/arch.h): the MMU
 * (MPU) and the D-cache off, the I-cache invalidated, interrupts masked, at
 * the exception level pb runs at (EL3 on the i.MX8M and i.MX8X). On ARMv7-M
 * VTOR is its vector table and MSP and PSP its initial stack pointer.
 * Delivered directly, or through TF-A as BL33's entry point (boot/atf.h).
 */
struct boot_handover_generic_config {
    bpak_id_t entry_bpak_id; /*!< The part that starts with the entry */
};

int boot_handover_generic_init(const struct boot_handover_generic_config *cfg);
int boot_handover_generic_prepare(struct bpak_header *hdr,
                                  const struct boot_info *info,
                                  struct boot_handover_entry *next);

extern const struct boot_handover_ops boot_handover_generic_ops;

/**
 * A board's handover (board.boot_handover): the generic handover, with
 * '_config', a const struct boot_handover_generic_config *.
 */
#define BOOT_HANDOVER_GENERIC(_config)                                           \
    {                                                                            \
        .ops = &boot_handover_generic_ops,                                       \
        .config = PB_CONFIG(_config, const struct boot_handover_generic_config), \
    }

#endif /* INCLUDE_BOOT_GENERIC_H */
