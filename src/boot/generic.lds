/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The generic handover's region (boot.md 5.4, platform.md 5.1): the board's,
 * BOOT_GENERIC_REGION_BASE and BOOT_GENERIC_REGION_SIZE from its defconfig.
 * pb writes its block there before the jump, so neither pb's region nor its
 * buffers' may be in it: the regions as the platform's MEMORY has them,
 * with the room pb grows in. That the region is in memory that works after
 * plat_init() is the platform's to check, in its link.lds.
 */

ASSERT(BOOT_GENERIC_REGION_BASE + BOOT_GENERIC_REGION_SIZE <= ORIGIN(ram) ||
       BOOT_GENERIC_REGION_BASE >= ORIGIN(ram) + LENGTH(ram),
       "The generic handover's region (CONFIG_BOOT_GENERIC_REGION_BASE, _SIZE) overlaps pb")

ASSERT(BOOT_GENERIC_REGION_BASE + BOOT_GENERIC_REGION_SIZE <= ORIGIN(buffers) ||
       BOOT_GENERIC_REGION_BASE >= ORIGIN(buffers) + LENGTH(buffers),
       "The generic handover's region (CONFIG_BOOT_GENERIC_REGION_BASE, _SIZE) overlaps pb's buffers")
