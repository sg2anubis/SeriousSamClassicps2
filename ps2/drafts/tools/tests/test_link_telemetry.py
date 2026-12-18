import unittest
from test_analyze_ps2_log import alog


class LinkTests(unittest.TestCase):
    def test_snapshots(self):
        r = alog.parse_text("""SSPS2 HOST IO: manifest=OK skip=1 reuse=1
SSPS2 HOST IO: first-frame elapsed_ms=100 skipped=2 members=8 reused=1 reads=20 payload_KiB=24
SSPS2 HEAP SNAP: start sector=-1 free=100 top=30 blocks=5 largest_chunk=30 frag_pct=70
SSPS2 HEAP SNAP: end sector=33 free=40 top=20 blocks=2 largest_chunk=20 frag_pct=50
SSPS2 TRACK: IMA My Track.mp3 -> My Track.ogg
SSPS2 TRACK: VORBIS My Track.mp3 -> My Track.ogg
SSPS2 IMA HOST: bytes=200 read_us=120 max_read_us=40 calls=5 decode_us=80
SSPS2 IMA HOST: bytes=200 read_us=120 max_read_us=40 calls=5 decode_us=80""")
        self.assertFalse(r.drift or r.unknown_kinds)
        m = alog.to_json(r)["event_metrics"]
        self.assertEqual(m["First frame (ms)"], 100)
        self.assertEqual(m["Peak fragmentation (%)"], 70)
        self.assertEqual(m["Minimum free (bytes)"], 40)
        self.assertEqual(m["IMA HOST read_us"], 120)
        self.assertIn("IMA -> VORBIS", alog.format_single_report(r))

    def test_mixer(self):
        r = alog.parse_text("""SSPS2 IMA CACHE: open=1 peak_open=2 resident=6 peak_resident=8 evictions=1 fallback=0
SSPS2 MIXER: writes=30 short=2 stalled=1 errors=0 recovered_bytes=20 pending=0 dropped_bytes=4 last_req=8 result=-1 err=-2""")
        self.assertEqual(alog.event_metrics(r)["MIXER dropped_bytes"], 4)
        self.assertIn("IMA CACHE evictions", alog.format_diff_report(alog.parse_text(""), r))

    def test_stop(self):
        r = alog.parse_text("""SSPS2 GPU STOP: reason=timeout stage=flip frame=45 sector=13 qwc=0 marks=fa
SSPS2 TRAIL: frame=45 sector=13 stage=bind detail=My Fire.tex arg0=0 arg1=1
SSPS2 HOST IO: truncated""")
        self.assertTrue(r.fatal)
        self.assertIn("My Fire.tex", alog.format_single_report(r, True))
        self.assertIn("HOST IO", r.drift)

    def test_fallback_mode(self):
        report = alog.parse_text("SSPS2 SOUND MODE: PCM FALLBACK")
        self.assertIn("PCM FALLBACK", alog.format_single_report(report))

    def test_partial(self):
        r = alog.parse_text("SSPS2 WORLD IO: open host:game/Level.wld window=16384")
        self.assertFalse(r.fatal or r.exit_complete)
        self.assertNotIn("First frame (ms)", alog.event_metrics(r))
