#!/usr/bin/env python3
"""Verify all three stock Play firmwares mount and populate a FAT32 card."""

import argparse
import subprocess
import time
from pathlib import Path

from card_smoke import parse_commands
from make_test_sd import FAT_COUNT, PARTITION_START, RESERVED, SECTOR, create, fat_sectors


EXPECTED = {b"FIRMWARE   ", b"SAMPLES    ", b"PROJECTS   "}
MACHINES = ("play-k66", "play-rt", "play-plus")


def root_names(image: Path) -> set[bytes]:
    fat_size, _ = fat_sectors()
    first_root_sector = PARTITION_START + RESERVED + FAT_COUNT * fat_size
    with image.open("rb") as file:
        file.seek(first_root_sector * SECTOR)
        root = file.read(SECTOR)
    return {
        root[offset:offset + 11]
        for offset in range(0, SECTOR, 32)
        if root[offset] not in (0, 0xe5) and root[offset + 11] != 0x0f
    }


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", type=Path, required=True)
    parser.add_argument("--firmware-dir", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    for machine in MACHINES:
        image = args.out_dir / f"{machine}-stock-fat32.img"
        create(image)
        expected = EXPECTED | ({b"PATCHES    "} if machine == "play-plus" else set())
        cmd = [str(args.qemu), "-M", machine, "-nographic", "-monitor", "none",
               "-serial", "none", "-kernel", str(args.firmware_dir / f"{machine}.bin"),
               "-drive", f"if=sd,format=raw,file={image}"]
        with (args.out_dir / f"{machine}-stock-fat32.log").open("w") as log:
            proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=log)
            try:
                deadline = time.monotonic() + 45
                while time.monotonic() < deadline and proc.poll() is None:
                    if expected <= root_names(image):
                        break
                    time.sleep(0.2)
            finally:
                if proc.poll() is None:
                    proc.terminate()
                try:
                    proc.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
        names = root_names(image)
        if not expected <= names:
            raise RuntimeError(f"stock {machine} did not create FAT32 folders: {names}")
        trace = args.out_dir / f"{machine}-stock-reboot.trace"
        trace.unlink(missing_ok=True)
        reboot_cmd = cmd + ["-trace", f"enable=sdhci_send_command,file={trace}",
                            "-trace", f"enable=nvic_sysreg_write,file={trace}"]
        if machine == "play-plus":
            reboot_cmd += ["-d", "int"]
        reboot_log = args.out_dir / f"{machine}-stock-reboot.log"
        with reboot_log.open("w") as log:
            proc = subprocess.Popen(reboot_cmd, stdout=subprocess.DEVNULL, stderr=log)
            try:
                started = time.monotonic()
                deadline = time.monotonic() + 30
                while time.monotonic() < deadline and proc.poll() is None:
                    if (trace.exists() and parse_commands(trace).count(17) >= 10
                            and time.monotonic() - started >= 8):
                        break
                    time.sleep(0.2)
            finally:
                if proc.poll() is None:
                    proc.terminate()
                try:
                    proc.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
        reads = parse_commands(trace).count(17) if trace.exists() else 0
        reset_requests = (sum("addr 0xd0c data 0x5fa0004" in line
                              for line in trace.read_text().splitlines())
                          if trace.exists() else 0)
        faults = (sum("taking pending nonsecure exception 4" in line or
                      "taking pending nonsecure exception 3" in line
                      for line in reboot_log.read_text().splitlines())
                  if machine == "play-plus" else 0)
        if reads < 10 or reset_requests or faults or not expected <= root_names(image):
            raise RuntimeError(f"stock {machine} failed to read populated card on reboot: "
                               f"{reads} CMD17 reads, {reset_requests} reset requests, "
                               f"{faults} faults, "
                               f"{root_names(image)}")
        print(f"Stock {machine} mounted FAT32 and created: "
              + ", ".join(sorted(name.decode().strip() for name in expected))
              + f"; reboot read {reads} sectors without a reset or fault")


if __name__ == "__main__":
    main()
