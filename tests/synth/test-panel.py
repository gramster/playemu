#!/usr/bin/env python3
"""Run the independent SynthEmu LPSPI4 guest probe."""

import os
import select
import subprocess
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
BUILD = HERE.parents[1] / ".build"
LINKER_SCRIPT = """ENTRY(reset)
SECTIONS {
    . = 0x60040000;
    .vectors : { KEEP(*(.vectors)) }
    .text : { *(.text*) *(.rodata*) }
    .bss 0x20000000 (NOLOAD) : { *(.bss*) }
}
"""


def test_panel(directory):
    linker = directory / "panel.ld"
    linker.write_text(LINKER_SCRIPT)
    elf = directory / "panel.elf"
    firmware = directory / "panel.bin"
    log = directory / "qemu.log"
    subprocess.run([
        "arm-none-eabi-gcc", "-mcpu=cortex-m7", "-mthumb", "-ffreestanding", "-Os",
        "-Wall", "-Wextra", "-Werror", "-nostdlib", f"-Wl,-T,{linker}", "-o", elf,
        HERE / "panel-probe.c",
    ], check=True)
    subprocess.run(["arm-none-eabi-objcopy", "-O", "binary", elf, firmware], check=True)
    cmd = [
        HERE.parents[1] / ".qemu-src/build/qemu-system-arm", "-M", "synth", "-kernel", firmware, "-semihosting",
        "-display", "none", "-monitor", "stdio", "-serial", "none", "-audiodev",
        "none,id=none", "-d", "unimp,guest_errors", "-D", log,
    ]
    with subprocess.Popen(
        cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT
    ) as proc:
        output = bytearray()
        deadline = time.monotonic() + 5
        try:
            while b"panel-probe: ready for key" not in output:
                remaining = deadline - time.monotonic()
                if remaining <= 0 or not select.select([proc.stdout], [], [], remaining)[0]:
                    raise RuntimeError("guest did not reach the first panel read")
                chunk = os.read(proc.stdout.fileno(), 4096)
                if not chunk:
                    raise RuntimeError("guest exited before the keyboard test")
                output.extend(chunk)
            proc.stdin.write(b"sendkey 1 300\n")
            proc.stdin.flush()
            output.extend(proc.communicate(timeout=5)[0])
            if proc.returncode != 0:
                raise RuntimeError(f"guest exited with status {proc.returncode}")
        except (RuntimeError, subprocess.TimeoutExpired) as error:
            raise RuntimeError(f"{error}\n{output.decode(errors='replace')}") from error
        finally:
            if proc.poll() is None:
                proc.kill()

    trace = log.read_text()
    if trace.count("synth.panel: returned 60 pad states") != 3:
        raise RuntimeError("expected one idle, one press, and one release packet")
    if "synth.panel: LED 59 = 01 02 ab" not in trace:
        raise RuntimeError("missing the RGB write to LED 59")


if __name__ == "__main__":
    BUILD.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="panel-probe-", dir=BUILD) as work:
        test_panel(Path(work))
    print("Verified GPT1 compare, panel ready interrupt, 60 pad bytes, key transitions, and RGB.")
