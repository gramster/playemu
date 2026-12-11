#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build a power-of-two FAT32 SD image from a local folder. Firmware bytes and
# factory content remain in user-selected directories outside Git.
set -euo pipefail

if [[ $# != 2 || ! -d "$1" ]]; then
    echo "Usage: $0 <content-folder> <output-image>" >&2
    exit 2
fi
content="$(cd "$1" && pwd)"
output="$2"
mkdir -p "$(dirname "$output")"

# FAT32 needs enough clusters even for an empty card. Allow 30% content slack
# plus 64 MiB, then round up to a QEMU-compatible power of two.
content_kib="$(du -sk "$content" | awk '{print $1}')"
need_mib=$(( (content_kib * 13 / 10) / 1024 + 64 ))
size_mib=256
while (( size_mib < need_mib )); do size_mib=$((size_mib * 2)); done
echo "Play SD: ${content_kib} KiB of files -> ${size_mib} MiB image" >&2

temporary="${output}.building.$$"
device=""
cleanup() {
    if [[ -n "$device" ]]; then
        diskutil unmount "$device" >/dev/null 2>&1 || true
        hdiutil detach "$device" >/dev/null 2>&1 || true
    fi
    rm -f "$temporary"
}
trap cleanup EXIT
truncate -s "${size_mib}m" "$temporary"

case "$(uname -s)" in
    Darwin)
        device="$(hdiutil attach -nomount -imagekey diskimage-class=CRawDiskImage \
                  "$temporary" | awk 'NR == 1 {print $1}')"
        [[ -n "$device" ]] || { echo 'Could not attach SD image' >&2; exit 1; }
        newfs_msdos -F 32 -v PLAYCE "$device" >/dev/null
        diskutil mount "$device" >/dev/null
        mountpoint="$(diskutil info "$device" | awk -F': *' '/Mount Point/ {print $2}')"
        [[ -n "$mountpoint" && -d "$mountpoint" ]] || {
            echo 'Could not mount SD image' >&2; exit 1;
        }
        rsync -rlt --exclude '._*' --exclude '.DS_Store' \
            --exclude '__MACOSX' "$content/" "$mountpoint/"
        sync
        diskutil unmount "$device" >/dev/null
        hdiutil detach "$device" >/dev/null
        device=""
        ;;
    Linux)
        command -v mkfs.fat >/dev/null || { echo 'Install dosfstools' >&2; exit 1; }
        command -v mcopy >/dev/null || { echo 'Install mtools' >&2; exit 1; }
        mkfs.fat -F 32 -n PLAYCE "$temporary" >/dev/null
        shopt -s nullglob dotglob
        entries=("$content"/*)
        if (( ${#entries[@]} )); then
            mcopy -i "$temporary" -s "${entries[@]}" ::/
        fi
        ;;
    *) echo 'SD folder images currently require macOS or Linux' >&2; exit 1 ;;
esac

mv -f "$temporary" "$output"
echo "Play SD image ready: $output" >&2
