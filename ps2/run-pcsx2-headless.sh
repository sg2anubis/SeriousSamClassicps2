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
play_cycles=1
default_limit=45
case "$play_smoke" in
    "") ;;
    techtest|hatshepsut)
        command -v xdotool >/dev/null
        default_limit=120
        ;;
    hatshepsut-stress)
        command -v xdotool >/dev/null
        play_cycles=${PCSX2_PLAY_CYCLES:-12}
        if [[ ! $play_cycles =~ ^[1-9][0-9]*$ ]]; then
            echo "PCSX2_PLAY_CYCLES must be a positive integer" >&2
            exit 2
        fi
        default_limit=$((60 + 45 * play_cycles))
        ;;
    *)
        echo "PCSX2_PLAY_SMOKE must be techtest, hatshepsut or hatshepsut-stress" >&2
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
RLeft = Keyboard/A
R1 = Keyboard/F
Square = Keyboard/Space
Select = Keyboard/Q
Start = Keyboard/Return
INI
fi

xvfb-run -a -s '-screen 0 640x480x24' \
    env XDG_CONFIG_HOME="$run/config" LIBGL_ALWAYS_SOFTWARE=1 \
    bash -s -- "$pcsx2" "$elf" "$run" "$4" "${5:-$4}" "$limit" "$play_smoke" "$play_cycles" <<'RUN'
set -euo pipefail
exe=$1
elf=$2
run=$3
success=$4
capture=$5
limit=$6
play_smoke=$7
play_cycles=$8

boot=(-elf "$elf")
if [[ ${PCSX2_MEDIA:-elf} == disc ]]; then boot=(-fastboot "$elf"); fi
speed=()
if [[ ${PCSX2_FAST_SMOKE:-0} == 1 ]]; then speed=(-unlimited); fi
timeout --kill-after=3s "${limit}s" "$exe" -nogui "${speed[@]}" "${boot[@]}" -logfile "$run/emu.log" > "$run/host.log" 2>&1 &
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
    local count
    local expected=${2:-1}
    while kill -0 "$pid" 2>/dev/null; do
        count=$(grep -cF -- "$1" "$run/emu.log" 2>/dev/null || true)
        if (( count >= expected )); then return 0; fi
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

reload_checkpoint() {
    local loading loaded attempt
    loading=$(grep -cF 'SSPS2 PLAY: loading checkpoint' "$run/emu.log" || true)
    loaded=$(grep -cF 'SSPS2 PLAY: checkpoint loaded' "$run/emu.log" || true)
    for attempt in 1 2 3; do
        hold_key q 0.85
        sleep 0.4
        if (( $(grep -cF 'SSPS2 PLAY: loading checkpoint' "$run/emu.log" || true) > loading )); then
            wait_marker "SSPS2 PLAY: checkpoint loaded" "$((loaded + 1))"
            return
        fi
    done
    echo "Select input did not start a checkpoint reload" >&2
    return 1
}

exit_play() {
    local attempt
    for attempt in 1 2 3; do
        hold_key Return 0.65
        if grep -qF 'SSPS2 PLAY: final health' "$run/emu.log"; then return 0; fi
        sleep 0.6
        if grep -qF 'SSPS2 PLAY: final health' "$run/emu.log"; then return 0; fi
    done
    echo "Start input did not exit gameplay" >&2
    return 1
}

skip_intro() {
    local shot
    for shot in 1 2 3 4 5 6; do
        hold_key space 0.18
        sleep 0.35
    done
}

stress_combat() {
    local cycle stride
    for ((cycle = 1; cycle <= play_cycles; ++cycle)); do
        skip_intro
        wait_marker "SSPS2 PLAY: first-person model rendered"
        xdotool keydown w keydown f
        sleep 5
        xdotool keyup w
        sleep 5
        xdotool keyup f
        for stride in 1 2 3; do
            hold_key w 0.8
            hold_key f 0.8
        done
        hold_key d 0.65
        hold_key a 0.65
        if (( cycle < play_cycles )); then
            if [[ ${PCSX2_FAST_SMOKE:-0} != 1 ]]; then reload_checkpoint; fi
            sleep 0.6
        fi
        printf 'Completed Hatshepsut combat pass %s of %s\n' "$cycle" "$play_cycles"
    done
}

drive_play() {
    wait_marker "SSPS2 PLAY: input ready"
    local window
    local title
    title=$(basename "$elf" .elf)
    if [[ ${PCSX2_MEDIA:-elf} == disc ]]; then title='SeriousSam|SSAM|PCSX2'; fi
    window=$(xdotool search --onlyvisible --name "$title" | tail -1)
    xdotool windowfocus --sync "$window"
    if [[ $play_smoke == hatshepsut-stress ]]; then
        stress_combat
        exit_play
        return
    fi
    if [[ $play_smoke == hatshepsut ]]; then
        skip_intro
    fi
    wait_marker "SSPS2 PLAY: first-person model rendered"
    hold_key w 0.9
    hold_key d 0.65
    hold_key f 0.5
    if [[ $play_smoke == hatshepsut ]]; then
        if [[ ${PCSX2_FAST_SMOKE:-0} != 1 ]]; then reload_checkpoint; fi
        sleep 0.5
        skip_intro
        hold_key w 0.9
    fi
    exit_play
}

if [[ -n $play_smoke ]]; then
    drive_play > "$run/input.log" 2>&1 &
    driver=$!
fi

captured=false
while kill -0 "$pid" 2>/dev/null; do
    if [[ -n $driver ]] && ! kill -0 "$driver" 2>/dev/null; then
        if ! wait "$driver"; then
            cat "$run/input.log" >&2
            exit 1
        fi
        driver=
    fi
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
            if [[ -n $driver ]]; then wait "$driver"; fi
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
