/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * NXP's on-chip flash through its FMU (include/drivers/memc/nxp_msf1.h).
 * The command write sequence is the MCX N RM's (Rev. 7, 8.3.1.1, Figure 10):
 * launch the command, write the phrase or the page through the map once
 * PEWEN allows it, clear PERDY, wait for CCIF.
 *
 * A flash block can't be read while a command runs in it, from PERDY's
 * clear to CCIF (RM 8.3.2), and pb may run from that block (in place,
 * platform.md 5.1). So the end of a command, command_run(), is in RAM and
 * fetches nothing from the flash; the rest runs where pb does.
 */

#include <drivers/memc/nxp_msf1.h>
#include <pb/bio.h>
#include <pb/delay.h>
#include <pb/errors.h>
#include <pb/mmio.h>
#include <pb/pb.h>
#include <string.h>

#define FMU_FSTAT                   0x00
#define FMU_FCTRL                   0x08
#define FMU_FCCOB0                  0x10

#define FCTRL_ABTREQ                BIT(24)

#define FSTAT_FAIL                  BIT(0)
#define FSTAT_CMDABT                BIT(2)
#define FSTAT_PVIOL                 BIT(4)
#define FSTAT_ACCERR                BIT(5)
#define FSTAT_CCIF                  BIT(7)
#define FSTAT_PEWEN_MASK            (0x3u << 24)
#define FSTAT_PEWEN_PHRASE          (0x1u << 24)
#define FSTAT_PEWEN_PAGE            (0x2u << 24)
#define FSTAT_PERDY                 BIT(31)
#define FSTAT_ERRORS                (FSTAT_CMDABT | FSTAT_PVIOL | FSTAT_ACCERR)

#define FCMD_PGMPG                  0x23 /* Program Page */
#define FCMD_ERSSCR                 0x42 /* Erase Sector */

#define PHRASE_SIZE                 16

/*
 * The bounds (drivers.md 3). The MCX N data sheet (Rev. 8.2, Table 42)
 * gives Erase Sector 22 ms and Program Page 750 us at most, measured from
 * PERDY's clear; the bound is twice that. The write phase (PEWEN, PERDY)
 * waits for the FMU alone, a few cycles: the bound is a millisecond, as
 * for a command that is still running when the next one starts.
 */
#define NXP_MSF1_ERASE_TIMEOUT_us   (2 * 22000)
#define NXP_MSF1_PROGRAM_TIMEOUT_us (2 * 750)
#define NXP_MSF1_PHASE_TIMEOUT_us   1000

/* command_run()'s bound is a count of its loop's turns, as the tick's code
 * may be in the flash: more turns in a microsecond than a core makes of
 * them (one is a read of FSTAT and a compare, 5 cycles or more, so 30 at
 * 150 MHz), which makes the bound the time-out or longer */
#define NXP_MSF1_TURNS_PER_us       64

/* In RAM, copied with .data where pb runs in place (src/link_inplace.lds):
 * not inlined into code that is in the flash, and called by its address,
 * which a branch from the flash doesn't reach */
#define __ramfunc                   __section(".ramfunc") __attribute__((noinline, long_call))

static const struct nxp_msf1_config *cfg;

/*
 * The end of a command: PERDY's clear runs the operation, then the wait
 * for CCIF. One that doesn't end in 'turns' is aborted here, so that the
 * flash can be read again when this returns; an abort may take longer than
 * the command (RM 8.3.1.1.4), bounded as the command. Returns FSTAT, and
 * in '*ended' whether the operation ended by itself.
 *
 * Nothing in it may be fetched from the flash: no call, no constant from
 * a pool outside it, the registers by the address it is given.
 */
static __ramfunc uint32_t command_run(uintptr_t fmu_base, uint32_t turns, bool *ended)
{
    volatile uint32_t *fstat_reg = (volatile uint32_t *)(fmu_base + FMU_FSTAT);
    volatile uint32_t *fctrl_reg = (volatile uint32_t *)(fmu_base + FMU_FCTRL);
    uint32_t left = turns;

    *fstat_reg = FSTAT_PERDY;

    while (!(*fstat_reg & FSTAT_CCIF) && left != 0)
        left--;

    *ended = (*fstat_reg & FSTAT_CCIF) != 0;

    if (!*ended) {
        *fctrl_reg |= FCTRL_ABTREQ;

        for (left = turns; !(*fstat_reg & FSTAT_CCIF) && left != 0; left--)
            ;
    }

    return *fstat_reg;
}

/* A command that didn't end is aborted, so that the flash can be read
 * again: a read while a command runs is a bus fault (RM 8.3.2). An abort
 * may take longer than the command (RM 8.3.1.1.4): bounded as an erase */
static void command_abort(void)
{
    struct pb_timeout to;

    mmio_setbits_32(cfg->fmu_base + FMU_FCTRL, FCTRL_ABTREQ);
    pb_timeout_init_us(&to, NXP_MSF1_ERASE_TIMEOUT_us);

    while (!(mmio_read_32(cfg->fmu_base + FMU_FSTAT) & FSTAT_CCIF)) {
        if (pb_timeout_has_expired(&to)) {
            LOG_ERR("The abort didn't end");
            return;
        }
    }

    mmio_write_32(cfg->fmu_base + FMU_FSTAT, FSTAT_ERRORS);

    if (cfg->caches_clear != NULL)
        cfg->caches_clear();
}

static uint32_t fstat(void)
{
    return mmio_read_32(cfg->fmu_base + FMU_FSTAT);
}

static int wait_fstat(uint32_t mask, uint32_t value, uint32_t timeout_us, const char *what)
{
    struct pb_timeout to;

    pb_timeout_init_us(&to, timeout_us);

    while ((fstat() & mask) != value) {
        if (pb_timeout_has_expired(&to)) {
            LOG_ERR("Timeout, %s (FSTAT 0x%08x)", what, fstat());
            return -PB_ERR_TIMEOUT;
        }
    }

    return PB_OK;
}

/* Starts 'fcmd' and waits until the FMU takes the writes to the map that
 * PEWEN 'pewen' allows */
static int command_start(uint8_t fcmd, uint32_t pewen)
{
    int rc;

    rc = wait_fstat(FSTAT_CCIF, FSTAT_CCIF, NXP_MSF1_PHASE_TIMEOUT_us, "the FMU is busy");

    if (rc != PB_OK)
        return rc;

    /* A previous error blocks the launch: the first write clears it */
    if (fstat() & FSTAT_ERRORS)
        mmio_write_32(cfg->fmu_base + FMU_FSTAT, FSTAT_ERRORS);

    mmio_write_32(cfg->fmu_base + FMU_FCCOB0, fcmd);
    mmio_write_32(cfg->fmu_base + FMU_FSTAT, FSTAT_CCIF);

    /* A command the FMU refuses ends at once, CCIF with an error, and
     * PEWEN never sets */
    struct pb_timeout to;
    uint32_t status;

    pb_timeout_init_us(&to, NXP_MSF1_PHASE_TIMEOUT_us);

    for (;;) {
        status = fstat();

        if ((status & FSTAT_PEWEN_MASK) == pewen)
            return PB_OK;

        if ((status & FSTAT_CCIF) && (status & (FSTAT_ERRORS | FSTAT_FAIL))) {
            LOG_ERR("Command 0x%02x refused (FSTAT 0x%08x)", fcmd, status);
            mmio_write_32(cfg->fmu_base + FMU_FSTAT, status & FSTAT_ERRORS);
            return -PB_ERR_IO;
        }

        if (pb_timeout_has_expired(&to)) {
            LOG_ERR("Timeout, PEWEN (FSTAT 0x%08x)", status);
            command_abort();
            return -PB_ERR_TIMEOUT;
        }
    }
}

/* After the writes to the map: PERDY, cleared to run the operation, then
 * CCIF and the result */
static int command_finish(uint32_t timeout_us)
{
    uint32_t status;
    bool ended;
    int rc;

    /* The flash is readable until PERDY's clear (RM 8.3.2) */
    rc = wait_fstat(FSTAT_PERDY, FSTAT_PERDY, NXP_MSF1_PHASE_TIMEOUT_us, "PERDY");

    if (rc != PB_OK) {
        command_abort();
        return rc;
    }

    status = command_run(cfg->fmu_base, timeout_us * NXP_MSF1_TURNS_PER_us, &ended);

    if (!ended) {
        LOG_ERR("Timeout, the command (FSTAT 0x%08x)", status);
        mmio_write_32(cfg->fmu_base + FMU_FSTAT, FSTAT_ERRORS);

        if (cfg->caches_clear != NULL)
            cfg->caches_clear();

        return -PB_ERR_TIMEOUT;
    }

    if (cfg->caches_clear != NULL)
        cfg->caches_clear();

    if (status & (FSTAT_ERRORS | FSTAT_FAIL)) {
        LOG_ERR("FSTAT 0x%08x", status);
        mmio_write_32(cfg->fmu_base + FMU_FSTAT, status & FSTAT_ERRORS);
        return -PB_ERR_IO;
    }

    return PB_OK;
}

static int erase_sector(uintptr_t offset)
{
    volatile uint32_t *dst = (volatile uint32_t *)(cfg->map_base + offset);
    int rc;

    rc = command_start(FCMD_ERSSCR, FSTAT_PEWEN_PHRASE);

    if (rc != PB_OK)
        return rc;

    /* A phrase in the sector selects it; the data isn't used */
    for (unsigned int i = 0; i < PHRASE_SIZE / 4; i++)
        dst[i] = 0xffffffff;

    return command_finish(NXP_MSF1_ERASE_TIMEOUT_us);
}

static bool all_ones(const void *p, size_t length)
{
    const uint8_t *b = p;

    for (size_t i = 0; i < length; i++) {
        if (b[i] != 0xff)
            return false;
    }

    return true;
}

static int program_page(uintptr_t offset, const uint8_t *data)
{
    volatile uint32_t *dst = (volatile uint32_t *)(cfg->map_base + offset);
    int rc;

    if (all_ones(data, NXP_MSF1_PAGE_SIZE))
        return PB_OK;

    if (!all_ones((const void *)(cfg->map_base + offset), NXP_MSF1_PAGE_SIZE)) {
        LOG_ERR("0x%08x isn't erased", (unsigned int)offset);
        return -PB_ERR_IO;
    }

    rc = command_start(FCMD_PGMPG, FSTAT_PEWEN_PAGE);

    if (rc != PB_OK)
        return rc;

    /* 32 words in order, from the page's first (RM 8.3.2.11) */
    for (unsigned int i = 0; i < NXP_MSF1_PAGE_SIZE / 4; i++) {
        uint32_t word;

        memcpy(&word, data + 4 * i, sizeof(word));
        dst[i] = word;
    }

    return command_finish(NXP_MSF1_PROGRAM_TIMEOUT_us);
}

static int nxp_msf1_read(bio_dev_t dev, lba_t lba, size_t length, void *buf)
{
    (void)dev;

    memcpy(buf, (const void *)(cfg->map_base + (uintptr_t)lba * NXP_MSF1_BLOCK_SIZE), length);
    return PB_OK;
}

/* pb doesn't write where it runs (platform.md 5.4): a range that touches
 * the protected one is refused whole, before any of it is written */
static bool is_protected(uintptr_t offset, size_t length)
{
    return cfg->protected_size != 0 && offset < cfg->protected_offset + cfg->protected_size &&
           offset + length > cfg->protected_offset;
}

static int nxp_msf1_write(bio_dev_t dev, lba_t lba, size_t length, const void *buf)
{
    uintptr_t offset = (uintptr_t)lba * NXP_MSF1_BLOCK_SIZE;
    const uint8_t *data = buf;
    int rc;

    (void)dev;

    if (is_protected(offset, length)) {
        LOG_ERR("0x%08x is where pb runs: not written", (unsigned int)offset);
        return -PB_ERR_PARAM;
    }

    for (size_t done = 0; done < length; done += NXP_MSF1_PAGE_SIZE) {
        rc = program_page(offset + done, data + done);

        if (rc != PB_OK)
            return rc;
    }

    return PB_OK;
}

static int nxp_msf1_erase(bio_dev_t dev, lba_t first_lba, size_t count)
{
    int rc;

    const size_t per_sector = NXP_MSF1_SECTOR_SIZE / NXP_MSF1_BLOCK_SIZE;

    (void)dev;

    /* Only whole sectors: half of one can't be erased */
    if ((first_lba % per_sector) != 0 || (count % per_sector) != 0) {
        LOG_ERR("Blocks %u to %u aren't whole sectors",
                (unsigned int)first_lba,
                (unsigned int)(first_lba + count - 1));
        return -PB_ERR_PARAM;
    }

    if (is_protected((uintptr_t)first_lba * NXP_MSF1_BLOCK_SIZE, count * NXP_MSF1_BLOCK_SIZE)) {
        LOG_ERR("Block %u is where pb runs: not erased", (unsigned int)first_lba);
        return -PB_ERR_PARAM;
    }

    for (size_t i = 0; i < count; i += per_sector) {
        rc = erase_sector((uintptr_t)(first_lba + i) * NXP_MSF1_BLOCK_SIZE);

        if (rc != PB_OK)
            return rc;
    }

    return PB_OK;
}

int nxp_msf1_init(const struct nxp_msf1_config *config)
{
    bio_dev_t dev;
    int rc;

    if (config->size == 0 || (config->size % NXP_MSF1_SECTOR_SIZE) != 0 ||
        (config->protected_offset % NXP_MSF1_SECTOR_SIZE) != 0 ||
        (config->protected_size % NXP_MSF1_SECTOR_SIZE) != 0)
        return -PB_ERR_PARAM;

    cfg = config;

    /* The FMU's initialisation from IFR1 ends with CCIF set; FAIL then
     * means its parameters didn't load and it takes no command (RM 8.5) */
    rc = wait_fstat(FSTAT_CCIF, FSTAT_CCIF, NXP_MSF1_PHASE_TIMEOUT_us, "initialisation");

    if (rc != PB_OK)
        return rc;

    if (fstat() & FSTAT_FAIL) {
        LOG_ERR("The FMU didn't initialise (FSTAT 0x%08x)", fstat());
        return -PB_ERR_IO;
    }

    dev = bio_allocate(
        0, config->size / NXP_MSF1_BLOCK_SIZE - 1, NXP_MSF1_BLOCK_SIZE, config->uuid, config->name);

    if (dev < 0)
        return dev;

    rc = bio_set_ios(dev, nxp_msf1_read, nxp_msf1_write);

    if (rc != PB_OK)
        return rc;

    rc = bio_set_ios_erase(dev, nxp_msf1_erase);

    if (rc != PB_OK)
        return rc;

    return bio_set_flags(dev, BIO_FLAG_WRITABLE | BIO_FLAG_VISIBLE | BIO_FLAG_ERASE_BEFORE_WRITE);
}
