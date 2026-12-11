#!/usr/bin/env python3
"""Pack native GS texels captured from the matching PS2 game data."""
import argparse
import struct
from pathlib import Path


CAPTURE_HEADER = struct.Struct("<9I")
ENTRY = struct.Struct("<128s9I")
PACK_HEADER = struct.Struct("<4sII")
SECTOR = 2048


def align_sector(offset):
    return (offset + SECTOR - 1) // SECTOR * SECTOR


def read_capture(source):
    result = {}
    with source.open("rb") as stream:
        while header := stream.read(CAPTURE_HEADER.size):
            if len(header) != CAPTURE_HEADER.size:
                raise ValueError("Incomplete texture header")
            length, *metadata = CAPTURE_HEADER.unpack(header)
            size = sum(metadata[-2:])
            if not 0 < length < 128 or not 0 < size <= 128 * 128 * 4 + 1024:
                raise ValueError("Texture dimensions or name exceed the pack limits")
            name = stream.read(length)
            data = stream.read(size)
            if len(name) != length or len(data) != size or b"\0" in name:
                raise ValueError("Incomplete texture record")
            result[(name.lower(), metadata[2])] = (name, metadata, data)
    if not 0 < len(result) <= 512:
        raise ValueError("Expected 1 to 512 captured textures")
    return sorted(result.values())


def write_pack(destination, textures):
    offset = align_sector(PACK_HEADER.size + len(textures) * ENTRY.size)
    with destination.open("xb") as stream:
        stream.write(PACK_HEADER.pack(b"TEX1", 1, len(textures)))
        for name, metadata, data in textures:
            stream.write(ENTRY.pack(name, *metadata, offset))
            offset = align_sector(offset + len(data))
        for _, _, data in textures:
            stream.seek(align_sector(stream.tell()))
            stream.write(data)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    write_pack(args.output, read_capture(args.capture))
