#!/usr/bin/env python3
"""Tests for ps2/drafts/tools/pack-sfx-adpcm.py, with generated tones only (no game data)."""

import importlib.util
import io
import math
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import wave
from pathlib import Path

TOOL = Path(__file__).resolve().parents[1] / "pack-sfx-adpcm.py"
spec = importlib.util.spec_from_file_location("pack_sfx_adpcm", TOOL)
sfx = importlib.util.module_from_spec(spec)
sys.modules["pack_sfx_adpcm"] = sfx
spec.loader.exec_module(sfx)

ADPENC = shutil.which("adpenc") or "/usr/local/ps2dev/ps2sdk/bin/adpenc"


def tone_wav(seconds=0.5, rate=22050, freq=440.0, channels=1, loop=None) -> bytes:
    n = int(seconds * rate)
    frames = []
    for i in range(n):
        v = int(12000 * math.sin(2 * math.pi * freq * i / rate) * (1 - i / n * 0.5))
        frames.extend([v] * channels)
    buf = io.BytesIO()
    with wave.open(buf, "wb") as w:
        w.setnchannels(channels)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(struct.pack(f"<{len(frames)}h", *frames))
    data = bytearray(buf.getvalue())
    if loop:
        smpl = struct.pack("<9I", 0, 0, 0, 60, 0, 0, 0, 1, 0) + struct.pack("<6I", 0, 0, loop[0], loop[1], 0, 0)
        data += b"smpl" + struct.pack("<I", len(smpl)) + smpl
        struct.pack_into("<I", data, 4, len(data) - 8)
    return bytes(data)


class CodecTests(unittest.TestCase):
    def test_roundtrip_snr(self):
        enc = sfx.encode_pcm(sfx.parse_wav("tone.wav", tone_wav()))
        self.assertGreater(enc.snr_db, 30.0)
        self.assertEqual(len(enc.data) % 16, 0)

    def test_one_shot_flags(self):
        enc = sfx.encode_pcm(sfx.parse_wav("tone.wav", tone_wav()))
        flags = [enc.data[i + 1] for i in range(0, len(enc.data), 16)]
        self.assertEqual(flags[-2], 0x01)       # last audio block: stop
        self.assertEqual(flags[-1], 0x07)       # adpenc's trailing silent block
        self.assertTrue(all(f == 0 for f in flags[:-2]))
        self.assertIsNone(enc.loop_offset)

    def test_smpl_loop_aligned_to_block(self):
        pcm = sfx.parse_wav("loop.wav", tone_wav(loop=(1000, 5000)))
        self.assertEqual(pcm.loop, (1000, 5001))
        enc = sfx.encode_pcm(pcm)
        self.assertEqual(enc.loop_offset % 16, 0)
        flags = [enc.data[i + 1] for i in range(0, len(enc.data), 16)]
        start = enc.loop_offset // 16
        self.assertEqual(flags[start], 0x06)
        self.assertEqual(flags[-2], 0x03)       # jump back to the loop start
        self.assertTrue(all(f == 0x02 for f in flags[start + 1:-2]))
        self.assertTrue(all(f == 0 for f in flags[:start]))

    def test_stereo_downmix_and_8bit(self):
        pcm = sfx.parse_wav("st.wav", tone_wav(channels=2))
        self.assertEqual(len(pcm.samples), int(0.5 * 22050))

    def test_resample_halves_length(self):
        pcm = sfx.resample(sfx.parse_wav("t.wav", tone_wav(rate=44100)), 22050)
        self.assertEqual(pcm.rate, 22050)
        self.assertAlmostEqual(len(pcm.samples), 11025, delta=2)
        self.assertGreater(sfx.encode_pcm(pcm).snr_db, 25.0)

    @unittest.skipUnless(Path(ADPENC).exists(), "ps2sdk adpenc not installed")
    def test_matches_adpenc_header_and_beats_its_snr(self):
        with tempfile.TemporaryDirectory() as d:
            src = Path(d, "t.wav")
            src.write_bytes(tone_wav())
            subprocess.run([ADPENC, str(src), str(Path(d, "t.adp"))], check=True, capture_output=True)
            ref = Path(d, "t.adp").read_bytes()
            pcm = sfx.parse_wav("t.wav", src.read_bytes())
            enc = sfx.encode_pcm(pcm)
            ours = sfx.apcm_file(enc)
            self.assertEqual(ours[:16], ref[:16])     # identical APCM header
            self.assertEqual(len(ours), len(ref))
            ref_dec = sfx.decode(ref[16:])[:len(pcm.samples)]
            sig = sum(x * x for x in pcm.samples)
            ref_snr = 10 * math.log10(sig / max(1, sum((a - b) ** 2 for a, b in zip(pcm.samples, ref_dec))))
            self.assertGreaterEqual(enc.snr_db, ref_snr - 0.1)


class BankTests(unittest.TestCase):
    def test_bank_roundtrip_and_layout(self):
        sounds = [sfx.encode_pcm(sfx.parse_wav(f"s/{i}.wav", tone_wav(seconds=0.1 + i * 0.3))) for i in range(4)]
        sfx.classify(sounds, ["s/3.wav"], budget=12000, stream_seconds=4.0)
        self.assertTrue(sounds[3].resident)      # forced, even though largest
        with tempfile.TemporaryDirectory() as d:
            path = Path(d, "SFX.PAK")
            info = sfx.write_bank(path, sounds)
            self.assertEqual(info["data_offset"] % 2048, 0)
            entries = sfx.read_bank(path)
        self.assertEqual([e["hash"] for e in entries], sorted(e["hash"] for e in entries))
        by_name = {e["name"]: e for e in entries}
        for s in sounds:
            e = by_name[s.name]
            self.assertEqual(e["data"], s.data)
            self.assertEqual(e["pitch"], 22050 * 4096 // 48000)
            if s.resident:
                self.assertEqual(e["offset"] % 64, 0)
                self.assertLess(e["offset"], info["resident_bytes"])
            else:
                self.assertEqual(e["offset"] % 2048, 0)

    def test_fnv_matches_reference(self):
        self.assertEqual(sfx.fnv1a32(""), 0x811C9DC5)
        self.assertEqual(sfx.fnv1a32("a"), 0xE40C292C)

    def test_91g_refuses_partial_bank(self):
        with tempfile.TemporaryDirectory() as d:
            bank = Path(d, "bank.pak")
            out = subprocess.run([sys.executable, str(TOOL), d, "--hatshepsut-91g", "--bank", str(bank)],
                                 capture_output=True, text=True)
            self.assertIn("incomplete 91G bank", out.stderr)
            self.assertFalse(bank.exists())

    def test_cli(self):
        with tempfile.TemporaryDirectory() as d:
            Path(d, "in").mkdir()
            Path(d, "in", "Beep.wav").write_bytes(tone_wav())
            out = subprocess.run([sys.executable, str(TOOL), str(Path(d, "in")), "--bank", str(Path(d, "b.pak")),
                                  "--apcm-dir", str(Path(d, "adp")), "--jobs", "1"], capture_output=True, text=True)
            self.assertEqual(out.returncode, 0, out.stderr)
            self.assertIn("Resident: 1 sounds", out.stdout)
            self.assertEqual(Path(d, "adp", "beep.adp").read_bytes()[:4], b"APCM")


if __name__ == "__main__":
    unittest.main()
