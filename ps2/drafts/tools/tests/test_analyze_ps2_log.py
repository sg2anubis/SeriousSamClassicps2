#!/usr/bin/env python3
"""Tests for ps2/drafts/tools/analyze-ps2-log.py. Run: python3 -m unittest discover ps2/drafts/tools/tests

The fixture lines are synthetic: each one is a printf format string from
ps2-hatshepsut-001.89a filled with made-up numbers, so no game data is stored.
"""

import importlib.util
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = Path(__file__).resolve().parents[1] / "analyze-ps2-log.py"
spec = importlib.util.spec_from_file_location("analyze_ps2_log", TOOL)
alog = importlib.util.module_from_spec(spec)
sys.modules["analyze_ps2_log"] = alog
spec.loader.exec_module(alog)

LOG_A = """\
SSPS2 LOG: build 001.89A git=52a2630c98
SSPS2 LOG: writing to mass:/SSAM/SSPS2LOG.TXT
SSPS2 LOGGER: mode=ASYNC
SSPS2 UPLOAD MODE: LINEAR
SSPS2 VIDEO: 640x448 framebuffer, 480i output
SSPS2 VIDEO: waiting for startup selection
SSPS2 FX: FX LITE (D-pad left for Full, right for Lite)
SSPS2 AUDIO: cap=8 opening_pcm=1329310 B
SSPS2 DIAGNOSTICS: mode=unified pacing=limited
SSPS2 TEXTURE PACK: 158 entries, 4866048 bytes
SSPS2 FIRST UPLOAD: fast=0 linear=1
SSPS2 PREWARM: 23/23 opening sounds ready
SSPS2 PREWARM: 5/8 extra sounds ready, added=104258 B cached=1433568 B
SSPS2 REGION: sector 13, 7 sectors, 37 textures, 158720 texture bytes
SSPS2 STATS: 10 fps, worst 104 ms, busy 91 ms, 160 triangles, sector 39, UV +-1920, heap 25800312 B
SSPS2 STATS: 20 fps, worst 57 ms, busy 40 ms, 74 triangles, sector -1, UV +-1920, heap 26000000 B
SSPS2 COST: us/frame movers=10000 clip=2000 sound=6000 rejected=48/140
SSPS2 PACING: frames=10 ticks=17 max=2 game_ms=850 wall_ms=1000 timer_drop=278 action_drop=0 deferred=4
SSPS2 FRAME: frame=108 sector=21 ms=33 ticks=1 us game=6524 mover=6323 clip=1680 sound=1398 load=36 room=6918 effects=7440 reads=0 decodes=0
SSPS2 FRAME: frame=109 sector=21 ms=99 ticks=1 us game=6522 mover=6306 clip=1679 sound=1337 load=37 room=6919 effects=7434 reads=0 decodes=0
SSPS2 HITCH: courtyard frame 10 sector 54 total 300000 us, tick 9, game 6000 (mover 600, clip 1411/1), sound 14626, sector load 129, room 200000, effects 4727, submit 3, flip 7661, packed reads 64, decodes 0
SSPS2 HITCH: courtyard frame 11 sector 54 total 500000 us, tick 9, game 6000 (mover 600, clip 1411/1), sound 14626, sector load 129, room 400000, effects 4727, submit 3, flip 7661, packed reads 64, decodes 0
SSPS2 HITCH GS: VIF1 00000080 GIF 00000000 D1QWC 0 D2QWC 0
SSPS2 GAME HITCH: frame=10 sector_before=54 ticks=1 total=666981 us net=666977 recv=84 stream=666867 predict=0
SSPS2 GAME PHASES: frame=10 us actions=660661 timers=2 movers=6178 movers_all=6176 clip=1411 world=2 sync=1 script=0 top_event=613:656932 top_mover=2231:1637
SSPS2 TRACE COUNTS: frame=26 game_hitches=1 game_peak_us=506955 texture_reuploads=2 texture_recoveries=1
SSPS2 ROOM ALLOCATION: Models/Foo.tex reduced 128x128 to 64x64 reason=ee_alloc_fail heap_free=10 heap_top=20
SSPS2 PACK REDUCED: fonts/Console1.tex 128x128 to 64x64
SSPS2 POOL MISS: outside_zone psm=2 off=544768 zone=26624+518144 ready=518144 pending=0 chunks=ff Models/Torch.tex
SSPS2 POOL ZONE HITS: 42
SSPS2 PREFETCH: async 518144 bytes, 518144 at door, longest service 281 us, lead 12674397 us
SSPS2 POOL RELEASE: reclaimed=518272 B free=1099672 top=744
SSPS2 VU1 BUFFER: Path 3 pressure, 3 kicks, tags 48/60, GIF DMA active 1, send/wait 55 us
SSPS2 VU1: falling back to EE (timeout, VIF1=00000080)
SSPS2 UPLOAD END: fast=0 linear=147 aligned8k=19 reduced=0 fallback=0 bind_us=3011
SSPS2 CHAMBER: frames=130 reads=23 decodes=0
SSPS2 AUDIO END: peak_sfx=12 limited_mixes=104 skipped_segments=353 cached=1043338 B
SSPS2 PACING END: ticks=1151 max=2 timer_drop=440 action_drop=0 deferred=15
SSPS2 USB WRITE: mode=async rf=115 sector=17 bytes=6412 main_us=3 io_us=133074 dropped_bytes=0 dropped_lines=0 busy=0 reason=slowdown
SSPS2 LOGGER END: dropped_bytes=0 dropped_lines=0 busy=0 pending=0
SSPS2 PLAY: rendered 801 game-camera frames, 700 with portals, 1 with background, 2 with models, 3 with detail brushes, 4 with first-person models, 5 with HUD, final pose 1.00 2.00 3.00 yaw 4.0
SSPS2 PLAY: final health -5, level kills 3, 0 checkpoint reloads, EE heap 26006024 B
SSPS2 EXIT: Start pressed at frame 790
SSPS2 EXIT: stage=disable_input
SSPS2 EXIT: engine shutdown complete, requesting PS2 Browser
SSPS2 SKY: 6 authored flare lights
SSPS2 ALLOC: frames=30 allocs=600 frees=590 bytes=48000 peak_frame_allocs=44 peak_frame_bytes=9000 sector=54
SSPS2 LEVEL: Levels/01_Hatshepsut.wld profile=1 temple=10 opening=23 extra=8
SSPS2 TEST TELEPORT: harness line
SSPS2 BRAND NEW KIND: 1
"""

OLD_FORMATS = """\
SSPS2 USB WRITE: rf=1 sector=68 bytes=742 elapsed_us=29562 since_commit_us=164514134 dropped_bytes=0 reason=interval
SSPS2 USB WRITE: rf=1 sector=68 bytes=1255 elapsed_us=32997 since_commit_us=152628005 dropped_bytes=0
SSPS2 TRACE COUNTS: frame=73 game_hitches=1 game_peak_us=200559 texture_reuploads=0
SSPS2 POOL RELEASE: reclaimed=0 B
SSPS2 DIAGNOSTICS: mode=slim
"""


class ParseTests(unittest.TestCase):
    def setUp(self):
        self.r = alog.parse_text(LOG_A, "a")

    def test_header(self):
        r = self.r
        self.assertEqual((r.build, r.git_rev, r.upload_mode, r.logger_mode), ("001.89A", "52a2630c98", "LINEAR", "ASYNC"))
        self.assertEqual(r.log_target, "mass:/SSAM/SSPS2LOG.TXT")
        self.assertEqual(r.video, "640x448 480i")
        self.assertEqual(r.fx_mode, "FX LITE")
        self.assertEqual(r.diagnostics_pacing, "limited")

    def test_stats_negative_sector_and_uv(self):
        self.assertEqual(len(self.r.stats_samples), 2)
        self.assertEqual(self.r.stats_samples[1].sector, -1)
        self.assertEqual(self.r.stats_samples[0].uv_mode, "UV +-1920")
        self.assertAlmostEqual(self.r.avg_fps, 15.0)

    def test_worst_hitch_kept(self):
        self.assertEqual(self.r.hitches["courtyard"].total_us, 500000)

    def test_pacing_and_game_hitch(self):
        self.assertAlmostEqual(self.r.game_speed_pct, 85.0)
        self.assertAlmostEqual(self.r.worst_game_hitch_ms, 666.981)
        self.assertEqual(self.r.top_events[613], 656932)
        self.assertEqual(self.r.texture_recoveries_total, 1)

    def test_memory_upload_vu1(self):
        r = self.r
        self.assertEqual(r.ee_alloc_fails, ["Models/Foo.tex"])
        self.assertEqual(r.pool_misses, ["Models/Torch.tex"])
        self.assertEqual(r.prefetch_lead_us, 12674397)
        self.assertEqual(r.upload_linear, 147)
        self.assertEqual(r.vu1_path3_pressure, 1)
        self.assertEqual(r.vu1_fallbacks, ["timeout, VIF1=00000080"])
        self.assertEqual(r.max_region_texture_bytes, 158720)

    def test_end_of_run(self):
        r = self.r
        self.assertEqual((r.final_health, r.level_kills, r.rendered_frames), (-5, 3, 801))
        self.assertTrue(r.exit_complete)
        self.assertEqual(r.exit_start_frame, 790)
        self.assertEqual(r.usb_writes[0].io_us, 133074)
        self.assertAlmostEqual(r.allocs_per_frame, 20.0)
        self.assertTrue(r.level_profile.startswith("Levels/01_Hatshepsut.wld profile=1"))

    def test_check_flags_only_new_kinds(self):
        self.assertEqual(dict(self.r.drift), {})
        self.assertEqual(dict(self.r.unknown_kinds), {"BRAND NEW KIND": 1})

    def test_drift_detected(self):
        r = alog.parse_text("SSPS2 STATS: 10 fps, the format changed\n")
        self.assertIn("STATS", r.drift)

    def test_older_formats(self):
        r = alog.parse_text(OLD_FORMATS)
        self.assertEqual(dict(r.drift), {})
        self.assertEqual([w.io_us for w in r.usb_writes], [29562, 32997])
        self.assertEqual(r.pool_reclaimed_bytes, 0)

    def test_prefix_tolerated(self):
        r = alog.parse_text("[EE] 12.5s SSPS2 UPLOAD MODE: SWIZZLED\n")
        self.assertEqual(r.upload_mode, "SWIZZLED")


class CliTests(unittest.TestCase):
    def run_cli(self, *args):
        return subprocess.run([sys.executable, str(TOOL), *args], capture_output=True, text=True)

    def test_diff_markdown_and_json(self):
        with tempfile.TemporaryDirectory() as d:
            a, b = Path(d, "a.txt"), Path(d, "b.txt")
            a.write_text(LOG_A)
            b.write_text(LOG_A.replace("UPLOAD MODE: LINEAR", "UPLOAD MODE: SWIZZLED").replace("10 fps", "12 fps"))
            out = self.run_cli(str(a), str(b), "--markdown")
            self.assertEqual(out.returncode, 0, out.stderr)
            self.assertIn("| Average FPS | 15.0 fps | 16.0 fps | +1.0 fps (+6.7%) [BETTER] |", out.stdout)
            js = self.run_cli(str(a), "--json")
            self.assertEqual(json.loads(js.stdout)["upload_linear"], 147)
            chk = self.run_cli(str(a), "--check")
            self.assertEqual(chk.returncode, 0)
            b.write_text("SSPS2 HITCH: broken\n")
            self.assertEqual(self.run_cli(str(b), "--check").returncode, 2)


if __name__ == "__main__":
    unittest.main()
