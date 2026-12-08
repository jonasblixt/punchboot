# From 2.x to 3.0.0: a board, a driver, a platform

What an out-of-tree board changes from 2.x, and what an out-of-tree driver or platform does. A
guide: it explains and decides nothing. Each section says what it was, what it is, shows the
change in a board of the tree, and names the decision or the contract's section it rests on.

3.0.0 is a major release for the porting API (D-018). The wire protocol and the bpak format
didn't change (D-008): a board that is ported answers the hosts it answered and boots the
images it booted. Section 20 lists what to check for that.

"2.x" is the tag `v2.7.1`, the last release. The excerpts are jiffy's and the MEK's
(`src/board/jiffy/board.c`, `src/board/imx8qxmek/board.c`) at that tag and now, shortened; where
neither has the code, another board's or the header's, and the section says which.
`git show v2.7.1:src/board/jiffy/board.c` has the whole file.

| Section | Change                                                | Rests on              |
| ------- | ----------------------------------------------------- | --------------------- |
| 1       | The board is `const struct board board`               | D-026, `board.md` 2   |
| 2       | The partition table, the policy and the handover are  | D-046, `board.md` 1   |
|         | objects                                               |                       |
| 3       | TF-A is a delivery                                    | `boot.md` 5.3         |
| 4       | The generic handover is pb's block                    | D-106, `boot.md` 5.4  |
| 5       | `late_boot()` gets no header                          | D-047, `board.md` 5.3 |
| 6       | In place replaces the in memory and the custom source | D-048, D-035          |
| 7       | Image data regions                                    | D-055, `board.md` 2.9 |
| 8       | Command mode: no `cm_board_init()`, no transport      | D-049, `board.md` 4.1 |
| 9       | Named commands                                        | D-076                 |
| 10      | Tasks                                                 | D-051, `board.md` 4.5 |
| 11      | `status()` and `password_auth()`                      | `board.md` 4.3, 4.4   |
| 12      | The serial download stop                              | D-031, `board.md` 5.1 |
| 13      | The keys, the life cycle and the fuses                | D-027                 |
| 14      | What a board includes and asks the platform           | D-056, `board.md` 6   |
| 15      | Kconfig and the defconfig; the board's memory         | `board.md` 7          |
| 16      | The image stages are the platform's                   | `platform.md` 6.2,    |
|         |                                                       | D-088                 |
| 17      | An out-of-tree driver                                 | `drivers.md`          |
| 18      | An out-of-tree platform                               | D-030, `platform.md`  |
| 19      | The RoT, the SLC and the crypto engine; `pb/dma.h`;   | D-086, D-066, D-054   |
|         | the board's `mmap`                                    |                       |
| 20      | Before the ported pb goes to a device in the field    | `board.md` 8          |

## 1. The board is `const struct board board`

**Was.** The platform called the board: `board_console_init()` and `board_init()`, with the
platform's own struct as the argument, a signature per platform. Command mode called
`cm_board_init()`. `board_init()` did everything in the board's own order, the root of trust and
the life cycle last.

**Is.** A board defines one object, `const struct board board` (`include/pb/board.h`). `main()`
calls `board.console_init()`, and `board_setup()` (`src/board.c`) runs the steps in one order
for every board: the root of trust and the life cycle (the platform's, with the board's
configuration fuses, 19.1), `init()`, `ptbl`, `boot_policy`, `late_init()`, the handover.
The hooks take no argument and are `static`. A board that needs the platform's data asks for it,
a function each (`platform.md` 7): `imx6ul_clk_rate()`, `imx8x_ipc()`, `plat_get_info()`.
`imx6ul_plat()` and `imx8x_plat()` are there through 3.x, deprecated.

2.x:

```c
void board_console_init(struct imx6ul_platform *plat_)
...
int board_init(struct imx6ul_platform *plat_)
{
    plat = plat_;
    ...
    return imx_usdhc_init(&cfg, MHz(plat->usdhc1_clk_MHz));
```

3.0.0:

```c
static void board_console_init(void)
...
    return imx_usdhc_init(&cfg, imx6ul_clk_rate(IMX6UL_CLK_USDHC1));
...
const struct board board = {
    .name = "jiffy",
    .console_init = board_console_init,
    .slc_fuses = config_fuses,
    .slc_fuses_length = ARRAY_SIZE(config_fuses),
    .init = board_hw_init,
    .ptbl = PTBL_GPT(PART_user, gpt_tables),
    .boot_policy = BOOT_POLICY_AB(&boot_state_cfg),
    .boot_handover = BOOT_HANDOVER_IMAGE(&boot_image),
    .image_regions = image_regions,
    .status = board_status,
};
```

- `init()` keeps the hardware the boot needs: the storage. The crypto engine and its RNG are
  the platform's (section 19.1). It returns an error only for what the boot can't go on
  without; the rest is logged and reported with `board_report_degraded()` (`board.md` 2.3).
- A step that fails stops the boot and not command mode (`board.md` 2.1). In 2.x a failed
  `board_init()` left command mode without a boot driver.
- `console_init()` runs before `plat_init()`: it uses nothing `plat_init()` sets up
  (`board.md` 2.2).
- The kernel command line is data in the handover's configuration, not `struct board`'s
  (section 2, D-078).

Rests on: D-026, D-031, `board.md` 1, 2 and 3.

## 2. The partition table, the policy and the handover are objects

**Was.** Calls from `board_init()`: `gpt_ptbl_init()`, `boot_ab_state_init()`,
`boot_driver_linux_init()`, then a `struct boot_driver` of callbacks for `boot_init()`.

**Is.** One member per concept in `struct board`, filled with an object that the module's macro
makes from the board's configuration. The core calls through it.

2.x:

```c
    rc = gpt_ptbl_init(user_part, gpt_tables, ARRAY_SIZE(gpt_tables));
    /* eMMC User partition now only has the visible flag to report capacity */
    (void)bio_set_flags(user_part, BIO_FLAG_VISIBLE);
    ...
            .rollback_mode = AB_ROLLBACK_MODE_NORMAL,
        };

        rc = boot_ab_state_init(&boot_state_cfg);
    ...
    static const struct boot_driver_linux_config linux_boot_cfg = {
        .image_bpak_id = 0xec103b08, /* bpak_id("kernel") */
        .dtb_bpak_id = 0x56f91b86, /* bpak_id("dt")  */
        .ramdisk_bpak_id = 0xf4cdac1f, /* bpak_id("ramdisk") */
        .dtb_patch_cb = board_patch_bootargs,
        .resolve_part_name = boot_ab_part_uu_to_name,
        .set_dtb_boot_arg = true,
    };

    rc = boot_driver_linux_init(&linux_boot_cfg);
    ...
    static const struct boot_driver boot_driver = {
        .default_boot_source = BOOT_SOURCE_BIO,
        .early_boot_cb = early_boot,
        .get_boot_bio_device = boot_ab_state_get,
        .set_boot_partition = boot_ab_state_set_boot_partition,
        .get_boot_partition = boot_ab_state_get_boot_partition,
        .prepare = boot_driver_linux_prepare,
        .late_boot_cb = NULL,
        .jump = boot_driver_linux_jump,
    };

    rc = boot_init(&boot_driver);
```

3.0.0:

```c
static const struct boot_handover_image_config boot_image = {
    .image_bpak_id = 0xec103b08, /* bpak_id("kernel") */
    .dtb_bpak_id = 0x56f91b86, /* bpak_id("dt")  */
    .ramdisk_bpak_id = 0xf4cdac1f, /* bpak_id("ramdisk") */
    .bootargs = "console=ttymxc1,115200 quiet ",
    .bootargs_verbose = "console=ttymxc1,115200 earlyprintk ",
    .set_dtb_boot_arg = true,
};
...
static const struct boot_policy_ab_config boot_policy_cfg = {
    .sys_a_uu = PART_sys_a,
    .sys_b_uu = PART_sys_b,
};
...
    .ptbl = PTBL_GPT(PART_user, gpt_tables),
    .state = PBSTATE(PART_primary_state, PART_backup_state),
    .boot_policy = BOOT_POLICY_AB(&boot_policy_cfg),
    .boot_handover = BOOT_HANDOVER_IMAGE(&boot_image),
```

| 2.x                                       | 3.0.0                                              |
| ----------------------------------------- | -------------------------------------------------- |
| `gpt_ptbl_init()` from `board_init()`     | `.ptbl = PTBL_GPT(device, tables)`                 |
| `static_ptbl_init()` from `board_init()`  | `.ptbl = PTBL_STATIC(device, table)`               |
| `boot_ab_state_init()`, the three A/B     | `.boot_policy = BOOT_POLICY_AB(&config)`           |
| callbacks in `struct boot_driver`         |                                                    |
| `struct boot_ab_state_config`, with the   | `struct boot_policy_ab_config`: System A and B.    |
| two state partitions and the two systems, | The state partitions are the board's:              |
| `<boot/ab_state.h>`                       | `.state = PBSTATE(primary, backup)`.               |
|                                           | `<boot/policy_ab.h>`, `<boot/pbstate.h>`           |
| `boot_ab_state_read_board_reg()`,         | `pbstate_read_board_reg()`,                        |
| `boot_ab_state_write_board_reg()`         | `pbstate_write_board_reg()` (`<boot/pbstate.h>`)   |
| `boot_ab_state_set_boot_partition()`,     | Gone as functions of their own: the core calls the |
| `boot_ab_state_get_boot_partition()`,     | policy (`boot_policy_activate()`,                  |
| `boot_ab_part_uu_to_name()`               | `boot_policy_status()`,                            |
|                                           | `boot_policy_system_name()`, `<boot/policy.h>`)    |
| `boot_driver_linux_init()`, `prepare` and | `.boot_handover = BOOT_HANDOVER_IMAGE(&config)`    |
| `jump` in `struct boot_driver`            |                                                    |
| `struct boot_driver_linux_config`,        | `struct boot_handover_image_config`,               |
| `<boot/linux.h>`                          | `<boot/image.h>`                                   |
| `early_boot_cb`, `late_boot_cb`           | `.early_boot`, `.late_boot` (section 5)            |
| `rollback_mode`                           | Gone: `CONFIG_BOOT_AB_SPECULATIVE` is the only     |
|                                           | switch for speculative mode (D-040, `boot.md` 3.6) |
| `resolve_part_name`                       | Gone: the system's name is the policy's            |
|                                           | (`board.md` 2.7)                                   |
| A DT hook that sets `bootargs`            | `.bootargs`, `.bootargs_verbose` in the handover's |
| (`fdt_setprop_string()`)                  | configuration (`board.md` 2.7, D-078)              |

- pb's state is a module of its own, `pbstate`, and the board's (D-110, `board.md` 2.10): it
  holds the board's four registers and what the policy keeps. A board names the two state
  partitions in `state`, whatever its policy, and A/B's configuration names the two systems.
  A/B without a `state` fails its set up. The state on the storage is unchanged, and so is
  `pbstate` in the OS.
- The board doesn't take `WRITABLE` from the device its table is on: the core does
  (`board.md` 2.4). It doesn't set `BIO_FLAG_BOOTABLE` either: the policy marks its candidates
  (`board.md` 2.5).
- What a host may read is data: `readable_parts`, the UUIDs that get `BIO_FLAG_READABLE`
  (`board.md` 2.4). A board that set the flag in a hook moves the UUIDs there. Without
  the list a host reads nothing, as with every board of 2.x, and the answer is
  `NOT_SUPPORTED` now, not `IO_ERROR`.
- A macro takes its module's configuration and nothing else: another module's, or NULL, doesn't
  compile. A member the board doesn't have is left out, not set to a macro of NULL.
- The module must be in the build (section 15): a board that names one that isn't doesn't link.
- Two policies are new: `BOOT_POLICY_FIXED(part)` and `BOOT_POLICY_CHAIN(parts)`
  (`boot.md` 3.5).
- The kernel command line is the handover's (D-078): it is written into `/chosen/bootargs`
  before the board's hook, `bootargs_verbose` in a boot the host started with `--verbose`. A
  hook that only set `bootargs` goes. One that does more stays, and finds the command line
  written. A command line without the DT's part is refused. Without one the image's DT keeps its
  own `bootargs`.
- A handover or a delivery of your own (`struct boot_handover_ops`, `struct boot_delivery_ops`
  in `boot/handover.h`): its `prepare()` gets bpak's header. Expect that argument to change
  when pb gets a second image format, which may be in a minor release. Nothing else of the
  porting API is planned to change before the next major version.

Rests on: D-046, D-078, D-109, `board.md` 1, 2.4, 2.5 and 2.7.

## 3. TF-A is a delivery

**Was.** Two ways to start BL31. The MEK named BL31's part as the Linux driver's image, so pb
jumped to it with every register 0. The other was the TF-A boot driver
(`boot_driver_atf_init()`, `struct boot_driver_atf_config` in `<boot/atf.h>`), which had its
own fields for BL33, the device tree, the ramdisk and the DT hook.

**Is.** The handover says what the next stage gets, and the delivery says how it gets there
(`boot.md` 5.1). `BOOT_DELIVERY_TFA(&config)` names BL31's part and BL32's. BL33 is the
handover's entry, with the handover's arguments.

2.x, the MEK:

```c
    static const struct boot_driver_linux_config linux_boot_cfg = {
        .image_bpak_id = 0xa697d988, /* bpak_id("atf") */
        .dtb_bpak_id = 0x56f91b86, /* bpak_id("dt")  */
        .ramdisk_bpak_id = 0xf4cdac1f, /* bpak_id("ramdisk") */
        .dtb_patch_cb = patch_bootargs,
        .resolve_part_name = boot_ab_part_uu_to_name,
        .set_dtb_boot_arg = false,
    };
```

3.0.0:

```c
static const struct boot_handover_image_config boot_image = {
    .image_bpak_id = 0xec103b08, /* bpak_id("kernel") */
    .dtb_bpak_id = 0x56f91b86, /* bpak_id("dt") */
    .ramdisk_bpak_id = 0xf4cdac1f, /* bpak_id("ramdisk") */
    .bootargs = "console=ttyLP0,115200 quiet ",
    .bootargs_verbose = "console=ttyLP0,115200  "
                        "earlycon=adma_lpuart32,0x5a060000,115200 earlyprintk ",
    .set_dtb_boot_arg = true,
};

static const struct boot_delivery_tfa_config boot_tfa = {
    .bl31_bpak_id = 0xa697d988, /* bpak_id("atf") */
};
...
    .boot_handover = BOOT_HANDOVER_IMAGE(&boot_image),
    .boot_delivery = BOOT_DELIVERY_TFA(&boot_tfa),
```

- A board that used `struct boot_driver_atf_config` moves `bl33_bpak_id`, `dtb_bpak_id`,
  `ramdisk_bpak_id` and `dtb_patch_cb` into the handover's configuration (`image_bpak_id` is
  BL33's part) and keeps `atf_bpak_id` and `bl32_bpak_id` in the delivery's, as `bl31_bpak_id`
  and `bl32_bpak_id`.
- `CONFIG_BOOT_ATF` is the delivery alone. The defconfig has the handover's option too
  (`CONFIG_BOOT_LINUX`), or the board doesn't link (`board.md` 7).
- With the delivery BL31 gets a `bl_params` list in x0, and an image needs the part the handover
  names as its entry (`boot.md` 5.3). An image that a released pb booted gets the same entry
  and arguments (`board.md` 8): a product whose BL31 was started as the MEK's was in 2.x keeps
  that with `BOOT_HANDOVER_IMAGE()` alone, BL31's part as `image_bpak_id` and
  `set_dtb_boot_arg` false. The DXL EVK in the tree moved to the delivery; what that changes
  for an image is in the changelog, under "Images that are refused now".
- Where the list may live is the platform's to say (`platform.md` 5.3).

Rests on: `boot.md` 5.1 and 5.3, `board.md` 2.7 and 8.

## 4. The generic handover is pb's block

**Was.** `boot_driver_armv7m_baremetal_*()` (`<boot/armv7m_baremetal.h>`,
`CONFIG_BOOT_ARMV7M_BAREMETAL`), for ARMv7-M only. It passed the image nothing. Its
configuration, from the header (the RT1060 EVK's board file of 2.x included it and called none
of it):

```c
struct boot_driver_armv7m_baremetal_config {
    uintptr_t image_base_address;
    size_t image_size;
    bpak_id_t boot_partition_id;
};
```

**Is.** `BOOT_HANDOVER_GENERIC(&config)` (`<boot/generic.h>`, `CONFIG_BOOT_GENERIC`), on every
arch: pb's block (`<boot/pb_handover.h>`) in a region the defconfig gives. The RT1060 EVK:

```c
static const struct boot_handover_generic_config boot_generic = {
    .entry_bpak_id = 0x362fa9dd, /* bpak_id("app") */
};
...
    .boot_handover = BOOT_HANDOVER_GENERIC(&boot_generic),
```

```
CONFIG_BOOT_GENERIC=y
CONFIG_BOOT_GENERIC_REGION_BASE=0x20208000
CONFIG_BOOT_GENERIC_REGION_SIZE=0x1000
```

- The entry is the part's load address, with every source. `image_base_address` and
  `image_size` are gone (`board.md` 2.4).
- The next stage gets the block's address in its first register and the block's magic in the
  second (`boot.md` 5.4). An image that ignores its registers keeps working.
- The region holds nothing else: no image data region overlaps it (section 7), and the image's
  memory map keeps it free until the block is read (`board.md` 8).
- Every arch hands over in the same state (D-028). On ARMv7-M that is new: the image starts
  with the D-cache off and PRIMASK set, and turns them on itself.
- It takes no device tree: a next stage that takes one uses the image handover.

Rests on: D-028, D-039, D-106, `boot.md` 5.4, `board.md` 2.7.

## 5. `late_boot()` gets no header

**Was.** `late_boot_cb` in `struct boot_driver`, with the image's header as an argument.

**Is.** `.late_boot` in `struct board`, with the partition's UUID alone. A board that needs
the verified header asks for it: `boot_image_get_bpak_header()` (`<boot/image_helpers.h>`),
valid from prepare to the jump, so in the DT hook too. It is NULL before the payload's hash is
checked. The RT1060 EVK, the one board in the tree with the hook:

2.x:

```c
static int board_late_boot(struct bpak_header *header, uuid_t boot_part_uu)
```

3.0.0:

```c
static int board_late_boot(uuid_t boot_part_uu)
...
    .early_boot = board_early_boot,
    .late_boot = board_late_boot,
```

- `-PB_ERR_ABORT` from either hook still means "stop, enter command mode". Each stop check
  decides for `BOOT_FLAG_CMD` itself (`board.md` 5.2).
- `early_boot()` runs after the boot's preconditions (`board.md` 5.2). A check whose answer is
  there before the load belongs in it, not in `late_boot()`: a stop there comes after the
  policy wrote its state (`board.md` 5.3).
- `late_boot()` stops what the board started that must not run in the next stage
  (`board.md` 5.3).

Rests on: D-047, `board.md` 5.2 and 5.3.

## 6. In place replaces the in memory and the custom source

**Was.** `BOOT_SOURCE_IN_MEM` with the board's `get_in_mem_image()`, which handed pb a header's
address, and `BOOT_SOURCE_CUSTOM` with the board's `authenticate_image()`. From 2.x's
`struct boot_driver`:

```c
    int (*get_in_mem_image)(struct bpak_header **header);
    int (*authenticate_image)(struct bpak_header **header_ptr);
```

**Is.** Both are gone. A partition that is memory mapped is booted in place: a flag in its
entry of the board's static table, on a device the board says is mapped. No board of a SoC in
the tree has one; the host board's table (`src/board/host/board.c`):

```c
    {
        .uu = PART_nor_in_place,
        .description = "NOR In place",
        .first_lba = 8,
        .size = SZ_KiB(128),
        .flags = STATIC_PART_FLAG_IN_PLACE,
    },
```

- The table's object gets the address of the device's first byte:
  `PTBL_STATIC_MAPPED(device, base, table)`.
- The header is the partition's last 4 KiB, as for a partition that is loaded. The board gives
  no address for it.
- Every part is at its `pb-load-addr`, inside the partition's mapped range (`boot.md` 4.1).
- The image handover refuses a device tree part in place: pb grows and patches the tree where
  it is, which here is the flash (D-092, `boot.md` 4.1). A kernel alone boots. A 2.x board
  that booted from memory with the Linux driver and a device tree has no equivalent yet.
- The custom source has no replacement: it was the one way around the core's verification
  (D-035).
- Where the arch has an MMU the mapped range must be in the map: the platform's, or the board's
  `mmap` (section 19.3).

Rests on: D-035, D-048, `board.md` 2.4, `boot.md` 4.1.

## 7. Image data regions

**Was.** Nothing from the board. pb refused a part that lay over pb itself.

**Is.** The board lists the only memory an image's parts are loaded into. There is no default:
a board without a list loads nothing. jiffy:

```c
#define BOARD_PB_END      ((uint64_t)PB_ENTRY + PB_SIZE)
#define BOARD_BUFFERS_END ((uint64_t)PB_BUFFERS_BASE + PB_BUFFERS_SIZE)
...
static const struct boot_image_region image_regions[] = {
    /* Between pb and its buffers */
    BOOT_IMAGE_REGION(BOARD_PB_END, PB_BUFFERS_BASE - BOARD_PB_END),
    BOOT_IMAGE_REGION(BOARD_BUFFERS_END, BOARD_RAM_END - BOARD_BUFFERS_END),
    BOOT_IMAGE_REGION_END,
};
...
    .image_regions = image_regions,
```

- No region holds anything of pb's: `board_setup()` checks the list against what is linked,
  before any image is read. A list that fails is a failed step with `-PB_ERR_PARAM`
  (`board.md` 3).
- Where pb runs in DRAM the regions go round it. `BOOT_IMAGE_REGION_AFTER_PB(end)` and
  `BOOT_IMAGE_REGION_AFTER_BUFFERS(end)` start where the link ends pb and its buffers
  (`_pb_end`, `_buffers_end`), so what pb doesn't use of its room is loadable and a pb that
  grows takes its room from the region.
- SoC memory that a part is linked for is named in the platform header: the MEK lists BL31's
  place as `IMX8X_ATF_BASE` and `IMX8X_ATF_SIZE` (`platform.md` 5.3).
- The list covers every load address of the product's images in the field, and is only made
  larger afterwards (`board.md` 8). The boards in the tree start theirs where pb's link and its
  buffers end, so the room next to pb that 2.x loaded into is in them.

Rests on: D-055, `board.md` 2.9 and 3, `boot.md` 4.3.

## 8. Command mode: no `cm_board_init()`, no transport

**Was.** The board's `cm_board_init()` set up the USB port's clocks, PHY and controller and the
class, and handed command mode a `struct cm_config` with the transport's six functions.

**Is.** The board sets up nothing for command mode. The platform sets up the port in
`plat_cm_init()`, when command mode first runs, and the transport is linked. The port is an
option of the platform's in the board's defconfig.

2.x:

```c
int cm_board_init(void)
{
    int rc;
    /* Enable USB PLL */
    mmio_clrsetbits_32(IMX6UL_CCM_ANALOG_PLL_USB1, 0, CCM_ANALOG_PLL_USB1_EN_USB_CLKS);

    imx_usb2_phy_init(IMX6UL_USBPHY1_BASE);
    rc = imx_ci_udc_init(IMX6UL_USB1_BASE);
    ...
    static const struct cm_config cfg = {
        .name = "jiffy",
        .status = board_status,
        .password_auth = NULL,
        .command = board_command,
        .tops = {
            .init = usbd_init,
            .connect = usbd_connect,
            .disconnect = usbd_disconnect,
            .read = pb_dev_cls_read,
            .write = pb_dev_cls_write,
            .complete = pb_dev_cls_xfer_complete,
        },
    };

    return cm_init(&cfg);
}
```

3.0.0, in `configs/jiffy_defconfig`:

```
CONFIG_IMX6UL_CM_USB_OTG1=y
```

- `name`, `status` and `password_auth` are members of `struct board`. `command` is section 9,
  `process` section 10.
- The options per platform are in `plat-imx.md` 3: one for each USB port the ROM's serial
  downloader uses. Another port needs an option in the platform first (D-084).
- A board whose command mode needs something of the PCB (a mux, a VBUS switch) has no hook for
  it: none was needed so far, and one can be added (`board.md` 4.1).
- pb has no other transport than USB (`board.md` 4.2).
- Each USB driver checks at build time that command mode's buffer (`CONFIG_CM_BUF_SIZE_KiB`) and
  the boot's piece (`CONFIG_BOOT_LOAD_CHUNK_kB`) fit the longest transfer it can queue: 4 MiB on
  the ChipIdea (i.MX6UL, i.MX8DXL, RT1060), 16 MiB - 1 KiB on the DWC3, 15.75 MiB on the Cadence
  USB3. In 2.x the ChipIdea sized its descriptors from the buffer: a board above 4 MiB doesn't
  build now.

Rests on: D-049, `board.md` 4.1 and 4.2, `platform.md` 3.10.

## 9. Named commands

**Was.** One function per board, `command` in `struct cm_config`, which switched on the id the
host sent.

**Is.** Each command is declared by its name with `DEFINE_COMMAND()` (`<pb/command.h>`), in the
board, a platform or a driver. The id on the wire is `pb_id()` of the name, as before, so a
command keeps its id when it is declared under the name hosts call it by. imx8mevk, whose
command is the same before and after:

2.x:

```c
static int board_command(uint32_t command,
                         uint8_t *bfr,
                         size_t size,
                         uint8_t *response_bfr,
                         size_t *response_size)
{
    LOG_DBG("%x, %p, %zu", command, bfr, size);

    if (command == 0xf93ba110) {
        ...
    } else {
        *response_size = 0;
    }

    return PB_OK;
}
...
        .command = board_command,
```

3.0.0:

```c
static int
cmd_test(const uint8_t *request, size_t request_size, uint8_t *response, size_t *response_size)
{
    ...
}

DEFINE_COMMAND("test", "Answers with a greeting", cmd_test);
```

- A name is 1 to 31 characters of `[a-z0-9-]` and not `list`, the help line at most 79. A bad
  list means no command mode (`command-mode.md` 5.6).
- An id the build doesn't have answers `NOT_SUPPORTED`. A 2.x board whose function answered
  OK to every id, as the one above, answers differently there.
- The function sets `*response_size` also when it fails, and writes no more than the room it
  was given.
- `cm_board_cmd_request_reboot_on_success()` is `cm_request_reset_on_success()`. A command
  that returns `-PB_ERR_ABORT` no longer resets the device: the error is the host's answer.
- jiffy's `dump-rom-log` isn't a command any more: the ROM's log is a log (`punchboot log rom`).
- A link script of the board's own keeps the section `pb_commands` (section 18).
- A released command's name, id and bytes are fixed (`board.md` 8).

Rests on: D-076, `command-mode.md` 5.6.

## 10. Tasks

**Was.** `process` in `struct cm_config`, called from command mode's loop. No board in the tree
set it. From 2.x's `<pb/cm.h>`:

```c
    void (*process)(void);
```

**Is.** `DEFINE_TASK(name, run)` (`<pb/task.h>`). The core calls every task in turn while pb
is stopped. Command mode is one of them (`src/cm/cm_main.c`):

```c
DEFINE_TASK(cm_main, cm_main_task);
```

- `run` returns `PB_OK` to be called again. An error ends the loop, and pb resets.
- A task returns quickly, takes no input from the host and relies on no order (`board.md` 4.5).
- A link script of the board's own keeps the section `pb_tasks` (section 18).

Rests on: D-051, `board.md` 4.5.

## 11. `status()` and `password_auth()`

**`status()`.** The board writes text and its length. The core clamps the length to the buffer
and appends the NUL; a board that appends one sends two. jiffy:

2.x:

```c
    response[(*response_size)++] = 0;

    return PB_OK;
```

3.0.0: the line is gone. Rests on: `board.md` 4.3.

**`password_auth()`** is mandatory with `CONFIG_CM_AUTH_PASSWORD`, and the board's data is
checked for it: a build with the option and no function has no command mode (`board.md` 3). A
2.x defconfig that had the option on without a function turns it off (jiffy's did). The
function compares the whole password, in constant time, and logs nothing. The MEK:

2.x:

```c
    LOG_DBG("Got password '%s', length = %zu", password, length);

    if (strncmp("imx8qxpmek", password, length) == 0 && length > 0)
        return PB_OK;
    else
        return -PB_ERR_AUTHENTICATION_FAILED;
```

3.0.0:

```c
    static const char expected[] = "imx8qxpmek";

    return board_password_check(expected, sizeof(expected) - 1, password, length);
```

- `board_password_check()` is `src/board/password.c`, which the board's `makefile.mk` adds
  (`src-y += src/board/password.c`).
- The 2.x code accepted any prefix of the password. A host that sent one is refused now; the
  password as released hosts send it works.
- A build with `CONFIG_CM_AUTH` selects at least one method, or it stops at an `#error` in
  `<pb/cm.h>` (`command-mode.md` 3.2).

Rests on: D-031, D-059, `board.md` 4.4.

## 12. The serial download stop

**Was.** A board that wanted command mode after the ROM's serial download read the ROM's boot
mode itself, in a boot hook.

**Is.** The core does it: with `CONFIG_CM_ON_SERIAL_DOWNLOAD` (default y) a pb that the ROM's
serial downloader loaded stops in command mode, unless command mode started the boot. The
platform reports how pb was loaded (`plat_get_boot_source()`). The MEK:

2.x:

```c
    sc_misc_get_boot_type(plat->ipc, &boot_type);

    /* Don't stop boot flow when command mode requested the boot */
    if (!(boot_get_flags() & BOOT_FLAG_CMD) && (boot_type == SC_MISC_BT_SERIAL)) {
        return -PB_ERR_ABORT;
    }
```

3.0.0: the lines are gone, `early_boot()` keeps its button.

- The option is on by default, also for a board that had no such check: jiffy stops in
  command mode after `uuu`, where 2.x booted from storage. `punchboot boot partition` or
  `boot bpak` boots from there. A product that wants the old behaviour turns the option off.
- What each port can tell is in `plat-imx.md` 3.

Rests on: D-031, `board.md` 5.1, `platform.md` 3.9.

## 13. The keys, the life cycle and the fuses

**Was.** The board had a key map (a name, an id and a fuse bit per key), the SRK hash as words
in the board file, and a function that wrote the SRK and the boot fuses.

**Is.** The core owns the rules, the board gives data.

2.x:

```c
    static const struct imx6ul_srk_fuses srk_fuses = {
        .srk[0] = 0x5020C7D7,
        ...
    rc = imx6ul_fuse_write_srk(&srk_fuses);
    ...
    rc = imx_ocotp_write(0, 5, 0x0000c060);
    ...
    static const struct rot_config rot_config = {
        .revoke_key = imx6ul_revoke_key,
        .read_key_status = imx6ul_read_key_status,
        .key_map_length = 3,
        .key_map = {
            {
                .name = "pb-development",
                .id = 0xa90f9680,
                .param1 = 0,
            },
            ...
    static const struct slc_config slc_config = {
        .read_status = imx6ul_slc_read_status,
        .set_configuration = board_set_slc_configuration,
        .set_configuration_locked = imx6ul_slc_set_configuration_locked,
        .set_eol = NULL,
    };
```

3.0.0:

```c
static const struct slc_fuse config_fuses[] = {
    { IMX6UL_FUSE_SRK(0), 0x5020C7D7 },
    ...
    { IMX6UL_FUSE_SRK(7), 0x3F335991 },
    { IMX6UL_FUSE(IMX6UL_FUSE_BOOT_CFG_BANK, IMX6UL_FUSE_BOOT_CFG_WORD),
      IMX6UL_BOOT_CFG_USDHC | IMX6UL_BOOT_CFG_MMC | IMX6UL_BOOT_CFG_USDHC_PORT(0) |
          IMX6UL_BOOT_CFG_BUS_WIDTH(IMX6UL_BOOT_BUS_8BIT_DDR) },
    { IMX6UL_FUSE(IMX6UL_FUSE_SEC_CONFIG_BANK, IMX6UL_FUSE_SEC_CONFIG_WORD),
      IMX6UL_FUSE_BT_FUSE_SEL },
};
...
const struct board board = {
    ...
    .slc_fuses = config_fuses,
    .slc_fuses_length = ARRAY_SIZE(config_fuses),
};
```

The revocation and the life cycle's functions are the platform's, `plat_rot` and `plat_slc`
(section 19.1).

```make
# The board's makefile.mk
VERIFY_KEY0_PATH = $(BOARD)/keys/field1.der
VERIFY_KEY0_ID   = field1
VERIFY_KEY1_PATH = $(BOARD)/keys/field2.der
VERIFY_KEY1_ID   = field2
```

- **The keys are the board's `makefile.mk`'s, not a bpak keystore** (`board.md` 7, D-083).
  `CONFIG_KEYSTORE` and the bpak CLI's round trip are gone, and a configuration that still sets
  `CONFIG_KEYSTORE` stops the build. Each key of the 2.x keystore becomes `VERIFY_KEY<n>_PATH`,
  its public key in DER or PEM, and `VERIFY_KEY<n>_ID`, the keystore's part name (or the id in
  hex), so its id stays what images and tokens name. `bpak extract keystore.bpak --part <name>
  -o <name>.der` gets a key out of a 2.x keystore. Only P-256, P-384 and P-521 keys: an RSA key
  stops the build.
- **The build reads the keys with Python's `cryptography` package**, and no longer needs the
  bpak CLI for them. The code it writes is pb's key list, `pb_keys` (`pb/keys.h`), not a
  `bpak_keystore`: code of a board's that read `keystore_pb` reads `pb_keys` or `rot.h`.
- **The key map is gone, and n is the key's revoke slot**: write each key at its 2.x map's
  `param1`. A key that is dropped leaves its slot empty, so the keys after it keep their fuse
  bits.
- **A board that names no key gets the development keys** (`pki/dev-keys.mk`), whose private
  keys are in the tree, and the build says so. A board that names one key gets only its own.
- **The SRK hash stays words in the board's file**, as in 2.x, now the first entries of
  `slc_fuses`, one per word by the platform's `<P>_FUSE_SRK(n)` (D-094). A wrong word closes
  the device to every image once it is locked, and nothing checks the words against the SRK
  table: `slc.md` 3's reset before the lock is the check.
- **The configuration fuses are data**, `slc_fuses`, by the platform's fuse index macro. The
  board writes no fuse itself (`board.md` 6). `slc_set_configuration()` reads every word first
  and refuses, with nothing written, when one has a bit its value lacks; then it sets the bits
  that aren't set yet. An entry whose value is 0 fails `board_setup()`.
- **HABv4 has one driver** (`<drivers/fuse/imx_hab_fuses.h>`): `imx6ul_revoke_key()` and the
  other `imx6ul_*` functions of the 6UL are `imx_hab_*`. The 8X keeps its own (`imx8x_*`).
- **The root of trust and the life cycle are the platform's**, `plat_rot` and `plat_slc`
  (`platform.md` 4.1, 4.2, section 19.1). A SoC without a life cycle has a `plat_slc` without
  `read_status`.
- **EOL is the product's option**: `set_eol` is called only with `CONFIG_SLC_EOL`, off by
  default (`system.md` 4). Without it `slc eol` answers `NOT_SUPPORTED`.
- **`rot_no_of_keys()` and `rot_key_idx_to_id()`** return an error code and give their value
  through a pointer: `int rot_no_of_keys(size_t *count)`,
  `int rot_key_idx_to_id(unsigned int index, key_id_t *id)`.

This wiring changes once more: section 19.1.

Rests on: D-027, `board.md` 3, 6 and 8.

## 14. What a board includes and asks the platform

**Was.** Whatever compiled: the arch's headers, the system controller's API by its own path, the
USB drivers.

**Is.** `include/pb/`, `include/drivers/`, `include/boot/` and `include/plat/<p>/`, and
`<bpak/bpak.h>` for a board that asks for the verified header. Nothing else. The MEK:

2.x:

```c
#include <arch/arch_helpers.h>
#include <arch/armv8a/timer.h>
...
#include <drivers/usb/imx_cdns3_udc.h>
#include <drivers/usb/imx_ci_udc.h>
#include <drivers/usb/imx_usb2_phy.h>
#include <drivers/usb/pb_dev_cls.h>
#include <drivers/usb/usbd.h>
#include <libfdt.h>
...
#include <pb/timestamp.h>
#include <plat/imx8x/fusebox.h>
#include <plat/imx8x/imx8x.h>
#include <plat/imx8x/sci/svc/seco/sci_seco_api.h>
```

3.0.0:

```c
#include <pb/board.h>
...
#include <plat/imx8x/fusebox.h>
#include <plat/imx8x/imx8x.h>
```

- **The 8X**: `<plat/imx8x/imx8x.h>` includes the SCFW services a board needs. A board names
  no header under `sci/` itself. The handle is `imx8x_ipc()`, where it was `plat->ipc`.
- **The arch**: what a board needs of it comes through `<pb/arch.h>`.
- **Gone**: `<pb/timestamp.h>`, `<pb/self_test.h>`, `<drivers/fs/lfs.h>`.
- **Pins** can be tables: `struct imx_pin` with `IMX6UL_PIN()`, `IMX8M_PIN()` or `IMXRT_PIN()`
  and `imx_iomuxc_setup()`; `struct imx8x_pad` and `imx8x_pads_setup()`. The boards in the tree
  use them. The i.MX8M's pins are in `pins_imx8mq.h` and `pins_imx8mp.h`, which
  `<plat/imx8m/imx8m.h>` includes; `pins.h` is gone there.

What a board asks the platform changed too:

| 2.x                                   | 3.0.0                                             |
| ------------------------------------- | ------------------------------------------------- |
| `plat_boot_reason()`,                 | `plat_get_boot_reason(struct pb_boot_reason *)`:  |
| `plat_boot_reason_str()`              | a kind that is the same on every platform, the    |
|                                       | SoC's raw value, a name (`platform.md` 3.4)       |
| `unsigned int plat_get_us_tick()`     | `uint32_t`; use differences only                  |
|                                       | (`platform.md` 3.2)                               |
| `struct pb_timeout` with `ts_end` and | `ts_start` and `timeout_us`; code that only calls |
| `rollover`                            | `pb_timeout_init_us()` and                        |
|                                       | `pb_timeout_has_expired()` doesn't change         |
| The platform's struct as an argument  | A function each: `imx6ul_clk_rate()`,             |
|                                       | `imx8x_ipc()`, `plat_get_info()` (`platform.md`   |
|                                       | 7); `imx6ul_plat()` and `imx8x_plat()` deprecated |
| Nothing                               | `plat_get_status()`: what `plat_init()` couldn't  |
|                                       | do (`platform.md` 3.8)                            |
| Nothing                               | `board_report_degraded()`: the board's own, for   |
|                                       | what `init()` logged and didn't fail on           |
|                                       | (`board.md` 2.3)                                  |

`board_report_degraded()` has no caller in the tree yet. Its declaration (`<pb/board.h>`):

```c
void board_report_degraded(void);
```

Rests on: D-050, D-056, `board.md` 6, `platform.md` 7.

## 15. Kconfig and the defconfig; the board's memory

A name that is gone drops out of a defconfig without an error, and what it switched is then at
its default (`platform.md` 6.2). Compare the defconfig with the closest one in `configs/`.

| 2.x                                    | 3.0.0                                             |
| -------------------------------------- | ------------------------------------------------- |
| `PLAT_IMX8M`                           | `PLAT_IMX8MQ` or `PLAT_IMX8MP`; both select       |
|                                        | `PLAT_IMX8M_COMMON` (D-018)                       |
| `BOOT_AB_DRIVER`                       | `BOOT_POLICY_AB`. The old name is gone: a board   |
|                                        | that names the policy without it doesn't link     |
| `BOOT_ARMV7M_BAREMETAL`                | `BOOT_GENERIC`, `BOOT_GENERIC_REGION_BASE` and    |
|                                        | `_SIZE` (section 4)                               |
| `BOOT_ATF`, as the whole driver        | `BOOT_ATF` and the handover's option (section 3)  |
| None                                   | The platform's port for command mode, such as     |
|                                        | `IMX6UL_CM_USB_OTG1` (section 8)                  |
| `KEYSTORE`                             | `VERIFY_KEY<n>_PATH` and `_ID` in the board's     |
|                                        | `makefile.mk` (section 13)                        |
| None                                   | `CM_ON_SERIAL_DOWNLOAD`, default y (section 12)   |
| None                                   | `SLC_EOL`, default n (section 13)                 |
| None                                   | `CM_TRANSFER_TIMEOUT`, 10 s: a transfer the host  |
|                                        | doesn't complete ends the session                 |
|                                        | (`command-mode.md` 4.6)                           |
| None                                   | `BOOT_AB_SPECULATIVE`, default n (section 2)      |
| `CM_AUTH_PASSWORD` without a function  | Off (section 11)                                  |
| `BIO_CORE`, `CRYPTO`, `DEVICE_UUID`,   | Gone: always built                                |
| `BOOT_CORE`, `BOOT_BPAK_IMAGE_HELPERS` |                                                   |
| `LIB_BPAK`, `LIB_UUID`, `LIB_UUID3`,   |                                                   |
| `LIB_ZLIB_CRC`                         |                                                   |
| `SELF_TEST`, `ENABLE_TIMESTAMPING`,    | Gone, with what they switched                     |
| `PRINT_TIMESTAMPS`, `NO_OF_TIMESTAMPS` |                                                   |
| `LITTLE_FS`, `STACK_USAGE`,            |                                                   |
| `IMX_USDHC_XTRA_DEBUG`,                |                                                   |
| `IMX6UL_MKIMAGE_TOOL`, `IMXRT_FLASH`   |                                                   |
| None                                   | The image stages' options and keys of the 8M, the |
|                                        | 8X and the RT (section 16)                        |

- The build stops when `KCONFIG_CONFIG` names no file. 2.x built the Kconfig defaults.
- A board's own `Kconfig` is read from its directory (`board.md` 7). The MEK's `choice BOARD`
  is gone: `BOARD=<path>` on the make command line selects the board, as before.

**The board's memory** was make variables and `-D` flags in the board's `makefile.mk`, and the
link scripts repeated them. It is still the board's `makefile.mk`, as make variables only, with
one source for the linker, the image recipes and C (`platform.md` 5.1, D-079). jiffy:

2.x, `makefile.mk`:

```
PB_ENTRY     = 0x80001000

cflags-y += -DBOARD_RAM_BASE=0x80000000
cflags-y += -DBOARD_RAM_END=0xc0000000
```

3.0.0, `makefile.mk`:

```
PB_ENTRY        = 0x80001000
PB_SIZE         = 0x100000
BOARD_DRAM_BASE = 0x80000000
BOARD_DRAM_SIZE = 0x40000000
PB_BUFFERS_BASE = 0x81021000
PB_BUFFERS_SIZE = 0xfdf000
```

- `PB_ENTRY` stays. The two `-D` flags become `BOARD_DRAM_BASE` and `BOARD_DRAM_SIZE`: the
  build stops on a board that still has them. The recipes leave `makefile.mk`: they are the
  platform's (section 16).
- New: `PB_SIZE`, where pb's region ends, for a board with an image data region after pb
  (default 0, the region derived), and `PB_BUFFERS_BASE` and `_SIZE`, with the platform's
  default. The build stops, naming it, when a value without a default is missing; a board
  without DRAM sets both DRAM values to 0.
- C has the six values under the same names, and `BOARD_RAM_BASE` and `BOARD_RAM_END` as
  before, made by the Makefile from the two DRAM values.
- The platform's link script checks the values: pb is where the ROM may load it, its buffers
  are in the board's DRAM or the SoC's on-chip RAM, and the two don't overlap. A board with a
  wrong address doesn't link, where 2.x built it.
- **An i.MX6UL or i.MX8M board**: the TrustZone filter's open region is the board's DRAM, not
  the SoC's DDR window (`platform.md` 4.3), so the DRAM must be one TZC-380 region: a power
  of two of at least 32 KiB, aligned to its size, inside the window. A board whose DRAM isn't
  doesn't build (a static assertion in `plat/imx6ul/plat.c` or `plat/imx8m/tzasc.c`); 2.x
  opened the whole window.
- **An i.MX8M board** (D-088): pb proper runs from DRAM, so `PB_ENTRY` is in the board's DRAM,
  after the buffers, and `PB_SIZE` is mandatory: the boards in the tree have 0x41100000 and
  2 MiB. The SPL's window is the platform's. The board's image data region in DRAM starts
  where pb proper ends, not where the buffers do (`src/board/pico8ml/board.c`).

Rests on: `board.md` 7, `platform.md` 5.1.

## 16. The image stages are the platform's

**Was.** The board's `makefile.mk` held the SoC's recipes: the container for the ROM, the
signing description and the signing, each a target in `plat-y`. The MEK and the DXL EVK each had
a copy of the 8X's. `FINAL_OUTPUT` was set with `$(eval)` in the recipes. The keys were Kconfig
strings on the 6UL and make variables in the boards on the 8M and the 8X.

**Is.** The platform's `makefile.mk` has the stages, `<p>_image`, `<p>_sign_desc` and
`<p>_sign_image`, each behind a Kconfig option, in `image-y`, and sets `FINAL_OUTPUT` when it is
read. The board's `makefile.mk` is read first and gives what is the board's: on the i.MX ports
the DCD or the system controller's firmware. The defconfig turns the stages on and names the
keys. jiffy:

2.x, `makefile.mk` (the recipes shortened):

```
CST_TOOL ?= cst
MKIMAGE ?= mkimage

PB_CSF_TEMPLATE = src/plat/imx6ul/pb.csf.template
PB_UUU_CSF_TEMPLATE = src/plat/imx6ul/pb_uuu.csf.template
PB_SRK_TABLE = $(patsubst "%",%,$(CONFIG_IMX6UL_SRK_TABLE))
...
src-y += $(BOARD)/board.c

imx6ul_image: $(BUILD_DIR)/$(TARGET).bin
	@$(MKIMAGE) -n $(BOARD)/imximage.cfg -T imximage -e $(PB_ENTRY) \
				-d $(BUILD_DIR)/$(TARGET).bin $(BUILD_DIR)/$(TARGET).imx
	$(eval FINAL_OUTPUT := $(BUILD_DIR)/$(TARGET).imx)

imx6ul_sign_image: imx6ul_image
	$(eval PB_FILESIZE=$(shell stat -c%s "${BUILD_DIR}/pb.imx"))
	...
	@$(CST_TOOL) --o $(BUILD_DIR)/pb_csf.bin --i $(BUILD_DIR)/pb.csf
	...
	$(eval FINAL_OUTPUT := $(BUILD_DIR)/$(TARGET)_signed.imx)

plat-$(CONFIG_IMX6UL_CREATE_IMX_IMAGE) += imx6ul_image
plat-$(CONFIG_IMX6UL_SIGN_IMAGE) += imx6ul_sign_image
```

3.0.0, `makefile.mk`:

```
src-y += $(BOARD)/board.c
```

The defconfig's lines are those of 2.x, but `CONFIG_IMX6UL_MKIMAGE_TOOL`, which is gone
(section 15):

```
CONFIG_IMX6UL_CREATE_IMX_IMAGE=y
CONFIG_IMX6UL_SIGN_IMAGE=y
CONFIG_IMX6UL_SRK_TABLE="pki/imx6ul_hab_testkeys/SRK_1_2_3_4_table.bin"
CONFIG_IMX6UL_KEY_INDEX=0
CONFIG_IMX6UL_SIGN_CERT="pki/imx6ul_hab_testkeys/CSF1_1_sha256_4096_65537_v3_usr_crt.pem"
CONFIG_IMX6UL_IMAGE_SIGN_CERT="pki/imx6ul_hab_testkeys/IMG1_1_sha256_4096_65537_v3_usr_crt.pem"
```

- The recipes leave `makefile.mk`. A board that keeps one of the platform's target names
  gets the platform's recipe and a warning from make; one that still fills `plat-y` stops the
  build, which names `image-y`.
- The stages make the files of 2.x's recipes, with the same names (`plat-imx.md` 6). The DXL
  EVK's stages are `imx8x_*`, where they were `imx8xl_*`.
- New options in the defconfig: the 8M's `IMX8M_CREATE_IMX_IMAGE` (default y),
  `IMX8M_SIGN_IMAGE` (default n) and its keys; the 8X's keys, `IMX8X_SRK_TABLE`,
  `IMX8X_SIGN_CERT`, `IMX8X_KEY_INDEX` and `IMX8X_KEY_REVOKE_MASK`; the RT's
  `IMXRT_CREATE_IMX_IMAGE` and `IMXRT_CREATE_FLASH_IMAGE` (default y). The make variables of the
  keys' names still win, from the command line or the board's `makefile.mk`.
- What the board gives on each i.MX port, and the stages' other inputs, the tools among them:
  `plat-imx.md` 6. The MEK sets `IMX8X_SCFW_IMAGE`, the RT1060 EVK `IMXRT_FCB_SRC`.
- A product that signs elsewhere overrides at one of `platform.md` 6.2's levels, in its own
  files: its own `CST_TOOL`; signing off and its own target after `<p>_image` in `image-y`,
  with its `FINAL_OUTPUT`; or both options off and its own tooling from `pb.bin`.
- **The i.MX8M's images hold two stages** (D-088): `pb.imx` and `pb_signed.imx` have the SPL
  and pb proper, built from `spl.bin` and `pb.bin`. Signed, it has two CSFs, the SPL's and pb
  proper's, at the offsets in `pb.imx.offsets` (`plat-imx.md` 6). Tooling of its own (level 3)
  starts from both binaries.

Rests on: D-018, D-088, `platform.md` 6.2, `board.md` 7.

## 17. An out-of-tree driver

`drivers.md` is what every driver does; `bio.md`, `crypto.md` and `usb.md` are the three
classes with a contract. A driver that was written for 2.x is read against their checklists
(`drivers.md` 7). What changed in the headers:

**An MMC host controller** (`<drivers/mmc/mmc_core.h>`). The HAL is one request function, and
it carries the controller's instance:

2.x:

```c
struct mmc_hal {
    mmc_init_t init; /*!< Initilize HAL */
    mmc_send_cmd_t send_cmd; /*!< Send MMC command */
    mmc_set_bus_clock_t set_bus_clock; /*!< Set bus clock rate */
    mmc_set_bus_width_t set_bus_width; /*!< Set bus with */
    mmc_io_t prepare; /*!< Prepare DMA and start xfer, this is optional */
    mmc_io_t read; /*!< Perform read op */
    mmc_io_t write; /*!< Perform write op */
    int (*set_delay_tap)(unsigned int tap); /*!< Select bus delay tap */
    size_t max_chunk_bytes; /*!< Maximum bytes per iop */
};
```

3.0.0:

```c
struct mmc_hal {
    void *priv; /*!< The host controller instance */
    mmc_init_t init; /*!< Initilize HAL */
    mmc_request_t request; /*!< Send a command and move its data */
    mmc_set_bus_clock_t set_bus_clock; /*!< Set bus clock rate */
    mmc_set_bus_width_t set_bus_width; /*!< Set bus with */
    int (*set_delay_tap)(void *priv, unsigned int tap); /*!< Select bus delay tap */
    unsigned int delay_taps; /*!< Taps set_delay_tap() takes, 0: no tuning */
    unsigned int delay_tap_default; /*!< The board's tap, without tuning */
    bool (*card_present)(void *priv); /*!< Card detect, optional (SD) */
    size_t max_chunk_bytes; /*!< Maximum bytes per request */
    bool hs400; /*!< The host runs HS400: 8 bit DDR at 200 MHz, reads on the data strobe */
    bool hs400_es; /*!< And HS400 with Enhanced Strobe, MMC_BUS_WIDTH_8BIT_DDR_STROBE */
};
```

- `send_cmd`, `prepare`, `read` and `write` are one `request` with a `struct mmc_cmd`: the
  command, its data and whether CMD12 follows. Every function gets `priv`.
- A host that can't run HS400 leaves `hs400` and `hs400_es` false: the mode is then refused
  before the card is switched. The uSDHC sets both from its `imx_usdhc_config`'s `hs400`, which
  a board sets when the SoC has HS400 (the i.MX8M and i.MX8X, not the i.MX6UL) and the data
  strobe is wired; `fixed_tap` keeps HS200 at `delay_tap` without tuning. HS400 needs about
  400 MHz into the controller: in DDR it divides by 2 at least.
- A command timeout is `-PB_ERR_TIMEOUT`, not `-PB_ERR_IO`: the core tells an SD card's
  version by it (`drivers.md` 3).
- `mmc_init(hal, cfg, &dev)` gives a card, and `mmc_read()`, `mmc_write()` and the EXT_CSD
  functions take it: a build can have several. `mmc_part_switch()` and `mmc_extcsd_reload()`
  aren't in the header any more.
- A board's `struct imx_usdhc_config` has `card_detect`, and its `mmc_config` has `card`
  (`MMC_CARD_TYPE_EMMC` is 0, so a 2.x configuration means what it meant). `imx_usdhc_init()`
  is called as before.
- The i.MX8M's DRAM: the controller and the PHY are drivers in `src/drivers/ddr` (D-014), and
  the board gives its timing as `dram_timing` and `dram_rates` (`<plat/imx8m/dram.h>`,
  `src/board/imx8mevk/lpddr4_timing.c`). Since D-088 the SPL trains DRAM: the timing file goes
  in `spl-src-y` (`board.md` 7), as NXP's DDR tool wrote it (`imx8m-ddr.md`), and
  `dram_rates` in a file both stages link (`src/board/imx8mevk/dram.c`). A board may give the
  SPL a console (`<plat/imx8m/spl.h>`, `src/board/pico8ml/console.c`).

**A block device** (`bio.md`):

- A driver's read and write get whole blocks only; the core owns a length that isn't
  (`bio.md` 3.1 and 3.2). A block is at most `CONFIG_BIO_MAX_BLOCK_SIZE` (`bio.md` 2.3).
- `bio_get_first_block()`, `bio_get_last_block()` and `bio_get_no_of_blocks()` return
  `int64_t`.
- A UUID that another device has is refused at registration (`-PB_ERR_PARAM`).
- A driver's erase is one erase unit a call (`bio.md` 3.6, D-107): `bio_erase_t` gets a
  `size_t *erased`. It erases the largest unit that starts at `first_lba` and that `count`
  blocks cover whole, and stores how many blocks that was. The core loops (`bio_erase()`),
  and command mode kicks the watchdog between two units.
- `bio_write()` erases the blocks it writes on a device with `BIO_FLAG_ERASE_BEFORE_WRITE`
  (`bio.md` 3.3). A board or a policy that erased before its write drops the erase; the
  board sizes its chunk (`CONFIG_CM_BUF_SIZE_KiB`) and its watchdog with the erase counted.

**A USB device controller** (`usb.md` 4): every operation of `struct usbd_hal_ops` is
mandatory, `stop` too, and `usbd_init_hal_ops()` refuses a driver that leaves one out. 2.x
checked five of the nine. Its endpoints are independent: a transfer on endpoint 0 leaves a
bulk transfer as it is (`usb.md` 4.3). The platform's `plat_cm_init()` sets the driver up, not
a board.

**A crypto backend** (`crypto.md`):

- An algorithm comes from one backend: a second registration of it is refused (`crypto.md` 2).
- A backend's `final` checks the room for the digest: less than the algorithm's is
  `-PB_ERR_BUF_TOO_SMALL`, and nothing is written (`crypto.md` 3.5).
- `hash_print()` is gone.
- `der_ec_public_key_data()` takes the key's length as its second argument and reads nothing
  past it.

Each of them that does DMA goes through `pb/dma.h`, and the cores refuse a buffer a device
writes that doesn't start on a cache line: section 19.2.

Rests on: D-018, D-064 to D-073, `drivers.md`, `bio.md`, `crypto.md`, `usb.md`.

## 18. An out-of-tree platform

2.x had no platform contract. `platform.md` is one, and a port is read against its checklist
(`platform.md` 8); `plat-imx.md` shows how the i.MX ports meet it. `<pb/plat.h>` from 2.x to
3.0.0:

| 2.x                                | 3.0.0                                                |
| ---------------------------------- | ---------------------------------------------------- |
| `plat_init()`                      | `plat_early_init()` and `plat_init()`, with the      |
|                                    | board's console between them (`platform.md` 2)       |
| `plat_board_init()`                | Gone: the core sets the board up (section 1)         |
| `plat_boot_reason()`,              | `plat_get_boot_reason()` (`platform.md` 3.4)         |
| `plat_boot_reason_str()`           |                                                      |
| `unsigned int plat_get_us_tick()`  | `uint32_t plat_get_us_tick()`, valid from            |
|                                    | `plat_early_init()`                                  |
| `void plat_reset()`                | `noreturn`, and it works before `plat_early_init()`  |
|                                    | (`platform.md` 3.1)                                  |
| None                               | `plat_get_status()` (`platform.md` 3.8)              |
| None                               | `plat_get_info()`: the SoC, its revision and clocks  |
|                                    | for the boot log and `info` (`platform.md` 3.11)     |
| None                               | `plat_cm_init()` with `CONFIG_CM` (`platform.md`     |
|                                    | 3.10), and a Kconfig choice for the port             |
| None                               | `plat_lockdown()` (`platform.md` 4.4)                |
| `plat_get_boot_source()`, optional | Mandatory where the ROM has a serial downloader      |
|                                    | (`platform.md` 3.9)                                  |
| `plat_get_unique_id()`             | The same. A failed read returns its error and writes |
|                                    | nothing (`platform.md` 3.5)                          |

- A failed `plat_early_init()` or `plat_init()` resets. `plat_init()` returns an error only
  for what command mode needs and records the rest in `plat_get_status()` (`platform.md` 2.2).
- **A bypassed TrustZone DRAM filter refuses every boot** (`platform.md` 2.3). The port takes
  the filter out of bypass or reports `PLAT_TZ_DRAM_NONE` or `PLAT_TZ_DRAM_LATER_STAGE`. The
  core counts a field the port leaves unset as failed.
- The platform no longer calls the board and hands it no struct: it gives an accessor
  (`platform.md` 7).
- `imx_ocotp_init(base, words_per_bank, ipg_rate_hz)` has a third argument, the controller's
  clock rate, which a write's timing is computed from. With 0 the fuses are read and a write is
  `-PB_ERR_NOT_SUPPORTED`.
- A link script of the port's or the board's own keeps the sections `pb_tasks` and
  `pb_commands` and provides their start and end, and provides `_pb_start`, `_pb_end`,
  `_buffers_start` and `_buffers_end`, as `src/link.lds` does (`platform.md` 5.1).
- The platform's `link.lds` makes `MEMORY` from the board's Kconfig values (section 15) and
  asserts where pb and its buffers lie. The RT's `MEMORY`, which was its board's, is the
  platform's.
- **The MMU is set up by the core** (`platform.md` 5.2). Where the arch has one, `plat_init()`
  calls `pb_mmu_init(plat_mmap)` (`<pb/mmu.h>`) once DRAM works, with the port's list of
  xlat_tables regions, and returns its error. `pb_mmu_init()` maps the board's DRAM, that list,
  the board's `mmap` (section 19.3) and pb itself, and turns the MMU on: the port calls neither
  `mmap_add_region()` for pb or the DRAM nor `enable_mmu_el3()` or `enable_mmu_svc_mon()`. The
  list maps the SoC's peripheral buses whole, so that a board needs no `mmap` for a SoC
  peripheral.
- `MAX_MMAP_REGIONS` and `MAX_XLAT_TABLES`, the `-D` flags of the platform's `makefile.mk`, are
  `CONFIG_MAX_MMAP_REGIONS` and `CONFIG_MAX_XLAT_TABLES`: the port gives their default in its
  `Kconfig`, a board raises them in its defconfig.

Rests on: D-030, D-053, `platform.md`.

## 19. The RoT, the SLC and the crypto engine; `pb/dma.h`; the board's `mmap`

The three came into the code last (2026-11-14 to 2026-11-16), and are written as the sections
above are.

### 19.1 The RoT, the SLC and the crypto engine are the platform's

**Was.** The board's `board_init()` set up the crypto engine first, then called `rot_init()`
and `slc_init()` with a `rot_config` and a `slc_config` that named the SoC's revocation and life
cycle functions, and its own `set_configuration` that wrote its fuses. A platform's
`plat_init()` set up Mbed TLS.

**Is** (D-086, `platform.md` 2.2, 4.1, 4.2):

- `rot` leaves `struct board`: the platform provides `plat_rot`.
- `slc`'s functions leave it: the platform provides `plat_slc`. The board keeps its
  configuration fuses, as `slc_fuses` and `slc_fuses_length`. They are the whole
  configuration: `struct slc_ops` has no `set_configuration` (D-095), and what a board's or a
  platform's own function wrote becomes entries of the list, the SRK hash too (D-094).
- `imx_caam_init()` and `imx_caam_rng_init()` leave the board's `init()`: `plat_init()` sets up
  the SoC's crypto engine and RNG behind a Kconfig option. A board that needs the software
  implementation turns the option off in its defconfig.

2.x (jiffy):

```c
int board_init(struct imx6ul_platform *plat_)
{
    rc = imx_caam_init(IMX6UL_CAAM_JR1_BASE);
    ...
    rc = rot_init(&rot_config);
    ...
    static const struct slc_config slc_config = {
        .read_status = imx6ul_slc_read_status,
        .set_configuration = board_set_slc_configuration,
        .set_configuration_locked = imx6ul_slc_set_configuration_locked,
        .set_eol = NULL,
    };

    rc = slc_init(&slc_config);
```

3.0.0:

```c
static const struct slc_fuse config_fuses[] = { ... };
...
    .slc_fuses = config_fuses,
    .slc_fuses_length = ARRAY_SIZE(config_fuses),
```

- A platform out of the tree (D-086, D-092): Mbed TLS is the core's, set up in `main()` right
  after `plat_init()`, so its `plat_init()` calls `mbedtls_pb_init()` no more.
  `plat_status.crypto_engine` is `enum plat_crypto_engine`, the SoC's engine alone
  (`PLAT_CRYPTO_ENGINE_NONE` without one); it was a `bool` for all the build's backends. Its
  Kconfig drops `select PLAT_CRYPTO_ENGINE`: the symbol is gone.

### 19.2 `pb/dma.h`

**Was.** A driver whose device reads or writes memory included its arch's header
(`<arch/arch.h>`) and called `arch_clean_cache_range()` and `arch_invalidate_cache_range()`
itself, each with its own alignment (64, 4096, or none) and its own order. Its descriptors and
buffers were aligned each in its own way, some next to other data. Nothing checked a caller's
buffer: a block read or a USB transfer into one that shared a cache line with other data
cleaned and invalidated the neighbour's bytes with it.

**Is.** The rule is `drivers.md` 4, and `<pb/dma.h>` is its home:

- `PB_DMA_ALIGN`, 64: the line that buffers are declared and checked with. `arch_init()` logs
  an error on a core whose D-cache line is longer.
- `PB_DMA_BUFFER(type, name)`, `PB_DMA_ARRAY(type, name, n)` and `PB_DMA_ARRAY_ALIGNED()`
  declare an object that starts on a line and is padded to whole lines, in `.no_init`: not
  initialised, and usable after `plat_init()`.
- `dma_out()` before the device reads; `dma_in_begin()` before it writes and `dma_in_end()`
  after, before the CPU reads. `dma_owns_lines()` checks a range.
- The arch's clean, invalidate, and clean and invalidate by range are declared in
  `<pb/arch.h>` on every arch, for `pb/dma.h`; a driver calls none of them.

2.x (`src/drivers/mmc/imx_usdhc.c`, a transfer through ADMA2):

```c
#include <arch/arch.h>
...
static struct usdhc_adma2_desc tbl[512] __section(".no_init") __aligned(64);
...
    if (buf && length) {
        arch_clean_cache_range(buf, length);
    }
...
    arch_clean_cache_range((uintptr_t)tbl, sizeof(struct usdhc_adma2_desc) * n_descriptors);
...
static int imx_usdhc_read(unsigned int lba, size_t length, uintptr_t buf)
{
    /* All transfers are performed with ADMA2 */
    if (length && buf) {
        arch_invalidate_cache_range(buf, length);
    }
```

3.0.0:

```c
#include <pb/dma.h>
...
typedef struct usdhc_adma2_desc usdhc_adma2_tbl[ADMA2_DESCS];
PB_DMA_ARRAY(usdhc_adma2_tbl, tbls, USDHC_MAX_INSTANCES);
...
    /* The caller's buffer: a read's owns its lines (bio.md 3.1) */
    if (write)
        dma_out(buf, length);
    else
        dma_in_begin(buf, length);
...
    dma_out(u->tbl, sizeof(u->tbl[0]) * n);
...
    /* The controller is done with a read's buffer, or was reset */
    if (data && !cmd->write)
        dma_in_end(cmd->buf, cmd->block_size * cmd->blocks);
```

- **A driver** includes `<pb/dma.h>` and no arch header, and declares its own DMA memory with
  the macros. What its device writes is begun before the device starts and ended on every
  path that ends the transfer (done, an error, a timeout, a cancel, a stop), and a copy out of
  a bounce buffer comes after the end (`drivers.md` 4.2, the checklist in 7).
- **A board**: a buffer that a device fills, a `bio_read()` or a USB OUT transfer of its own,
  starts on a cache line and owns its lines: declared with `PB_DMA_BUFFER()` or
  `PB_DMA_ARRAY()`, or with `__aligned(PB_DMA_ALIGN)` and whole lines long where it must stay
  initialised. A buffer on the stack never owns its lines. The class's core refuses one that
  doesn't start on a line with `-PB_ERR_ALIGN`, on its first read, where 2.x read into it and
  shared the line without a word. The boards of the tree read into nothing of their own.
- **An image**: nothing. A part whose load address doesn't start on a line is read a chunk at
  a time into the boot's own buffer and copied to its address, with the same reads as
  before; one that does is read straight to its address, as in 2.x. The buffer is one
  `CONFIG_BOOT_LOAD_CHUNK_kB` in `.no_init`, which `PB_BUFFERS_SIZE` holds.

Rests on: D-065, D-066, `drivers.md` 4, `bio.md` 3.1, `usb.md` 2.3.

### 19.3 The board's `mmap`

2.x had no way for a board to map memory: a board that reached a device the platform didn't map
patched the platform's `imx_mmap[]`. In 3.0.0 a board that reaches memory the platform didn't
map (a device on an external bus, a memory mapped flash) lists it as data, `mmap` in
`struct board`, with `PB_MAP_DEVICE()`, `PB_MAP_MEMORY_RO()` and `PB_MAP_MEMORY_RW()` from
`<pb/mmu.h>`, ended by `PB_MAP_END`. No board of the tree has one; the example is
`platform.md` 5.2's:

```c
#include <pb/mmu.h>

static const struct pb_mmap_region board_mmap[] = {
    PB_MAP_DEVICE(0x08000000, 0x00010000),    /* The FPGA on chip select 0 */
    PB_MAP_MEMORY_RO(0x60000000, 0x01000000), /* The NOR flash's window */
    PB_MAP_END,
};

const struct board board = {
    /* ... */
    .mmap = board_mmap,
};
```

- A region is whole pages (the macro stops the build otherwise) and never executable.
- It lies outside pb, its buffers, the board's DRAM and every region of the platform's: a
  region that overlaps one, or another of the board's, fails `plat_init()` with a log line that
  names it, and pb resets (`board.md` 2.8). A board that needs other attributes inside a region
  of the platform's has found an error in the platform.
- A board with many regions raises `CONFIG_MAX_MMAP_REGIONS` and `CONFIG_MAX_XLAT_TABLES` in its
  defconfig (section 18).
- On the RT1060 (ARMv7-M, no MMU) `mmap` is accepted and not read.
- A board that needs no such memory doesn't change.

Rests on: D-054, `board.md` 2.8, `platform.md` 5.2.

## 20. Before the ported pb goes to a device in the field

The port is done when the board passes `board.md` 9. A product in the field also keeps what
`board.md` 8 fixes. What the sections above can change by mistake:

- The board's `name`, the partitions' UUIDs, the GPT's layouts.
- Each key's revoke slot and id: `VERIFY_KEY<n>` against the 2.x key map and keystore (section
  13).
- The configuration fuses' words and bits, the ROTPK hash's words against the SRK words of 2.x.
- The entry and the arguments the product's images get: the handover, its parts,
  `set_dtb_boot_arg`, and whether BL31 is started directly or through the delivery (section 3).
- The image data regions against every load address of the images in the field (section 7).
- The ids and the answers of the board's commands (section 9).
- The password (section 11).
- Whether the factory's flow relies on a boot from storage after a serial download
  (section 12).
- On a SoC with a TrustZone DRAM filter: that the filter is out of bypass when pb's
  preconditions are checked, or pb refuses every boot (section 18).
- On an i.MX8M: that the two-stage image boots from the boot partition the product updates, and
  how the factory and the field recover over USB: on the 8MQ the host sends the image twice,
  to the ROM and to the SPL's fastboot (D-089, `build-and-test.md`).
