#!/usr/bin/env python3
"""Hash-pin and split local Intel HEX Play stock firmware. Never ship images."""
import argparse
import hashlib
import json
import struct
from pathlib import Path


SOURCES = (
    ("PolyendPlay_v1.6.0.ppf",
     "e32ce373f67de3cdec531756f2c627f53624b83e11f3f80d5a350ddfcf65a163",
     (("play-k66", 0x00000000), ("play-rt", 0x60020000))),
    ("PlayPlus_v1.3.0.ppf",
     "535a903dffea93b9e624c7d0f613823812f7f7b1df74c91e93e3e93e8de94876",
     (("play-plus", 0x60030000),)),
)


def split_hex(data):
    """Return contiguous byte spans, one per Intel HEX EOF record."""
    images = []
    image = {}
    upper = 0
    ended = False
    for number, raw in enumerate(data.splitlines(), 1):
        line = raw.strip()
        if not line:
            continue
        if not line.startswith(b":"):
            raise ValueError(f"line {number}: expected Intel HEX record")
        try:
            record = bytes.fromhex(line[1:].decode("ascii"))
        except (ValueError, UnicodeError) as exc:
            raise ValueError(f"line {number}: invalid hex") from exc
        if len(record) < 5 or len(record) != record[0] + 5 or sum(record) & 0xff:
            raise ValueError(f"line {number}: bad length or checksum")
        count = record[0]
        offset = int.from_bytes(record[1:3], "big")
        kind = record[3]
        payload = record[4:4 + count]
        if kind == 0:
            for i, byte in enumerate(payload):
                address = upper + offset + i
                if address in image and image[address] != byte:
                    raise ValueError(f"line {number}: conflicting byte at {address:#x}")
                image[address] = byte
        elif kind == 1:
            if count != 0:
                raise ValueError(f"line {number}: invalid EOF")
            if not image:
                raise ValueError(f"line {number}: empty stream")
            first, last = min(image), max(image) + 1
            if last - first > 4 * 1024 * 1024:
                raise ValueError(f"line {number}: image too large")
            out = bytearray(b"\xff" * (last - first))
            for address, byte in image.items():
                out[address - first] = byte
            images.append((first, bytes(out)))
            image, upper, ended = {}, 0, True
        elif kind == 2 and count == 2:
            upper = int.from_bytes(payload, "big") << 4
        elif kind == 4 and count == 2:
            upper = int.from_bytes(payload, "big") << 16
        elif kind in (3, 5) and count == 4:
            pass  # Entry address is checked against the reset vector below.
        else:
            raise ValueError(f"line {number}: unsupported record type {kind}")
    if image or not ended:
        raise ValueError("missing final EOF")
    return images


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--source-dir", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    manifest = []
    for filename, expected_hash, outputs in SOURCES:
        source = args.source_dir / filename
        data = source.read_bytes()
        actual_hash = hashlib.sha256(data).hexdigest()
        if actual_hash != expected_hash:
            raise ValueError(f"{filename}: SHA-256 mismatch: {actual_hash}")
        images = split_hex(data)
        if len(images) != len(outputs):
            raise ValueError(f"{filename}: expected {len(outputs)} streams, got {len(images)}")
        for (base, payload), (name, expected_base) in zip(images, outputs):
            if base != expected_base or len(payload) < 8:
                raise ValueError(f"{name}: wrong base {base:#x} or short image")
            sp, reset = struct.unpack_from("<II", payload)
            if not (reset & 1 and base <= (reset & ~1) < base + len(payload)):
                raise ValueError(f"{name}: reset vector outside image: {reset:#x}")
            target = args.out_dir / f"{name}.bin"
            target.write_bytes(payload)
            entry = dict(name=name, source=filename, source_sha256=actual_hash,
                         image_sha256=hashlib.sha256(payload).hexdigest(),
                         base=f"0x{base:08x}", bytes=len(payload),
                         stack=f"0x{sp:08x}", reset=f"0x{reset:08x}")
            manifest.append(entry)
            print(f"{name}: {len(payload)} bytes at {base:#010x}, reset {reset:#010x}")
    (args.out_dir / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")


if __name__ == "__main__":
    main()
