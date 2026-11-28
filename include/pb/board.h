/**
 * \file board.h
 *
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * A board is data: what is on the PCB and what the product decides. Each
 * board defines 'board'. main() calls console_init() between
 * plat_early_init() and plat_init(), which maps the board's mmap (board.md
 * 2.8), then src/board.c sets up the rest in this order:
 *
 *  1. The keys and   The platform's plat_rot and plat_slc (pb/plat.h), the
 *     the life cycle latter with slc_fuses: before anything that can fail, so
 *                    that command mode knows whether to ask for authentication
 *  2. init()         Hardware: storage
 *  3. ptbl           The partition table
 *  4. boot_policy    The boot source policy
 *  5. install        The installed source's slot and partitions
 *                    (CONFIG_BOOT_INSTALL), after the policy marked its
 *                    candidates bootable
 *     pb_copies      pb's two copies and the trial update's record
 *                    partition (CONFIG_PB_COPIES)
 *  6. late_init()    What needs the partitions
 *  7. boot_handover  The handover, and its delivery
 *
 * Command mode sets up nothing of the board's: its USB is the platform's
 * (plat_cm_init()) and its transport is linked (board.md 4.1, 4.2).
 *
 * One member per concept (board.md 1). ptbl, boot_policy, boot_handover and
 * boot_delivery are objects: a module's functions and the board's
 * configuration for it, made by the module's macro. src/board.c calls
 * through them and knows no module.
 *
 * Hooks are optional (NULL), the rest is required unless it says otherwise.
 *
 * What is required is checked before it is used (board.md 3). board_setup():
 * image_regions first, slc_fuses by slc_init(), boot_policy, install and
 * boot_handover when their step comes, a GPT's layouts by its driver. A failed check is a
 * failed step, -PB_ERR_PARAM: no boot from storage, and the handover is still
 * set up when its own data passed. cm_board_init(): name, password_auth.
 * A failed check there means no command mode, and pb resets.
 */

#ifndef INCLUDE_PB_BOARD_H
#define INCLUDE_PB_BOARD_H

#include <boot/handover.h>
#include <boot/image_regions.h>
#include <boot/install.h>
#include <boot/pb_copies.h>
#include <boot/policy.h>
#include <config.h>
#include <pb/mmu.h>
#include <pb/ptbl.h>
#include <stddef.h>
#include <stdint.h>
#include <uuid.h>

struct slc_fuse;

struct board {
    const char *name; /*!< The board id in command mode, 1 to 16 characters */

    void (*console_init)(void); /*!< The debug UART: clock, pads, console_init() */

    /* Memory the board reaches and the platform didn't map (board.md 2.8):
     * PB_MAP_DEVICE(), PB_MAP_MEMORY_RO() and PB_MAP_MEMORY_RW() entries,
     * then PB_MAP_END (pb/mmu.h). Read once by pb_mmu_init() in plat_init(),
     * before any other member but console_init(), and checked there: a
     * region that breaks a rule fails plat_init(). Not read on an arch
     * without an MMU. Absent: the board reaches what the platform maps */
    const struct pb_mmap_region *mmap;

    /* The configuration fuses slc_set_configuration() sets after the
     * platform's own (the SRK hash), by the platform's fuse index macro
     * (pb/slc.h). Absent: none. The keys' revocation and the life cycle are
     * the platform's, plat_rot and plat_slc (pb/plat.h) */
    const struct slc_fuse *slc_fuses;
    size_t slc_fuses_length;

    int (*init)(void); /*!< Hardware: storage */

    /* The partition table: PTBL_GPT(), PTBL_STATIC() or PTBL_STATIC_MAPPED().
     * Absent: init() created the partitions, or there are none. A GPT has
     * at least one layout */
    struct ptbl ptbl;

    /* The partitions a host may read in bulk (command-mode.md 5.3, F-083):
     * only those that can't hold a secret, by UUID. A device or a partition
     * of any table, also one an install makes. Absent: none */
    const unsigned char *const *readable_parts;
    size_t readable_parts_length;

    /* The boot source policy: BOOT_POLICY_FIXED(), BOOT_POLICY_CHAIN() or
     * BOOT_POLICY_AB() */
    struct boot_policy boot_policy;

#ifdef CONFIG_BOOT_INSTALL
    /* The installed source (board.md 2.10): the execution slot and the
     * partitions installed into it, the policy's candidates. Absent: none.
     * Only with CONFIG_BOOT_INSTALL, which speculative mode excludes: a
     * board can't build both */
    const struct boot_install *install;
#endif

#ifdef CONFIG_PB_COPIES
    /* pb's two copies and the trial update's record partition (board.md
     * 2.11). Absent: none */
    const struct boot_pb_copies *pb_copies;
#endif

    int (*late_init)(void); /*!< After the partition table and the policy */

    /* The handover: BOOT_HANDOVER_IMAGE() or BOOT_HANDOVER_FH() */
    struct boot_handover boot_handover;
    /* Its delivery: BOOT_DELIVERY_TFA(). Absent: directly */
    struct boot_delivery boot_delivery;

    /* The image data regions, the only memory an image's parts are loaded
     * into: BOOT_IMAGE_REGION() entries, then BOOT_IMAGE_REGION_END
     * (boot/image_regions.h). None holds anything of pb's. Absent: nothing is
     * loaded, and only a partition that is booted in place boots */
    const struct boot_image_region *image_regions;

    int (*early_boot)(void); /*!< Before the image is loaded */
    /* Before the jump. The verified header: boot_image_get_bpak_header()
     * (boot/image_helpers.h) */
    int (*late_boot)(uuid_t boot_part_uu);

    /* The kernel command line is the handover's: 'bootargs' in its
     * configuration (boot/image.h, boot/fh.h) */

    int (*status)(uint8_t *buf, size_t *length); /*!< NULL: "Board status OK!" */
    /* The board's commands are named commands, not a member (pb/command.h,
     * D-076) */
    /* Required with CONFIG_CM_AUTH_PASSWORD */
    int (*password_auth)(const char *password, size_t length);
};

/** The board pb is built for, defined by the board */
extern const struct board board;

/**
 * Set up the board, steps 1-7 above
 *
 * @return PB_OK on success or a negative number
 */
int board_setup(void);

/**
 * Report a failure of the board's that the boot goes on without (board.md
 * 2.3): what init() or late_init() logged and didn't fail on, because
 * neither the boot nor its security rests on it. The next stage finds
 * 'board-degraded' in pb's status in the handover (boot.md 5.6). One entry
 * for every board: what it stands for is in the log and in status().
 *
 * Valid in init(), late_init() and early_boot(). pb's information is
 * collected after early_boot(), so a call from late_boot() comes too late
 * for the boot it is called in. It holds until the reset.
 */
void board_report_degraded(void);

#endif // INCLUDE_PB_BOARD_H
