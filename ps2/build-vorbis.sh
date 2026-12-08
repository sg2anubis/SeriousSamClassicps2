#!/usr/bin/env bash
set -euo pipefail

if [ "$#" -ne 1 ]; then
    echo "Usage: bash ps2/build-vorbis.sh <build-directory>" >&2
    exit 2
fi
: "${PS2DEV:?Set PS2DEV before building the EE libraries}"

mkdir -p "$1"
root=$(cd "$1" && pwd)
prefix="$root/prefix"
toolchain="$PS2DEV/share/ps2dev.cmake"

fetch_source() {
    local name=$1
    local revision=$2
    local source="$root/$name"
    if [ ! -e "$source" ]; then
        git init -q "$source"
        git -C "$source" fetch --depth 1 "https://github.com/xiph/$name.git" "$revision"
        git -C "$source" checkout --detach FETCH_HEAD
    fi
    if [ "$(git -C "$source" rev-parse HEAD)" != "$revision" ]; then
        echo "Unexpected $name revision in $source" >&2
        exit 1
    fi
}

build_library() {
    local name=$1
    shift
    cmake -S "$root/$name" -B "$root/$name-build" \
        -DCMAKE_TOOLCHAIN_FILE="$toolchain" -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix" \
        -DCMAKE_INSTALL_LIBDIR=lib -DBUILD_SHARED_LIBS=OFF \
        -DBUILD_TESTING=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=OFF "$@"
    cmake --build "$root/$name-build" --parallel 4 --target install
}

fetch_source ogg be05b13e98b048f0b5a0f5fa8ce514d56db5f822
fetch_source vorbis 0657aee69dec8508a0011f47f3b69d7538e9d262
build_library ogg
build_library vorbis -DOGG_LIBRARY="$prefix/lib/libogg.a" -DOGG_INCLUDE_DIR="$prefix/include"
printf 'Configure the engine with -DPS2_VORBIS_PREFIX=%s\n' "$prefix"
