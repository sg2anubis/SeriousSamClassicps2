"""Extract the resolved default VU1 program from a librw PS2 ELF."""
import argparse
from pathlib import Path
import struct
import subprocess


def read_program(elf, nm):
    symbols = {}
    for line in subprocess.check_output([nm, str(elf)], text=True).splitlines():
        fields = line.split()
        if len(fields) == 3 and fields[2] in ("vu1_default", "vu1_default_desc"):
            symbols[fields[2]] = int(fields[0], 16)

    data = elf.read_bytes()
    if data[:7] != b"\x7fELF\x01\x01\x01":
        raise ValueError("Expected a little-endian ELF32 executable")
    start = symbols["vu1_default"]
    end = symbols["vu1_default_desc"]
    if not 16 < end - start <= 16 + 16 * 1024 or start % 16 or end % 16:
        raise ValueError("Unexpected librw VU program extent")

    phoff, = struct.unpack_from("<I", data, 28)
    stride, count = struct.unpack_from("<HH", data, 42)
    for i in range(count):
        kind, offset, address, _, size = struct.unpack_from("<5I", data, phoff + i * stride)
        if kind == 1 and address <= start < end + 16 <= address + size:
            begin = offset + start - address
            desc = offset + end - address
            break
    else:
        raise ValueError("VU program is outside loaded segments")

    tag, = struct.unpack_from("<I", data, begin)
    if tag != 0x60000000 | ((desc - begin) // 16 - 1):
        raise ValueError("Unexpected VU program DMA return tag")
    projection, buffer, _, _ = struct.unpack_from("<4I", data, desc)
    if projection % 8 or not 0 < buffer < 0x3D0:
        raise ValueError("Unexpected librw draw descriptor")

    stream = [0, 0, *struct.unpack_from(f"<{(desc - begin - 8) // 4}I", data, begin + 8)]
    cursor = instruction = 0
    while cursor < len(stream):
        command = stream[cursor]
        cursor += 1
        if not command:
            continue
        if command >> 24 != 0x4A or (command & 0xFFFF) != instruction:
            raise ValueError("Unexpected VIF command in VU upload")
        size = ((command >> 16) & 0xFF) or 256
        instruction += size
        cursor += size * 2
    if cursor != len(stream) or instruction > 2048 or projection // 8 >= instruction:
        raise ValueError("Invalid VU program length")
    return stream, projection // 8, buffer


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--nm", required=True)
    args = parser.parse_args()
    stream, entry, buffer = read_program(args.elf, args.nm)
    lines = [
        "// librw default VU1 pipeline. See ps2/experiments/librw/LICENSE.librw.",
        f"constexpr unsigned ProjectionEntry = {entry};",
        f"constexpr unsigned OutputAddress = {buffer};",
        "alignas(16) constexpr u32 Program[] = {",
    ]
    for start in range(0, len(stream), 8):
        lines.append("  " + ", ".join(f"0x{word:08x}u" for word in stream[start:start + 8]) + ",")
    lines.append("};")
    args.out.write_text("\n".join(lines) + "\n", encoding="ascii")


if __name__ == "__main__":
    main()
