#!/usr/bin/env python3
"""Create a minimal 64 MiB MBR/FAT32 SD image for stock firmware tests."""

import argparse
import struct
from pathlib import Path


SECTOR = 512
IMAGE_SECTORS = 64 * 1024 * 1024 // SECTOR
PARTITION_START = 2048
PARTITION_SECTORS = IMAGE_SECTORS - PARTITION_START
RESERVED = 32
FAT_COUNT = 2
ROOT_CLUSTER = 2


def fat_sectors() -> tuple[int, int]:
    sectors = 1
    while True:
        clusters = PARTITION_SECTORS - RESERVED - FAT_COUNT * sectors
        needed = ((clusters + 2) * 4 + SECTOR - 1) // SECTOR
        if needed == sectors:
            assert clusters >= 65525
            return sectors, clusters
        sectors = needed


def sector_write(file, number: int, data: bytes) -> None:
    if len(data) != SECTOR:
        raise ValueError("sector must have 512 bytes")
    file.seek(number * SECTOR)
    file.write(data)


def create(path: Path) -> None:
    fat_size, clusters = fat_sectors()
    mbr = bytearray(SECTOR)
    mbr[446:462] = bytes([0, 0, 2, 0, 0x0c, 0xfe, 0xff, 0xff]) + \
        struct.pack("<II", PARTITION_START, PARTITION_SECTORS)
    mbr[510:512] = b"\x55\xaa"

    boot = bytearray(SECTOR)
    boot[:11] = b"\xeb\x58\x90PLAYEMU "
    struct.pack_into("<H", boot, 11, SECTOR)
    boot[13] = 1  # one sector per cluster
    struct.pack_into("<H", boot, 14, RESERVED)
    boot[16] = FAT_COUNT
    boot[21] = 0xf8
    struct.pack_into("<HH", boot, 24, 63, 255)
    struct.pack_into("<I", boot, 28, PARTITION_START)
    struct.pack_into("<II", boot, 32, PARTITION_SECTORS, fat_size)
    struct.pack_into("<I", boot, 44, ROOT_CLUSTER)
    struct.pack_into("<HH", boot, 48, 1, 6)
    boot[64] = 0x80
    boot[66] = 0x29
    struct.pack_into("<I", boot, 67, 0x20261209)
    boot[71:82] = b"PLAYEMU    "
    boot[82:90] = b"FAT32   "
    boot[510:512] = b"\x55\xaa"

    info = bytearray(SECTOR)
    struct.pack_into("<I", info, 0, 0x41615252)
    struct.pack_into("<I", info, 484, 0x61417272)
    struct.pack_into("<II", info, 488, clusters - 1, 3)
    struct.pack_into("<I", info, 508, 0xaa550000)

    fat = bytearray(SECTOR)
    struct.pack_into("<III", fat, 0, 0x0ffffff8, 0xffffffff, 0x0fffffff)
    root = bytearray(SECTOR)
    root[:11] = b"PLAYEMU    "
    root[11] = 8  # volume label

    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("wb") as file:
        file.truncate(IMAGE_SECTORS * SECTOR)
        sector_write(file, 0, mbr)
        sector_write(file, PARTITION_START, boot)
        sector_write(file, PARTITION_START + 1, info)
        sector_write(file, PARTITION_START + 6, boot)
        sector_write(file, PARTITION_START + 7, info)
        for index in range(FAT_COUNT):
            sector_write(file, PARTITION_START + RESERVED + index * fat_size,
                         fat)
        sector_write(file, PARTITION_START + RESERVED + FAT_COUNT * fat_size,
                     root)
    print(f"Created {path}: {clusters} FAT32 clusters, {fat_size} sectors/FAT")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    create(args.output)


if __name__ == "__main__":
    main()
