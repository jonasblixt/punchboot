#
# Punch BOOT
#
# Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
#
# SPDX-License-Identifier: BSD-3-Clause
#
ifdef CONFIG_PLAT_MCXN

# pb's buffers (platform.md 5.1): RAMA to RAMC's first half, below the
# ROM's load window (link.lds). They are used once pb runs, when the ROM is
# done with that RAM. The board's makefile.mk, read before this one, may
# put them elsewhere
PB_BUFFERS_BASE ?= 0x30000000
PB_BUFFERS_SIZE ?= 0x18000

# The SRAM's end, by the part's RAM (CONFIG_MCXN_RAM_*), for link.lds
ldflags-y += --defsym=MCXN_SRAM_END=$(CONFIG_MCXN_SRAM_END)
ldflags-y += -Tsrc/plat/mcxn/link.lds

src-y += src/plat/mcxn/plat.c
src-y += src/plat/mcxn/rom_log.c
src-y += src/plat/mcxn/ifr.c
src-y += src/plat/mcxn/ifr_rom.c

# The image stage (platform.md 6.2, plat-mcxn.md). The ROM starts the image at
# the internal flash's offset 0 in place; pb runs from RAM. pb_mcxn.bin is
# the load stub (stub.S), which copies pb.bin to PB_ENTRY and starts it,
# padded to MCXN_STUB_SIZE, then pb.bin. The inputs are set with ?=: the
# board's makefile.mk or the command line may give its own.
MCXN_STUB_BASE ?= 0x10000000
MCXN_STUB_SIZE ?= 0x400
MCXN_MKIMAGE ?= $(PYTHON) src/plat/mcxn/mkimage.py

.PHONY: mcxn_image

mcxn_image: $(BUILD_DIR)/pb.bin src/plat/mcxn/stub.S src/plat/mcxn/stub.lds
	@echo MKIMAGE $(BUILD_DIR)/pb_mcxn.bin
	$(Q)size=$$(( ($$(stat -c %s $(BUILD_DIR)/pb.bin) + 3) / 4 * 4 )); \
	$(CC) -mcpu=cortex-m33+nofp -mthumb -nostdlib -nostartfiles \
		-DSTUB_BASE=$(MCXN_STUB_BASE) -DSTUB_SIZE=$(MCXN_STUB_SIZE) \
		-DPB_ENTRY=$(PB_ENTRY) -DPB_BIN_SIZE=$$size \
		-Wl,-T,src/plat/mcxn/stub.lds -Wl,--defsym=STUB_BASE=$(MCXN_STUB_BASE) \
		-Wl,--build-id=none src/plat/mcxn/stub.S -o $(BUILD_DIR)/stub.elf
	$(Q)$(OBJCOPY) -O binary $(BUILD_DIR)/stub.elf $(BUILD_DIR)/stub.bin
	$(Q)$(MCXN_MKIMAGE) --stub-size $(MCXN_STUB_SIZE) $(BUILD_DIR)/stub.bin $(BUILD_DIR)/pb.bin \
		$(BUILD_DIR)/pb_mcxn.bin

image-$(CONFIG_MCXN_CREATE_IMAGE) += mcxn_image

ifdef CONFIG_MCXN_CREATE_IMAGE
FINAL_OUTPUT ?= $(BUILD_DIR)/pb_mcxn.bin
endif
endif
