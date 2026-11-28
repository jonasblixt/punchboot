#
# Punch BOOT
#
# Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
#
# SPDX-License-Identifier: BSD-3-Clause
#
ifdef CONFIG_PLAT_MCXN

# pb runs in place (platform.md 5.1, plat-mcxn.md 2): PB_ENTRY and PB_SIZE
# are its place in the internal flash, and the board gives the RAM for its
# data, PB_RAM_BASE and _SIZE, in its makefile.mk too.
#
# pb's buffers: RAMA to RAMC's first half, used once pb runs, when the ROM
# is done with that RAM. The board's makefile.mk, read before this one, may
# put them elsewhere
PB_BUFFERS_BASE ?= 0x30000000
PB_BUFFERS_SIZE ?= 0x18000

ifneq ($(filter-out menuconfig olddefconfig clean,$(or $(MAKECMDGOALS),all)),)
$(foreach v,PB_RAM_BASE PB_RAM_SIZE,$(if $(strip $($(v))),,\
    $(error $(v) is not set: the board's makefile.mk gives the RAM of pb's data (plat-mcxn.md 5))))
endif

# The SRAM's end, by the part's RAM (CONFIG_MCXN_RAM_*), for link.lds
ldflags-y += --defsym=MCXN_SRAM_END=$(CONFIG_MCXN_SRAM_END)
ldflags-y += --defsym=PB_RAM_BASE=$(PB_RAM_BASE) --defsym=PB_RAM_SIZE=$(PB_RAM_SIZE)
ldflags-y += -Tsrc/plat/mcxn/link.lds

src-y += src/plat/mcxn/plat.c
src-y += src/plat/mcxn/rom_log.c
src-y += src/plat/mcxn/ifr.c
src-y += src/plat/mcxn/ifr_rom.c

# The image stage (platform.md 6.2, plat-mcxn.md 6). pb.bin is the image the
# ROM starts in place at the internal flash's offset 0; pb_mcxn.bin is it
# with the ROM's header in the vector table's reserved words. MCXN_MKIMAGE
# is set with ?=: the board's makefile.mk or the command line may give its
# own.
MCXN_MKIMAGE ?= $(PYTHON) src/plat/mcxn/mkimage.py

.PHONY: mcxn_image

mcxn_image: $(BUILD_DIR)/pb.bin src/plat/mcxn/mkimage.py
	@echo MKIMAGE $(BUILD_DIR)/pb_mcxn.bin
	$(Q)$(MCXN_MKIMAGE) $(BUILD_DIR)/pb.bin $(BUILD_DIR)/pb_mcxn.bin

image-$(CONFIG_MCXN_CREATE_IMAGE) += mcxn_image

ifdef CONFIG_MCXN_CREATE_IMAGE
FINAL_OUTPUT ?= $(BUILD_DIR)/pb_mcxn.bin
endif
endif
