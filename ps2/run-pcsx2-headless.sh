#!/usr/bin/env bash
set -euo pipefail

if (( $# < 4 || $# > 5 )); then
    echo "Usage: bash $0 BIOS ELF OUTPUT_DIR SUCCESS_MARKER [CAPTURE_MARKER]" >&2
    exit 2
fi

bios=$(realpath -e -- "$1")
elf=$(realpath -e -- "$2")
pcsx2=$(command -v "${PCSX2_BIN:-pcsx2}")
limit=${PCSX2_TIMEOUT_SECONDS:-45}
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
if [[ ${PCSX2_HOSTFS:-0} == 1 ]]; then
    printf '\n[EmuCore]\nHostFs = true\n' >> "$profile/inis/PCSX2.ini"
fi

xvfb-run -a -s '-screen 0 640x480x24' \
    env XDG_CONFIG_HOME="$run/config" LIBGL_ALWAYS_SOFTWARE=1 \
    bash -s -- "$pcsx2" "$elf" "$run" "$4" "${5:-$4}" "$limit" <<'RUN'
set -euo pipefail
exe=$1
elf=$2
run=$3
success=$4
capture=$5
limit=$6

timeout --kill-after=3s "${limit}s" "$exe" -nogui -elf "$elf" -logfile "$run/emu.log" > "$run/host.log" 2>&1 &
pid=$!
cleanup() {
    kill "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
}
trap cleanup EXIT

captured=false
while kill -0 "$pid" 2>/dev/null; do
    if ! "$captured" && grep -qF -- "$capture" "$run/emu.log" 2>/dev/null; then
        sleep 0.4
        xwd -root -silent -out "$run/frame.xwd"
        captured=true
    fi
    if grep -qF -- "$success" "$run/emu.log" 2>/dev/null; then
        grep -F -- "$success" "$run/emu.log"
        exit 0
    fi
    sleep 0.1
done

echo "PCSX2 did not log the expected marker: $success" >&2
tail -n 15 "$run/host.log" >&2
exit 1
RUN
