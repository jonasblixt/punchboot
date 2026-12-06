/**
 * Punch BOOT
 *
 * Copyright (C) 2023 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef INCLUDE_PB_BIO_H
#define INCLUDE_PB_BIO_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <uuid.h>

/**
 * Block IO device flags
 *
 * These flags generally apply for the command mode interface, i.e. internally
 * there is always full access to the device. BIO_FLAG_BOOTABLE being the
 * only exception.
 *
 * \def BIO_FLAG_BOOTABLE
 * This is an acceptable boot device
 *
 * \def BIO_FLAG_RFU1
 * Reserved for future use
 *
 * \def BIO_FLAG_WRITABLE
 * Write access
 *
 * \def BIO_FLAG_ERASE_BEFORE_WRITE
 * The medium only clears bits when it is written: bio_write() erases the
 * blocks it writes first (bio.md 3.3)
 *
 * \def BIO_FLAG_RFU4, BIO_FLAG_RFU7 to BIO_FLAG_RFU15
 * Reserved for future use
 *
 * \def BIO_FLAG_VISIBLE
 * Block device is visible
 *
 * \def BIO_FLAG_READABLE
 * Read access
 */

#define BIO_FLAG_BOOTABLE           BIT(0)
#define BIO_FLAG_RFU1               BIT(1)
#define BIO_FLAG_WRITABLE           BIT(2)
#define BIO_FLAG_ERASE_BEFORE_WRITE BIT(3)
#define BIO_FLAG_RFU4               BIT(4)
#define BIO_FLAG_VISIBLE            BIT(5)
#define BIO_FLAG_READABLE           BIT(6)
#define BIO_FLAG_RFU7               BIT(7)
#define BIO_FLAG_RFU8               BIT(8)
#define BIO_FLAG_RFU9               BIT(9)
#define BIO_FLAG_RFU10              BIT(10)
#define BIO_FLAG_RFU11              BIT(11)
#define BIO_FLAG_RFU12              BIT(12)
#define BIO_FLAG_RFU13              BIT(13)
#define BIO_FLAG_RFU14              BIT(14)
#define BIO_FLAG_RFU15              BIT(15)

typedef int bio_dev_t;
typedef unsigned int lba_t;

typedef int (*bio_read_t)(bio_dev_t dev, lba_t lba, size_t length, void *buf);
typedef int (*bio_write_t)(bio_dev_t dev, lba_t lba, size_t length, const void *buf);
/* A driver's erase is one erase unit of the medium a call: the largest that
 * starts at first_lba and that count blocks cover whole. *erased is how many
 * blocks that was, 1 to count (bio.md 3.6) */
typedef int (*bio_erase_t)(bio_dev_t dev, lba_t first_lba, size_t count, size_t *erased);
typedef int (*bio_call_t)(bio_dev_t dev, int param);

/**
 * Allocate a new block device
 *
 * @param[in] first_lba First LBA
 * @param[in] last_lba Last LBA
 * @param[in] block_size Block size in bytes
 * @param[in] uu Device UUID
 * @param[in] description String description of device
 *
 * @return A new block device handle on success,
 *         -PB_ERR_MEM, When the block device pool is full,
 *         -PB_ERR_PARAM, On invalid lba's or block_size, or a UUID that
 *                        another device has
 */
bio_dev_t bio_allocate(lba_t first_lba,
                       lba_t last_lba,
                       size_t block_size,
                       const uuid_t uu,
                       const char *description);

/**
 * Release all block devices.
 *
 * Intended for unit tests, which need a clean block device pool between
 * test cases.
 */
void bio_reset(void);

/**
 * Allocate a new block device from a parent device
 *
 * This will inherit I/O callbacks and flags from the parent device
 *
 * @param[in] parent Parent block device
 * @param[in] first_lba First LBA
 * @param[in] last_lba Last LBA
 * @param[in] block_size Block size in bytes
 * @param[in] uu Device UUID
 * @param[in] description String description of device
 *
 * @return A new block device handle on success,
 *         -PB_ERR_MEM, When the block device pool is full,
 *         -PB_ERR_PARAM, On invalid parent device, invalid lba's or
 *                        block_size, a range that isn't inside the
 *                        parent's, or a UUID that another device has
 */
bio_dev_t bio_allocate_parent(bio_dev_t parent,
                              lba_t first_lba,
                              lba_t last_lba,
                              size_t block_size,
                              const uuid_t uu,
                              const char *description);

/**
 * Check if a device handle is valid
 *
 * @return true if valid otherwise false
 */
bool bio_valid(bio_dev_t dev);

/**
 * Find block device by uuid
 *
 * @param[in] uu Block device UUID
 *
 * @return Block device handle on success,
 *         -PB_ERR_NOT_FOUND, If not device was found
 */
bio_dev_t bio_get_part_by_uu(const uuid_t uu);

/**
 * Find block device by uuid string
 *
 * @param[in] uu_str Block device UUID string
 *
 * @return Block device handle on success,
 *         -PB_ERR_NOT_FOUND, If not device was found,
 *         -PB_ERR_PARAM, Bad UUID string
 */
bio_dev_t bio_get_part_by_uu_str(const char *uu_str);

/**
 * Set I/O ops for device
 *
 * @param[in] dev Block device handle
 * @param[in] read Read callback function
 * @param[in] write Write callback function
 *
 * @return PB_OK on success,
 *        -PB_ERR_PARAM on invalid device handle
 */
int bio_set_ios(bio_dev_t dev, bio_read_t read, bio_write_t write);

/**
 * Set erase I/O ops for device
 *
 * @param[in] dev Block device handle
 * @param[in] erase Erase callback function
 *
 * @return PB_OK on success,
 *        -PB_ERR_PARAM on invalid device handle
 */
int bio_set_ios_erase(bio_dev_t dev, bio_erase_t erase);

int bio_set_private(bio_dev_t dev, uintptr_t priv);
uintptr_t bio_get_private(bio_dev_t dev);

/**
 * Block device size in bytes
 *
 * @param[in] dev Block device handle
 *
 * @return Size in bytes, on success
 *        -PB_ERR_PARAM on invalid device handle
 */
int64_t bio_size(bio_dev_t dev);

/**
 * Block device, block size in bytes
 *
 * @param[in] dev Block device handle
 *
 * @return Block size in bytes, on success
 *        -PB_ERR_PARAM on invalid device handle
 */
ssize_t bio_block_size(bio_dev_t dev);

/**
 * Get block device description string
 *
 * @param[in] dev Block device handle
 *
 * @return Pointer to description string, on success
 *         NULL, on errors
 */
const char *bio_get_description(bio_dev_t dev);

/**
 * Get HAL flags for device. The HAL flags are indended to be used
 * by the underlying hardware for the block device. Normally the get/set
 * function is only called by the low-level drivers.
 *
 * @param[in] dev Device handle
 *
 * @return Bit flags, on success,
 *         -PB_ERR_PARAM, on bad device handle
 */
int bio_get_hal_flags(bio_dev_t dev);

/**
 * Set HAL flags for device.
 *
 * @param[in] dev Block device handle
 * @param[in] flags Bit flags to set
 *
 * @return PB_OK, on success,
 *        -PB_ERR_PARAM, on bad device handle
 */
int bio_set_hal_flags(bio_dev_t dev, uint8_t flags);

/**
 * Get flags from block device
 *
 * @param[in] dev Block device handle
 *
 * @return Flag bits, on success
 *        -PB_ERR_PARAM, on bad device handle
 */
int bio_get_flags(bio_dev_t dev);

/**
 * Set flags on block device. This will overwrite the flag bits and clear
 * out any flags set previously.
 *
 * @param[in] dev Block device handle
 * @param[in] flags Flags to set
 *
 * @return PB_OK, on success,
 *        -PB_ERR_PARAM, on bad device handle
 */
int bio_set_flags(bio_dev_t dev, uint16_t flags);

/**
 * Set and clear flags on block device
 *
 * @param[in] dev Block device handle
 * @param[in] clear_flags Flags to clear
 * @param[in] set_flags Flags to set
 *
 * @return PB_OK, on success,
 *        -PB_ERR_PARAM, on bad device handle
 */
int bio_clear_set_flags(bio_dev_t dev, uint16_t clear_flags, uint16_t set_flags);

/**
 * The partitions a host may read in bulk (bio.md 2.4, command-mode.md 5.3,
 * F-083): every device with one of these UUIDs gets BIO_FLAG_READABLE, those
 * that exist now and the partitions a table makes later, also by an install.
 * The board's list, board.readable_parts, which board_setup() gives before
 * the partition table is set up. The array is kept, not copied.
 *
 * @param[in] uus The UUIDs, none of them NULL
 * @param[in] length Their number, 0 for none
 *
 * @return PB_OK on success,
 *        -PB_ERR_PARAM, when the array is NULL with a length, or an entry is
 */
int bio_set_readable(const unsigned char *const *uus, size_t length);

/**
 * Get UUID of block device
 *
 * @param[in] dev Block device handle
 *
 * @return UUID, on success
 *         NULL, on errors
 */
const unsigned char *bio_get_uu(bio_dev_t dev);

/**
 * Get the last block particular device. This returns the physical block
 * offset of the underlying block device.
 *
 * @param[in] dev Block device handle
 *
 * @return Last LBA, on success
 *         -PB_ERR_PARAM, on bad device handle
 */
int64_t bio_get_last_block(bio_dev_t dev);

/**
 * Get the first block particular device. This returns the physical block
 * offset of the underlying block device.
 *
 * @param[in] dev Block device handle
 *
 * @return First LBA, on success
 *         -PB_ERR_PARAM, on bad device handle
 */
int64_t bio_get_first_block(bio_dev_t dev);

/**
 * Get the number of blocks of particular device.
 *
 * @param[in] dev Block device handle
 *
 * @return Number of blocks, on success: up to 2^32, which is why the three
 *         block getters return 64 bits
 *         -PB_ERR_PARAM, on bad device handle
 */
int64_t bio_get_no_of_blocks(bio_dev_t dev);

/**
 * Read data from block device
 *
 * @param[in] dev Block device handle
 * @param[in] lba Start block to read from
 * @param[in] length Length in bytes
 * @param[out] buf Output buffer
 *
 * @return PB_OK, on success, also for a length of 0,
 *         -PB_ERR_NOT_SUPPORTED, when there is no underlying read function,
 *         -PB_ERR_PARAM, bad device handle, or lba and/or length is out of
 *                        range,
 *         -PB_ERR_ALIGN, a buffer that doesn't start on a cache line (pb/dma.h),
 *         -PB_ERR_IO, Driver I/O errors,
 *         -PB_ERR_TIMEOUT, Driver timeouts
 */
int bio_read(bio_dev_t dev, lba_t lba, size_t length, void *buf);

/**
 * Write data to block device
 *
 * @param[in] dev Block device handle
 * @param[in] lba Start block to write to
 * @param[in] length Length in bytes
 * @param[in] buf Input buffer
 *
 * @return PB_OK, on success, also for a length of 0,
 *         -PB_ERR_NOT_SUPPORTED, when there is no underlying write function,
 *         -PB_ERR_STATE, a partition whose device's table an install
 *         changed: until the reset (bio.md 4),
 *         -PB_ERR_PARAM, bad device handle, or lba and/or length is out of
 *                        range,
 *         -PB_ERR_IO, Driver I/O errors,
 *         -PB_ERR_TIMEOUT, Driver timeouts
 */
int bio_write(bio_dev_t dev, lba_t lba, size_t length, const void *buf);

/**
 * Erase block device
 *
 * All the blocks, one erase unit of the medium after the other, without a
 * kick of the watchdog: for a few blocks. A caller that owns the time uses
 * bio_erase_unit() (bio.md 3.3).
 *
 * @param[in] dev Block device handle
 * @param[in] first_lba First block to erase
 * @param[in] count Number of blocks to erase
 *
 * @return PB_OK, on success, also for a count of 0,
 *         -PB_ERR_NOT_SUPPORTED, when there is no underlying erase function,
 *         -PB_ERR_STATE, a partition whose device's table an install
 *         changed: until the reset (bio.md 4),
 *         -PB_ERR_PARAM, bad device handle, first_lba and/or count is
 *                        out of range, or a range the medium's erase units
 *                        can't cover exactly,
 *         -PB_ERR_IO, Driver I/O errors,
 *         -PB_ERR_TIMEOUT, Driver timeouts
 */
int bio_erase(bio_dev_t dev, lba_t first_lba, size_t count);

/**
 * Erase one erase unit of the medium (bio.md 3.6)
 *
 * The largest unit that starts at first_lba and that count blocks cover
 * whole. A caller erases a range unit by unit with it, and kicks the
 * watchdog or looks at the clock in between.
 *
 * @param[in] dev Block device handle
 * @param[in] first_lba First block to erase
 * @param[in] count Number of blocks to erase, at most
 * @param[out] erased Number of blocks erased: 1 to count, 0 for a count of
 *                    0 and after an error
 *
 * @return As bio_erase(), and -PB_ERR_IO for a driver that erased nothing
 *         or more than count
 */
int bio_erase_unit(bio_dev_t dev, lba_t first_lba, size_t count, size_t *erased);

/**
 * Install partition table on a device
 *
 * The table's callback writes the board's layout of 'variant' to the device.
 * The device's partitions stay the ones it had until the reset (bio.md 4).
 * A table that changes them makes them refuse writes and erases until then
 * (bio_set_table_changed()).
 *
 * @param[in] part_uu Destination part uuid
 * @param[in] configuration_index Optional configuration/variant
 *
 * @return PB_OK, on success
 *         -PB_ERR_NOT_FOUND, when no device has the uuid,
 *         -PB_ERR_NOT_SUPPORTED, if there is no callback,
 *         or the callback's error: -PB_ERR_PARAM for a variant the board
 *         doesn't have, -PB_ERR_IO and -PB_ERR_TIMEOUT from the driver
 */
int bio_install_partition_table(const uuid_t part_uu, int variant);

/**
 * Sets the partition install callback for 'dev'
 *
 * @param[in] dev Block device handle
 * @param[in] cb Callback function
 *
 * @return PB_OK, on success,
 *        -PB_ERR_PARAM, on bad device device handle
 */
int bio_set_install_partition_cb(bio_dev_t dev, bio_call_t cb);

/**
 * The partition table on 'dev' changed: an install wrote a table whose
 * partitions aren't the ones 'dev' has (bio.md 4). The table's callback calls
 * it before it writes the new table. From then until the reset bio_write()
 * and bio_erase() of the partitions of 'dev' answer -PB_ERR_STATE: their
 * blocks may be another partition's on the medium. 'dev' itself, where the
 * table is, is written as before. The first call logs that pb must be
 * reset.
 *
 * @param[in] dev Block device handle
 *
 * @return PB_OK, on success,
 *        -PB_ERR_PARAM, on bad device handle
 */
int bio_set_table_changed(bio_dev_t dev);

/**
 * Tell the driver that a complete write to 'dev' ended without errors
 *
 * Command mode calls this when the host finalizes a stream that wrote to
 * 'dev'. Devices without a callback need nothing.
 *
 * @param[in] dev Block device handle
 *
 * @return PB_OK, on success or when there is no callback,
 *        -PB_ERR_PARAM, on bad device handle,
 *         or the callback's error
 */
int bio_write_done(bio_dev_t dev);

/**
 * Sets the write done callback for 'dev', see bio_write_done()
 *
 * Partitions allocated with bio_allocate_parent() don't inherit it.
 *
 * @param[in] dev Block device handle
 * @param[in] cb Callback function, 'param' is always 0
 *
 * @return PB_OK, on success,
 *        -PB_ERR_PARAM, on bad device handle
 */
int bio_set_write_done_cb(bio_dev_t dev, bio_call_t cb);

#endif
