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


def bound_uvs(vertices, width, height, cap):
    """Split long triangles and shift by full repeats before GS interpolation."""
    span_u = cap / width - 1
    span_v = cap / height - 1
    for start in range(0, len(vertices), 3):
        pending = [tuple(vertices[start:start + 3])]
        while pending:
            triangle = pending.pop()
            longest = 1.0
            split = None
            for edge in range(3):
                a, b = triangle[edge], triangle[(edge + 1) % 3]
                span = max(abs(a[3] - b[3]) / span_u, abs(a[4] - b[4]) / span_v)
                if span > longest:
                    longest, split = span, edge
            if split is not None:
                a, b, c = triangle[split:] + triangle[:split]
                middle = tuple((x + y) * 0.5 for x, y in zip(a, b))
                pending.append((middle, b, c))
                pending.append((a, middle, c))
                continue
            shift_u = math.floor(min(vertex[3] for vertex in triangle))
            shift_v = math.floor(min(vertex[4] for vertex in triangle))
            for x, y, z, u, v in triangle:
                yield x, y, z, u - shift_u, v - shift_v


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
    parser.add_argument("--uv-limit", type=int, choices=(1024, 1920),
                        help="bound each triangle's texture coordinates in texels")
    args = parser.parse_args()
    view, textures, meshes = parse(args.capture.read_bytes())
    if not textures or not meshes or not all(math.isfinite(v) and v > 0 for v in view):
        raise ValueError("Invalid capture contents")
    if args.uv_limit:
        if any(not math.isfinite(v) for _, vertices in meshes for vertex in vertices for v in vertex):
            raise ValueError("Non-finite vertex")
        meshes = [(key, list(bound_uvs(vertices, *textures[key[0]][:2], args.uv_limit)))
                  for key, vertices in meshes]
        if any(len(vertices) > 65535 for _, vertices in meshes):
            raise ValueError("Subdivided batch exceeds librw's 16-bit vertex indices")
        print(f"UVs bounded to [0, {args.uv_limit}) texels")
    emit(view, textures, meshes, args.output)
    print(f"{len(textures)} textures, {len(meshes)} batches, "
          f"{sum(len(vertices) for _, vertices in meshes) // 3} triangles")


if __name__ == "__main__":
    main()
