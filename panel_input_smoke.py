#!/usr/bin/env python3
"""Exercise stock keypad buses and button mux through graphic panel coordinates."""

import argparse
import json
import subprocess
import time
from pathlib import Path

from eve_frame import RAM_DL_BYTES, RAM_G_BYTES
from qemu_env import snapshot_env
from skin.layout import (ENCODER, LEFT_BUTTONS, PAD_H, PAD_W, PAD_X, PAD_Y,
                         PANEL_H, PANEL_W, RIGHT_BUTTONS, KNOB_X, KNOB_Y,
                         KNOB_SIZE, SCREEN_H,
                         SCREEN_W, hit_pad, scaled)


SNAPSHOT_SIZE = 12 + RAM_G_BYTES + RAM_DL_BYTES


def send(proc, payload):
    proc.stdin.write(json.dumps(payload) + "\n")
    proc.stdin.flush()
    while True:
        response = json.loads(proc.stdout.readline())
        if "error" in response:
            raise RuntimeError(str(response["error"]))
        if "return" in response:
            return


def pointer(proc, x, y, down):
    axes = [{"type": "abs", "data": {"axis": axis, "value":
             round(value * 32767 / (extent - 1))}}
            for axis, value, extent in (("x", x, PANEL_W), ("y", y, PANEL_H))]
    send(proc, {"execute": "input-send-event", "arguments": {"events":
         axes + [{"type": "btn", "data": {"button": "left", "down": down}}]}})


def click(proc, trace, source, codes, x, y):
    for down in (True, False):
        pointer(proc, x, y, down)
        expected = f"{source}: keypad event {codes[not down]}"
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline and proc.poll() is None:
            if expected in trace.read_text(errors="replace"):
                break
            time.sleep(0.1)
        else:
            raise RuntimeError(f"missing {expected}")


def check(qemu, firmware, card, machine, out_dir):
    prefix = out_dir / f"{machine}-panel"
    fifth = Path(f"{prefix}.swap5.peve")
    trace = out_dir / f"{machine}-panel.trace"
    fifth.unlink(missing_ok=True)
    trace.unlink(missing_ok=True)
    env = snapshot_env(out_dir)
    env["PLAY_EVE_SNAPSHOT"] = str(prefix)
    env["PLAY_EVE_SNAPSHOT_MAX"] = "5"
    cmd = [str(qemu), "-M", machine, "-nographic", "-qmp", "stdio",
           "-serial", "none", "-kernel", str(firmware),
           "-drive", f"if=sd,format=raw,file={card},snapshot=on",
           "-d", "unimp", "-trace", f"enable=nvic_sysreg_write,file={trace}"]
    with (out_dir / f"{machine}-panel.stderr").open("w") as err:
        proc = subprocess.Popen(cmd, env=env, stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=err, text=True)
        try:
            deadline = time.monotonic() + 50
            while time.monotonic() < deadline and proc.poll() is None:
                if fifth.exists() and fifth.stat().st_size == SNAPSHOT_SIZE:
                    break
                time.sleep(0.1)
            else:
                raise RuntimeError(f"{machine} did not reach the stock UI")
            send(proc, {"execute": "qmp_capabilities"})
            # Pad 0 is left TCA scancode 8; pad 159 is right scancode 19.
            sources = (("play-k66.i2c0", "play-k66.i2c2") if machine == "play-k66"
                       else ("play-rt.lpi2c1", "play-rt.lpi2c2"))
            for x, y, source, codes in (
                (scaled(PAD_X[0] + PAD_W // 2), scaled(PAD_Y[0] + PAD_H // 2),
                 sources[0], ("88", "08")),
                (scaled(PAD_X[-1] + PAD_W // 2), scaled(PAD_Y[-1] + PAD_H // 2),
                 sources[1], ("93", "13"))):
                click(proc, trace, source, codes, x, y)
            source = ("play-k66.gpio-a" if machine == "play-k66" else
                      "play-rt.gpio1")
            for box, channel, code in ((LEFT_BUTTONS[0], 0, 2),
                                       (ENCODER, 6, 12),
                                       (RIGHT_BUTTONS[-1], 10, 10)):
                bx, by, bw, bh = box
                x, y = scaled(bx + bw // 2), scaled(by + bh // 2)
                pointer(proc, x, y, True)
                try:
                    expected = (f"{source}: active button channel {channel}, "
                                f"mux code {code}")
                    deadline = time.monotonic() + 5
                    while time.monotonic() < deadline and proc.poll() is None:
                        if expected in trace.read_text(errors="replace"):
                            break
                        time.sleep(0.1)
                    else:
                        raise RuntimeError(f"{machine} did not poll button {channel}")
                finally:
                    pointer(proc, x, y, False)
            bx, by, bw, bh = ENCODER
            x, y = scaled(bx + bw // 2), scaled(by + bh // 2)
            axes = [{"type": "abs", "data": {"axis": axis, "value":
                     round(value * 32767 / (extent - 1))}}
                    for axis, value, extent in (("x", x, PANEL_W),
                                                ("y", y, PANEL_H))]
            if machine == "play-k66":
                for direction in ("wheel-up", "wheel-down"):
                    expected = ("play-k66.gpio-a: encoder phase 3, pins " +
                                ("1" if direction == "wheel-up" else "2"))
                    previous = trace.read_text(errors="replace").count(expected)
                    send(proc, {"execute": "input-send-event", "arguments": {
                        "events": axes + [
                            {"type": "btn", "data": {"button": direction,
                                                     "down": True}},
                            {"type": "btn", "data": {"button": direction,
                                                     "down": False}}]}})
                    deadline = time.monotonic() + 5
                    while time.monotonic() < deadline and proc.poll() is None:
                        if trace.read_text(errors="replace").count(expected) > previous:
                            break
                        time.sleep(0.1)
                    else:
                        raise RuntimeError("K66 stock did not sample the encoder")
                    time.sleep(0.16)
                if trace.read_text(errors="replace").count(
                        "play-k66.port-a: encoder IRQ flags") < 4:
                    raise RuntimeError("K66 encoder did not raise Port A IRQ59")
            else:
                for direction, expected in (("wheel-up", "position 4"),
                                            ("wheel-down", "position -4")):
                    count = 1 if expected == "position 4" else 2
                    for _ in range(count):
                        send(proc, {"execute": "input-send-event", "arguments": {
                            "events": axes + [
                                {"type": "btn", "data": {"button": direction,
                                                         "down": True}},
                                {"type": "btn", "data": {"button": direction,
                                                         "down": False}}]}})
                    deadline = time.monotonic() + 5
                    while time.monotonic() < deadline and proc.poll() is None:
                        if f"play-rt.enc1: {expected}" in trace.read_text(errors="replace"):
                            break
                        time.sleep(0.1)
                    else:
                        raise RuntimeError(f"{machine} did not read encoder {expected}")
            for knob, kx, ky in ((0, KNOB_X[0], KNOB_Y[0]),
                                 (14, KNOB_X[-1], KNOB_Y[-1])):
                x, y = scaled(kx + KNOB_SIZE // 2), scaled(ky + KNOB_SIZE // 2)
                axes = [{"type": "abs", "data": {"axis": axis, "value":
                         round(value * 32767 / (extent - 1))}}
                        for axis, value, extent in (("x", x, PANEL_W),
                                                    ("y", y, PANEL_H))]
                send(proc, {"execute": "input-send-event", "arguments": {
                    "events": axes + [
                        {"type": "btn", "data": {"button": "wheel-up",
                                                 "down": True}},
                        {"type": "btn", "data": {"button": "wheel-up",
                                                 "down": False}}]}})
                source = ("play-k66.adc1" if machine == "play-k66" else
                          "play-rt.adc1")
                raw = 65520 if machine == "play-k66" else 4095
                expected = f"{source}: knob {knob} axis 0 raw {raw}"
                deadline = time.monotonic() + 5
                while time.monotonic() < deadline and proc.poll() is None:
                    if expected in trace.read_text(errors="replace"):
                        break
                    time.sleep(0.1)
                else:
                    raise RuntimeError(f"{machine} did not sample knob {knob}")
            if "addr 0xd0c data 0x5fa0004" in trace.read_text(errors="replace"):
                raise RuntimeError(f"{machine} requested a reset after panel input")
        finally:
            if proc.poll() is None:
                proc.terminate()
            proc.wait(timeout=3)
    print(f"Stock {machine} polled both pad buses, screen/encoder/right "
          "buttons, both encoder directions, and knob slots 0 and 14")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", type=Path, required=True)
    parser.add_argument("--firmware-dir", type=Path, required=True)
    parser.add_argument("--card-dir", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    if (SCREEN_W, SCREEN_H) != (320, 240):
        raise RuntimeError("skin display must be a native EVE pixel multiple")
    for row, py in enumerate(PAD_Y):
        for col, px in enumerate(PAD_X):
            if hit_pad(scaled(px + PAD_W // 2),
                       scaled(py + PAD_H // 2)) != row * 20 + col:
                raise RuntimeError(f"skin pad {row * 20 + col} misses its hit area")
    for machine in ("play-k66", "play-rt", "play-plus"):
        check(args.qemu, args.firmware_dir / f"{machine}.bin",
              args.card_dir / f"{machine}-stock-fat32.img", machine,
              args.out_dir)


if __name__ == "__main__":
    main()
