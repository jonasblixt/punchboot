"""A medium that is erased, through the host (bio.md 3.3, command-mode.md 5.3, D-107).

The host board's memory mapped flash (pb-host --nor) only clears bits when it
is written, as a NOR does, and has an erase.
"""

from __future__ import annotations

import os
from typing import TYPE_CHECKING

from .pbtest import (
    BLOCK_SIZE,
    NOR_LOADED_OFFSET,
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
