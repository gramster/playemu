#!/usr/bin/env bash
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/.." && pwd)"
dest="$here/.qemu-src"
pin=6e9a825c1d4e7b62d072e99a89ecd1a74c7f0d55
seed="${QEMU_SEED:-$repo/../delugemu/qemu}"

if [[ ! -d "$dest/.git" ]]; then
    if [[ -e "$seed/.git" ]]; then
        git clone --local --no-checkout "$seed" "$dest"
        git -C "$dest" remote set-url origin https://gitlab.com/qemu-project/qemu.git
    else
        git clone --no-checkout https://gitlab.com/qemu-project/qemu.git "$dest"
    fi
    git -C "$dest" checkout --detach "$pin"
fi

actual="$(git -C "$dest" rev-parse HEAD)"
[[ "$actual" == "$pin" ]] || { echo "QEMU pin mismatch: $actual" >&2; exit 1; }

model="$dest/hw/arm/play_ce.c"
if [[ ! -e "$model" ]]; then
    ln -s ../../../qemu/play_ce.c "$model"
fi
[[ "$(realpath "$model")" == "$here/qemu/play_ce.c" ]] || {
    echo 'QEMU model link points elsewhere' >&2; exit 1;
}

meson="$dest/hw/arm/meson.build"
kconfig="$dest/hw/arm/Kconfig"
rg -q "CONFIG_PLAY_CE.*play_ce.c" "$meson" ||
    printf "\narm_ss.add(when: 'CONFIG_PLAY_CE', if_true: files('play_ce.c'))\n" >> "$meson"
rg -q '^config PLAY_CE$' "$kconfig" || cat >> "$kconfig" <<'EOF'

config PLAY_CE
    bool
    default y
    depends on TCG && ARM
    select ARM_V7M
    select UNIMP
EOF

echo "Pinned QEMU source ready at $dest"
