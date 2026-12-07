/**
 * Punch BOOT
 *
 * Copyright (C) 2023 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The boot flow (doc/architecture/boot.md 2).
 *
 * A boot is two calls. boot_load() finds an image, verifies it and prepares
 * the next stage. boot_jump() locks the platform down and starts it. boot()
 * is both, and is what main() calls. Command mode calls them one at a time:
 * it answers the host and leaves the bus in between.
 *
 * Who does what:
 *
 * - The source is where the image's bytes come from: a partition
 *   (BOOT_SOURCE_BIO), which is loaded, or verified in place where a flash
 *   is mapped; or the host's stream (BOOT_SOURCE_CB, command mode's
 *   'boot bpak').
 * - The policy (boot/policy.h) says which partitions to try and in which
 *   order: the candidates. It hears how each attempt ended. A partition
 *   that the host names, and the host's stream, are one candidate each, and
 *   the policy isn't asked about them.
 * - Verification (boot/image_helpers.h) is the same for every source: the
 *   header's signature, where the parts may be loaded, and the hash of what
 *   was loaded. An image is verified only after the last of these.
 * - The handover (boot/handover.h) turns the verified image into the next
 *   stage's entry and arguments, and writes pb's information (struct
 *   boot_info) where the next stage reads it: a device tree's /chosen, for
 *   example.
 * - The delivery is how the entry is reached. Without one the core jumps to
 *   it. TF-A and OP-TEE are deliveries: they run first and start the next
 *   stage themselves.
 * - The board has two hooks. early_boot() runs before anything is read,
 *   late_boot() on the verified image before the lockdown. Either can stop
 *   the boot.
 *
 * The order, which boot_load() and boot_jump() keep:
 *
 *   boot_load()   the serial download stop, the preconditions,
 *                 early_boot(), pb's information,
 *                 then for each candidate: load, verify, prepare
 *   boot_jump()   late_boot(), plat_lockdown(), the jump
 *
 * Load, verify and prepare are one attempt. When it fails, the policy's
 * next candidate is tried. The steps before and after decide about this
 * boot and not about an image: a failure there ends the boot. Nothing is
 * started that this boot didn't verify (security.md 4.1).
 */

#include <arch/arch.h>
#include <boot/boot.h>
#include <boot/image_helpers.h>
#include <bpak/bpak.h>
#include <drivers/partition/static.h>
#include <inttypes.h>
#include <pb/arch.h>
#include <pb/bio.h>
#include <pb/crypto.h>
#include <pb/device_uuid.h>
#include <pb/pb.h>
#include <pb/plat.h>
#include <pb/rot.h>
#include <pb/slc.h>
#include <stdbool.h>
#include <string.h>

/* The board's boot configuration: its policy, handover, delivery and hooks.
 * Set by boot_init(). NULL before that, and then nothing boots */
static const struct boot_driver *boot_cfg;
/* The candidate's header, as it was read: from the end of its partition, or
 * first in the host's stream. The block driver reads straight into it, hence
 * the alignment (drivers.md 4.1). It isn't cleared at start-up: it is read
 * before it is used */
static struct bpak_header header __section(".no_init") __aligned(4096);
/* 'header' is the candidate's and its payload's hash was checked (boot.md 4.2,
 * step 6). Only then is it handed out (boot_image_get_bpak_header()) */
static bool header_verified;
/* The candidate is verified in place (boot.md 4.1): its parts are where the
 * partition is mapped and weren't copied (boot_image_in_place()) */
static bool image_in_place;
/* BOOT_FLAG_* and the board's own bits, set by the caller for one boot
 * (boot_clear_set_flags()). All are cleared when the boot fails */
static uint32_t boot_flags;
/* The candidate's block device, in a boot from a partition. -1 before the
 * first one */
static bio_dev_t boot_device;
/* Where the next boot_load() reads its image: a partition, or the host's
 * stream (boot_set_source()) */
static enum boot_source boot_source;
/* The candidate's partition. With the host's stream: the partition the host
 * names for the handover, or the null UUID */
static uuid_t boot_part_uu;
/* The hash of the candidate's parts, as they were loaded or as they lie in
 * place. verify_payload() compares it with the header's. Room for SHA-512 */
static uint8_t payload_digest[64];
/* The host's stream (boot_configure_load_cb()): how the image is read, and
 * how the host is told how each step ended */
static boot_read_cb_t read_cb;
static boot_result_cb_t result_cb;
/* What the handover prepared from the verified candidate: the next stage's
 * entry and arguments. boot_jump() starts it */
static struct boot_handover_entry next_stage;
/* pb's information for the handover (boot.md 5.6), and with it the boot's
 * mode: the core's, not what the policy answers when it is asked later */
static struct boot_info info;
/* What this boot's preconditions found and the boot goes on without: bits
 * of pb's status (boot.md 5.6), for pb's information */
static uint32_t precondition_status;

/*
 * Takes the board's boot configuration and checks that a boot is possible
 * with it. A configuration that can't boot is refused here, when the board is
 * set up, and not at its first boot.
 */
int boot_init(const struct boot_driver *cfg)
{
    if (cfg == NULL)
        return -PB_ERR_PARAM;

    /* Every board needs a handover: it is what knows the next stage's entry
     * and arguments */
    if (cfg->handover == NULL || cfg->handover->ops == NULL || cfg->handover->ops->prepare == NULL)
        return -PB_ERR_PARAM;

    /* A delivery is optional: without one, boot_jump() jumps to the entry
     * itself. A board that has one needs its jump */
    if (cfg->delivery != NULL && (cfg->delivery->ops == NULL || cfg->delivery->ops->jump == NULL))
        return -PB_ERR_PARAM;

    /* Not every delivery works with every handover. OP-TEE's, for example,
     * delivers the image handover and no other (boot.md 5.7). The delivery
     * says which it takes; a delivery without 'takes' takes any */
    if (cfg->delivery != NULL && cfg->delivery->ops->takes != NULL &&
        !cfg->delivery->ops->takes(cfg->handover->ops)) {
        LOG_ERR("The board's delivery can't deliver its handover");
        return -PB_ERR_PARAM;
    }

    /* Nothing is loaded or verified yet */
    boot_cfg = cfg;
    boot_policy_set(cfg->policy);
    boot_device = -1;
    boot_source = cfg->default_boot_source;
    boot_flags = 0;
    header_verified = false;
    image_in_place = false;
    return PB_OK;
}

int boot_set_source(enum boot_source source)
{
    if (source <= BOOT_SOURCE_INVALID || source >= BOOT_SOURCE_END)
        return -PB_ERR_PARAM;
    boot_source = source;
    return PB_OK;
}

void boot_configure_load_cb(boot_read_cb_t read_f, boot_result_cb_t result_f)
{
    read_cb = read_f;
    result_cb = result_f;
}

uint32_t boot_get_flags(void)
{
    return boot_flags;
}

void boot_clear_set_flags(uint32_t clear_flags, uint32_t set_flags)
{
    boot_flags = ((uint32_t)boot_flags & ~clear_flags) | set_flags;
}

/*
 * The header of the image this boot verified, for the board's DT hook and its
 * late_boot() (board.md 5.3). NULL before the candidate's payload hash is
 * checked, after a failed attempt and once the boot has stopped or failed:
 * nothing unverified is handed out (security.md 4.2).
 */
const struct bpak_header *boot_image_get_bpak_header(void)
{
    return header_verified ? &header : NULL;
}

/*
 * Whether the candidate is verified in place (boot.md 4.1), for a handover's
 * prepare: its parts are where the partition is mapped, a flash, so nothing
 * of them can be grown or patched.
 */
bool boot_image_in_place(void)
{
    return image_in_place;
}

int boot_set_boot_partition(uuid_t part_uu)
{
    if (part_uu == NULL)
        return -PB_ERR_PARAM;
    if (!boot_cfg)
        return -PB_ERR_NOT_SUPPORTED;

    return boot_policy_activate(part_uu);
}

void boot_get_boot_partition(uuid_t part_uu)
{
    if (part_uu == NULL)
        return;

    if (!boot_cfg) {
        uuid_clear(part_uu);
        return;
    }

    boot_policy_status(part_uu);
}

/*
 * Step 6 of the sequence (boot.md 4.2), the same for every source. From here
 * the candidate's header is verified.
 */
static int verify_payload(void)
{
    int rc = boot_image_verify_payload(&header, payload_digest);

    header_verified = (rc == PB_OK);
    return rc;
}

static int boot_bio_read(int64_t offset, size_t length, void *buf)
{
    ssize_t block_size = bio_block_size(boot_device);

    if (block_size < 0)
        return (int)block_size;

    /* In size_t, there's no 64-bit division on 32-bit targets */
    if (offset < 0 || (uint64_t)offset > SIZE_MAX)
        return -PB_ERR_ALIGN;

    size_t byte_offset = (size_t)offset;

    if ((byte_offset % (size_t)block_size) != 0)
        return -PB_ERR_ALIGN;

    return bio_read(boot_device, (lba_t)(byte_offset / (size_t)block_size), length, buf);
}

/*
 * The mapped range of a partition that the board's table says is booted in
 * place (board.md 2.4). Only a static table has such partitions.
 */
static int in_place_range(bio_dev_t dev, uintptr_t *base, size_t *size)
{
#ifdef CONFIG_PARTITION_STATIC
    return static_ptbl_in_place(dev, base, size);
#else
    (void)dev;
    (void)base;
    (void)size;
    return -PB_ERR_NOT_FOUND;
#endif
}

/*
 * In place (boot.md 4.1): nothing is copied but the header. The parts are
 * hashed at their load addresses, which lie inside the partition's mapped
 * range, and the entry is there.
 */
static int auth_verify_in_place(uintptr_t base, size_t size)
{
    int rc;

    if (size < sizeof(header))
        return -PB_ERR_BAD_HEADER;

    /* The flash is written past the cache. What the cache holds of the
     * partition from an earlier read is dropped, so that the image is hashed
     * as it is now, which is what runs */
    arch_invalidate_cache_range(base, size);

    size -= sizeof(header);

    /* The header is at the end of the partition, read through the map. It is
     * authenticated as a copy: bpak clears the signature in it */
    memcpy(&header, (const void *)(base + size), sizeof(header));

    rc = boot_image_auth_header(&header);

    if (rc != PB_OK)
        return rc;

    rc = boot_image_verify_parts_in_place(&header, base, size);

    if (rc != PB_OK)
        return rc;

    rc = boot_image_load_and_hash(&header,
                                  CONFIG_BOOT_LOAD_CHUNK_kB * 1024,
                                  NULL, /* Nothing to read */
                                  NULL,
                                  payload_digest,
                                  sizeof(payload_digest));

    if (rc != PB_OK)
        return rc;

    return verify_payload();
}

static bool has_policy(void)
{
    return boot_cfg->policy != NULL && boot_cfg->policy->ops != NULL;
}

/* The candidate is the partition 'boot_part_uu' */
static int load_auth_verify_from_bio(void)
{
    int rc;
    lba_t header_lba;
    uintptr_t in_place_base;
    size_t in_place_size;

    /* Another candidate: 'header' becomes its header, which nothing verified */
    header_verified = false;
    image_in_place = false;

    boot_device = bio_get_part_by_uu(boot_part_uu);
    if (boot_device < 0)
        return boot_device;

#if LOG_MAX_LEVEL >= 3
    char boot_device_uu_str[37];
    uuid_unparse(bio_get_uu(boot_device), boot_device_uu_str);
    LOG_DBG("Loading image from partition %s", boot_device_uu_str);
#endif

    if (!(bio_get_flags(boot_device) & BIO_FLAG_BOOTABLE)) {
        return -PB_ERR_PART_NOT_BOOTABLE;
    }

    if (in_place_range(boot_device, &in_place_base, &in_place_size) == PB_OK) {
        image_in_place = true;
        return auth_verify_in_place(in_place_base, in_place_size);
    }

    /* As in place: a partition without room for a header has none */
    if (bio_size(boot_device) < (int64_t)sizeof(header))
        return -PB_ERR_BAD_HEADER;

    /* Load header located at the end of the partition */
    header_lba = bio_get_no_of_blocks(boot_device) -
                 (sizeof(struct bpak_header) / bio_block_size(boot_device));

    rc = bio_read(boot_device, header_lba, sizeof(struct bpak_header), &header);

    if (rc != PB_OK)
        return rc;

    rc = boot_image_auth_header(&header);

    if (rc != PB_OK)
        return rc;

    rc = boot_image_verify_parts(&header);

    if (rc != PB_OK)
        return rc;

    rc = boot_image_load_and_hash(&header,
                                  CONFIG_BOOT_LOAD_CHUNK_kB * 1024,
                                  boot_bio_read,
                                  NULL, /* No result function */
                                  payload_digest,
                                  sizeof(payload_digest));

    if (rc != PB_OK)
        return rc;

    return verify_payload();
}

static int load_auth_verify_from_cb(void)
{
    int rc;

    /* As for a partition: 'header' becomes the stream's header. Its parts are
     * loaded */
    header_verified = false;
    image_in_place = false;

    if (read_cb == NULL)
        return -PB_ERR_NOT_SUPPORTED;

    rc = read_cb(-(int64_t)sizeof(struct bpak_header), sizeof(struct bpak_header), &header);
    if (rc != PB_OK)
        return rc;

    rc = boot_image_auth_header(&header);

    if (rc != PB_OK) {
        if (result_cb) {
            result_cb(rc);
        }

        return rc;
    }

    rc = boot_image_verify_parts(&header);

    if (result_cb) {
        result_cb(rc);
    }

    if (rc != PB_OK)
        return rc;

    rc = boot_image_load_and_hash(&header,
                                  CONFIG_BOOT_LOAD_CHUNK_kB * 1024,
                                  read_cb,
                                  result_cb,
                                  payload_digest,
                                  sizeof(payload_digest));

    if (rc == PB_OK)
        rc = verify_payload();

    if (result_cb) {
        result_cb(rc);
    }

    if (rc != PB_OK)
        return rc;

    return rc;
}

#ifdef CONFIG_CM_ON_SERIAL_DOWNLOAD
/*
 * The serial download stop (board.md 5.1): the ROM's serial downloader
 * loaded pb, over USB or a UART. Whoever loaded it is at the other end and
 * wants command mode, not the system on the storage. Only the platform knows
 * how its ROM tells (plat_get_boot_source()): one that can't, this time or
 * at all, doesn't stop the boot.
 */
static bool loaded_by_serial_download(void)
{
    struct pb_boot_source src;

    memset(&src, 0, sizeof(src));

    if (plat_get_boot_source(&src) != PB_OK)
        return false;

    return src.kind == PB_BOOT_SOURCE_USB || src.kind == PB_BOOT_SOURCE_UART;
}
#endif

/*
 * The boot's preconditions (security.md 4.5, platform.md 2.3): no silent
 * boot. What plat_init() couldn't fail on and recorded is checked here, in
 * every boot, also one command mode started, and the same in every life
 * cycle state. The core decides, the platform only reports.
 *
 * - What the boot's security rests on refuses the boot: a TrustZone DRAM
 *   filter that is bypassed, whatever the image is, a crypto backend that
 *   failed, the SoC's engine or the core's software, and a build with no
 *   backend (crypto.md 2, D-086). The reason is in the log, which command
 *   mode hands out.
 * - What only availability rests on is reported in pb's status and the boot
 *   goes on: a watchdog that didn't arm, in a build that has one.
 * - The ROM's logs: nothing of the boot's rests on them. The platform logged
 *   that they are missing.
 *
 * A state the core doesn't know is a no (security.md 4.4).
 */
static int check_preconditions(void)
{
    struct plat_status status;

    /* What the platform leaves unset counts as failed */
    memset(&status, 0, sizeof(status));
    status.tz_dram_filter = PLAT_TZ_DRAM_BYPASSED;
    status.crypto_engine = PLAT_CRYPTO_ENGINE_FAILED;
    plat_get_status(&status);

    precondition_status = 0;

    switch (status.tz_dram_filter) {
    case PLAT_TZ_DRAM_NONE:
    case PLAT_TZ_DRAM_LATER_STAGE:
    case PLAT_TZ_DRAM_ACTIVE:
        break;
    case PLAT_TZ_DRAM_BYPASSED:
    default:
        LOG_ERR("No boot: the TrustZone DRAM filter is bypassed");
        return -PB_ERR_STATE;
    }

    /* No build has a fallback that verifies the same (crypto.md 2) */
    switch (status.crypto_engine) {
    case PLAT_CRYPTO_ENGINE_NONE:
    case PLAT_CRYPTO_ENGINE_OK:
        break;
    case PLAT_CRYPTO_ENGINE_FAILED:
    default:
        LOG_ERR("No boot: the crypto engine failed");
        return -PB_ERR_STATE;
    }

    enum crypto_sw_state sw = crypto_sw_state();

    switch (sw) {
    case CRYPTO_SW_NONE:
    case CRYPTO_SW_OK:
        break;
    case CRYPTO_SW_FAILED:
    default:
        LOG_ERR("No boot: the software crypto backend failed");
        return -PB_ERR_STATE;
    }

    if (status.crypto_engine == PLAT_CRYPTO_ENGINE_NONE && sw == CRYPTO_SW_NONE) {
        LOG_ERR("No boot: the build has no crypto backend");
        return -PB_ERR_STATE;
    }

#ifdef CONFIG_ENABLE_WATCHDOG
    if (!status.wdog_armed) {
        LOG_ERR("The watchdog isn't armed: the boot goes on and reports it");
        precondition_status |= BOOT_INFO_STATUS_WATCHDOG_NOT_ARMED;
    }
#endif

    return PB_OK;
}

/*
 * pb's information that no candidate changes (boot.md 2, 5.6): the device's
 * identity, the life cycle and the keys that aren't revoked, read once in a
 * boot and before the first candidate. A failure to read them is no
 * candidate's fault and stops the boot: a life cycle that can't be read
 * doesn't boot, with any handover (security.md 4.4).
 */
static int collect_info(void)
{
    size_t no_of_keys;
    slc_t slc;
    int rc;

    /* Also the candidate's part: the mode is normal until a policy says
     * otherwise for a candidate of its own */
    memset(&info, 0, sizeof(info));
    info.version = PB_VERSION;
    /* What the preconditions found and the boot goes on without, and what
     * the board reported: its init() and late_init() ran before the boot,
     * its early_boot() just now (board.md 2.3) */
    info.status = precondition_status;

    if (boot_cfg->degraded_cb && boot_cfg->degraded_cb())
        info.status |= BOOT_INFO_STATUS_BOARD_DEGRADED;

    rc = device_uuid(info.device_uuid);

    if (rc != PB_OK) {
        LOG_ERR("Could not read the device's identity (%i)", rc);
        return rc;
    }

    /* A board without an SLC (no fuses) boots, with none to tell of */
    slc = slc_read_status();

    if (slc < 0 && slc != -PB_ERR_NOT_SUPPORTED) {
        LOG_ERR("Could not read the life cycle (%i)", slc);
        return slc;
    }

    info.slc = (slc < 0) ? BOOT_INFO_NO_SLC : slc;

    /* Without a RoT no image verifies (board.md 2.1): its error stops the
     * boot here, before a candidate is asked for */
    rc = rot_no_of_keys(&no_of_keys);

    if (rc != PB_OK) {
        LOG_ERR("Could not read the keys (%i)", rc);
        return rc;
    }

    if (no_of_keys > BOOT_INFO_MAX_KEYS) {
        LOG_ERR("pb has more trust anchors than the %i it can tell of", BOOT_INFO_MAX_KEYS);
        return -PB_ERR_NOT_SUPPORTED;
    }

    /* A key whose status can't be read is unusable, like a revoked one */
    for (size_t i = 0; i < no_of_keys; i++) {
        key_id_t id;

        if (rot_read_key_status_by_idx(i) == PB_OK && rot_key_idx_to_id(i, &id) == PB_OK)
            info.available_keys[info.no_of_available_keys++] = id;
    }

    return PB_OK;
}

/*
 * The handover of the verified image (boot.md 5.1): the next stage's entry
 * and arguments, then what the delivery needs of the image. It is part of a
 * candidate's attempt, so nothing of an earlier candidate's is left in it.
 */
static int prepare(void)
{
    int rc;

    /* The candidate's part of pb's information. Its mode was set where the
     * candidate came from */
    uuid_copy(info.boot_partition_uuid, boot_part_uu);
    info.system_name = boot_policy_system_name(boot_part_uu);
    info.active_key = header.key_id;

    LOG_DBG("Prepare, mode %i", (int)info.boot_mode);

    memset(&next_stage, 0, sizeof(next_stage));
    rc = boot_cfg->handover->ops->prepare(&header, &info, &next_stage);

    if (rc == PB_OK && boot_cfg->delivery && boot_cfg->delivery->ops->prepare)
        rc = boot_cfg->delivery->ops->prepare(&header, &next_stage);

    /* The candidate failed: its header isn't handed out any more */
    if (rc != PB_OK)
        header_verified = false;

    return rc;
}

/*
 * The board's boot source policy hands out the candidates (boot.md 2, 3).
 * Load, verify and prepare are one attempt: the policy hears its result, and
 * after a failure the next candidate is tried.
 */
static int boot_from_policy(void)
{
    uuid_t candidate_uu;
    int first_rc = PB_OK;
    bool tried = false;
    int rc;

    rc = boot_policy_next(candidate_uu);

    while (rc == PB_OK) {
        /* Once per candidate (platform.md 3.3, D-084): the stretch between
         * two kicks is one candidate's, however many the policy has, also
         * when one fails before its first chunk */
        plat_wdog_kick();
        uuid_copy(boot_part_uu, candidate_uu);
        /* The boot's mode is this candidate's, asked now: once the policy
         * has no candidate left its answer is of the last one it had */
        info.boot_mode = boot_policy_mode();

        rc = load_auth_verify_from_bio();

        if (rc == PB_OK)
            rc = prepare();

        boot_policy_report(candidate_uu, rc);

        if (rc == PB_OK)
            return PB_OK;

        LOG_ERR("The candidate failed (%i)", rc);

        if (!tried) {
            first_rc = rc;
            tried = true;
        }

        rc = boot_policy_next(candidate_uu);
    }

    /* Every candidate failed: the first one's error */
    if (tried)
        return first_rc;

    /* The policy had none, or can't say: it isn't set up, or its state
     * couldn't be read (-PB_ERR_STATE). A state write that fails doesn't end
     * here, the policy hands a candidate out all the same (boot.md 3.2) */
    if (rc == -PB_ERR_NOT_FOUND)
        rc = -PB_ERR_NO_ACTIVE_BOOT_PARTITION;

    return rc;
}

/* The delivery of a board without one: at the exception level pb runs at */
static void deliver_directly(const struct boot_handover_entry *next)
{
    /* The entry and the arguments are read with the cache off */
    arch_clean_cache_range((uintptr_t)next, sizeof(*next));
    arch_disable_mmu();

    LOG_DBG("Jumping to %" PRIxPTR, next->entry);
    arch_jump((void *)next->entry,
              (void *)next->arg[0],
              (void *)next->arg[1],
              (void *)next->arg[2],
              (void *)next->arg[3]);

    LOG_ERR("Jump returned %" PRIxPTR, next->entry);
}

int boot_load(uuid_t boot_part_override_uu)
{
    int rc;

    if (!boot_cfg)
        return -PB_ERR_PARAM;

    /* This boot has verified nothing yet */
    header_verified = false;
    image_in_place = false;

#ifdef CONFIG_CM_ON_SERIAL_DOWNLOAD
    /* Before anything else (boot.md 2), and never in a boot that command
     * mode started: the host asked for that one */
    if (!(boot_flags & BOOT_FLAG_CMD) && loaded_by_serial_download()) {
        LOG_INFO("Loaded by the ROM's serial downloader: command mode");
        rc = -PB_ERR_ABORT;
        goto err_out;
    }
#endif

    if (boot_cfg->handover == NULL) {
        rc = -PB_ERR_NOT_SUPPORTED;
        goto err_out;
    }

    /* Before early_boot(): a boot that is refused starts no hardware
     * (boot.md 2) */
    rc = check_preconditions();

    if (rc != PB_OK)
        goto err_out;

    LOG_DBG("Early boot");

    if (boot_cfg->early_boot_cb) {
        rc = boot_cfg->early_boot_cb();
        if (rc != PB_OK) {
            goto err_out;
        }
    }

    /* Before the first candidate: what no candidate changes (boot.md 2) */
    rc = collect_info();

    if (rc != PB_OK)
        goto err_out;

    uuid_clear(boot_part_uu);

    if (boot_part_override_uu != NULL) {
        uuid_copy(boot_part_uu, boot_part_override_uu);
    }

    LOG_DBG("Load");
    switch (boot_source) {
    case BOOT_SOURCE_BIO:
        if (!has_policy()) {
            /* Only a policy's candidates are bootable */
            rc = -PB_ERR_NOT_SUPPORTED;
        } else if (uuid_is_null(boot_part_uu)) {
            rc = boot_from_policy();
        } else {
            /* One candidate, the partition that was named: the policy
             * isn't asked and hears nothing */
            rc = load_auth_verify_from_bio();

            if (rc == PB_OK)
                rc = prepare();
        }
        break;
    case BOOT_SOURCE_CB:
        rc = load_auth_verify_from_cb();

        if (rc == PB_OK)
            rc = prepare();
        break;
    default:
        rc = -PB_ERR_PARAM;
        goto err_out;
    }

    if (rc == -PB_ERR_NO_ACTIVE_BOOT_PARTITION) {
        printf("No active boot partition\n\r");
    } else if (rc != PB_OK) {
        LOG_ERR("Load/Auth/Verify failed (%i)", rc);
    }

err_out:
    /* The flags stay set for boot_jump, late_boot checks BOOT_FLAG_CMD */
    if (rc != PB_OK)
        boot_flags = 0;
    return rc;
}

int boot_jump(void)
{
    int rc;

    LOG_DBG("Late boot");
    if (boot_cfg->late_boot_cb) {
        rc = boot_cfg->late_boot_cb(boot_part_uu);
        if (rc != PB_OK) {
            boot_flags = 0;
            header_verified = false;
            return rc;
        }
    }

    rc = plat_lockdown();

    if (rc != PB_OK) {
        LOG_ERR("Lockdown failed (%i)", rc);
        boot_flags = 0;
        header_verified = false;
        return rc;
    }

    LOG_DBG("Jump");
    plat_wdog_kick(); /* The next stage gets the whole timeout (platform.md 3.3) */

    if (boot_cfg->delivery)
        boot_cfg->delivery->ops->jump(&next_stage);
    else
        deliver_directly(&next_stage);

    boot_flags = 0;
    header_verified = false;
    return -PB_ERR;
}

int boot(uuid_t boot_part_override_uu)
{
    int rc;
    rc = boot_load(boot_part_override_uu);
    if (rc != PB_OK)
        return rc;

    return boot_jump();
}
