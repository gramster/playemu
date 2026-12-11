#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Native PlayEmu launcher. Python is needed for tests/build tooling, not play.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
data_dir="${PLAYEMU_DATA_DIR:-$here/.build/user}"
config="$data_dir/settings.conf"
mkdir -p "$data_dir"

machine=play-rt
firmware_dir="$here/.build/firmware"
firmware_play_k66=""
firmware_play_rt=""
firmware_play_plus=""
sd_play="$data_dir/play-sdcard_rw"
sd_plus="$data_dir/plus-sdcard_rw"
zip_play=""
zip_plus=""
audio=1
usb_midi=0

# Settings are data, not executable shell code.
if [[ -f "$config" ]]; then
    while IFS='=' read -r key value; do
        case "$key" in
            machine) machine="$value" ;;
            firmware_dir) firmware_dir="$value" ;;
            firmware_play_k66) firmware_play_k66="$value" ;;
            firmware_play_rt) firmware_play_rt="$value" ;;
            firmware_play_plus) firmware_play_plus="$value" ;;
            sd_play) sd_play="$value" ;;
            sd_plus) sd_plus="$value" ;;
            zip_play) zip_play="$value" ;;
            zip_plus) zip_plus="$value" ;;
            audio) audio="$value" ;;
            usb_midi) usb_midi="$value" ;;
        esac
    done < "$config"
fi

save_config() {
    local temp="$config.tmp.$$"
    printf 'machine=%s\nfirmware_dir=%s\nfirmware_play_k66=%s\nfirmware_play_rt=%s\nfirmware_play_plus=%s\nsd_play=%s\nsd_plus=%s\nzip_play=%s\nzip_plus=%s\naudio=%s\nusb_midi=%s\n' \
        "$machine" "$firmware_dir" "$firmware_play_k66" "$firmware_play_rt" \
        "$firmware_play_plus" "$sd_play" "$sd_plus" "$zip_play" \
        "$zip_plus" "$audio" "$usb_midi" > "$temp"
    mv -f "$temp" "$config"
}

usage() {
    cat <<'USAGE'
Usage: ./run-panel.sh [play-k66|play-rt|play-plus] [options] [-- QEMU options]

  --menu                 Open the launcher menu (native dialogs on macOS)
  --firmware FILE        Use an owner-supplied .bin, .elf or .ppf image
  --firmware-dir DIR     Folder searched for model-named firmware images
  --sd DIR|IMAGE         Folder-backed SD card or raw FAT image
  --factory-zip FILE     Owner-downloaded factory SD ZIP; import on first use
  --audio | --no-audio   Enable or disable system audio
  --usb-midi             Expose CoreMIDI ports on macOS
  --headless             Run without the graphic window
  --help                 Show this help

Set PLAYEMU_DATA_DIR for settings and SD image cache. No firmware or factory
content is downloaded or shipped by PlayEmu.
USAGE
}

select_paths() {
    case "$machine" in
        play-k66) firmware="${firmware_override:-${firmware_play_k66:-$firmware_dir/play-k66.bin}}"
                  sd="${sd_override:-$sd_play}"; factory_zip="${zip_override:-$zip_play}" ;;
        play-rt)  firmware="${firmware_override:-${firmware_play_rt:-$firmware_dir/play-rt.bin}}"
                  sd="${sd_override:-$sd_play}"; factory_zip="${zip_override:-$zip_play}" ;;
        play-plus) firmware="${firmware_override:-${firmware_play_plus:-$firmware_dir/play-plus.bin}}"
                   sd="${sd_override:-$sd_plus}"; factory_zip="${zip_override:-$zip_plus}" ;;
        *) echo "Unknown Play model: $machine" >&2; exit 2 ;;
    esac
}

gui_menu() {
    local choice path selected
    while true; do
        choice="$(osascript -e 'choose from list {"Run emulator", "Device", "Firmware image", "Firmware folder", "SD folder or image", "Factory SD ZIP", "Toggle audio", "Toggle USB MIDI", "Quit"} with title "PlayEmu" with prompt "Choose a setting or run the emulator" default items {"Run emulator"}' 2>/dev/null || true)"
        case "$choice" in
            'Run emulator') break ;;
            Device)
                selected="$(osascript -e 'choose from list {"play-k66", "play-rt", "play-plus"} with title "Play device"' 2>/dev/null || true)"
                [[ "$selected" == false || -z "$selected" ]] || machine="$selected" ;;
            'Firmware image')
                path="$(osascript -e 'POSIX path of (choose file with prompt "Choose a Play firmware image")' 2>/dev/null || true)"
                if [[ -f "$path" ]]; then
                    case "$machine" in
                        play-k66) firmware_play_k66="$path" ;;
                        play-rt) firmware_play_rt="$path" ;;
                        play-plus) firmware_play_plus="$path" ;;
                    esac
                fi ;;
            'Firmware folder')
                path="$(osascript -e 'POSIX path of (choose folder with prompt "Choose the firmware images folder")' 2>/dev/null || true)"
                [[ ! -d "$path" ]] || firmware_dir="${path%/}" ;;
            'SD folder or image')
                selected="$(osascript -e 'choose from list {"Choose folder", "Choose raw image"} with title "SD card storage"' 2>/dev/null || true)"
                case "$selected" in
                    'Choose folder') path="$(osascript -e 'POSIX path of (choose folder with prompt "Choose an SD content folder")' 2>/dev/null || true)" ;;
                    'Choose raw image') path="$(osascript -e 'POSIX path of (choose file with prompt "Choose a FAT SD image")' 2>/dev/null || true)" ;;
                    *) path="" ;;
                esac
                if [[ -e "$path" ]]; then
                    if [[ "$machine" == play-plus ]]; then sd_plus="${path%/}";
                    else sd_play="${path%/}"; fi
                fi ;;
            'Factory SD ZIP')
                path="$(osascript -e 'POSIX path of (choose file of type {"zip"} with prompt "Choose the factory SD ZIP from your Polyend account")' 2>/dev/null || true)"
                if [[ -f "$path" ]]; then
                    if [[ "$machine" == play-plus ]]; then zip_plus="$path";
                    else zip_play="$path"; fi
                fi ;;
            'Toggle audio') audio=$((1-audio)) ;;
            'Toggle USB MIDI') usb_midi=$((1-usb_midi)) ;;
            Quit|false|'') exit 0 ;;
        esac
        save_config
    done
    save_config
}

terminal_menu() {
    local choice path
    while true; do
        select_paths
        printf '\nPlayEmu: %s\nFirmware: %s\nSD: %s\nAudio: %s  USB MIDI: %s\n' \
            "$machine" "$firmware" "$sd" "$audio" "$usb_midi"
        printf '1 Run  2 Device  3 Firmware image  4 Firmware folder\n'
        printf '5 SD folder/image  6 Factory ZIP  7 Audio  8 USB MIDI  9 Quit\n> '
        IFS= read -r choice || exit 0
        case "$choice" in
            1) break ;;
            2) printf 'Device (play-k66/play-rt/play-plus): '; IFS= read -r machine ;;
            3) printf 'Firmware image path: '; IFS= read -r path
               case "$machine" in
                   play-k66) firmware_play_k66="$path" ;;
                   play-rt) firmware_play_rt="$path" ;;
                   play-plus) firmware_play_plus="$path" ;;
               esac ;;
            4) printf 'Firmware folder path: '; IFS= read -r firmware_dir ;;
            5) printf 'SD folder or image path: '; IFS= read -r path
               if [[ "$machine" == play-plus ]]; then sd_plus="$path";
               else sd_play="$path"; fi ;;
            6) printf 'Factory SD ZIP path: '; IFS= read -r path
               if [[ "$machine" == play-plus ]]; then zip_plus="$path";
               else zip_play="$path"; fi ;;
            7) audio=$((1-audio)) ;;
            8) usb_midi=$((1-usb_midi)) ;;
            9) exit 0 ;;
        esac
        save_config
    done
    save_config
}

want_menu=0
headless=0
firmware_override="${PLAY_PANEL_FIRMWARE:-}"
sd_override="${PLAY_PANEL_CARD:-}"
zip_override=""
qemu_extra=()
while (( $# )); do
    case "$1" in
        play-k66|play-rt|play-plus) machine="$1"; shift ;;
        --menu) want_menu=1; shift ;;
        --firmware) firmware_override="${2:?--firmware needs a path}"; shift 2 ;;
        --firmware-dir) firmware_dir="${2:?--firmware-dir needs a path}"; shift 2 ;;
        --sd) sd_override="${2:?--sd needs a path}"; shift 2 ;;
        --factory-zip) zip_override="${2:?--factory-zip needs a path}"; shift 2 ;;
        --audio) audio=1; shift ;;
        --no-audio) audio=0; shift ;;
        --usb-midi) usb_midi=1; shift ;;
        --headless) headless=1; shift ;;
        --help|-h) usage; exit 0 ;;
        --) shift; qemu_extra=("$@"); break ;;
        *) echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done

if (( want_menu )); then
    if [[ "$(uname -s)" == Darwin ]]; then gui_menu;
    elif [[ -t 0 ]]; then terminal_menu;
    else echo 'The menu needs a terminal' >&2; exit 1; fi
fi
select_paths

qemu="${PLAY_PANEL_QEMU:-$here/.qemu-src/build/qemu-system-arm}"
export PLAY_SKIN_PATH="${PLAY_SKIN_PATH:-$here/skin/faceplate.rgb.zlib}"
for path in "$qemu" "$firmware" "$PLAY_SKIN_PATH"; do
    [[ -f "$path" ]] || { echo "Missing input: $path" >&2; exit 1; }
done
if [[ "$firmware" == *.ppf ]]; then
    extractor="$here/.build/ppf-extract"
    [[ -x "$extractor" ]] || {
        echo 'Build the native PPF extractor: make .build/ppf-extract' >&2; exit 1;
    }
    mkdir -p "$data_dir/firmware"
    "$extractor" "$firmware" "$data_dir/firmware" >&2
    firmware="$data_dir/firmware/$machine.bin"
    [[ -f "$firmware" ]] || { echo "PPF has no $machine image" >&2; exit 1; }
fi
mkdir -p "$data_dir/play-sdcard_rw" "$data_dir/plus-sdcard_rw"
. "$here/sd-folder.sh"
play_sd_setup
mkdir -p "$data_dir/qemu-tmp"
export TMPDIR="$data_dir/qemu-tmp"

case "$(uname -s)" in Darwin) display=cocoa,show-cursor=on,zoom-to-fit=on ;; *) display=sdl ;; esac
(( headless )) && display=none
cmd=("$qemu" -M "$machine" -display "$display" -monitor none
     -kernel "$firmware" -drive "if=sd,format=raw,file=$image,snapshot=$snapshot")
if (( audio )); then
    case "$(uname -s)" in Darwin) driver=coreaudio ;; Linux) driver=pa ;; *) driver=none ;; esac
    if [[ "$driver" != none ]]; then
        cmd[2]="$machine,audiodev=play"
        cmd+=(-audiodev "$driver,id=play,out.buffer-length=30000,out.buffer-count=8")
        export PLAY_AUDIO_PREFILL=8192
    fi
fi

bridge_pid=""
midi_prefix=""
cleanup() {
    if [[ -n "$bridge_pid" ]]; then
        kill "$bridge_pid" 2>/dev/null || true
        wait "$bridge_pid" 2>/dev/null || true
    fi
    if [[ -n "$midi_prefix" ]]; then
        rm -f "$midi_prefix.in" "$midi_prefix.out"
    fi
    if [[ -n "$snapshot_ref" ]]; then rm -f "$snapshot_ref"; fi
}
trap cleanup EXIT
if (( usb_midi )); then
    bridge="$here/.build/usb_midi_coremidi"
    [[ "$(uname -s)" == Darwin && -x "$bridge" ]] || {
        echo 'USB CoreMIDI requires macOS and make midi-bridge' >&2; exit 1;
    }
    midi_prefix="$data_dir/$machine-midi-$$"
    mkfifo "$midi_prefix.in" "$midi_prefix.out"
    "$bridge" "$midi_prefix" "PlayEmu $machine" &
    bridge_pid=$!
    cmd+=(-serial "pipe:$midi_prefix")
else
    cmd+=(-serial none)
fi

echo "PlayEmu: $machine firmware=$firmware SD=$image" >&2
set +u  # macOS Bash 3.2 treats an empty array expansion as unbound.
"${cmd[@]}" "${qemu_extra[@]}"
set -u
play_sd_writeback
