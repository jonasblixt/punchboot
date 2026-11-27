/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * ARMv8-M Mainline, pb in the Secure state. The Cortex-M33 has no L1
 * caches: a cache in front of the flash or the bus is the SoC's, and the
 * platform's to maintain.
 */

#ifndef INCLUDE_ARCH_ARMV8M_ARCH_H
#define INCLUDE_ARCH_ARMV8M_ARCH_H

#define ULONG_MAX 0xFFFFFFFFUL

#include <stddef.h>
#include <stdint.h>

#define arm_isb(n) __asm__ __volatile__("isb " #n : : : "memory")
#define arm_dsb(n) __asm__ __volatile__("dsb " #n : : : "memory")
#define arm_dmb(n) __asm__ __volatile__("dmb " #n : : : "memory")

#define ARM_DSB()  arm_dsb(15)
#define ARM_ISB()  arm_isb(15)
#define ARM_DMB()  arm_dmb(15)

#include <pb/arch.h>

/* The system control block, the Secure state's (ARMv8-M ARM D1.2) */
#define ARMV8M_SCB_VTOR          0xe000ed08 /* Vector table offset */
#define ARMV8M_SCB_AIRCR         0xe000ed0c /* Application interrupt and reset control */
#define ARMV8M_AIRCR_VECTKEY     (0x05fau << 16)
#define ARMV8M_AIRCR_SYSRESETREQ (1u << 2)
/* The MPU (PMSAv8): pb doesn't use it, it hands it over off */
#define ARMV8M_MPU_CTRL          0xe000ed94

#endif
