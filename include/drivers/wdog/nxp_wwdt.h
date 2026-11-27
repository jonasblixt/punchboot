/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * NXP's windowed watchdog (WWDT), as on the LPC and MCX parts (MCX N RM
 * Rev. 7, chapter 51).
 */

#ifndef INCLUDE_DRIVERS_WDOG_NXP_WWDT_H
#define INCLUDE_DRIVERS_WDOG_NXP_WWDT_H

#include <stdint.h>

/**
 * Arms the watchdog: a reset 'timeout_s' after the last kick, no window, no
 * warning interrupt, locked. WDEN, WDRESET and LOCK can't be cleared before
 * the next reset, so the next stage finds it running and must kick it.
 *
 * @param[in] base The WWDT's registers
 * @param[in] clock_hz Its clock (WDCLK), before the fixed divide by 4
 * @param[in] timeout_s The time-out, in seconds
 *
 * @return PB_OK, -PB_ERR_PARAM for a time-out the 24-bit counter can't
 *         hold at this clock, -PB_ERR_IO when the watchdog doesn't read
 *         back as armed, -PB_ERR_TIMEOUT when its counter doesn't count
 */
int nxp_wwdt_init(uintptr_t base, unsigned int clock_hz, unsigned int timeout_s);

/** Reloads the counter: the feed sequence, AAh then 55h */
void nxp_wwdt_kick(uintptr_t base);

#endif
