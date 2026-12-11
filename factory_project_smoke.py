#!/usr/bin/env python3
"""Opt-in stock-firmware project load and playback using local factory ZIPs.

All extracted content, SD images and recordings stay in .build/.
Requires the neighboring freeplay repository for its minimal FAT32 image writer.
"""

import argparse
import array
import shutil
import subprocess
import sys
import time
import wave
import zipfile
from pathlib import Path

from eve_frame import load_snapshot
from panel_input_smoke import pointer, send
from qemu_env import snapshot_env
from skin.layout import (ENCODER, PANEL_H, PANEL_W, SCREEN_BUTTONS, scaled)


PROJECTS = {
    "play-k66": ("Polyend_Play_SD_1.4/Projects/Demo Projects/House/",
                 "/Projects/Demo Projects/House/"),
    "play-rt": ("Polyend_Play_SD_1.4/Projects/Demo Projects/House/",
                "/Projects/Demo Projects/House/"),
    "play-plus": ("Play_Plus_SD_1.3.0/Projects/Play+ Demo Projects/Play+ Beatz/",
                  "/Projects/Play+ Demo Projects/Play+ Beatz/"),
}


def fat_class(freeplay: Path):
    sys.path.insert(0, str(freeplay / "cfw" / "vdev"))
    from pyfat import Fat32

    class MBRFat(Fat32):
        def _read(self, lba, sectors):
            return super()._read(lba + 2048, sectors)

        def _write(self, lba, data):
            return super()._write(lba + 2048, data)

    return MBRFat


def prepare_card(machine: str, archive: Path, card: Path, fat):
    prefix, project = PROJECTS[machine]
    source = card.parent / f"{machine}-stock-fat32.img"
    if not source.exists():
        raise FileNotFoundError(f"{source}: run make fat32-smoke")
    shutil.copyfile(source, card)
    files = {"patterns": 0, "samples": 0}
    fs = fat(str(card))
    try:
        with zipfile.ZipFile(archive) as zipped:
            names = [info for info in zipped.infolist()
                     if info.filename.startswith(prefix) and not info.is_dir()]
            if not names:
                raise ValueError(f"{archive}: project {prefix} is absent")
            for info in names:
                relative = info.filename[len(prefix):]
                if not relative or any(part.startswith("._") or part == ".DS_Store"
                                       for part in relative.split("/")):
                    continue
                fs.write_file(project + relative, zipped.read(info))
                section = relative.split("/", 1)[0]
                if section in files:
                    files[section] += 1
    finally:
        fs.close()
    return files


def tap(proc, box):
    x, y, width, height = box
    x, y = scaled(x + width // 2), scaled(y + height // 2)
    pointer(proc, x, y, True)
    time.sleep(.2)
    pointer(proc, x, y, False)
    time.sleep(1.5)


def wheel_up(proc):
    x, y, width, height = ENCODER
    x, y = scaled(x + width // 2), scaled(y + height // 2)
    axes = [{"type": "abs", "data": {"axis": axis,
              "value": round(value * 32767 / (extent - 1))}}
            for axis, value, extent in (("x", x, PANEL_W), ("y", y, PANEL_H))]
    for down in (True, False):
        send(proc, {"execute": "input-send-event", "arguments": {"events":
             axes + [{"type": "btn", "data": {"button": "wheel-up",
                                      "down": down}}]}})
    time.sleep(.7)


def workspace_counts(card: Path, fat):
    fs = fat(str(card))
    try:
        return {section: len(fs.listdir("/workspace/" + section))
                for section in ("patterns", "samples")}
    finally:
        fs.close()


def run(machine: str, archive: Path, args, fat):
    root = Path(__file__).resolve().parent
    card_dir, frame_dir = root / ".build/card", root / ".build/frames"
    frame_dir.mkdir(parents=True, exist_ok=True)
    suffix = "repeat-smoke" if args.reuse_card else "factory-smoke"
    card = card_dir / f"{machine}-{suffix}.img"
    if args.reuse_card:
        expected = workspace_counts(args.reuse_card, fat)
        shutil.copyfile(args.reuse_card, card)
    else:
        expected = prepare_card(machine, archive, card, fat)
    prefix = frame_dir / f"{machine}-{suffix}"
    latest = Path(f"{prefix}.latest.peve")
    latest.unlink(missing_ok=True)
    recording = frame_dir / f"{machine}-{suffix}.wav"
    recording.unlink(missing_ok=True)
    env = snapshot_env(frame_dir)
    env.update(PLAY_EVE_SNAPSHOT=str(prefix), PLAY_EVE_SNAPSHOT_LATEST="1")
    cmd = [str(args.qemu), "-M", f"{machine},audiodev=play", "-audiodev",
           f"wav,id=play,path={recording}", "-nographic", "-qmp", "stdio",
           "-serial", "none", "-kernel", str(args.firmware_dir / f"{machine}.bin"),
           "-drive", f"if=sd,format=raw,file={card}"]
    with Path(f"{prefix}.stderr").open("w") as error_log:
        proc = subprocess.Popen(cmd, env=env, stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=error_log, text=True)
        try:
            send(proc, {"execute": "qmp_capabilities"})
            deadline = time.monotonic() + 60
            while time.monotonic() < deadline and proc.poll() is None:
                if latest.exists():
                    _, dl = load_snapshot(latest)
                    handles = {(word >> 7) & 31 for word in dl if word >> 30 == 2}
                    if len(dl) > 150 and {8, 11, 12} <= handles:
                        break
                time.sleep(.2)
            else:
                raise RuntimeError(f"{machine}: main screen did not appear")
            if not args.reuse_card:
                tap(proc, ENCODER)  # Menu / File
                tap(proc, ENCODER)  # File submenu
                wheel_up(proc)      # Open Project
                tap(proc, ENCODER)  # Browser
                wheel_up(proc)      # Demo Projects / Play+ Demo Projects
                tap(proc, ENCODER)
                wheel_up(proc)      # House / Play+ Beatz
                tap(proc, ENCODER)
                time.sleep(6)
                tap(proc, SCREEN_BUTTONS[2])  # Open
                deadline = time.monotonic() + args.load_timeout
                while time.monotonic() < deadline and proc.poll() is None:
                    if workspace_counts(card, fat) == expected:
                        break
                    time.sleep(2)
                else:
                    raise RuntimeError(f"{machine}: project load incomplete: "
                                       f"{workspace_counts(card, fat)} vs {expected}")
            time.sleep(10)  # Let boot or project-open screen finish.
            for cycle in range(args.cycles):
                tap(proc, SCREEN_BUTTONS[1])  # Play
                time.sleep(3)
                before_stop = recording.stat().st_size
                tap(proc, SCREEN_BUTTONS[1])  # Stop
                time.sleep(4)
                after_stop = recording.stat().st_size
                send(proc, {"execute": "query-status"})
                if after_stop <= before_stop:
                    raise RuntimeError(f"{machine}: audio stopped advancing "
                                       f"after Stop on cycle {cycle + 1}")
        finally:
            proc.terminate()
            proc.wait(timeout=5)
    with wave.open(str(recording)) as wav:
        pcm = array.array("h")
        pcm.frombytes(wav.readframes(wav.getnframes()))
        if wav.getnchannels() != 2 or wav.getframerate() != 44100 or not any(pcm):
            raise RuntimeError(f"{machine}: project playback is silent or invalid")
        tail = pcm[-44100 * 2:]
        if after_stop <= before_stop or max(map(abs, tail), default=0) >= 100:
            raise RuntimeError(f"{machine}: playback did not settle after Stop")
    print(f"{machine}: loaded {expected['patterns']} patterns and "
          f"{expected['samples']} samples; played nonzero stereo audio; "
          f"WAV bytes after Stop {before_stop} -> {after_stop}")


def main():
    root = Path(__file__).resolve().parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--play-zip", type=Path, required=True)
    parser.add_argument("--plus-zip", type=Path, required=True)
    parser.add_argument("--freeplay", type=Path, default=root.parent / "freeplay")
    parser.add_argument("--qemu", type=Path, default=root / ".qemu-src/build/qemu-system-arm")
    parser.add_argument("--firmware-dir", type=Path, default=root / ".build/firmware")
    parser.add_argument("--machine", choices=(*PROJECTS, "all"), default="all")
    parser.add_argument("--load-timeout", type=int, default=360)
    parser.add_argument("--reuse-card", type=Path,
                        help="copy an already loaded card and exercise transport")
    parser.add_argument("--cycles", type=int, default=1,
                        help="number of Play/Stop cycles after loading")
    args = parser.parse_args()
    fat = fat_class(args.freeplay)
    for machine in PROJECTS if args.machine == "all" else (args.machine,):
        run(machine, args.plus_zip if machine == "play-plus" else args.play_zip,
            args, fat)


if __name__ == "__main__":
    main()
