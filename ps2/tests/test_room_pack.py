"""Regression checks for GS storage padding and stable prewarm IDs."""

from pathlib import Path
import runpy
import struct
import tempfile
import unittest


pack = runpy.run_path(str(Path(__file__).resolve().parents[1] / "pack-room-textures.py"))


def texture(name, width, height, psm):
    header = struct.pack("<4sI4s6I4s", b"TVER", 4, b"TDAT", 1, width, height, 1, 0, 1, b"FRMS")
    rgba = bytes([255, 0, 0, 255]) * (width * height)
    return pack["convert_v4_texture"](name, header + rgba, psm)


class RoomPackTest(unittest.TestCase):
    def test_page_padding(self):
        for w, h, psm, storage in [(32, 64, 2, 8192), (64, 64, 2, 8192),
                                    (32, 32, 0, 4096), (32, 64, 0, 16384),
                                    (128, 128, 2, 32768), (128, 128, 0, 65536)]:
            with self.subTest(w=w, h=h, psm=psm):
                _, info, data = texture("solid.tex", w, h, psm)
                self.assertEqual(info[-2:], (storage, 0))
                pixel = bytes.fromhex("1f80" if psm == 2 else "ff000080")
                payload = pixel * (w * h)
                self.assertEqual(data, payload + bytes(storage - len(payload)))

    def test_indexed_alpha_and_clut(self):
        # Include every GS opacity, with more distinct colors than CLUT slots.
        source = bytes(b for i in range(128 * 128)
                       for b in (i % 256, i // 128, 200, i % 129))
        name, info, data = pack["indexed_door_texture"](
            (b"cutout.tex", (128, 128, 0, 0, 1024, 2048, len(source), 0), source))
        self.assertEqual(info, (128, 128, 19, 0, 1024, 2048, 16384, 1024))
        self.assertEqual(len(data), 17408)
        for i, index in enumerate(data[:16384]):
            slot = (index & 231) | (index & 8) * 2 | (index & 16) // 2
            alpha = data[16384 + slot * 4 + 3]
            self.assertEqual(alpha >= 64, i % 129 >= 64)
            if i % 129 in (0, 128):
                self.assertEqual(alpha, i % 129)

    def test_indexed_opaque(self):
        _, _, data = pack["indexed_door_texture"](texture("solid.tex", 128, 128, 2))
        self.assertEqual(data[:16384], bytes(16384))
        self.assertEqual(data[16384:16388], bytes([248, 0, 0, 128]))

    def test_swizzle(self):
        source = bytes((x * 13 + y * 19) % 256 for y in range(128) for x in range(128))
        clut = bytes(range(256)) * 4
        records = [(b"tile.tex", (128, 128, 19, 0, 128, 128, 16384, 1024), source + clut),
                   texture("solid.tex", 32, 32, 0)]
        with tempfile.TemporaryDirectory() as tmp:
            a, b = (Path(tmp) / name for name in ("normal", "fast"))
            pack["write_pack"](a, records, 1)
            pack["swizzle_pack"](a, b)
            before, after = a.read_bytes(), b.read_bytes()
            self.assertEqual(after[:4], b"SWZ1")
            self.assertEqual(after[4:2048], before[4:2048])
            self.assertEqual(after[2048+16384:], before[2048+16384:])
            self.assertNotEqual(before, after)
            restored = bytes(after[2048 + pack["swizzle_offset"](x, y, 128)]
                             for y in range(128) for x in range(128))
            self.assertEqual(restored, source)
            with self.assertRaises(ValueError):
                pack["swizzle_pack"](b, Path(tmp) / "twice")

    def test_ids_and_zone(self):
        records = [texture("a.tex", 32, 64, 2), texture("b.tex", 32, 32, 0)]
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "example.pak"
            pack["write_pack"](path, records, 1, [1, 0])
            raw = path.read_bytes()
            self.assertEqual(struct.unpack_from("<4s4I", raw), (b"TEX1", 2, 2, 2048, 4096))
            self.assertEqual(raw[2048:6144], records[1][2])
            self.assertEqual(raw[6144:], records[0][2])
            for (name, info, data), expected in zip(pack["read_pack"](path), records):
                self.assertEqual((name, tuple(info), data), expected)


if __name__ == "__main__":
    unittest.main()
