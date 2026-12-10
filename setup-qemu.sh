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

# CoreAudio on multichannel interfaces can keep its native channel layout and
# sample rate despite QEMU's requested stereo/44.1 kHz format. Reuse the
# validated Delugemu backend fix so Play audio is converted to the real device.
audio_patch="$here/qemu-patches/0001-coreaudio-multichannel-and-sample-rate.patch"
if git -C "$dest" apply --reverse --check "$audio_patch" 2>/dev/null; then
    : # already applied
elif git -C "$dest" apply --check "$audio_patch"; then
    git -C "$dest" apply "$audio_patch"
else
    echo "QEMU CoreAudio patch does not apply cleanly: $audio_patch" >&2
    exit 1
fi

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
