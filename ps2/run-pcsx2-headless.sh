#!/usr/bin/env bash
set -euo pipefail

if (( $# < 4 || $# > 5 )); then
    echo "Usage: bash $0 BIOS ELF OUTPUT_DIR SUCCESS_MARKER [CAPTURE_MARKER]" >&2
    exit 2
fi

bios=$(realpath -e -- "$1")
elf=$(realpath -e -- "$2")
pcsx2=$(command -v "${PCSX2_BIN:-pcsx2}")
play_smoke=${PCSX2_PLAY_SMOKE:-}
default_limit=45
case "$play_smoke" in
    "") ;;
    techtest|hatshepsut)
        command -v xdotool >/dev/null
        default_limit=120
        ;;
    *)
        echo "PCSX2_PLAY_SMOKE must be techtest or hatshepsut" >&2
        exit 2
        ;;
esac
limit=${PCSX2_TIMEOUT_SECONDS:-$default_limit}
if [[ ! $limit =~ ^[1-9][0-9]*$ ]]; then
    echo "PCSX2_TIMEOUT_SECONDS must be a positive integer" >&2
    exit 2
fi
mkdir -p -- "$3"
run=$(mktemp -d "$(realpath -- "$3")/pcsx2-XXXXXX")
echo "PCSX2 results: $run"

profile="$run/config/PCSX2"
mkdir -p "$profile/inis" "$profile/bios"
ln -s -- "$bios" "$profile/bios/ps2.bin"
cat > "$profile/inis/PCSX2.ini" <<'INI'
[UI]
SettingsVersion = 1
SetupWizardIncomplete = false
StartFullscreen = false

[Filenames]
BIOS = ps2.bin

[Logging]
EnableFileLogging = true
EnableEEConsole = true

[SPU2/Output]
Backend = Null

[EmuCore/GS]
OsdMessagesPos = 0
INI
if [[ ${PCSX2_HOSTFS:-0} == 1 || -n $play_smoke ]]; then
    printf '\n[EmuCore]\nHostFs = true\n' >> "$profile/inis/PCSX2.ini"
fi
if [[ -n $play_smoke ]]; then
    cat >> "$profile/inis/PCSX2.ini" <<'INI'

[Pad1]
Type = DualShock2
LUp = Keyboard/W
RRight = Keyboard/D
R1 = Keyboard/F
Square = Keyboard/Space
Select = Keyboard/Q
Start = Keyboard/Return
INI
fi

xvfb-run -a -s '-screen 0 640x480x24' \
    env XDG_CONFIG_HOME="$run/config" LIBGL_ALWAYS_SOFTWARE=1 \
    bash -s -- "$pcsx2" "$elf" "$run" "$4" "${5:-$4}" "$limit" "$play_smoke" <<'RUN'
set -euo pipefail
exe=$1
elf=$2
run=$3
success=$4
capture=$5
limit=$6
play_smoke=$7

timeout --kill-after=3s "${limit}s" "$exe" -nogui -elf "$elf" -logfile "$run/emu.log" > "$run/host.log" 2>&1 &
pid=$!
driver=
cleanup() {
    if [[ -n $driver ]]; then
        kill "$driver" 2>/dev/null || true
        wait "$driver" 2>/dev/null || true
    fi
    kill "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
}
trap cleanup EXIT

wait_marker() {
    while kill -0 "$pid" 2>/dev/null; do
        grep -qF -- "$1" "$run/emu.log" 2>/dev/null && return 0
        sleep 0.1
    done
    echo "PCSX2 exited before logging $1" >&2
    return 1
}

hold_key() {
    xdotool keydown "$1"
    sleep "$2"
    xdotool keyup "$1"
}

skip_intro() {
    local shot
    for shot in 1 2 3 4 5 6; do
        hold_key space 0.18
        sleep 0.35
    done
}

drive_play() {
    wait_marker "SSPS2 PLAY: input ready"
    local window
    window=$(xdotool search --onlyvisible --name "$(basename "$elf" .elf)" | tail -1)
    xdotool windowfocus --sync "$window"
    if [[ $play_smoke == hatshepsut ]]; then
        skip_intro
    fi
    wait_marker "SSPS2 PLAY: first-person model rendered"
    hold_key w 0.9
    hold_key d 0.65
    hold_key f 0.5
    if [[ $play_smoke == hatshepsut ]]; then
        hold_key q 0.6
        wait_marker "SSPS2 PLAY: checkpoint loaded"
        sleep 0.5
        skip_intro
        hold_key w 0.9
    fi
    hold_key Return 0.35
}

if [[ -n $play_smoke ]]; then
    drive_play > "$run/input.log" 2>&1 &
    driver=$!
fi

captured=false
while kill -0 "$pid" 2>/dev/null; do
    if [[ -n $play_smoke ]] && grep -qE 'TLB Miss|SSPS2(: fatal error| .*: FAIL)' "$run/emu.log" 2>/dev/null; then
        grep -E 'TLB Miss|SSPS2(: fatal error| .*: FAIL)' "$run/emu.log" >&2
        exit 1
    fi
    if ! "$captured" && grep -qF -- "$capture" "$run/emu.log" 2>/dev/null; then
        sleep 0.4
        xwd -root -silent -out "$run/frame.xwd"
        captured=true
    fi
    if grep -qF -- "$success" "$run/emu.log" 2>/dev/null; then
        if [[ -n $play_smoke ]]; then
            grep -F 'SSPS2 PLAY: in-game HUD rendered' "$run/emu.log"
            grep -F 'SSPS2 PLAY: final health' "$run/emu.log"
            wait "$driver"
            driver=
        fi
        grep -F -- "$success" "$run/emu.log"
        exit 0
    fi
    sleep 0.1
done

echo "PCSX2 did not log the expected marker: $success" >&2
tail -n 15 "$run/host.log" >&2
exit 1
RUN
