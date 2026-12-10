"""Environment for QEMU runs that use temporary SD-card snapshots."""

import os
from pathlib import Path


def snapshot_env(out_dir: Path) -> dict[str, str]:
    """Keep QEMU's copy-on-write image beside the durable test artifacts."""
    tmp_dir = (out_dir / "qemu-tmp").resolve()
    tmp_dir.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env["TMPDIR"] = str(tmp_dir)
    return env
