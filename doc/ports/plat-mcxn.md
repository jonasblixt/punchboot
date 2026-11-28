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

pb runs in place (`platform.md` 5.4, D-101, a draft to review): its code and its constants in the
internal flash at 0x1000_0000, where the ROM starts it, and its data in the SRAM. `pb.bin` is the
image; there is no loader in front of it. The same image starts in every life cycle state.

- **Why in place.** The ROM copies an image to RAM only without secure boot, a plain or CRC image
  with an execution address in its header (RM Figure 83, Table 228). A signed image it runs in
  place (type 4, "Xip plain signed", SRM Table 202; SPSDK 3.13.0 makes no signed load-to-RAM
  image for these parts), and with secure boot on it refuses a signed image whose header has an
  execution address, without a copy (section 7). pb in RAM therefore had a stub in front of it
  that copied it, and took 258 KiB of RAM with PoEtato's configuration, 89 KiB of it code and
  constants, where the parts with 352 KB of RAM have 224 KiB of SRAM out of reset (section 5):
  it didn't link for them. In place it takes 169 KiB.
- **The ROM's image header** is in the vector table's reserved words (RM Table 228), which the
  arch leaves 0: the image's length at 0x20, its type at 0x24 (plain), 0 at 0x28 and an
  execution address of 0 at 0x34 (in place). `mkimage.py` writes the length; a tool that signs
  the image writes them again.
- **`.data`** is copied from the flash by the arch's entry. It holds `command_run()` too
  (`nxp_msf1`, section 3), the end of a flash command, which runs in RAM.
- **pb takes no write of the flash it runs from:** `mcxn_flash_init()` gives the flash driver
  the range from `PB_ENTRY` over `PB_SIZE` to the end of its sector, and a write or an erase
  there is -PB_ERR_PARAM. With the ROM's remap on (below) that range of the map is the copy
  that runs, in either bank.
- With secure boot, the ROM verifies the image where it runs.
- **Boot time,** PoEtato board 1, 2026-11-28, the same application and configuration: 28.4 ms
  from pb's tick to the jump, 24.5 for pb in RAM. The payload's hash by ELS is 5.2 ms where it
  was 3.9 (335872 bytes, 62 and 81 MiB/s), a signature 4.8 and 4.7. The stub's copy, before the
  tick, is gone: 4.5 to 5.3 ms by the cycle counter, so from the ROM's jump the two are about
  the same. The caches in front of the flash are as the ROM leaves them, off.

**Not yet in the code (the MCX N port):** `PB_IN_PLACE` chooses `src/link_inplace.lds`, but that
script is a copy of `src/link.lds`'s lists, not yet the files both include (`platform.md` 5.4).
Of the ROM's flash functions, `ffr_cust_factory_page_write` ran from pb in place (PoEtato board
1, 2026-11-28, `write_cmpa()` called over SWD); `slc configure` as a whole and the CFPA's write
didn't yet.

**Two copies (the ROM's dual image boot, SRM 8.3.1.1.3).** With the CMPA's `FLASH_REMAP_SIZE`
(word 1, bits 4:0) N, the ROM takes an image at the start of each bank, (N + 1) x 32 KiB at most:

- It boots the one with the higher version (the header's type word, bit 10 and bits 31:16), the
  one in bank 0 when they are equal or absent, and the other one when the one it prefers fails
  its check. For the copy in bank 1 it swaps the two banks' first (N + 1) x 32 KiB in the map
  (NPX `REMAP`, `LIM` and `LIMDP` N), so the copy runs at 0 as the one in bank 0 (seen with pb
  in RAM and its stub). It doesn't set `REMAPLK`.
- Erase and program go by the map: with the remap on, bank 1's start in the map is bank 0. The
  range at 0x10_0000 is the copy that isn't running, whichever runs.
- A copy that fails its signature is counted at every boot while it stays: `ERR_AUTH_FAIL_COUNT`
  and a new CFPA page each time. A copy without its header isn't an image and costs nothing.
- `runBootloader()` with an image index (SRM Table 31) boots that bank's copy once, whatever the
  versions; the reset after it, a watchdog's too, is the ROM's choice again.

**The two copies and the trial update** (`platform.md` 5.5, `boot.md` 2.1 and 2.2; proposed
in D-102, a draft to review). PoEtato's configuration has `FLASH_REMAP_SIZE` 4, for 160 KiB.

- **The preferred copy is bank 0's:** both copies are signed without a version.
  `plat_pb_copies()` has `preferred` when NPX `REMAP` has the remap off (`LIM` 0); the boot
  log's image says the same.
- **The copies in the map:** the running one at 0, the other at 0x10_0000, whichever bank runs;
  their room is the remap's, (N + 1) x 32 KiB. `configured` when the CMPA has its header and N
  gives the board's room.
- **The first erase unit** is the copy's first 8 KiB sector, and its first 4 KiB block holds the
  vector table with the ROM's header.
- **`length`** is the signed image's, the ROM's header's word at 0x20: its whole length with
  the signature (SRM Table 146; `mksigned.sh`'s images, 92904 and 98888 bytes, have their file's
  length there).
- **`rom_word`** is the CFPA's `ERR_AUTH_FAIL_COUNT`: one higher after a trial the ROM refused.
- **The start:** the ROM's `runBootloader()` with the other bank's image index (SRM Table 31,
  the argument `0xEB000100`), 1 from bank 0. It boots that copy once; the reset after it is
  the ROM's choice again. Nothing is stopped first: the ROM's boot starts over, the watchdog
  runs on. **A copy the ROM refuses** leaves the device in the ROM's ISP on USB1 until a reset:
  seen on board 1, more than a minute, the watchdog not resetting it. Accepted (`boot.md` 2.2):
  the next stage's update checks the signature before it commits.
- **The cost of a boot without the step:** while bank 0's copy fails its signature the ROM
  counts it at every boot, a CFPA page each, until a boot that succeeds writes it back; a boot
  that ends in command mode doesn't. A trial the ROM refuses costs one page.
- **The lockdown** sets `REMAPLK` (4.3). It locks no flash yet, so the application can write
  both copies in any boot: what `platform.md` 5.5 asks of the lockdown is to come, with the
  flash's access control, which works in blocks of 32 KiB.
- **Which copy runs, for the next stage:** NPX `REMAP`, as `preferred` above. Until the
  lockdown locks the other copy in a boot from bank 1, the application's update reads it
  before it begins (`boot.md` 2.1, Open (3)).
- **The record partition** is outside the remap, at one address whichever bank runs.
  PoEtato's is 16 KiB at 0x12_C000, the last two sectors of the 32 KiB block that holds the
  backup of the A/B state: four slots of a 4 KiB block. That block is the application's to
  write already, for the state, so the record opens no other block to it, and an update of
  pb writes nothing in bank 0. The sector between the state and the record is in no
  partition.
- **The step's time,** PoEtato board 1, 2026-11-28, copies of 99368 bytes: 428 ms when it
  writes the other copy. With nothing to write, 24.8 ms with the record partition erased
  and 27.1 ms with a record and its outcome in it; the jump is then at 57.3 ms, where pb
  in place without the copies had 28.4 ms. About 25 ms of it is the comparison, 8 MB/s
  through bio's reads of both copies (`boot.md` 2.1, Open (2)). The request's read before
  the load is 0.6 ms with the partition erased and 1.7 ms with a record and its outcome.
- **A host's write** pads the image's last 4 KiB block with zeros, so after it the other
  copy isn't erased up to that block's end. pb compares and hashes the image's length, and
  takes the copies for equal.
- **To verify on board 1:** whether bank 1's copy failing, with no version on either, is checked
  and counted at every boot (a refused start and the reset after it counted two, see 7); that a
  copy with its first 4 KiB block alone erased is no image, as one without its first sector
  (which booted bank 1 with nothing counted, 7).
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
sticky until a reset (SRM 24.6.1.5; `platform.md` 5.5, proposed in D-102), and the lockdown
fails when it doesn't read back set. **Not yet in the code (the MCX N port):** the flash's
access control, the debug access, and the CMPA and CFPA (`ffr_lock`, SRM 6.2.2.9). **Open:**
`ffr_lock` holds until a power-on or brown-out reset, not until the next reset, so a warm reset into
command mode couldn't revoke a key or configure (`platform.md` 4.4 has the lock until the next
reset).

## 5. Memory

`src/plat/mcxn/link.lds`: pb's code at `PB_ENTRY`, 0x1000_0000, with `PB_SIZE` of the flash; its
data in the SRAM, `PB_RAM_BASE` and `_SIZE`, the board's; the buffers (default 0x3000_0000, 96
KiB, `makefile.mk`) and the Firmware Handoff region in the SRAM too. No DRAM. The ROM's own RAM
while it runs is 0x2000_8000 to 0x2001_7FFF (RM Table 173); PoEtato's data starts after it.

The SRAM's end is the part's, by its RAM (`MCXN_RAM_512K` or `MCXN_RAM_352K`, the build's
`MCXN_SRAM_END`; RM Table 17). A part has its RAM in SYSCON `DEVICE_ID0`'s `RAM_SIZE` (RM
17.4.1.131; PoEtato board 1: 0x0550_008B, 512 KB and 2 MB of flash). The link refuses pb, buffers
or a region after the end.

| The part's RAM | Parts (flash)                  | The SRAM out of reset, from 0x3000_0000     |
| -------------- | ------------------------------ | ------------------------------------------- |
| 512 KB         | N247, N527, N537, N547, N947   | RAMA to RAMG, 384 KiB, to 0x3006_0000. RAMH |
|                | (2 MB)                         | (to 0x3006_7FFF) holds the ECC of RAMB and  |
|                |                                | RAMX, and an access to it is a bus fault    |
|                |                                | (RM Table 16, note 3; seen on board 1, a    |
|                |                                | PoEtato with the MCXN247, 2026-11-27)       |
| 352 KB         | N526, N536, N546, N946         | RAMA to RAME0, 224 KiB, to 0x3003_8000.     |
|                | (1 MB)                         | That ECC takes RAME1 (Table 17, note 3)     |

The ECC of RAMB and RAMX is on out of reset (SYSCON `ECC_ENABLE_CTRL` 0x3, RM 17.4.1.128) and pb
leaves it on. RAMX, 96 KiB at 0x1400_0000, isn't used.

**Not yet in the code (the MCX N port):** the 1 MB parts' flash. `MCXN_FLASH_SIZE` is 2 MiB and
`mcxn_flash_init()` registers that; where their second bank is, is to be read from the data
sheet. No board of this port is in the tree, so `check_link.py` has no case for `link.lds`; its
checks for a 352 KB part were tried by hand with PoEtato's board (section 7).

## 6. The image stage

`mcxn_image` (`MCXN_CREATE_IMAGE`): `pb_mcxn.bin`, `pb.bin` with the ROM's header (section 2),
for the internal flash's offset 0. Its input, set with `?=`: `MCXN_MKIMAGE`. A board signs it for
the ROM's secure boot with its own tool (PoEtato: `mksigned.sh`, SPSDK's `nxpimage`).

## 7. Verified

| What                                            | How                                                   |
| ----------------------------------------------- | ----------------------------------------------------- |
| pb in RAM, before D-101: the ROM starts the     | PoEtato board 1, 2026-11-27: SWD, PC at the stub's    |
| stub, the stub starts pb                        | reset handler after the ROM, pb at `plat_reset()`     |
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
| pb's two copies and the trial update (D-102 as  | PoEtato board 1, 2026-11-28, pb of the MCX N port's   |
| revised): the step writes the other copy at the | working tree signed by `mksigned.sh`, written at 0    |
| first boot, 99368 bytes, the rest of its room   | over SWD; both banks, the record partition, IFR0 and  |
| erased; the lockdown's `REMAPLK` (`REMAP`       | the RAM log read back over SWD (board 1's bring-up    |
| `0x00000001`); the other copy writable in       | record in PoEtato's repository). A copy's write 428   |
| command mode from bank 0 alone, an erase and    | ms; the step with nothing to write 25 to 27 ms, the   |
| `pb-stage` refused from bank 1; a write that    | jump at 57.3 ms. No CFPA page but for the refused     |
| isn't committed written back; a trial committed | trial: `ERR_AUTH_FAIL_COUNT` 17 to 19, two pages. The |
| in command mode (a wrong hash refused) starts   | first draft, with a stage partition, ran the same day |
| bank 1's copy once (`REMAP` `0x04040001`),      | before it                                             |
| which writes itself over bank 0 and records     |                                                       |
| "kept"; a reset boots bank 0, nothing written;  |                                                       |
| bank 0 without its header: bank 1 boots,        |                                                       |
| nothing counted, and writes it back, and a new  |                                                       |
| pb that waited there is kept; a copy that fails |                                                       |
| its signature: the ROM's ISP until a J-Link     |                                                       |
| reset, then bank 0 records `NOT_KEPT` (SW       |                                                       |
| reset, the ROM's word 19 for 17) and writes     |                                                       |
| itself back over bank 1                         |                                                       |
| pb in place: it boots the installed system;     | PoEtato board 1, 2026-11-28, signed, written at 0     |
| command mode over USB1; an erase of the slot's  | over SWD: the RAM log read at a breakpoint on the     |
| 110 sectors and an install into it, in the      | application's entry (28.4 ms to the jump; an install  |
| bank pb runs from; a write and an erase of      | 109 ms of erase and 1350 ms of write); `part erase`   |
| pb's own range refused, the flash unchanged     | and `part write` of PoEtato's `punchboot` partition   |
