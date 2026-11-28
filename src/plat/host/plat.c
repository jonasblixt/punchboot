/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include <board_defs.h>
#include <drivers/fuse/test_fuse_bio.h>
#include <errno.h>
#include <pb/console.h>
#include <pb/plat.h>
#include <pb/rot.h>
#include <pb/slc.h>
#include <plat/host/host.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>

static const uint8_t device_unique_id[8] = "\xbe\x4e\xfc\xb4\x32\x58\xcd\x63";

/* The fuses' device: one block, the test fuse driver's array */
#define HOST_FUSES_SIZE 512
static const unsigned char *host_fuses_uu = (const unsigned char *)"\xab\x46\x86\x44\xad\xc2\x40"
                                                                   "\x47\xa1\xe3\x1f\x18\xaf\xd5"
                                                                   "\x22\x6a";
const char *platform_ns_uuid = "\x3f\xaf\xc6\xd3\xc3\x42\x4e\xdf\xa5\xa6\x0e\xb1\x39\xa7\x83\xb5";

/* The process's real stdout, the "UART" */
static FILE *host_stdout;

static void host_console_putc(uintptr_t base, char c)
{
    (void)base;
    fputc(c, host_stdout);
}

static const struct console_ops host_console_ops = {
    .putc = host_console_putc,
};

/* stdout goes through console_putc(), like the UART output on target, so it
 * also ends up in the RAM log */
static ssize_t host_console_write(void *cookie, const char *buf, size_t size)
{
    (void)cookie;

    for (size_t i = 0; i < size; i++)
        console_putc(buf[i]);

    return (ssize_t)size;
}

#ifdef CONFIG_ENABLE_WATCHDOG
/*
 * The watchdog, a fake, for the configuration that has one (F-341): it is
 * armed in plat_early_init() with CONFIG_WATCHDOG_TIMEOUT and counts the
 * kicks. It resets nothing: a hang on the host is a test's timeout. With
 * --watchdog PATH the tests see it, "timeout <s>" and "kicks <n>" written
 * when it is armed and again at the exit, which a reset is.
 */
static unsigned long wdog_kicks;
static bool wdog_armed;

static void wdog_report(void)
{
    FILE *fp;

    if (host_opts.watchdog_path == NULL)
        return;

    fp = fopen(host_opts.watchdog_path, "w");

    if (fp == NULL)
        return;

    fprintf(fp, "timeout %d\nkicks %lu\n", CONFIG_WATCHDOG_TIMEOUT, wdog_kicks);
    fclose(fp);
}

static void wdog_arm(void)
{
    wdog_armed = true;
    wdog_report();
    atexit(wdog_report);
}
#endif

int plat_early_init(void)
{
    static const cookie_io_functions_t console_io = {
        .write = host_console_write,
    };
    FILE *console;

    log_time_start();

    /* Unbuffered output, so the log interleaves correctly with the test
     * harness when the process exits on reset. */
    setvbuf(stdout, NULL, _IONBF, 0);

    /* Emulate the board RAM at its real address, images are loaded to the
     * addresses given by their 'pb-load-addr' meta data. */
    void *ram = mmap((void *)BOARD_RAM_BASE,
                     BOARD_RAM_SIZE,
                     PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE | MAP_NORESERVE,
                     -1,
                     0);

    if (ram != (void *)BOARD_RAM_BASE) {
        LOG_ERR("Could not map RAM at 0x%lx (%s)", (unsigned long)BOARD_RAM_BASE, strerror(errno));
        return -PB_ERR_MEM;
    }

    /* The memory mapped flash, for partitions that are booted in place */
    if (host_opts.nor_path != NULL &&
        host_nor_map(host_opts.nor_path, BOARD_NOR_BASE, BOARD_NOR_SIZE) != PB_OK)
        return -PB_ERR_MEM;

    /* After the RAM: fopencookie() is the first malloc(), which sets up the
     * brk heap. Its start is randomized over 1 GiB on x86-64, so a heap set
     * up before could be where the RAM has to go. */
    console = fopencookie(NULL, "w", console_io);

    if (console == NULL) {
        LOG_ERR("Could not open the console stream (%s)", strerror(errno));
        return -PB_ERR_IO;
    }

    setvbuf(console, NULL, _IONBF, 0);
    host_stdout = stdout;
    stdout = console;
    console_init(0, &host_console_ops);

#ifdef CONFIG_ENABLE_WATCHDOG
    /* After the RAM, as fopencookie(): its report is a file */
    wdog_arm();
#endif

    return PB_OK;
}

/*
 * Fuses can be read from here on (platform.md 2.2), as a SoC's are: a file of
 * their own, not on the disk, so that they don't depend on its partition
 * table (F-217). Fuses that can't be read are a missing prerequisite of
 * command mode, and main() resets: with a fuse array of zeros a locked
 * device would read as open.
 */
int plat_init(void)
{
    int rc;
    bio_dev_t fuses =
        host_disk_init(host_opts.fuse_path, HOST_FUSES_SIZE, host_fuses_uu, "Host fuses");

    if (fuses < 0) {
        LOG_ERR("Could not set up the fuses (%i)", fuses);
        return fuses;
    }

    /* Not a device for a host to see or write: the life cycle commands
     * write the fuses */
    rc = bio_set_flags(fuses, 0);

    if (rc == PB_OK)
        rc = test_fuse_init(fuses);

    if (rc != PB_OK) {
        LOG_ERR("Could not read the fuses (%i)", rc);
        return rc;
    }

    /* No crypto engine: the core sets Mbed TLS up (crypto.md 2, D-086) */

    return PB_OK;
}

/*
 * The root of trust and the life cycle (platform.md 4.1, 4.2), in the test
 * fuse driver's words: a revoke bit per key slot, and the life cycle's two
 * bits. Valid from plat_init(), which reads the fuses' file.
 */
#define HOST_FUSE_REVOKE     (8)
#define HOST_FUSE_SEC        (9)
#define HOST_FUSE_SEC_LOCKED BIT(0)
#define HOST_FUSE_SEC_EOL    BIT(1)

static int host_revoke_key(const struct rot_key *key)
{
    return test_fuse_write(HOST_FUSE_REVOKE, (uint32_t)(1 << key->slot));
}

static int host_read_key_status(const struct rot_key *key)
{
    uint32_t val;
    int rc = test_fuse_read(HOST_FUSE_REVOKE, &val);

    if (rc != PB_OK)
        return rc;

    if (val & (1u << key->slot))
        return -PB_ERR_KEY_REVOKED;
    return PB_OK;
}

static slc_t host_slc_read_status(void)
{
    uint32_t val;
    int rc = test_fuse_read(HOST_FUSE_SEC, &val);

    if (rc != PB_OK)
        return rc;

    if (val & HOST_FUSE_SEC_EOL)
        return SLC_EOL;
    else if (val & HOST_FUSE_SEC_LOCKED)
        return SLC_CONFIGURATION_LOCKED;
    else
        return SLC_CONFIGURATION;
}

static int host_slc_set_configuration_locked(void)
{
    return test_fuse_write(HOST_FUSE_SEC, HOST_FUSE_SEC_LOCKED);
}

static int host_slc_set_eol(void)
{
    return test_fuse_write(HOST_FUSE_SEC, HOST_FUSE_SEC_EOL);
}

const struct rot_config plat_rot = {
    .revoke_key = host_revoke_key,
    .read_key_status = host_read_key_status,
    .revoke_slots = 0, /* A bit for every slot */
};

const struct slc_ops plat_slc = {
    .read_status = host_slc_read_status,
    .set_configuration_locked = host_slc_set_configuration_locked,
    .set_eol = host_slc_set_eol,
    .fuse_read = test_fuse_read,
    .fuse_write = test_fuse_write,
};

/* Command mode's transport is the socket (socket.c): there is no port to
 * set up (platform.md 3.10) */
int plat_cm_init(void)
{
    return PB_OK;
}

#ifdef CONFIG_PB_COPIES
/*
 * pb's two copies (platform.md 5.5): the tests play the ROM. They put the
 * copy that runs at the running copy's place, as the MCX N's remap does, and
 * say with --pb-other that it isn't the one the ROM prefers. The length is
 * the host's ROM image's, at its offset 4.
 */
int plat_pb_copies(struct plat_pb_copies *out)
{
    const uint8_t *copy = (const uint8_t *)(BOARD_NOR_BASE + BOARD_PB_COPY_OFFSET);

    if (!host_opts.pb_copies || host_opts.nor_path == NULL)
        return -PB_ERR_NOT_SUPPORTED;

    out->preferred = !host_opts.pb_other;
    out->configured = !host_opts.pb_not_configured;
    out->rom_word = host_opts.rom_word;
    out->length = 0;

    if (memcmp(copy, "HPB0", 4) == 0)
        out->length = (size_t)copy[4] | ((size_t)copy[5] << 8) | ((size_t)copy[6] << 16) |
                      ((size_t)copy[7] << 24);

    return PB_OK;
}

#ifdef CONFIG_PB_TRIAL_UPDATE
/* The ROM's one boot of the other copy: pb-host ends with its own status,
 * and the tests boot the other copy */
int plat_pb_copy_start(void)
{
    if (host_opts.pb_other || host_opts.pb_not_configured)
        return -PB_ERR_STATE;

    LOG_INFO("The ROM boots the other copy once");
    exit(HOST_PB_START_EXIT);
}
#endif
#endif

void plat_reset(void)
{
    /* exit() rather than _exit(), so that coverage data is written */
    exit(EXIT_SUCCESS);
}

uint32_t plat_get_us_tick(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000000ull + ts.tv_nsec / 1000);
}

/* Without CONFIG_ENABLE_WATCHDOG there is none, as before */
void plat_wdog_kick(void)
{
#ifdef CONFIG_ENABLE_WATCHDOG
    if (wdog_armed)
        wdog_kicks++;
#endif
}

/* A process has no reset status: every start is a power on */
int plat_get_boot_reason(struct pb_boot_reason *reason)
{
    reason->kind = PB_BOOT_REASON_POR;
    reason->raw = 0;
    reason->name = "POR";
    return PB_OK;
}

int plat_get_unique_id(uint8_t *output, size_t *length)
{
    if (sizeof(device_unique_id) > *length)
        return -PB_ERR_BUF_TOO_SMALL;

    memcpy(output, device_unique_id, sizeof(device_unique_id));
    *length = sizeof(device_unique_id);
    return PB_OK;
}

/* A process has no ROM that loaded it: not supported, unless a test of the
 * serial download stop says where pb came from (--boot-source) */
int plat_get_boot_source(struct pb_boot_source *src)
{
    if (!host_opts.boot_source_set)
        return -PB_ERR_NOT_SUPPORTED;

    memset(src, 0, sizeof(*src));
    src->kind = host_opts.boot_source;
    return PB_OK;
}

/* A process has no TrustZone, no watchdog and no ROM: they are absent
 * (platform.md 3.8). The crypto backend is what plat_init() set up. A test of
 * the boot's preconditions asks for a DRAM filter that is bypassed */
void plat_get_status(struct plat_status *status)
{
    status->tz_dram_filter = host_opts.dram_filter_bypassed ? PLAT_TZ_DRAM_BYPASSED
                                                            : PLAT_TZ_DRAM_NONE;
    status->wdog_armed = false;
    status->crypto_engine = PLAT_CRYPTO_ENGINE_NONE;
    status->rom_log = false;
    status->rng = PLAT_RNG_NONE;
}

int plat_lockdown(void)
{
    return PB_OK;
}

/* No SoC: a process. The tests read the line and 'info' */
int plat_get_info(struct pb_plat_info *info, char *extra, size_t extra_size)
{
    info->soc = "host";
    info->rev = "unknown";
    info->cpu_hz = 0;
    info->mem_hz = 0;
    if (extra_size > 0)
        extra[0] = '\0';
    return PB_OK;
}
