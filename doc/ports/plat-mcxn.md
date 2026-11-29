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
| mcxn | MCX N24x, N52x, N53x, N54x, N94x             | ARMv8-M Mainline, Secure      | PoEtato (out of the  |
|      | (`PLAT_MCXN`, under `SOC_FAMILY_MCX`); the   | state (`ARCH_ARMV8M`)         | tree)                |
|      | part's RAM is `MCXN_RAM_512K` or `_352K`     |                               |                      |

The Cortex-M33 has no L1 cache. pb runs in the Secure state, at the Secure aliases (bit 28 set):
the flash from 0x1000_0000, the SRAM from 0x3000_0000, the peripherals from 0x5000_0000 (RM
Table 16). Out of reset the SAU is off with `ALLNS` clear: every address is Secure.

The console's LPUART is the i.MX LPUART (`imx_lpuart`), behind an LP_FLEXCOMM whose `PSELID`
selects it.

## 2. Lifecycle: how pb starts

pb runs from RAM (`src/link.lds`, F-428). The ROM copies an image to RAM only without secure boot:
a plain or CRC image with an execution address in its header (RM Figure 83, Table 228). A signed
image is one it runs in place (type 4, "Xip plain signed", SRM Table 202; SPSDK 3.13.0 makes no
signed load-to-RAM image for these parts), and with secure boot on it refuses a signed image
whose header has an execution address, without a copy (section 7).
So the image at the internal flash's offset 0 is a load stub (`src/plat/mcxn/stub.S`), which the
ROM starts in place: it copies `pb.bin`, which follows it, to `PB_ENTRY` and starts it as
`arch_jump()` starts an image (VTOR, MSP, the reset handler). The same image starts in every
life cycle state.

- The ROM's image header is in the stub's vector table's reserved words (RM Table 228): the
  image's length at 0x20, its type at 0x24 (plain), 0 at 0x28 and an execution address of 0 at
  0x34 (in place). `mkimage.py` checks them.
- `PB_ENTRY` is in the ROM's load window: the SRAM that the ROM's ISP and IAP code don't keep,
  from 0x3001_8000 to the SRAM's end (RM 14.2.4.2; the end is the part's, section 5). pb's
  buffers and the Firmware Handoff region may be elsewhere in the SRAM: they are used once the
  ROM is done.
- With secure boot, the ROM verifies the whole image in the flash, stub and `pb.bin`, and the
  stub copies those bytes. A signed image keeps the stub: the ROM has no signed load-to-RAM
  image (above).
- The ROM's own copy of a plain or CRC image, without secure boot, isn't used and wasn't tried:
  it would start pb on a board that isn't configured only.

**pb stays in RAM behind the stub (D-103).** pb in place, from the flash where the ROM starts
it and without the stub, was drafted, built and run on board 1 on the branch `work-3.0.0-mcxn`
(D-101). It wasn't taken: pb in place can't write the copy it runs from, and what that led to
(D-102) came to much more than the stub.

- **What the stub costs is RAM.** pb with PoEtato's configuration took 258 KiB in RAM, 89 KiB
  of it code and constants, when this was decided. In place it took 169 KiB. The RAM is the
  next stage's again after the jump.
- **It takes 207.7 KiB since 2026-11-29:** 119.7 KiB of pb proper, with its stack and its
  RAM log, and 88 KiB of buffers. What went: Mbed TLS (pb's own MD5, 18.7 KiB), the board's
  filesystem commands and littlefs (19.8 KiB, a build option of the board's now), and the
  USB driver's descriptors for transfers the build never asks for (8 KiB). On board 1 since
  that day: with descriptors for 16 KiB transfers, command mode wrote and verified pb's
  other copy and 300 KB of random bytes.
- **The parts with 512 KB of RAM** have 416 KiB of SRAM (section 5), which holds it.
- **The parts with 1 MB of flash** (N526, N536, N546, N946) have 352 KB of RAM: RAMA to RAME at
  0x2000_0000, 256 KiB, with the ECC of RAMB and RAMX off as pb has it (section 5). pb didn't
  link for such a part when this was decided (section 7), when it took 258 KiB and had 224.
  It links for one now (D-104, section 7): the buffers in the 96 KiB below pb, which is the
  ROM's own RAM and RAMA, pb proper in the 156 KiB above, the Firmware Handoff region in the
  last 4 KiB. Not run on such a part, and whether the ROM's flash code uses its own RAM
  while pb's buffers are there wasn't tried.
- **Boot time** is about the same either way from the ROM's jump: in place 28.4 ms from pb's
  tick, in RAM 24.5 ms after the stub's copy of 4.5 to 5.3 ms (board 1, 2026-11-28).

**Two copies (the ROM's dual image boot, SRM 8.3.1.1.3).** With the CMPA's `FLASH_REMAP_SIZE`
(word 1, bits 4:0) N, the ROM takes an image at the start of each bank, (N + 1) x 32 KiB at most:

- It boots the one with the higher version (the header's type word, bit 10 and bits 31:16), the
  one in bank 0 when they are equal or absent, and the other one when the one it prefers fails
  its check. For the copy in bank 1 it swaps the two banks' first (N + 1) x 32 KiB in the map
  (NPX `REMAP`, `LIM` and `LIMDP` N), so the copy runs at 0 as the one in bank 0, the stub and pb
  as they are. It doesn't set `REMAPLK`.
- Erase and program go by the map: with the remap on, bank 1's start in the map is bank 0. The
  range at 0x10_0000 is the copy that isn't running, whichever runs.
- A copy that fails its signature is counted at every boot while it stays: `ERR_AUTH_FAIL_COUNT`
  and a new CFPA page each time. A copy without its header isn't an image and costs nothing.
- `runBootloader()` with an image index (SRM Table 31) boots that bank's copy once, whatever the
  versions; the reset after it, a watchdog's too, is the ROM's choice again.

**pb's own update (D-103, `updates.md` 7).** pb runs from RAM, so it writes either copy, and
does nothing to them by itself:

- **Both copies are partitions of the board's** that a host writes in command mode. With the
  remap on, the one at 0 in the map is the copy the ROM booted and the one at 0x10_0000 the
  other, whichever bank holds which.
- **Whoever updates pb writes both,** one after the other, and compares the first before it
  starts on the second. A copy whose first sector is erased first and written last is no image
  to the ROM until it is whole, and costs nothing if the power is cut.
- **`mcxn_pb_fallback_copy()`** tells when pb runs from bank 1's copy: NPX `REMAP`'s `LIM` is
  then other than 0, since the ROM turned the remap on because bank 0's copy failed its
  check. The platform logs it in `plat_init()`. A board passes it on to the next stage with
  `board_report_degraded()` and says why in its `status()` (`board.md` 2.3): the handover
  then has `board-degraded` in pb's status. No entry of pb's status is its own: a new string
  there takes room in every device tree, for something only this port has.
- **The lockdown** sets `REMAPLK` (4.3). It leaves both copies writable to the next stage.
- **A host's `part write`** writes from the partition's start, the header first, and pads the
  image's last 4 KiB block with zeros. A write of it that is cut short leaves a copy with a
  header that fails its signature, which the ROM counts at every boot until it is written
  again.

PoEtato's configuration has `FLASH_REMAP_SIZE` 4, for 160 KiB.

Seen on board 1 on 2026-11-28, with pb in place on the branch `work-3.0.0-mcxn`, and the ROM's
to do whichever way pb runs: with bank 0's first 8 KiB sector erased the ROM boots bank 1's
copy and counts nothing; a copy that fails its signature when `runBootloader()` starts it
leaves the ROM in its ISP on USB1 until a reset.

Verified on PoEtato board 1, 2026-11-29, with pb in RAM and the copies at 160 KiB (board 1's
bring-up record in PoEtato's repository): both copies written and verified from command mode,
the one the ROM booted too; the lockdown's `REMAPLK` (`REMAP` `0x00000001`); with bank 0's
first sector erased, a boot from bank 1 (`REMAP` `0x04040001`) with the log's line and
`board-degraded` in the handover, no CFPA page; bank 0's copy written again from command mode
in bank 1. From pb's tick to the jump: 24.4 ms from bank 0, 32.1 ms from bank 1.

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
  key from memory (`drivers/crypto/nxp_els.h`). ELS has no MD5, which the device's UUID needs.
  A board with keys on P-256 only takes pb's own MD5 for it (`DRIVERS_CRYPTO_MD5`, PoEtato)
  and has no Mbed TLS: 18.7 KiB less of pb in RAM with PoEtato's configuration, 16 KiB of it
  Mbed TLS's heap. A board with keys on the other curves keeps Mbed TLS for them and for MD5,
  and turns off what ELS has (`MBEDTLS_MD_SHA*`, `MBEDTLS_ECDSA_P256`). The ROM leaves ELS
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

### 4.1 The life cycle and the configuration (`plat_slc`)

The SoC's life cycle is the OTP's `LC_STATE` (SRM 5.1.3, Table 11), which only the ROM and the
ROM's OTP functions write. The configuration the ROM boots by is in two pages of bank 0's IFR0
(SRM 9.4, RM 8.5), flash and not OTP:

- **The CMPA**, the Customer Manufacturing Programmable Area, 512 bytes at 0x0100_4000: the boot
  configuration, `SECURE_BOOT_CFG` and the RoT key table hash (`RKTH`). Rewritable in Develop;
  the ROM seals it with a CMAC when the life cycle leaves Develop, and it is frozen after
  (SRM 5.1.4.1).
- **The CFPA**, the Customer Field Programmable Area, a ping page at 0x0100_0000 and a pong page
  at 0x0100_2000, 512 bytes each: the RoT keys' revocation (`SECBOOT_FLAGS`), the image key's,
  the firmware version floors, the flash's access control. Writable in every customer state.
  The ROM boots by the valid page with the higher page version and writes the other one
  (`ffr_infield_page_write`, SRM 6.2.2.14); it computes the page's CMAC at the next reset.

Every value the CMPA holds has an OTP variant, which overrides it (SRM Table 190). pb writes no
OTP word: the configuration is the CMPA's and the CFPA's words, and the OTP stays as the
factory left it, but for `LC_STATE` once locking is in the code.

| `LC_STATE` (OTP)                     | The CMPA          | pb's state (`system.md` 4) |
| ------------------------------------ | ----------------- | -------------------------- |
| Develop, 0x03                        | Erased, or no     | `NOT_CONFIGURED`           |
|                                      | header (0x5963)   |                            |
| Develop, 0x03                        | Its header        | `CONFIGURATION`            |
| Develop2 0x07, In-field 0x0F,        | Sealed            | `CONFIGURATION_LOCKED`     |
| In-field Locked 0xCF                 |                   |                            |
| Field Return OEM, 0x1F               |                   | `EOL`                      |
| Another value, or `ELS_OTP_LC_STATE` |                   | Unknown: a read failure,   |
| and its duplicate differ             |                   | no boot (`system.md` 4)    |

`read_status` reads `LC_STATE` from SYSCON `ELS_OTP_LC_STATE` and `ELS_OTP_LC_STATE_DP` (SRM
11.4.1.117), which must agree, and the CMPA's header from its word 0 (bits 31:16). A CFPA whose
`CFPA_LC_STATE` (word 0, bits 7:0) isn't 0 makes the ROM act on that state instead, without the
OTP (AN14162 Rev. 4.0, sections 1 and 7; SPSDK's description of the field): `read_status` reads
that state then, as the ROM does.

**The fuse index** (`include/plat/mcxn/mcxn.h`): a word of a page, the CMPA's or the CFPA's.

| Macro                | The word                                                        |
| -------------------- | --------------------------------------------------------------- |
| `MCXN_FUSE_CMPA(w)`  | Word w of the CMPA, at 0x0100_4000 + 4w                         |
| `MCXN_FUSE_CFPA(w)`  | Word w of the CFPA's newer page                                 |
| `MCXN_FUSE_SRK(n)`   | Word n of the RKTH: `MCXN_FUSE_CMPA(0x18 + n)`, n from 0 to 7   |
|                      | (SHA-256, P-256 keys). The hash's bytes in their order, as      |
|                      | SPSDK writes them: its first byte at 0x0100_4060                |

- **An erased page reads as 0**, every word. Erased flash is all ones, and the core's check
  that a word has no bit its value lacks (`slc.c`, D-094) would refuse every one; the ROM
  ignores a page without its header, as it does a page of zeros (the IFR map, the CMPA's and
  the CFPA's header). Once a page holds a written word, its words read as they are.
- **A write is a page.** `fuse_write` reads the page (zeros for an erased one), sets the value's
  bits in the word and writes the page back through the ROM: the CMPA with
  `ffr_cust_factory_page_write`, `seal_part` false and its CMAC 0 (RM 8.5, for Develop), the
  CFPA with `ffr_infield_page_write` and its page version one higher (1 after an erased page).
  Then it reads the word back (`platform.md` 4.2, D-092). A word doesn't lose bits: the core
  only sets them (`slc.c`).
- **Words pb never writes**, refused with -PB_ERR_PARAM before anything is read: on both pages
  the CRC32 (0x1EC) and the CMAC (0x1F0 to 0x1FF), which the ROM computes; the CFPA's word 1,
  its page version, whose bits 31:24 (`IMG_UPD`, `CMPA_UPD`, `DICE_UPD`) make the ROM rewrite a
  CMAC or burn `LC_STATE` at the next boot (SRM Table 200); and a CFPA word 0 with
  `CFPA_LC_STATE` other than 0 or its inverse other than 0xff, which moves the life cycle
  without the OTP and may brick the device (SPSDK's CFPA description of the field).
- **The board's order.** The ROM ignores the CMPA until its header is set ("after this header
  is set, all non-zero values will take effect", the IFR map). A board lists the CFPA's words
  first, the CMPA's next and the CMPA's word 0, with the header, last: a configuration a reset
  ends half way leaves the ROM's secure boot off, and `slc configure` again completes it.
- **Before the configuration, a signed pb.** With `SEC_BOOT_EN` set the ROM boots only an image
  it verifies (SRM 9.2.1). A pb that isn't signed for the board's RKTH is refused at the next
  reset, and the ROM falls through to its ISP (RM Table 246).
- **The ROM's flash driver:** the table at 0x1303_FC00 (SRM 6.2.1), `flashDriver` its fifth
  word, the functions in the order of NXP's `fsl_flash.c` (MCXN947 SDK, `flash_driver_interface_t`).
  `flash_init` and `ffr_init` before the first call. It drives the same FMU as `nxp_msf1`
  (section 3), never at the same time.
- **It runs on pb's stack**, and the ROM's documents give no size for it. `slc configure` from
  command mode went 9144 bytes deep (PoEtato board 1, 2026-11-28: a 32 KiB stack painted over
  SWD, the lowest word overwritten), pb's own part of it 144 bytes. With PoEtato's 4 KiB the
  first call overran `MSPLIM`: a STKOF UsageFault, escalated to a HardFault, then WWDT0's reset;
  nothing was written. `ifr_rom.c` refuses to build with `CONFIG_STACK_SIZE_KiB` below 12.
- `set_configuration_locked` and `set_eol`: none, -PB_ERR_NOT_SUPPORTED. **Not yet in the code
  (the MCX N port):** locking (`CMPA_UPD` 0b101 or 0b110, or `otp_program` of `LC_STATE`, SRM
  5.1.4.1) and EOL (Field Return OEM, SRM 5.1.5), with a product's provisioning procedure.
- Command mode is open in `NOT_CONFIGURED` and `CONFIGURATION` (`system.md` 4).

- **The ROM writes the CFPA too.** After a boot whose image it refused it counts the failure in
  `ERR_AUTH_FAIL_COUNT` (0x60): a new page, a version higher, at a later boot (PoEtato board 1,
  2026-11-28: four refusals, versions 2 to 5). pb's write starts from the newer page, so the
  ROM's counters carry over, and takes the version after the ROM's.

**To verify on board 1:** `ELS_OTP_LC_STATE` with a `CFPA_LC_STATE` written (whether it shows the
OTP's state or the CFPA's).

### 4.2 Key revocation (`plat_rot`)

**Not yet in the code (the MCX N port):** `plat_rot` doesn't revoke: `read_key_status` reports
every key of the board's active and `revoke_key` returns -PB_ERR_NOT_SUPPORTED, as `platform.md`
4.1 has it for a SoC whose revocation pb doesn't support yet. The ROM's four RoT keys are
revoked in the CFPA's `SECBOOT_FLAGS` (SRM Table 201), the same page write as 4.1.

### 4.3 Lockdown

`plat_lockdown()` locks the flash remap: a write of `0xXXXXC3C3` to NPX `REMAP` sets `REMAPLK`,
sticky until a reset (SRM 24.6.1.5; `platform.md` 4.4, D-103), and the lockdown fails when it
doesn't read back set. **Not yet in the code (the MCX N port):** the flash's access control,
the debug access, and the CMPA and CFPA (`ffr_lock`, SRM 6.2.2.9). **Open:** `ffr_lock` holds
until a power-on or brown-out reset, not until the next reset, so a warm reset into command mode
couldn't revoke a key or configure (`platform.md` 4.4 has the lock until the next reset).

## 5. Memory

`src/plat/mcxn/link.lds`: pb in the ROM's load window (section 2), the buffers (default 0x3000_0000,
96 KiB, `makefile.mk`) and the Firmware Handoff region in the SRAM. No DRAM.

The SRAM's end is the part's, by its RAM (`MCXN_RAM_512K` or `MCXN_RAM_352K`, the build's
`MCXN_SRAM_END`; RM Table 17). A part has its RAM in SYSCON `DEVICE_ID0`'s `RAM_SIZE` (RM
17.4.1.131; PoEtato board 1: 0x0550_008B, 512 KB and 2 MB of flash). The link refuses pb, buffers
or a region after the end.

| The part's RAM | Parts (flash)                | The SRAM pb has, from 0x3000_0000     |
| -------------- | ---------------------------- | ------------------------------------- |
| 512 KB         | N247, N527, N537, N547, N947 | RAMA to RAMH, 416 KiB, to 0x3006_8000 |
|                | (2 MB)                       |                                       |
| 352 KB         | N526, N536, N546, N946       | RAMA to RAME, 256 KiB, to 0x3004_0000 |
|                | (1 MB)                       |                                       |

**pb turns the ECC of RAMB and RAMX off.** The RAM blocks' ECC is SYSCON `ECC_ENABLE_CTRL` (RM
4.4.1, 17.4.1.128), 0x3 out of reset:

- **RAMA's ECC** (bit 0) is the block's own and takes no RAM. pb leaves it on.
- **RAMB's and RAMX's** (bit 1) keeps its bits in another RAM block, which is no RAM while it
  is on: RAMH with 512 KB, RAME1 with 352 KB. An access to that block is a bus fault then (RM
  Table 16, note 3; seen on board 1, a PoEtato with the MCXN247, 2026-11-27).
- **RAMC to RAMF** have theirs off out of reset; on, it would take RAMG.

pb's code and data are in RAM for a boot's time, a copy of the flash made moments before, and
what it loads is verified by its hash: the ECC protects nothing of pb's that matters, and its
block is the last 32 KiB of the SRAM. So the load stub writes 0x1 to the register before it
copies pb, which may then be anywhere in the SRAM, and `plat_early_init()` writes it again for
a pb that was started without the stub. Neither RAMB nor RAMX holds anything of pb's then.
A reset puts the register back, and the ROM runs with its own setting.

What the next stage does with the ECC is its own: it finds RAMA's on and the others' off.
A block whose ECC is turned on reads as errors until it is written, so a next stage that wants
it turns it on before it uses that RAM, and reads pb's handover first if that is in a block
that becomes ECC bits.

RAMX, 96 KiB at 0x1400_0000, isn't used.

**Not yet in the code (the MCX N port):** the 1 MB parts' flash. `MCXN_FLASH_SIZE` is 2 MiB and
`mcxn_flash_init()` registers that; where their second bank is, is to be read from the data
sheet. No board of this port is in the tree, so `check_link.py` has no case for `link.lds`; its
checks for a 352 KB part were tried by hand with PoEtato's board (section 7).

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
| The life cycle and `slc configure` (4.1):       | PoEtato board 1, 2026-11-28, the pages read back over |
| Develop without a CMPA header reads             | SWD: the CMPA as SPSDK's `pfr export` of the same     |
| `NOT_CONFIGURED`; the configuration writes the  | fields, word for word; the CFPA's pong written first, |
| CFPA (a page, version 1) and the CMPA, then     | its CMAC by the ROM at the next reset. 0.34 s for the |
| reads `CONFIGURATION`; again, it writes nothing | 11 words                                              |
| The ROM's secure boot from that configuration:  | PoEtato board 1, the RoT test keys (PoEtato's         |
| pb signed with RoTK0 boots; the same image with | `keys/rot-test`): a refused image ends in the ROM's   |
| a byte of code changed, and the unsigned image, | ISP on USB1, `ISP_BOOT_IF` from the configuration     |
| are refused                                     |                                                       |
| No signed load-to-RAM image: signed, with an    | PoEtato board 1, 2026-11-28, secure boot on: the      |
| execution address in its header (`pb.bin` at    | ROM's ISP on USB1 after each, a fill pattern at the   |
| 0x3001_8000; a 1 KiB image at 0x3004_0000 and   | 1 KiB image's address read back over SWD as it was    |
| at 0x2004_0000), an image is refused and        | written, `ERR_AUTH_FAIL_COUNT` one higher per refused |
| nothing is copied; the 1 KiB image linked for   | boot. The image for the flash: halted in its loop at  |
| the flash, the address 0, boots                 | 0x1000_0040                                           |
| The flash erased and programmed from code in    | PoEtato board 1, 2026-11-28, PoEtato's                |
| the same bank: with PERDY's clear and the wait  | `test/flash_inplace.c`, a signed image at 0: in       |
| for CCIF in RAM; with all of it in the flash    | three sectors of bank 0 a page programmed, the        |
| while `NVM_CTRL` `FLASH_STALL_EN` is set, as    | sector erased, both read back. With the bit cleared:  |
| the ROM leaves it (the core waits on its read). | CFSR 0x8200, BFAR at a literal of the code's, the     |
| A bus fault with the bit cleared                | first read after PERDY's clear                        |
| The SRAM's end by the part's RAM: PoEtato's     | PoEtato's board, 2026-11-28, built with               |
| `pb.bin` is the same with `MCXN_RAM_512K`; with | `MCXN_RAM_352K`. Inside that SRAM (pb from            |
| `MCXN_RAM_352K` the link refuses its memory     | 0x3001_8000 with 124 KiB, the buffers the 96 KiB      |
| (pb's region, the buffers and the Firmware      | from 0x3000_0000, the region after pb): pb's          |
| Handoff region after the SRAM's end)            | region is 30656 bytes short and the buffers 4 KiB;    |
|                                                 | with a 4 KiB RAM log and 8 KiB command mode           |
|                                                 | buffers, pb's region 18368 bytes short                |
| The ROM's dual image boot (section 2): its      | PoEtato board 1, 2026-11-28, `FLASH_REMAP_SIZE` 3,    |
| choice by version and by bank, the other copy   | pb signed with versions 0 to 4, the other copy        |
| when one fails its signature (counted at every  | written from the running one in command mode; the     |
| boot), a copy without its header ignored; the   | boot log's image, NPX `REMAP` and the CFPA read       |
| remap, and erase and program by the map;        | over SWD; `runBootloader()` called over SWD           |
| `runBootloader()`'s index for one boot, also    |                                                       |
| after a watchdog reset; pb and its stub from    |                                                       |
| bank 1                                          |                                                       |
| The ECC of RAMB and RAMX off (section 5): with  | PoEtato board 1 (512 KB), 2026-11-29, command mode,   |
| pb running `ECC_ENABLE_CTRL` is 0x1 and RAMH is | SWD without a halt. The build before: 0x3, and        |
| RAM; the stub with that write starts pb from    | 0x3006_0000 and 0x3006_7FF8 couldn't be read. This    |
| bank 1 and from bank 0, which boots the         | one: 0x1, words written at RAMH's start, middle and   |
| application as before                           | end read back, 0x3006_8000 can't be read. The jump    |
|                                                 | at 23.6 ms, the handover byte for byte as before      |
| PoEtato's pb links for a part with 352 KB of    | PoEtato's board, 2026-11-29, a trial build with       |
| RAM, with the ECC of RAMB and RAMX off (section | `MCXN_RAM_352K`: pb from 0x3001_8000 with 156 KiB     |
| 5) and the buffers below pb                     | (122560 bytes used), the buffers the 96 KiB from      |
|                                                 | 0x3000_0000 (90112 used), the region at 0x3003_F000.  |
|                                                 | Linked only: no such part at hand                     |
