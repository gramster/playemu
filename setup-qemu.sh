#!/usr/bin/env bash
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
dest="$here/.qemu-src"
pin=6e9a825c1d4e7b62d072e99a89ecd1a74c7f0d55
seed="${QEMU_SEED:-$here/../delugemu/qemu}"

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
for file in play_skin.c play_skin.h synth-panel-boot.inc synth-panel-layout.h; do
    link="$dest/hw/arm/$file"
    if [[ ! -e "$link" ]]; then
        ln -s "../../../qemu/$file" "$link"
    fi
    [[ "$(realpath "$link")" == "$here/qemu/$file" ]] || {
        echo "QEMU support file link points elsewhere: $link" >&2; exit 1;
    }
done

# CoreAudio on multichannel interfaces can keep its native channel layout and
# sample rate despite QEMU's requested stereo/44.1 kHz format. Reuse the
# validated Delugemu backend fix so Play audio is converted to the real device.
for patch in \
    "$here/qemu-patches/0001-coreaudio-multichannel-and-sample-rate.patch" \
    "$here/qemu-patches/0002-cocoa-fullscreen-fit.patch" \
    "$here/qemu-patches/0003-cocoa-synth-panel.patch" \
    "$here/qemu-patches/0004-cocoa-synth-integer-scale.patch" \
    "$here/qemu-patches/0005-cocoa-synth-skip-hover.patch" \
    "$here/qemu-patches/0006-cocoa-synth-wheel-detents.patch" \
    "$here/qemu-patches/0007-cocoa-synth-pointer-lock.patch"; do
    case "$patch" in
        */0002-cocoa-fullscreen-fit.patch|*/0003-cocoa-synth-panel.patch|*/0004-cocoa-synth-integer-scale.patch)
            if git -C "$dest" apply --reverse --check \
                "$here/qemu-patches/0005-cocoa-synth-skip-hover.patch" 2>/dev/null; then
                continue
            fi
            ;;
    esac
    case "$patch" in
        */0002-cocoa-fullscreen-fit.patch|*/0003-cocoa-synth-panel.patch)
            if git -C "$dest" apply --reverse --check \
                "$here/qemu-patches/0004-cocoa-synth-integer-scale.patch" 2>/dev/null; then
                continue
            fi
            ;;
    esac
    # The Synth patch extends the Play Cocoa block, so its presence also
    # means the preceding Cocoa patch is in place.
    if [[ "$patch" == */0002-cocoa-fullscreen-fit.patch ]] &&
        git -C "$dest" apply --reverse --check \
            "$here/qemu-patches/0003-cocoa-synth-panel.patch" 2>/dev/null; then
        continue
    fi
    if git -C "$dest" apply --reverse --check "$patch" 2>/dev/null; then
        : # already applied
    elif git -C "$dest" apply --check "$patch"; then
        git -C "$dest" apply "$patch"
    else
        echo "QEMU patch does not apply cleanly: $patch" >&2
        exit 1
    fi
done

meson="$dest/hw/arm/meson.build"
kconfig="$dest/hw/arm/Kconfig"
if grep -q "if_true: files\('play_ce.c'\)" "$meson"; then
    sed -i.bak "/if_true: files('play_ce.c')/d" "$meson"
    rm -f "$meson.bak"
fi
grep -q "CONFIG_PLAY_CE.*play_skin.c" "$meson" ||
    printf "\narm_ss.add(when: 'CONFIG_PLAY_CE', if_true: [files('play_ce.c', 'play_skin.c'), zlib])\n" >> "$meson"
grep -q '^config PLAY_CE$' "$kconfig" || cat >> "$kconfig" <<'EOF'

config PLAY_CE
    bool
    default y
    depends on TCG && ARM
    select ARM_V7M
    select UNIMP
EOF

echo "Pinned QEMU source ready at $dest"
