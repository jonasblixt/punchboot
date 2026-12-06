"""The host's side of a partition erase (command-mode.md 5.3, D-107).

PART_ERASE_BLOCKS carries a first block counted from the partition's first,
in 64 bits, and a count. The device erases what it has time for and answers
how many blocks that was, and the host asks again from there until the
partition is erased. The host knows nothing of the medium, and never sends
the retired PART_ERASE. A scripted device answers, see scripted.py.
"""

from __future__ import annotations

import ctypes

import punchboot
import pytest
from punchboot import wire
from punchboot.wire import Command, Result

from .pbtest import SYSTEM_A_UUID
from .scripted import ScriptedDevice, result

COUNT_MAX = 0xFFFFFFFF


class ErasingDevice(ScriptedDevice):
    """A device whose one partition, System A, has the blocks 'first' to 'last'.

    It answers each erase with the next of 'answers', a count or a result
    frame, and then with 'unit' blocks or what is left, as a device does
    whose time is up after that many.
    """

    def __init__(
        self, first: int, last: int, answers: list[int | bytes] | None = None, unit: int = 64
    ) -> None:
        """Answer the partition table with the one partition."""
        super().__init__()
        self.answers = list(answers or [])
        self.unit = unit
        entry = wire.pb_result_part_table_entry(
            uuid=(ctypes.c_uint8 * 16)(*SYSTEM_A_UUID.bytes),
            description=b"System A",
            first_block=first,
            last_block=last,
            block_size=512,
            flags=0,
        )
        self.on(
            Command.PB_CMD_PART_TBL_READ,
            result(response=wire.pb_result_part_table_read(no_of_entries=1)),
            entry.pack(),
        )

    def write(self, data: bytes) -> None:
        """Take a command, and queue the answer to an erase."""
        super().write(data)
        if not self.commands or self.commands[-1][0] != Command.PB_CMD_PART_ERASE_BLOCKS:
            return
        if len(data) != wire.pb_command.sizeof():
            return
        request = wire.pb_command_part_erase_blocks.unpack(self.commands[-1][1])
        answer = self.answers.pop(0) if self.answers else min(self.unit, request.block_count)
        if isinstance(answer, int):
            answer = result(response=wire.pb_result_part_erase_blocks(block_count=answer))
        self.queue.append(answer)

    def erases(self) -> list[tuple[int, int]]:
        """Return the first block and the count of each erase the host sent."""
        requests = [
            wire.pb_command_part_erase_blocks.unpack(request)
            for cmd, request in self.commands
            if cmd == Command.PB_CMD_PART_ERASE_BLOCKS
        ]
        for request in requests:
            assert bytes(request.uuid) == SYSTEM_A_UUID.bytes
            assert bytes(request.rz) == bytes(4)
        return [(request.first_block, request.block_count) for request in requests]


def test_the_host_asks_again_from_where_the_device_stopped() -> None:
    # 237 blocks from block 100 of the device: the first block the host
    # sends is counted from the partition's first, whatever that is
    dev = ErasingDevice(100, 100 + 237 - 1, answers=[64, 1, 100])
    s = punchboot.Session(transport=dev)

    s.part_erase(SYSTEM_A_UUID)
    assert dev.erases() == [(0, 237), (64, 173), (65, 172), (165, 72), (229, 8)]
    # The retired command is never sent
    assert Command.PB_CMD_PART_ERASE not in dev.sent()


def test_a_device_that_erases_it_all_is_asked_once() -> None:
    dev = ErasingDevice(0, 999, unit=1000)
    s = punchboot.Session(transport=dev)

    s.part_erase(SYSTEM_A_UUID)
    assert dev.erases() == [(0, 1000)]


def test_the_progress_is_the_devices() -> None:
    dev = ErasingDevice(8, 8 + 100 - 1, answers=[30, 30])
    s = punchboot.Session(transport=dev)
    progress: list[tuple[int, int]] = []

    s.part_erase(SYSTEM_A_UUID, lambda total, left: progress.append((total, left)))
    assert progress == [(100, 100), (100, 70), (100, 40), (100, 0)]


@pytest.mark.parametrize(("first", "last"), [(100, 98), (100, 0), (COUNT_MAX, 0)])
def test_a_partition_that_ends_before_it_starts_is_refused(first: int, last: int) -> None:
    # F-421: the count went negative and the erases never ended
    dev = ErasingDevice(first, last)
    s = punchboot.Session(transport=dev)

    with pytest.raises(punchboot.ArgumentError):
        s.part_erase(SYSTEM_A_UUID)
    assert not dev.erases()


def test_a_partition_of_no_blocks_sends_no_erase() -> None:
    # Its last block one below its first: nothing to erase, as it was
    dev = ErasingDevice(100, 99)
    s = punchboot.Session(transport=dev)

    s.part_erase(SYSTEM_A_UUID)
    assert not dev.erases()


def test_a_partition_past_2_32_blocks() -> None:
    # The first block is 64 bits and the count 32: a partition of more
    # blocks than a count carries is asked for a count's worth at a time.
    # F-401: the old command carried the device's block in 32 bits
    blocks = COUNT_MAX + 1 + 10
    dev = ErasingDevice(COUNT_MAX - 5, COUNT_MAX - 5 + blocks - 1, unit=COUNT_MAX)
    s = punchboot.Session(transport=dev)

    s.part_erase(SYSTEM_A_UUID)
    assert dev.erases() == [(0, COUNT_MAX), (COUNT_MAX, 11)]


@pytest.mark.parametrize("answer", [0, 101])
def test_a_count_that_cant_be_is_an_error(answer: int) -> None:
    # OK and no blocks would never end; more blocks than were asked for
    # would count blocks that weren't erased
    dev = ErasingDevice(0, 99, answers=[answer])
    s = punchboot.Session(transport=dev)

    with pytest.raises(punchboot.GenericError):
        s.part_erase(SYSTEM_A_UUID)
    assert dev.erases() == [(0, 100)]


def test_a_device_older_than_the_command() -> None:
    # A released device has PART_ERASE only: the new command is one it
    # doesn't define. Not supported, and the old command isn't tried
    dev = ErasingDevice(0, 99, answers=[result(code=-Result.PB_RESULT_INVALID_COMMAND)])
    s = punchboot.Session(transport=dev)

    with pytest.raises(punchboot.NotSupportedError):
        s.part_erase(SYSTEM_A_UUID)
    assert dev.erases() == [(0, 100)]
    assert Command.PB_CMD_PART_ERASE not in dev.sent()


@pytest.mark.parametrize(
    ("code", "error"),
    [
        (Result.PB_RESULT_NOT_SUPPORTED, punchboot.NotSupportedError),
        (Result.PB_RESULT_IO_ERROR, punchboot.IOError),
        (Result.PB_RESULT_INVALID_ARGUMENT, punchboot.ArgumentError),
        (Result.PB_RESULT_TIMEOUT, punchboot.TimeoutError),
    ],
)
def test_an_erase_that_fails_stops(code: Result, error: type[punchboot.Error]) -> None:
    dev = ErasingDevice(0, 99, answers=[10, result(code=-code)])
    s = punchboot.Session(transport=dev)

    with pytest.raises(error):
        s.part_erase(SYSTEM_A_UUID)
    assert dev.erases() == [(0, 100), (10, 90)]


def test_an_unknown_partition_sends_no_erase() -> None:
    dev = ErasingDevice(0, 99)
    s = punchboot.Session(transport=dev)

    with pytest.raises(punchboot.NotFoundError):
        s.part_erase("8ff2ad4c-b4a6-4f17-9d6a-0d1c8bd05b10")
    assert not dev.erases()
