#!/usr/bin/env python3
"""Pack native GS texels captured from the matching PS2 game data."""
import argparse
import struct
from pathlib import Path
from zipfile import ZipFile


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


def write_pack(destination, textures, zone_count=0, payload_order=None):
    if payload_order is None:
        payload_order = list(range(len(textures)))
    if sorted(payload_order) != list(range(len(textures))):
        raise ValueError("Expected a permutation of texture indices")
    ordered = [textures[i] for i in payload_order]
    table_end = PACK_HEADER.size + len(textures) * ENTRY.size
    if zone_count:
        zone_size = sum(align_sector(len(data)) for _, _, data in ordered[:zone_count])
        if zone_size > 1024 * 1024:
            raise ValueError("The texture zone exceeds 1 MiB")
        table_end += 8
    start = align_sector(table_end)
    offset = start
    with destination.open("xb") as stream:
        stream.write(PACK_HEADER.pack(b"TEX1", 2 if zone_count else 1, len(textures)))
        if zone_count:
            stream.write(struct.pack("<2I", start, zone_size))
        # The sector 33 prewarm list indexes the table, independent of disc order.
        records = [None] * len(textures)
        for i in payload_order:
            name, metadata, data = textures[i]
            records[i] = ENTRY.pack(name, *metadata, offset)
            offset = align_sector(offset + len(data))
        stream.writelines(records)
        for _, metadata, data in ordered:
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
        if magic != b"TEX1" or version not in (1, 2) or not 0 < count <= 512:
            raise ValueError("Expected an existing TEX1 version 1 or 2 texture pack")
        if version == 2:
            stream.read(8)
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


def convert_v4_texture(name, source, psm):
    if source[:12] != b"TVER\x04\0\0\0TDAT" or source[36:40] != b"FRMS":
        raise ValueError(f"{name}: expected a native version 4 texture")
    flags, mex_width, mex_height, _, first_mip, frames = struct.unpack_from("<6I", source, 12)
    if first_mip >= 24 or frames != 1:
        raise ValueError(f"{name}: only static source textures are supported")
    src_width, src_height = mex_width >> first_mip, mex_height >> first_mip
    if any(n < 8 or n > 1024 or n & (n - 1) for n in (src_width, src_height)):
        raise ValueError(f"{name}: unsupported source dimensions")
    has_alpha = bool(flags & 1)
    stride = 4 if has_alpha else 3
    if len(source) < 40 + src_width * src_height * stride:
        raise ValueError(f"{name}: truncated texture")
    width, height = min(src_width, 128), min(src_height, 128)
    if psm not in (0, 2) or width < 32 or height < (64 if psm == 2 else 32):
        raise ValueError(f"{name}: unsupported GS storage dimensions or format")
    bpp = BYTES_PER_TEXEL[psm]
    # gsKit rounds CT16 images this tall and CT32 images taller than
    # 32 rows to a full 64-pixel page width. The DMA data stays linear.
    storage_width = max(width, 64) if psm == 2 or height > 32 else width
    storage_bytes = storage_width * height * bpp
    pixels = bytearray(storage_bytes)
    for y in range(height):
        source_row = y * (src_height // height) * src_width
        for x in range(width):
            offset = 40 + (source_row + x * (src_width // width)) * stride
            red, green, blue = source[offset:offset + 3]
            target = (y * width + x) * bpp
            if psm == 2:
                struct.pack_into("<H", pixels, target,
                                 0x8000 | (red >> 3) | ((green >> 3) << 5) | ((blue >> 3) << 10))
            else:
                alpha = (source[offset + 3] + 1) // 2 if has_alpha else 128
                pixels[target:target + 4] = bytes((red, green, blue, alpha))
    encoded_name = name.encode("ascii")
    if len(encoded_name) >= 128:
        raise ValueError(f"{name}: texture name is too long")
    return encoded_name, (width, height, psm, 0, mex_width, mex_height, storage_bytes, 0), bytes(pixels)


def add_zone_textures(textures, archive, requests):
    with ZipFile(archive) as gro:
        names = {name.replace("\\", "/").casefold(): name for name in gro.namelist()}
        additional = []
        for request in requests:
            format_, name = request.split(":", 1)
            psm = {"ct16": 2, "ct32": 0}[format_]
            entry = names[name.casefold()]
            additional.append(convert_v4_texture(entry.replace("\\", "/"), gro.read(entry), psm))
    keys = {(name.lower(), info[2]) for name, info, _ in textures}
    for name, info, _ in additional:
        key = name.lower(), info[2]
        if key in keys:
            raise ValueError(f"{name!r}: the texture pack already has that format")
        keys.add(key)
    if len(textures) + len(additional) > 512:
        raise ValueError("Expected at most 512 textures")
    return additional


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


def hatshepsut_door_pack(source, archive, output):
    import hashlib
    # One-based keys from the 001.82 pack. Keep the most frequent doorway
    # reads together at the front when memory pressure trims the last pages.
    if hashlib.sha256(source.read_bytes()).hexdigest() != "cf7027e259716459a4a49e94e214aa6ce439ea4ea1b754d2ff1ba2c71bfe17c9":
        raise ValueError("Expected the 001.82 Hatshepsut texture pack")
    textures = read_pack(source)
    extra = add_zone_textures(textures, archive, [
        "ct16:Models/Items/Armor/Armor_1.tex",
        "ct32:Models/Items/Health/Medium/Medium.tex",
        "ct32:Textures/Interface/ArStrong.tex",
        "ct16:Models/Enemies/Headman/Bomberman.tex",
        "ct16:Models/Enemies/Headman/Projectile/Bomb.tex",
    ])
    priority = [8, 27, 11, 12, 107, 21, 20, 22, 17, 16, 25, 19, 13, 23, 15, 9, 1,
                40, 99, 101, 102, 104, 106, 108, 121, 26, 10, 24, 14]
    zone = [i - 1 for i in priority] + list(range(len(textures), len(textures) + len(extra)))
    textures.extend(extra)
    if sum(align_sector(len(textures[i][2])) for i in zone) > 770048:
        raise ValueError("Door zone exceeds the 001.82 allocation")
    order = zone + [i for i in range(len(textures)) if i not in zone]
    write_pack(output, textures, len(zone), order)


def indexed_door_texture(record):
    """Quantize 128x128 direct color, retaining the GS alpha-test split."""
    from collections import Counter
    name, info, data = record
    w, h, psm, _, mw, mh, _, _ = info
    if (w, h) != (128, 128) or psm not in (0, 2):
        raise ValueError(f"Unexpected door texture {name!r}")
    if psm == 0:
        pixels = list(struct.iter_unpack("4B", data))
    else:
        pixels = [((v & 31) << 3, (v >> 5 & 31) << 3, (v >> 10 & 31) << 3, 128)
                  for v, in struct.iter_unpack("<H", data)]
    counts = Counter(pixels)
    # Keep clear, translucent and opaque texels distinct. Never average
    # across the GS AREF=64 boundary, even for low-frequency edge colors.
    groups = {}
    for color in counts:
        a = color[3]
        groups.setdefault((a == 0, a >= 64, a == 128), []).append(color)

    def box(colors):
        weight = sum(counts[c] for c in colors)
        spans = [max(channel) - min(channel) for channel in zip(*colors)]
        spans[3] *= 2
        return max(spans) * weight, weight, spans.index(max(spans)), colors

    boxes = [box(group) for group in groups.values()]
    while len(boxes) < 256:
        pos = max(range(len(boxes)), key=lambda i: boxes[i][0])
        score, weight, axis, colors = boxes[pos]
        if not score:
            break
        colors.sort(key=lambda c: c[axis])
        left = 0
        for split in range(1, len(colors)):
            left += counts[colors[split - 1]]
            if left * 2 >= weight:
                break
        boxes[pos] = box(colors[:split])
        boxes.append(box(colors[split:]))
    indices, palette = {}, bytearray(1024)
    for i, (_, weight, _, colors) in enumerate(boxes):
        slot = (i & ~24) | ((i & 8) << 1) | ((i & 16) >> 1)
        for k in range(4):
            palette[slot * 4 + k] = (sum(c[k] * counts[c] for c in colors) + weight // 2) // weight
        for c in colors:
            indices[c] = i
    return name, (w, h, 19, 0, mw, mh, w * h, 1024), bytes(indices[c] for c in pixels) + palette


def hatshepsut_combat_pack(source, archive, output):
    import hashlib
    if hashlib.sha256(source.read_bytes()).hexdigest() != "a6b0f57e76f853345747958080986ca7b2f46f6f8040450c381da12a70d6b330":
        raise ValueError("Expected the 001.83 to 001.88 Hatshepsut pack")
    textures = read_pack(source)
    # One-based IDs, in sector 24 request order followed by the pool misses
    # from the 001.88 PS2 trace. Preserve the original prewarm table IDs.
    for key in (4, 15, 17, 20, 21, 22, 3, 99, 1, 8, 18, 113):
        textures[key - 1] = indexed_door_texture(textures[key - 1])
    zone = [key - 1 for key in (27, 11, 12, 21, 20, 22, 17, 16, 8, 25, 19, 13, 23, 15, 9, 1,
                                 4, 26, 10, 24, 18, 14, 3, 123, 40, 99, 106, 102, 113, 124)]
    if sum(align_sector(len(textures[i][2])) for i in zone) > 512 * 1024:
        raise ValueError("Doorway set exceeds 512 KiB")
    # Combat effects and model surfaces may request different GS formats.
    combat = [
        "Models/Enemies/Eyeman/Eyeman4.tex", "Models/Enemies/Eyeman/Eyeman5.tex",
        "Models/Enemies/Headman/Firecracker.tex", "Models/Enemies/Headman/FirecrackerHead.tex",
        "Models/Enemies/Headman/Chainsaw.tex", "Models/Items/Armor/Armor_50.tex",
        "Models/LightSources/FireHolder14/FireHolder.tex", "Textures/Effects/Effect01/EffectBase.tex",
        "Textures/Effects/Particles/PlayerParticles.tex",
        "Models/Effects/BloodOnTheWall01/BloodSpill02.tex",
        "Models/Effects/BloodOnTheWall01/BloodSpill05.tex",
        "Models/Effects/BloodOnTheWall01/BloodSpill06.tex",
    ]
    requests = [fmt + ":" + name for fmt in ("ct16", "ct32") for name in combat]
    # Sector 7 approach, supplies, view model and HUD from the pickup test.
    requests.extend([
        "ct16:Textures/Levels/KarnakAproaching/Doors002.tex",
        "ct16:Models/Effects/LightBeam03/LightBeam.tex",
        "ct16:Models/Items/Ammo/Shells/Shells.tex",
        "ct32:Textures/Interface/AmShells.tex",
        "ct16:Models/Weapons/SingleShotgun/Barrels.tex",
        "ct16:Models/Weapons/SingleShotgun/Handle.tex",
        "ct32:Textures/Interface/WSingleShotgun.tex",
    ])
    textures.extend(add_zone_textures(textures, archive, requests))
    order = zone + [i for i in range(len(textures)) if i not in zone]
    write_pack(output, textures, len(zone), order)


def swizzle_offset(x, y, width):
    block = (y & ~15) * width + (x & ~15) * 2
    column = (((y & ~3) >> 1) + (y & 1)) & 7
    lane = (x + (((y + 2) >> 2 & 1) * 4)) & 7
    return block + column * width * 2 + lane * 4 + ((y >> 1) & 1) + ((x >> 2) & 2)


def swizzle_pack(source, output):
    # Keep offsets, optical-disc alignment, CLUTs and prefetch order identical.
    # A distinct magic prevents a conventional reader accepting permuted pixels.
    data = bytearray(source.read_bytes())
    magic, version, count = PACK_HEADER.unpack_from(data)
    if (magic, version) != (b"TEX1", 2) or not 0 < count <= 512:
        raise ValueError("Expected a version 2 linear pack")
    data[:4] = b"SWZ1"
    offsets = [swizzle_offset(x, y, 128) for y in range(128) for x in range(128)]
    if sorted(offsets) != list(range(16384)):
        raise ValueError("Invalid swizzle permutation")
    converted = 0
    end = align_sector(20 + count * ENTRY.size)
    records = [ENTRY.unpack_from(data, 20 + i * ENTRY.size) for i in range(count)]
    for name, w, h, psm, _, _, _, size, clut, start in sorted(records, key=lambda r: r[-1]):
        if start < end or start % SECTOR or start + size + clut > len(data):
            raise ValueError("Invalid texture range")
        end = start + size + clut
        if (w, h, psm) == (128, 128, 19):
            if (size, clut) != (16384, 1024):
                raise ValueError("Invalid T8 allocation")
            for target, value in zip(offsets, data[start:start + size]):
                data[start + target] = value
            converted += 1
    if not converted:
        raise ValueError("No eligible textures")
    with output.open("xb") as stream:
        stream.write(data)
    print(f"Prepared {converted} CT32 uploads")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--pool-manifest", type=Path,
                        help="Repack a TEX1 pack using pool asset requests from a runtime log")
    parser.add_argument("--gro", type=Path, help="GRO archive for additional static texture entries")
    parser.add_argument("--add-texture", action="append", default=[], metavar="FORMAT:PATH",
                        help="Convert a static version 4 texture to 128x128 ct16 or ct32 and include it in the zone")
    parser.add_argument("--hatshepsut-door", action="store_true", help="Reorder 001.82 pack for the temple route")
    parser.add_argument("--hatshepsut-combat", action="store_true", help="Repack 001.88 for the temple and combat")
    parser.add_argument("--swizzle", action="store_true", help="Create ROOMSWZ.PAK from ROOMTEX.PAK")
    args = parser.parse_args()
    if args.swizzle:
        if args.gro or args.hatshepsut_combat or args.hatshepsut_door or args.pool_manifest or args.add_texture:
            parser.error("--swizzle requires a linear pack only")
        swizzle_pack(args.capture, args.output)
        raise SystemExit
    if args.hatshepsut_combat:
        if not args.gro or args.hatshepsut_door or args.pool_manifest or args.add_texture:
            parser.error("--hatshepsut-combat requires --gro only")
        hatshepsut_combat_pack(args.capture, args.gro, args.output)
        raise SystemExit
    if args.hatshepsut_door:
        if not args.gro or args.pool_manifest or args.add_texture:
            parser.error("--hatshepsut-door requires --gro only")
        hatshepsut_door_pack(args.capture, args.gro, args.output)
        raise SystemExit
    if args.add_texture and (not args.gro or not args.pool_manifest):
        parser.error("--add-texture requires --gro and --pool-manifest")
    if args.pool_manifest:
        textures, zone_count = prioritize_zone(read_pack(args.capture), args.pool_manifest)
        extra = add_zone_textures(textures, args.gro, args.add_texture) if args.add_texture else []
        write_pack(args.output, extra + textures, zone_count + len(extra))
    else:
        write_pack(args.output, read_capture(args.capture))
