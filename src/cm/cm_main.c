/**
 * Punch BOOT
 *
 * Copyright (C) 2023 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Command mode (command-mode.md): the session, its transfers, the gate, the
 * dispatch of a command, and the task. The handlers are in the other files
 * of src/cm/ (cm_internal.h).
 */

#include "cm_internal.h"
#include <boot/linux_ramoops.h>
#include <pb/command.h>
#include <pb/crypto.h>
#include <pb/delay.h>
#include <pb/device_uuid.h>
#include <pb/plat.h>
#include <pb/task.h>
#include <string.h>

struct pb_command cm_cmd __section(".no_init") __aligned(64);
struct pb_result cm_result __section(".no_init") __aligned(64);
bool cm_authenticated = false;
/*
 * The buffers (command-mode.md 4.3, D-108): the stream's two, which are also
 * the room of every command that needs some. They are all the memory command
 * mode has for data, CM_BUF_SIZE each and one array: a handler gets one from
 * cm_buffer_take() and never names the array.
 *
 * A buffer has one owner at a time. cm_buffer_sent[] is how many bytes of
 * each the host sent with STREAM_PREPARE_BUFFER in this session, with no
 * other use of the buffer since: what a stream write may write, and nothing
 * else of a buffer is ever written. The bytes themselves aren't cleared.
 */
static uint8_t cm_buffer[CM_BUFFERS][CM_BUF_SIZE] __section(".no_init") __aligned(4096);
static size_t cm_buffer_sent[CM_BUFFERS];

/* What the handlers put in the buffers without a check at run time fits a
 * build's buffers: the 1024 bytes of AUTHENTICATE and of a board's request
 * in one, a partition table entry per block device in the two, whose count
 * is a byte on the wire */
_Static_assert(CM_BUF_SIZE >= CM_DATA_XFER_SIZE, "CONFIG_CM_BUF_SIZE_KiB: below a data transfer");
_Static_assert(CONFIG_BIO_MAX_DEVS <= UINT8_MAX,
               "CONFIG_BIO_MAX_DEVS: the table's count is a byte");
_Static_assert(CONFIG_BIO_MAX_DEVS * sizeof(struct pb_result_part_table_entry) <= sizeof(cm_buffer),
               "CONFIG_CM_BUF_SIZE_KiB: no room for CONFIG_BIO_MAX_DEVS table entries");
slc_t cm_slc;

/* The part table response sends the low byte of the bio flags and the SLC
 * response sends slc_t, so both must match the wire values (D-008). */
_Static_assert(BIO_FLAG_BOOTABLE == PB_WIRE_PART_FLAG_BOOTABLE, "bio flag");
_Static_assert(BIO_FLAG_WRITABLE == PB_WIRE_PART_FLAG_WRITABLE, "bio flag");
_Static_assert(BIO_FLAG_ERASE_BEFORE_WRITE == PB_WIRE_PART_FLAG_ERASE_BEFORE_WRITE, "bio flag");
_Static_assert((int)SLC_NOT_CONFIGURED == (int)PB_SLC_NOT_CONFIGURED, "slc value");
_Static_assert((int)SLC_CONFIGURATION == (int)PB_SLC_CONFIGURATION, "slc value");
_Static_assert((int)SLC_CONFIGURATION_LOCKED == (int)PB_SLC_CONFIGURATION_LOCKED, "slc value");
_Static_assert((int)SLC_EOL == (int)PB_SLC_EOL, "slc value");
uint8_t cm_hash[CRYPTO_MD_MAX_SZ];
uuid_t cm_device_uu;

static bool reboot_requested = false;
const struct cm_config *cm_cfg;
/* A transfer inside a command failed or timed out (command-mode.md 4.4,
 * 4.6): the session is over, the command's other transfers fail at once and
 * the task restarts the transport */
static bool transfer_lost;
/* A command ended command mode (command-mode.md 2.3): DEVICE_RESET, a
 * named command that asked for the reset and returned PB_OK (5.6), a boot
 * that returned after the disconnect. The task leaves when the command is
 * done. Nothing else leaves: an error a command returns, -PB_ERR_ABORT too,
 * is the host's result, and command mode goes on (board.md 5.4) */
bool cm_leave_requested;
/* The device left the bus, until the transport is started again: it leaves
 * once, before a jump, before the reset or before a restart */
static bool disconnected;
/* The lines of cm_log_once() that this session has logged, a bit each */
static unsigned int logged_once;
/* The read of AUTHENTICATE's data was lost, with what came of it in buffer 0
 * (cm_auth_data_lost()) */
static bool auth_data_lost;

#ifdef CONFIG_BOOT_LINUX_RAMOOPS
static const struct linux_ramoops_config ramoops = {
    .addr = CONFIG_BOOT_LINUX_RAMOOPS_ADDR,
    .size = CONFIG_BOOT_LINUX_RAMOOPS_SIZE,
    .record_size = CONFIG_BOOT_LINUX_RAMOOPS_RECORD_SIZE,
    .console_size = CONFIG_BOOT_LINUX_RAMOOPS_CONSOLE_SIZE,
    .ftrace_size = CONFIG_BOOT_LINUX_RAMOOPS_FTRACE_SIZE,
    .pmsg_size = CONFIG_BOOT_LINUX_RAMOOPS_PMSG_SIZE,
};
#endif

int cm_error_to_wire(int error_code)
{
    switch (error_code) {
    case PB_OK:
        return PB_RESULT_OK;
    case -PB_ERR:
        return -PB_RESULT_ERROR;
    case -PB_ERR_TIMEOUT:
        return -PB_RESULT_TIMEOUT;
    case -PB_ERR_KEY_REVOKED:
        return -PB_RESULT_KEY_REVOKED;
    case -PB_ERR_SIGNATURE:
        return -PB_RESULT_SIGNATURE_ERROR;
    case -PB_ERR_CHECKSUM:
        return -PB_RESULT_ERROR;
    case -PB_ERR_MEM:
        return -PB_RESULT_MEM_ERROR;
    case -PB_ERR_IO:
        return -PB_RESULT_IO_ERROR;
    case -PB_ERR_NOT_FOUND:
        return -PB_RESULT_NOT_FOUND;
    case -PB_ERR_NOT_AUTHENTICATED:
        return -PB_RESULT_NOT_AUTHENTICATED;
    case -PB_ERR_AUTHENTICATION_FAILED:
        return -PB_RESULT_AUTHENTICATION_FAILED;
    case -PB_ERR_INVALID_ARGUMENT:
        return -PB_RESULT_INVALID_ARGUMENT;
    case -PB_ERR_INVALID_COMMAND:
        return -PB_RESULT_INVALID_COMMAND;
    case -PB_ERR_PART_NOT_FOUND:
        return -PB_RESULT_NOT_FOUND;
    case -PB_ERR_PART_NOT_BOOTABLE:
        return -PB_RESULT_PART_NOT_BOOTABLE;
    case -PB_ERR_PARAM:
        return -PB_RESULT_INVALID_ARGUMENT;
    case -PB_ERR_NOT_SUPPORTED:
        return -PB_RESULT_NOT_SUPPORTED;
    case -PB_ERR_BAD_PAYLOAD:
        return -PB_RESULT_BAD_PAYLOAD;
    default:
        return -PB_RESULT_ERROR;
    }
}

void cm_request_reset_on_success(void)
{
    reboot_requested = true;
}

/*
 * The session ends with the transport (command-mode.md 3.1): when it is
 * (re)started and when a transfer is lost, which is how the transport
 * reports an unplug and a bus reset (usb.md 2.4). The next host starts
 * without authentication and without a stream (5.4).
 */

/* A buffer, for the command that runs to fill and use as its own. What the
 * host sent into it is gone: a stream write of it needs it sent again */
uint8_t *cm_buffer_take(unsigned int id)
{
    cm_buffer_sent[id] = 0;
    return cm_buffer[id];
}

/* STREAM_PREPARE_BUFFER read 'size' bytes from the host into a buffer it
 * took: they are the host's until the buffer is taken again */
void cm_buffer_host_sent(unsigned int id, size_t size)
{
    cm_buffer_sent[id] = size;
}

/* The first 'size' bytes the host sent into a buffer, for a stream write.
 * NULL when it sent fewer in this session, or the buffer was used since */
const uint8_t *cm_buffer_host_data(unsigned int id, size_t size)
{
    return (size <= cm_buffer_sent[id]) ? cm_buffer[id] : NULL;
}

/*
 * A line that a host without authentication can cause with every frame is
 * logged once a session (F-484): the RAM log wraps, and the rest of them
 * would push out what a host reads the log for, such as why a boot was
 * refused. True the first time in a session. A host that starts a session
 * for each frame still gets a line a session.
 */
bool cm_log_once(enum cm_once line)
{
    bool first = !(logged_once & (1u << line));

    logged_once |= (1u << line);
    return first;
}

/*
 * AUTHENTICATE's data isn't kept (command-mode.md 3.3). The handler clears
 * it after the check. When the read of it was lost the buffer is the
 * transport's until that is restarted (usb.md 2.3), so what came of the data
 * is cleared when the next session starts, in cm_start().
 */
void cm_auth_data_lost(void)
{
    auth_data_lost = true;
}

static void cm_session_end(void)
{
    /* What a host sent is its session's (command-mode.md 3.1) */
    memset(cm_buffer_sent, 0, sizeof(cm_buffer_sent));
    logged_once = 0;

#ifdef CONFIG_CM_AUTH
    cm_authenticated = false;
#else
    cm_authenticated = true;
#endif
    cm_stream_end();
}

/* Kconfig's range, for a build that has its configuration from elsewhere:
 * pb_timeout_init_us() refuses 0 and cm_transfer_wait() doesn't look at its
 * result, the caps carry the time as 16 bits of milliseconds (cm_device.c),
 * and an erase's time is a part of it (cm_part.c) */
_Static_assert(CONFIG_CM_TRANSFER_TIMEOUT >= 1 && CONFIG_CM_TRANSFER_TIMEOUT <= 65,
               "CONFIG_CM_TRANSFER_TIMEOUT: 1 to 65 s");

/*
 * Waits for the transfer that was started, for at most
 * CONFIG_CM_TRANSFER_TIMEOUT, and kicks the watchdog while it waits
 * (command-mode.md 4.6): a host that stops in the middle of an exchange
 * neither holds pb for ever nor resets it.
 */
static int cm_transfer_wait(void)
{
    struct pb_timeout to;
    int rc;

    pb_timeout_init_us(&to, CONFIG_CM_TRANSFER_TIMEOUT * 1000000UL);

    do {
        plat_wdog_kick();
        rc = cm_transport_complete();

        if (rc == -PB_ERR_AGAIN && pb_timeout_has_expired(&to)) {
            LOG_ERR("Transfer timed out");
            rc = -PB_ERR_TIMEOUT;
        }
    } while (rc == -PB_ERR_AGAIN);

    return rc;
}

int cm_write(const void *buf, size_t length)
{
    int rc;

    if (transfer_lost)
        return -PB_ERR_IO;

    rc = cm_transport_write(buf, length);

    if (rc == PB_OK)
        rc = cm_transfer_wait();

    /* A transfer that failed ends the session (command-mode.md 4.4) */
    if (rc != PB_OK) {
        transfer_lost = true;
        cm_session_end();
    }

    return rc;
}

int cm_read(void *buf, size_t length)
{
    int rc;

    if (transfer_lost)
        return -PB_ERR_IO;

    /* Nothing to read is done: no transfer (usb.md 2.3, a read of 0 bytes
     * isn't used). A STREAM_PREPARE_BUFFER of size 0 asks for one, accepted
     * or refused; no released front end sends it, but v2.7.1's C API passes
     * any size, and the DWC3 and the cdns3 refuse a read of 0 (F-287) */
    if (length == 0)
        return PB_OK;

    rc = cm_transport_read(buf, length);

    if (rc == PB_OK)
        rc = cm_transfer_wait();

    /* A transfer that failed ends the session (command-mode.md 4.4) */
    if (rc != PB_OK) {
        transfer_lost = true;
        cm_session_end();
    }

    return rc;
}

/*
 * Reads a transfer of 'length' bytes that the host sends whatever the first
 * result said, and drops it: a refused command's exchange still ends as the
 * host expects (command-mode.md 3.2, 4.4). It is read in pieces into the
 * result, which the caller sets afterwards, so that no buffer changes.
 */
int cm_drain(size_t length)
{
    int rc;

    do {
        size_t chunk = (length > sizeof(cm_result)) ? sizeof(cm_result) : length;

        rc = cm_read(&cm_result, chunk);

        if (rc != PB_OK)
            return rc;

        length -= chunk;
    } while (length > 0);

    return PB_OK;
}

/*
 * The device leaves the bus (usb.md 2.5), once until the transport is
 * started again: a second call returns PB_OK, a disconnect that failed isn't
 * tried again. Its error is the caller's: before a jump it is a failed boot,
 * at a restart a failed restart, and both leave command mode so that pb
 * resets (drivers.md 2.3, usb.md 2.1)
 */
int cm_disconnect(void)
{
    int rc = PB_OK;

    if (!disconnected) {
        rc = cm_transport_disconnect();

        if (rc != PB_OK)
            LOG_ERR("Transport disconnect failed (%i)", rc);
    }

    disconnected = true;
    return rc;
}

/*
 * The gate is open for the states it names: the two before locking, EOL
 * (D-011), and a build without a life cycle, which is the core's
 * -PB_ERR_NOT_SUPPORTED for a platform without read_status (platform.md
 * 4.2). Every other value requires authentication (command-mode.md 3.2):
 * a locked device, a life cycle that was never set up (the board init
 * failed before slc_init()) or couldn't be read, and a number that is no
 * state.
 */
static bool slc_requires_auth(void)
{
    switch (cm_slc) {
    case SLC_NOT_CONFIGURED:
    case SLC_CONFIGURATION:
    case SLC_EOL:
    case -PB_ERR_NOT_SUPPORTED:
        return false;
    default:
        return true;
    }
}

/*
 * The gate (command-mode.md 3.2), before anything looks at the frame. A
 * closed device runs two commands before authentication and answers every
 * other frame with NOT_AUTHENTICATED: also a number pb doesn't define and a
 * frame with a wrong magic, so that it doesn't tell which commands it has
 * (D-058).
 */
static bool cm_gate_allows(void)
{
    if (cm_authenticated || !slc_requires_auth())
        return true;

    return (cm_cmd.magic == PB_WIRE_MAGIC) && !pb_wire_requires_auth(&cm_cmd);
}

/*
 * The gate's refusal. Hosts send BOARD_COMMAND's request and
 * STREAM_PREPARE_BUFFER's data whatever the first result says, so the device
 * sends the first result, reads the data and leaves the second to the caller,
 * both NOT_AUTHENTICATED (command-mode.md 3.2, 4.4). Every other refused
 * frame is answered once.
 */
static void cm_gate_refuse(void)
{
    const struct pb_command_board *board_cmd = (const struct pb_command_board *)cm_cmd.request;
    const struct pb_command_stream_prepare_buffer *stream_prep =
        (const struct pb_command_stream_prepare_buffer *)cm_cmd.request;

    pb_wire_init_result(&cm_result, -PB_RESULT_NOT_AUTHENTICATED);

    if (cm_cmd.magic != PB_WIRE_MAGIC)
        return;

    if (cm_cmd.command == PB_CMD_BOARD_COMMAND) {
        cm_write(&cm_result, sizeof(cm_result));

        if (board_cmd->request_size)
            (void)cm_drain(CM_DATA_XFER_SIZE);

        pb_wire_init_result(&cm_result, -PB_RESULT_NOT_AUTHENTICATED);
    } else if (cm_cmd.command == PB_CMD_STREAM_PREPARE_BUFFER) {
        cm_write(&cm_result, sizeof(cm_result));
        (void)cm_drain(stream_prep->size);
        pb_wire_init_result(&cm_result, -PB_RESULT_NOT_AUTHENTICATED);
    }
}

static int pb_command_parse(void)
{
    int rc = PB_OK;

    if (!cm_gate_allows()) {
        if (cm_log_once(CM_ONCE_NOT_AUTHENTICATED))
            LOG_ERR("Not authenticated");
        cm_gate_refuse();
        goto err_out;
    }

    if (!pb_wire_valid_command(&cm_cmd)) {
        LOG_ERR("Invalid command: %i", cm_cmd.command);
        pb_wire_init_result(&cm_result, -PB_RESULT_INVALID_COMMAND);
        goto err_out;
    }

    LOG_DBG("%i", cm_cmd.command);

    pb_wire_init_result(&cm_result, -PB_RESULT_NOT_SUPPORTED);

    switch (cm_cmd.command) {
    case PB_CMD_BOOTLOADER_VERSION_READ:
        rc = cm_cmd_version_read();
        break;
    case PB_CMD_DEVICE_RESET: {
        LOG_INFO("Board reset");
        pb_wire_init_result(&cm_result, PB_RESULT_OK);
        cm_write(&cm_result, sizeof(cm_result));
        cm_leave_requested = true;
        return -PB_ERR_ABORT;
    } break;
    case PB_CMD_PART_TBL_READ:
        rc = cm_cmd_part_tbl_read();
        break;
    case PB_CMD_DEVICE_READ_CAPS:
        rc = cm_cmd_read_caps();
        break;
    case PB_CMD_BOOT_BPAK:
        /* Sends its results itself: none is sent here */
        return cm_cmd_boot_bpak();
    case PB_CMD_PART_TBL_INSTALL: {
        /* In use, not deprecated: how a device gets its table (board.md
         * 2.1, 2.4, command-mode.md 5.3) */
        rc = cm_cmd_part_tbl_install((struct pb_command_install_part_table *)cm_cmd.request);
        pb_wire_init_result(&cm_result, cm_error_to_wire(rc));
    } break;
    case PB_CMD_STREAM_INITIALIZE:
        rc = cm_cmd_stream_init();
        break;
    case PB_CMD_STREAM_PREPARE_BUFFER:
        rc = cm_cmd_stream_prep_buffer();
        break;
    case PB_CMD_STREAM_READ_BUFFER:
        rc = cm_cmd_stream_read();
        break;
    case PB_CMD_STREAM_WRITE_BUFFER:
        rc = cm_cmd_stream_write();
        break;
    case PB_CMD_STREAM_FINALIZE:
        rc = cm_cmd_stream_final();
        break;
    case PB_CMD_PART_BPAK_READ:
        rc = cm_cmd_bpak_read();
        break;
    case PB_CMD_PART_VERIFY:
        rc = cm_cmd_part_verify();
        break;
    case PB_CMD_BOOT_PART:
        return cm_cmd_boot_part();
    case PB_CMD_DEVICE_IDENTIFIER_READ:
        rc = cm_cmd_device_identifier_read();
        break;
    case PB_CMD_PART_ACTIVATE:
        rc = cm_cmd_part_activate();
        break;
    case PB_CMD_AUTHENTICATE:
        rc = cm_cmd_auth();
        break;
    case PB_CMD_AUTH_SET_PASSWORD: {
        /* Reserved: never implemented (command-mode.md 5.8) */
        pb_wire_init_result(&cm_result, -PB_RESULT_NOT_SUPPORTED);
    } break;
    case PB_CMD_BOARD_COMMAND:
        rc = cm_cmd_board();
        break;
    case PB_CMD_COMMAND_LIST:
        rc = cm_cmd_command_list();
        break;
    case PB_CMD_BOARD_STATUS_READ:
        rc = cm_cmd_board_status();
        break;
    case PB_CMD_SLC_SET_CONFIGURATION:
        rc = cm_cmd_slc_set_configuration();
        break;
    case PB_CMD_SLC_SET_CONFIGURATION_LOCK:
        rc = cm_cmd_slc_set_configuration_lock();
        break;
    case PB_CMD_SLC_SET_EOL:
        rc = cm_cmd_slc_set_eol();
        break;
    case PB_CMD_SLC_REVOKE_KEY:
        rc = cm_cmd_slc_revoke_key();
        break;
    case PB_CMD_SLC_READ:
        rc = cm_cmd_slc_read();
        pb_wire_init_result(&cm_result, cm_error_to_wire(rc));
        break;
    case PB_CMD_PART_RESIZE: {
        /* Retired before 1.0.0: the partition table's variants replaced
         * it. A retired command keeps its case and answers NOT_SUPPORTED,
         * behind the gate, and its number is never reused (command-mode.md
         * 5.8, compatibility.md) */
        pb_wire_init_result(&cm_result, -PB_RESULT_NOT_SUPPORTED);
    } break;
    case PB_CMD_BOOT_STATUS:
        rc = cm_cmd_boot_status();
        break;

    case PB_CMD_PART_ERASE: {
        /* Retired in 3.0.0 (D-107): PART_ERASE_BLOCKS replaced it. It
         * erased the blocks a host named in one call of the driver, however
         * many, without a kick (command-mode.md 5.8) */
        pb_wire_init_result(&cm_result, -PB_RESULT_NOT_SUPPORTED);
    } break;
    case PB_CMD_PART_ERASE_BLOCKS:
        rc = cm_cmd_part_erase_blocks();
        break;
    case PB_CMD_LOG_READ:
        rc = cm_cmd_log_read();
        break;
    default: {
        LOG_ERR("Got unknown command: %u", cm_cmd.command);
        pb_wire_init_result(&cm_result, -PB_RESULT_INVALID_COMMAND);
    }
    }

err_out:
    cm_write(&cm_result, sizeof(cm_result));

    /* A named command asked for the reset (command-mode.md 5.6): only when
     * that command returned PB_OK. The request is dropped with a command that
     * failed, and doesn't wait for the next one that succeeds */
    if (reboot_requested) {
        reboot_requested = false;

        if (rc == PB_OK) {
            LOG_INFO("Requesting reboot...");
            cm_leave_requested = true;
            rc = -PB_ERR_ABORT;
        }
    }

    return rc;
}

int cm_init(const struct cm_config *cfg_)
{
    cm_cfg = cfg_;
    return PB_OK;
}

/* Where the task is (command-mode.md 2) */
enum cm_state {
    CM_SETUP, /* Its first call */
    CM_RESTART, /* The session is over: the device leaves the bus (usb.md 2.1) */
    CM_START, /* No session: the transport is to be started */
    CM_CONNECT, /* No session: waiting for the transport (2.2) */
    CM_READ, /* A session: the read of the next command is to be started */
    CM_COMMAND, /* A session: waiting for a command */
};

static enum cm_state state = CM_SETUP;
/* The time the transport has to become ready, from when it was started */
static struct pb_timeout ready_timeout;

/*
 * The starts of the transport since the last command came (F-413). Each
 * start gives the transport CONFIG_CM_TRANSPORT_READY_TIMEOUT again (2.2),
 * so one that says it is ready and is then lost at once, a read that can
 * never be started or a complete() that fails at once, was restarted every
 * round for ever, with the watchdog kicked. After this many starts without a
 * command it is a transport that doesn't start, a failure of the set up's
 * step 6 (2.1): no command mode, and pb resets. A host that unplugs is one
 * start; the next host's first command starts the count again.
 */
#define CM_STARTS_WITHOUT_A_COMMAND_MAX 16
static unsigned int starts_without_a_command;

/* Microseconds in 32 bits, and neither 0 nor UINT32_MAX, which
 * pb_timeout_init_us() refuses: Kconfig's range, for a build that has its
 * configuration from elsewhere */
_Static_assert(CONFIG_CM_TRANSPORT_READY_TIMEOUT >= 1 &&
                   CONFIG_CM_TRANSPORT_READY_TIMEOUT <= (UINT32_MAX - 1) / 1000000,
               "CONFIG_CM_TRANSPORT_READY_TIMEOUT: 1 to 4294 s");

/*
 * What the platform recorded (platform.md 3.8), in the log, where a host
 * reads it without a UART: the state behind a boot that was refused, and
 * what a boot would go on without, such as the RNG (F-427). Nothing of it is
 * on the wire.
 */
static void log_plat_status(void)
{
    static const char *const filters[] = {
        [PLAT_TZ_DRAM_NONE] = "none",
        [PLAT_TZ_DRAM_LATER_STAGE] = "a later stage's",
        [PLAT_TZ_DRAM_ACTIVE] = "active",
        [PLAT_TZ_DRAM_BYPASSED] = "BYPASSED",
    };
    static const char *const engines[] = {
        [PLAT_CRYPTO_ENGINE_NONE] = "none",
        [PLAT_CRYPTO_ENGINE_OK] = "ok",
        [PLAT_CRYPTO_ENGINE_FAILED] = "FAILED",
    };
    static const char *const rngs[] = {
        [PLAT_RNG_NONE] = "none",
        [PLAT_RNG_OK] = "ok",
        [PLAT_RNG_FAILED] = "FAILED",
    };
    static const char *const software[] = {
        [CRYPTO_SW_NONE] = "none",
        [CRYPTO_SW_OK] = "ok",
        [CRYPTO_SW_FAILED] = "FAILED",
    };
    struct plat_status status;
    const char *filter = "unknown";
    const char *engine = "unknown";
    const char *sw = "unknown";
    const char *rng = "unknown";

    /* What the platform leaves unset counts as failed, as for the boot */
    memset(&status, 0, sizeof(status));
    status.tz_dram_filter = PLAT_TZ_DRAM_BYPASSED;
    status.crypto_engine = PLAT_CRYPTO_ENGINE_FAILED;
    status.rng = PLAT_RNG_FAILED;
    plat_get_status(&status);

    if ((size_t)status.tz_dram_filter < ARRAY_SIZE(filters))
        filter = filters[status.tz_dram_filter];
    if ((size_t)status.crypto_engine < ARRAY_SIZE(engines))
        engine = engines[status.crypto_engine];
    if ((size_t)crypto_sw_state() < ARRAY_SIZE(software))
        sw = software[crypto_sw_state()];
    if ((size_t)status.rng < ARRAY_SIZE(rngs))
        rng = rngs[status.rng];

    LOG_INFO("Platform: DRAM filter %s, watchdog %s, crypto engine %s, software crypto %s, "
             "ROM logs %s, RNG %s",
             filter,
             status.wdog_armed ? "armed" : "not armed",
             engine,
             sw,
             status.rom_log ? "found" : "none",
             rng);
}

/* The set up, on the task's first call (command-mode.md 2.1) */
static int cm_setup(void)
{
    int rc;

    LOG_INFO("Initializing command mode");
    log_plat_status();

    /* The USB device port, first. Without it there is no command mode */
    rc = plat_cm_init();

    if (rc != PB_OK) {
        LOG_ERR("Platform init failed (%i)", rc);
        return rc;
    }

#ifdef CONFIG_BOOT_LINUX_RAMOOPS
    /* Only read through command mode, so not set up on the boot path. It
     * reads the region when the log is read. */
    rc = linux_ramoops_init(&ramoops);
    if (rc != PB_OK)
        LOG_ERR("Linux's ramoops log (%i)", rc);
#endif

    rc = cm_board_init();

    if (rc != PB_OK) {
        LOG_ERR("Board init failed (%i)", rc);
        return rc;
    }

    /* The named commands: a bad list is the build's error, no command mode
     * (command-mode.md 2.1, 5.6) */
    size_t commands;
    const struct cm_command *list = cm_commands(&commands);

    rc = cm_commands_check(list, commands, CM_BUF_SIZE);

    if (rc != PB_OK) {
        LOG_ERR("Named commands (%i)", rc);
        return rc;
    }

    cm_slc = slc_read_status();

    /* The device's identity: what DEVICE_IDENTIFIER_READ answers, and what a
     * token is a signature over (command-mode.md 3.3, platform.md 3.7). When
     * it can't be read there is no command mode, as for the set up's other
     * failures: a null UUID is no identity, and a token over it would be
     * every such device's */
    rc = device_uuid(cm_device_uu);

    if (rc != PB_OK) {
        LOG_ERR("Device UUID failed (%i)", rc);
        return rc;
    }

    return PB_OK;
}

/* Starts the transport, and starts it again after a session, when the
 * device has left the bus (CM_RESTART): from here the transport has
 * CONFIG_CM_TRANSPORT_READY_TIMEOUT to become ready (2.2) */
static int cm_start(void)
{
    int rc;

    /* A session starts with nothing: the last one ended with the transport
     * that is (re)started here (command-mode.md 3.1) */
    cm_session_end();
    transfer_lost = false;
    disconnected = false;

    if (auth_data_lost) {
        memset(cm_buffer[0], 0, CM_DATA_XFER_SIZE);
        auth_data_lost = false;
    }

    rc = cm_transport_init();

    if (rc != PB_OK) {
        LOG_ERR("Transport init failed (%i)", rc);
        return -PB_ERR_IO;
    }

    LOG_INFO("Waiting for transport to become ready...");
    pb_timeout_init_us(&ready_timeout, CONFIG_CM_TRANSPORT_READY_TIMEOUT * 1000000UL);

    return PB_OK;
}

/* Leaves command mode (command-mode.md 2.3): the device leaves the bus, and
 * the error ends the loop of the tasks, so that pb resets. A disconnect that
 * fails here changes nothing: the reset follows. A caller that runs the task
 * again all the same finds it at its first call */
static int cm_leave(int rc)
{
    (void)cm_disconnect();
    cm_leave_requested = false;
    state = CM_SETUP;
    return rc;
}

/*
 * Command mode's task (command-mode.md 2, board.md 4.5): a step of what
 * was a loop. A call never waits for the host: without a session it polls
 * the transport once, with one it polls the read of the next command once,
 * and it returns PB_OK to be called again, so that the other tasks run and
 * the core kicks the watchdog meanwhile. A command that has come runs to its
 * end inside the call, with its own kicks and its transfers' timeout (4.6).
 * An error ends the loop of the tasks: the set up failed, the transport
 * didn't start or a restart's disconnect failed, no host came in time, the
 * transport was lost again and again before a command came, a command asked
 * for the reset, or a boot the host started returned after the transport's
 * disconnect or its disconnect failed.
 */
int cm_main_task(void)
{
    int rc;

    for (;;) {
        switch (state) {
        case CM_SETUP:
            rc = cm_setup();

            if (rc != PB_OK)
                return rc;

            starts_without_a_command = 0;
            state = CM_START;
            break;
        case CM_RESTART:
            /* A restart is a disconnect, then the start (usb.md 2.1, 2.5,
             * command-mode.md 2.3): the device leaves the bus and comes
             * back, so that the host sees a new device and starts over.
             * The first start, after the set up, is the start alone */
            rc = cm_disconnect();

            /* A disconnect that fails is a restart that fails, as a start
             * that fails (usb.md 2.1, command-mode.md 2.1): no command mode,
             * and pb resets */
            if (rc != PB_OK)
                return cm_leave(rc);

            state = CM_START;
            break;
        case CM_START:
            if (starts_without_a_command >= CM_STARTS_WITHOUT_A_COMMAND_MAX) {
                LOG_ERR("Transport lost %u times without a command", starts_without_a_command);
                return cm_leave(-PB_ERR_IO);
            }

            starts_without_a_command++;
            rc = cm_start();

            if (rc != PB_OK) {
                state = CM_SETUP;
                return rc;
            }

            state = CM_CONNECT;
            break;
        case CM_CONNECT:
            rc = cm_transport_connect();

            /* The time is the transport's to become ready (2.2): it is
             * looked at only while it isn't. A connect that succeeds in the
             * round the time is up is ready */
            if (rc == -PB_ERR_AGAIN) {
                if (!pb_timeout_has_expired(&ready_timeout))
                    return PB_OK;

                rc = -PB_ERR_TIMEOUT;
            }

            if (rc != PB_OK) {
                LOG_ERR("Transport init error (%i)", rc);
                return cm_leave(rc);
            }

            LOG_INFO("Transport ready");
            state = CM_READ;
            break;
        case CM_READ:
            /* A frame is run as it came, never with what the frame before
             * it left (command-mode.md 4.1): a short frame is the
             * transport's error (usb.md 2.3), and with this no controller's
             * handling of one matters here */
            memset(&cm_cmd, 0, sizeof(cm_cmd));
            rc = cm_transport_read(&cm_cmd, sizeof(cm_cmd));

            /* Lost while no transfer ran is the error of the next one that
             * is started (usb.md 4.3): the session is over, the transport
             * is restarted and the device waits for a host (command-mode.md
             * 2.2, 3.1). In the next round, so that the tasks run and the
             * watchdog is kicked also when the start fails again */
            if (rc != PB_OK) {
                LOG_ERR("Read error %i", rc);
                state = CM_RESTART;
                return PB_OK;
            }

            state = CM_COMMAND;
            return PB_OK;
        case CM_COMMAND:
            rc = cm_transport_complete();

            /* No command yet */
            if (rc == -PB_ERR_AGAIN)
                return PB_OK;

            /* Every other error is lost, a timeout too (usb.md 2.4): the
             * transport is restarted and the device waits for a host */
            if (rc != PB_OK) {
                LOG_ERR("Read error %i", rc);
                state = CM_RESTART;
                break;
            }

            /* A command came: the transport works */
            starts_without_a_command = 0;
            rc = pb_command_parse();

            if (cm_leave_requested)
                return cm_leave(rc);

            if (transfer_lost) {
                /* The session is over: the transport is restarted and the
                 * device is back at waiting for a host (command-mode.md
                 * 3.1, 4.4, 4.6) */
                LOG_ERR("Transfer lost (%i), restarting the transport", rc);
                state = CM_RESTART;
                break;
            }

            if (rc != PB_OK)
                LOG_ERR("Command error %i", rc);

            /* Read the next command */
            state = CM_READ;
            break;
        }
    }
}

DEFINE_TASK(cm_main, cm_main_task);
