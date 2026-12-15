#!/usr/bin/env bash
# Usage: run.sh ISO SYMBOLS USB_TEMPLATE OUTPUT_DIR EE|VU1 PINE_SLOT
set -euo pipefail
[[ $# == 6 && ( $5 == EE || $5 == VU1 ) && $6 =~ ^[0-9]+$ ]] || exit 2
here=$(cd "$(dirname "$0")" && pwd)
iso=$(realpath -e "$1")
symbols=$(realpath -e "$2")
usb=$(realpath -e "$3")
bios=$(realpath -e "${PS2_BIOS:?Set PS2_BIOS}")
emu=$(realpath -e "${PCSX2:?Set PCSX2}")
mkdir "$4"
cd "$4"
mkdir -p config/PCSX2/{bios,inis} tmp
export XDG_CONFIG_HOME="$PWD/config" TMPDIR="$PWD/tmp" LIBGL_ALWAYS_SOFTWARE=1
ln -s "$bios" config/PCSX2/bios/ps2.bin
cp "$usb" usb.img
sed -e "s@USB_IMAGE@$PWD/usb.img@" -e "s/PINE_SLOT/$6/" "$here/pcsx2.ini" > config/PCSX2/inis/PCSX2.ini
sha256sum "$iso" > iso.sha256
xvfb-run -a -s '-screen 0 640x480x24' timeout 300 python3 "$here/route.py" "$emu" "$iso" "$symbols" "$5" "$6"
python3 "$here/read-fat-log.py" usb.img > usb.log
python3 "$here/check.py" "$5" .
