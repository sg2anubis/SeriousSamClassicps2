#!/usr/bin/env bash
# Builds and runs every draft's PC test, then compiles the drafts with the EE
# toolchain when it is installed. Nothing here touches the game build.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
trap 'rm -rf -- "$out"' EXIT
cxx=${CXX:-g++}
flags=(-std=c++17 -Wall -Wextra -Werror -no-pie -fsanitize=address,undefined)

"$cxx" "${flags[@]}" "$here/modules/test_ps2_arena.cpp" -o "$out/arena"
"$out/arena"
"$cxx" "${flags[@]}" "$here/modules/test_pad_rumble.cpp" "$here/modules/pad_rumble.cpp" -o "$out/rumble"
"$out/rumble"
(cd "$here/level-profile" && "$cxx" "${flags[@]}" test_level_profile.cpp -o "$out/profile"; "$out/profile")

"$cxx" "${flags[@]}" "$here/modules/test_fastlink_ring.cpp" -o "$out/ring"
"$out/ring"
"$cxx" "${flags[@]}" "$here/alloc-counter/test_alloc_counter.cpp" -o "$out/alloc"
"$out/alloc"

ee=${PS2DEV:-/usr/local/ps2dev}/ee/bin/mips64r5900el-ps2-elf-g++
sdk=${PS2SDK:-/usr/local/ps2dev/ps2sdk}
if [[ -x $ee ]]; then
    eeflags=(-D_EE -std=gnu++17 -O2 -Wall -Wextra -Werror -I"$sdk/ee/include" -I"$sdk/common/include")
    printf '#define PS2_ARENA_EE 1\n#include "ps2_arena.h"\n' > "$out/arena_ee.cpp"
    "$ee" "${eeflags[@]}" -I"$here/modules" -c "$out/arena_ee.cpp" -o "$out/arena_ee.o"
    "$ee" "${eeflags[@]}" -c "$here/modules/pad_rumble.cpp" -o "$out/rumble_ee.o"
    printf '#include "level_profile.h"\n' > "$out/profile_ee.cpp"
    "$ee" "${eeflags[@]}" -I"$here/level-profile" -c "$out/profile_ee.cpp" -o "$out/profile_ee.o"
    "$ee" "${eeflags[@]}" -c "$here/alloc-counter/alloc_counter.cpp" -o "$out/alloc_ee.o"
    echo "EE compile: ps2_arena.h, pad_rumble.cpp, level_profile.h, alloc_counter.cpp OK"
else
    echo "EE toolchain not found at $ee; skipped the EE compile"
fi
