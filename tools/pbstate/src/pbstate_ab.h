/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The OS's operations on A/B's area of pb's state (boot.md 3.5, 3.7): it
 * starts a trial, confirms a system, and rolls one back. They change the
 * area in memory and nothing else, and are freestanding: the library
 * (pbstate.c) and a bare metal application use the same ones, each over
 * its own storage and the state's core (boot/pbstate_core.h).
 *
 * pb's side of the same area is the A/B policy (src/boot/policy_ab.c).
 */

#ifndef TOOLS_PBSTATE_PBSTATE_AB_H_
#define TOOLS_PBSTATE_PBSTATE_AB_H_

#include <boot/pb_state_blob.h>
#include <stdint.h>

/* The values are pbstate.h's pbstate_system_t */
#define PBSTATE_AB_SYSTEM_NONE  0
#define PBSTATE_AB_SYSTEM_A     1
#define PBSTATE_AB_SYSTEM_B     2

/* Not a system, or not one the operation takes */
#define PBSTATE_AB_ERR_PARAM    (-1)
/* The enabled system is verified: it isn't rolled back */
#define PBSTATE_AB_ERR_VERIFIED (-2)

/* 1 when the system is the enabled one, and for PBSTATE_AB_SYSTEM_NONE when
 * any is; else 0 */
int pbstate_ab_is_active(const struct pb_ab_state *ab, unsigned int system);

/* 1 when the system is verified, 0 when not; PBSTATE_AB_ERR_PARAM for
 * PBSTATE_AB_SYSTEM_NONE, which has no verified state */
int pbstate_ab_is_verified(const struct pb_ab_state *ab, unsigned int system);

/*
 * Enables a system, or none. With attempts the system is on trial: not
 * verified, and pb counts an attempt down per boot. Without, it is verified
 * at once. The rollback errors are cleared.
 */
int pbstate_ab_switch(struct pb_ab_state *ab, unsigned int system, uint32_t boot_attempts);

/*
 * Marks a system verified. The attempts are the enabled system's trial:
 * confirming it ends the trial, confirming the other one, which a fallback
 * boot runs, leaves the trial going (boot.md 3.5, rules 1 to 3).
 * PBSTATE_AB_SYSTEM_NONE changes nothing.
 */
int pbstate_ab_set_verified(struct pb_ab_state *ab, unsigned int system);

/* A system is neither enabled nor verified */
int pbstate_ab_invalidate(struct pb_ab_state *ab, unsigned int system);

/* Ends the enabled system's trial with no attempts left: pb rolls back at
 * the next boot. PBSTATE_AB_ERR_VERIFIED when the enabled system is
 * verified */
int pbstate_ab_force_rollback(struct pb_ab_state *ab);

#endif // TOOLS_PBSTATE_PBSTATE_AB_H_
