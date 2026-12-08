/**
 * Punch BOOT
 *
 * Copyright (C) 2023 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * libpbstate: the OS's side of pb's state (boot.md 3.7). The block, its two
 * copies and the policy's area are the core's (boot/pbstate_core.h), which
 * pb has too; A/B's operations are pbstate_ab.c's. What is here is the
 * storage: two files, a lock on the primary, and errno.
 */

#include <boot/pb_state_blob.h>
#include <boot/pbstate_core.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "pbstate.h"
#include "pbstate_ab.h"

/* pbstate_ab.h's systems are the header's */
typedef char system_none_is_0[(PBSTATE_SYSTEM_NONE == PBSTATE_AB_SYSTEM_NONE) ? 1 : -1];
typedef char system_a_is_1[(PBSTATE_SYSTEM_A == PBSTATE_AB_SYSTEM_A) ? 1 : -1];
typedef char system_b_is_2[(PBSTATE_SYSTEM_B == PBSTATE_AB_SYSTEM_B) ? 1 : -1];

static struct pb_boot_state state;
static const char *primary_device;
static const char *backup_device;

/* The primary, open and locked, from a load to its save */
static int primary_fd = -1;
static bool primary_wr;

static pbstate_printfunc_t printfunc;

#define LOG(fmt, ...) \
    if (printfunc)    \
    printfunc(fmt, ##__VA_ARGS__)

static int write_block(int fd, const struct pb_boot_state *block)
{
    size_t write_sz = 0;
    const char *buffer = (const char *)block;
    size_t buffer_len = sizeof(*block);

    do {
        ssize_t write_now = write(fd, buffer + write_sz, buffer_len - write_sz);
        if (write_now == -1) {
            return -errno;
        }
        write_sz += write_now;
    } while (write_sz < buffer_len);

    return 0;
}

static int read_block(int fd, struct pb_boot_state *block)
{
    size_t read_sz = 0;
    char *buffer = (char *)block;
    size_t buffer_len = sizeof(*block);

    do {
        ssize_t read_now = read(fd, buffer + read_sz, buffer_len - read_sz);
        if (read_now == 0) {
            return -EIO;
        } else if (read_now == -1) {
            return -errno;
        }
        read_sz += read_now;
    } while (read_sz < buffer_len);

    return 0;
}

/* The core's storage. An error is a negative errno, which the core hands
 * back as it is */
static int read_copy(void *ctx, unsigned int copy, struct pb_boot_state *block)
{
    int backup_fd;
    int rc;
    (void)ctx;

    if (copy == PBSTATE_COPY_PRIMARY)
        return read_block(primary_fd, block);

    backup_fd = open(backup_device, primary_wr ? O_RDWR : O_RDONLY);

    if (backup_fd == -1)
        return -errno;

    rc = read_block(backup_fd, block);
    close(backup_fd);
    return rc;
}

static int write_copy(void *ctx, unsigned int copy, const struct pb_boot_state *block)
{
    int backup_fd;
    int rc;
    (void)ctx;

    if (copy == PBSTATE_COPY_PRIMARY) {
        if (lseek(primary_fd, 0, SEEK_SET) == (off_t)-1)
            return -errno;

        rc = write_block(primary_fd, block);

        if (rc != 0) {
            LOG("Could not write primary config data (%i)\n", rc);
        }

        return rc;
    }

    backup_fd = open(backup_device, O_WRONLY | O_DSYNC);

    if (backup_fd == -1) {
        rc = -errno;
        LOG("Error: Could not open '%s' (%i)\n", backup_device, rc);
        return rc;
    }

    /* Synchronize backup partition with primary partition */
    rc = write_block(backup_fd, block);

    if (rc != 0) {
        LOG("Could not write backup config data (%i)\n", rc);
    }

    close(backup_fd);
    return rc;
}

static const struct pbstate_io io = {
    .read = read_copy,
    .write = write_copy,
};

static void log_check(enum pbstate_check check)
{
    if (check == PBSTATE_CHECK_MAGIC) {
        LOG("Error: Incorrect magic\n");
    } else if (check == PBSTATE_CHECK_CRC) {
        LOG("Error: CRC failed\n");
    }
}

static int open_and_load_state(bool wr)
{
    struct pbstate_report report;
    int rc;
    int fd;

    fd = open(primary_device, wr ? (O_RDWR | O_DSYNC) : O_RDONLY);

    if (fd == -1)
        return -errno;

    // We only take a lock on the primary device fd. The library shall ensure
    // that we don't interact with the backup device if we can't get a lock
    // on the primary device.
    do {
        rc = flock(fd, wr ? LOCK_EX : LOCK_SH);
    } while (rc == -1 && errno == EINTR);

    if (rc != 0) {
        rc = -errno;
        goto err_close_out;
    }

    primary_fd = fd;
    primary_wr = wr;

    // The primary, and when it can't be read or is corrupt the backup, as
    // pb does (F-405). A primary that is okay is all that is read: a write
    // replaces the backup anyway.
    rc = pbstate_core_load(&io, &state, &report);

    if (report.primary_rc == 0)
        log_check(report.primary_check);

    if (report.backup_read && report.backup_rc == 0)
        log_check(report.backup_check);

    if (rc == 0)
        return fd;

    /* No good copy */
    if (rc > 0)
        rc = -EIO;

    flock(fd, LOCK_UN);
err_close_out:
    close(fd);
    primary_fd = -1;
    return rc;
}

static int close_and_save_state(int fd, bool wr)
{
    int rc = 0;

    /* The CRC, the primary, then the backup */
    if (wr)
        rc = pbstate_core_commit(&io, &state);

    flock(fd, LOCK_UN);
    close(fd);
    primary_fd = -1;
    /* Ensure that data is written to disk. A read wrote nothing: it doesn't
     * flush every file system on the device */
    if (wr)
        sync();
    return rc;
}

/*
 * Opens the state for one of A/B's operations. The area is A/B's when the
 * state's policy is (boot.md 3.7): another policy's state is refused,
 * -ENOTSUP, and nothing of it is taken or changed.
 */
static int open_ab(bool wr, struct pb_ab_state **ab)
{
    int fd = open_and_load_state(wr);

    if (fd < 0)
        return fd;

    *ab = pbstate_core_policy_area(&state, PB_STATE_POLICY_AB);

    if (*ab == NULL) {
        LOG("Error: The state is another boot policy's (0x%08x)\n", (unsigned int)state.policy);
        close_and_save_state(fd, false);
        return -ENOTSUP;
    }

    return fd;
}

/* A/B's operation is done: saves when it changed the area, and its error
 * is the library's */
static int close_ab(int fd, int ab_rc)
{
    if (ab_rc == 0)
        return close_and_save_state(fd, true);

    close_and_save_state(fd, false);
    return (ab_rc == PBSTATE_AB_ERR_VERIFIED) ? -EPERM : -EINVAL;
}

int pbstate_init(const char *p_device, const char *b_device, pbstate_printfunc_t _printfunc)
{
    primary_device = p_device;
    backup_device = b_device;
    printfunc = _printfunc;

    return 0;
}

int pbstate_is_system_active(pbstate_system_t system)
{
    struct pb_ab_state *ab;
    int result;
    int fd = open_ab(false, &ab);

    if (fd < 0)
        return fd;

    result = pbstate_ab_is_active(ab, system);

    close_and_save_state(fd, false);
    return result;
}

int pbstate_is_system_verified(pbstate_system_t system)
{
    struct pb_ab_state *ab;
    int result;
    int fd = open_ab(false, &ab);

    if (fd < 0)
        return fd;

    result = pbstate_ab_is_verified(ab, system);

    close_and_save_state(fd, false);
    return (result < 0) ? -EINVAL : result;
}

int pbstate_get_remaining_boot_attempts(unsigned int *boot_attempts)
{
    struct pb_ab_state *ab;

    if (boot_attempts == NULL)
        return -EINVAL;

    int fd = open_ab(false, &ab);

    if (fd < 0)
        return fd;

    (*boot_attempts) = ab->remaining_boot_attempts;

    close_and_save_state(fd, false);
    return 0;
}

int pbstate_force_rollback(void)
{
    struct pb_ab_state *ab;
    int fd = open_ab(true, &ab);

    if (fd < 0)
        return fd;

    return close_ab(fd, pbstate_ab_force_rollback(ab));
}

int pbstate_get_errors(uint32_t *error)
{
    struct pb_ab_state *ab;
    int fd = open_ab(false, &ab);

    if (fd < 0)
        return fd;

    (*error) = ab->error;

    close_and_save_state(fd, false);
    return 0;
}

int pbstate_clear_error(uint32_t mask)
{
    struct pb_ab_state *ab;
    int fd = open_ab(true, &ab);

    if (fd < 0)
        return fd;

    ab->error &= ~mask;

    return close_and_save_state(fd, true);
}

int pbstate_switch_system(pbstate_system_t system, uint32_t boot_attempts)
{
    struct pb_ab_state *ab;
    int fd = open_ab(true, &ab);

    if (fd < 0)
        return fd;

    return close_ab(fd, pbstate_ab_switch(ab, system, boot_attempts));
}

int pbstate_invalidate_system(pbstate_system_t system)
{
    struct pb_ab_state *ab;
    int fd = open_ab(true, &ab);

    if (fd < 0)
        return fd;

    return close_ab(fd, pbstate_ab_invalidate(ab, system));
}

int pbstate_set_system_verified(pbstate_system_t system)
{
    struct pb_ab_state *ab;
    int fd = open_ab(true, &ab);

    if (fd < 0)
        return fd;

    return close_ab(fd, pbstate_ab_set_verified(ab, system));
}

/* The board's registers are the board's whatever the policy (board.md 6) */
int pbstate_read_board_reg(unsigned int index, uint32_t *value)
{
    if (index > (PB_STATE_NO_OF_BOARD_REGS - 1))
        return -EINVAL;

    int fd = open_and_load_state(false);

    if (fd < 0)
        return fd;

    (void)pbstate_core_read_board_reg(&state, index, value);

    close_and_save_state(fd, false);

    return 0;
}

int pbstate_write_board_reg(unsigned int index, uint32_t value)
{
    if (index > (PB_STATE_NO_OF_BOARD_REGS - 1))
        return -EINVAL;

    int fd = open_and_load_state(true);

    if (fd < 0)
        return fd;

    (void)pbstate_core_write_board_reg(&state, index, value);

    return close_and_save_state(fd, true);
}

int pbstate_clear_set_board_reg(unsigned int index, uint32_t clear, uint32_t set)
{
    uint32_t value = 0;

    if (index > (PB_STATE_NO_OF_BOARD_REGS - 1))
        return -EINVAL;

    int fd = open_and_load_state(true);

    if (fd < 0)
        return fd;

    (void)pbstate_core_read_board_reg(&state, index, &value);
    (void)pbstate_core_write_board_reg(&state, index, (value & ~clear) | set);

    return close_and_save_state(fd, true);
}
