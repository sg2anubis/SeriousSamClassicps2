#!/usr/bin/env bash
# Make a bootable PS2 CD image from an ELF and a user-owned Hatshepsut fixture.
set -euo pipefail

if (( $# < 5 || $# > 6 )); then
    printf 'Usage: %s ELF FIXTURE_DIR OUTPUT_ISO SSAM_NNN.NN VOLUME_LABEL [LIBRW_LICENSE]\n' "$0" >&2
    exit 2
fi

elf=$(realpath -e -- "$1")
fixture=$(realpath -e -- "$2")
iso=$(realpath -m -- "$3")
disc_id=$4
volume=$5
if [[ ! $disc_id =~ ^SSAM_[0-9]{3}\.[0-9]{2}$ || ! $volume =~ ^[A-Z0-9_]{1,32}$ ]]; then
    printf 'Use an SSAM_NNN.NN disc ID and a 1-32 character uppercase volume label.\n' >&2
    exit 2
fi
if [[ -e $iso ]]; then
    printf 'Output already exists: %s\n' "$iso" >&2
    exit 2
fi

stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
ln -s -- "$elf" "$stage/$disc_id"
for pair in '1_00c.gro GAME.GRO' '1_00_music.gro MUSIC.GRO' '1_00c_scripts.gro SCRIPTS.GRO' 'audsrv.irx AUDSRV.IRX'; do
    read -r source destination <<< "$pair"
    ln -s -- "$(realpath -e -- "$fixture/$source")" "$stage/$destination"
done
if (( $# == 6 )); then
    ln -s -- "$(realpath -e -- "$6")" "$stage/LIBRW.TXT"
fi
if [[ -f $fixture/MUSIC.PAK ]]; then
    ln -s -- "$fixture/MUSIC.PAK" "$stage/MUSIC.PAK"
fi
if [[ -f $fixture/SFXBANK.PAK ]]; then
    ln -s -- "$fixture/SFXBANK.PAK" "$stage/SFXBANK.PAK"
fi
if [[ -f $fixture/ROOMTEX.PAK ]]; then
    ln -s -- "$fixture/ROOMTEX.PAK" "$stage/ROOMTEX.PAK"
fi
if [[ -f $fixture/ROOMSWZ.PAK ]]; then
    ln -s -- "$fixture/ROOMSWZ.PAK" "$stage/ROOMSWZ.PAK"
fi
if [[ -f $fixture/runtime-world.txt ]]; then
    ln -s -- "$fixture/runtime-world.txt" "$stage/WORLD.TXT"
fi

python3 - "$fixture" "$stage" <<'PY'
from pathlib import Path
import os
import sys
from zipfile import ZIP_DEFLATED, ZIP_STORED, ZipFile

fixture, stage = map(Path, sys.argv[1:])
level = 'Levels/01_Hatshepsut.wld'
compression = ZIP_STORED if os.environ.get('SSPS2_STORE_LEVEL') == '1' else ZIP_DEFLATED
with ZipFile(stage / 'LEVELS.GRO', 'w', compression=compression, compresslevel=9) as archive:
    archive.write(fixture / level, level)
PY
printf 'BOOT2 = cdrom0:\\%s;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n' "$disc_id" > "$stage/SYSTEM.CNF"
image_tool=$(command -v genisoimage || command -v mkisofs)
"$image_tool" -quiet -f -iso-level 1 -udf -V "$volume" -o "$iso" "$stage"
sha256sum -- "$iso"
