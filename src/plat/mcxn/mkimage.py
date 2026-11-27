#!/usr/bin/env python3
#
# Punch BOOT
#
# Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
#
# SPDX-License-Identifier: BSD-3-Clause
#
"""pb_mcxn.bin: the MCX N's load stub, then pb.bin (plat-mcxn.md).

The stub (stub.S) is padded to --stub-size, and pb.bin to a multiple of 4,
the stub's copy step. The ROM's image header is in the stub's vector table's
reserved words (MCX N RM Rev. 7, Table 228): the image length at 0x20, which
must be the output's, a plain image (type 0) at 0x24, 0 at 0x28 and an
execution address of 0 at 0x34, an image the ROM starts in place.
"""

import argparse
import struct
import sys
from pathlib import Path

IMAGE_LENGTH = 0x20
IMAGE_TYPE = 0x24
EXTENDED_HEADER = 0x28
EXECUTION_ADDRESS = 0x34


def main() -> int:
    """Write the output from the stub and pb.bin, or exit with what is wrong."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stub-size", required=True, type=lambda v: int(v, 0))
    parser.add_argument("stub")
    parser.add_argument("pb")
    parser.add_argument("output")
    args = parser.parse_args()

    stub = bytearray(Path(args.stub).read_bytes())
    pb = bytearray(Path(args.pb).read_bytes())

    if len(stub) > args.stub_size:
        sys.exit(f"{args.stub}: {len(stub)} bytes, more than --stub-size {args.stub_size:#x}")
    stub += bytes(args.stub_size - len(stub))
    pb += bytes(-len(pb) % 4)
    image = stub + pb

    expected = {
        IMAGE_LENGTH: len(image),
        IMAGE_TYPE: 0,
        EXTENDED_HEADER: 0,
        EXECUTION_ADDRESS: 0,
    }
    for offset, value in expected.items():
        (word,) = struct.unpack_from("<I", image, offset)
        if word != value:
            sys.exit(f"{args.stub}: the header word at {offset:#x} is {word:#x}, not {value:#x}")

    Path(args.output).write_bytes(image)
    return 0


if __name__ == "__main__":
    sys.exit(main())
