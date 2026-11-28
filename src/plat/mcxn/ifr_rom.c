/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The hardware under the MCX N's life cycle and configuration (ifr.c,
 * plat-mcxn.md 4.1): the pages read through the memory map, written by the
 * ROM's flash driver, and SYSCON's LC_STATE.
 *
 * The ROM's API table and its flash driver as NXP's SDK has them
 * (MCXN947, drivers/romapi/flash/src/fsl_flash.c: bootloader_tree_t,
 * flash_driver_interface_t, flash_config_t); the table at 0x1303_FC00
 * (SRM 6.2.1). The slots pb doesn't call are kept as placeholders, so that
 * the offsets are the ROM's.
 */

#include <arch/arch.h>
#include <pb/mmio.h>
#include <pb/pb.h>
#include <plat/mcxn/ifr.h>
#include <plat/mcxn/mcxn.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* kStatus_Success */
#define ROM_OK 0

struct rom_ffr_config {
    uint32_t ffr_block_base;
    uint32_t ffr_total_size;
    uint32_t ffr_page_size;
    uint32_t sector_size;
    uint32_t cfpa_page_version;
    uint32_t cfpa_page_offset;
};

struct rom_flash_config {
    uint32_t pflash_block_base;
    uint32_t pflash_total_size;
    uint32_t pflash_block_count;
    uint32_t pflash_page_size;
    uint32_t pflash_sector_size;
    struct rom_ffr_config ffr;
    uint32_t reserved0[5];
    uint32_t *nboot_ctx;
    bool use_ahb_read;
};

struct rom_flash_driver {
    uint32_t version;
    int32_t (*flash_init)(struct rom_flash_config *config);
    const void *flash_erase;
    const void *flash_program;
    const void *flash_verify_erase;
    const void *flash_verify_program;
    const void *flash_get_property;
    const uint32_t reserved0[3];
    int32_t (*ffr_init)(struct rom_flash_config *config);
    const void *ffr_lock;
    int32_t (*ffr_cust_factory_page_write)(struct rom_flash_config *config,
                                           uint8_t *page_data,
                                           bool seal_part);
    const void *ffr_get_uuid;
    const void *ffr_get_customer_data;
    const void *ffr_cust_keystore_write;
    const uint32_t reserved1;
    const uint32_t reserved2;
    int32_t (*ffr_infield_page_write)(struct rom_flash_config *config,
                                      uint8_t *page_data,
                                      uint32_t valid_len);
    /* ffr_get_customer_infield_data, flash_read and the rest: not called */
};

struct rom_tree {
    const void *run_bootloader;
    uint32_t version;
    const char *copyright;
    const uint32_t reserved0;
    const struct rom_flash_driver *flash_driver;
    /* The other drivers: not called */
};

_Static_assert(offsetof(struct rom_tree, flash_driver) == 0x10, "the ROM's API table");
_Static_assert(offsetof(struct rom_flash_driver, ffr_init) == 0x28, "the ROM's flash driver");
_Static_assert(offsetof(struct rom_flash_driver, ffr_cust_factory_page_write) == 0x30,
               "the ROM's flash driver");
_Static_assert(offsetof(struct rom_flash_driver, ffr_infield_page_write) == 0x48,
               "the ROM's flash driver");
_Static_assert(sizeof(struct rom_flash_config) == 72, "flash_config_t");

#define ROM                    ((const struct rom_tree *)MCXN_ROM_API_TREE)

/*
 * The ROM's flash driver runs on pb's stack and documents no size for it.
 * `slc configure` from command mode took 9144 bytes of it (PoEtato board 1,
 * 2026-11-28, the stack painted over SWD); with a 4 KiB stack the first
 * call overran MSPLIM, a STKOF UsageFault (plat-mcxn.md 4.1)
 */
#define MCXN_ROM_STACK_KiB_MIN 12
_Static_assert(CONFIG_STACK_SIZE_KiB >= MCXN_ROM_STACK_KiB_MIN,
               "The ROM's flash driver needs a stack of 12 KiB or more (plat-mcxn.md 4.1)");

static struct rom_flash_config config;
static bool ready;
/* The ROM takes the page through a pointer it doesn't declare const */
static uint32_t buf[MCXN_IFR_PAGE_WORDS];

static const uintptr_t page_base[] = {
    [MCXN_IFR_CMPA] = MCXN_CMPA,
    [MCXN_IFR_CFPA_PING] = MCXN_CFPA_PING,
    [MCXN_IFR_CFPA_PONG] = MCXN_CFPA_PONG,
};

static void read_page(enum mcxn_ifr_page page, uint32_t words[MCXN_IFR_PAGE_WORDS])
{
    for (unsigned int n = 0; n < MCXN_IFR_PAGE_WORDS; n++)
        words[n] = mmio_read_32(page_base[page] + 4 * n);
}

/* flash_init and ffr_init once, before the first write (SRM 6.2.2). FRO_12M
 * to the flash first: its program and erase run on it (mcxn_flash_init) */
static int rom_ready(void)
{
    int32_t rc;

    if (ready)
        return PB_OK;

    mmio_setbits_32(MCXN_SYSCON_CLOCK_CTRL, MCXN_CLOCK_CTRL_FRO12MHZ_ENA);
    memset(&config, 0, sizeof(config));

    rc = ROM->flash_driver->flash_init(&config);
    if (rc != ROM_OK) {
        LOG_ERR("The ROM's flash_init: %i", (int)rc);
        return -PB_ERR_IO;
    }
    rc = ROM->flash_driver->ffr_init(&config);
    if (rc != ROM_OK) {
        LOG_ERR("The ROM's ffr_init: %i", (int)rc);
        return -PB_ERR_IO;
    }

    LOG_DBG("ROM flash driver 0x%08x, CFPA page version %u",
            ROM->flash_driver->version,
            config.ffr.cfpa_page_version);
    ready = true;
    return PB_OK;
}

static int write_cmpa(const uint32_t words[MCXN_IFR_PAGE_WORDS])
{
    int rc = rom_ready();
    int32_t status;

    if (rc != PB_OK)
        return rc;

    memcpy(buf, words, sizeof(buf));
    /* In Develop: not sealed, the CMAC 0 (RM 8.5) */
    status = ROM->flash_driver->ffr_cust_factory_page_write(&config, (uint8_t *)buf, false);
    mcxn_flash_caches_clear();

    if (status != ROM_OK) {
        LOG_ERR("The ROM's ffr_cust_factory_page_write: %i", (int)status);
        return -PB_ERR_IO;
    }
    return PB_OK;
}

static int write_cfpa(const uint32_t words[MCXN_IFR_PAGE_WORDS])
{
    int rc = rom_ready();
    int32_t status;

    if (rc != PB_OK)
        return rc;

    memcpy(buf, words, sizeof(buf));
    status = ROM->flash_driver->ffr_infield_page_write(&config, (uint8_t *)buf, sizeof(buf));
    mcxn_flash_caches_clear();

    if (status != ROM_OK) {
        LOG_ERR("The ROM's ffr_infield_page_write: %i", (int)status);
        return -PB_ERR_IO;
    }
    return PB_OK;
}

static uint32_t read_lc_state(void)
{
    return mmio_read_32(MCXN_SYSCON_ELS_OTP_LC_STATE);
}

static uint32_t read_lc_state_dp(void)
{
    return mmio_read_32(MCXN_SYSCON_ELS_OTP_LC_STATE_DP);
}

void mcxn_rom_run_bootloader(uint32_t arg)
{
    /* In RAM: the ROM reads it once it has the flash */
    static uint32_t word;
    void (*run)(void *) = (void (*)(void *))(uintptr_t)ROM->run_bootloader;

    word = arg;
    ARM_DSB();
    ARM_ISB();
    run(&word);
}

const struct mcxn_ifr_io mcxn_ifr_rom_io = {
    .read_page = read_page,
    .write_cmpa = write_cmpa,
    .write_cfpa = write_cfpa,
    .read_lc_state = read_lc_state,
    .read_lc_state_dp = read_lc_state_dp,
};
