#!/usr/bin/env python3
"""Merges what a build of the ESP8266 project flashes into one file for offset 0, as `idf.py merge-bin` does in ESP-IDF 6.

    merge_bin.py <build folder> <output file>

The esptool that comes with ESP8266_RTOS_SDK cannot do this. Prints how full the application slot is, and fails if a
file does not fit in its partition.
"""

import json
import pathlib
import struct
import sys

SECTOR = 0x1000
PARTITION_TABLE = 0x8000


def read_partitions(table):
    """Yields (offset, size, label) for each entry in a binary partition table."""
    for start in range(0, len(table), 32):
        magic, _, _, offset, size, label = struct.unpack("<HBBII16s", table[start:start + 28])
        if magic != 0x50AA:
            return
        yield offset, size, label.rstrip(b"\0").decode()


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    build = pathlib.Path(sys.argv[1])
    flash_files = json.loads((build / "flasher_args.json").read_text())["flash_files"]
    files = sorted((int(offset, 0), (build / name).read_bytes(), name) for offset, name in flash_files.items())

    table = next(data for offset, data, _ in files if offset == PARTITION_TABLE)
    partitions = list(read_partitions(table))
    limits = {offset: (size, label) for offset, size, label in partitions}
    limits[0] = (PARTITION_TABLE, "bootloader")
    limits[PARTITION_TABLE] = (SECTOR, "partition table")

    image = bytearray()
    for offset, data, name in files:
        if offset not in limits:
            sys.exit(f"{name} is for 0x{offset:x}, where no partition starts")
        size, label = limits[offset]
        print(f"0x{offset:06x} {label}: {len(data)} of {size} bytes, {100 * len(data) / size:.0f}%")
        if len(data) > size:
            sys.exit(f"{name} is too large")
        image += b"\xff" * (offset - len(image)) + data
    pathlib.Path(sys.argv[2]).write_bytes(image)


if __name__ == "__main__":
    main()
