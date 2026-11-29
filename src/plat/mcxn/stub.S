/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The MCX N's load stub (plat-mcxn.md): the image at the internal flash's
 * offset 0, which the ROM starts in place. The ROM copies an image to RAM
 * only without secure boot, a plain or CRC image (MCX N RM Rev. 7, Figure
 * 83); a signed image it runs in place only. pb runs from RAM
 * (src/link.lds), so the stub copies pb.bin, which follows it in the
 * flash, to PB_ENTRY and starts it as arch_jump() starts an image: VTOR,
 * MSP and the reset handler from its vector table. Interrupts stay as the
 * ROM left them, masked by nothing pb enabled.
 *
 * First it turns off the ECC of RAMB and RAMX, which is on out of reset and
 * takes a RAM block for its bits (plat-mcxn.md 5): RAMH with 512 KB of RAM,
 * RAME1 with 352 KB. pb may then be anywhere in the SRAM, that block too.
 * RAMA's ECC, which takes no RAM, stays on.
 *
 * Built by the platform's image stage (makefile.mk) with STUB_BASE, the
 * flash address the ROM starts it at, STUB_SIZE, where pb.bin starts after
 * it, PB_ENTRY and PB_BIN_SIZE (a multiple of 4).
 *
 * The ROM's image header is in the vector table's reserved words (RM Table
 * 228): the image's length, its type (plain, in place) and 0s. mkimage.py
 * checks them.
 */

.syntax unified
.thumb

.section .stub_vectors, "a"
.global stub_vectors
stub_vectors:
    .word PB_ENTRY            /* SP: below pb, unused by the stub */
    .word stub_reset + 1
    .rept 6
    .word stub_fault + 1      /* NMI to SecureFault */
    .endr
    .word STUB_SIZE + PB_BIN_SIZE /* 0x20: image length */
    .word 0                   /* 0x24: image type, plain */
    .word 0                   /* 0x28: no CRC, no extended header */
    .word stub_fault + 1      /* SVCall */
    .word stub_fault + 1      /* DebugMonitor */
    .word 0                   /* 0x34: execution address, 0: in place */
    .word stub_fault + 1      /* PendSV */
    .word stub_fault + 1      /* SysTick */

.text
.thumb_func
stub_reset:
    ldr     r0, =0x50000e44       /* SYSCON ECC_ENABLE_CTRL (RM 17.4.1.128) */
    movs    r1, #1                /* RAMA's ECC alone */
    str     r1, [r0]

    ldr     r0, =STUB_BASE + STUB_SIZE
    ldr     r1, =PB_ENTRY
    ldr     r2, =PB_BIN_SIZE
1:
    ldr     r3, [r0], #4
    str     r3, [r1], #4
    subs    r2, r2, #4
    bne     1b

    ldr     r0, =PB_ENTRY
    ldr     r1, =0xe000ed08       /* VTOR */
    str     r0, [r1]
    ldr     r1, [r0]              /* pb's initial stack pointer */
    ldr     r2, [r0, #4]          /* pb's reset handler */
    dsb
    isb
    msr     msp, r1
    bx      r2

.thumb_func
stub_fault:
    b       stub_fault

.ltorg
