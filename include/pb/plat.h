/**
 * \file plat.h
 *
 * Punch BOOT
 *
 * Copyright (C) 2020 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The platform contract: doc/interfaces/platform.md (D-030). What each function
 * must do, from when it may be called and what a failure means is there;
 * the comments here are the short form.
 */

#ifndef INCLUDE_PB_PLAT_H_
#define INCLUDE_PB_PLAT_H_

#include <pb-tools/wire.h>
#include <pb/pb.h>
#include <stdbool.h>
#include <uuid.h>

struct rot_config;
struct slc_ops;

/** Where the boot ROM (or a debugger) loaded pb from */
enum pb_boot_source_kind {
    PB_BOOT_SOURCE_UNKNOWN = 0, /*!< The platform can't tell */
    PB_BOOT_SOURCE_STORAGE, /*!< A bio partition, see part_uu */
    PB_BOOT_SOURCE_USB, /*!< ROM serial download over USB (uuu, blhost, ...) */
    PB_BOOT_SOURCE_UART, /*!< ROM serial download over UART */
    PB_BOOT_SOURCE_DEBUGGER, /*!< Loaded over JTAG/SWD */
};

struct pb_boot_source {
    enum pb_boot_source_kind kind;
    uuid_t part_uu; /*!< STORAGE: the bio partition (boot slot) pb was loaded from */
};

/** Why the SoC was reset, in a form that is the same on every platform */
enum pb_boot_reason_kind {
    PB_BOOT_REASON_UNKNOWN = 0, /*!< No cause the platform knows, or one without a kind */
    PB_BOOT_REASON_POR, /*!< Power on, brown-out */
    PB_BOOT_REASON_WDOG, /*!< Any watchdog, also a system controller's or the ROM's */
    PB_BOOT_REASON_SW, /*!< Software reset, e.g. the OS's reboot */
    PB_BOOT_REASON_DEBUG, /*!< JTAG/SWD */
    PB_BOOT_REASON_FAULT, /*!< Thermal, lockup, ECC, tamper, ... */
};

struct pb_boot_reason {
    enum pb_boot_reason_kind kind; /*!< Portable: for the core and the boards */
    uint32_t raw; /*!< The SoC's value, documented in the platform header */
    const char *name; /*!< For the banner and the log, never NULL */
};

/** The TrustZone DRAM filter (doc/interfaces/platform.md 4.3) */
enum plat_tz_dram_filter {
    PLAT_TZ_DRAM_NONE, /*!< No TrustZone, e.g. a Cortex-M core */
    PLAT_TZ_DRAM_LATER_STAGE, /*!< Owned by a later stage, e.g. BL31 through a
                                   system controller */
    PLAT_TZ_DRAM_ACTIVE, /*!< Set up by pb */
    PLAT_TZ_DRAM_BYPASSED, /*!< The SoC has one, and it doesn't check DRAM
                                accesses, or pb's set up of it failed */
};

/** The SoC's crypto engine, not a software backend (doc/interfaces/platform.md
 * 3.8, D-086) */
enum plat_crypto_engine {
    PLAT_CRYPTO_ENGINE_NONE, /*!< No engine, or its option is off */
    PLAT_CRYPTO_ENGINE_OK, /*!< Set up, its operations registered */
    PLAT_CRYPTO_ENGINE_FAILED, /*!< Its option is on and it didn't come up */
};

/** The SoC's hardware RNG, which pb instantiates for a next stage in the
 * normal world (doc/interfaces/platform.md 3.8, 4.5, F-427) */
enum plat_rng {
    PLAT_RNG_NONE, /*!< Not pb's to set up, or its option is off */
    PLAT_RNG_OK, /*!< Instantiated */
    PLAT_RNG_FAILED, /*!< Its option is on and it isn't instantiated */
};

/**
 * What plat_init() recorded of what it couldn't fail on, for the boot's
 * preconditions and for command mode's log (doc/interfaces/platform.md 2.3,
 * 3.8). A platform without a field's feature reports it as absent:
 * PLAT_TZ_DRAM_NONE, false, PLAT_CRYPTO_ENGINE_NONE, PLAT_RNG_NONE.
 */
struct plat_status {
    enum plat_tz_dram_filter tz_dram_filter;
    bool wdog_armed; /*!< false also without CONFIG_ENABLE_WATCHDOG */
    enum plat_crypto_engine crypto_engine; /*!< The SoC's engine only */
    bool rom_log; /*!< The ROM's logs were found */
    enum plat_rng rng; /*!< The boot goes on without it */
};

/**
 * The first platform setup, called once by main() after arch_init(), before
 * board.console_init(). Afterwards the tick counts and log_time_start() has
 * been called, the watchdog is armed (CONFIG_ENABLE_WATCHDOG), timers the
 * SoC arms out of reset are disabled, the ROM's state that later code
 * overwrites is saved and the reset reason is read (not cleared). No DRAM the
 * ROM didn't set up, no MMU. Short: it is on every boot.
 *
 * @return PB_OK, or a negative number for what can't be recovered from:
 *         main() resets
 */
int plat_early_init(void);

/**
 * The rest of the platform, called once by main() after
 * board.console_init(): the core clocks, fuse access, DRAM, the TrustZone
 * DRAM filter, then the MMU, the SoC's crypto engine.
 *
 * @return PB_OK, also when something command mode doesn't need failed: it
 *         is recorded for the boot's preconditions, which refuse a boot
 *         whose security depends on it (no silent boot); a negative number
 *         when command mode's prerequisites (DRAM, MMU, its clocks, fuses)
 *         are missing: main() resets
 */
int plat_init(void);

/**
 * Reset the SoC. Works from the first instruction after arch_init(), also
 * before plat_early_init() and without CONFIG_ENABLE_WATCHDOG. Does not
 * return.
 */
void plat_reset(void) __attribute__((noreturn));

/**
 * A free-running microsecond counter from an arbitrary start. It wraps
 * modulo 2^32 (71.6 minutes): use differences (now - start) only. Valid from
 * plat_early_init(); the platform header states its accuracy.
 *
 * @return The tick in microseconds
 */
uint32_t plat_get_us_tick(void);

/**
 * Restart the watchdog. Cheap and safe at any time, also before it is armed
 * and without CONFIG_ENABLE_WATCHDOG. The core calls it where work makes
 * progress (a chunk loaded, before the jump, command mode's loop), never
 * from pb_delay_*() or pb_timeout_*().
 */
void plat_wdog_kick(void);

/**
 * Why the SoC was reset, as plat_early_init() read it: valid from there. The
 * platform doesn't clear the SoC's status, the OS reads the same registers.
 * Where the status is sticky the kind is the highest priority cause since it
 * was last cleared, not the cause of this reset; the platform header has the
 * raw values, the priority and which causes survive a reset
 * (doc/interfaces/platform.md 3.4). The raw value is not on the wire.
 *
 * @param[out] reason The kind, the SoC's value and a name. Filled in also
 *                    when the call fails: PB_BOOT_REASON_UNKNOWN and a name
 *
 * @return PB_OK, or a negative number when the platform could not read it
 */
int plat_get_boot_reason(struct pb_boot_reason *reason);

/**
 * What plat_init() recorded: the state of what the boot's security and
 * availability rest on. Valid from plat_init(). The core decides what a
 * state means for a boot (boot(), doc/interfaces/platform.md 2.3): a
 * bypassed DRAM filter and a crypto engine that failed refuse it, a
 * watchdog that didn't arm is reported to the next stage.
 *
 * @param[out] status Every field is set
 */
void plat_get_status(struct plat_status *status);

/**
 * The UUID namespace of the platform, 16 bytes: a constant. device_uuid()
 * derives the device UUID from it and the SoC's unique id, the host sees
 * that UUID and command mode's tokens are signed over it. It must never
 * change: it is fixed like the wire (doc/interfaces/platform.md 3.6, 3.7).
 * A new platform generates its own once, at random.
 */
extern const char *platform_ns_uuid;

/**
 * The SoC's unique id, at most 16 bytes, the same for the life of the
 * device. Valid from plat_init(). device_uuid() derives the device UUID from
 * it and platform_ns_uuid: its bytes, their order and number must never
 * change (doc/interfaces/platform.md, the device identity).
 *
 * @param[out] output Unique data output
 * @param[inout] length Size of output buffer and result length
 *
 * @return PB_OK on success or a negative number
 */
int plat_get_unique_id(uint8_t *output, size_t *length);

/**
 * Where pb was loaded from
 *
 * Every boot slot is a bio partition, whatever the medium: eMMC boot
 * partitions, regions of a NOR flash or offsets in internal flash. So any
 * number of slots (A/B, primary/backups/factory) is described by the
 * partition's UUID, and its name says what it is. Only the platform knows how
 * its ROM reports this; drivers only report facts about their device.
 *
 * @param[out] src Boot source. kind is PB_BOOT_SOURCE_UNKNOWN when the
 *                 platform can't tell this time.
 *
 * @return PB_OK on success, -PB_ERR_NOT_SUPPORTED if the platform doesn't
 *         implement it
 */
int plat_get_boot_source(struct pb_boot_source *src);

/**
 * Set up the USB device port command mode uses: its clocks, its power, its
 * PHY and its controller, so that the transport can start. Called once, when
 * command mode starts, never on the boot path (D-023). Which of the SoC's
 * ports is the platform's Kconfig choice, made in the board's defconfig. It
 * relies on what plat_init() set up and on nothing of the board's: command
 * mode also runs after a failed board_setup(). Mandatory with CONFIG_CM
 * (doc/interfaces/platform.md 3.10).
 *
 * @return PB_OK, or a negative number: no command mode, and pb resets
 */
int plat_cm_init(void);

/** What the SoC is and how it runs (doc/interfaces/platform.md 3.11) */
struct pb_plat_info {
    const char *soc; /*!< The SoC variant, e.g. "i.MX8QXP" */
    const char *rev; /*!< Its silicon revision, e.g. "B0"; "unknown" when the SoC doesn't say */
    uint32_t cpu_hz; /*!< The clock of the cores pb runs on; 0: unknown */
    uint32_t mem_hz; /*!< The DRAM's clock, half a DDR memory's data rate; 0: none set up */
};

/**
 * Describe the SoC: its variant and revision, the core's and the DRAM's
 * clock as they run, and its specifics as text. Valid from plat_init(). The
 * core logs it right after plat_init() and answers the named command 'info'
 * with it, asking again at each call. It changes nothing and waits for
 * nothing: it is on the boot path (doc/interfaces/platform.md 3.11, D-077).
 *
 * @param[out] info The SoC; its strings stay valid until the next call
 * @param[out] extra The SoC's specifics: its other firmware, the boot
 *                   configuration, the temperature. Lines that end in '\n',
 *                   NUL terminated; "" when there is nothing. A line that
 *                   doesn't fit is left out whole
 * @param[in] extra_size The room in extra, with the NUL
 *
 * @return PB_OK, or a negative number when the platform couldn't read it
 */
int plat_get_info(struct pb_plat_info *info, char *extra, size_t extra_size);

/**
 * The SoC's key revocation (pb/rot.h): the revoke bit of key slot n, shared
 * with the ROM. Valid from plat_init(). A SoC whose revocation pb doesn't
 * support has read_key_status all the same: without it no key can be used
 * (doc/interfaces/platform.md 4.1).
 */
extern const struct rot_config plat_rot;

/**
 * The SoC's life cycle operations and its fuse access (pb/slc.h). Valid from
 * plat_init(). They only read and write fuses: the rules are slc.c's, and the
 * configuration fuses are the board's, board.slc_fuses
 * (doc/interfaces/platform.md 4.2).
 */
extern const struct slc_ops plat_slc;

/**
 * Lock, until the next reset, what only pb may change: key revocation, the
 * fuses that reopen a closed device, the controls the SoC can lock for the
 * boot's lifetime. Called by the core right before the jump, after the last
 * moment command mode could use them. A platform with nothing to lock
 * returns PB_OK (doc/interfaces/platform.md 4.4).
 *
 * @return PB_OK, or a negative number: the boot doesn't jump
 */
int plat_lockdown(void);

/**
 * pb's two copies (platform.md 5.5, D-102): the facts the core's step and
 * the trial update need. With CONFIG_PB_COPIES only.
 */
struct plat_pb_copies {
    bool preferred; /*!< The running copy is the one the ROM prefers */
    bool configured; /*!< The ROM's choice is on and covers the copies' room */
    size_t length; /*!< The running copy's bytes: the image, its header, its signature */
    uint32_t rom_word; /*!< A word of the ROM's a trial's failure may change, or 0 */
};

/**
 * The two copies as the platform sees them now (platform.md 5.5). Read again
 * at each call. Valid after plat_init().
 *
 * @param[out] out The facts
 *
 * @return PB_OK, or -PB_ERR_*: no step and no trial in this boot
 */
int plat_pb_copies(struct plat_pb_copies *out);

/**
 * Have the ROM boot the other copy for this one boot (platform.md 5.5).
 * With CONFIG_PB_TRIAL_UPDATE only. It leaves the hardware as plat_reset()
 * does, and doesn't return on success.
 *
 * @return -PB_ERR_STATE when the running copy isn't the preferred one or the
 *         ROM's choice isn't configured, or another -PB_ERR_*
 */
int plat_pb_copy_start(void);

#endif // INCLUDE_PB_PLAT_H_
