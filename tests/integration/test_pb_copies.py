"""pb's two copies and its trial update (boot.md 2.1, 2.2, D-102).

With --pb-copies the host board has, in the memory mapped flash, pb's
running copy, its other copy and the trial update's record partition.
pb-host's code is its binary; the copies are data, as the ROM sees them:
"HPB0", the length, and the last 32 bytes the SHA-256 of the rest, which the
tests' ROM checks.

The tests play the ROM (Rom): it boots bank 0's copy, or bank 1's when bank
0's fails its check, counting the failure in its word. For bank 1 it swaps
the two regions in the flash's file while pb-host runs, as the MCX N's remap
swaps them in the map, and tells pb-host with --pb-other. pb-host ends with
HOST_PB_START_EXIT when it has the ROM start the other copy, which the ROM
then boots for one boot. The record partition is outside what the ROM swaps.

A new pb is written into the other copy from command mode and committed
with pb-stage (new_pb). A system on the disk (A) is enabled, so that a boot
succeeds and its step runs.
"""

from __future__ import annotations

import contextlib
import hashlib
import os
import shutil
import struct
import uuid
from typing import TYPE_CHECKING

import punchboot
import pytest

from .conftest import _run_device
from .pbtest import DISK_UUID, SYSTEM_A_UUID, Device, device_reset, make_bpak

if TYPE_CHECKING:
    import pathlib
    from collections.abc import Iterator

COPY_OFFSET = 324 * 1024  # BOARD_PB_COPY_OFFSET
COPY_SIZE = 32 * 1024  # BOARD_PB_COPY_SIZE
OTHER_OFFSET = COPY_OFFSET + COPY_SIZE
UNIT = 512  # HOST_NOR_ERASE_SIZE
COPY_UUID = uuid.UUID("67ef8a26-152d-42a2-983d-af265145ec0e")
OTHER_UUID = uuid.UUID("2e1f4d09-c8ad-47bb-8317-69a39285fb9e")
RECORD_UUID = uuid.UUID("cb04d0b3-e36e-4267-98e2-c613c20f886e")
CUT_EXIT = 3  # HOST_NOR_CUT_EXIT
START_EXIT = 4  # HOST_PB_START_EXIT

# pb-stage-status' states and causes (boot.md 2.2)
NONE, REQUEST, STARTED, KEPT, FAILED = range(5)
CAUSE_IMAGE, CAUSE_START, CAUSE_NOT_KEPT = 1, 2, 3
REASON_POR = 1  # enum pb_boot_reason_kind: what the host reports


def make_pb(size: int = 20 * 1024) -> bytes:
    """Make a copy of pb as the tests' ROM boots it: header, bytes, SHA-256."""
    body = b"HPB0" + struct.pack("<I", size) + os.urandom(size - 8 - 32)
    return body + hashlib.sha256(body).digest()


def rom_valid(region: bytes) -> bool:
    """Check a copy as the tests' ROM does."""
    if region[:4] != b"HPB0":
        return False
    (length,) = struct.unpack("<I", region[4:8])
    if not 40 <= length <= COPY_SIZE:
        return False
    return hashlib.sha256(region[: length - 32]).digest() == region[length - 32 : length]


def has_header(region: bytes) -> bool:
    """Tell whether a copy has its header: without one the ROM counts nothing."""
    return region[:4] == b"HPB0"


class Rom:
    """The ROM's choice of the two copies, for pb-host."""

    def __init__(self, device: Device) -> None:
        """Play the ROM for 'device'."""
        self.device = device
        self.word = 0  # What the ROM counts: a copy that failed its check
        self.start_other = False  # plat_pb_copy_start(): the other bank, once

    def bank(self, n: int) -> bytes:
        """Bank n's copy, as it is in the flash with the remap off."""
        return self.device.read_nor(COPY_OFFSET if n == 0 else OTHER_OFFSET, COPY_SIZE)

    def _swap(self) -> None:
        a, b = self.bank(0), self.bank(1)
        self.device.write_nor(COPY_OFFSET, b)
        self.device.write_nor(OTHER_OFFSET, a)

    def choose(self) -> int | None:
        """Choose the bank the ROM boots now, counting a check that fails."""
        if self.start_other:
            self.start_other = False
            if rom_valid(self.bank(1)):
                return 1
            self.word += 1
        if rom_valid(self.bank(0)):
            return 0
        if has_header(self.bank(0)):
            self.word += 1
        if rom_valid(self.bank(1)):
            return 1
        return None

    @contextlib.contextmanager
    def _chosen(self, *args: str) -> Iterator[None]:
        """Set the device up for the copy the ROM chooses, for one run of pb-host."""
        n = self.choose()
        if n is None:
            msg = "The ROM finds no copy"
            raise RuntimeError(msg)
        dev = self.device
        dev.extra_args = ["--pb-copies", "--rom-word", str(self.word), *args]
        if n == 1:
            dev.extra_args.append("--pb-other")
            self._swap()
        try:
            yield
        finally:
            if n == 1:
                self._swap()

    def power_on(self, *args: str, command_mode: bool = False) -> int:
        """Boot what the ROM chooses; return pb-host's exit code."""
        dev = self.device
        with self._chosen(*args):
            if command_mode:
                dev.start(command_mode=True)
                with dev.session() as s:
                    device_reset(s)
            else:
                dev.start(command_mode=False)
            rc = dev.wait_exit()
        if rc == START_EXIT:
            self.start_other = True
        return rc

    @contextlib.contextmanager
    def command_mode(self) -> Iterator[punchboot.Session]:
        """Open a session in command mode of what the ROM chooses, then reset."""
        dev = self.device
        with self._chosen():
            dev.start(command_mode=True)
            try:
                with dev.session() as s:
                    yield s
            finally:
                dev.reset()

    def boot_from_command_mode(self) -> int:
        """Have a host boot system A from command mode; pb-host's exit code."""
        dev = self.device
        with self._chosen():
            dev.start(command_mode=True)
            with dev.session() as s:
                s.boot_partition(SYSTEM_A_UUID)
            return dev.wait_exit()

    def run(self, limit: int = 8) -> int:
        """Power on until a boot doesn't start the other copy; its exit code."""
        for _ in range(limit):
            rc = self.power_on()
            if rc != START_EXIT:
                return rc
        msg = "The boots don't settle"
        raise RuntimeError(msg)


@pytest.fixture
def copies(
    pb_host_binary: pathlib.Path, tmp_path: pathlib.Path, request: pytest.FixtureRequest
) -> Iterator[tuple[Device, Rom, bytes]]:
    """Start a device with pb in bank 0, the other copy erased, system A enabled."""
    dev = Device(pb_host_binary, tmp_path, nor=True)
    dev.extra_args = ["--pb-copies"]
    for d in _run_device(dev, request):
        with d.session() as s:
            s.part_table_install(DISK_UUID)
        d.reboot()
        img = make_bpak(tmp_path / "a.bpak", os.urandom(8 * 1024))
        with d.session() as s:
            s.part_write(img, SYSTEM_A_UUID)
            s.boot_set_boot_part(SYSTEM_A_UUID)
        d.reset()
        p = make_pb()
        d.write_nor(COPY_OFFSET, p + b"\xff" * (COPY_SIZE - len(p)))
        yield d, Rom(d), p


def copy_of(rom: Rom, n: int, pb: bytes) -> bool:
    """Bank n holds 'pb', the rest of its room erased."""
    return rom.bank(n) == pb + b"\xff" * (COPY_SIZE - len(pb))


def commit_request(pb: bytes, digest: bytes | None = None) -> bytes:
    """pb-stage's request: the length and the SHA-256."""
    return struct.pack("<I", len(pb)) + (digest or hashlib.sha256(pb).digest())


def new_pb(rom: Rom, pb: bytes, digest: bytes | None = None) -> None:
    """Write 'pb' as a host does: erase the record, erase and write the copy, commit."""
    image = rom.device.workdir / "new-pb.bin"
    image.write_bytes(pb)
    with rom.command_mode() as s:
        s.part_erase(RECORD_UUID)
        s.part_erase(OTHER_UUID)
        s.part_write(image, OTHER_UUID)
        s.command_run("pb-stage", commit_request(pb, digest))


def status(dev: Device, rom: Rom) -> tuple[int | bytes, ...]:
    """pb-stage-status: state, cause, reason kind, raw, ROM word, then the hash."""
    dev.extra_args = ["--pb-copies", "--rom-word", str(rom.word)]
    dev.start(command_mode=True)
    with dev.session() as s:
        r = s.command_run("pb-stage-status")
    dev.reset()
    assert len(r) == 52
    return (*struct.unpack("<5I", r[:20]), r[20:])


def test_the_step_writes_the_other_copy(copies: tuple[Device, Rom, bytes]) -> None:
    dev, rom, p = copies

    assert rom.power_on() == 0
    assert dev.boot_status == "A"
    assert copy_of(rom, 1, p)


def test_equal_copies_write_nothing(copies: tuple[Device, Rom, bytes]) -> None:
    dev, rom, _ = copies
    assert rom.power_on() == 0

    # No erase and no write: a cut at the flash's first operation never comes
    assert rom.power_on("--nor-cut", "1") == 0
    assert dev.boot_status == "A"


def test_a_boot_without_a_candidate_writes_nothing(copies: tuple[Device, Rom, bytes]) -> None:
    _, rom, _ = copies

    rom.power_on(command_mode=True)

    assert rom.bank(1) == b"\xff" * COPY_SIZE


def test_a_damaged_other_copy_is_written_again(copies: tuple[Device, Rom, bytes]) -> None:
    dev, rom, p = copies
    assert rom.power_on() == 0
    dev.write_nor(OTHER_OFFSET + 100, b"\x00")

    assert rom.power_on() == 0
    assert copy_of(rom, 1, p)


def test_a_damaged_preferred_copy_is_repaired_from_the_other(
    copies: tuple[Device, Rom, bytes],
) -> None:
    dev, rom, p = copies
    assert rom.power_on() == 0
    dev.write_nor(COPY_OFFSET + 100, b"\x00")

    # The ROM counts bank 0's failure and boots bank 1, whose step writes it back
    assert rom.power_on() == 0
    assert rom.word == 1
    assert copy_of(rom, 0, p)
    assert rom.power_on() == 0
    assert rom.word == 1


def test_no_host_writes_the_running_copy(copies: tuple[Device, Rom, bytes]) -> None:
    _, rom, _ = copies

    with rom.command_mode() as s, pytest.raises(punchboot.Error):
        s.part_erase(COPY_UUID)


def test_no_host_writes_the_other_copy_from_the_second_copy(
    copies: tuple[Device, Rom, bytes],
) -> None:
    dev, rom, p = copies
    assert rom.power_on() == 0
    dev.write_nor(COPY_OFFSET + 100, b"\x00")
    damaged = rom.bank(0)[: len(p)]

    # Bank 1 runs, and the other copy is the one the ROM prefers: a pb written
    # there would be its first choice with no trial (boot.md 2.2)
    with rom.command_mode() as s:
        with pytest.raises(punchboot.Error):
            s.part_erase(OTHER_UUID)
        # The commit too, of what the other copy holds
        with pytest.raises(punchboot.GenericError) as e:
            s.command_run("pb-stage", commit_request(damaged))
        assert not isinstance(e.value, punchboot.BadPayloadError)

    assert rom.word == 1
    assert status(dev, rom)[0] == NONE


def test_a_trial_keeps_the_new_pb(copies: tuple[Device, Rom, bytes]) -> None:
    dev, rom, p = copies
    assert rom.power_on() == 0
    n = make_pb(24 * 1024)
    new_pb(rom, n)
    assert status(dev, rom)[0] == REQUEST
    assert copy_of(rom, 1, n)

    # The request's boot writes "started" and nothing else
    assert rom.power_on() == START_EXIT
    assert copy_of(rom, 0, p)
    assert copy_of(rom, 1, n)
    assert rom.power_on() == 0  # N from bank 1, which writes itself over bank 0
    assert dev.boot_status == "A"

    assert copy_of(rom, 0, n)
    assert copy_of(rom, 1, n)
    st = status(dev, rom)
    assert st[0] == KEPT
    assert st[5] == hashlib.sha256(n).digest()
    assert rom.power_on("--nor-cut", "1") == 0  # Nothing is written
    assert rom.word == 0


def test_a_new_pb_that_never_boots_is_written_over(copies: tuple[Device, Rom, bytes]) -> None:
    dev, rom, p = copies
    assert rom.power_on() == 0
    n = make_pb()
    new_pb(rom, n)
    assert rom.power_on() == START_EXIT

    # N hangs, and the watchdog's reset is the ROM's choice again: bank 0
    rom.start_other = False
    assert rom.power_on() == 0

    assert copy_of(rom, 0, p)
    assert copy_of(rom, 1, p)
    state, cause, kind, _, word, _ = status(dev, rom)
    assert (state, cause, kind, word) == (FAILED, CAUSE_NOT_KEPT, REASON_POR, 0)


def test_a_new_pb_the_rom_refuses_fails_once(copies: tuple[Device, Rom, bytes]) -> None:
    dev, rom, p = copies
    assert rom.power_on() == 0
    n = bytearray(make_pb())
    n[200] ^= 0xFF  # It fails the ROM's check; the record's hash is of these bytes
    new_pb(rom, bytes(n))

    assert rom.run() == 0

    assert rom.word == 1
    assert copy_of(rom, 1, p)
    state, cause, _, _, word, _ = status(dev, rom)
    assert (state, cause, word) == (FAILED, CAUSE_NOT_KEPT, 1)
    # Once: the next boots start nothing
    assert rom.power_on() == 0
    assert rom.word == 1


def test_a_copy_changed_after_its_commit_is_never_started(
    copies: tuple[Device, Rom, bytes],
) -> None:
    dev, rom, p = copies
    assert rom.power_on() == 0
    new_pb(rom, make_pb())
    dev.write_nor(OTHER_OFFSET + 300, b"\x00")

    assert rom.power_on() == 0

    # Refused before the start, and the step wrote the old pb back
    assert copy_of(rom, 1, p)
    state, cause, _, _, _, _ = status(dev, rom)
    assert (state, cause) == (FAILED, CAUSE_IMAGE)


def test_pb_stage_refuses_another_hash(copies: tuple[Device, Rom, bytes]) -> None:
    dev, rom, p = copies
    n = make_pb()
    with pytest.raises(punchboot.BadPayloadError):
        new_pb(rom, n, digest=bytes(32))

    assert status(dev, rom)[0] == NONE
    # No record: the step takes the other copy for damaged
    assert rom.power_on() == 0
    assert copy_of(rom, 1, p)


def test_pb_stage_refuses_a_request_of_another_size(copies: tuple[Device, Rom, bytes]) -> None:
    _, rom, _ = copies

    with rom.command_mode() as s, pytest.raises(punchboot.ArgumentError):
        s.command_run("pb-stage", bytes(35))


def test_pb_stage_refuses_a_record_area_that_is_not_erased(
    copies: tuple[Device, Rom, bytes],
) -> None:
    dev, rom, _ = copies
    n = make_pb()
    new_pb(rom, n)

    # A second commit without a begin
    with rom.command_mode() as s, pytest.raises(punchboot.GenericError):
        s.command_run("pb-stage", commit_request(n))

    assert status(dev, rom)[0] == REQUEST


@pytest.mark.parametrize(
    "state", ["erased-in-part", "erased", "written-in-part", "written"], ids=lambda s: s
)
def test_a_write_that_stops_before_its_commit_is_written_back(
    copies: tuple[Device, Rom, bytes], state: str
) -> None:
    dev, rom, p = copies
    assert rom.power_on() == 0
    n = make_pb(24 * 1024)
    erased = b"\xff" * COPY_SIZE

    # The record partition is erased, as a begin leaves it; the other copy as
    # far as the writer came. A download doesn't span a boot (boot.md 2.2)
    if state == "erased-in-part":
        dev.write_nor(OTHER_OFFSET, erased[: 10 * UNIT])
    elif state == "erased":
        dev.write_nor(OTHER_OFFSET, erased)
    elif state == "written-in-part":
        dev.write_nor(OTHER_OFFSET, n[: 12 * 1024] + erased[12 * 1024 :])
    else:
        dev.write_nor(OTHER_OFFSET, n + erased[len(n) :])

    assert rom.power_on() == 0

    assert copy_of(rom, 0, p)
    assert copy_of(rom, 1, p)
    assert status(dev, rom)[0] == NONE
    assert rom.word == 0


def test_the_step_leaves_a_request_that_waits(copies: tuple[Device, Rom, bytes]) -> None:
    dev, rom, p = copies
    assert rom.power_on() == 0
    n = make_pb()
    new_pb(rom, n)

    # A boot that command mode started takes no request, and its step runs
    assert rom.boot_from_command_mode() == 0
    assert dev.boot_status == "A"
    assert copy_of(rom, 0, p)
    assert copy_of(rom, 1, n)
    assert status(dev, rom)[0] == REQUEST

    # The next boot starts the trial
    assert rom.power_on() == START_EXIT
    assert rom.run() == 0
    assert copy_of(rom, 0, n)
    assert status(dev, rom)[0] == KEPT


def test_a_new_pb_the_rom_falls_back_to_is_kept(copies: tuple[Device, Rom, bytes]) -> None:
    dev, rom, _ = copies
    assert rom.power_on() == 0
    n = make_pb()
    new_pb(rom, n)
    dev.write_nor(COPY_OFFSET + 100, b"\x00")

    # The preferred copy is lost while the request waits: the ROM boots the
    # new pb with no trial, and its step keeps it without "started"
    assert rom.power_on() == 0
    assert dev.boot_status == "A"
    assert rom.word == 1
    assert copy_of(rom, 0, n)
    assert copy_of(rom, 1, n)
    assert status(dev, rom)[0] == KEPT

    assert rom.power_on("--nor-cut", "1") == 0
    assert rom.word == 1


def test_a_request_for_another_image_fails_after_the_repair(
    copies: tuple[Device, Rom, bytes],
) -> None:
    dev, rom, _ = copies
    assert rom.power_on() == 0
    new_pb(rom, make_pb())
    # The second copy is another pb than the record's, and the preferred one
    # is lost
    x = make_pb(16 * 1024)
    dev.write_nor(OTHER_OFFSET, x + b"\xff" * (COPY_SIZE - len(x)))
    dev.write_nor(COPY_OFFSET + 100, b"\x00")

    # Bank 1 runs: the request waits, the step repairs bank 0
    assert rom.power_on() == 0
    assert copy_of(rom, 0, x)
    assert status(dev, rom)[0] == REQUEST

    # From bank 0 the request is taken, and its image isn't the record's
    assert rom.power_on() == 0
    assert copy_of(rom, 0, x)
    assert copy_of(rom, 1, x)
    state, cause, _, _, _, _ = status(dev, rom)
    assert (state, cause) == (FAILED, CAUSE_IMAGE)


def test_the_same_pb_written_again_is_kept_with_no_trial(
    copies: tuple[Device, Rom, bytes],
) -> None:
    dev, rom, p = copies
    assert rom.power_on() == 0
    new_pb(rom, p)

    # The running copy is the record's image already
    assert rom.power_on() == 0
    assert copy_of(rom, 0, p)
    assert copy_of(rom, 1, p)
    assert status(dev, rom)[0] == KEPT


def test_a_start_the_platform_refuses_is_recorded(copies: tuple[Device, Rom, bytes]) -> None:
    dev, rom, p = copies
    assert rom.power_on() == 0
    new_pb(rom, make_pb())

    assert rom.power_on("--pb-not-configured") == 0

    # The step wrote the old pb back over the new one
    assert copy_of(rom, 1, p)
    state, cause, _, _, _, _ = status(dev, rom)
    assert (state, cause) == (FAILED, CAUSE_START)


def cut_comes(rom: Rom, phase: int, cut: int) -> bool:
    """Power on to the trial's 'phase', that boot with a power cut.

    Phase 0 is the request's boot, 1 the new pb's; the cut is at the flash's
    'cut':th operation. False when the boot ended before it: every operation
    was cut once.
    """
    if phase == 1:
        assert rom.power_on() == START_EXIT
    return rom.power_on("--nor-cut", str(cut)) == CUT_EXIT


@pytest.mark.parametrize("phase", [0, 1], ids=["request", "new-pb"])
def test_a_power_cut_in_the_trial_ends_with_the_new_pb(
    copies: tuple[Device, Rom, bytes], pb_host_binary: pathlib.Path, phase: int
) -> None:
    dev, rom, p = copies
    assert rom.power_on() == 0
    n = make_pb(24 * 1024)
    new_pb(rom, n)
    files = ("disk.img", "fuses.img", "nor.img")
    # The request's boot writes "started" alone; the new pb's erases a copy's
    # room at least
    least = (1, COPY_SIZE // UNIT)[phase]

    for cut in range(1, 400):
        work = dev.workdir / f"cut{phase}-{cut}"
        work.mkdir()
        for name in files:
            shutil.copy(dev.workdir / name, work / name)
        d = Device(pb_host_binary, work, nor=True)
        r = Rom(d)
        try:
            if not cut_comes(r, phase, cut):
                # Every operation was cut once
                assert cut > least, cut
                return

            assert r.run() == 0, cut
            if phase == 1 and cut == 1:
                # Before the new pb's first erase: the old pb in bank 0, which
                # the ROM boots, writes itself back (boot.md 2.2, the table)
                assert copy_of(r, 0, p), cut
                assert copy_of(r, 1, p), cut
                assert status(d, r)[:2] == (FAILED, CAUSE_NOT_KEPT), cut
            else:
                assert copy_of(r, 0, n), cut
                assert copy_of(r, 1, n), cut
                assert status(d, r)[0] == KEPT, cut
            assert r.word == 0, cut
        finally:
            d.close()
        assert not d.problems, d.problems
        shutil.rmtree(work)
    pytest.fail("More operations than the test tries")
