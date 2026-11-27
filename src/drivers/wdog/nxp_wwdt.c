/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * NXP's windowed watchdog (MCX N RM Rev. 7, chapter 51). A 24-bit down
 * counter behind a fixed divide by 4; WDEN, WDRESET and LOCK are set once
 * and cleared only by a reset. A feed is AAh then 55h to FEED, with no
 * other access to the WWDT in between: pb enables no interrupt, so nothing
 * can come between the two writes.
 */

#include <drivers/wdog/nxp_wwdt.h>
#include <pb/mmio.h>
#include <pb/mmio_poll.h>
#include <pb/pb.h>

#define WWDT_MOD         0x00
#define WWDT_MOD_WDEN    (1u << 0)
#define WWDT_MOD_WDRESET (1u << 1)
#define WWDT_MOD_LOCK    (1u << 5)
#define WWDT_TC          0x04
#define WWDT_FEED        0x08
#define WWDT_TV          0x0c
#define WWDT_TC_MAX      0xffffffu

int nxp_wwdt_init(uintptr_t base, unsigned int clock_hz, unsigned int timeout_s)
{
    uint64_t count = (uint64_t)(clock_hz / 4) * timeout_s;
    const uint32_t mod = WWDT_MOD_WDEN | WWDT_MOD_WDRESET | WWDT_MOD_LOCK;

    /* The counter's least is FFh (RM 51.3) */
    if (count < 0xff || count > WWDT_TC_MAX)
        return -PB_ERR_PARAM;

    mmio_write_32(base + WWDT_TC, (uint32_t)count);
    mmio_write_32(base + WWDT_MOD, mod);
    /* A feed starts it: until then WDEN alone doesn't count (RM 51.6.1.4) */
    nxp_wwdt_kick(base);

    if ((mmio_read_32(base + WWDT_MOD) & mod) != mod)
        return -PB_ERR_IO;

    /* The registers are synchronised to WDCLK: a counter that leaves its
     * reset value FFh counts (the SDK's WWDT_Init() waits for the same) */
    for (unsigned int i = 0; i < MMIO_POLL_HANDSHAKE; i++) {
        if (mmio_read_32(base + WWDT_TV) != 0xff)
            return PB_OK;
    }

    return -PB_ERR_TIMEOUT;
}

void nxp_wwdt_kick(uintptr_t base)
{
    mmio_write_32(base + WWDT_FEED, 0xaa);
    mmio_write_32(base + WWDT_FEED, 0x55);
}
