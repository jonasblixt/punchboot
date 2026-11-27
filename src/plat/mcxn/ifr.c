/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The MCX N's life cycle and configuration on the CMPA and the CFPA
 * (plat-mcxn.md 4.1). The OTP is only read, through SYSCON's copy of
 * LC_STATE.
 */

#include <pb/pb.h>
#include <plat/mcxn/ifr.h>
#include <plat/mcxn/mcxn.h>
#include <stdbool.h>
#include <string.h>

#define FUSE_REGION(index) ((index) & 0xffff0000u)
#define FUSE_WORD(index)   ((index) & 0x0000ffffu)

static bool erased(const uint32_t *page)
{
    for (unsigned int n = 0; n < MCXN_IFR_PAGE_WORDS; n++) {
        if (page[n] != 0xffffffffu)
            return false;
    }
    return true;
}

static bool cfpa_has_header(const uint32_t *page)
{
    return (page[0] >> 16) == MCXN_CFPA_HEADER;
}

static uint32_t cfpa_version(const uint32_t *page)
{
    return page[MCXN_CFPA_VERSION_WORD] & MCXN_CFPA_VERSION_MASK;
}

/* The CMPA as the ROM takes it: an erased page is no configuration, 0 */
static void read_cmpa(const struct mcxn_ifr_io *io, uint32_t *page)
{
    io->read_page(MCXN_IFR_CMPA, page);

    if (erased(page))
        memset(page, 0, MCXN_IFR_PAGE_WORDS * sizeof(uint32_t));
}

/*
 * The CFPA's newer page: of the two with their header, the one with the
 * higher page version, as the ROM picks it (SRM 9.4.2). Without one, zeros:
 * the ROM writes a CMAC into an erased page at reset, so a page without its
 * header isn't erased (PoEtato board 1, 2026-11-27).
 *
 * @return true when there is a page with its header
 */
static bool read_cfpa(const struct mcxn_ifr_io *io, uint32_t *page)
{
    static uint32_t pong[MCXN_IFR_PAGE_WORDS];
    bool ping_ok, pong_ok;

    io->read_page(MCXN_IFR_CFPA_PING, page);
    io->read_page(MCXN_IFR_CFPA_PONG, pong);
    ping_ok = cfpa_has_header(page);
    pong_ok = cfpa_has_header(pong);

    if (pong_ok && (!ping_ok || cfpa_version(pong) > cfpa_version(page)))
        memcpy(page, pong, sizeof(pong));
    else if (!ping_ok)
        memset(page, 0, MCXN_IFR_PAGE_WORDS * sizeof(uint32_t));

    return ping_ok || pong_ok;
}

slc_t mcxn_ifr_slc_read_status(const struct mcxn_ifr_io *io)
{
    static uint32_t page[MCXN_IFR_PAGE_WORDS];
    uint32_t lc = io->read_lc_state() & 0xff;
    uint32_t lc_dp = io->read_lc_state_dp() & 0xff;

    if (lc != lc_dp) {
        LOG_ERR("LC_STATE 0x%02x, its duplicate 0x%02x", lc, lc_dp);
        return -PB_ERR_STATE;
    }

    /* CFPA_LC_STATE moves the life cycle without the OTP, the ROM acts on it */
    if (read_cfpa(io, page) && (page[0] & 0xff) != 0) {
        LOG_INFO("CFPA_LC_STATE 0x%02x over LC_STATE 0x%02x", page[0] & 0xff, lc);
        lc = page[0] & 0xff;
    }

    switch (lc) {
    case MCXN_LC_DEVELOP:
        read_cmpa(io, page);
        return ((page[0] >> 16) == MCXN_CMPA_HEADER) ? SLC_CONFIGURATION : SLC_NOT_CONFIGURED;
    case MCXN_LC_DEVELOP2:
    case MCXN_LC_IN_FIELD:
    case MCXN_LC_IN_FIELD_LOCKED:
        return SLC_CONFIGURATION_LOCKED;
    case MCXN_LC_FIELD_RETURN_OEM:
        return SLC_EOL;
    default:
        LOG_ERR("LC_STATE 0x%02x isn't a state pb knows", lc);
        return -PB_ERR_STATE;
    }
}

static int check_index(uint32_t index)
{
    uint32_t region = FUSE_REGION(index);

    if (region != MCXN_FUSE_CMPA(0) && region != MCXN_FUSE_CFPA(0))
        return -PB_ERR_PARAM;
    if (FUSE_WORD(index) >= MCXN_IFR_PAGE_WORDS)
        return -PB_ERR_PARAM;
    return PB_OK;
}

int mcxn_ifr_fuse_read(const struct mcxn_ifr_io *io, uint32_t index, uint32_t *value)
{
    static uint32_t page[MCXN_IFR_PAGE_WORDS];
    int rc = check_index(index);

    if (rc != PB_OK)
        return rc;

    if (FUSE_REGION(index) == MCXN_FUSE_CMPA(0))
        read_cmpa(io, page);
    else
        (void)read_cfpa(io, page);

    *value = page[FUSE_WORD(index)];
    return PB_OK;
}

/* What pb never writes (plat-mcxn.md 4.1): the ROM's CRC and CMAC, the
 * CFPA's version and its update flags */
static bool word_writable(uint32_t index)
{
    uint32_t w = FUSE_WORD(index);

    if (w >= MCXN_IFR_CRC_WORD)
        return false;
    if (FUSE_REGION(index) == MCXN_FUSE_CFPA(0) && w == MCXN_CFPA_VERSION_WORD)
        return false;
    return true;
}

static void clear_rom_words(uint32_t *page)
{
    for (unsigned int n = MCXN_IFR_CRC_WORD; n < MCXN_IFR_PAGE_WORDS; n++)
        page[n] = 0;
}

static int write_cmpa(const struct mcxn_ifr_io *io, uint32_t w, uint32_t value)
{
    static uint32_t page[MCXN_IFR_PAGE_WORDS];
    int rc;

    read_cmpa(io, page);
    page[w] |= value;
    /* The ROM computes them (RM 8.5: for Develop, the CMAC 0) */
    clear_rom_words(page);

    rc = io->write_cmpa(page);
    if (rc != PB_OK) {
        LOG_ERR("The ROM didn't write the CMPA (%i)", rc);
        return rc;
    }

    read_cmpa(io, page);
    if ((page[w] & value) != value) {
        LOG_ERR("CMPA word %u reads 0x%08x after the write, not 0x%08x", w, page[w], value);
        return -PB_ERR_IO;
    }
    return PB_OK;
}

static int write_cfpa(const struct mcxn_ifr_io *io, uint32_t w, uint32_t value)
{
    static uint32_t page[MCXN_IFR_PAGE_WORDS];
    uint32_t version = 1;
    int rc;

    /* The new page is the newer one with the word set, a version higher */
    if (read_cfpa(io, page))
        version = cfpa_version(page) + 1;
    if (version > MCXN_CFPA_VERSION_MASK) {
        LOG_ERR("The CFPA's page version is at its end");
        return -PB_ERR_IO;
    }

    page[w] |= value;
    /* Never IMG_UPD, CMPA_UPD or DICE_UPD: they burn LC_STATE or a CMAC */
    page[MCXN_CFPA_VERSION_WORD] = version;
    clear_rom_words(page);

    /* The header first: the ROM ignores a page without it, and a board lists
     * it before the CFPA's other words (plat-mcxn.md 4.1) */
    if (!cfpa_has_header(page)) {
        LOG_ERR("The CFPA's header (word 0) comes before word %u", w);
        return -PB_ERR_PARAM;
    }

    /* CFPA_LC_STATE 0 and its inverse 0xff: the OTP's life cycle stands */
    if ((page[0] & 0xffff) != 0xff00) {
        LOG_ERR("CFPA word 0 would be 0x%08x: CFPA_LC_STATE must stay 0", page[0]);
        return -PB_ERR_PARAM;
    }

    rc = io->write_cfpa(page);
    if (rc != PB_OK) {
        LOG_ERR("The ROM didn't write the CFPA (%i)", rc);
        return rc;
    }

    if (!read_cfpa(io, page) || cfpa_version(page) != version || (page[w] & value) != value) {
        LOG_ERR("CFPA word %u reads 0x%08x after the write, version %u, not 0x%08x, %u",
                w,
                page[w],
                cfpa_version(page),
                value,
                version);
        return -PB_ERR_IO;
    }
    return PB_OK;
}

int mcxn_ifr_fuse_write(const struct mcxn_ifr_io *io, uint32_t index, uint32_t value)
{
    int rc = check_index(index);

    if (rc != PB_OK)
        return rc;
    if (!word_writable(index)) {
        LOG_ERR("Fuse 0x%x is the ROM's: pb doesn't write it", index);
        return -PB_ERR_PARAM;
    }

    if (FUSE_REGION(index) == MCXN_FUSE_CMPA(0))
        return write_cmpa(io, FUSE_WORD(index), value);
    return write_cfpa(io, FUSE_WORD(index), value);
}
