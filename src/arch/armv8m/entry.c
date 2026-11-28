/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include <arch/arch.h>
#include <pb/console.h>
#include <pb/mmio.h>
#include <pb/pb.h>
#include <string.h>

IMPORT_SYM(uintptr_t, _zero_region_start, zero_region_start);
IMPORT_SYM(uintptr_t, _zero_region_end, zero_region_end);
IMPORT_SYM(uintptr_t, _stack_start, stack_start);
IMPORT_SYM(uintptr_t, _stack_end, stack_end);
IMPORT_SYM(uintptr_t, _data_region_start, data_start);
IMPORT_SYM(uintptr_t, _data_region_end, data_end);
IMPORT_SYM(uintptr_t, _data_load_start, data_load_start);

static void armv8m_entry(void);
static void armv8m_default_handler(void);

/*
 * The 16 system exceptions (ARMv8-M ARM B3.30). pb enables no interrupt:
 * the table has no entry for one. The reserved entries are 0: a SoC's ROM
 * may read an image header there (the MCX N's at 0x20 to 0x34), which the
 * platform's image stage writes into pb.bin (platform.md 6.2).
 */
const uintptr_t init_vector[] __section(".vectors") = {
    stack_end,
    (uintptr_t)armv8m_entry,
    (uintptr_t)armv8m_default_handler, /* NMI */
    (uintptr_t)armv8m_default_handler, /* HardFault */
    (uintptr_t)armv8m_default_handler, /* MemManage */
    (uintptr_t)armv8m_default_handler, /* BusFault */
    (uintptr_t)armv8m_default_handler, /* UsageFault */
    (uintptr_t)armv8m_default_handler, /* SecureFault */
    0,
    0,
    0,
    (uintptr_t)armv8m_default_handler, /* SVCall */
    (uintptr_t)armv8m_default_handler, /* DebugMonitor */
    0,
    (uintptr_t)armv8m_default_handler, /* PendSV */
    (uintptr_t)armv8m_default_handler, /* SysTick */
};

static __section(".vector_handlers") void armv8m_default_handler(void)
{
    /* The exception may have hit in the middle of a RAM log only message */
    console_uart_mute(false);
    printf("%s", __func__);
    while (1)
        ;
}

static __section(".vector_handlers") void armv8m_entry(void)
{
    /* pb's exceptions to pb's handlers: the ROM's table may still be in
     * VTOR. The DSB so an exception after it takes the new table, the ISB
     * for what follows. The table's alignment is checked in the link
     * (link.lds) */
    mmio_write_32(ARMV8M_SCB_VTOR, (uint32_t)init_vector);
    ARM_DSB();
    ARM_ISB();

    /* The stack grows down towards .ro_data, the keys at its end (src/link.lds).
     * The ARMv8-M's stack limit makes a push below the stack's start a
     * UsageFault (STKOF), escalated to HardFault, before it rewrites
     * anything. arch_disable_mmu() clears it again */
    __asm__ volatile("msr msplim, %0" : : "r"(stack_start) : "memory");
    ARM_ISB();

    /* In place (src/link_inplace.lds) .data is loaded in the flash, after
     * the constants: copied to where it is linked. Where pb is loaded as
     * it is linked the two are the same */
    if (data_load_start != data_start)
        memcpy((void *)data_start, (const void *)data_load_start, data_end - data_start);

    /* Clear BSS */
    size_t bss_length = zero_region_end - zero_region_start;
    memset((void *)zero_region_start, 0, bss_length);

    main();
}
