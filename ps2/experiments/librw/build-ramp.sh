#!/usr/bin/env bash
set -euo pipefail

if (( $# < 4 || $# > 5 )); then
  echo "Usage: $0 LIBRW_ROOT FREESCE_ROOT CAPTURE BUILD_DIR [ramp|courtyard]" >&2
  exit 2
fi

source_dir=$(cd -- "$(dirname -- "$0")" && pwd)
librw=$(realpath -e -- "$1")
sdk=$(realpath -e -- "$2")
capture=$(realpath -e -- "$3")
mkdir -p -- "$4"
out=$(realpath -e -- "$4")
export FREESCE="$sdk"
export FREESCE_GCC="${FREESCE_GCC:-$sdk/ee/gcc}"
compiler="$FREESCE_GCC/bin/ee-g++"
rw_archive="$librw/lib/ps2/Debug/librw.a"
sdk_lib="$sdk/ee/lib"
ctorgen="$sdk/ee/bin/ctorgen"

case "${5:-ramp}" in
  ramp)
    python3 "$source_dir/embed-ramp.py" "$capture" "$out/ramp-capture.inc"
    source=ramp.cpp
    target=serioussam-librw-ramp.elf
    ;;
  courtyard)
    uv_args=()
    if [[ -n ${LIBRW_UV_TEXELS:-} ]]; then uv_args=(--uv-limit "$LIBRW_UV_TEXELS"); fi
    python3 "$source_dir/embed-courtyard.py" "$capture" "$out/courtyard-data.inc" "${uv_args[@]}"
    source=courtyard-librw.cpp
    target=serioussam-librw-courtyard.elf
    ;;
  *) echo "Unknown replay: $5" >&2; exit 2 ;;
esac
"$compiler" -Os -mno-abicalls -G0 -DRW_PS2 -fno-common -fno-exceptions \
  -I"$librw" -I"$sdk/ee/include" -I"$out" -c "$source_dir/$source" -o "$out/replay.o"
NM="$FREESCE_GCC/bin/ee-nm" "$ctorgen" "$out/replay.o" "$rw_archive" > "$out/ctors.s"
"$compiler" -c "$out/ctors.s" -o "$out/ctors.o"
"$compiler" -o "$out/$target" -nostdlib \
  "$sdk_lib/crt0.o" "$sdk_lib/crti.o" "$sdk_lib/crtbegin.o" \
  "$out/ctors.o" "$out/replay.o" "$rw_archive" \
  -Wl,--start-group "$sdk_lib/libgraph.a" "$sdk_lib/libdma.a" \
  "$sdk_lib/libpc.a" "$sdk_lib/libkernl.a" -lc -lm -lgcc -Wl,--end-group \
  "$sdk_lib/crtend.o" "$sdk_lib/crtn.o" -T "$sdk_lib/app.cmd" -L"$sdk_lib"
