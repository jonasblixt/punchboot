# The MCX N port

**State: draft, the port's first steps (the MCX N port's branch, not part of 3.0.0).** Level 4
(`process.md`): how the NXP MCX N port meets the platform contract (`platform.md`), the SoC's
facts and where they come from. Sections follow `platform.md`'s.

Sources: MCX N Reference Manual (RM) Rev. 7 and Security Reference Manual (SRM) Rev. 7, cited by
section; NXP's device headers (MCUXpresso SDK, MCXN247) for register addresses. The first board
is PoEtato, out of the tree (`board.md` 7), with an MCX N247.

## 1. Port

| Port | SoCs (Kconfig)                               | Arch                          | Boards               |
| ---- | -------------------------------------------- | ----------------------------- | -------------------- |
| mcxn | MCX N24x, N54x, N94x (`PLAT_MCXN`, under     | ARMv8-M Mainline, Secure      | PoEtato (out of the  |
|      | `SOC_FAMILY_MCX`)                            | state (`ARCH_ARMV8M`)         | tree)                |

The Cortex-M33 has no L1 cache. pb runs in the Secure state, at the Secure aliases (bit 28 set):
the flash from 0x1000_0000, the SRAM from 0x3000_0000, the peripherals from 0x5000_0000 (RM
Table 16). Out of reset the SAU is off with `ALLNS` clear: every address is Secure.

The console's LPUART is the i.MX LPUART (`imx_lpuart`), behind an LP_FLEXCOMM whose `PSELID`
selects it.

## 2. Lifecycle: how pb starts

pb runs from RAM (`src/link.lds`, F-428). The ROM copies an image to RAM only with secure boot on
(RM Figure 83): without it, a plain or CRC image starts in place once its SP and PC are valid.
So the image at the internal flash's offset 0 is a load stub (`src/plat/mcxn/stub.S`), which the
ROM starts in place: it copies `pb.bin`, which follows it, to `PB_ENTRY` and starts it as
`arch_jump()` starts an image (VTOR, MSP, the reset handler). The same image starts in every
life cycle state.

- The ROM's image header is in the stub's vector table's reserved words (RM Table 228): the
  image's length at 0x20, its type at 0x24 (plain), 0 at 0x28 and an execution address of 0 at
  0x34 (in place). `mkimage.py` checks them.
- `PB_ENTRY` is in the ROM's load window: the SRAM that the ROM's ISP and IAP code don't keep,
  0x3001_8000 to 0x3006_0000 (RM 14.2.4.2). pb's buffers and the Firmware Handoff region may be
  elsewhere in the SRAM: they are used once the ROM is done.
- With secure boot, the ROM verifies the whole image in the flash, stub and `pb.bin`, and the
  stub copies those bytes. Whether a signed image keeps the stub or becomes the ROM's
  load-to-RAM image is the port's later step (section 4).

| Step                 | What                                                                               |
| -------------------- | ---------------------------------------------------------------------------------- |
| `plat_early_init()`  | Reads CMC `SRS`; the tick: CTIMER0 from FRO_12M (SCG SIRC, its output to the       |
|                      | peripherals turned on), prescaled to 1 MHz                                         |
| `plat_early_init()`  | First, the glitch detectors off (below)                                            |
| `plat_init()`        | With a crystal (`MCXN_SOSC_HZ`, 24 MHz on PoEtato): the core at 150 MHz from PLL0  |
|                      | on it, in RM 37.3.2's order: DCDC and LDO_CORE to overdrive (1.2 V), 3 flash wait  |
|                      | states, the SRAM at 1.2 V, then the clock. Without one, on FIRC as the ROM left it |
| Watchdog             | WWDT0 (`nxp_wwdt`) from clk_1m, 1 MHz through `WDT0CLKDIV`, which is halted out of |
|                      | reset: in reset mode, locked, `CONFIG_WATCHDOG_TIMEOUT`. Not waited for: the      |
|                      | divider's `UNSTAB`; the counter leaving FFh is                                     |
| Reset reason         | CMC `SRS`: WWDT0/1, CDOG0/1, LOCKUP, FATAL, SECVIO, TAMPER, DAP, JTAG, SW, POR, VD, |
|                      | PIN, the first in that order                                                       |

**The glitch detectors are off.** The ROM arms the SPC's analog glitch detector and the digital
GDET0 and GDET1 to reset the chip. They trip on the change to the overdrive voltage (on board 1: a
FATAL and SECVIO reset, then VD with the SPC's alone off), and NXP recommends turning them off in
early start-up and setting a GDET up again for a new voltage (SRM Rev. 7, 19.1). `plat_early_init()`
does what NXP's `SystemInit()` does: both out of the ITRC's chip reset, the SPC's disabled and
locked, the GDETs disabled. Physical attacks are outside pb's threat model (`security.md` 5); using
the detectors again, at the overdrive voltage and characterised, is for later.

## 3. Services

- **Reset**: `AIRCR.SYSRESETREQ`.
- **Unique id**: the 128-bit UUID in bank 0's IFR 1 at 0x1110_0000 (RM 13.2.2.11,
  `ffr_get_uuid`), 16 bytes as they are in memory: the four words in address order, each in the
  core's little-endian byte order. Zephyr's `hwinfo_get_device_id()` swaps each word: not the
  same bytes.
- **Namespace** (`platform.md` 3.6): `a127747b-03e4-46bf-9693-eed3c29f12bd`.
- **Boot source**: **Not yet in the code (the MCX N port):** unknown; the ROM's ISP isn't told
  apart from its flash boot.
- **Command mode** (`MCXN_CM_USB1`): USB1, the high-speed controller, a ChipIdea at 0x5010_B000
  with the i.MX RT's register layout, so `imx_ci_udc` as it is. Its PHY's PLL makes 480 MHz from
  the crystal and is set up by `plat_cm_init()`, as NXP's `CLOCK_EnableUsbhsPhyPllClock()` and
  `USB_EhciPhyInit()` do: `PLL_SIC`'s divider by the multiplier (2 for 20, from 24 MHz; the
  i.MX's `imx_usb2_phy` writes another table, so it isn't used), the IFR's trims overridden, and
  NXP's board values for the transmitter's calibration (`D_CAL` 4, `TXCAL45DP`/`DM` 7). Needs
  the crystal (`MCXN_SOSC_HZ`).
- **Info**: `MCX N`, the revision from SYSCON `DIEID` (A1 on PoEtato's N247), the core's clock
  from SCG `CSR` and SYSCON `AHBCLKDIV`.
- **The log `rom`** (`src/plat/mcxn/rom_log.c`, `punchboot log rom`): what the ROM and the SoC
  record about this boot and the resets before it, read once in `plat_early_init()`, first, and
  cleared nowhere, so that the next stage reads the same. Decoded to text at the first read:
  - The ROM's boot log, SYSCON `ELS_AS_BOOT_LOG0` to `3` (SRM 11.4.1.131 to 134): the image it
    booted, the ISP bit and the last low-power mode, what it did (glitch detectors, debug
    authentication, DICE, PRINCE, the verification), the FIPS self-tests that failed, the RoT key
    index, its copy of CMC `SRS` and VBAT's events, the CFPA's persistent counters of ITRC events
    and authentication failures.
  - CMC `SRS`, this reset, and `SSRS`, every reset since the last cold reset; `MR0`, ISPMODE_n at
    the reset.
  - ITRC `STATUS` and `STATUS1`: which inputs fired (glitch, tamper, voltage, a secure bus
    access, flash ECC, ELS and PKC errors, the watchdogs) and what the ITRC did (an IRQ, an ELS
    reset, zeroizing, a chip reset). They keep their bits over every reset but POR (SRM 20.6.1.2).
  - SPC `VD_STAT`: the low and high voltage detectors' flags.

  On PoEtato board 1, after a software reset, `MR0` and the boot log's ISP bit read 0 after a
  boot from the flash. The RM has `MR0` as the pin's logic level; why it reads low isn't known.
- **Internal flash** (`DRIVERS_NXP_MSF1`): `mcxn_flash_init()` registers the 2 MiB as one block
  device of 4 KiB blocks, half a sector, with the board's UUID (`drivers/memc/nxp_msf1.h`), so
  that a bpak header in a partition's last 4 KiB starts on a block. An erase is whole sectors:
  the A/B state erases its whole partition before each write (`src/boot/ab_state.c`), a sector
  on PoEtato. The FMU's commands, RM 8.3: Erase Sector and Program Page,
  each with its phrase or page written through the map at 0x1000_0000. The flash's program and
  erase timing runs on FRO_12M, which SYSCON `CLOCK_CTRL` bit 3 gives the flash, and which
  `mcxn_flash_init()` turns on first (the FMU chapter doesn't say so; NXP's `mflash` driver does
  it): without it an erase never ends, and a read of the flash after it is a bus fault. After each
  command the FMC's cache and the LPCAC are cleared. pb leaves both caches as the ROM does, the
  LPCAC off and the FMC's data speculation off (`NVM_CTRL` `DIS_MBECC_ERR_DATA`): turned on, they
  shorten the hash of an image in place by 3.6 % (PoEtato board 1, 2026-11-27: 321536 bytes in
  228.8 ms, 220.8 with the LPCAC, 220.1 with speculation and the FMC's data cache), when the hash
  was software SHA-256, bound by the core, not by the flash. ELS hashes the same in 3.7 ms. An application started with NXP's
  `SystemInit()` turns them on itself, and turns RAM ECC off, which makes RAMH RAM.
  `DIS_MBECC_ERR_DATA` set (its reset value, `NVM_CTRL` 0x0002_0410, RM 17.4.1.47) also keeps
  a data read of a phrase with an uncorrectable ECC error from being a bus fault: the read
  returns the bytes as they are. The installed source rests on it (`boot.md` 4.5, D-100): an
  erase or a write that a power cut ended can leave such phrases in the execution slot, and pb
  reads the slot's header through the map before it knows whether to copy. A header that reads
  wrong matches no candidate and the slot is copied again; a read that faulted would stop
  every boot. pb never clears the bit. A board's static table maps a partition that is
  booted in place at the alias its application is linked for: `MCXN_FLASH_BASE` for one in the
  Secure state, `MCXN_FLASH_NS_BASE` (0) for a Non-secure one.
- **Crypto engine** (`DRIVERS_NXP_ELS`): ELS (S50) at 0x5005_4000, `plat_init()` sets it up
  (`crypto.md` 2): SHA-256, -384 and -512 with its HASH command, ECDSA on P-256 with ECVFY, the
  key from memory (`drivers/crypto/nxp_els.h`). Mbed TLS keeps MD5 and the curves ELS hasn't: a
  board turns off what ELS has (`MBEDTLS_MD_SHA*`, `MBEDTLS_ECDSA_P256`), or Mbed TLS's ECDSA
  altogether with keys on P-256 only (PoEtato). The ROM leaves ELS
  disabled; enabling it keeps its keystore, the ROM's die keys (SRM 9.9), and the driver never
  resets it. ELS's DMA reads the internal flash, so an image in place is hashed where it is.
  An engine that fails is pb's status, `crypto engine failed`, and no boot; not a reset. On
  PoEtato board 1, the console at errors only: the header's P-256 signature in 4.7 ms, 321536
  bytes of payload in 3.8 ms (81 MiB/s); with Mbed TLS and the debug console 141 ms and 229 ms.
  pb's tick to the jump: 17.3 ms.
- **FlexSPI** (`IMX_FLEXSPI`): the i.MX RT's controller, FlexSPI0 at 0x500C_8000; the board gives
  its pins, its clock (SYSCON `FLEXSPICLKSEL`, `FLEXSPICLKDIV`) and its flash. IP commands only,
  so the CACHE64 in front of the AHB window is not involved. A flash with a mode of its own that
  outlives a reset of the SoC gets a software reset before the probe (`time_reset_us`).

**Not yet in the code (the MCX N port):** unit tests for `nxp_msf1`, on a model of the FMU's
registers, as `imx_flexspi` has; the driver is in no host test and in no row of `bio.md` 8.
**To verify on board 1:** a power cut during an install's copy (`boot.md` 4.5): the next boot
reads the torn slot without a fault and copies it again. A J-Link reset during the copy (section
7) doesn't tear a write in the flash.

## 4. Security

**Not yet in the code (the MCX N port):** all of section 4 of `platform.md`.

- `plat_rot` doesn't revoke: `read_key_status` reports every key of the board's active and
  `revoke_key` returns -PB_ERR_NOT_SUPPORTED, as `platform.md` 4.1 has it for a SoC whose
  revocation pb doesn't support yet. The ROM's RoT keys and their revocation are in CMPA and CFPA
  (SRM 9.4).
- `plat_slc` has no `read_status`: no life cycle, command mode is open (`system.md` 4).
- `plat_lockdown()` locks nothing yet. To come: the flash remap (NPX `REMAP`, `REMAPLK`, SRM
  24.6.1.5), the flash's access control, the debug access.

## 5. Memory

`src/plat/mcxn/link.lds`: pb in the ROM's load window (section 2), the buffers (default 0x3000_0000,
96 KiB, `makefile.mk`) and the Firmware Handoff region in the SRAM. No DRAM.

The SRAM is RAMA to RAMG, 0x3000_0000 to 0x3006_0000. RAMH (0x3006_0000 to 0x3006_7FFF) holds the
ECC of RAMB and RAMX out of reset, and an access to it is a bus fault (RM Table 16, note 3; seen on
board 1, a PoEtato with the MCXN247, 2026-11-27). The link refuses buffers or a region there.

## 6. The image stage

`mcxn_image` (`MCXN_CREATE_IMAGE`): `pb_mcxn.bin`, the stub padded to `MCXN_STUB_SIZE` (1 KiB),
then `pb.bin`, for the internal flash's offset 0. The inputs, set with `?=`: `MCXN_STUB_BASE`
(0x1000_0000, where the ROM starts the stub), `MCXN_STUB_SIZE`, `MCXN_MKIMAGE`.

## 7. Verified

| What                                            | How                                                   |
| ----------------------------------------------- | ----------------------------------------------------- |
| The ROM starts the stub, the stub starts pb     | PoEtato board 1, 2026-11-27: SWD, PC at the stub's    |
|                                                 | reset handler after the ROM, pb at `plat_reset()`     |
| Banner, tick, SoC info on the console           | PoEtato board 1, the J4 console: `SoC MCX N rev A1,`  |
|                                                 | `CPU 150 MHz`                                         |
| `SRS` after a software reset: `SW (0x4010)`     | PoEtato board 1                                       |
| WWDT0 resets a hang; the ROM boots pb again     | PoEtato board 1: `WWDT0 (0x2010)` on the console     |
| WWDT0 doesn't count while the core is halted    | PoEtato board 1: TV unchanged over 3 s of a halt     |
| Command mode over USB1: enumerates, `dev show`, | PoEtato board 1: 1209:2019, `punchboot dev show` and  |
| `part list`, `dev reset`                        | `dev reset`; back in command mode in about 1 s        |
| The unique id and the device UUID               | PoEtato board 1: `0947c51f-e428-3888-bd64-`          |
|                                                 | `24246a5c370b`, the UUIDv3 of the IFR's 16 bytes      |
|                                                 | computed on the host                                  |
| The log `rom`: the boot log, the resets, ITRC  | PoEtato board 1: `punchboot log rom` after `pbstate`  |
| and the voltage detectors decoded               | `cm`; `test_mcxn_rom_log` on the host                 |
| The internal flash: erase, write, verify; an    | PoEtato board 1, 2026-11-27, `punchboot part` on its  |
| odd length; a write without an erase refused    | spare partition (896 KiB): erase 0.3 s, write 4.9 s   |
| (`-PB_ERR_IO`), the content unchanged           |                                                       |
| The QSPI (S25FL064L) after a warm reset:        | PoEtato board 1: erase 6.4 s, write 3.7 s and verify  |
| erase, write, verify, an odd length; 8 MiB read | 1.1 s a MiB; two reads of the 8 MiB the same          |
| twice                                           |                                                       |
| The installed source, A/B over systems on the   | PoEtato board 1, 2026-11-27, the slot read back over  |
| QSPI: a switch installs, the whole slot erased; | SWD. A switch 1.47 s: the image hashed on the QSPI    |
| the installed system boots without a write; a   | 72 ms, the 880 KiB slot erased 120 to 139 ms, 314 KiB |
| bad image is refused before a write; a reset    | written 1254 ms. The installed system 24.3 ms from    |
| during the copy installs again; the slot isn't  | pb's tick to the jump. A J-Link reset 700 ms into a   |
| bootable by name                                | copy: the slot's header erased, then installed again  |
