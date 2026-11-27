/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The Cortex-M33 has no L1 caches. The range functions are barriers only:
 * what the CPU wrote is in memory once the write completed. A SoC's cache
 * in front of its flash or bus is the platform's (include/pb/arch.h).
 */

#include <arch/arch.h>
#include <pb/arch.h>
#include <pb/mmio.h>

void arch_clean_cache_range(uintptr_t start, size_t len)
{
    (void)start;
    (void)len;
    ARM_DSB();
}

void arch_invalidate_cache_range(uintptr_t start, size_t len)
{
    (void)start;
    (void)len;
    ARM_DSB();
}

void arch_clean_invalidate_cache_range(uintptr_t start, size_t len)
{
    (void)start;
    (void)len;
    ARM_DSB();
}

void arch_invalidate_icache(void)
{
    ARM_DSB();
    ARM_ISB();
}

/*
 * Hand over (include/pb/arch.h): interrupts masked, the MPU off, the stack
 * limits cleared. No D-cache: nothing of pb's is in a cache. The limit is
 * cleared while pb's stack is still in use, which only relaxes the check.
 */
void arch_disable_mmu(void)
{
    __asm__ volatile("cpsid i" : : : "memory");
    mmio_write_32(ARMV8M_MPU_CTRL, 0);
    __asm__ volatile("msr msplim, %0\n\t"
                     "msr psplim, %0"
                     :
                     : "r"(0)
                     : "memory");
    ARM_DSB();
    ARM_ISB();
}
