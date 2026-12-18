#!/usr/bin/env python3
"""Tests for ps2/drafts/tools/build-ps2-iso.py with tiny fake files (no game data)."""

import importlib.util
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = Path(__file__).resolve().parents[1] / "build-ps2-iso.py"
spec = importlib.util.spec_from_file_location("build_ps2_iso", TOOL)
iso = importlib.util.module_from_spec(spec)
sys.modules["build_ps2_iso"] = iso
spec.loader.exec_module(iso)

E = iso.Entry


class PlanTests(unittest.TestCase):
    def entries(self):
        p = Path("/x")
        return [E("MUSIC.GRO", p, 70 << 20, "data"), E("GAME.GRO", p, 200 << 20, "data"),
                E("SSAM_002.90", p, 5 << 20, "boot"), E("AUDSRV.IRX", p, 20000, "boot"),
                E("SYSTEM.CNF", p, 57, "boot"), E("ROOMTEX.PAK", p, 5 << 20, "data"),
                E("NEWPACK.PAK", p, 1 << 20, "data")]

    def test_boot_first_streams_last(self):
        order = [e.dest for e in iso.plan(self.entries(), iso.DEFAULT_DATA_ORDER)]
        self.assertEqual(order[:3], ["SYSTEM.CNF", "SSAM_002.90", "AUDSRV.IRX"])
        self.assertEqual(order[-1], "MUSIC.GRO")
        self.assertLess(order.index("GAME.GRO"), order.index("ROOMTEX.PAK"))
        self.assertEqual(order[-2], "NEWPACK.PAK")  # unknown data goes just before the last listed

    def test_pad_sits_between_boot_and_data(self):
        entries = self.entries() + [E("DUMMY.BIN", Path("/x"), 1 << 20, "pad")]
        order = [e.dest for e in iso.plan(entries, iso.DEFAULT_DATA_ORDER)]
        self.assertEqual(order[3], "DUMMY.BIN")

    def test_weights_descend(self):
        lines = iso.sort_lines(iso.plan(self.entries(), iso.DEFAULT_DATA_ORDER), Path("/s"))
        weights = [int(l.split()[-1]) for l in lines]
        self.assertEqual(weights, sorted(weights, reverse=True))
        self.assertTrue(lines[0].startswith("/s/SYSTEM.CNF "))

    def test_auto_pad_fills_cd(self):
        ordered = iso.plan(self.entries(), iso.DEFAULT_DATA_ORDER)
        pad = iso.pad_size(ordered, "cd", "auto")
        used = sum(iso.sectors(e.size) for e in ordered) + pad // iso.SECTOR
        self.assertLessEqual(used, iso.CD_SAFE_SECTORS)
        self.assertGreater(used, iso.CD_SAFE_SECTORS - 400)
        self.assertEqual(iso.pad_size(ordered, "cd", "0"), 0)
        with self.assertRaises(ValueError):
            iso.pad_size(ordered, "dvd", "auto")

    def test_83_names(self):
        iso.check_83("SSAM_002.90")
        iso.check_83("SYSTEM.CNF")
        for bad in ("system.cnf", "TOOLONGNAME.PAK", "A.LONG"):
            with self.assertRaises(ValueError):
                iso.check_83(bad)

    def test_cav_model_monotonic(self):
        self.assertLess(iso.model_rate("cd", 0), iso.model_rate("cd", 300000))
        self.assertAlmostEqual(iso.model_rate("cd", iso.CD_SAFE_SECTORS), 3.69, delta=0.1)


class CliTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        d = Path(self.tmp.name)
        (d / "fx").mkdir()
        for name, size in (("1_00c.gro", 9000), ("1_00_music.gro", 5000), ("1_00c_scripts.gro", 300),
                           ("audsrv.irx", 100), ("ROOMTEX.PAK", 4096), ("MUSIC.PAK", 8192)):
            (d / "fx" / name).write_bytes(b"\1" * size)
        (d / "game.elf").write_bytes(b"\x7fELF" + bytes(500))
        self.base = [sys.executable, str(TOOL), "--elf", str(d / "game.elf"), "--fixture", str(d / "fx"),
                     "--disc-id", "SSAM_002.90", "--volume", "SSAM_TEST"]
        self.d = d

    def tearDown(self):
        self.tmp.cleanup()

    def test_dry_run_writes_sort_file(self):
        out = subprocess.run(self.base + ["--dry-run", "--sort-file", str(self.d / "iso_sort.txt")],
                             capture_output=True, text=True)
        self.assertEqual(out.returncode, 0, out.stderr)
        names = [l.split()[0] for l in (self.d / "iso_sort.txt").read_text().splitlines()]
        self.assertEqual(names, ["SYSTEM.CNF", "SSAM_002.90", "AUDSRV.IRX", "SCRIPTS.GRO", "GAME.GRO",
                                 "ROOMTEX.PAK", "MUSIC.PAK", "MUSIC.GRO"])

    def test_bad_disc_id(self):
        out = subprocess.run(self.base[:-4] + ["--disc-id", "SSAM_2.9", "--volume", "X", "--dry-run"],
                             capture_output=True, text=True)
        self.assertNotEqual(out.returncode, 0)

    @unittest.skipUnless(iso.find_tool(None), "genisoimage/mkisofs not available")
    def test_build_and_verify_order(self):
        out = subprocess.run(self.base + ["--out", str(self.d / "t.iso")], capture_output=True, text=True)
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        self.assertIn("Order verified", out.stdout)
        layout = [n for n, _, _ in iso.read_root(self.d / "t.iso")]
        self.assertEqual(layout[0], "SYSTEM.CNF")
        self.assertEqual(layout[-1], "MUSIC.GRO")
        again = subprocess.run(self.base + ["--out", str(self.d / "t.iso")], capture_output=True, text=True)
        self.assertNotEqual(again.returncode, 0)  # refuses to overwrite


if __name__ == "__main__":
    unittest.main()
