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
