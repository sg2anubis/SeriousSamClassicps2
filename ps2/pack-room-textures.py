#!/usr/bin/env python3
"""Pack native GS texels captured from the matching PS2 game data."""
import argparse
import struct
from pathlib import Path


CAPTURE_HEADER = struct.Struct("<9I")
ENTRY = struct.Struct("<128s9I")
PACK_HEADER = struct.Struct("<4sII")
SECTOR = 2048
BYTES_PER_TEXEL = {0: 4, 2: 2, 19: 1}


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


def write_pack(destination, textures, zone_count=0):
    table_end = PACK_HEADER.size + len(textures) * ENTRY.size
    if zone_count:
        zone_size = sum(align_sector(len(data)) for _, _, data in textures[:zone_count])
        if zone_size > 1024 * 1024:
            raise ValueError("The texture zone exceeds 1 MiB")
        table_end += 8
    start = align_sector(table_end)
    offset = start
    with destination.open("xb") as stream:
        stream.write(PACK_HEADER.pack(b"TEX1", 2 if zone_count else 1, len(textures)))
        if zone_count:
            stream.write(struct.pack("<2I", start, zone_size))
        for name, metadata, data in textures:
            stream.write(ENTRY.pack(name, *metadata, offset))
            offset = align_sector(offset + len(data))
        for _, metadata, data in textures:
            width, height, psm, _, _, _, texels, _ = metadata
            payload = width * height * BYTES_PER_TEXEL[psm]
            if not 0 < payload <= texels:
                raise ValueError("Texture payload exceeds its padded GS allocation")
            stream.seek(align_sector(stream.tell()))
            stream.write(data[:payload])
            stream.write(bytes(texels - payload))
            stream.write(data[texels:])


def read_pack(source):
    with source.open("rb") as stream:
        magic, version, count = PACK_HEADER.unpack(stream.read(PACK_HEADER.size))
        if magic != b"TEX1" or version != 1 or not 0 < count <= 512:
            raise ValueError("Expected an existing TEX1 version 1 texture pack")
        entries = [ENTRY.unpack(stream.read(ENTRY.size)) for _ in range(count)]
        textures = []
        for name, *metadata, offset in entries:
            stream.seek(offset)
            size = sum(metadata[-2:])
            data = stream.read(size)
            if len(data) != size:
                raise ValueError("Incomplete texture payload")
            textures.append((name.split(b"\0", 1)[0], metadata, data))
    return textures


def prioritize_zone(textures, manifest):
    requested = set()
    for line in manifest.read_bytes().splitlines():
        if b"SSPS2 POOL ASSET: " in line:
            psm, name = line.split(b"SSPS2 POOL ASSET: ", 1)[1].split(maxsplit=1)
            requested.add((name.lower(), int(psm)))
    zone, remaining = [], []
    for texture in textures:
        name, metadata, _ = texture
        target = zone if (name.lower(), metadata[2]) in requested else remaining
        target.append(texture)
    if not zone or len(zone) != len(requested):
        raise ValueError("The pool manifest must match textures in the pack")
    return zone + remaining, len(zone)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--pool-manifest", type=Path,
                        help="Repack a TEX1 pack using pool asset requests from a runtime log")
    args = parser.parse_args()
    if args.pool_manifest:
        textures, zone_count = prioritize_zone(read_pack(args.capture), args.pool_manifest)
        write_pack(args.output, textures, zone_count)
    else:
        write_pack(args.output, read_capture(args.capture))
