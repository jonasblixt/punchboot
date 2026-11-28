#!/usr/bin/env python3
#
# Punch BOOT
#
# Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
#
# SPDX-License-Identifier: BSD-3-Clause
#
"""pb_mcxn.bin: pb.bin with the MCX N ROM's image header (plat-mcxn.md).

pb runs in place, so pb.bin is the image the ROM starts at the internal
flash's offset 0, padded to a multiple of 4. The ROM's header is in the
vector table's reserved words (MCX N RM Rev. 7, Table 228), which pb leaves
0 (arch/armv8m/entry.c): the image length at 0x20, a plain image (type 0)
at 0x24, 0 at 0x28 and an execution address of 0 at 0x34, an image the ROM
starts in place. A tool that signs the image writes the same words again.
"""

import argparse
import struct
import sys
from pathlib import Path

IMAGE_LENGTH = 0x20
IMAGE_TYPE = 0x24
EXTENDED_HEADER = 0x28
EXECUTION_ADDRESS = 0x34
FLASH = range(0x10000000, 0x10200000)
SRAM = range(0x30000000, 0x30068001)


def main() -> int:
    """Write the output from pb.bin, or exit with what is wrong."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pb")
    parser.add_argument("output")
    args = parser.parse_args()

    image = bytearray(Path(args.pb).read_bytes())
    image += bytes(-len(image) % 4)

    for offset in (IMAGE_LENGTH, IMAGE_TYPE, EXTENDED_HEADER, EXECUTION_ADDRESS):
        (word,) = struct.unpack_from("<I", image, offset)
        if word != 0:
            sys.exit(f"{args.pb}: the vector table's word at {offset:#x} is {word:#x}, not 0")

    sp, pc = struct.unpack_from("<II", image, 0)
    if sp not in SRAM or pc not in FLASH:
        sys.exit(f"{args.pb}: SP {sp:#x} and PC {pc:#x} aren't an image the ROM starts in place")

    struct.pack_into("<I", image, IMAGE_LENGTH, len(image))
    Path(args.output).write_bytes(image)
    return 0


if __name__ == "__main__":
    sys.exit(main())
