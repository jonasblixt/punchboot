/**
 * \file wire.h
 *
 * Punch BOOT
 *
 * Copyright (C) 2020 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * This file contains the 'wire' format for the punchboot bootloader. The
 *  various structs and defines are used for sending data between host and
 *  device.
 *
 * Generally a struct pb_command is sent from the host and the device is
 * expected to respond with a struct pb_result.
 *
 * Additional read/writes are optional but must always be terminated by
 * sending a struct pb_result
 *
 *
 * The #pb_commands enum encodes all of the available commands.
 *
 */

#ifndef INCLUDE_PB_WIRE_H_
#define INCLUDE_PB_WIRE_H_

#include <pb-tools/compat.h>
#include <pb-tools/error.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * \def PB_WIRE_MAGIC
 * Magic number present in all the command and result headers.
 *
 * \def PB_COMMAND_REQUEST_MAX_SIZE
 * Maximum number of bytes that can be embedded in a command request
 *
 * \def PB_RESULT_RESPONSE_MAX_SIZE
 * Maximum number of bytes that can be embedded in a response result
 *
 */

#define PB_WIRE_MAGIC               0x50424c30 /* PBL0 */
#define PB_COMMAND_REQUEST_MAX_SIZE 504
#define PB_RESULT_RESPONSE_MAX_SIZE 504

/*! \public
 *
 * The punchboot protocol support two different methods of authentication.
 * The device may choose to implement more then one.
 */
enum pb_auth_method {
    PB_AUTH_INVALID, /*!< Invalid, guard */
    PB_AUTH_ASYM_TOKEN, /*!< Use a signature based authentication token */
    PB_AUTH_PASSWORD, /*!< Use a password based authentication */
};

/*! \public
 * Punchboot commands
 */
enum pb_commands {
    PB_CMD_INVALID,
    PB_CMD_DEVICE_RESET,
    PB_CMD_DEVICE_IDENTIFIER_READ,
    PB_CMD_DEVICE_READ_CAPS,
    PB_CMD_SLC_SET_CONFIGURATION,
    PB_CMD_SLC_SET_CONFIGURATION_LOCK,
    PB_CMD_SLC_SET_EOL,
    PB_CMD_SLC_REVOKE_KEY,
    PB_CMD_SLC_READ,
    PB_CMD_BOOTLOADER_VERSION_READ,
    PB_CMD_PART_TBL_READ,
    PB_CMD_PART_TBL_INSTALL,
    PB_CMD_PART_VERIFY,
    PB_CMD_PART_ACTIVATE,
    PB_CMD_PART_BPAK_READ,
    PB_CMD_PART_ERASE, /* Retired in 3.0.0: PB_CMD_PART_ERASE_BLOCKS */
    PB_CMD_AUTHENTICATE,
    PB_CMD_AUTH_SET_PASSWORD,
    PB_CMD_STREAM_INITIALIZE,
    PB_CMD_STREAM_PREPARE_BUFFER,
    PB_CMD_STREAM_WRITE_BUFFER,
    PB_CMD_STREAM_FINALIZE,
    PB_CMD_BOOT_PART,
    PB_CMD_BOOT_BPAK,
    PB_CMD_BOARD_COMMAND,
    PB_CMD_BOARD_STATUS_READ,
    PB_CMD_STREAM_READ_BUFFER,
    PB_CMD_PART_RESIZE,
    PB_CMD_BOOT_STATUS,
    PB_CMD_LOG_READ,
    PB_CMD_COMMAND_LIST,
    PB_CMD_PART_ERASE_BLOCKS,
    PB_CMD_END, /* Sentinel, must be the last entry */
};

enum pb_slc {
    PB_SLC_INVALID,
    PB_SLC_NOT_CONFIGURED,
    PB_SLC_CONFIGURATION,
    PB_SLC_CONFIGURATION_LOCKED,
    PB_SLC_EOL,
};

/**
 * Punchboot command structure (512 bytes)
 *
 */
PACK(struct pb_command {
    uint32_t magic; /*!< PB wire format magic, set to 'PBL0' and changed
                        for breaking changes in the protocol */
    uint8_t command; /*!< Command to be executed, from enum pb_commands */
    uint8_t rz[3]; /*!< Reserved */
    uint8_t request[PB_COMMAND_REQUEST_MAX_SIZE]; /*<! Optional request data */
});

/**
 * Punchboot command result (512 bytes)
 *
 */
PACK(struct pb_result {
    uint32_t magic; /*!< PB wire format magic */
    int8_t result_code; /*!< Command result code */
    uint8_t rz[3]; /*!< Reserved */
    uint8_t response[PB_RESULT_RESPONSE_MAX_SIZE]; /*!< Response data */
});

/**
 * Device capabilities
 */
PACK(struct pb_result_device_caps {
    uint8_t stream_no_of_buffers; /*!< Number of stream buffers */
    uint32_t stream_buffer_size; /*!< Size of stream buffers in bytes */
    uint16_t operation_timeout_ms; /*!< Generic operation timeout */
    uint16_t part_erase_timeout_ms; /*!< Maximum erase time for a partition */
    uint8_t bpak_stream_support; /*!< Set to 1 if the device supports
                                 receiving concatenated bpak archives */

    uint32_t chunk_transfer_max_bytes; /*!< Maximum number of bytes in one
                                                                   transfer */
    uint8_t rz[18]; /*!< Reserved */
});

/**
 * Read partition table response
 */
PACK(struct pb_result_part_table_read {
    uint8_t no_of_entries; /*!< Number of partitions in the following data */
    uint8_t rz[31]; /*!< Reserved */
});

/**
 * \def PB_WIRE_PART_FLAG_BOOTABLE
 * The partition is bootable
 *
 * \def PB_WIRE_PART_FLAG_OTP
 * The partition can only be written once
 *
 * \def PB_WIRE_PART_FLAG_WRITABLE
 * The partition is writeable
 *
 * \def PB_WIRE_PART_FLAG_ERASE_BEFORE_WRITE
 * The partition must be erased before any write operation
 */

#define PB_WIRE_PART_FLAG_BOOTABLE           (1 << 0)
#define PB_WIRE_PART_FLAG_OTP                (1 << 1)
#define PB_WIRE_PART_FLAG_WRITABLE           (1 << 2)
#define PB_WIRE_PART_FLAG_ERASE_BEFORE_WRITE (1 << 3)

PACK(struct pb_result_part_table_entry {
    uint8_t uuid[16]; /*!< Partition UUID */
    char description[37]; /*!< Textual description of partition */
    uint64_t first_block; /*!< Partition start block */
    uint64_t last_block; /*!< Last(inclusive) block of partition */
    uint16_t block_size; /*!< Block size */
    uint8_t flags; /*!< Flags */
    uint8_t rz[56]; /*!< Reserved */
});

/**
 * Initialize streaming to or from a partition
 *
 */
PACK(struct pb_command_stream_initialize {
    uint8_t part_uuid[16]; /*!< Partition UUID */
    uint8_t rz[16]; /*!< Reserved */
});

/**
 * Prepare buffer to receive data
 *
 * This command must always be followd by a data transfer corresponding the
 *  size field.
 */
PACK(struct pb_command_stream_prepare_buffer {
    uint32_t size; /*!< Bytes to transfer into buffer */
    uint8_t id; /*!< Buffer ID */
    uint8_t rz[27]; /*!< Reserved */
});

/**
 * Write data from an internal buffer to a partition
 */
PACK(struct pb_command_stream_write_buffer {
    uint32_t size; /*!< Bytes to transfer from buffer to partition */
    uint64_t offset; /*!< Offset in bytes into the partition */
    uint8_t buffer_id; /*!< Source buffer id */
    uint8_t rz[19]; /*!< Reserved */
});

/**
 * Read data from a partition to an internal buffer
 *
 * This command does not need a prepare_buffer CMD before it.
 */
PACK(struct pb_command_stream_read_buffer {
    uint32_t size; /*!< Bytes to transfer from partition to buffer */
    uint64_t offset; /*!< Offset in bytes into the partition */
    uint8_t buffer_id; /*!< Source buffer id */
    uint8_t rz[19]; /*!< Reserved */
});

/**
 * Authentication command
 *
 * The authentication command must be followed by a write opertion by the host
 * that contains the authentication data.
 */
PACK(struct pb_command_authenticate {
    uint8_t method; /*!< Method to use for authenticaton see enum pb_auth_method */
    uint16_t size; /*!< Authentication data size in bytes */
    uint32_t key_id; /*!< Optional key id for token based auth */
    uint8_t rz[25]; /*!< Reserved */
});

/**
 * Verify partition
 *
 * The device computes a sha256 hash and compares with the input hash
 */
PACK(struct pb_command_verify_part {
    uint8_t uuid[16]; /*!< UUID of partition to verify */
    uint8_t sha256[32]; /*!< Expected sha256 hash */
    uint32_t size; /*!< Size in bytes */
    uint8_t bpak; /*!< Parse bpak header */
    uint8_t rz[2]; /*!< Reserved */
});

/**
 * Activate bootable partition command
 *
 */
PACK(struct pb_command_activate_part {
    uint8_t uuid[16]; /*!< UUID of partition to activate */
    uint8_t rz[16]; /*!< Reserved */
});

/**
 * Read BPAK header command
 *
 * If the last 4kByte of the partition contains a valid bpak header the
 * header is sent to the host using this command.
 */
PACK(struct pb_command_read_bpak {
    uint8_t uuid[16]; /*!< Partition UUID */
    uint8_t rz[16]; /*!< Reserved */
});

/**
 * Erase partition command, PB_CMD_PART_ERASE
 *
 * Retired in 3.0.0: the command answers PB_RESULT_NOT_SUPPORTED, and
 * PB_CMD_PART_ERASE_BLOCKS replaces it. The layout stays.
 */
PACK(struct pb_command_erase_part {
    uint8_t uuid[16]; /*!< UUID of partition to erase */
    uint32_t start_lba; /*!< First lba to erase */
    uint32_t block_count; /*!< Number of blocks to erase */
    uint8_t rz[8]; /*!< Reserved */
});

/**
 * Erase blocks of a partition, PB_CMD_PART_ERASE_BLOCKS
 *
 * The device erases whole erase units of the medium from first_block on,
 * until block_count blocks are erased or its time is up, and at least one.
 * The result says how many blocks it erased: the host asks again from the
 * next block until it has them all.
 */
PACK(struct pb_command_part_erase_blocks {
    uint8_t uuid[16]; /*!< UUID of the partition */
    uint64_t first_block; /*!< First block to erase, counted from the
                               partition's first block */
    uint32_t block_count; /*!< Number of blocks to erase, at most */
    uint8_t rz[4]; /*!< Reserved */
});

/**
 * Erase blocks result
 */
PACK(struct pb_result_part_erase_blocks {
    uint32_t block_count; /*!< Number of blocks erased, from first_block on */
    uint8_t rz[28]; /*!< Reserved */
});

/**
 * Install default partition table
 */
PACK(struct pb_command_install_part_table {
    uint8_t uu[16];
    uint8_t variant;
});

/**
 * Read device identifier
 */
PACK(struct pb_result_device_identifier {
    uint8_t device_uuid[16]; /*!< Device UUID */
    char board_id[16]; /*!< Board id string */
    uint8_t rz[23]; /*!< Reserved */
});

/**
 * Security Life Cycle (SLC) result
 */
PACK(struct pb_result_slc {
    uint8_t slc; /*!< SLC state */
    uint16_t unrevocable; /*!< Bit n: active key n of the key status can't be revoked. 16 bits
                             for the key status' 16 slots. 0 from a device before 3.0.0 */
    uint8_t rz[29]; /*!< Reserved */
});

/**
 * Active/Revoked keys result
 */
PACK(struct pb_result_slc_key_status {
    uint32_t active[16]; /*!< ID's of keys that are active */
    uint32_t revoked[16]; /*!< ID's of keys that are revoked */
});

/**
 * Revoke key command
 */
PACK(struct pb_command_revoke_key {
    uint32_t key_id; /*!< ID of key to revoke */
    uint8_t rz[28]; /*!< Reserved */
});

/**
 * Boot from partition command
 */
PACK(struct pb_command_boot_part {
    uint8_t uuid[16]; /*!< UUID of bootable partition */
    uint8_t verbose; /*!< Verbose boot output */
    uint8_t rz[15]; /*!< Reserved */
});

/**
 * Ram boot command
 *
 * A bpak image is transfered to ram and executed
 */
PACK(struct pb_command_bpak_boot {
    uint8_t verbose; /*!< Verbose boot output */
    uint8_t uuid[16]; /*!< Make it look like we are booting this part */
    uint8_t rz[15]; /*!< Reserved */
});

/**
 * Board specific command
 *
 * This optional command, when called will run a function in the board module
 * that can be unique for a board.
 */
PACK(struct pb_command_board {
    uint32_t command; /*!< Board command to run */
    uint32_t request_size; /*!< Request size in bytes */
    uint32_t response_buffer_size; /*!< Maximum amount of data that can be
                                       included in the response */
    uint8_t rz[20]; /*!< Reserved */
});

/**
 * The result structure for the board command
 */
PACK(struct pb_result_board {
    uint32_t size; /*!< Bytes to read after the result structure */
    uint8_t rz[28]; /*!< Reserved */
});

/**
 * The named commands' list (doc/architecture/command-mode.md 5.6)
 *
 * COMMAND_LIST answers with this result, then 'count' entries of
 * struct pb_result_command_list_entry when 'count' isn't 0. A command is
 * run with PB_CMD_BOARD_COMMAND, by pb_id() of its name.
 */
PACK(struct pb_result_command_list {
    uint32_t count; /*!< Entries to read after the result structure */
    uint8_t rz[28]; /*!< Reserved */
});

/**
 * A named command in the list
 */
PACK(struct pb_result_command_list_entry {
    char name[32]; /*!< 1 to 31 characters of [a-z0-9-], NUL padded */
    char help[80]; /*!< One line, at most 79 characters, NUL padded */
    uint8_t rz[16]; /*!< Reserved */
});

/**
 * Board status result
 */
PACK(struct pb_result_board_status {
    uint32_t size; /*!< Bytes to read after the result structure */
    uint8_t rz[28]; /*!< Reserved */
});

/**
 * Boot status result
 **/

PACK(struct pb_result_boot_status {
    uint8_t uuid[16]; /*!< Active boot partition */
    char status[16]; /*!< Optional, textual status message */
});

/**
 * \def PB_LOG_ID_PB
 * pb's own RAM log, pb_id("pb"). A log of 0 selects it too.
 *
 * \def PB_LOG_ID_LIST
 * The logs the device has, as text: one line per log with its name, a space
 * and a description. pb_id("list")
 *
 * Other logs are selected by pb_id() of their name, e.g. "rom" for the boot
 * ROM's log on SoCs that keep one.
 */
#define PB_LOG_ID_PB   0x8c837982
#define PB_LOG_ID_LIST 0x658c2704

/**
 * Read a log
 *
 * Positions count the bytes written to the log since the device started, so
 * they stay the same while the log grows or wraps. A log that doesn't change
 * (e.g. the ROM's) starts at 0 and its head is its length. The device answers
 * with a pb_result_log_read. When its size is not zero, that many bytes of log
 * follow, then a final pb_result.
 *
 * Devices without the log answer -PB_RESULT_NOT_FOUND, devices without a RAM
 * log answer -PB_RESULT_NOT_SUPPORTED for pb's log, and devices older than this
 * command -PB_RESULT_INVALID_COMMAND.
 *
 * 3.0.0 is the first release with this command. No released device has it
 * without the 'log' field: a build from master before 3.0.0 (2.8.0, never
 * released) does, reads pb's log whatever the field says and answers with a
 * 'log' of 0.
 */
PACK(struct pb_command_log_read {
    uint32_t position; /*!< Position of the first byte to read */
    uint32_t size; /*!< Maximum number of bytes to read */
    uint32_t log; /*!< Log to read, pb_id() of its name. 0 is pb's RAM log */
    uint8_t rz[20]; /*!< Reserved */
});

/**
 * Read RAM log result
 */
PACK(struct pb_result_log_read {
    uint32_t position; /*!< Position of the first byte sent. Larger than the
                            requested position if those bytes were
                            overwritten */
    uint32_t size; /*!< Bytes to read after the result structure */
    uint32_t head; /*!< Bytes written to the log so far, the position after
                        the newest byte */
    uint32_t log; /*!< The log that was read, pb_id() of its name. 0 from a
                       build of master before 3.0.0, which only reads pb's log */
    uint8_t rz[16]; /*!< Reserved */
});

/**
 * Initializes and resets a command structure. The magic value is populated and
 *  the command code is set.
 *
 * @param[out] command Pointer to a command structure
 * @param[in] command_code The actual command code
 *
 * @return PB_RESULT_OK on success or a negative number on errors
 */
int pb_wire_init_command(struct pb_command *command, enum pb_commands command_code);

/**
 * Initializes and resets a command structure. The magic value is populated,
 *  the command code is set and the request array is populated with data.
 *
 * @param[out] command Pointer to a command structure
 * @param[in] command_code The actual command code
 * @param[in] data Pointer to data that will be stored in the request array
 * @param[in] size Number of bytes of data
 *
 * @return PB_RESULT_OK on success or a negative number on errors
 */
int pb_wire_init_command2(struct pb_command *command,
                          enum pb_commands command_code,
                          void *data,
                          size_t size);

/**
 * Initializes and resets a result structure. The magic value is populated
 * and the result code is set.
 *
 * @param[out] result pointer to a pb_result structure
 * @param[in] result_code The result code
 *
 * @return PB_RESULT_OK on success or a negative number on errors
 *
 */
int pb_wire_init_result(struct pb_result *result, enum pb_results result_code);

/**
 * Initializes and resets a result structure. The magic value is populated
 * and the result code is set.
 *
 * @param[out] result pointer to a pb_result structure
 * @param[in] result_code The result code
 * @param[in] data Pointer to data that will be stored in the response array
 * @param[in] size size in bytes of the data
 *
 * @return PB_RESULT_OK on success or a negative number on errors
 *
 */
int pb_wire_init_result2(struct pb_result *result,
                         enum pb_results result_code,
                         void *data,
                         size_t size);
/**
 * Checks that a command is valid and contains the correct magic number
 *
 * @param[in] command The command to check
 *
 * @return True on if the command is valid or false if not
 */
bool pb_wire_valid_command(struct pb_command *command);

/**
 * Checks that a result is valid and contains the correct magic number
 *
 * @param[in] result The result to check
 *
 * @return True on if the result is valid or false if not
 */
bool pb_wire_valid_result(struct pb_result *result);

/**
 * Checks if a command requires the user to authenticate before issuing the
 * command.
 *
 * @param[in] command The command to check
 *
 * @return True if the command requires an authenticated session
 */
bool pb_wire_requires_auth(struct pb_command *command);

/**
 * Translates a punchboot command to a textual representation
 *
 * @param[in] cmd The command
 *
 * @return a string or ""
 */
const char *pb_wire_command_string(enum pb_commands cmd);

/**
 * Translates a punchboot security life cycle value to a string
 *
 * @param[in] slc SLC value
 *
 * @return a string or ""
 */
const char *pb_wire_slc_string(enum pb_slc slc);

#endif // INCLUDE_PB_WIRE_H_
