/*
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Checks what pb handed over (the registers and pb's block, boot.md 5.4,
 * the CPU's state) and reports it on the console, one line
 * per check, then does what the image was built for (APP_MODE_*):
 *
 *   good      mark the system verified, then reset into pb's command mode
 *   noverify  don't mark it, reset (pb boots it again, a boot attempt)
 *   hang      stop petting the watchdog
 *   boottime  time the warm reset to its own entry APP_BOOT_RUNS times, with
 *             a clock that runs through the reset (APP_BOOT_RUNS runs)
 *
 * Every line starts with "MCUTEST ", tests/ parses them.
 */

#include <boot/pb_handover.h>

#include "app.h"

/* .data, start.S writes it before .bss is cleared */
struct entry_state entry __attribute__((section(".data"))) = { 0 };

static unsigned int checks_run;
static unsigned int checks_failed;

/* Cortex-M registers */
#define SCB_ICSR     0xe000ed04
#define SCB_VTOR     0xe000ed08
#define SCB_CCR      0xe000ed14
#define SYST_CSR     0xe000e010
#define NVIC_ISER0   0xe000e100
#define MPU_CTRL     0xe000ed94
#define DEMCR        0xe000edfc
#define DWT_CTRL     0xe0001000
#define DWT_CYCCNT   0xe0001004
#define SCB_CACR     0xe000ef9c

#define CCR_DC       (1u << 16)
#define CCR_IC       (1u << 17)
#define CACR_FORCEWT (1u << 2)
#define NVIC_ISER_N  8

void print(const char *s)
{
    while (*s) {
        if (*s == '\n')
            board_putc('\r');
        board_putc(*s++);
    }
}

void print_hex(uint32_t v)
{
    static const char digits[] = "0123456789abcdef";

    print("0x");
    for (int i = 28; i >= 0; i -= 4)
        board_putc(digits[(v >> i) & 0xf]);
}

void print_dec(uint32_t v)
{
    char buf[11];
    int i = sizeof(buf) - 1;

    buf[i] = 0;
    do {
        buf[--i] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    print(&buf[i]);
}

void check(const char *name, bool pass, const char *detail, uint32_t value)
{
    checks_run++;
    if (!pass)
        checks_failed++;

    print("MCUTEST CHECK ");
    print(name);
    print(pass ? " PASS " : " FAIL ");
    print(detail);
    print(" ");
    print_hex(value);
    print("\n");
}

static void info(const char *name, const char *detail, uint32_t value)
{
    print("MCUTEST INFO ");
    print(name);
    print(" ");
    print(detail);
    print(" ");
    print_hex(value);
    print("\n");
}

void delay_ms(uint32_t ms)
{
    uint32_t per_ms = board_core_hz() / 1000;

    for (uint32_t i = 0; i < ms; i++) {
        uint32_t start = mmio_read_32(DWT_CYCCNT);

        while (mmio_read_32(DWT_CYCCNT) - start < per_ms)
            ;
        if ((i % 100) == 0 && APP_KICK_WDOG)
            board_wdog_kick();
    }
}

/* An exception or interrupt: the image enables none */
void unexpected_exception(uint32_t ipsr)
{
    print("MCUTEST FAIL unexpected exception ");
    print_dec(ipsr & 0x1ff);
    print("\n");
    for (;;)
        ;
}

static bool is_name(const char *s, char *system)
{
    if ((s[0] == 'A' || s[0] == 'B') && s[1] == 0) {
        *system = s[0];
        return true;
    }
    return false;
}

static bool uuid_equal(const uint8_t *a, const uint8_t *uu)
{
    for (int i = 0; i < 16; i++) {
        if (a[i] != uu[i])
            return false;
    }
    return true;
}

/* The block pb writes for this board: its header, the entry's, pb's
 * structure and the padding to the next multiple of 8 */
#define BLOCK_SIZE                                                          \
    (sizeof(struct pb_handover_header) + sizeof(struct pb_handover_entry) + \
     ((sizeof(struct pb_handover_info) + 7) & ~(size_t)7))

/* zlib's CRC-32, bit by bit: the block's, with its own field as 0 */
static uint32_t block_crc32(const uint8_t *block, uint32_t size)
{
    uint32_t crc = 0xffffffff;

    for (uint32_t i = 0; i < size; i++) {
        uint8_t byte = block[i];

        if (i >= offsetof(struct pb_handover_header, crc32) &&
            i < offsetof(struct pb_handover_header, crc32) + 4)
            byte = 0;

        crc ^= byte;
        for (int bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xedb88320 & (0u - (crc & 1)));
    }
    return ~crc;
}

/* The entry after 'last' in the block, the first one with NULL, or NULL at
 * its end: an entry starts at the next multiple of 8 after the one before
 * it */
static const struct pb_handover_entry *next_entry(const struct pb_handover_header *ho,
                                                  const struct pb_handover_entry *last)
{
    uint32_t end = (uint32_t)ho + ho->size;
    uint32_t at;

    if (last)
        at = ((uint32_t)last + last->hdr_size + last->size + 7) & ~7u;
    else
        at = (uint32_t)ho + ho->hdr_size;

    const struct pb_handover_entry *e = (const struct pb_handover_entry *)at;

    if (at + sizeof(*e) > end || e->hdr_size < sizeof(*e) || e->hdr_size > end - at ||
        e->size > end - at - e->hdr_size)
        return NULL;
    return e;
}

/*
 * The block pb handed over (boot.md 5.4, include/boot/pb_handover.h): its
 * header and its CRC-32 as a receiver checks them, and its one entry, pb's
 * structure. NULL when there is none to read. The block is only read where
 * the registers say it is the board's region, which is RAM: an image that
 * pb started with other registers reports that and doesn't fault.
 */
static const struct pb_handover_info *block_checks(void)
{
    const struct pb_handover_header *ho = (const struct pb_handover_header *)entry.r0;
    const struct pb_handover_entry *found = NULL;
    uint32_t entries = 0;
    bool sizes;

    /* pb's registers, the same on every arch */
    check("ho-r0", entry.r0 == APP_HO_REGION_BASE, "r0", entry.r0);
    check("ho-r1", entry.r1 == PB_HANDOVER_MAGIC, "r1", entry.r1);
    check("ho-r2", entry.r2 == 0, "r2", entry.r2);
    check("ho-r3", entry.r3 == 0, "r3", entry.r3);

    if (entry.r1 != PB_HANDOVER_MAGIC || entry.r0 != APP_HO_REGION_BASE) {
        check("ho-magic", false, "not read", 0);
        return NULL;
    }

    check("ho-magic", ho->magic == PB_HANDOVER_MAGIC, "magic", ho->magic);
    check("ho-version", ho->version == PB_HANDOVER_VERSION, "version", ho->version);
    check("ho-hdr-size", ho->hdr_size == sizeof(*ho), "hdr_size", ho->hdr_size);
    sizes = ho->size >= sizeof(*ho) && ho->size <= APP_HO_REGION_SIZE && (ho->size % 8) == 0;
    /* The image is built from the tree whose pb it tests, so it knows the
     * block to the byte. An image in the field reads what the sizes say */
    check("ho-size", sizes && ho->size == BLOCK_SIZE, "size", ho->size);

    if (ho->magic != PB_HANDOVER_MAGIC || ho->hdr_size != sizeof(*ho) || !sizes) {
        check("ho-crc32", false, "not read", 0);
        return NULL;
    }

    check("ho-crc32", block_crc32((const uint8_t *)ho, ho->size) == ho->crc32, "crc32", ho->crc32);

    for (const struct pb_handover_entry *e = next_entry(ho, NULL); e; e = next_entry(ho, e)) {
        entries++;
        if (e->tag == PB_HANDOVER_TAG_INFO && !found)
            found = e;
    }

    check("ho-entries", entries == 1, "entries", entries);
    check("ho-entry", found != NULL, "tag", PB_HANDOVER_TAG_INFO);

    if (!found)
        return NULL;

    /* The data follows the entry's header, whose size the entry says: 8 in
     * this version of the block */
    check("ho-entry-hdr-size", found->hdr_size == sizeof(*found), "hdr_size", found->hdr_size);

    /* pb's structure of this tree, no smaller and no larger */
    check("ho-data-size", found->size == sizeof(struct pb_handover_info), "size", found->size);

    if (found->hdr_size != sizeof(*found) || found->size < sizeof(struct pb_handover_info))
        return NULL;

    return (const struct pb_handover_info *)((const uint8_t *)found + found->hdr_size);
}

/* pb's information in pb's structure (boot.md 5.6) */
static void handover_checks(const struct pb_handover_info *h, char *system)
{
    uint32_t length = 0;

    if (h == NULL) {
        check("system-name", false, "no structure", 0);
        check("system-uuid", false, "no structure", 0);
        return;
    }

    check("system-name", is_name(h->system_name, system), "first byte", (uint8_t)h->system_name[0]);
    if (*system != '?') {
        const uint8_t *uu = (*system == 'A') ? board_sys_a_uuid : board_sys_b_uuid;
        check("system-uuid",
              uuid_equal(h->boot_partition_uuid, uu),
              "first bytes",
              (uint32_t)h->boot_partition_uuid[0] << 24 | h->boot_partition_uuid[1] << 16 |
                  h->boot_partition_uuid[2] << 8 | h->boot_partition_uuid[3]);
    } else {
        check("system-uuid", false, "no system", 0);
    }

    check(
        "boot-mode", h->boot_mode <= PB_HANDOVER_BOOT_MODE_SPECULATIVE, "boot_mode", h->boot_mode);
    check("keys", h->no_of_available_keys <= PB_HANDOVER_MAX_KEYS, "keys", h->no_of_available_keys);

    while (length < sizeof(h->version) && h->version[length])
        length++;
    check("version", length > 0 && length < sizeof(h->version), "length", length);

    info("slc", "slc", (uint32_t)h->slc);
    info("active-key", "key id", h->active_key);
    info("status", "status", h->status);
    if (length < sizeof(h->version)) {
        print("MCUTEST VERSION ");
        print(h->version);
        print("\n");
    }
}

static void entry_checks(char *system)
{
    uint32_t iser = 0;
    uint32_t wdog_ms = 0;

    *system = '?';
    handover_checks(block_checks(), system);
    /* Read: a next stage started without pb finds no block (boot.md 5.4) */
    if (entry.r0 == APP_HO_REGION_BASE)
        ((struct pb_handover_header *)entry.r0)->magic = 0;
    check("vtor", mmio_read_32(SCB_VTOR) == (uint32_t)vectors, "VTOR", mmio_read_32(SCB_VTOR));
    check("msp", entry.msp == (uint32_t)&_stack_top, "MSP", entry.msp);
    check("control", entry.control == 0, "CONTROL", entry.control);
    check("faultmask", entry.faultmask == 0, "FAULTMASK", entry.faultmask);

    for (unsigned int i = 0; i < NVIC_ISER_N; i++)
        iser |= mmio_read_32(NVIC_ISER0 + 4 * i);
    check("nvic", iser == 0, "ISER (or of all)", iser);
    check("systick", (mmio_read_32(SYST_CSR) & 1) == 0, "SYST_CSR", mmio_read_32(SYST_CSR));
    check("pending", (mmio_read_32(SCB_ICSR) & 0x1ff000) == 0, "ICSR", mmio_read_32(SCB_ICSR));
    check("watchdog", board_wdog_running(&wdog_ms), "timeout ms", wdog_ms);

    /* include/pb/arch.h: interrupts masked, the D-cache and the MPU off,
     * CACR.FORCEWT at its reset value, clear (F-210) */
    check("primask", entry.primask == 1, "PRIMASK", entry.primask);
    check("dcache", (mmio_read_32(SCB_CCR) & CCR_DC) == 0, "CCR", mmio_read_32(SCB_CCR));
    check("mpu", mmio_read_32(MPU_CTRL) == 0, "MPU_CTRL", mmio_read_32(MPU_CTRL));
    check("cacr-forcewt",
          (mmio_read_32(SCB_CACR) & CACR_FORCEWT) == 0,
          "CACR",
          mmio_read_32(SCB_CACR));
    info("basepri", "BASEPRI", entry.basepri);
    info("icache", "CCR IC (bit 17)", mmio_read_32(SCB_CCR) & CCR_IC);

    board_checks();
}

#if APP_MODE_BOOTTIME
/* The persistent words: a magic, the clock at the reset request (us, 32 bit
 * is enough for a boot) and the runs so far */
#define BOOTTIME_MAGIC    0x50424254 /* "PBBT" */
/* The longest a boot can take without a watchdog to bound it */
#define BOOTTIME_LIMIT_US (60u * 1000000u)

/*
 * The words describe the reset this image asked for, and only until its next
 * entry: they are read and cleared first. Words that a series left when it
 * didn't end (a reset that didn't come back here, the board reset or powered
 * in between) gave the next series' first boot the old reset's clock: one
 * boot of 3262 s (F-171). A time longer than a boot can take, the watchdog's
 * timeout, is such words: not a measurement, and the series starts over.
 */
static void boottime(uint64_t entry_us)
{
    uint32_t runs = 0;

    if (board_persist_read(0) == BOOTTIME_MAGIC) {
        uint32_t us = (uint32_t)entry_us - board_persist_read(1);
        uint32_t wdog_ms = 0;
        uint32_t limit_us = board_wdog_running(&wdog_ms) ? wdog_ms * 1000u : BOOTTIME_LIMIT_US;

        board_persist_write(0, 0);

        if (us <= limit_us) {
            runs = board_persist_read(2);
            print("MCUTEST BOOTTIME ");
            print_dec(us);
            print(" us\n");
        } else {
            info("boottime-stale", "us", us);
        }
    }

    if (runs < APP_BOOT_RUNS) {
        board_persist_write(0, BOOTTIME_MAGIC);
        board_persist_write(2, runs + 1);
        /* Without words that keep their values it would reset forever */
        if (board_persist_read(0) != BOOTTIME_MAGIC || board_persist_read(2) != runs + 1) {
            check("boottime-persist", false, "read back", board_persist_read(0));
            board_persist_write(0, 0);
            print("MCUTEST RESET command-mode\n");
            delay_ms(10);
            board_reset(true);
        }
        print("MCUTEST RESET boot\n");
        delay_ms(10);
        /* The clock as late as possible before the reset */
        board_persist_write(1, (uint32_t)board_reset_clock_us());
        board_reset(false);
    }

    board_persist_write(0, 0);
    print("MCUTEST RESET command-mode\n");
    delay_ms(10);
    board_reset(true);
}
#endif

int main(void)
{
    char system;
#if APP_MODE_BOOTTIME
    /* Before anything takes time */
    uint64_t entry_us = board_reset_clock_us();
#endif

    /* The cycle counter, for delay_ms() */
    mmio_write_32(DEMCR, mmio_read_32(DEMCR) | (1u << 24));
    mmio_write_32(DWT_CYCCNT, 0);
    mmio_write_32(DWT_CTRL, mmio_read_32(DWT_CTRL) | 1);

    print("\nMCUTEST START " APP_MODE_NAME " " APP_BOARD "\n");
    entry_checks(&system);
    print("MCUTEST SYSTEM ");
    board_putc(system);
    print("\n");
    pbstate_report();

#if APP_MODE_GOOD || APP_MODE_BOOTTIME
    int rc = (system == '?') ? -1 : pbstate_set_verified(system);
    check("verified", rc == 0, "pbstate", (uint32_t)rc);
#endif

    print("MCUTEST RESULT ");
    print(checks_failed ? "FAIL " : "PASS ");
    print_dec(checks_run - checks_failed);
    print("/");
    print_dec(checks_run);
    print("\n");

#if APP_MODE_GOOD
    delay_ms(APP_HOLD_MS);
    print("MCUTEST RESET command-mode\n");
    delay_ms(10);
    board_reset(true);
#elif APP_MODE_NOVERIFY
    delay_ms(APP_HOLD_MS);
    print("MCUTEST RESET boot\n");
    delay_ms(10);
    board_reset(false);
#elif APP_MODE_BOOTTIME
    boottime(entry_us);
#elif APP_MODE_HANG
    print("MCUTEST HANG\n");
    for (;;)
        ;
#else
#error "APP_MODE_GOOD, _NOVERIFY, _HANG or _BOOTTIME"
#endif
}
