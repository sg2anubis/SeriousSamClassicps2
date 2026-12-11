"""Convert a private opening courtyard capture into shared replay data."""
import argparse
import math
from pathlib import Path
import struct


def parse(data):
    if data[:4] != b"SSC1":
        raise ValueError("Unknown capture format")
    view = struct.unpack_from("<2f", data, 4)
    offset = 12
    textures = []
    meshes = []
    grouped = {}
    while offset + 4 <= len(data):
        tag = data[offset:offset + 4]
        offset += 4
        if tag == b"DONE" and offset == len(data):
            return view, textures, meshes
        if tag == b"TEX0":
            width, height, mask = struct.unpack_from("<3I", data, offset)
            offset += 12
            if (width not in (8, 16, 32, 64, 128) or
                    height not in (8, 16, 32, 64, 128) or mask > 1):
                raise ValueError("Invalid texture metadata")
            count = width * height
            pixels = struct.unpack_from(f"<{count}I", data, offset)
            textures.append((width, height, mask, pixels))
            offset += count * 4
        elif tag == b"MESH":
            material, count, sky, ramp = struct.unpack_from("<4I", data, offset)
            offset += 16
            if not 0 < count <= 65535 or count % 3 or material >= len(textures) or sky > 1 or ramp > 1:
                raise ValueError("Invalid batch metadata")
            size = count * 20
            end = offset + size
            if end > len(data):
                raise ValueError("Truncated batch")
            key = (material, sky, ramp)
            if key not in grouped:
                vertices = []
                grouped[key] = vertices
                meshes.append((key, vertices))
            grouped[key].extend(struct.iter_unpack("<5f", data[offset:end]))
            offset = end
        else:
            raise ValueError(f"Unexpected tag {tag!r}")
    raise ValueError("Incomplete capture")


def emit(view, textures, meshes, output):
    with output.open("w", encoding="ascii") as out:
        for i, (_, _, _, pixels) in enumerate(textures):
            print(f"static const unsigned pixels{i}[] = {{", file=out)
            for start in range(0, len(pixels), 12):
                print("  " + ", ".join(f"0x{p:08x}u" for p in pixels[start:start + 12]) + ",", file=out)
            print("};", file=out)
        print("static const ReplayTexture replayTextures[] = {", file=out)
        for i, (width, height, mask, _) in enumerate(textures):
            print(f"  {{ {width}, {height}, {mask}, pixels{i} }},", file=out)
        print("};", file=out)
        for i, (_, vertices) in enumerate(meshes):
            print(f"static const ReplayVertex vertices{i}[] = {{", file=out)
            for vertex in vertices:
                if not all(math.isfinite(v) for v in vertex):
                    raise ValueError("Non-finite vertex")
                print("  {" + ", ".join(f"{v:.9e}f" for v in vertex) + "},", file=out)
            print("};", file=out)
        print("static const ReplayBatch replayBatches[] = {", file=out)
        for i, ((material, sky, ramp), vertices) in enumerate(meshes):
            print(f"  {{ {material}, {len(vertices)}, {sky}, {ramp}, vertices{i} }},", file=out)
        print("};", file=out)
        print(f"static const float viewX = {view[0]:.9e}f;", file=out)
        print(f"static const float viewY = {view[1]:.9e}f;", file=out)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    view, textures, meshes = parse(args.capture.read_bytes())
    if not textures or not meshes or not all(math.isfinite(v) and v > 0 for v in view):
        raise ValueError("Invalid capture contents")
    emit(view, textures, meshes, args.output)
    print(f"{len(textures)} textures, {len(meshes)} batches, "
          f"{sum(len(vertices) for _, vertices in meshes) // 3} triangles")


if __name__ == "__main__":
    main()
