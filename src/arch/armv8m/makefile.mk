#
# Punch BOOT
#
# Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
#
# SPDX-License-Identifier: BSD-3-Clause
#
ifdef CONFIG_ARCH_ARMV8M

ARCH_OUTPUT = elf32-littlearm
ARCH = arm

# The Cortex-M33 without its FPU: pb uses no floating point
ARCHFLAGS := -mcpu=cortex-m33+nofp -mfloat-abi=soft -mthumb

cflags-y += $(ARCHFLAGS)
cflags-y += -DAARCH32
cflags-y += -I src/arch/armv8m/include
cflags-y += -I include/libc/aarch32

ldflags-y += -Tsrc/arch/armv8m/link.lds
ldflags-y += -L${shell dirname "`$(CROSS_COMPILE)gcc $(ARCHFLAGS) --print-libgcc-file-name`"}
ldflags-y += --defsym=PB_SECTION_ALIGNMENT=32
# 4 byte pages, as on the ARMv7-M: the ELF isn't padded to ld's 64 KiB arm
# page, and its segments stay apart (F-396, F-418). pb.bin doesn't change
ldflags-y += -z max-page-size=4

LIBS += -lgcc

src-y += src/arch/armv8m/entry.c
src-y += src/arch/armv8m/arch.c
src-y += src/arch/armv8m/boot.c
src-y += src/arch/armv8m/cache.c

endif
