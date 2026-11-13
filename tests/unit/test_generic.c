/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The generic handover, pb's block (src/boot/generic.c, boot.md 5.4,
 * D-106): the entry, the registers and the block, with pb's structure in
 * it. The jump itself is the delivery's (test_boot.c).
 *
 * The block is read back by a receiver of the test's own, which knows
 * nothing of pb's headers: the offsets are boot.md 5.4's, and the CRC-32 is
 * the test's, zlib's computed bit by bit, not pb's crc.c.
 *
 * The region is where the build says, CONFIG_BOOT_GENERIC_REGION_BASE: the
 * test maps memory there. The registers are the same on every arch, and
 * nothing in the handover depends on one: built once.
 *
 */

#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include <cmocka.h>

#include <arch/arch.h>
#include <boot/boot.h>
#include <boot/generic.h>
#include <boot/pb_handover.h>
#include <bpak/bpak.h>
#include <bpak/id.h>
#include <pb/arch.h>
#include <pb/pb.h>
#include <pb/slc.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#define ID_APP             0x362fa9dd /* bpak_id("app") */
#define ID_OTHER           0xec103b08

/* A load address in RAM and one in a memory mapped flash: the handover
 * doesn't tell them apart */
#define APP_ADDR           0x20210000
#define FLASH_ADDR         0x60080000

#define KEY_ID_1           0x25c6dd36
#define KEY_ID_2           0x52c1eda0

#define DEVICE_UUID        "02e49231-756e-35ee-a982-378e5ba866a9"
#define BOOT_PART_UUID     "2af755d8-8de5-45d5-a862-014cfa735ce0"
#define VERSION            "3.0.0"

/* The board's region */
#define REGION             ((uint8_t *)(uintptr_t)CONFIG_BOOT_GENERIC_REGION_BASE)
#define REGION_SIZE        ((size_t)CONFIG_BOOT_GENERIC_REGION_SIZE)
/* A page after it that isn't the region's: nothing is written there */
#define GUARD_SIZE         4096
#define GUARD_BYTE         0x5a

/* boot.md 5.4's numbers, written out: not pb's header's */
#define MAGIC              0x4f484250 /* "PBHO" */
#define HDR_SIZE           16
#define ENTRY_HDR_SIZE     8
#define TAG_INFO           1

/* The header's offsets */
#define OFF_MAGIC          0
#define OFF_VERSION        4
#define OFF_HDR_SIZE       6
#define OFF_SIZE           8
#define OFF_CRC32          12

/* The one entry's data, after the two headers */
#define DATA_OFFSET        (HDR_SIZE + ENTRY_HDR_SIZE)

/* pb's structure's offsets (boot.md 5.4) */
#define PB_OFF_BOOT_MODE   0
#define PB_OFF_DEVICE_UUID 4
#define PB_OFF_PART_UUID   20
#define PB_OFF_SYSTEM_NAME 36
#define PB_OFF_SLC         44
#define PB_OFF_ACTIVE_KEY  48
#define PB_OFF_NO_OF_KEYS  52
#define PB_OFF_KEYS        56
#define PB_OFF_STATUS      120
#define PB_OFF_VERSION     124
#define PB_SIZE            156
/* The block: the headers, pb's structure and its padding to a multiple of
 * 8. The least a region holds (boot.md 5.4) */
#define BLOCK_SIZE         184

/* The fakes */
static uintptr_t cleaned_start;
static size_t cleaned_len;

static struct boot_handover_entry next;
static struct boot_info info;
static struct bpak_header *hdr;

void arch_clean_cache_range(uintptr_t start, size_t len)
{
    cleaned_start = start;
    cleaned_len = len;
}

static const struct boot_handover_generic_config cfg_app = {
    .entry_bpak_id = ID_APP,
};

/* A board whose entry is in the other part */
static const struct boot_handover_generic_config cfg_other = {
    .entry_bpak_id = ID_OTHER,
};

/* The board's object for the handover, the way a board has it in its data
 * (board.boot_handover): BOOT_HANDOVER_GENERIC() is a constant initializer */
static const struct boot_handover handover = BOOT_HANDOVER_GENERIC(&cfg_app);

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* zlib's CRC-32 (IEEE 802.3, reflected, 0xedb88320), bit by bit */
static uint32_t crc32_of(const uint8_t *p, size_t length)
{
    uint32_t crc = 0xffffffff;

    for (size_t i = 0; i < length; i++) {
        crc ^= p[i];

        for (int bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xedb88320 & (0u - (crc & 1)));
    }

    return ~crc;
}

/* The block's CRC-32 as a receiver computes it: over 'size' bytes, with the
 * field as 0 */
static uint32_t block_crc(const uint8_t *block, size_t size)
{
    static uint8_t copy[CONFIG_BOOT_GENERIC_REGION_SIZE];

    memcpy(copy, block, size);
    memset(copy + OFF_CRC32, 0, 4);
    return crc32_of(copy, size);
}

/* The receiver of boot.md 5.4: the magic, the version, a size inside the
 * region, the CRC-32 */
static bool block_is_valid(const uint8_t *block)
{
    uint32_t size = le32(block + OFF_SIZE);

    if (le32(block + OFF_MAGIC) != MAGIC || le16(block + OFF_VERSION) != 1)
        return false;
    if (le16(block + OFF_HDR_SIZE) < HDR_SIZE || size < le16(block + OFF_HDR_SIZE) ||
        size > REGION_SIZE || size % 8 != 0)
        return false;

    return block_crc(block, size) == le32(block + OFF_CRC32);
}

/* The entry after 'last', the first one with NULL, or NULL at the block's
 * end */
static const uint8_t *next_entry(const uint8_t *block, const uint8_t *last)
{
    uintptr_t end = (uintptr_t)block + le32(block + OFF_SIZE);
    uintptr_t at;

    if (last != NULL) {
        at = (uintptr_t)last + le16(last + 2) + le32(last + 4);
        at = (at + 7) & ~(uintptr_t)7;
    } else {
        at = (uintptr_t)block + le16(block + OFF_HDR_SIZE);
    }

    const uint8_t *e = (const uint8_t *)at;

    if (at + ENTRY_HDR_SIZE > end || le16(e + 2) < ENTRY_HDR_SIZE ||
        at + le16(e + 2) + le32(e + 4) > end)
        return NULL;

    return e;
}

static unsigned int entry_count(const uint8_t *block)
{
    unsigned int count = 0;

    for (const uint8_t *e = next_entry(block, NULL); e != NULL; e = next_entry(block, e))
        count++;

    return count;
}

/* pb's structure, as a receiver finds it: the block's one entry */
static const uint8_t *pbs_structure(void)
{
    const uint8_t *e;

    assert_true(block_is_valid(REGION));
    assert_int_equal(entry_count(REGION), 1);
    e = next_entry(REGION, NULL);
    assert_non_null(e);
    assert_int_equal(le16(e), TAG_INFO);
    assert_int_equal(le16(e + 2), ENTRY_HDR_SIZE);
    assert_int_equal(le32(e + 4), PB_SIZE);
    /* The data is 8-byte aligned */
    assert_int_equal((uintptr_t)(e + ENTRY_HDR_SIZE) % 8, 0);
    return e + ENTRY_HDR_SIZE;
}

static void assert_no_block(void)
{
    assert_false(block_is_valid(REGION));
    assert_int_equal(le32(REGION + OFF_MAGIC), 0);
}

static void assert_guard_is_untouched(void)
{
    for (size_t i = 0; i < GUARD_SIZE; i++)
        assert_int_equal(REGION[REGION_SIZE + i], GUARD_BYTE);
}

static void add_part(bpak_id_t id, size_t size)
{
    struct bpak_part_header *part;

    assert_int_equal(bpak_add_part(hdr, id, &part), BPAK_OK);
    part->size = size;
}

static void add_load_addr(bpak_id_t id, uint64_t load_addr)
{
    struct bpak_meta_header *meta;

    assert_int_equal(bpak_add_meta(hdr, BPAK_ID_PB_LOAD_ADDR, id, 8, &meta), BPAK_OK);
    *bpak_get_meta_ptr(hdr, meta, uint64_t) = load_addr;
}

static void add_app(void)
{
    add_part(ID_APP, 8192);
    add_load_addr(ID_APP, APP_ADDR);
}

static void available_keys(size_t count)
{
    info.no_of_available_keys = count;

    for (size_t i = 0; i < count; i++)
        info.available_keys[i] = 0x1000 + (uint32_t)i;
}

static int setup(void **state)
{
    (void)state;

    cleaned_start = 0;
    cleaned_len = 0;

    /* What an earlier boot left in the region isn't zero */
    memset(REGION, 0xa5, REGION_SIZE);
    memset(REGION + REGION_SIZE, GUARD_BYTE, GUARD_SIZE);

    assert_int_equal(bpak_init_header(hdr), BPAK_OK);
    hdr->key_id = KEY_ID_1;

    /* A locked device that booted System A, the policy's first candidate,
     * from an image signed with the first of two keys */
    memset(&info, 0, sizeof(info));
    info.version = VERSION;
    assert_int_equal(uuid_parse(DEVICE_UUID, info.device_uuid), 0);
    info.slc = SLC_CONFIGURATION_LOCKED;
    info.no_of_available_keys = 2;
    info.available_keys[0] = KEY_ID_1;
    info.available_keys[1] = KEY_ID_2;
    info.boot_mode = BOOT_POLICY_MODE_NORMAL;
    assert_int_equal(uuid_parse(BOOT_PART_UUID, info.boot_partition_uuid), 0);
    info.system_name = "A";
    info.active_key = hdr->key_id;
    return 0;
}

static int group_setup(void **state)
{
    void *region;

    (void)state;

    /* The region, where the build has it, and the guard after it */
    region = mmap(REGION,
                  REGION_SIZE + GUARD_SIZE,
                  PROT_READ | PROT_WRITE,
                  MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE,
                  -1,
                  0);

    if (region != REGION)
        return -1;

    hdr = malloc(sizeof(*hdr));
    return hdr ? 0 : -1;
}

static int group_teardown(void **state)
{
    (void)state;
    free(hdr);
    munmap(REGION, REGION_SIZE + GUARD_SIZE);
    return 0;
}

/* prepare as the core calls it: with an entry that is all zero */
static int prepare(void)
{
    memset(&next, 0, sizeof(next));
    return boot_handover_generic_prepare(hdr, &info, &next);
}

static void assert_next_is_empty(void)
{
    static const struct boot_handover_entry zeros;

    assert_memory_equal(&next, &zeros, sizeof(next));
}

/* boot.md 5.4's registers, the same on every arch: a0 = the block, a1 = the
 * magic, a2 = a3 = 0. No device tree */
static void assert_registers(void)
{
    assert_true(next.arg[0] == (uintptr_t)REGION);
    assert_true(next.arg[1] == MAGIC);
    assert_true(next.arg[2] == 0);
    assert_true(next.arg[3] == 0);
    assert_true(next.dt == 0);
}

/* Runs first: the module keeps its configuration in a static */
static void test_prepare_before_init(void **state)
{
    (void)state;

    add_app();
    assert_int_equal(prepare(), -PB_ERR_STATE);
    assert_next_is_empty();
}

static void test_init_rejects(void **state)
{
    static const struct boot_handover_generic_config no_part = { .entry_bpak_id = 0 };
    (void)state;

    assert_int_equal(boot_handover_generic_init(NULL), -PB_ERR_PARAM);
    assert_int_equal(boot_handover_generic_init(&no_part), -PB_ERR_PARAM);

    /* A refused configuration isn't kept */
    add_app();
    assert_int_equal(prepare(), -PB_ERR_STATE);

    assert_int_equal(boot_handover_generic_init(&cfg_app), PB_OK);
}

/* The entry is the entry part's load address (boot.md 5.4) */
static void test_entry_is_the_load_address(void **state)
{
    (void)state;

    /* The entry part isn't the first one, and its place in the payload is
     * not where it runs */
    add_part(ID_OTHER, 4096);
    add_load_addr(ID_OTHER, APP_ADDR + 0x100000);
    add_app();

    assert_int_equal(boot_handover_generic_init(&cfg_app), PB_OK);
    assert_int_equal(prepare(), PB_OK);
    assert_true(next.entry == APP_ADDR);
}

/* In place: the part's load address is its address in the map. The entry is
 * that address, not one computed from the part's offset in the payload */
static void test_entry_in_place(void **state)
{
    (void)state;

    add_part(ID_OTHER, 4096);
    add_load_addr(ID_OTHER, FLASH_ADDR);
    add_part(ID_APP, 8192);
    add_load_addr(ID_APP, FLASH_ADDR + 0x3000);

    assert_int_equal(boot_handover_generic_init(&cfg_app), PB_OK);
    assert_int_equal(prepare(), PB_OK);
    assert_true(next.entry == FLASH_ADDR + 0x3000);
}

static void test_no_entry_part(void **state)
{
    (void)state;

    add_part(ID_OTHER, 4096);
    add_load_addr(ID_OTHER, APP_ADDR);

    assert_int_equal(boot_handover_generic_init(&cfg_app), PB_OK);
    assert_int_equal(prepare(), -PB_ERR_BAD_META);
    /* Nothing to jump to, and no arguments */
    assert_next_is_empty();
}

static void test_no_load_address(void **state)
{
    (void)state;

    /* Another part's load address isn't taken for it */
    add_part(ID_OTHER, 4096);
    add_load_addr(ID_OTHER, APP_ADDR);
    add_part(ID_APP, 8192);

    assert_int_equal(boot_handover_generic_init(&cfg_app), PB_OK);
    assert_int_equal(prepare(), -PB_ERR_BAD_META);
    assert_next_is_empty();
}

/* An entry part of size 0 passes placement and the payload's hash with
 * nothing hashed at its load address: what is there isn't the image's, and
 * on ARMv7-M the jump reads the stack pointer and the reset vector from it.
 * Refused in prepare, with nothing to jump to (security.md 4.1, F-292) */
static void test_empty_entry_part_is_refused(void **state)
{
    (void)state;

    add_part(ID_OTHER, 4096);
    add_load_addr(ID_OTHER, APP_ADDR + 0x100000);
    add_part(ID_APP, 0);
    add_load_addr(ID_APP, APP_ADDR);

    assert_int_equal(boot_handover_generic_init(&cfg_app), PB_OK);
    assert_int_equal(prepare(), -PB_ERR_BAD_META);
    assert_next_is_empty();
}

/* What counts is what was hashed at the load address, bpak_part_size(): the
 * content and its padding. The least is the 8 bytes ARMv7-M's jump reads */
static void test_entry_part_of_the_minimum(void **state)
{
    struct bpak_part_header *part;
    (void)state;

    add_part(ID_APP, 1);
    add_load_addr(ID_APP, APP_ADDR);
    assert_int_equal(bpak_get_part(hdr, ID_APP, &part), BPAK_OK);
    assert_int_equal(boot_handover_generic_init(&cfg_app), PB_OK);

    /* One byte of content is 512 bytes with its padding, all of them hashed */
    part->pad_bytes = 511;
    assert_int_equal(prepare(), PB_OK);
    assert_true(next.entry == APP_ADDR);

    /* A part that is stored without padding (transport encoded): its stored
     * size is what was loaded and hashed. 8 bytes hold the two words */
    part->size = 8192;
    part->pad_bytes = 0;
    part->flags = BPAK_FLAG_TRANSPORT;
    part->transport_size = 8;
    assert_int_equal(prepare(), PB_OK);
    assert_true(next.entry == APP_ADDR);

    part->transport_size = 7;
    assert_int_equal(prepare(), -PB_ERR_BAD_META);
    assert_next_is_empty();

    /* The size of the content says nothing when nothing of it was hashed */
    part->transport_size = 0;
    assert_int_equal(prepare(), -PB_ERR_BAD_META);
    assert_next_is_empty();
}

/* A part that nothing jumps to may be empty, as before (D-008) */
static void test_empty_part_that_is_not_the_entry(void **state)
{
    (void)state;

    add_part(ID_OTHER, 0);
    /* Also one whose load address is the region's: nothing of it is there */
    add_load_addr(ID_OTHER, CONFIG_BOOT_GENERIC_REGION_BASE);
    add_app();

    assert_int_equal(boot_handover_generic_init(&cfg_app), PB_OK);
    assert_int_equal(prepare(), PB_OK);
    assert_true(next.entry == APP_ADDR);
}

/* boot.md 5.4, the registers */
static void test_registers(void **state)
{
    (void)state;

    add_app();
    assert_int_equal(boot_handover_generic_init(&cfg_app), PB_OK);
    assert_int_equal(prepare(), PB_OK);

    assert_registers();
}

/* The constants a receiver copies are boot.md 5.4's */
static void test_constants(void **state)
{
    static const uint32_t magic = PB_HANDOVER_MAGIC;
    (void)state;

    /* "PBHO" in memory */
    assert_memory_equal(&magic, "PBHO", 4);
    assert_int_equal(PB_HANDOVER_MAGIC, MAGIC);
    assert_int_equal(PB_HANDOVER_VERSION, 1);
    assert_int_equal(PB_HANDOVER_TAG_INFO, TAG_INFO);
    assert_int_equal(PB_HANDOVER_TAG_BOARD_FIRST, 0x8000);
    assert_int_equal(PB_HANDOVER_TAG_BOARD_LAST, 0xffff);
    assert_int_equal(sizeof(struct pb_handover_header), HDR_SIZE);
    assert_int_equal(sizeof(struct pb_handover_entry), ENTRY_HDR_SIZE);
    assert_int_equal(sizeof(struct pb_handover_info), PB_SIZE);
}

/* The header, byte for byte (boot.md 5.4) */
static void test_block_header(void **state)
{
    (void)state;

    add_app();
    assert_int_equal(boot_handover_generic_init(&cfg_app), PB_OK);
    assert_int_equal(prepare(), PB_OK);

    assert_memory_equal(REGION + OFF_MAGIC, "PBHO", 4);
    /* Little-endian */
    assert_int_equal(REGION[OFF_VERSION], 1);
    assert_int_equal(REGION[OFF_VERSION + 1], 0);
    assert_int_equal(REGION[OFF_HDR_SIZE], HDR_SIZE);
    assert_int_equal(REGION[OFF_HDR_SIZE + 1], 0);
    /* The header, the entry's header, pb's structure and its padding: a
     * multiple of 8 */
    assert_int_equal(le32(REGION + OFF_SIZE), BLOCK_SIZE);
    assert_int_equal(BLOCK_SIZE % 8, 0);

    /* What the next stage reads is in memory, not in the cache */
    assert_true(cleaned_start == (uintptr_t)REGION);
    assert_int_equal(cleaned_len, BLOCK_SIZE);

    /* Nothing after the block is pb's to write */
    for (size_t i = BLOCK_SIZE; i < REGION_SIZE; i++)
        assert_int_equal(REGION[i], 0xa5);

    assert_guard_is_untouched();
}

/* The CRC-32 is zlib's, over the block with the field as 0 (boot.md 5.4) */
static void test_crc32(void **state)
{
    (void)state;

    /* The test's own CRC-32 is zlib's: its check value */
    assert_int_equal(crc32_of((const uint8_t *)"123456789", 9), 0xcbf43926);

    add_app();
    assert_int_equal(boot_handover_generic_init(&cfg_app), PB_OK);
    assert_int_equal(prepare(), PB_OK);

    assert_int_equal(le32(REGION + OFF_CRC32), block_crc(REGION, BLOCK_SIZE));
    assert_true(block_is_valid(REGION));

    /* Every byte counts: the magic, the padding after the entry, the last */
    for (size_t i = 0; i < BLOCK_SIZE; i++) {
        if (i >= OFF_CRC32 && i < OFF_CRC32 + 4)
            continue;

        REGION[i] ^= 0x01;
        assert_false(block_is_valid(REGION));
        REGION[i] ^= 0x01;
    }

    assert_true(block_is_valid(REGION));

    /* Another boot's information, another CRC that holds */
    info.boot_mode = BOOT_POLICY_MODE_FALLBACK;
    info.system_name = "B";
    assert_int_equal(prepare(), PB_OK);
    assert_true(block_is_valid(REGION));
}

/* The block holds pb's structure and nothing else: one entry, INFO
 * (boot.md 5.4) */
static void test_block_holds_pbs_structure(void **state)
{
    const uint8_t *e;
    (void)state;

    add_app();
    assert_int_equal(boot_handover_generic_init(&cfg_app), PB_OK);
    assert_int_equal(prepare(), PB_OK);

    assert_non_null(pbs_structure());
    e = next_entry(REGION, NULL);
    /* The first entry follows the header */
    assert_ptr_equal(e, REGION + HDR_SIZE);
    /* tag, hdr_size, size: the data's own size, which is the structure's */
    assert_int_equal(e[0], TAG_INFO);
    assert_int_equal(e[1], 0);
    assert_int_equal(le16(e + 2), 8);
    assert_int_equal(le32(e + 4), PB_SIZE);

    /* The padding to the block's end is zero */
    for (size_t i = DATA_OFFSET + PB_SIZE; i < BLOCK_SIZE; i++)
        assert_int_equal(REGION[i], 0);
}

/* pb's structure, field by field (boot.md 5.4, 5.6): little-endian, at the
 * offsets of the contract's layout */
static void test_pbs_structure(void **state)
{
    static const uint8_t device_uuid[16] = { 0x02, 0xe4, 0x92, 0x31, 0x75, 0x6e, 0x35, 0xee,
                                             0xa9, 0x82, 0x37, 0x8e, 0x5b, 0xa8, 0x66, 0xa9 };
    static const uint8_t part_uuid[16] = { 0x2a, 0xf7, 0x55, 0xd8, 0x8d, 0xe5, 0x45, 0xd5,
                                           0xa8, 0x62, 0x01, 0x4c, 0xfa, 0x73, 0x5c, 0xe0 };
    static const uint8_t zeros[32];
    const uint8_t *h;
    (void)state;

    add_app();
    assert_int_equal(boot_handover_generic_init(&cfg_app), PB_OK);
    assert_int_equal(prepare(), PB_OK);
    h = pbs_structure();

    assert_int_equal(le32(h + PB_OFF_BOOT_MODE), 0);
    /* The bytes in the order of the UUID's string */
    assert_memory_equal(h + PB_OFF_DEVICE_UUID, device_uuid, 16);
    assert_memory_equal(h + PB_OFF_PART_UUID, part_uuid, 16);
    /* NUL terminated, and nothing after it */
    assert_string_equal((const char *)h + PB_OFF_SYSTEM_NAME, "A");
    assert_memory_equal(h + PB_OFF_SYSTEM_NAME + 1, zeros, 7);
    assert_int_equal(le32(h + PB_OFF_SLC), SLC_CONFIGURATION_LOCKED);
    assert_int_equal(le32(h + PB_OFF_ACTIVE_KEY), KEY_ID_1);
    assert_int_equal(le32(h + PB_OFF_NO_OF_KEYS), 2);
    assert_int_equal(le32(h + PB_OFF_KEYS), KEY_ID_1);
    assert_int_equal(le32(h + PB_OFF_KEYS + 4), KEY_ID_2);

    /* The keys that aren't there are zero */
    for (size_t i = 2; i < 16; i++)
        assert_int_equal(le32(h + PB_OFF_KEYS + 4 * i), 0);

    /* Nothing pb booted without */
    assert_int_equal(le32(h + PB_OFF_STATUS), 0);
    assert_string_equal((const char *)h + PB_OFF_VERSION, VERSION);
    assert_memory_equal(h + PB_OFF_VERSION + strlen(VERSION), zeros, 32 - strlen(VERSION));
}

/* How the boot was chosen: 0, 1, 2 (boot.md 5.6) */
static void test_boot_mode(void **state)
{
    (void)state;

    add_app();
    assert_int_equal(boot_handover_generic_init(&cfg_app), PB_OK);

    info.boot_mode = BOOT_POLICY_MODE_FALLBACK;
    assert_int_equal(prepare(), PB_OK);
    assert_int_equal(le32(pbs_structure() + PB_OFF_BOOT_MODE), 1);

    info.boot_mode = BOOT_POLICY_MODE_SPECULATIVE;
    assert_int_equal(prepare(), PB_OK);
    assert_int_equal(le32(pbs_structure() + PB_OFF_BOOT_MODE), 2);

    /* A mode that has no value isn't handed over as another one */
    info.boot_mode = (enum boot_policy_mode)3;
    assert_int_equal(prepare(), -PB_ERR_PARAM);
    assert_next_is_empty();
    assert_no_block();
}

/* What a boot doesn't have (boot.md 5.4, 5.6): a policy without names, a
 * stream the host named no partition for, a board without a life cycle */
static void test_what_a_boot_does_not_have(void **state)
{
    static const uint8_t zeros[16];
    const uint8_t *h;
    (void)state;

    add_app();
    assert_int_equal(boot_handover_generic_init(&cfg_app), PB_OK);

    info.system_name = NULL;
    uuid_clear(info.boot_partition_uuid);
    info.slc = BOOT_INFO_NO_SLC;
    info.no_of_available_keys = 0;
    assert_int_equal(prepare(), PB_OK);
    h = pbs_structure();

    /* Empty */
    assert_memory_equal(h + PB_OFF_SYSTEM_NAME, zeros, 8);
    /* All zero: none */
    assert_memory_equal(h + PB_OFF_PART_UUID, zeros, 16);
    /* -1 */
    assert_int_equal(le32(h + PB_OFF_SLC), 0xffffffff);
    assert_int_equal(le32(h + PB_OFF_NO_OF_KEYS), 0);

    /* A partition that is no system of the policy's */
    info.system_name = "?";
    assert_int_equal(prepare(), PB_OK);
    assert_string_equal((const char *)pbs_structure() + PB_OFF_SYSTEM_NAME, "?");
}

/* pb's status is the core's to collect (F-248): the handover writes the
 * bits it is given (boot.md 5.6). The next stage's names for them are
 * pb_handover.h's, with the bits boot.md 5.6 and D-050 give them: fixed
 * like the layout */
static void test_status_is_the_cores(void **state)
{
    (void)state;

    assert_int_equal(PB_HANDOVER_STATUS_WATCHDOG_NOT_ARMED, 1u << 0);
    assert_int_equal(PB_HANDOVER_STATUS_BOARD_DEGRADED, 1u << 1);

    add_app();
    assert_int_equal(boot_handover_generic_init(&cfg_app), PB_OK);

    /* Nothing to report */
    assert_int_equal(prepare(), PB_OK);
    assert_int_equal(le32(pbs_structure() + PB_OFF_STATUS), 0);

    info.status = BOOT_INFO_STATUS_WATCHDOG_NOT_ARMED;
    assert_int_equal(prepare(), PB_OK);
    assert_int_equal(le32(pbs_structure() + PB_OFF_STATUS), PB_HANDOVER_STATUS_WATCHDOG_NOT_ARMED);

    info.status = BOOT_INFO_STATUS_BOARD_DEGRADED;
    assert_int_equal(prepare(), PB_OK);
    assert_int_equal(le32(pbs_structure() + PB_OFF_STATUS), PB_HANDOVER_STATUS_BOARD_DEGRADED);

    info.status = BOOT_INFO_STATUS_WATCHDOG_NOT_ARMED | BOOT_INFO_STATUS_BOARD_DEGRADED;
    assert_int_equal(prepare(), PB_OK);
    assert_int_equal(le32(pbs_structure() + PB_OFF_STATUS), 3);
}

/* pb's structure has room for 16 keys (boot.md 5.4). A build with more
 * doesn't compile; one that got past that doesn't hand over a part of them */
static void test_sixteen_keys(void **state)
{
    const uint8_t *h;
    (void)state;

    add_app();
    assert_int_equal(boot_handover_generic_init(&cfg_app), PB_OK);

    available_keys(16);
    assert_int_equal(prepare(), PB_OK);
    h = pbs_structure();
    assert_int_equal(le32(h + PB_OFF_NO_OF_KEYS), 16);
    assert_int_equal(le32(h + PB_OFF_KEYS), 0x1000);
    assert_int_equal(le32(h + PB_OFF_KEYS + 4 * 15), 0x100f);
    /* The field after the keys is its own */
    assert_int_equal(le32(h + PB_OFF_STATUS), 0);

    available_keys(17);
    assert_int_equal(prepare(), -PB_ERR_MEM);
    assert_next_is_empty();
    assert_no_block();
}

/* The strings are NUL terminated in their fields: one that doesn't fit
 * isn't cut */
static void test_strings_that_do_not_fit(void **state)
{
    (void)state;

    add_app();
    assert_int_equal(boot_handover_generic_init(&cfg_app), PB_OK);

    /* 31 characters and the NUL fit */
    info.version = "3.0.0-0123456789012345678901234";
    assert_int_equal(strlen(info.version), 31);
    assert_int_equal(prepare(), PB_OK);
    assert_string_equal((const char *)pbs_structure() + PB_OFF_VERSION, info.version);

    info.version = "3.0.0-01234567890123456789012345";
    assert_int_equal(prepare(), -PB_ERR_MEM);
    assert_next_is_empty();
    assert_no_block();

    info.version = VERSION;
    info.system_name = "1234567";
    assert_int_equal(prepare(), PB_OK);
    assert_string_equal((const char *)pbs_structure() + PB_OFF_SYSTEM_NAME, "1234567");

    info.system_name = "12345678";
    assert_int_equal(prepare(), -PB_ERR_MEM);
    assert_next_is_empty();
    assert_no_block();
}

/* Prepare is part of a candidate's attempt (boot.md 2): what the candidate
 * before left in the region is no block when this one fails, and this
 * one's when it succeeds */
static void test_a_failed_candidate_leaves_no_block(void **state)
{
    struct bpak_part_header *part;
    (void)state;

    add_app();
    assert_int_equal(boot_handover_generic_init(&cfg_app), PB_OK);
    assert_int_equal(prepare(), PB_OK);
    assert_true(block_is_valid(REGION));

    info.boot_mode = (enum boot_policy_mode)3;
    assert_int_equal(prepare(), -PB_ERR_PARAM);
    assert_no_block();

    /* The next candidate, System B */
    info.boot_mode = BOOT_POLICY_MODE_FALLBACK;
    info.system_name = "B";
    assert_int_equal(prepare(), PB_OK);
    assert_string_equal((const char *)pbs_structure() + PB_OFF_SYSTEM_NAME, "B");

    /* One that has no entry */
    assert_int_equal(bpak_get_part(hdr, ID_APP, &part), BPAK_OK);
    part->size = 0;
    assert_int_equal(prepare(), -PB_ERR_BAD_META);
    assert_next_is_empty();
    assert_no_block();
}

/* The region is the handover's: an image with a part in it is refused
 * before the block is written, so what was hashed there stays (boot.md 4.3,
 * 5.4). In place, the part is where the board's map has it */
static void test_a_part_in_the_region_is_refused(void **state)
{
    struct bpak_meta_header *meta;

    static const struct {
        uint64_t addr;
        int rc;
    } cases[] = {
        /* Inside, over its start and over its end */
        { CONFIG_BOOT_GENERIC_REGION_BASE + 0x100, -PB_ERR_MEM },
        { CONFIG_BOOT_GENERIC_REGION_BASE - 4096 + 1, -PB_ERR_MEM },
        { CONFIG_BOOT_GENERIC_REGION_BASE + CONFIG_BOOT_GENERIC_REGION_SIZE - 1, -PB_ERR_MEM },
        /* Before it and after it */
        { CONFIG_BOOT_GENERIC_REGION_BASE - 4096, PB_OK },
        { CONFIG_BOOT_GENERIC_REGION_BASE + CONFIG_BOOT_GENERIC_REGION_SIZE, PB_OK },
        /* One that wraps is nowhere */
        { UINT64_MAX - 100, -PB_ERR_MEM },
    };

    (void)state;

    add_app();
    add_part(ID_OTHER, 4096);
    add_load_addr(ID_OTHER, 0);
    assert_int_equal(bpak_get_meta(hdr, BPAK_ID_PB_LOAD_ADDR, ID_OTHER, &meta), BPAK_OK);
    assert_int_equal(boot_handover_generic_init(&cfg_app), PB_OK);

    for (size_t i = 0; i < ARRAY_SIZE(cases); i++) {
        memset(REGION, 0xa5, REGION_SIZE);
        *bpak_get_meta_ptr(hdr, meta, uint64_t) = cases[i].addr;
        assert_int_equal(prepare(), cases[i].rc);

        if (cases[i].rc == PB_OK) {
            assert_true(block_is_valid(REGION));
            continue;
        }

        assert_next_is_empty();

        /* Nothing was written */
        for (size_t n = 0; n < REGION_SIZE; n++)
            assert_int_equal(REGION[n], 0xa5);
    }
}

/* The handover the way src/board.c uses it: only through the board's object */
static void test_handover_object(void **state)
{
    (void)state;

    add_part(ID_OTHER, 4096);
    add_load_addr(ID_OTHER, APP_ADDR + 0x100000);
    add_app();

    assert_ptr_equal(handover.ops, &boot_handover_generic_ops);
    assert_ptr_equal(handover.config, &cfg_app);

    /* The module has the configuration with the other entry part, so that
     * the entry below shows that the object's reached it */
    assert_int_equal(boot_handover_generic_init(&cfg_other), PB_OK);

    /* An error of the module's is init's answer */
    assert_int_equal(handover.ops->init(NULL), -PB_ERR_PARAM);

    assert_int_equal(handover.ops->init(handover.config), PB_OK);
    memset(&next, 0, sizeof(next));
    assert_int_equal(handover.ops->prepare(hdr, &info, &next), PB_OK);

    assert_true(next.entry == APP_ADDR);
    assert_registers();
    assert_string_equal((const char *)pbs_structure() + PB_OFF_SYSTEM_NAME, "A");
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test_setup(test_prepare_before_init, setup),
        cmocka_unit_test_setup(test_init_rejects, setup),
        cmocka_unit_test_setup(test_entry_is_the_load_address, setup),
        cmocka_unit_test_setup(test_entry_in_place, setup),
        cmocka_unit_test_setup(test_no_entry_part, setup),
        cmocka_unit_test_setup(test_no_load_address, setup),
        cmocka_unit_test_setup(test_empty_entry_part_is_refused, setup),
        cmocka_unit_test_setup(test_entry_part_of_the_minimum, setup),
        cmocka_unit_test_setup(test_empty_part_that_is_not_the_entry, setup),
        cmocka_unit_test_setup(test_registers, setup),
        cmocka_unit_test_setup(test_constants, setup),
        cmocka_unit_test_setup(test_block_header, setup),
        cmocka_unit_test_setup(test_crc32, setup),
        cmocka_unit_test_setup(test_block_holds_pbs_structure, setup),
        cmocka_unit_test_setup(test_pbs_structure, setup),
        cmocka_unit_test_setup(test_boot_mode, setup),
        cmocka_unit_test_setup(test_what_a_boot_does_not_have, setup),
        cmocka_unit_test_setup(test_status_is_the_cores, setup),
        cmocka_unit_test_setup(test_sixteen_keys, setup),
        cmocka_unit_test_setup(test_strings_that_do_not_fit, setup),
        cmocka_unit_test_setup(test_a_failed_candidate_leaves_no_block, setup),
        cmocka_unit_test_setup(test_a_part_in_the_region_is_refused, setup),
        cmocka_unit_test_setup(test_handover_object, setup),
    };

    return cmocka_run_group_tests(tests, group_setup, group_teardown);
}
