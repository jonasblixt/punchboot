/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include <arch/arch.h>
#include <pb/arch.h>

/* No L1 D-cache: no line can be longer than PB_DMA_ALIGN (drivers.md 4.1) */
void arch_init(void)
{
}
