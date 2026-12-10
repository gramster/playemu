#!/usr/bin/env python3
"""Import a WAV through each stock Play UI and verify its FAT32 PCM payload."""

import argparse
import math
import os
import shutil
import struct
import subprocess
import time
import wave
from pathlib import Path

from eve_frame import load_snapshot
from panel_input_smoke import pointer, send
from skin.layout import (ENCODER, LEFT_BUTTONS, PANEL_H, PANEL_W,
                         SCREEN_BUTTONS, scaled)


MACHINES = ("play-k66", "play-rt", "play-plus")
SECTOR = 512


class Card:
    """The small FAT32 subset needed for this one 8.3 test file."""

    def __init__(self, path: Path):
        self.file = path.open("r+b")
        mbr = self.read_sector(0)
        self.partition = struct.unpack_from("<I", mbr, 454)[0]
        boot = self.read_sector(self.partition)
        assert boot[82:87] == b"FAT32" and struct.unpack_from("<H", boot, 11)[0] == SECTOR
        self.sectors_per_cluster = boot[13]
        self.fat_start = self.partition + struct.unpack_from("<H", boot, 14)[0]
        self.fat_count = boot[16]
        self.fat_sectors = struct.unpack_from("<I", boot, 36)[0]
        self.data_start = self.fat_start + self.fat_count * self.fat_sectors
        self.root = struct.unpack_from("<I", boot, 44)[0]

    def close(self):
        self.file.close()

    def read_sector(self, number: int) -> bytes:
        self.file.seek(number * SECTOR)
        return self.file.read(SECTOR)

    def write_sector(self, number: int, data: bytes) -> None:
        assert len(data) == SECTOR
        self.file.seek(number * SECTOR)
        self.file.write(data)

    def cluster_sector(self, cluster: int) -> int:
        return self.data_start + (cluster - 2) * self.sectors_per_cluster

    def fat(self, cluster: int) -> int:
        self.file.seek(self.fat_start * SECTOR + cluster * 4)
        return struct.unpack("<I", self.file.read(4))[0] & 0x0fffffff

    def set_fat(self, cluster: int, value: int) -> None:
        for index in range(self.fat_count):
            self.file.seek((self.fat_start + index * self.fat_sectors) * SECTOR + cluster * 4)
            self.file.write(struct.pack("<I", value))

    def chain(self, start: int):
        cluster = start
        seen = set()
        while 2 <= cluster < 0x0ffffff8 and cluster not in seen:
            yield cluster
            seen.add(cluster)
            cluster = self.fat(cluster)

    def entries(self, directory: int):
        long_parts = []
        for cluster in self.chain(directory):
            for sector in range(self.sectors_per_cluster):
                number = self.cluster_sector(cluster) + sector
                data = self.read_sector(number)
                for offset in range(0, SECTOR, 32):
                    item = data[offset:offset + 32]
                    if item[0] == 0:
                        return
                    if item[0] == 0xe5:
                        long_parts.clear()
                        continue
                    if item[11] == 0x0f:
                        chars = item[1:11] + item[14:26] + item[28:32]
                        long_parts.append(chars.decode("utf-16le").split("\x00")[0].rstrip("\uffff"))
                        continue
                    short = item[:8].decode("ascii", "replace").rstrip()
                    ext = item[8:11].decode("ascii", "replace").rstrip()
                    name = "".join(reversed(long_parts)) if long_parts else short + ("." + ext if ext else "")
                    long_parts.clear()
                    start = (struct.unpack_from("<H", item, 20)[0] << 16) | struct.unpack_from("<H", item, 26)[0]
                    size = struct.unpack_from("<I", item, 28)[0]
                    yield name, item[11], start, size, number, offset

    def find(self, directory: int, name: str):
        return next((entry for entry in self.entries(directory)
                     if entry[0].casefold() == name.casefold()), None)

    def read_file(self, entry) -> bytes:
        size = entry[3]
        data = bytearray()
        for cluster in self.chain(entry[2]):
            for sector in range(self.sectors_per_cluster):
                data.extend(self.read_sector(self.cluster_sector(cluster) + sector))
                if len(data) >= size:
                    return bytes(data[:size])
        return bytes(data[:size])

    def put_tone(self, wav: bytes) -> None:
        samples = self.find(self.root, "SAMPLES")
        if not samples or not samples[1] & 0x10:
            raise RuntimeError("stock card has no SAMPLES directory")
        if any(entry[0] not in (".", "..") for entry in self.entries(samples[2])):
            raise RuntimeError("expected an empty stock SAMPLES directory")
        cluster_bytes = self.sectors_per_cluster * SECTOR
        needed = (len(wav) + cluster_bytes - 1) // cluster_bytes
        free = []
        cluster = 3
        while len(free) < needed:
            if self.fat(cluster) == 0:
                free.append(cluster)
            cluster += 1
        for index, current in enumerate(free):
            self.set_fat(current, free[index + 1] if index + 1 < needed else 0x0fffffff)
            chunk = wav[index * cluster_bytes:(index + 1) * cluster_bytes].ljust(cluster_bytes, b"\x00")
            for sector in range(self.sectors_per_cluster):
                self.write_sector(self.cluster_sector(current) + sector,
                                  chunk[sector * SECTOR:(sector + 1) * SECTOR])
        number = self.cluster_sector(samples[2])
        directory = bytearray(self.read_sector(number))
        offset = next(i for i in range(0, SECTOR, 32) if directory[i] in (0, 0xe5))
        item = bytearray(32)
        item[:11] = b"TONE    WAV"
        item[11] = 0x20
        struct.pack_into("<H", item, 20, free[0] >> 16)
        struct.pack_into("<H", item, 26, free[0] & 0xffff)
        struct.pack_into("<I", item, 28, len(wav))
        directory[offset:offset + 32] = item
        self.write_sector(number, directory)
        self.file.flush()

    def imported_pcm(self) -> bytes | None:
        workspace = self.find(self.root, "workspace")
        if not workspace:
            return None
        samples = self.find(workspace[2], "SAMPLES")
        if not samples:
            return None
        for entry in self.entries(samples[2]):
            if entry[0].upper().endswith("TONE.WAV"):
                return self.read_file(entry)[44:]
        return None


def tone_wav(path: Path) -> bytes:
    with wave.open(str(path), "wb") as output:
        output.setnchannels(1)
        output.setsampwidth(2)
        output.setframerate(44100)
        output.writeframes(b"".join(struct.pack("<h", round(12000 * math.sin(2 * math.pi * 440 * i / 44100)))
                                    for i in range(44100)))
    return path.read_bytes()


def tap(proc, box, pause: float = 0.8) -> None:
    x, y, w, h = box
    x, y = scaled(x + w // 2), scaled(y + h // 2)
    pointer(proc, x, y, True)
    time.sleep(0.2)
    pointer(proc, x, y, False)
    time.sleep(pause)


def wheel_up(proc, count: int = 1) -> None:
    x, y, w, h = ENCODER
    x, y = scaled(x + w // 2), scaled(y + h // 2)
    axes = [{"type": "abs", "data": {"axis": axis,
             "value": round(value * 32767 / (extent - 1))}}
            for axis, value, extent in (("x", x, PANEL_W), ("y", y, PANEL_H))]
    for _ in range(count):
        for down in (True, False):
            send(proc, {"execute": "input-send-event", "arguments": {
                "events": axes + [{"type": "btn", "data": {
                    "button": "wheel-up", "down": down}}]}})
        time.sleep(0.65)


def check(machine: str, qemu: Path, firmware: Path, card_source: Path,
          wav: bytes, out_dir: Path) -> None:
    card_path = out_dir / f"{machine}-sample-import.img"
    shutil.copyfile(card_source, card_path)
    card = Card(card_path)
    try:
        card.put_tone(wav)
    finally:
        card.close()
    prefix = out_dir / f"{machine}-sample-import"
    latest = Path(f"{prefix}.latest.peve")
    latest.unlink(missing_ok=True)
    env = os.environ.copy()
    env["PLAY_EVE_SNAPSHOT"] = str(prefix)
    env["PLAY_EVE_SNAPSHOT_LATEST"] = "1"
    cmd = [str(qemu), "-M", machine, "-nographic", "-qmp", "stdio",
           "-serial", "none", "-kernel", str(firmware),
           "-drive", f"if=sd,format=raw,file={card_path}"]
    with (out_dir / f"{machine}-sample-import.stderr").open("w") as err:
        proc = subprocess.Popen(cmd, env=env, stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=err, text=True)
        try:
            send(proc, {"execute": "qmp_capabilities"})
            deadline = time.monotonic() + 70
            while time.monotonic() < deadline and proc.poll() is None:
                if latest.exists():
                    _, dl = load_snapshot(latest)
                    handles = {(word >> 7) & 31 for word in dl if word >> 30 == 2}
                    if len(dl) >= 150 and {8, 11, 12} <= handles:
                        break
                time.sleep(0.2)
            else:
                raise RuntimeError(f"{machine} did not reach the main screen")
            tap(proc, ENCODER, 1.5)
            wheel_up(proc)
            tap(proc, ENCODER, 1.5)
            wheel_up(proc, 2)
            tap(proc, ENCODER)
            wheel_up(proc)
            tap(proc, SCREEN_BUTTONS[2])
            tap(proc, ENCODER, 1.5)
            tap(proc, SCREEN_BUTTONS[2])
            tap(proc, LEFT_BUTTONS[0])
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline and proc.poll() is None:
                card = Card(card_path)
                try:
                    imported = card.imported_pcm()
                finally:
                    card.close()
                if imported == wav[44:]:
                    print(f"Stock {machine} imported {len(imported)} matching PCM bytes")
                    return
                time.sleep(0.3)
            raise RuntimeError(f"{machine} did not import the test WAV")
        finally:
            if proc.poll() is None:
                proc.terminate()
            proc.wait(timeout=5)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", type=Path, required=True)
    parser.add_argument("--firmware-dir", type=Path, required=True)
    parser.add_argument("--card-dir", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    wav = tone_wav(args.out_dir / "sample-import-tone.wav")
    for machine in MACHINES:
        check(machine, args.qemu, args.firmware_dir / f"{machine}.bin",
              args.card_dir / f"{machine}-stock-fat32.img", wav, args.out_dir)


if __name__ == "__main__":
    main()
