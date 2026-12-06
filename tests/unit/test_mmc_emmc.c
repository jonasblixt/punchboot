/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * mmc_core against the e.MMC model (models/emmc_model.h), through a fake
 * HAL that behaves like a correct controller (models/hal_model.h).
 *
 * Every test fails on a JESD84-B51 violation, see models/bench.h.
 */

#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include <cmocka.h>

#include <drivers/mmc/mmc_core.h>
#include <pb/bio.h>
#include <pb/dma.h>
#include <pb/pb.h>
#include <stdlib.h>
#include <string.h>

/* A test of an open bug, it runs once the finding is fixed (testing.md) */
#define SKIP_OPEN(finding)                             \
    do {                                               \
        print_message("Skipped, open: %s\n", finding); \
        skip();                                        \
    } while (0)

#include "conformance/bio_conformance.h"
#include "models/bench.h"
#include "models/emmc_model.h"
#include "models/hal_model.h"

#define CHUNK_BYTES (16 * 1024)

#define UU_BOOT0 \
    (const unsigned char *)"\x9e\xef\x75\x44\xbf\x68\x4b\xf7\x86\x78\xda\x11\x7c\xbc\xcb\xa8"
#define UU_BOOT1 \
    (const unsigned char *)"\x4e\xe3\x16\x90\x0c\x9b\x4d\x56\xa6\xa6\xe6\xd6\xec\xfd\x4d\x54"
#define UU_USER \
    (const unsigned char *)"\x1a\xad\x85\xa9\x75\xcd\x42\x6d\x8d\xc4\xe9\xbd\xfe\xeb\x68\x75"
#define UU_RPMB \
    (const unsigned char *)"\x8d\x75\xd8\xb9\xb1\x69\x4d\xe6\xbe\xe0\x48\xab\xdc\x95\xc4\x08"

/* Table 68 */
#define ST_ERROR BIT(19)

static struct emmc_model_config card_cfg;
static struct mmc_device_config dev_cfg;
static struct bus_card *card;
static struct mmc_device *mmc;

static int setup(void **state)
{
    (void)state;

    bench_reset();
    bio_reset();
    mmc_reset();
    emmc_model_default_config(&card_cfg);
    hal_model_set_window(0, 127);
    hal_model_set_gap(1, 0);

    dev_cfg = (struct mmc_device_config){
        .mode = MMC_BUS_MODE_HS200,
        .width = MMC_BUS_WIDTH_8BIT,
        .boot_mode = EXT_CSD_BOOT_DDR | EXT_CSD_BOOT_BUS_WIDTH_8,
        .boot0_uu = UU_BOOT0,
        .boot1_uu = UU_BOOT1,
        .user_uu = UU_USER,
        .rpmb_uu = UU_RPMB,
    };
    return 0;
}

static int teardown(void **state)
{
    (void)state;
    emmc_model_free();
    return 0;
}

static int init(void)
{
    card = emmc_model_init(&card_cfg);
    return mmc_init(hal_model_init(card, CHUNK_BYTES), &dev_cfg, &mmc);
}

static bio_dev_t part(const unsigned char *uu)
{
    bio_dev_t d = bio_get_part_by_uu(uu);

    assert_true(d >= 0);
    return d;
}

static unsigned int devices(void)
{
    unsigned int n = 0;

    for (bio_dev_t d = 0; d < CONFIG_BIO_MAX_DEVS; d++)
        n += bio_valid(d) ? 1 : 0;
    return n;
}

static void fill(uint8_t *buf, size_t len, unsigned int seed)
{
    for (size_t i = 0; i < len; i++)
        buf[i] = (uint8_t)(i * 7 + seed + (i >> 9));
}

/* The model's HAL, of which the n-th call (a request, a clock, a width or a
 * tap) fails, counted from 1; 0 fails none and counts them */
static struct mmc_hal faulty_hal;
static const struct mmc_hal *model_hal;
static unsigned int hal_calls;
static unsigned int hal_fail_at;

static bool hal_fault(void)
{
    return ++hal_calls == hal_fail_at;
}

static int faulty_request(void *priv, struct mmc_cmd *cmd)
{
    return hal_fault() ? -PB_ERR_IO : model_hal->request(priv, cmd);
}

static int faulty_clock(void *priv, unsigned int clk_hz)
{
    return hal_fault() ? -PB_ERR_IO : model_hal->set_bus_clock(priv, clk_hz);
}

static int faulty_width(void *priv, enum mmc_bus_width width)
{
    return hal_fault() ? -PB_ERR_IO : model_hal->set_bus_width(priv, width);
}

static int faulty_tap(void *priv, unsigned int tap)
{
    return hal_fault() ? -PB_ERR_IO : model_hal->set_delay_tap(priv, tap);
}

static int init_failing_at(unsigned int n)
{
    bio_reset();
    mmc_reset();
    emmc_model_free();
    card = emmc_model_init(&card_cfg);
    model_hal = hal_model_init(card, CHUNK_BYTES);
    faulty_hal = *model_hal;
    faulty_hal.request = faulty_request;
    faulty_hal.set_bus_clock = faulty_clock;
    faulty_hal.set_bus_width = faulty_width;
    if (model_hal->set_delay_tap != NULL)
        faulty_hal.set_delay_tap = faulty_tap;
    hal_calls = 0;
    hal_fail_at = n;
    return mmc_init(&faulty_hal, &dev_cfg, &mmc);
}

/* drivers.md 2.1: whichever step of the init fails (HS200, its tuning and
 * the partitions), the init fails and registers no device, or it gets over
 * the step and the user area reads what was written; no rule of the card's
 * is broken on the way */
static void test_each_step_of_the_init_fails(void **state)
{
    static uint8_t out[4096];
    static uint8_t in[sizeof(out)] __aligned(PB_DMA_ALIGN);
    unsigned int steps;
    unsigned int failed = 0;
    (void)state;

    assert_int_equal(init_failing_at(0), PB_OK);
    steps = hal_calls;
    assert_true(steps > 10);
    fill(out, sizeof(out), 5);

    for (unsigned int n = 1; n <= steps; n++) {
        int rc = init_failing_at(n);

        if (rc != PB_OK) {
            assert_int_equal(devices(), 0);
            failed++;
        } else {
            assert_int_equal(bio_write(part(UU_USER), 8, sizeof(out), out), PB_OK);
            assert_int_equal(bio_read(part(UU_USER), 8, sizeof(in), in), PB_OK);
            assert_memory_equal(out, in, sizeof(in));
        }

        assert_bench_clean();
    }

    assert_true(failed > 0);
}

/* The block device conformance tests (bio.md 8) on the user area and on a
 * boot partition, the one device with a write_done, through mmc_core and the
 * card model: each ends without a violation. No erase (bio.md 3.3) */
static void conformance_after(void)
{
    assert_bench_clean();
}

/* A medium that fails half way through a write (bio.md 3.2): the card
 * answers every block after the first ones with a CRC error */
static void conformance_fail_writes(lba_t lba, size_t blocks)
{
    (void)lba;
    emmc_model_fail_writes_after((int)blocks, BUS_DATA_CRC);
}

static void conformance_fail_reads(void)
{
    emmc_model_fail_read(BUS_DATA_CRC);
}

static void conformance_fault_end(void)
{
    emmc_model_fail_writes_after(-1, BUS_DATA_OK);
    emmc_model_fail_read(BUS_DATA_OK);
}

static const struct bio_conformance_fault conformance_fault = {
    .fail_writes = conformance_fail_writes,
    .fail_reads = conformance_fail_reads,
    .end = conformance_fault_end,
};

static void conformance_device(const unsigned char *uu)
{
    assert_int_equal(init(), PB_OK);
    bio_conformance_dev = part(uu);
    bio_conformance_after = conformance_after;
    bio_conformance_erases = false;
    bio_conformance_fault = &conformance_fault;
}

static int conformance_setup(void **state)
{
    setup(state);
    conformance_device(UU_USER);
    return 0;
}

static int conformance_setup_boot(void **state)
{
    setup(state);
    conformance_device(UU_BOOT1);
    return 0;
}

static void test_hs200(void **state)
{
    (void)state;

    assert_int_equal(init(), PB_OK);
    assert_bench_clean();
    assert_int_equal(emmc_model_ext_csd()[EXT_CSD_HS_TIMING], 2);
    assert_int_equal(emmc_model_ext_csd()[EXT_CSD_BUS_WIDTH], 2);
    assert_int_equal(hal_model_bus()->clk_hz, 200000000);
    assert_int_equal(emmc_model_state(), EMMC_TRAN);
}

static void test_ddr52(void **state)
{
    (void)state;

    dev_cfg.mode = MMC_BUS_MODE_DDR52;
    dev_cfg.width = MMC_BUS_WIDTH_8BIT_DDR;

    assert_int_equal(init(), PB_OK);
    assert_bench_clean();
    assert_int_equal(emmc_model_ext_csd()[EXT_CSD_HS_TIMING], 1);
    assert_int_equal(emmc_model_ext_csd()[EXT_CSD_BUS_WIDTH], 6);
    assert_true(hal_model_bus()->ddr);
}

static void test_ddr52_4bit(void **state)
{
    (void)state;

    dev_cfg.mode = MMC_BUS_MODE_DDR52;
    dev_cfg.width = MMC_BUS_WIDTH_4BIT_DDR;

    assert_int_equal(init(), PB_OK);
    assert_bench_clean();
    assert_int_equal(emmc_model_ext_csd()[EXT_CSD_BUS_WIDTH], 5);
}

/* HS200 tuning finds the middle of the taps that work, quickly */
static void test_tuning(void **state)
{
    (void)state;

    hal_model_set_window(16, 77);
    uint64_t t0 = bench_now_us();

    assert_int_equal(init(), PB_OK);
    assert_int_equal(hal_model_tap(), 46);
    assert_int_equal(emmc_model_cmd_count(MMC_CMD_SEND_TUNING_BLOCK_HS200), 128);
    assert_int_equal(emmc_model_ext_csd()[EXT_CSD_HS_TIMING], 2);
    print_message("Init with tuning: %llu us simulated\n",
                  (unsigned long long)(bench_now_us() - t0));
    assert_bench_clean();
}

/* A narrow window, not on a coarse step */
static void test_tuning_narrow(void **state)
{
    (void)state;

    hal_model_set_window(41, 43);
    assert_int_equal(init(), PB_OK);
    assert_int_equal(hal_model_tap(), 42);
    assert_bench_clean();
}

/* Narrow failing gaps, as on the imx8mpevk (taps 14-15 and 78-79) */
static void test_tuning_gap(void **state)
{
    (void)state;

    hal_model_set_window(16, 127);
    hal_model_set_gap(78, 79);
    assert_int_equal(init(), PB_OK);
    assert_int_equal(hal_model_tap(), 46);
    assert_bench_clean();
}

/* Two runs a tap apart in width, as on the imx8qxmek at 198 MHz (taps 0-34
 * and 38-73): the first, so the tap is the same on every boot (F-471) */
static void test_tuning_two_runs(void **state)
{
    (void)state;

    hal_model_set_window(0, 73);
    hal_model_set_gap(35, 37);
    assert_int_equal(init(), PB_OK);
    assert_int_equal(hal_model_tap(), 17);
    assert_bench_clean();
}

/* The imx8qxmek at 166 MHz (taps 0-34 and 38-79): the later run is wider,
 * not by half, and the first is kept. Tap 58 failed there (F-471) */
static void test_tuning_later_run_wider(void **state)
{
    (void)state;

    hal_model_set_window(0, 79);
    hal_model_set_gap(35, 37);
    assert_int_equal(init(), PB_OK);
    assert_int_equal(hal_model_tap(), 17);
    assert_bench_clean();
}

/* The first run is cut off at tap 0, as on the imx8mpevk (taps 0-13, then
 * 16-77): the later one is more than half again as wide and wins */
static void test_tuning_first_run_cut_off(void **state)
{
    (void)state;

    hal_model_set_window(0, 77);
    hal_model_set_gap(14, 15);
    assert_int_equal(init(), PB_OK);
    assert_int_equal(hal_model_tap(), 46);
    assert_bench_clean();
}

/* A first run narrower than a marginal board's gives way to any wider one */
static void test_tuning_first_run_marginal(void **state)
{
    (void)state;

    hal_model_set_window(0, 15);
    hal_model_set_gap(6, 7);
    assert_int_equal(init(), PB_OK);
    assert_int_equal(hal_model_tap(), 11);
    assert_bench_clean();
}

/* A window up to the last tap */
static void test_tuning_window_at_end(void **state)
{
    (void)state;

    hal_model_set_window(90, 127);
    assert_int_equal(init(), PB_OK);
    assert_int_equal(hal_model_tap(), 108);
    assert_bench_clean();
}

/* No tap works: high speed, the boot goes on */
static void test_tuning_fails(void **state)
{
    static uint8_t buf[4096] __aligned(PB_DMA_ALIGN);
    (void)state;

    hal_model_set_window(1, 0);
    assert_int_equal(init(), PB_OK);
    assert_int_equal(emmc_model_ext_csd()[EXT_CSD_HS_TIMING], 1);
    assert_int_equal(hal_model_bus()->clk_hz, 52000000);
    /* F-419: the switch back is sent at 52 MHz, where the tap doesn't
     * matter, not at 200 MHz on a tap that just failed */
    assert_int_equal(emmc_model_switch_clk_hz(EXT_CSD_HS_TIMING), 52000000);
    assert_int_equal(hal_model_tap(), 0); /* The board's */
    assert_int_equal(bio_read(part(UU_USER), 0, sizeof(buf), buf), PB_OK);
    assert_bench_clean();
}

/* HS400 with Enhanced Strobe needs no tuning, 6.6.2.3 */
static void test_hs400_enhanced_strobe(void **state)
{
    (void)state;

    dev_cfg.mode = MMC_BUS_MODE_HS400;
    dev_cfg.width = MMC_BUS_WIDTH_8BIT_DDR_STROBE;

    assert_int_equal(init(), PB_OK);
    assert_bench_clean();
    assert_int_equal(emmc_model_ext_csd()[EXT_CSD_HS_TIMING], 3);
    assert_int_equal(emmc_model_ext_csd()[EXT_CSD_BUS_WIDTH], 0x86);
}

/* F-116: a device without Enhanced Strobe (STROBE_SUPPORT 0, 7.4.67) gets
 * -PB_ERR_NOT_SUPPORTED before it is switched, where HS_TIMING was set to
 * HS and the BUS_WIDTH switch then failed */
static void test_hs400_es_not_supported(void **state)
{
    (void)state;

    dev_cfg.mode = MMC_BUS_MODE_HS400;
    dev_cfg.width = MMC_BUS_WIDTH_8BIT_DDR_STROBE;
    card_cfg.strobe_support = 0;

    assert_int_equal(init(), -PB_ERR_NOT_SUPPORTED);
    assert_int_equal(emmc_model_ext_csd()[EXT_CSD_HS_TIMING], 0);
    assert_int_equal(emmc_model_ext_csd()[EXT_CSD_BUS_WIDTH], 0);
    assert_bench_clean();
}

/* HS400 without Enhanced Strobe: tuned in HS200 first, 6.6.2.3 */
static void test_hs400(void **state)
{
    static uint8_t buf[4096] __aligned(PB_DMA_ALIGN);
    (void)state;

    dev_cfg.mode = MMC_BUS_MODE_HS400;
    dev_cfg.width = MMC_BUS_WIDTH_8BIT_DDR;

    assert_int_equal(init(), PB_OK);
    assert_bench_clean();
    assert_true(emmc_model_cmd_count(MMC_CMD_SEND_TUNING_BLOCK_HS200) > 0);
    assert_int_equal(emmc_model_ext_csd()[EXT_CSD_HS_TIMING], 3);
    assert_int_equal(emmc_model_ext_csd()[EXT_CSD_BUS_WIDTH], 6);
    assert_int_equal(hal_model_bus()->clk_hz, 200000000);
    assert_int_equal(bio_read(part(UU_USER), 0, sizeof(buf), buf), PB_OK);
    assert_bench_clean();
}

/* HS400's tuning fails: high speed on the 8 bit bus with the board's tap,
 * as HS200 does */
static void test_hs400_tuning_fails(void **state)
{
    static uint8_t buf[4096] __aligned(PB_DMA_ALIGN);
    (void)state;

    dev_cfg.mode = MMC_BUS_MODE_HS400;
    dev_cfg.width = MMC_BUS_WIDTH_8BIT_DDR;
    hal_model_set_window(1, 0);

    assert_int_equal(init(), PB_OK);
    assert_int_equal(emmc_model_ext_csd()[EXT_CSD_HS_TIMING], 1);
    assert_int_equal(emmc_model_ext_csd()[EXT_CSD_BUS_WIDTH], 2);
    assert_int_equal(hal_model_bus()->clk_hz, 52000000);
    assert_int_equal(emmc_model_switch_clk_hz(EXT_CSD_HS_TIMING), 52000000); /* F-419 */
    assert_int_equal(bio_read(part(UU_USER), 0, sizeof(buf), buf), PB_OK);
    assert_bench_clean();
}

/* F-419: HS400 is on the 8 bit DDR bus (6.6.2.3). A board that asks for it
 * on another width gets -PB_ERR_PARAM before the card is switched, where an
 * SDR width reached HS_TIMING 3 */
static void test_hs400_on_an_sdr_bus_is_refused(void **state)
{
    static const enum mmc_bus_width widths[] = {
        MMC_BUS_WIDTH_1BIT,
        MMC_BUS_WIDTH_4BIT,
        MMC_BUS_WIDTH_8BIT,
        MMC_BUS_WIDTH_4BIT_DDR,
    };

    (void)state;

    dev_cfg.mode = MMC_BUS_MODE_HS400;
    for (size_t i = 0; i < ARRAY_SIZE(widths); i++) {
        dev_cfg.width = widths[i];
        assert_int_equal(init(), -PB_ERR_PARAM);
        assert_int_equal(emmc_model_ext_csd()[EXT_CSD_HS_TIMING], 0);
        assert_int_equal(emmc_model_ext_csd()[EXT_CSD_BUS_WIDTH], 0);
        assert_int_equal(emmc_model_cmd_count(MMC_CMD_SWITCH), 0);
        assert_int_equal(devices(), 0);
    }
    assert_bench_clean();
}

/* The device has no HS200: the host must check DEVICE_TYPE, 6.6.2.2 */
static void test_hs200_not_supported(void **state)
{
    (void)state;

    card_cfg.device_type = BIT(2) | BIT(1) | BIT(0);

    assert_int_equal(init(), -PB_ERR_NOT_SUPPORTED);
    assert_bench_clean();
}

static void test_read_write(void **state)
{
    static uint8_t out[64 * 1024] __aligned(PB_DMA_ALIGN);
    static uint8_t in[sizeof(out)] __aligned(PB_DMA_ALIGN);
    static uint8_t check[sizeof(out)] __aligned(PB_DMA_ALIGN);
    (void)state;

    assert_int_equal(init(), PB_OK);

    fill(out, sizeof(out), 1);
    assert_int_equal(bio_write(part(UU_USER), 1000, sizeof(out), out), PB_OK);
    emmc_model_read(EMMC_PART_USER, 1000, check, sizeof(check) / 512);
    assert_memory_equal(out, check, sizeof(out));

    assert_int_equal(bio_read(part(UU_USER), 1000, sizeof(in), in), PB_OK);
    assert_memory_equal(out, in, sizeof(in));

    /* Single blocks */
    assert_int_equal(bio_write(part(UU_USER), 7, 512, out + 512), PB_OK);
    assert_int_equal(bio_read(part(UU_USER), 7, 512, in), PB_OK);
    assert_memory_equal(out + 512, in, 512);

    /* The last block of the user area */
    uint64_t last = card_cfg.user_sectors - 1;
    assert_int_equal(bio_write(part(UU_USER), last, 512, out), PB_OK);
    assert_int_equal(bio_read(part(UU_USER), last, 512, in), PB_OK);
    assert_memory_equal(out, in, 512);

    assert_bench_clean();
}

/* bio.md 2.1 (F-283): a device is registered once. The card is set up again
 * on the same controller, and its four devices are the ones it had, with
 * the flags they have by now */
static void test_a_second_init_adds_no_devices(void **state)
{
    static uint8_t out[512] __aligned(PB_DMA_ALIGN);
    static uint8_t in[512] __aligned(PB_DMA_ALIGN);
    bio_dev_t user;
    (void)state;

    assert_int_equal(init(), PB_OK);
    assert_int_equal(devices(), 4);
    user = part(UU_USER);
    assert_int_equal(bio_clear_set_flags(user, BIO_FLAG_WRITABLE, BIO_FLAG_READABLE), PB_OK);
    fill(out, sizeof(out), 11);
    assert_int_equal(bio_write(user, 9, sizeof(out), out), PB_OK);

    assert_int_equal(mmc_init(hal_model_init(card, CHUNK_BYTES), &dev_cfg, &mmc), PB_OK);
    assert_int_equal(devices(), 4);
    assert_int_equal(part(UU_USER), user);
    assert_int_equal(bio_get_flags(user), BIO_FLAG_VISIBLE | BIO_FLAG_READABLE);
    assert_int_equal(bio_read(user, 9, sizeof(in), in), PB_OK);
    assert_memory_equal(out, in, sizeof(in));
    assert_int_equal(bio_read(part(UU_BOOT0), 0, sizeof(in), in), PB_OK);
    assert_bench_clean();
}

/* bio.md 3.1, 3.2: a length of 0 is PB_OK and the driver isn't called. The
 * driver has no command for it, and answered an error */
static void test_a_length_of_0_doesnt_reach_the_driver(void **state)
{
    static uint8_t out[512] __aligned(PB_DMA_ALIGN);
    static uint8_t in[512] __aligned(PB_DMA_ALIGN);
    (void)state;

    assert_int_equal(init(), PB_OK);

    fill(out, sizeof(out), 9);
    assert_int_equal(bio_write(part(UU_USER), 5, sizeof(out), out), PB_OK);

    memset(in, 0x5a, sizeof(in));
    assert_int_equal(bio_read(part(UU_USER), 5, 0, in), PB_OK);
    assert_int_equal(in[0], 0x5a);
    assert_int_equal(bio_write(part(UU_USER), 5, 0, in), PB_OK);

    assert_int_equal(bio_read(part(UU_USER), 5, sizeof(in), in), PB_OK);
    assert_memory_equal(out, in, sizeof(in));
    assert_bench_clean();
}

/* Up to 2 GiB: byte addresses, JESD84-B51 6.4.2 */
static void test_byte_addressing(void **state)
{
    static uint8_t out[16 * 1024] __aligned(PB_DMA_ALIGN);
    static uint8_t check[sizeof(out)] __aligned(PB_DMA_ALIGN);
    (void)state;

    card_cfg.user_sectors = 1024 * 1024 * 1024 / 512;
    assert_int_equal(init(), PB_OK);

    fill(out, sizeof(out), 4);
    assert_int_equal(bio_write(part(UU_USER), 1000, sizeof(out), out), PB_OK);
    emmc_model_read(EMMC_PART_USER, 1000, check, sizeof(check) / 512);
    assert_memory_equal(out, check, sizeof(out));
    assert_int_equal(bio_read(part(UU_USER), 3, 512, check), PB_OK);
    assert_bench_clean();
}

/* F-200: a byte addressed device whose SEC_COUNT is 0 is sized from its
 * CSD; it got 2^32 blocks, and bio let reads and writes past its end */
static void test_byte_addressing_without_sec_count(void **state)
{
    static uint8_t buf[512] __aligned(PB_DMA_ALIGN);
    const uint64_t sectors = 1024 * 1024 * 1024 / 512;
    (void)state;

    card_cfg.user_sectors = sectors;
    card_cfg.sec_count_zero = true;
    assert_int_equal(init(), PB_OK);

    assert_int_equal(bio_get_last_block(part(UU_USER)), sectors - 1);
    fill(buf, sizeof(buf), 6);
    assert_int_equal(bio_write(part(UU_USER), sectors - 1, sizeof(buf), buf), PB_OK);
    assert_int_equal(bio_read(part(UU_USER), sectors - 1, sizeof(buf), buf), PB_OK);
    assert_int_not_equal(bio_read(part(UU_USER), sectors, sizeof(buf), buf), PB_OK);
    assert_bench_clean();
}

static void test_boot_partitions(void **state)
{
    static uint8_t out[8 * 1024] __aligned(PB_DMA_ALIGN);
    static uint8_t check[sizeof(out)] __aligned(PB_DMA_ALIGN);
    (void)state;

    assert_int_equal(init(), PB_OK);

    fill(out, sizeof(out), 2);
    assert_int_equal(bio_write(part(UU_BOOT1), 0, sizeof(out), out), PB_OK);
    assert_int_equal(bio_write_done(part(UU_BOOT1)), PB_OK);
    emmc_model_read(EMMC_PART_BOOT2, 0, check, sizeof(check) / 512);
    assert_memory_equal(out, check, sizeof(out));

    /* BOOT_PARTITION_ENABLE: boot partition 2 */
    assert_int_equal((emmc_model_ext_csd()[EXT_CSD_PART_CONFIG] >> 3) & 7, 2);

    assert_int_equal(bio_read(part(UU_USER), 0, 512, out), PB_OK);
    assert_int_equal(emmc_model_ext_csd()[EXT_CSD_PART_CONFIG] & 7, 0);
    assert_bench_clean();
}

/* RPMB reads are CMD23 + CMD18 of whole frames, 6.6.22 */
static void test_rpmb_read(void **state)
{
    uint8_t frame[512] __aligned(PB_DMA_ALIGN);
    (void)state;

    assert_int_equal(init(), PB_OK);
    assert_int_equal(bio_read(part(UU_RPMB), 0, sizeof(frame), frame), PB_OK);
    /* No request was sent: the result is "key not programmed" */
    assert_int_equal(frame[509], 0x07);
    assert_bench_clean();
}

/* A boot ROM may leave the device selected in DDR mode */
static void test_rom_handover(void **state)
{
    (void)state;

    card = emmc_model_init(&card_cfg);
    emmc_model_rom_handover(1, 6);
    assert_int_equal(mmc_init(hal_model_init(card, CHUNK_BYTES), &dev_cfg, NULL), PB_OK);
    assert_bench_clean();
}

/* A device that takes 900 ms to power up (the limit is 1 s) */
static void test_slow_power_up(void **state)
{
    (void)state;

    card_cfg.op_cond_busy_us = 900000;
    assert_int_equal(init(), PB_OK);
    assert_bench_clean();
}

/* A device still busy after 1 s fails the init */
static void test_power_up_timeout(void **state)
{
    (void)state;

    card_cfg.op_cond_busy_us = 1500000;
    assert_int_equal(init(), -PB_ERR_TIMEOUT);
}

/* CMD1 is polled every millisecond: the init ends soon after the device is up */
static void test_power_up_polling(void **state)
{
    (void)state;

    card_cfg.op_cond_busy_us = 20000;
    assert_int_equal(init(), PB_OK);
    assert_bench_clean();
    assert_in_range(emmc_model_cmd_count(1), 15, 25);
}

/* Out of identification mode the EXT_CSD is read at TRAN_SPEED, not 400 kHz (6.6) */
static void test_ext_csd_at_tran_speed(void **state)
{
    (void)state;

    assert_int_equal(init(), PB_OK);
    assert_bench_clean();
    assert_int_equal(emmc_model_cmd_first_clk_hz(8), 26000000);
}

/* A device with a 20 MHz TRAN_SPEED is not clocked faster before the bus mode switch */
static void test_tran_speed_20mhz(void **state)
{
    (void)state;

    card_cfg.tran_speed = TRAN_SPEED_20MHZ;
    assert_int_equal(init(), PB_OK);
    assert_bench_clean();
    assert_int_equal(emmc_model_cmd_first_clk_hz(8), 20000000);
}

/* GENERIC_CMD6_TIME and PARTITION_SWITCH_TIME 0: not defined (7.4.31, 7.4.56) */
static void test_cmd6_times_not_defined(void **state)
{
    uint8_t buf[512] __aligned(PB_DMA_ALIGN);
    (void)state;

    card_cfg.generic_cmd6_time = 0;
    card_cfg.partition_switch_time = 0;

    assert_int_equal(init(), PB_OK);
    assert_int_equal(bio_read(part(UU_BOOT0), 0, sizeof(buf), buf), PB_OK);
    assert_bench_clean();
}

/* A failed partition switch must not send the access to another partition */
static void test_part_switch_error(void **state)
{
    uint8_t buf[512] __aligned(PB_DMA_ALIGN);
    (void)state;

    assert_int_equal(init(), PB_OK);
    unsigned int blocks = emmc_model_blocks_read();

    emmc_model_fail_switch(EXT_CSD_PART_CONFIG);
    assert_int_not_equal(bio_read(part(UU_BOOT0), 0, sizeof(buf), buf), PB_OK);
    assert_int_equal(emmc_model_blocks_read(), blocks);
}

/* An execution error during a read (Table 68, ERROR) must fail the read */
static void test_read_status_error(void **state)
{
    uint8_t buf[2048] __aligned(PB_DMA_ALIGN);
    (void)state;

    assert_int_equal(init(), PB_OK);
    emmc_model_status_error(MMC_CMD_READ_MULTIPLE_BLOCK, ST_ERROR);
    assert_int_not_equal(bio_read(part(UU_USER), 0, sizeof(buf), buf), PB_OK);
}

static void test_read_crc_error(void **state)
{
    uint8_t buf[2048] __aligned(PB_DMA_ALIGN);
    (void)state;

    assert_int_equal(init(), PB_OK);
    emmc_model_fail_read(BUS_DATA_CRC);
    assert_int_not_equal(bio_read(part(UU_USER), 0, sizeof(buf), buf), PB_OK);
    /* The next read works */
    assert_int_equal(bio_read(part(UU_USER), 0, sizeof(buf), buf), PB_OK);
    assert_bench_clean();
}

static void test_write_crc_error(void **state)
{
    uint8_t buf[2048] __aligned(PB_DMA_ALIGN) = { 0 };
    (void)state;

    assert_int_equal(init(), PB_OK);
    emmc_model_fail_write(BUS_DATA_CRC);
    assert_int_not_equal(bio_write(part(UU_USER), 0, sizeof(buf), buf), PB_OK);
    assert_int_equal(bio_write(part(UU_USER), 0, sizeof(buf), buf), PB_OK);
    assert_bench_clean();
}

static void test_cmd_crc_error(void **state)
{
    uint8_t buf[512] __aligned(PB_DMA_ALIGN);
    (void)state;

    assert_int_equal(init(), PB_OK);
    emmc_model_fail_cmd(MMC_CMD_READ_SINGLE_BLOCK, EMMC_FAULT_RSP_CRC);
    assert_int_not_equal(bio_read(part(UU_USER), 0, sizeof(buf), buf), PB_OK);
}

/* Power off notification, then power off, 6.6.36 */
static void test_power_off(void **state)
{
    (void)state;

    assert_int_equal(init(), PB_OK);
    assert_int_equal(mmc_power_off(mmc), PB_OK);
    assert_bench_clean();
}

/* drivers.md 3 (F-200): a device that answers CMD13 ready but never reaches
 * Transfer state after CMD7 fails the init with -PB_ERR_TIMEOUT, within
 * the wait's bound, where mmc_wait_state() polled it for ever */
static void test_wait_state_is_bounded(void **state)
{
    (void)state;

    card = emmc_model_init(&card_cfg);
    emmc_model_stuck(EMMC_STBY, true);
    assert_int_equal(mmc_init(hal_model_init(card, CHUNK_BYTES), &dev_cfg, NULL), -PB_ERR_TIMEOUT);
    assert_true(bench_now_us() < 1000000);
    assert_int_equal(emmc_model_cmd_count(MMC_CMD_SEND_EXT_CSD), 0);
}

/* bio.md 2.1 (F-200): BOOT_SIZE_MULT 0 is a device without boot partitions,
 * RPMB_SIZE_MULT 0 one without RPMB. Neither gets a device, where both got
 * one of 2^32 blocks (0 * 256 - 1 as the last block) */
static void test_no_boot_partitions(void **state)
{
    static uint8_t out[4096] __aligned(PB_DMA_ALIGN);
    static uint8_t in[sizeof(out)] __aligned(PB_DMA_ALIGN);
    (void)state;

    card_cfg.boot_size_mult = 0;
    card_cfg.rpmb_size_mult = 0;
    assert_int_equal(init(), PB_OK);
    assert_int_equal(devices(), 1);
    assert_true(bio_get_part_by_uu(UU_BOOT0) < 0);
    assert_true(bio_get_part_by_uu(UU_BOOT1) < 0);
    assert_true(bio_get_part_by_uu(UU_RPMB) < 0);
    assert_int_equal(bio_get_last_block(part(UU_USER)), card_cfg.user_sectors - 1);

    fill(out, sizeof(out), 5);
    assert_int_equal(bio_write(part(UU_USER), 64, sizeof(out), out), PB_OK);
    assert_int_equal(bio_read(part(UU_USER), 64, sizeof(in), in), PB_OK);
    assert_memory_equal(out, in, sizeof(in));
    assert_bench_clean();
}

/* drivers.md 3 (F-281): after a transfer the card's state is polled until
 * it is back in Transfer state, for a bounded time. A card that stays in
 * Programming, ready for data, fails the write with -PB_ERR_TIMEOUT */
static void test_state_after_a_transfer_is_bounded(void **state)
{
    static uint8_t out[512] __aligned(PB_DMA_ALIGN);
    (void)state;

    assert_int_equal(init(), PB_OK);
    uint64_t start = bench_now_us();

    emmc_model_stuck(EMMC_PRG, true);
    assert_int_equal(bio_write(part(UU_USER), 0, sizeof(out), out), -PB_ERR_TIMEOUT);
    assert_true(bench_now_us() - start < 2000000);
}

/* drivers.md 3 (F-281): after a CMD6 the card's state is polled while it
 * is in Programming, for no longer than the switch's EXT_CSD time. A card
 * that stays there fails the partition switch with -PB_ERR_TIMEOUT, and
 * nothing is read */
static void test_switch_wait_is_bounded(void **state)
{
    static uint8_t in[512] __aligned(PB_DMA_ALIGN);
    (void)state;

    assert_int_equal(init(), PB_OK);
    unsigned int blocks = emmc_model_blocks_read();
    uint64_t start = bench_now_us();

    emmc_model_stuck(EMMC_PRG, true);
    assert_int_equal(bio_read(part(UU_BOOT0), 0, sizeof(in), in), -PB_ERR_TIMEOUT);
    assert_int_equal(emmc_model_blocks_read(), blocks);
    /* PARTITION_SWITCH_TIME is 30 ms on the model */
    assert_true(bench_now_us() - start < 200000);
}

/* drivers.md 3 (F-281): a card that never says it is ready for data is a
 * timeout, -PB_ERR_TIMEOUT, not an I/O error */
static void test_not_ready_is_a_timeout(void **state)
{
    static uint8_t in[512] __aligned(PB_DMA_ALIGN);
    (void)state;

    assert_int_equal(init(), PB_OK);
    emmc_model_stuck(EMMC_TRAN, false);
    assert_int_equal(bio_read(part(UU_USER), 0, sizeof(in), in), -PB_ERR_TIMEOUT);
}

#define UU_OTHER \
    (const unsigned char *)"\x5c\x0e\x31\x7a\x60\x2b\x4f\x18\x9d\x43\xa1\x07\xee\x58\x12\x6b"

/* drivers.md 2.1 (F-419): two of the card's devices with one UUID in the
 * board's configuration. The init fails before the first device is
 * registered, where it registered BOOT0, BOOT1 and the RPMB and then failed
 * on the user area. A UUID of a partition the card doesn't have gets no
 * device and collides with nothing, as before */
static void test_one_uuid_for_two_devices(void **state)
{
    (void)state;

    dev_cfg.user_uu = UU_BOOT0;
    assert_int_equal(init(), -PB_ERR_PARAM);
    assert_int_equal(devices(), 0);

    dev_cfg.user_uu = UU_USER;
    dev_cfg.boot1_uu = UU_BOOT0;
    assert_int_equal(init(), -PB_ERR_PARAM);
    assert_int_equal(devices(), 0);

    dev_cfg.boot1_uu = UU_BOOT1;
    dev_cfg.rpmb_uu = UU_USER;
    assert_int_equal(init(), -PB_ERR_PARAM);
    assert_int_equal(devices(), 0);

    /* No RPMB on the card: its UUID is no device's */
    card_cfg.rpmb_size_mult = 0;
    assert_int_equal(init(), PB_OK);
    assert_int_equal(devices(), 3);
    assert_int_equal(bio_get_hal_flags(part(UU_USER)), BIT(3)); /* The user area's */
    assert_bench_clean();
}

/* F-419: mmc_reset() forgets every card, so a test starts from none
 * whatever the tests before it left: every slot is used by a card of its
 * own controller, and after the reset a fifth controller gets one */
static void test_reset_frees_the_slots(void **state)
{
    static struct mmc_hal hals[CONFIG_MMC_CORE_MAX_DEVICES + 1];
    static unsigned char uus[CONFIG_MMC_CORE_MAX_DEVICES + 1][16];
    static struct mmc_device_config cfgs[CONFIG_MMC_CORE_MAX_DEVICES + 1];
    const size_t last = CONFIG_MMC_CORE_MAX_DEVICES;
    uuid_t uu;
    (void)state;

    card_cfg.boot_size_mult = 0;
    card_cfg.rpmb_size_mult = 0;
    card = emmc_model_init(&card_cfg);

    for (size_t i = 0; i <= last; i++) {
        hals[i] = *hal_model_init(card, CHUNK_BYTES);
        hals[i].priv = &hals[i];
        uus[i][0] = 0xcc;
        uus[i][1] = (unsigned char)i;
        cfgs[i] = dev_cfg;
        cfgs[i].user_uu = uus[i];
    }

    for (size_t i = 0; i < last; i++)
        assert_int_equal(mmc_init(&hals[i], &cfgs[i], NULL), PB_OK);
    assert_int_equal(mmc_init(&hals[last], &cfgs[last], NULL), -PB_ERR_MEM);
    assert_int_equal(mmc_get_boot_part_config(uu), PB_OK);

    bio_reset();
    mmc_reset();
    assert_int_equal(mmc_get_boot_part_config(uu), -PB_ERR_STATE);
    assert_int_equal(mmc_init(&hals[last], &cfgs[last], NULL), PB_OK);
    assert_true(bio_get_part_by_uu(uus[last]) >= 0);
    assert_bench_clean();
}

/* drivers.md 2.1 (F-406): nothing is registered when init fails. Another
 * device has the RPMB's UUID: the init fails before it registers BOOT0 and
 * BOOT1, where it left them registered */
static void test_a_failed_init_registers_nothing(void **state)
{
    (void)state;

    assert_true(bio_allocate(0, 7, 512, UU_RPMB, "Other") >= 0);
    assert_int_equal(init(), -PB_ERR_PARAM);
    assert_int_equal(devices(), 1);
    assert_true(bio_get_part_by_uu(UU_BOOT0) < 0);
    assert_true(bio_get_part_by_uu(UU_BOOT1) < 0);
    assert_true(bio_get_part_by_uu(UU_USER) < 0);
}

/* F-406: the pool is full after BOOT1. bio can't release a device, so the
 * two that were registered stay, and fail with -PB_ERR_STATE: the card's
 * slot isn't given to another card while they name it */
static void test_a_full_pool_leaves_no_working_device(void **state)
{
    static uint8_t in[512] __aligned(PB_DMA_ALIGN);
    (void)state;

    for (unsigned int i = 0; i < CONFIG_BIO_MAX_DEVS - 2; i++) {
        unsigned char uu[16] = { 0xaa, (unsigned char)i };

        assert_true(bio_allocate(0, 7, 512, uu, "Other") >= 0);
    }
    assert_int_equal(init(), -PB_ERR_MEM);
    assert_int_equal(bio_read(part(UU_BOOT0), 0, sizeof(in), in), -PB_ERR_STATE);
    assert_int_equal(bio_write(part(UU_BOOT1), 0, sizeof(in), in), -PB_ERR_STATE);
    assert_bench_clean();
}

/* drivers.md 2.1 (F-406): a second init of the card fails. Its devices,
 * from the first one, keep their slot and fail with -PB_ERR_STATE, also
 * when another controller's card is set up after it; where the slot was
 * free and the next card's init took it, and the devices read that card.
 * A third init that works brings them back */
static void test_a_failed_second_init_keeps_the_slot(void **state)
{
    static struct mmc_hal hal_b;
    static uint8_t out[512] __aligned(PB_DMA_ALIGN);
    static uint8_t in[512] __aligned(PB_DMA_ALIGN);
    struct mmc_device_config cfg_b = dev_cfg;
    bio_dev_t user;
    (void)state;

    assert_int_equal(init(), PB_OK);
    user = part(UU_USER);
    fill(out, sizeof(out), 21);
    assert_int_equal(bio_write(user, 3, sizeof(out), out), PB_OK);

    emmc_model_fail_cmd(MMC_CMD_ALL_SEND_CID, EMMC_FAULT_NO_RESPONSE);
    assert_int_not_equal(mmc_init(hal_model_init(card, CHUNK_BYTES), &dev_cfg, NULL), PB_OK);
    assert_int_equal(bio_read(user, 3, sizeof(in), in), -PB_ERR_STATE);

    /* Another controller, with a card of its own UUIDs */
    hal_b = *hal_model_init(card, CHUNK_BYTES);
    hal_b.priv = &hal_b;
    cfg_b.boot0_uu = NULL;
    cfg_b.boot1_uu = NULL;
    cfg_b.rpmb_uu = NULL;
    cfg_b.user_uu = UU_OTHER;
    card_cfg.boot_size_mult = 0;
    card_cfg.rpmb_size_mult = 0;
    card = emmc_model_init(&card_cfg);
    assert_int_equal(mmc_init(&hal_b, &cfg_b, NULL), PB_OK);
    assert_int_equal(bio_read(user, 3, sizeof(in), in), -PB_ERR_STATE);
    assert_int_equal(bio_read(part(UU_OTHER), 3, sizeof(in), in), PB_OK);

    /* The first controller's card again */
    emmc_model_default_config(&card_cfg);
    card = emmc_model_init(&card_cfg);
    emmc_model_write(EMMC_PART_USER, 3, out, 1);
    assert_int_equal(mmc_init(hal_model_init(card, CHUNK_BYTES), &dev_cfg, NULL), PB_OK);
    assert_int_equal(part(UU_USER), user);
    assert_int_equal(bio_read(user, 3, sizeof(in), in), PB_OK);
    assert_memory_equal(out, in, sizeof(in));
}

/* bio.md 2.1 (F-406): the range is what the medium has. Another card of
 * another size behind the same controller fails a second init with
 * -PB_ERR_IO, where the devices kept the first card's range; they fail
 * until an init works */
static void test_a_card_of_another_size_is_refused(void **state)
{
    static uint8_t in[512] __aligned(PB_DMA_ALIGN);
    bio_dev_t user;
    (void)state;

    assert_int_equal(init(), PB_OK);
    user = part(UU_USER);

    card_cfg.user_sectors *= 2;
    assert_int_equal(init(), -PB_ERR_IO);
    assert_int_equal(devices(), 4);
    assert_int_equal(bio_get_last_block(user), card_cfg.user_sectors / 2 - 1);
    assert_int_equal(bio_read(user, 0, sizeof(in), in), -PB_ERR_STATE);

    /* Another size of boot partition */
    card_cfg.user_sectors /= 2;
    card_cfg.boot_size_mult *= 2;
    assert_int_equal(init(), -PB_ERR_IO);

    /* No boot partitions or RPMB, where the devices have them */
    card_cfg.boot_size_mult = 0;
    assert_int_equal(init(), -PB_ERR_IO);
    emmc_model_default_config(&card_cfg);
    card_cfg.rpmb_size_mult = 0;
    assert_int_equal(init(), -PB_ERR_IO);
    emmc_model_default_config(&card_cfg);
    card_cfg.boot_size_mult *= 2;

    /* The first card back */
    card_cfg.boot_size_mult /= 2;
    assert_int_equal(init(), PB_OK);
    assert_int_equal(bio_read(user, 0, sizeof(in), in), PB_OK);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test_setup_teardown(test_hs200, setup, teardown),
        cmocka_unit_test_setup_teardown(test_ddr52, setup, teardown),
        cmocka_unit_test_setup_teardown(test_ddr52_4bit, setup, teardown),
        cmocka_unit_test_setup_teardown(test_each_step_of_the_init_fails, setup, teardown),
        cmocka_unit_test_setup_teardown(test_tuning, setup, teardown),
        cmocka_unit_test_setup_teardown(test_tuning_narrow, setup, teardown),
        cmocka_unit_test_setup_teardown(test_tuning_gap, setup, teardown),
        cmocka_unit_test_setup_teardown(test_tuning_two_runs, setup, teardown),
        cmocka_unit_test_setup_teardown(test_tuning_later_run_wider, setup, teardown),
        cmocka_unit_test_setup_teardown(test_tuning_first_run_cut_off, setup, teardown),
        cmocka_unit_test_setup_teardown(test_tuning_first_run_marginal, setup, teardown),
        cmocka_unit_test_setup_teardown(test_tuning_window_at_end, setup, teardown),
        cmocka_unit_test_setup_teardown(test_tuning_fails, setup, teardown),
        cmocka_unit_test_setup_teardown(test_hs400_enhanced_strobe, setup, teardown),
        cmocka_unit_test_setup_teardown(test_hs400, setup, teardown),
        cmocka_unit_test_setup_teardown(test_hs400_tuning_fails, setup, teardown),
        cmocka_unit_test_setup_teardown(test_hs400_es_not_supported, setup, teardown),
        cmocka_unit_test_setup_teardown(test_hs400_on_an_sdr_bus_is_refused, setup, teardown),
        cmocka_unit_test_setup_teardown(test_hs200_not_supported, setup, teardown),
        cmocka_unit_test_setup_teardown(test_read_write, setup, teardown),
        cmocka_unit_test_setup_teardown(test_a_second_init_adds_no_devices, setup, teardown),
        cmocka_unit_test_setup_teardown(test_a_length_of_0_doesnt_reach_the_driver, setup, teardown),
        cmocka_unit_test_setup_teardown(test_byte_addressing, setup, teardown),
        cmocka_unit_test_setup_teardown(test_byte_addressing_without_sec_count, setup, teardown),
        cmocka_unit_test_setup_teardown(test_boot_partitions, setup, teardown),
        cmocka_unit_test_setup_teardown(test_rpmb_read, setup, teardown),
        cmocka_unit_test_setup_teardown(test_rom_handover, setup, teardown),
        cmocka_unit_test_setup_teardown(test_slow_power_up, setup, teardown),
        cmocka_unit_test_setup_teardown(test_power_up_timeout, setup, teardown),
        cmocka_unit_test_setup_teardown(test_power_up_polling, setup, teardown),
        cmocka_unit_test_setup_teardown(test_part_switch_error, setup, teardown),
        cmocka_unit_test_setup_teardown(test_read_status_error, setup, teardown),
        cmocka_unit_test_setup_teardown(test_read_crc_error, setup, teardown),
        cmocka_unit_test_setup_teardown(test_write_crc_error, setup, teardown),
        cmocka_unit_test_setup_teardown(test_cmd_crc_error, setup, teardown),
        cmocka_unit_test_setup_teardown(test_power_off, setup, teardown),
        cmocka_unit_test_setup_teardown(test_cmd6_times_not_defined, setup, teardown),
        cmocka_unit_test_setup_teardown(test_ext_csd_at_tran_speed, setup, teardown),
        cmocka_unit_test_setup_teardown(test_tran_speed_20mhz, setup, teardown),
        cmocka_unit_test_setup_teardown(test_wait_state_is_bounded, setup, teardown),
        cmocka_unit_test_setup_teardown(test_no_boot_partitions, setup, teardown),
        cmocka_unit_test_setup_teardown(test_state_after_a_transfer_is_bounded, setup, teardown),
        cmocka_unit_test_setup_teardown(test_switch_wait_is_bounded, setup, teardown),
        cmocka_unit_test_setup_teardown(test_not_ready_is_a_timeout, setup, teardown),
        cmocka_unit_test_setup_teardown(test_a_failed_init_registers_nothing, setup, teardown),
        cmocka_unit_test_setup_teardown(test_a_full_pool_leaves_no_working_device, setup, teardown),
        cmocka_unit_test_setup_teardown(test_a_failed_second_init_keeps_the_slot, setup, teardown),
        cmocka_unit_test_setup_teardown(test_a_card_of_another_size_is_refused, setup, teardown),
        cmocka_unit_test_setup_teardown(test_one_uuid_for_two_devices, setup, teardown),
        cmocka_unit_test_setup_teardown(test_reset_frees_the_slots, setup, teardown),
    };
    const struct CMUnitTest user_area[] = {
        BIO_CONFORMANCE_TESTS(conformance_setup, teardown),
    };
    const struct CMUnitTest boot_partition[] = {
        BIO_CONFORMANCE_TESTS(conformance_setup_boot, teardown),
    };
    int failed = 0;

    failed += cmocka_run_group_tests(tests, NULL, NULL);
    failed += cmocka_run_group_tests_name("Conformance, the user area", user_area, NULL, NULL);
    failed +=
        cmocka_run_group_tests_name("Conformance, a boot partition", boot_partition, NULL, NULL);
    return failed;
}
