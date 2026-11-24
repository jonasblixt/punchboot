# punchboot simple target test bench

Hardware tests of punchboot on microcontrollers, where the Linux test bench
(`../README.md`) doesn't apply (D-025). A small bare metal test application,
built for each board in the dev container, and a pytest runner on the host
that drives pb over USB and reads the console. No RTOS and no vendor SDK:
what is tested is what pb hands over, not someone's startup code.

| Board           | Status                                                             |
| --------------- | ------------------------------------------------------------------ |
| i.MX RT1060 EVK | all 7 tests passed 2026-11-15, pb at `b3901579`, the transfer list |
|                 | and the F-210 state (VTOR, CACR.FORCEWT) checked                   |

## What it tests

pb's side of the boot, on the board:

- pb verifies the signed boot image of System A or B, copies it to RAM and
  starts it (`src/boot/fh.c`).
- The handover is Arm's Firmware Handoff (`doc/architecture/boot.md` 5.4,
  `include/boot/pb_fh.h`), with AArch32's registers on ARMv7-M: r0 is 0, r1
  the signature and the convention's version (0x010fb10b), r2 0 (the
  board's pb names no device tree part) and r3 the transfer list, in the
  board's region. The list: its header (signature, version 2, the sizes,
  checksums on), the checksum (the used bytes sum to 0), and its one entry,
  pb's structure, with the booted system's name, the boot partition's UUID,
  the boot mode and pb's version.
- The state pb leaves: VTOR is the image's vector table, MSP its initial
  stack pointer, CONTROL and FAULTMASK 0, PRIMASK 1 and no interrupt
  enabled, SysTick off, nothing pending, the D-cache and the MPU off
  (`include/pb/arch.h`; pb runs with it on), CACR.FORCEWT clear (pb sets
  it while it runs), the watchdog running, the
  console usable. The I-cache is reported.
- A/B: the enabled system boots, the image marks itself verified in pb's
  boot state like pbstate does on Linux.
- Rollback: an update that never marks itself verified is booted for its
  boot attempts, then pb goes back to the verified system.
- The watchdog: an update that hangs is reset by the watchdog pb started,
  then rolled back.

## The application (`src/`, `board/<board>/`)

Every run prints one line per check on the console, `MCUTEST CHECK <name>
PASS|FAIL ...` (the checks of the registers and the transfer list are
`fh-*`), `MCUTEST VERSION` (pb's, from the list), then `MCUTEST SYSTEM`,
`MCUTEST STATE` (the boot state as pb left it) and `MCUTEST RESULT`. It is
built in four modes, one boot image each:

| Image               | Does                                                                               |
| ------------------- | ---------------------------------------------------------------------------------- |
| `app-good.bpak`     | marks the system verified, then resets into pb's command mode                      |
| `app-noverify.bpak` | doesn't mark it, resets: pb boots it again, a boot attempt                         |
| `app-hang.bpak`     | stops petting the watchdog                                                         |
| `app-boottime.bpak` | times the warm reset to its own entry 10 times (`APP_BOOT_RUNS`), then like `good` |

The reset into command mode is a request in a register that survives a warm
reset, which the board's pb checks in its early boot callback (the RT1060:
`PB_CM_REQUEST` in SRC_GPR5, `src/board/imxrt1060evk/board.c`). That is how
the runner gets the board back without a hand on it.

Per board: `board.mk` (CPU, interrupts, load address, the transfer list's
region as the board's pb has it), `link.ld` and `board.c` (console,
watchdog, writing the boot state, reset).

## Build

In the dev container, from the top of the punchboot tree:

```sh
scripts/pbdev run make -C testbench/simple                   # BOARD=imxrt1060evk
scripts/pbdev firmware imxrt1060evk                       # pb itself
scripts/pbdev run make BOARD=src/board/imxrt1060evk \
    KCONFIG_CONFIG=configs/imxrt1060evk_defconfig CROSS_COMPILE=arm-none-eabi- all
```

The images go to `build/<board>/app-<mode>.bpak`, signed with the test key
that is one of pb's development trust anchors (`scripts/mkimage`).

## Run

On the host, with the board in pb's command mode on USB and its console
connected, from a venv with this tree's `punchboot` package:

```sh
python3 -m venv .venv && .venv/bin/pip install -e ../.. pytest
.venv/bin/pytest tests                      # all, about a minute on the RT1060
.venv/bin/pytest tests -m "not slow"        # without the watchdog test
.venv/bin/pytest tests --board imxrt1060evk --device <uuid> --console /dev/ttyACM0
```

Every test starts and ends with pb in command mode. The tests write System A
and B and pb's boot state.

## i.MX RT1060 EVK

- pb in the QSPI NOR (`pb_flash.bin` to `BL`), its layout: `BL` 256 KiB,
  the two boot state copies (4 KiB each), System A at 512 KiB and System B,
  1 MiB each.
- The application runs from OCRAM2 at 0x20210000, between the ROM's data
  (0x20200000-0x20207fff, which its API still uses) and pb (0x20249000).
  The transfer list's region is the 4 KiB after the ROM's data, 0x20208000
  (`CONFIG_BOOT_FH_REGION_BASE` and `_SIZE`), which the application leaves
  alone.
- It writes the boot state with the ROM's FlexSPI NOR API (RM 9.13),
  configured with pb's own FCB.
- Console: the J-Link's serial port (LPUART1). The watchdog is WDOG1, 30 s
  (`CONFIG_WATCHDOG_TIMEOUT`; the WDOG runs it as 30.5 s).

## Boot time

`pytest tests -k boot_time -s` prints the time from a warm reset to the
image's entry, measured on the board by `app-boottime.bpak`: it stores a
clock that runs through the reset just before it resets, and reads it at its
entry (the RT1060: the SNVS SRTC, 32.768 kHz, 30.5 us; the words in DTCM).
pb's own steps come from `scripts/boot-time-image` with an image of the same
size (`-s 4K,8K`), which reads and verifies it without starting it.

i.MX RT1060 EVK (2026-11-08), the 5.2 KiB test application, pb at 600 MHz,
medians of 10 warm resets (`SYSRESETREQ`), spread one SRTC tick:

| Step                                                               |       ms |
| ------------------------------------------------------------------ | -------: |
| ROM (pb, 75 KiB, from the NOR) and pb up to its timer              |     12.7 |
| pb init: clocks, FlexSPI, NOR partitions, boot state               |      0.3 |
| Image header read                                                  |      0.3 |
| Signature: SHA-256 of the header, ECDSA P-256 (Mbed TLS, software) |     25.9 |
| Image read (14 MiB/s) and hash                                     |      0.9 |
| **Warm reset to the image's entry**                                | **40.1** |

The signature is two thirds of it. Bigger images add their read and hash:
59 ms to verify 200 KiB.

2026-11-16, pb at `25b44094`: 44.0 ms. Since F-457 pb raises VDD_SOC to
1.275 V for 600 MHz and waits for the DCDC: 1.6 ms of it. The build before
that and F-148 had 42.4 ms; the week's other 2.2 ms are F-458.

2026-11-16, pb at `59e4ed41`: 37.98 ms. Mbed TLS's curve and big number code is built at -O2
on a pb at -Os: the signature takes 22.6 ms instead of 26.6, for 4.4 KiB more of pb (F-458).
The same morning, without it and without the banner: 41.87 ms.

pb's information, read before the first candidate since 3.0.0 (the device's
identity, its life cycle, the keys' status: `collect_info()`, F-349), with
the board's early boot: 25 to 26 us (2026-11-15, the RT's pb of 2026-11-14,
five boots, pb's log from "Early boot" to "Load"). Inside the table's spread.

## Adding a board

1. pb: the board's handover is Firmware Handoff without a device tree part
   (`BOOT_HANDOVER_FH()`, the image in RAM) with its region in the
   defconfig, System A/B and the boot state, and the command mode request
   in its early boot callback.
2. `board/<board>/`: `board.mk` (with the region), `link.ld` (the RAM pb
   and the region don't use) and `board.c`.
3. `tests/mcu.py`: the board in `BOARDS`.
4. Run the tests, add the board to the table above.
