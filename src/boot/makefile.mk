src-y  += src/boot/boot.c
src-y  += src/boot/policy.c
src-$(CONFIG_BOOT_POLICY_FIXED) += src/boot/policy_fixed.c
src-$(CONFIG_BOOT_POLICY_CHAIN) += src/boot/policy_chain.c
src-$(CONFIG_BOOT_POLICY_AB) += src/boot/ab_state.c
src-$(CONFIG_BOOT_POLICY_AB) += src/boot/pbstate.c
src-$(CONFIG_BOOT_POLICY_AB) += src/boot/pbstate_core.c
src-y  += src/boot/image_helpers.c
src-$(CONFIG_BOOT_LINUX) += src/boot/image.c
src-$(CONFIG_BOOT_ATF) += src/boot/atf.c
src-$(CONFIG_BOOT_OPTEE) += src/boot/optee.c
asm-$(CONFIG_BOOT_OPTEE) += src/boot/optee_a32.S
src-$(CONFIG_BOOT_DTB) += src/boot/dtb.c
src-$(CONFIG_BOOT_GENERIC) += src/boot/generic.c

# The generic handover's region reaches the linker too (platform.md 5.1),
# which keeps pb and its buffers off it (generic.lds)
ifdef CONFIG_BOOT_GENERIC
ldflags-y += --defsym=BOOT_GENERIC_REGION_BASE=$(CONFIG_BOOT_GENERIC_REGION_BASE)
ldflags-y += --defsym=BOOT_GENERIC_REGION_SIZE=$(CONFIG_BOOT_GENERIC_REGION_SIZE)
ldflags-y += -Tsrc/boot/generic.lds
endif
src-$(CONFIG_BOOT_LINUX_RAMOOPS) += src/boot/linux_ramoops.c
