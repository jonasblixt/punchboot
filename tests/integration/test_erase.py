"""A medium that is erased, through the host (bio.md 3.3, command-mode.md 5.3, D-107).

The host board's memory mapped flash (pb-host --nor) only clears bits when it
is written, as a NOR does, and has an erase.
"""

from __future__ import annotations

import ctypes
import os
from typing import TYPE_CHECKING

import punchboot
import pytest
from punchboot import wire
from punchboot.wire import Command

from .pbtest import (
    BLOCK_SIZE,
    NOR_IN_PLACE_OFFSET,
    NOR_IN_PLACE_SIZE,
    NOR_IN_PLACE_UUID,
    NOR_LOADED_OFFSET,
    NOR_LOADED_SIZE,
    NOR_LOADED_UUID,
    NOR_UUID,
    SYSTEM_A_UUID,
)

if TYPE_CHECKING:
    import pathlib

    from .pbtest import Device


def test_the_flash_says_that_it_is_erased(nor_device: Device) -> None:
    with nor_device.session() as s:
        parts = {p.uuid: p for p in s.part_get_partitions()}

    assert parts[NOR_UUID].erase_before_write
    assert parts[NOR_LOADED_UUID].erase_before_write
    assert not parts[SYSTEM_A_UUID].erase_before_write


def test_a_write_stores_its_bytes_over_what_was_there(
    nor_device: Device, tmp_path: pathlib.Path
) -> None:
    # No erase by the host: the device erases the blocks it writes, the last
    # one whole, and none after them
    first = os.urandom(8 * 1024 + 100)
    second = os.urandom(5 * 1024 + 7)
    (tmp_path / "first").write_bytes(first)
    (tmp_path / "second").write_bytes(second)

    with nor_device.session() as s:
        s.part_write(tmp_path / "first", NOR_LOADED_UUID)
        s.part_verify(tmp_path / "first", NOR_LOADED_UUID)
        s.part_write(tmp_path / "second", NOR_LOADED_UUID)
        s.part_verify(tmp_path / "second", NOR_LOADED_UUID)

    assert nor_device.read_nor(NOR_LOADED_OFFSET, len(second)) == second
    end = -(-len(second) // BLOCK_SIZE) * BLOCK_SIZE
    assert nor_device.read_nor(NOR_LOADED_OFFSET + len(second), end - len(second)) == bytes(
        end - len(second)
    )
    assert nor_device.read_nor(NOR_LOADED_OFFSET + end, len(first) - end) == first[end:]


def _fill(device: Device, tmp_path: pathlib.Path) -> tuple[bytes, bytes]:
    """Fill "NOR In place" and "NOR Loaded", which follows it, and return what they hold."""
    in_place = os.urandom(NOR_IN_PLACE_SIZE)
    loaded = os.urandom(NOR_LOADED_SIZE)
    (tmp_path / "in-place").write_bytes(in_place)
    (tmp_path / "loaded").write_bytes(loaded)
    with device.session() as s:
        s.part_write(tmp_path / "in-place", NOR_IN_PLACE_UUID)
        s.part_write(tmp_path / "loaded", NOR_LOADED_UUID)
    return in_place, loaded


def test_erase_a_partition(nor_device: Device, tmp_path: pathlib.Path) -> None:
    # The partition's blocks and no others. The host knows nothing of the
    # flash's erase units: the device erases and says how far it came
    in_place, loaded = _fill(nor_device, tmp_path)
    blocks = NOR_IN_PLACE_SIZE // BLOCK_SIZE
    progress: list[tuple[int, int]] = []

    with nor_device.session() as s:
        s.part_erase(NOR_IN_PLACE_UUID, lambda total, left: progress.append((total, left)))

    assert nor_device.read_nor(NOR_IN_PLACE_OFFSET, NOR_IN_PLACE_SIZE) == b"\xff" * len(in_place)
    assert nor_device.read_nor(NOR_LOADED_OFFSET, NOR_LOADED_SIZE) == loaded
    assert progress[0] == (blocks, blocks)
    assert progress[-1] == (blocks, 0)
    assert [left for _, left in progress] == sorted({left for _, left in progress}, reverse=True)


def test_erase_and_then_write(nor_device: Device, tmp_path: pathlib.Path) -> None:
    # As the users of released hosts did: the bytes are written all the same
    _, loaded = _fill(nor_device, tmp_path)

    with nor_device.session() as s:
        s.part_erase(NOR_LOADED_UUID)
        s.part_write(tmp_path / "loaded", NOR_LOADED_UUID)
        s.part_verify(tmp_path / "loaded", NOR_LOADED_UUID)

    assert nor_device.read_nor(NOR_LOADED_OFFSET, NOR_LOADED_SIZE) == loaded


def test_the_flashs_device_is_not_erased(nor_device: Device, tmp_path: pathlib.Path) -> None:
    # The device a partition table is on isn't writable (command-mode.md 5.3)
    in_place, _ = _fill(nor_device, tmp_path)

    with nor_device.session() as s, pytest.raises(punchboot.IOError):
        s.part_erase(NOR_UUID)

    assert nor_device.read_nor(NOR_IN_PLACE_OFFSET, NOR_IN_PLACE_SIZE) == in_place


def test_the_retired_erase_command(nor_device: Device, tmp_path: pathlib.Path) -> None:
    # PART_ERASE, as released hosts send it: not supported, and nothing is
    # erased (command-mode.md 5.8)
    _, loaded = _fill(nor_device, tmp_path)
    request = wire.pb_command_erase_part(
        uuid=(ctypes.c_uint8 * 16)(*NOR_LOADED_UUID.bytes),
        start_lba=NOR_LOADED_OFFSET // BLOCK_SIZE,
        block_count=64,
    )

    with nor_device.session() as s, pytest.raises(punchboot.NotSupportedError):
        s._command(Command.PB_CMD_PART_ERASE, request)  # noqa: SLF001

    assert nor_device.read_nor(NOR_LOADED_OFFSET, NOR_LOADED_SIZE) == loaded
