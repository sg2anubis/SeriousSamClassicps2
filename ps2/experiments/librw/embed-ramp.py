"""Convert a private engine ramp capture to a C++ include for a local build."""

import argparse
import math
from pathlib import Path
import struct


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    data = args.capture.read_bytes()
    count, width, height, indexed, view_x, view_y = struct.unpack_from("<4I2f", data)
    header_size = 24
    vertices_end = header_size + count * 20
    if (
        not 0 < count <= 4096
        or count % 3
        or width not in (8, 16, 32, 64, 128)
        or height not in (8, 16, 32, 64, 128)
        or indexed not in (0, 1)
        or len(data) != vertices_end + width * height * 4
        or not all(math.isfinite(v) and v > 0 for v in (view_x, view_y))
    ):
        raise ValueError("Invalid ramp capture")
    vertices = list(struct.iter_unpack("<5f", data[header_size:vertices_end]))
    if any(not math.isfinite(v) for row in vertices for v in row):
        raise ValueError("Non-finite ramp vertex")
    pixels = [p for (p,) in struct.iter_unpack("<I", data[vertices_end:])]
    out = [
        f"static const int rampWidth = {width};",
        f"static const int rampHeight = {height};",
        f"static const float rampView[] = {{{view_x:.9e}f, {view_y:.9e}f}};",
        "static const float rampVertices[][5] = {",
    ]
    out.extend("  {" + ", ".join(f"{v:.9e}f" for v in row) + "}," for row in vertices)
    out.extend(("};", "static const unsigned rampPixels[] = {"))
    for start in range(0, len(pixels), 8):
        out.append("  " + ", ".join(f"0x{p:08x}u" for p in pixels[start:start + 8]) + ",")
    out.append("};")
    args.output.write_text("\n".join(out) + "\n", encoding="ascii")


if __name__ == "__main__":
    main()
