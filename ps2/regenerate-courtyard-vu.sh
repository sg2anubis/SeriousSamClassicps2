#!/usr/bin/env bash
set -euo pipefail

cd -- "$(dirname -- "$0")"
source_dir=$PWD
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
cd "$stage"
for program in courtyard_vu1 courtyard_xgkick; do
    dvp-as -o "$program.o" "$source_dir/$program.dsm"
    dvp-objcopy -I elf32-little -O binary -j .vutext "$program.o" "$program.bin"
    xxd -i "$program.bin" | sed '1s/^unsigned char/constexpr unsigned char/; $d' \
        > "$source_dir/${program}_program.h"
done
