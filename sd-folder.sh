#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Sourced by run-panel.sh. No factory files or images are shipped in Git.

play_stock_firmware() {
    local hash
    if command -v shasum >/dev/null; then
        hash="$(shasum -a 256 "$firmware" | awk '{print $1}')"
    else
        hash="$(sha256sum "$firmware" | awk '{print $1}')"
    fi
    case "$machine:$hash" in
        play-k66:ac67cfe5b68ce4312eb964c853e895e26030184b476013a4afdddd83aa83be85|\
        play-rt:3be47c298f28d87a0660327a00ff7d377ad2d6115b614b05fe47465d717c79c8|\
        play-plus:1926879278116a72c6e2a05c01c8799392eecd083d6cc1624b0334737f298c49)
            return 0 ;;
    esac
    return 1
}

play_factory_import() {
    [[ -f "$factory_zip" ]] || { echo "Factory ZIP missing: $factory_zip" >&2; return 1; }
    local expected archive_root
    case "$machine" in play-plus) expected='Play_Plus_SD_' ;;
                       *) expected='Polyend_Play_SD_' ;; esac
    archive_root="$(bsdtar -tf "$factory_zip" | awk -F/ -v p="$expected" \
        '$1 ~ ("^" p) && !found {found=$1} END {print found}')"
    [[ -n "$archive_root" ]] || {
        echo "The selected ZIP does not contain $machine factory SD content" >&2
        return 1
    }
    echo "Importing factory SD content from $factory_zip into $sd" >&2
    bsdtar -xf "$factory_zip" -C "$sd" --strip-components 1 \
        --exclude '__MACOSX/*' --exclude '*/._*' --exclude '*/.DS_Store'
}

play_sd_setup() {
    writeback=0
    snapshot=off
    snapshot_ref=""
    if [[ -f "$sd" ]]; then
        image="$sd"
        return
    fi
    [[ -d "$sd" ]] || {
        echo "SD path does not exist: $sd (create a folder or select a FAT image)" >&2
        return 1
    }
    sd="$(cd "$sd" && pwd -P)"
    if play_stock_firmware &&
       [[ -z "$(find "$sd" -mindepth 1 -maxdepth 1 -print -quit)" ]]; then
        if [[ -z "$factory_zip" && -t 0 ]]; then
            printf 'Factory SD ZIP for %s (Enter for blank card): ' "$machine"
            IFS= read -r factory_zip || true
        fi
        if [[ -n "$factory_zip" ]]; then
            play_factory_import
        fi
    fi
    mkdir -p "$data_dir/images"
    image="$data_dir/images/$machine-sd.img"
    local source_marker="$image.source" cached_source=""
    if [[ -f "$source_marker" ]]; then
        IFS= read -r cached_source < "$source_marker" || true
    fi
    if [[ ! -f "$image" || "$cached_source" != "$sd" ||
          -n "$(find "$sd" -newer "$image" -print -quit)" ]]; then
        "$here/mk-sd.sh" "$sd" "$image"
        printf '%s\n' "$sd" > "$source_marker"
    fi
    case "$sd" in *_rw) writeback=1 ;; *) snapshot=on ;; esac
    if (( writeback )); then
        snapshot_ref="$data_dir/sd-folder-snapshot-$$"
        touch "$snapshot_ref"
    fi
}

play_sd_writeback() {
    (( writeback )) || return 0
    local delete_flag="" device mountpoint export_dir
    # If the user changed the folder while QEMU ran, merge without deletions.
    if [[ -z "$(find "$sd" -newer "$snapshot_ref" -print -quit)" ]]; then
        delete_flag=--delete
    fi
    if [[ "$(uname -s)" == Darwin ]]; then
        device="$(hdiutil attach -nomount -imagekey diskimage-class=CRawDiskImage \
                  "$image" | awk 'NR == 1 {print $1}')"
        [[ -n "$device" ]] || { echo 'SD write-back mount failed' >&2; return 1; }
        if ! diskutil mount "$device" >/dev/null; then
            hdiutil detach "$device" >/dev/null 2>&1 || true
            return 1
        fi
        mountpoint="$(diskutil info "$device" | awk -F': *' '/Mount Point/ {print $2}')"
        if [[ -z "$mountpoint" || ! -d "$mountpoint" ]]; then
            hdiutil detach "$device" >/dev/null 2>&1 || true
            echo 'SD write-back mount point unavailable; folder untouched' >&2
            return 1
        fi
        rsync -rlt ${delete_flag:+$delete_flag} --exclude '._*' --exclude '.DS_Store' \
            --exclude '.fseventsd' --exclude '.Spotlight-V100' \
            --exclude '.Trashes' "$mountpoint/" "$sd/"
        diskutil unmount "$device" >/dev/null
        hdiutil detach "$device" >/dev/null
    else
        command -v mcopy >/dev/null || { echo 'Install mtools for SD write-back' >&2; return 1; }
        export_dir="$data_dir/sd-export-$$"
        mkdir -p "$export_dir"
        if ! mcopy -i "$image" -s -m '::*' "$export_dir/"; then
            rm -rf "$export_dir"
            echo 'Could not read SD image; folder untouched' >&2
            return 1
        fi
        rsync -rlt ${delete_flag:+$delete_flag} "$export_dir/" "$sd/"
        rm -rf "$export_dir"
    fi
    echo "Saved SD changes to $sd" >&2
    touch "$image"
}
