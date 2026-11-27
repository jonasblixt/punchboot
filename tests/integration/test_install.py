"""The installed source (boot.md 4.5, board.md 2.10, D-100).

With --install the host board installs systems A and B, on the disk, into
the memory mapped flash's "NOR Not bootable": the execution slot, booted in
place and never bootable. An image of A or B is linked for the slot. A boot
verifies the candidate on the disk, erases the whole slot from its end, writes
the parts, writes the header last and verifies the slot in place; a slot that
holds the candidate already is only verified.

--nor-cut n cuts the power at the flash's n:th erase or write: pb-host ends
there with HOST_NOR_CUT_EXIT, the flash as far as it got. The host's flash
erases a 512-byte block at a time (HOST_NOR_ERASE_SIZE), so a slot of 64 KiB
is 128 erases, the header's 8 first; then an image of two chunks is the
writes 129 and 130 and the header 131. An attempt that writes nothing
survives --nor-cut 1.
"""

from __future__ import annotations

import os
from typing import TYPE_CHECKING

import punchboot
import pytest

from .conftest import _run_device
from .pbtest import (
    BPAK_HEADER_SIZE,
    DISK_UUID,
    NOR_BASE,
    NOR_LOADED_OFFSET,
    NOR_LOADED_SIZE,
    NOR_NOT_BOOTABLE_UUID,
    SYSTEM_A_UUID,
    SYSTEM_B_UUID,
    SYSTEM_SIZE,
    Device,
    make_bpak,
)
from .test_boot import boot_partition

if TYPE_CHECKING:
    import pathlib
    import uuid
    from collections.abc import Iterator

SLOT_OFFSET = NOR_LOADED_OFFSET + NOR_LOADED_SIZE
SLOT_SIZE = 64 * 1024
SLOT_ADDR = NOR_BASE + SLOT_OFFSET
SLOT_ROOM = SLOT_SIZE - BPAK_HEADER_SIZE
ERASE_UNIT = 512  # HOST_NOR_ERASE_SIZE
HEADER_UNITS = BPAK_HEADER_SIZE // ERASE_UNIT
CHUNK = 8 * 1024  # CONFIG_BOOT_INSTALL_CHUNK_kB
ERASE_OPS = SLOT_SIZE // ERASE_UNIT
NOR_CUT_EXIT = 3  # HOST_NOR_CUT_EXIT
PAYLOAD_SIZE = 2 * CHUNK


@pytest.fixture
def install_device(
    pb_host_binary: pathlib.Path, tmp_path: pathlib.Path, request: pytest.FixtureRequest
) -> Iterator[Device]:
    """Start a device with the flash, its systems installed into the slot (--install)."""
    dev = Device(pb_host_binary, tmp_path, nor=True)
    dev.extra_args = ["--install"]
    for d in _run_device(dev, request):
        with d.session() as s:
            s.part_table_install(DISK_UUID)
        d.reboot()
        yield d


def slot(device: Device) -> bytes:
    """Read the execution slot as it is on the flash."""
    assert device.nor is not None
    with device.nor.open("rb") as f:
        f.seek(SLOT_OFFSET)
        return f.read(SLOT_SIZE)


def damage_slot(device: Device, offset: int) -> None:
    """Flip a byte of the slot on the flash, as a fault would."""
    assert device.nor is not None
    with device.nor.open("r+b") as f:
        f.seek(SLOT_OFFSET + offset)
        byte = f.read(1)[0]
        f.seek(SLOT_OFFSET + offset)
        f.write(bytes([byte ^ 0xFF]))


def system(tmp_path: pathlib.Path, name: str, size: int = PAYLOAD_SIZE, **kwargs: object) -> tuple:
    """Make a signed image linked for the slot; return it and its payload."""
    payload = os.urandom(size)
    img = make_bpak(tmp_path / f"{name}.bpak", payload, load_addr=SLOT_ADDR, **kwargs)  # type: ignore[arg-type]
    return img, payload


def assert_installed(device: Device, img: pathlib.Path, payload: bytes) -> None:
    """Check that the slot holds the image: its payload first, its header last."""
    s = slot(device)
    assert s[: len(payload)] == payload
    assert s[SLOT_ROOM:] == img.read_bytes()[:BPAK_HEADER_SIZE]


def activate(device: Device, img: pathlib.Path, part: uuid.UUID) -> None:
    """Write 'img' to the system 'part', activate it and reset."""
    if not device.running:
        device.start(command_mode=True)
    with device.session() as s:
        s.part_write(img, part)
        s.boot_set_boot_part(part)
    device.reset()


def boot_with_cut(device: Device, cut: int) -> int:
    """Power on without command mode, the power cut at the flash's 'cut':th operation."""
    device.extra_args = ["--install", "--nor-cut", str(cut)]
    try:
        device.start(command_mode=False)
        return device.wait_exit()
    finally:
        device.extra_args = ["--install"]


def install_a(device: Device, tmp_path: pathlib.Path) -> tuple:
    img, payload = system(tmp_path, "a")
    activate(device, img, SYSTEM_A_UUID)
    assert device.boot() == "A"
    assert_installed(device, img, payload)
    return img, payload


def test_a_system_is_installed_and_boots(install_device: Device, tmp_path: pathlib.Path) -> None:
    install_a(install_device, tmp_path)


def test_installed_system_boots_without_a_write(
    install_device: Device, tmp_path: pathlib.Path
) -> None:
    img, payload = install_a(install_device, tmp_path)

    # Any erase or write would cut the power
    assert boot_with_cut(install_device, 1) == 0
    assert install_device.boot_status == "A"
    assert_installed(install_device, img, payload)


def test_switch_installs_the_other_system_over_the_whole_slot(
    install_device: Device, tmp_path: pathlib.Path
) -> None:
    install_a(install_device, tmp_path)
    img_b, payload_b = system(tmp_path, "b", size=CHUNK // 2)

    activate(install_device, img_b, SYSTEM_B_UUID)
    assert install_device.boot() == "B"
    assert_installed(install_device, img_b, payload_b)

    # What A had past B's end is erased: nothing of it stays beside B. B's
    # last block is padded with 0xff too
    assert slot(install_device)[len(payload_b) : SLOT_ROOM] == b"\xff" * (
        SLOT_ROOM - len(payload_b)
    )


def test_image_that_fills_the_slot_installs_from_a_larger_partition(
    install_device: Device, tmp_path: pathlib.Path
) -> None:
    # The system's partition is larger than the slot: what has to fit is the
    # image (no size rule, D-100)
    assert SYSTEM_SIZE > SLOT_SIZE
    img, payload = system(tmp_path, "full", size=SLOT_ROOM)

    activate(install_device, img, SYSTEM_A_UUID)
    assert install_device.boot() == "A"
    assert_installed(install_device, img, payload)


def test_bad_image_on_the_source_leaves_the_installed_one(
    install_device: Device, tmp_path: pathlib.Path
) -> None:
    _, payload_a = install_a(install_device, tmp_path)
    img_b, _ = system(tmp_path, "b")
    data = bytearray(img_b.read_bytes())
    data[BPAK_HEADER_SIZE + 100] ^= 0xFF
    img_b.write_bytes(bytes(data))
    before = slot(install_device)

    activate(install_device, img_b, SYSTEM_B_UUID)
    # Refused on the source, before anything is written: no power cut, and
    # with A not confirmed since the activation there is no other candidate
    install_device.extra_args = ["--install", "--nor-cut", "1"]
    install_device.start(command_mode=False)
    install_device.wait_command_mode()
    install_device.extra_args = ["--install"]

    assert install_device.boot_status is None
    assert slot(install_device) == before
    assert slot(install_device)[: len(payload_a)] == payload_a


@pytest.mark.parametrize(
    ("load_addr", "size"),
    [
        pytest.param(0x49000000, PAYLOAD_SIZE, id="linked-for-ram"),
        pytest.param(SLOT_ADDR + 256, PAYLOAD_SIZE, id="off-a-block"),
        pytest.param(SLOT_ADDR, SLOT_ROOM + 512, id="into-the-header"),
    ],
)
def test_image_that_doesnt_fit_the_slot_is_refused_before_a_write(
    install_device: Device, tmp_path: pathlib.Path, load_addr: int, size: int
) -> None:
    before = slot(install_device)
    img = make_bpak(tmp_path / "bad.bpak", os.urandom(size), load_addr=load_addr)

    activate(install_device, img, SYSTEM_A_UUID)
    install_device.extra_args = ["--install", "--nor-cut", "1"]
    install_device.start(command_mode=False)
    install_device.wait_command_mode()
    install_device.extra_args = ["--install"]

    assert install_device.boot_status is None
    assert slot(install_device) == before


@pytest.mark.parametrize(
    "offset",
    [pytest.param(100, id="payload"), pytest.param(SLOT_ROOM + 200, id="header")],
)
def test_damaged_slot_is_installed_again(
    install_device: Device, tmp_path: pathlib.Path, offset: int
) -> None:
    img, payload = install_a(install_device, tmp_path)
    damage_slot(install_device, offset)

    assert install_device.boot() == "A"
    assert_installed(install_device, img, payload)


@pytest.mark.parametrize(
    "cut",
    [
        pytest.param(1, id="before-the-erase"),
        pytest.param(2, id="in-the-headers-units"),
        pytest.param(HEADER_UNITS + 1, id="after-the-headers-units"),
        pytest.param(ERASE_OPS, id="in-the-erase"),
        pytest.param(ERASE_OPS + 1, id="after-the-erase"),
        pytest.param(ERASE_OPS + 2, id="after-a-chunk"),
        pytest.param(ERASE_OPS + 3, id="before-the-header"),
    ],
)
def test_power_cut_during_an_install_installs_again(
    install_device: Device, tmp_path: pathlib.Path, cut: int
) -> None:
    _, payload_a = install_a(install_device, tmp_path)
    img_b, payload_b = system(tmp_path, "b")
    activate(install_device, img_b, SYSTEM_B_UUID)

    assert boot_with_cut(install_device, cut) == NOR_CUT_EXIT
    after = slot(install_device)
    if cut == 1:
        # Nothing was erased: the slot is A's, which B's header doesn't match
        assert after[: len(payload_a)] == payload_a
    elif cut <= HEADER_UNITS + 1:
        # The header's units go first, on their own: what of them is erased
        # is its start, which a header can't do without. Nothing else is
        erased = (cut - 1) * ERASE_UNIT
        assert after[SLOT_ROOM : SLOT_ROOM + erased] == b"\xff" * erased
        assert after[: len(payload_a)] == payload_a
    else:
        assert after[SLOT_ROOM:] == b"\xff" * BPAK_HEADER_SIZE

    assert install_device.boot() == "B"
    assert_installed(install_device, img_b, payload_b)


def test_boot_part_of_an_installed_system_installs_it(
    install_device: Device, tmp_path: pathlib.Path
) -> None:
    img, payload = system(tmp_path, "a")

    with install_device.session() as s:
        s.part_write(img, SYSTEM_A_UUID)

    assert boot_partition(install_device, SYSTEM_A_UUID) == "A"
    assert_installed(install_device, img, payload)


def test_the_slot_is_never_booted_by_name(install_device: Device, tmp_path: pathlib.Path) -> None:
    install_a(install_device, tmp_path)
    install_device.start(command_mode=True)

    with install_device.session() as s, pytest.raises(punchboot.Error):
        s.boot_partition(NOR_NOT_BOOTABLE_UUID)

    assert install_device.running


def test_install_without_its_slot_is_a_board_data_failure(
    pb_host_binary: pathlib.Path, tmp_path: pathlib.Path, request: pytest.FixtureRequest
) -> None:
    # Without --nor the slot doesn't exist: the board's data fails its check
    # (board.md 3), and nothing boots from the storage
    dev = Device(pb_host_binary, tmp_path)
    dev.extra_args = ["--install"]
    for d in _run_device(dev, request):
        with d.session() as s:
            s.part_table_install(DISK_UUID)
        d.reboot()
        img = make_bpak(tmp_path / "a.bpak", os.urandom(PAYLOAD_SIZE))
        activate(d, img, SYSTEM_A_UUID)
        d.start(command_mode=False)
        d.wait_command_mode()
        assert d.boot_status is None
        assert "the execution slot isn't booted in place" in d.log.read_text()
