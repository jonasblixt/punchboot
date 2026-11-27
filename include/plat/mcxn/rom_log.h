/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The MCX N's log 'rom' (pb/log_source.h): what the ROM and the SoC record
 * about this boot and the resets before it, as pb found it at its start.
 * pb reads the registers once, in plat_early_init(), and clears none of
 * them: the next stage reads the same.
 */

#ifndef INCLUDE_PLAT_MCXN_ROM_LOG_H
#define INCLUDE_PLAT_MCXN_ROM_LOG_H

#include <stddef.h>
#include <stdint.h>

struct mcxn_rom_state {
    uint32_t boot_log[4]; /*!< SYSCON ELS_AS_BOOT_LOG0 to 3, the ROM's (SRM 11.4.1.131) */
    uint32_t srs; /*!< CMC SRS: this reset */
    uint32_t ssrs; /*!< CMC SSRS: the resets since the last cold reset */
    uint32_t mr0; /*!< CMC MR0: ISPMODE_n at the reset */
    uint32_t itrc_status; /*!< ITRC STATUS: inputs 0 to 15, the outputs; cleared at POR */
    uint32_t itrc_status1; /*!< ITRC STATUS1: inputs 16 to 47 */
    uint32_t vd_stat; /*!< SPC VD_STAT: the voltage detectors' flags */
};

/**
 * The state as text, the log's
 *
 * @param[in] state The registers
 * @param[out] out The text, NUL terminated
 * @param[in,out] out_len The room at out; then the text's length without
 *                the NUL
 *
 * @return PB_OK, or -PB_ERR_BUF_TOO_SMALL when it didn't fit: out then has
 *         what did, whole lines
 */
int mcxn_rom_log_decode(const struct mcxn_rom_state *state, char *out, size_t *out_len);

/**
 * Keeps a copy of the state and registers the log 'rom'
 *
 * @return log_source_register()'s result
 */
int mcxn_rom_log_init(const struct mcxn_rom_state *state);

#endif
