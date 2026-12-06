# The block device contract

**State: reviewed (2026-11-12), D-064, D-067 to D-070, D-073, D-093, D-107.** Level 3
(`process.md`).

What a block device is in pb (`include/pb/bio.h`, `src/bio.c`): what the boot, command mode, a
boot source policy and a board may rely on when they read, write and erase one, and what a
driver that registers one provides. It builds on `drivers.md`, which every driver follows. Vendor
neutral: where each driver stands is section 8.

Changing `bio`, a storage driver or a partition table: read this and `drivers.md`, then go
through the checklist (section 7). Section 6 is fixed for a product in the field.

**Not yet in the code (F-nnn)** marks what the code doesn't do yet. The commit that fixes the
finding removes the marker and updates section 8.

**No open items.** What the review decided (D-067 to D-070, D-093), as written into the
text:

| Item | Rule                                                                         |
| ---- | ---------------------------------------------------------------------------- |
| 1    | The core owns a length that isn't whole blocks; a driver sees whole blocks   |
|      | only (3.1, 3.2)                                                              |
| 2    | No read at a byte offset for now. A part that doesn't start on a block of    |
|      | its device is refused, as released (3.1)                                     |
| 3    | An installed table is in effect after the reset. One that changed the        |
|      | partitions locks their writes and erases until then (4, D-093)               |
| 4    | `bio_write()` erases what it writes where the flag is set (3.2, 3.3,         |
|      | D-107). A driver's erase is one erase unit a call (3.6)                      |
| 5    | A device is left as it is at the jump, nothing in flight (5)                 |
| 6    | `bio_erase()` counts blocks, not bytes (3.3)                                 |
|      | `bio_write()` is optional, whatever the flags say (3.2)                      |

## 1. Words and scope

| Word      | Means                                                                                   |
| --------- | --------------------------------------------------------------------------------------- |
| Device    | A range of blocks of one size with a UUID, read, written and erased through `bio`       |
| Partition | A device that is a range of another one (its parent): made by a partition table         |
| Handle    | `bio_dev_t`: 0 and up is a device, a negative value is an error. 0 is a valid device    |
| Block     | The device's unit, `bio_block_size()` bytes. An LBA counts blocks from the device's own |
|           | first block                                                                             |
| User      | Whoever calls `bio_*()`: the boot, command mode, a boot source policy, a board          |
| Driver    | Whoever registers a device and gives its callbacks                                      |

Not here: what a host may do with a partition (`command-mode.md` 5.3), which partition boots
(`boot.md` 3), the board's choice of table (`board.md` 2.4), the in place source, which is
memory that is mapped and not read through `bio` (`boot.md` 4.1).

What is on a device is input (`security.md` 3): whoever writes the storage controls every
byte, the partition table too. `bio` carries bytes; nothing it returns is trusted before the
boot verified it.

## 2. Devices

### 2.1 Registration

A driver registers its devices in its `init` (`drivers.md` 2.1), which the board's `init()`
calls (`board.md` 2.3): `bio_allocate()` with the block range, the block size, the UUID and a
description, then the callbacks (`bio_set_ios()`, `bio_set_ios_erase()`) and the flags.

- **The UUID is the board's** and fixed for the product (`board.md` 8). A driver takes it from
  its configuration and invents none.
- **The pool** holds `CONFIG_BIO_MAX_DEVS` devices, partitions included. A full pool is
  `-PB_ERR_MEM`: the board's failure (`board.md` 2.1).
- **A device is registered once.** A driver that is set up again doesn't add its devices a
  second time.
- **The range is what the medium has**, read from it and checked before use: a size of 0, or
  one the handle can't express, is refused (`drivers.md` 5, F-200).
- LBAs are 32 bits (`lba_t`): 2 TiB of 512 byte blocks. `bio_size()` is 64 bits.

### 2.2 Partitions

A partition table makes partitions with `bio_allocate_parent()` (section 4). A partition:

- **Lies inside its parent.** Its range is in the parent's blocks, as the table says, and the
  core checks that it is inside.
- **Has the parent's block size**, callbacks, driver flags and private value, and starts with
  the parent's flags. It doesn't get the parent's `write_done` or its table's install callback.
- **Is addressed from its own first block.** A user never adds the partition's offset; the
  driver's callback gets the parent's LBA.

### 2.3 The block size

One per device, from the driver: 512 bytes on MMC and SD, the erase sector on a NOR (4 KiB on
the RT1060 EVK's).

- **A user asks `bio_block_size()`** and never assumes 512. The GPT takes blocks of 512 to
  4096 bytes: the protective MBR and each header one block, the array whole blocks (F-283).
- **The largest block is `CONFIG_BIO_MAX_BLOCK_SIZE`** (4 KiB), the size of the core's block
  buffer (3.1). A device with a larger one is refused at registration.
- A format that puts something at a fixed byte position (bpak's header in a partition's last
  4 KiB, `boot.md` 4.4) needs a block size that divides that position. What doesn't start on
  a block isn't read (3.1).

### 2.4 Flags

Sixteen flags per device. Their meaning for a host is `command-mode.md` 5.3, and their low byte
is on the wire (section 6).

| Flag                 | Set by                                | Means                                |
| -------------------- | ------------------------------------- | ------------------------------------ |
| `VISIBLE`            | The driver, for what a host may see;  | The device exists for a host         |
|                      | the board hides what it may not       |                                      |
| `WRITABLE`           | The driver; the core takes it away    | A host may write and erase it        |
|                      | from the device a table is on         |                                      |
| `READABLE`           | The board's list (`readable_parts`,   | A host may read it in bulk           |
|                      | `bio_set_readable()`), by UUID        |                                      |
| `BOOTABLE`           | The boot source policy, never a board | A candidate for a boot (`boot.md` 3) |
|                      | (`board.md` 6) or a driver            |                                      |
| `ERASE_BEFORE_WRITE` | The driver. It stays on the device a  | The medium only clears bits when it  |
|                      | table is on                           | is written: a write erases (3.3)     |

- **The flags gate the host, not pb.** Inside pb every device can be read and written whatever
  its flags say. The core itself obeys two: `BOOTABLE`, and `ERASE_BEFORE_WRITE`, by which a
  write erases (3.3).
- **A driver sets no more than the medium allows**: a device that must never be written from
  command mode is registered without `WRITABLE`, and one a host must not see without
  `VISIBLE` (an eMMC's RPMB).
- The other bits are reserved and zero.

### 2.5 The driver's own

Eight driver flags (`bio_set_hal_flags()`, `bio_get_hal_flags()`) and one private value
(`bio_set_private()`) per device, for the driver to tell its devices apart. Partitions inherit
both. Nobody else reads them.

### 2.6 Finding a device

- **By its UUID**: `bio_get_part_by_uu()`, or `bio_get_part_by_uu_str()` for the UUID as
  text. `-PB_ERR_NOT_FOUND` when no device has it. A UUID names at most one device.
- **All of them**: a handle is a number from 0 to `CONFIG_BIO_MAX_DEVS` less one, and
  `bio_valid()` says whether it is a device. A user that lists the devices tries every
  number and skips the ones that aren't.
- **What a device is**: `bio_get_uu()`, `bio_get_description()`, `bio_block_size()`,
  `bio_size()` in bytes, `bio_get_no_of_blocks()`, and `bio_get_first_block()` and
  `bio_get_last_block()`, a partition's place on its parent, which the partition table's
  read reports (section 6). For a handle that isn't a device each answers `-PB_ERR_PARAM`, or
  NULL.
- **The flags**: `bio_get_flags()`, `bio_set_flags()`, `bio_clear_set_flags()` (2.4).
- **A handle is good until the reset**, and a user may keep one.
- `bio_reset()` releases every device. It is for the tests.

## 3. Reading, writing, erasing

Every call is synchronous (`drivers.md` 2.2): when it returns, the work is done or it failed,
and nothing is in flight. The return codes are `drivers.md` 3's. A range outside the device is
`-PB_ERR_PARAM`, checked by the core with arithmetic that can't wrap, before the driver is
called.

### 3.1 Function : bio_read() [mandatory]

```
Argument : bio_dev_t dev, lba_t lba, size_t length, void *buf
Return   : int, PB_OK or -PB_ERR_*
```

Reads `length` bytes from block `lba` of the device into `buf`.

- **Exactly `length` bytes are written to `buf`**, never more.
- **`length` is bytes.** A length that isn't whole blocks is the core's: the last
  block is read into the core's block buffer and the bytes asked for are copied.
- **A length of 0** is `PB_OK` and reads nothing; the driver isn't called.
- **The buffer** starts on a cache line and owns its lines (`drivers.md` 4.3).
  One that doesn't is refused, `-PB_ERR_ALIGN`, before the driver is called. An image part
  whose load address doesn't is the boot's to bounce, not `bio`'s.
- **No limit on the length** but the device's size: the driver splits a request its controller
  can't take in one piece. How long a call takes is its caller's to bound, by how much it
  asks for (`drivers.md` 3).
- **A failed read** leaves `buf` with unknown content. The caller doesn't use it (F-173).
- `-PB_ERR_NOT_SUPPORTED`: the device has no read.

**No read at a byte offset, for now** (D-068). A read starts on a block. An image's parts
start where its format puts them, and bpak aligns them to 512 bytes: on a device with larger
blocks (the NOR's 4 KiB) a part that doesn't start on a block isn't read, and the boot fails
with `-PB_ERR_ALIGN` when it reaches that part, as in every release (F-220). An image's first
part always starts on a block: it is at the partition's first byte. A read at a byte offset
in the core would lift the limit; it is noted in `roadmap.md`.

The driver's callback:

```
Argument : bio_dev_t dev, lba_t lba, size_t length, void *buf
Return   : int, PB_OK or -PB_ERR_*
```

- `lba` is the parent's, `length` whole blocks and never 0, `buf` owns its lines.
- It finds its device with `bio_get_private()` or its driver flags.
- It does its own cache maintenance (`drivers.md` 4.2) and waits with a bound.

### 3.2 Function : bio_write() [optional]

```
Argument : bio_dev_t dev, lba_t lba, size_t length, const void *buf
Return   : int, PB_OK or -PB_ERR_*
```

Writes `length` bytes of `buf` from block `lba` on.

- **Exactly `length` bytes are read from `buf`**, never more.
- **A length that isn't whole blocks.** The core writes the last block from its
  block buffer: the bytes given, then zeros (`command-mode.md` 5.4). Nothing is read back to
  keep what the block held.
- **When it returns PB_OK the data is on the medium**: the device accepted it and is ready
  again. There is no cache to flush.
- **A write that fails** leaves any of the blocks written, in any order. Writing isn't atomic;
  what needs it writes two copies (`boot.md` 3.7).
- **It erases what it writes** on a device with `ERASE_BEFORE_WRITE` (3.3, D-107): the blocks
  the write covers, the last one whole, then it writes them.
- A length of 0, the buffer and the limit as for a read.
- `-PB_ERR_NOT_SUPPORTED`: the device has no write.
- `-PB_ERR_STATE`: a partition whose table an install changed, until the reset (section 4).

### 3.3 Function : bio_erase() [optional]

```
Argument : bio_dev_t dev, lba_t first_lba, size_t count
Return   : int, PB_OK or -PB_ERR_*
```

Erases `count` blocks from `first_lba`. A device whose medium has no erase, or whose driver
has none, answers `-PB_ERR_NOT_SUPPORTED` (MMC and SD today: `part erase` isn't supported on
them).

- **The count is blocks, not bytes** (D-069). A read and a write take bytes because the core
  can make a partial block whole: it pads a write and trims a read. An erase can't be padded:
  half a block can't be erased, so a byte count that isn't whole blocks could only be refused.
  With blocks the request that has no meaning can't be made. The wire counts in blocks too
  (`PART_ERASE`, `compatibility.md`).
- **Exactly those blocks**, whatever the medium's own erase units are. A driver that erases in
  larger units uses one only where the range covers it whole.
- **What an erased block reads as** isn't promised. A user that needs zeros writes them.
- **A count of 0** is `PB_OK`, and the driver isn't called.
- **A range the medium's erase units can't cover exactly** answers `-PB_ERR_PARAM`, and
  nothing is erased: a device's block is its medium's smallest erase unit (2.3), so on the
  media pb has every range of blocks can be.
- **Time**: the driver's header says how long an erase unit takes at most (`drivers.md` 3).
  Erasing is the slow operation of a medium that has it. `bio_erase()` erases all the blocks
  it is given, unit after unit, and kicks nothing: it is for a caller with a few blocks. A
  caller that owns the time erases a unit at a time (3.6), as command mode does
  (`command-mode.md` 4.6).
- A failure leaves some of the blocks erased.
- `-PB_ERR_STATE`: as for a write (3.2).

**`ERASE_BEFORE_WRITE`.** The driver sets it on a device whose medium only clears bits when
it is written (NOR). It means: a write stores the bytes it is given only on blocks that have
been erased since they were last written.

- **`bio_write()` erases** (D-067, D-107): on a device with the flag a write erases the
  blocks it covers and then writes them, so no user has to know the medium: a host, a
  policy's state, a board. Until 3.0.0 the writer erased.
- **The flag is the medium's**: a partition is erased when the device it is on has the flag,
  whatever was set on the partition since.
- **Exactly the blocks it writes**, as an erase (above): a larger erase unit only where the
  write covers it whole. A last block the core pads is written whole (3.2), so it is erased
  whole.
- **No check for blocks that are blank.** A user that erases first, as the users of released
  hosts did, gets its bytes written; its blocks are erased twice.
- **Time**: a write there is its erase and its write. A chunk is sized by both
  (`drivers.md` 3, `command-mode.md` 4.6); the board's buffer and watchdog fit the medium.
- **A write that fails** may leave blocks erased and not written (3.2).
- A device with the flag and no erase is written as it is.

### 3.4 Function : bio_write_done() [optional]

```
Argument : bio_dev_t dev
Return   : int, PB_OK or -PB_ERR_*
```

Tells the driver that a complete write of the device ended without an error. Command mode
calls it when a host finalizes a stream that wrote something and no write failed
(`command-mode.md` 5.4). A device without the callback (`bio_set_write_done_cb()`) answers
PB_OK.

It is for a medium where what was written must be made the one that is used: an eMMC's boot
partition, which becomes the one the ROM boots from. The switch is made only here, after the
whole write, so that a write that is cut off leaves the old one in use.

- A partition doesn't inherit it: it is the device's.
- A driver may prepare for it in the write (the eMMC's driver moves the ROM's choice off the
  boot partition that is being written), and says so in its header.

### 3.5 Function : bio_install_partition_table() [optional]

```
Argument : const uuid_t part_uu, int variant
Return   : int, PB_OK or -PB_ERR_*
```

Writes the board's layout of that variant to the device (`board.md` 2.4,
`command-mode.md` 5.3). The new table is in effect after the reset (section 4). The callback
is the partition table's, set on the device the table is on
(`bio_set_install_partition_cb()`). Without one: `-PB_ERR_NOT_SUPPORTED`.

### 3.6 Function : bio_erase_unit() [optional]

```
Argument : bio_dev_t dev, lba_t first_lba, size_t count, size_t *erased
Return   : int, PB_OK or -PB_ERR_*
```

Erases one erase unit of the medium: the largest that starts at `first_lba` and that `count`
blocks cover whole. `*erased` is how many blocks that was, 1 to `count`. For a caller that
owns the time: it erases a range unit by unit, and between two it kicks the watchdog, looks
at the clock or answers a host (`command-mode.md` 4.6).

- The device, the range, a count of 0 (PB_OK, `*erased` is 0) and the errors are
  `bio_erase()`'s (3.3). `*erased` is 0 after an error.
- **The driver's callback is this function** (`bio_erase_t`, `bio_set_ios_erase()`): one
  unit a call, `lba` the parent's, `count` never 0. It knows the medium's units and their
  times; no caller does. A driver that answers PB_OK with no blocks, or with more than it
  was asked for, is refused by the core with `-PB_ERR_IO`.
- `-PB_ERR_PARAM`: no erase unit starts at `first_lba` and fits `count`.

## 4. Partition tables

A table reads a device and makes its partitions. Two: the GPT (`src/drivers/partition/gpt.c`,
the format is the UEFI specification's) and the static table, which is the board's data for a
device with no table on it (`board.md` 2.4).

- **A table on the medium is input** (`security.md` 3). Every entry is checked before a
  partition is made of it: inside the device, outside the table's own blocks, first not after
  last, values that fit `lba_t`. An entry that fails is skipped and logged, an empty entry is
  skipped, and the others are made.
- **A table can't make pb jump to anything.** It names where images are; the boot verifies
  them (`security.md` 3). It can hide a system or point two UUIDs at the same blocks; pb then
  ends in command mode.
- **Repair writes only what is bad** (F-195), and only a copy whose place the good copy gives.
  A device whose table can't be repaired has no partitions; command mode installs one
  (`board.md` 2.1).
- **A table that is installed is in effect after the reset** (D-093), as in every
  release. Until then the device's partitions are the ones of the table that pb read at
  its start, and every handle stays good.
  1. **A table that changes the partitions locks their writes.** Changed: another number of
     partitions, a UUID that isn't one of the device's partitions, or other blocks. The
     names, the types and the attributes don't count. The table's callback calls
     `bio_set_table_changed()` on the device before it writes, and from then until the reset
     `bio_write()` and `bio_erase()` of the device's partitions answer `-PB_ERR_STATE`. The
     first call logs that pb must be reset. Their blocks may be another partition's in the
     new table: a write there was F-194. Reads stay allowed.
  2. **The lock holds until the reset**, whatever is installed after it. An install that
     fails while it writes a changed table locks too: some of it may be on the medium.
  3. **The device itself, and other devices, aren't locked.** The table is written on the
     device, and an eMMC's boot partitions are devices of their own.
  4. **A table that changes nothing locks nothing**: a flow that installs the layout that is
     on the device goes on writing. A variant that is refused before anything is written
     changes nothing.

  Considered and not taken: in effect at once (D-070), with the changed partitions
  released and their handles dead, and the core's state set up again. It was more than a
  reset is worth.
- **The static table** is checked like the board's other data (`board.md` 3): entries inside
  the device, not overlapping, sizes in whole blocks.

## 5. What a driver leaves behind

- **Nothing is in flight** when a call returned (section 3), so a storage driver has no `stop`
  (`drivers.md` 2.3). The core has nothing to stop on the device it loaded from
  (`platform.md` 4.5).
- **The device stays as the last call left it** at the jump: its bus mode, the partition an
  eMMC has selected, the controller enabled. The next stage sets the device up again and
  relies on nothing of it.
- **The ROM can boot from it after every reset** (`platform.md` 2.1). A driver that puts the
  medium in a mode the ROM can't start from says in its header what brings it back: the
  device's reset pin, which is the board's to wire and to configure, or a reset the platform
  makes cold. On jiffy the ROM booted from the eMMC after each of 12 warm resets, with the bus
  mode pb left; its eMMC ignores RST_n (F-078, F-079).
- **What a driver changes on the medium for good** (an eMMC's boot bus conditions, the boot
  partition that is enabled) is named in its header, with the configuration that keeps the
  medium's own.

## 6. Fixed (compatibility)

For a product in the field (D-008, `system.md` 5.1):

- The flags' low byte, bit for bit, and what each means (`command-mode.md` 7,
  `compatibility.md`: `abi.txt` holds the values).
- What the partition table's read reports for a partition: the first and the last block on
  its parent, the block size.
- A write to a device with `ERASE_BEFORE_WRITE` stores its bytes, whatever the blocks held
  (3.3, D-107), from 3.0.0 on. A host that erases first and then writes gets them written too.
- An eMMC's boot partition becomes the ROM's choice when a stream that wrote it is finalized
  (3.4), not before.
- The devices' and the partitions' UUIDs are the board's (`board.md` 8).

`bio`'s functions and a driver's callbacks are the porting API: they change with a major
release at most (D-018).

## 7. Review checklist

For a new storage driver or partition table, and for a change to one or to `bio`:

- [ ] `drivers.md` 7.
- [ ] Each device is registered once, with the board's UUID, a size read from the medium and
      checked, and no more flags than the medium allows.
- [ ] The callbacks take whole blocks, read and write exactly `length` bytes of the buffer,
      and split what the controller can't take at once.
- [ ] When a write returns PB_OK the data is on the medium.
- [ ] An erase erases one unit, never a block outside the range, and says how many blocks it
      was; the header gives each unit's time.
- [ ] On a medium that is erased, the board's chunk (its buffer) fits the watchdog and the
      host's timeout with the erase counted (3.3).
- [ ] The header says what the driver leaves behind (section 5) and what it changes for good.
- [ ] A user takes the block size from `bio_block_size()`, checks every result, and uses
      nothing of a failed read. One that lists the devices skips the handles that aren't one.
- [ ] A table checks every entry before it makes a partition of it.
- [ ] A table's install calls `bio_set_table_changed()` before it writes a table whose
      partitions aren't the device's, and not for one whose partitions are.
- [ ] Nothing of section 6 changed.
- [ ] The conformance suite runs against the new driver or its model (section 8).

## 8. Conformance

Where each driver is (2026-11-14). Read in the code, not run, unless a test is named; "the
suite" is the conformance suite below.

| Requirement                 | MMC, SD (uSDHC)    | FlexSPI NOR       | Host disk, RAM disk | Finding |
| --------------------------- | ------------------ | ----------------- | ------------------- | ------- |
| A second `init` adds no     | yes (`test_mmc_`   | yes: it fails,    | yes: it fails, the  |         |
| devices                     | `emmc`, `_sd`)     | the UUID is taken | UUID is taken       |         |
| The medium's size checked   | yes: a boot or     | n/a (the board's) | n/a                 | F-200   |
|                             | RPMB size of 0 is  |                   |                     |         |
|                             | no device; the     |                   |                     |         |
|                             | user area's        |                   |                     |         |
|                             | SEC_COUNT 0 is the |                   |                     |         |
|                             | CSD's size         |                   |                     |         |
|                             | (`test_mmc_emmc`)  |                   |                     |         |
| Exactly `length` bytes of   | yes                | yes (`test_imx_`  | yes                 |         |
| the buffer                  |                    | `flexspi`)        |                     |         |
| A length of 0               | yes: the core's    | yes               | yes                 |         |
|                             | (`test_mmc_emmc`)  |                   |                     |         |
| Any length in one call      | yes (chunks)       | yes (chunks)      | yes                 |         |
| Addresses above 4 GiB       | yes (`test_imx_`   | n/a (no DMA)      | n/a                 |         |
| refused                     | `usdhc`)           |                   |                     |         |
| Every wait bounded          | yes (`test_mmc_`   | yes (`test_imx_`  | n/a                 |         |
|                             | `emmc`)            | `flexspi`)        |                     |         |
| The codes of `drivers.md` 3 | yes (`test_mmc_`   | yes               | yes                 |         |
|                             | `emmc`, `test_`    |                   |                     |         |
|                             | `imx_usdhc`)       |                   |                     |         |
| Erase: exactly the blocks,  | n/a: no erase,     | yes (`test_imx_`  | n/a: no erase,      |         |
| a unit a call               | `NOT_SUPPORTED`    | `flexspi`, the    | `NOT_SUPPORTED`     |         |
|                             | (the suite)        | suite)            | (the suite); the    |         |
|                             |                    |                   | host's flash: yes   |         |
|                             |                    |                   | (the suite)         |         |
| `write_done`                | yes (`test_mmc_`   | n/a               | n/a                 |         |
|                             | `core`, the suite  |                   |                     |         |
|                             | on a boot          |                   |                     |         |
|                             | partition)         |                   |                     |         |
| A write that fails half     | yes: the error,    | yes (the suite)   | yes (the suite)     |         |
| way: the error, nothing     | and the next write |                   |                     |         |
| outside it, usable after    | works (the suite)  |                   |                     |         |
| Flags no wider than the     | yes                | yes               | yes                 |         |
| medium                      |                    |                   |                     |         |
| What it leaves behind, in   | yes (`mmc_core.h`, | no                | n/a                 |         |
| its header                  | `imx_usdhc.h`)     |                   |                     |         |

The virtio block driver has no user and is in no build (F-052); it isn't in the table.

The core:

| Requirement                                      | Today                  | Finding |
| ------------------------------------------------ | ---------------------- | ------- |
| A length that isn't whole blocks is the core's   | yes (the suite, below) |         |
| A length of 0 doesn't reach the driver           | yes (`test_bio`)       |         |
| A buffer that doesn't start on a line is refused | yes (`test_bio`)       |         |
| A block larger than the block buffer is refused  | yes (`test_bio`)       |         |
| A UUID that is taken is refused                  | yes (`test_bio`)       |         |
| A partition lies inside its parent               | yes (`test_bio`)       |         |
| A write erases what it writes, by the medium's   | yes (`test_bio`, the   |         |
| flag                                             | suite)                 |         |
| An erase asks the driver unit after unit, and    | yes (`test_bio`)       |         |
| refuses a count that can't be                    |                        |         |

The partition tables:

| Requirement                     | GPT              | Static | Finding |
| ------------------------------- | ---------------- | ------ | ------- |
| Every entry checked             | yes (`test_gpt`) | partly |         |
| The device's block size         | yes, 512 to 4096 | yes    | F-283   |
|                                 | (`test_gpt`)     |        |         |
| Repair writes only the bad copy | yes (`test_gpt`) | n/a    |         |
| A changed table locks writes    | yes (`test_gpt`, | n/a    |         |
|                                 | `test_bio`,      |        |         |
|                                 | `test_gpt.py`)   |        |         |
| Tested on the host              | yes (`test_gpt`, | no     | F-230   |
|                                 | `test_gpt.py`)   |        |         |

**The conformance suite** (`process.md` 7): one set of tests
for section 3, run on the host against every device that can run there: the RAM disk, the host's
disk, the MMC and SD drivers on their card models through the uSDHC's model, and the FlexSPI's
driver on its model, a NOR flash behind the controller's registers. The fakes pass the same
suite, so that none is more forgiving than a driver (F-182 hid behind two that wrote exact byte
counts). On the board, the bench, through the simple target (D-025).

`tests/unit/conformance/bio_conformance.c`: a length that isn't whole blocks, a length of 0, a
range outside the device, a length of more than a driver's chunk; an erase of exactly the
blocks named, of 0 blocks and outside the device, or `-PB_ERR_NOT_SUPPORTED` from a device
without one; `write_done` after a complete write; a write that fails half way, whole blocks
and in the core's last block: the caller gets `-PB_ERR_IO` or `-PB_ERR_TIMEOUT`, nothing
outside the range is written, and the same write works next; a read that fails, whole blocks
and half a block: the same errors, and the same read works next. It never erases before it
writes: a write stores its bytes over what the blocks held, on a device with
`ERASE_BEFORE_WRITE` too (3.3). It runs against the RAM disk (512 byte
and 4 KiB blocks, and a partition), the host's disk and its flash (`test_bio_conformance`),
`mmc_core` on the e.MMC's user area and a boot partition and on the SD model (`test_mmc_emmc`,
`test_mmc_sd`), through the uSDHC's driver and model (`test_imx_usdhc`), and the FlexSPI's
driver on its model (`test_imx_flexspi`). The RAM disk and the host's devices refuse what a
driver never gets: a length that isn't whole blocks, or 0. A device without a callback is the
core's, `test_bio`: a read, a write and an erase answer `-PB_ERR_NOT_SUPPORTED`, `write_done`
PB_OK, and a partition doesn't get its parent's `write_done`. The host's file-backed disk and
flash can't be made to fail a read: they skip that case.

## 9. Not yet in the code

Nothing: the contract is in the code (2026-12-06).
