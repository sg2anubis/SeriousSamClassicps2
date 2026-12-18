#!/usr/bin/env python3
"""
analyze-ps2-log.py - Serious Sam Classic PS2 (SSPS2LOG.TXT) telemetry analyzer and build diff.

Zero-dependency Python 3.8+ tool for one PS2 test run, or two runs side by side
(for example SWIZZLED vs LINEAR, or 001.89A vs 001.90).

Usage:
  Single report:            python3 ps2/drafts/tools/analyze-ps2-log.py SSPS2LOG.TXT
  A/B diff:                 python3 ps2/drafts/tools/analyze-ps2-log.py BASE.TXT CAND.TXT
  Markdown for GitHub:      python3 ps2/drafts/tools/analyze-ps2-log.py BASE.TXT CAND.TXT --markdown > diff.md
  Machine-readable:         python3 ps2/drafts/tools/analyze-ps2-log.py SSPS2LOG.TXT --json
  Format-drift check:       python3 ps2/drafts/tools/analyze-ps2-log.py SSPS2LOG.TXT --check

--check lists every "SSPS2 <KIND>:" line the analyzer knows but could not parse
(the game's printf changed) and every kind it has never seen. It exits 2 when a
known line failed to parse, so it can guard a build script.

Line formats were verified against the TraceRoom/printf strings in
ps2-hatshepsut-001.89a (0c6ab88) and the 001.89A PCSX2 run logs.
"""

from __future__ import annotations

import argparse
import json
import re
import statistics
import sys
from collections import Counter, defaultdict
from dataclasses import asdict, dataclass, field
from pathlib import Path
from typing import Callable, Dict, List, Optional, Tuple

INT = r"(-?\d+)"  # %ld fields (sector, heap, health) can be negative.


# =============================================================================
# DATA STRUCTURES
# =============================================================================

@dataclass
class HitchEntry:
    """One 'SSPS2 HITCH:' worst-frame summary. The worst line per area is kept."""
    area: str
    frame: int
    sector: int
    total_us: int
    tick_us: int
    game_us: int
    mover_us: int
    clip_us: int
    sound_us: int
    sector_load_us: int
    room_us: int
    effects_us: int
    submit_us: int
    flip_us: int
    packed_reads: int
    decodes: int

    @property
    def total_ms(self) -> float:
        return self.total_us / 1000.0


@dataclass
class StatsSample:
    fps: int
    worst_ms: int
    busy_ms: int
    triangles: int
    sector: int
    uv_mode: str
    heap_bytes: int


@dataclass
class CostSample:
    movers_us: int
    clip_us: int
    sound_us: int
    rejected_num: int
    rejected_den: int


@dataclass
class FrameSample:
    frame: int
    sector: int
    ms: int
    ticks: int
    game_us: int
    mover_us: int
    clip_us: int
    sound_us: int
    load_us: int
    room_us: int
    effects_us: int
    reads: int
    decodes: int


@dataclass
class PacingSample:
    """Periodic 'SSPS2 PACING: frames=...' line: game time vs wall time."""
    frames: int
    ticks: int
    max_ticks: int
    game_ms: int
    wall_ms: int
    timer_drop: int
    action_drop: int
    deferred: int


@dataclass
class GameHitch:
    frame: int
    sector: int
    ticks: int
    total_us: int
    net_us: int
    recv_us: int
    stream_us: int
    predict_us: int


@dataclass
class UsbWrite:
    mode: str
    sector: int
    bytes: int
    main_us: int
    io_us: int
    dropped_bytes: int
    dropped_lines: int
    reason: str


@dataclass
class LogReport:
    path: str
    events: List[dict] = field(default_factory=list)
    build: str = "unknown"
    git_rev: str = "unknown"
    upload_mode: str = "unknown"
    logger_mode: str = "unknown"
    log_target: str = "unknown"
    fx_mode: str = "unknown"
    video: str = "unknown"
    diagnostics_pacing: str = "unknown"
    audio_cap: Optional[int] = None
    opening_pcm_bytes: Optional[int] = None
    pacing_local_cap: Optional[int] = None

    stats_samples: List[StatsSample] = field(default_factory=list)
    cost_samples: List[CostSample] = field(default_factory=list)
    frame_samples: List[FrameSample] = field(default_factory=list)
    pacing_samples: List[PacingSample] = field(default_factory=list)
    game_hitch_lines: List[GameHitch] = field(default_factory=list)
    usb_writes: List[UsbWrite] = field(default_factory=list)
    hitches: Dict[str, HitchEntry] = field(default_factory=dict)
    hitch_gs: List[str] = field(default_factory=list)
    top_events: Counter = field(default_factory=Counter)  # GAME PHASES top_event id -> us

    # Memory, texture and pool diagnostics
    ee_alloc_fails: List[str] = field(default_factory=list)
    room_alloc_needs: List[str] = field(default_factory=list)
    pack_reduced: List[str] = field(default_factory=list)
    pool_misses: List[str] = field(default_factory=list)
    pool_zone_hits: Optional[int] = None
    pool_reclaimed_bytes: Optional[int] = None
    pool_free_bytes: Optional[int] = None
    prefetch_mode: Optional[str] = None
    prefetch_bytes: Optional[int] = None
    prefetch_longest_us: Optional[int] = None
    prefetch_lead_us: Optional[int] = None
    texture_pack_entries: Optional[int] = None
    texture_pack_bytes: Optional[int] = None
    max_region_texture_bytes: Optional[int] = None
    swizzled_pack_missing: bool = False
    heap_pcm_releases: int = 0
    tex_pops: int = 0
    tex_recovers: int = 0

    # Uploads
    first_upload: Optional[str] = None
    upload_fast: Optional[int] = None
    upload_linear: Optional[int] = None
    upload_aligned8k: Optional[int] = None
    upload_reduced: Optional[int] = None
    upload_fallback: Optional[int] = None
    upload_bind_us: Optional[int] = None

    # VU1
    vu1_buffer_lines: int = 0
    vu1_path3_pressure: int = 0
    vu1_max_send_wait_us: Optional[float] = None
    vu1_fallbacks: List[str] = field(default_factory=list)

    chamber_frames: Optional[int] = None
    chamber_reads: Optional[int] = None
    chamber_decodes: Optional[int] = None

    audio_peak_sfx: Optional[int] = None
    audio_limited_mixes: Optional[int] = None
    audio_skipped_segments: Optional[int] = None
    audio_cached_bytes: Optional[int] = None
    opening_sounds: Optional[str] = None
    extra_sounds: Optional[str] = None

    pacing_ticks: Optional[int] = None
    pacing_max: Optional[int] = None
    pacing_timer_drop: Optional[int] = None
    pacing_action_drop: Optional[int] = None
    pacing_deferred: Optional[int] = None

    game_hitches_total: int = 0
    game_peak_us: Optional[int] = None
    texture_reuploads_total: int = 0
    texture_recoveries_total: int = 0

    logger_dropped_bytes: Optional[int] = None
    logger_dropped_lines: Optional[int] = None
    logger_busy: Optional[int] = None
    logger_pending: Optional[int] = None
    rendered_frames: Optional[int] = None
    final_health: Optional[int] = None
    level_kills: Optional[int] = None
    checkpoint_reloads: Optional[int] = None
    final_heap_bytes: Optional[int] = None
    exit_stages: List[str] = field(default_factory=list)
    exit_start_frame: Optional[int] = None
    exit_complete: bool = False
    fatal: List[str] = field(default_factory=list)
    # ps2/drafts/alloc-counter: EE heap calls per 1-second interval
    alloc_samples: List[Tuple[int, int, int, int]] = field(default_factory=list)  # frames, allocs, bytes, peak
    level_profile: Optional[str] = None

    # Coverage (for --check)
    kind_counts: Counter = field(default_factory=Counter)
    parsed_lines: int = 0
    drift: Dict[str, List[str]] = field(default_factory=lambda: defaultdict(list))
    unknown_kinds: Counter = field(default_factory=Counter)

    # ---- derived values ----------------------------------------------------
    @property
    def label(self) -> str:
        return f"{self.build} ({self.upload_mode}/{self.logger_mode})"

    def _mean(self, values) -> Optional[float]:
        values = list(values)
        return float(statistics.mean(values)) if values else None

    @property
    def avg_fps(self) -> Optional[float]:
        return self._mean(s.fps for s in self.stats_samples)

    @property
    def min_fps(self) -> Optional[int]:
        return min((s.fps for s in self.stats_samples), default=None)

    @property
    def max_fps(self) -> Optional[int]:
        return max((s.fps for s in self.stats_samples), default=None)

    @property
    def avg_busy_ms(self) -> Optional[float]:
        return self._mean(s.busy_ms for s in self.stats_samples)

    @property
    def worst_stats_ms(self) -> Optional[int]:
        return max((s.worst_ms for s in self.stats_samples), default=None)

    @property
    def peak_heap_bytes(self) -> Optional[int]:
        return max((s.heap_bytes for s in self.stats_samples), default=None)

    @property
    def avg_movers_ms(self) -> Optional[float]:
        v = self._mean(c.movers_us for c in self.cost_samples)
        return None if v is None else v / 1000.0

    @property
    def avg_clip_ms(self) -> Optional[float]:
        v = self._mean(c.clip_us for c in self.cost_samples)
        return None if v is None else v / 1000.0

    @property
    def avg_sound_ms(self) -> Optional[float]:
        v = self._mean(c.sound_us for c in self.cost_samples)
        return None if v is None else v / 1000.0

    @property
    def game_speed_pct(self) -> Optional[float]:
        """Game time / wall time from PACING samples. 100% = game runs in real time."""
        wall = sum(p.wall_ms for p in self.pacing_samples)
        if not wall:
            return None
        return 100.0 * sum(p.game_ms for p in self.pacing_samples) / wall

    @property
    def p95_frame_ms(self) -> Optional[float]:
        """p95 of traced FRAME lines. The game only traces frames around slowdowns."""
        if len(self.frame_samples) < 2:
            return None
        ms = sorted(f.ms for f in self.frame_samples)
        return float(ms[min(len(ms) - 1, int(round(0.95 * (len(ms) - 1))))])

    @property
    def worst_game_hitch_ms(self) -> Optional[float]:
        if not self.game_hitch_lines:
            return None
        return max(g.total_us for g in self.game_hitch_lines) / 1000.0

    @property
    def usb_max_io_ms(self) -> Optional[float]:
        if not self.usb_writes:
            return None
        return max(w.io_us for w in self.usb_writes) / 1000.0

    @property
    def allocs_per_frame(self) -> Optional[float]:
        frames = sum(a[0] for a in self.alloc_samples)
        return sum(a[1] for a in self.alloc_samples) / frames if frames else None

    @property
    def usb_max_main_us(self) -> Optional[int]:
        return max((w.main_us for w in self.usb_writes), default=None)

    def sector_fps_summary(self) -> Dict[int, Dict[str, float]]:
        grouped: Dict[int, List[StatsSample]] = defaultdict(list)
        for sample in self.stats_samples:
            grouped[sample.sector].append(sample)
        summary: Dict[int, Dict[str, float]] = {}
        for sector, samples in sorted(grouped.items()):
            summary[sector] = {
                "samples": float(len(samples)),
                "avg_fps": float(statistics.mean(s.fps for s in samples)),
                "min_fps": float(min(s.fps for s in samples)),
                "max_fps": float(max(s.fps for s in samples)),
                "worst_ms": float(max(s.worst_ms for s in samples)),
                "avg_busy_ms": float(statistics.mean(s.busy_ms for s in samples)),
                "max_triangles": float(max(s.triangles for s in samples)),
            }
        return summary


# =============================================================================
# LINE PATTERNS
# =============================================================================
# Each kind (the text between "SSPS2 " and the first ':') maps to a list of
# (regex, handler). Kinds in FREEFORM_KINDS have variants we deliberately do
# not parse, so an unmatched line there is not reported as drift.

KIND_RE = re.compile(r"SSPS2 ([A-Z0-9][A-Z0-9 _-]*?):")

Handler = Callable[[LogReport, "re.Match[str]"], None]
PATTERNS: Dict[str, List[Tuple["re.Pattern[str]", Handler]]] = defaultdict(list)


def pattern(kind: str, regex: str):
    compiled = re.compile(regex)

    def wrap(fn: Handler) -> Handler:
        PATTERNS[kind].append((compiled, fn))
        return fn

    return wrap


def ints(m: "re.Match[str]", *groups: int) -> List[int]:
    return [int(m.group(g)) for g in groups]


@pattern("LOG", r"SSPS2 LOG:\s*build\s+(\S+)\s+git=(\S+)")
def _log_build(r, m):
    r.build, r.git_rev = m.group(1), m.group(2)


@pattern("LOG", r"SSPS2 LOG:\s*writing to\s+(\S+)")
def _log_target(r, m):
    r.log_target = m.group(1)


@pattern("LOG", r"SSPS2 LOG:\s*USB unavailable, using memory card")
def _log_card(r, m):
    r.log_target = "memory card"


@pattern("UPLOAD MODE", r"SSPS2 UPLOAD MODE:\s*(\S+)")
def _upload_mode(r, m):
    r.upload_mode = m.group(1)


@pattern("UPLOAD", r"SSPS2 UPLOAD:\s*missing swizzled pack")
def _upload_missing(r, m):
    r.swizzled_pack_missing = True


@pattern("LOGGER", r"SSPS2 LOGGER:\s*mode=(\S+)")
def _logger_mode(r, m):
    r.logger_mode = m.group(1)


@pattern("FX", r"SSPS2 FX:\s*([^(]+)")
def _fx(r, m):
    r.fx_mode = m.group(1).strip()


@pattern("VIDEO", r"SSPS2 VIDEO:\s*(\d+x\d+) framebuffer, (\S+) output")
def _video(r, m):
    r.video = f"{m.group(1)} {m.group(2)}"


@pattern("DIAGNOSTICS", r"SSPS2 DIAGNOSTICS:\s*mode=(\S+)(?: pacing=(\S+))?")
def _diag(r, m):
    r.diagnostics_pacing = m.group(2) or f"mode={m.group(1)}"


@pattern("PACING", r"SSPS2 PACING:\s*local_cap=(\d+)")
def _pacing_boot(r, m):
    r.pacing_local_cap = int(m.group(1))


@pattern("PACING", r"SSPS2 PACING:\s*frames=(\d+) ticks=(\d+) max=(\d+) game_ms=(\d+) wall_ms=(\d+) "
                   r"timer_drop=(\d+) action_drop=(\d+) deferred=(\d+)")
def _pacing_sample(r, m):
    r.pacing_samples.append(PacingSample(*ints(m, 1, 2, 3, 4, 5, 6, 7, 8)))


@pattern("AUDIO", r"SSPS2 AUDIO:\s*cap=(\d+)\s+opening_pcm=" + INT + r"\s*B")
def _audio_boot(r, m):
    r.audio_cap, r.opening_pcm_bytes = ints(m, 1, 2)


@pattern("STATS", r"SSPS2 STATS:\s*(\d+)\s*fps,\s*worst\s*(\d+)\s*ms,\s*busy\s*(\d+)\s*ms,\s*"
                  r"(\d+)\s*triangles,\s*sector\s*" + INT + r",\s*(.*?),\s*heap\s*" + INT + r"\s*B")
def _stats(r, m):
    r.stats_samples.append(StatsSample(
        fps=int(m.group(1)), worst_ms=int(m.group(2)), busy_ms=int(m.group(3)),
        triangles=int(m.group(4)), sector=int(m.group(5)), uv_mode=m.group(6).strip(),
        heap_bytes=int(m.group(7))))


@pattern("COST", r"SSPS2 COST:\s*us/frame\s*movers=(\d+)\s+clip=(\d+)\s+sound=(\d+)\s+rejected=(\d+)/(\d+)")
def _cost(r, m):
    r.cost_samples.append(CostSample(*ints(m, 1, 2, 3, 4, 5)))


@pattern("TRACE COUNTS", r"SSPS2 TRACE COUNTS:\s*frame=\d+\s+game_hitches=(\d+)\s+game_peak_us=(\d+)\s+"
                         r"texture_reuploads=(\d+)(?:\s+texture_recoveries=(\d+))?")
def _trace(r, m):
    hitches, peak, reup = ints(m, 1, 2, 3)
    recov = int(m.group(4) or 0)
    r.game_hitches_total += hitches
    r.game_peak_us = max(peak, r.game_peak_us or 0)
    r.texture_reuploads_total += reup
    r.texture_recoveries_total += recov


@pattern("FRAME", r"SSPS2 FRAME:\s*frame=(\d+)\s+sector=" + INT + r"\s+ms=(\d+)\s+ticks=(\d+)\s+us\s+"
                  r"game=(\d+)\s+mover=(\d+)\s+clip=(\d+)\s+sound=(\d+)\s+load=(\d+)\s+"
                  r"room=(\d+)\s+effects=(\d+)\s+reads=(\d+)\s+decodes=(\d+)")
def _frame(r, m):
    r.frame_samples.append(FrameSample(*ints(m, *range(1, 14))))


@pattern("HITCH", r"SSPS2 HITCH:\s*(.+?)\s+frame\s+(\d+)\s+sector\s+" + INT + r"\s+total\s+(\d+)\s*us,\s*"
                  r"tick\s+(\d+),\s*game\s+(\d+)\s*\(mover\s+(\d+),\s*clip\s+(\d+)/\d+\),\s*"
                  r"sound\s+(\d+),\s*sector load\s+(\d+),\s*room\s+(\d+),\s*effects\s+(\d+),\s*"
                  r"submit\s+(\d+),\s*flip\s+(\d+),\s*packed reads\s+(\d+),\s*decodes\s+(\d+)")
def _hitch(r, m):
    area = m.group(1).strip().lower()
    entry = HitchEntry(area, *ints(m, *range(2, 17)))
    old = r.hitches.get(area)
    if old is None or entry.total_us > old.total_us:
        r.hitches[area] = entry


@pattern("HITCH GS", r"SSPS2 HITCH GS:\s*(.*)")
def _hitch_gs(r, m):
    r.hitch_gs.append(m.group(1).strip())


@pattern("GAME HITCH", r"SSPS2 GAME HITCH:\s*frame=(\d+) sector_before=" + INT + r" ticks=(\d+) total=(\d+) us "
                       r"net=(\d+) recv=(\d+) stream=(\d+) predict=(\d+)")
def _game_hitch(r, m):
    r.game_hitch_lines.append(GameHitch(*ints(m, *range(1, 9))))


@pattern("GAME PHASES", r"SSPS2 GAME PHASES:.*top_event=(\d+):(\d+)")
def _phases(r, m):
    r.top_events[int(m.group(1))] += int(m.group(2))


@pattern("ROOM ALLOCATION", r"SSPS2 ROOM ALLOCATION:\s*(.+?) reduced .*reason=ee_alloc_fail")
def _alloc_fail(r, m):
    r.ee_alloc_fails.append(m.group(1))


@pattern("ROOM ALLOCATION", r"SSPS2 ROOM ALLOCATION:\s*(.+?) needs (\d+) B")
def _alloc_needs(r, m):
    r.room_alloc_needs.append(f"{m.group(1)} ({m.group(2)} B)")


@pattern("PACK REDUCED", r"SSPS2 PACK REDUCED:\s*(.+)")
def _pack_reduced(r, m):
    r.pack_reduced.append(m.group(1).strip())


@pattern("POOL MISS", r"SSPS2 POOL MISS:.*chunks=\S+\s+(.+?)\s*$")
def _pool_miss(r, m):
    r.pool_misses.append(m.group(1))


@pattern("POOL ZONE HITS", r"SSPS2 POOL ZONE HITS:\s*(\d+)")
def _pool_hits(r, m):
    r.pool_zone_hits = int(m.group(1))


@pattern("POOL RELEASE", r"SSPS2 POOL RELEASE:\s*reclaimed=" + INT + r" B(?: free=(\d+))?")
def _pool_release(r, m):
    r.pool_reclaimed_bytes = int(m.group(1))
    if m.group(2):
        r.pool_free_bytes = int(m.group(2))


@pattern("PREFETCH", r"SSPS2 PREFETCH:\s*(\S+)\s+(\d+)\s+bytes,.*?longest service\s+(\d+)\s*us(?:, lead (\d+) us)?")
def _prefetch(r, m):
    r.prefetch_mode = m.group(1)
    r.prefetch_bytes, r.prefetch_longest_us = ints(m, 2, 3)
    if m.group(4):
        r.prefetch_lead_us = int(m.group(4))


@pattern("TEXTURE PACK", r"SSPS2 TEXTURE PACK:\s*(\d+) entries, " + INT + " bytes")
def _tex_pack(r, m):
    r.texture_pack_entries, r.texture_pack_bytes = ints(m, 1, 2)


@pattern("REGION", r"SSPS2 REGION:.*?(\d+) texture bytes")
def _region(r, m):
    r.max_region_texture_bytes = max(int(m.group(1)), r.max_region_texture_bytes or 0)


@pattern("HEAP", r"SSPS2 HEAP:\s*released idle PCM")
@pattern("ZIP MEMORY", r"SSPS2 ZIP MEMORY:\s*released idle PCM")
def _heap_release(r, m):
    r.heap_pcm_releases += 1


@pattern("TEX POP", r"SSPS2 TEX POP:")
def _tex_pop(r, m):
    r.tex_pops += 1


@pattern("TEX RECOVER", r"SSPS2 TEX RECOVER:")
def _tex_recover(r, m):
    r.tex_recovers += 1


@pattern("FIRST UPLOAD", r"SSPS2 FIRST UPLOAD:\s*(fast=\d+ linear=\d+)")
def _first_upload(r, m):
    r.first_upload = m.group(1)


@pattern("UPLOAD END", r"SSPS2 UPLOAD END:\s*fast=(\d+)\s+linear=(\d+)\s+aligned8k=(\d+)\s+"
                       r"reduced=(\d+)\s+fallback=(\d+)\s+bind_us=(\d+)")
def _upload_end(r, m):
    (r.upload_fast, r.upload_linear, r.upload_aligned8k,
     r.upload_reduced, r.upload_fallback, r.upload_bind_us) = ints(m, *range(1, 7))


@pattern("VU1 BUFFER", r"SSPS2 VU1 BUFFER:\s*(.+?), \d+ kicks,.*send/wait (\d+) us")
def _vu1_buffer(r, m):
    r.vu1_buffer_lines += 1
    if "pressure" in m.group(1).lower():
        r.vu1_path3_pressure += 1
    r.vu1_max_send_wait_us = max(float(m.group(2)), r.vu1_max_send_wait_us or 0.0)


@pattern("VU1 REF", r"SSPS2 VU1 REF:")
def _vu1_ref(r, m):
    pass


@pattern("VU1", r"SSPS2 VU1:\s*falling back to EE \((.*)\)")
def _vu1_fallback(r, m):
    r.vu1_fallbacks.append(m.group(1))


@pattern("CHAMBER", r"SSPS2 CHAMBER:\s*frames=(\d+)\s+reads=(\d+)\s+decodes=(\d+)")
def _chamber(r, m):
    r.chamber_frames, r.chamber_reads, r.chamber_decodes = ints(m, 1, 2, 3)


@pattern("AUDIO END", r"SSPS2 AUDIO END:\s*peak_sfx=(\d+)\s+limited_mixes=(\d+)\s+"
                      r"skipped_segments=(\d+)\s+cached=" + INT + r"\s*B")
def _audio_end(r, m):
    (r.audio_peak_sfx, r.audio_limited_mixes,
     r.audio_skipped_segments, r.audio_cached_bytes) = ints(m, 1, 2, 3, 4)


@pattern("PREWARM", r"SSPS2 PREWARM:\s*(\d+/\d+) opening sounds ready")
def _prewarm_open(r, m):
    r.opening_sounds = m.group(1)


@pattern("PREWARM", r"SSPS2 PREWARM:\s*(\d+/\d+) extra sounds ready")
def _prewarm_extra(r, m):
    r.extra_sounds = m.group(1)


@pattern("PACING END", r"SSPS2 PACING END:\s*ticks=(\d+)\s+max=(\d+)\s+timer_drop=(\d+)\s+"
                       r"action_drop=(\d+)\s+deferred=(\d+)")
def _pacing_end(r, m):
    (r.pacing_ticks, r.pacing_max, r.pacing_timer_drop,
     r.pacing_action_drop, r.pacing_deferred) = ints(m, *range(1, 6))


@pattern("LOGGER END", r"SSPS2 LOGGER END:\s*dropped_bytes=(\d+)\s+dropped_lines=(\d+)(?:\s+busy=(\d+)\s+pending=(\d+))?")
def _logger_end(r, m):
    r.logger_dropped_bytes, r.logger_dropped_lines = ints(m, 1, 2)
    if m.group(3) is not None:
        r.logger_busy, r.logger_pending = ints(m, 3, 4)


@pattern("USB WRITE", r"SSPS2 USB WRITE:\s*mode=(\S+) rf=\d+ sector=" + INT + r" bytes=(\d+) main_us=(\d+) "
                      r"io_us=(\d+) dropped_bytes=(\d+) dropped_lines=(\d+) busy=\d+ reason=(\S+)")
def _usb_write(r, m):
    r.usb_writes.append(UsbWrite(m.group(1), *ints(m, 2, 3, 4, 5, 6, 7), m.group(8)))


# 001.83-001.87 synchronous logger: elapsed_us is the whole write on the main thread.
@pattern("USB WRITE", r"SSPS2 USB WRITE:\s*rf=\d+ sector=" + INT + r" bytes=(\d+) elapsed_us=(\d+) "
                      r"since_commit_us=\d+ dropped_bytes=(\d+)(?: reason=(\S+))?")
def _usb_write_sync(r, m):
    sector, size, elapsed, dropped = ints(m, 1, 2, 3, 4)
    r.usb_writes.append(UsbWrite("sync", sector, size, elapsed, elapsed, dropped, 0, m.group(5) or "interval"))


@pattern("PLAY", r"SSPS2 PLAY:\s*final health\s*" + INT + r",\s*level kills\s*" + INT + r",\s*"
                 r"(\d+)\s*checkpoint reloads,\s*EE heap\s*" + INT + r"\s*B")
def _play_end(r, m):
    r.final_health, r.level_kills, r.checkpoint_reloads, r.final_heap_bytes = ints(m, 1, 2, 3, 4)


@pattern("PLAY", r"SSPS2 PLAY:\s*rendered\s+(\d+)\s+game-camera frames")
def _play_frames(r, m):
    r.rendered_frames = int(m.group(1))


@pattern("EXIT", r"SSPS2 EXIT:\s*stage=(\S+)")
def _exit_stage(r, m):
    r.exit_stages.append(m.group(1))


@pattern("EXIT", r"SSPS2 EXIT:\s*Start pressed at frame (\d+)")
def _exit_start(r, m):
    r.exit_start_frame = int(m.group(1))


@pattern("EXIT", r"SSPS2 EXIT:\s*engine shutdown complete")
def _exit_done(r, m):
    r.exit_complete = True


@pattern("ALLOC", r"SSPS2 ALLOC:\s*frames=(\d+) allocs=(\d+) frees=\d+ bytes=(\d+) peak_frame_allocs=(\d+)")
def _alloc(r, m):
    r.alloc_samples.append(tuple(ints(m, 1, 2, 3, 4)))


@pattern("LEVEL", r"SSPS2 LEVEL:\s*(.*)")
def _level(r, m):
    r.level_profile = m.group(1).strip()


@pattern("FATAL", r"SSPS2 FATAL:\s*(.*)")
def _fatal(r, m):
    r.fatal.append(m.group(1).strip())


# Kinds whose other variants are free text or one-off milestones.
FREEFORM_KINDS = {"LOG", "PLAY", "EXIT", "UPLOAD", "VU1", "PREWARM", "PREFETCH", "PACING", "AUDIO", "VIDEO", "DIAGNOSTICS"}

# Kinds the game prints that carry no numbers this tool aggregates. Seen but not drift.
INFO_KINDS = {
    "APPROACH CLEAR", "APPROACH PREWARM", "BREADCRUMB", "BRUSH PROJECTIONS", "CHAMBER DECODE",
    "COLLISION AUDIT", "CONTROLS", "CPU", "DETAIL", "DOOR PACK", "DOOR PRIORITY", "ENEMY DRAW",
    "ENTITY ID", "ENTRY DECODE", "ENTRY PACK", "FIRE", "FRAME BUDGET", "FX PROFILE", "GS",
    "HISTORY", "HITCH TEX", "HUD FONT", "IMPACT PREWARM", "IOP", "LIBRW", "LIGHT STATE", "LIVE",
    "MODEL", "MODEL VU0", "MOVERS", "MUSIC", "PAD", "PARTICLES", "PCM LOAD", "POOL ASSET",
    "POOL PRESSURE", "POOL STATE", "PORTAL", "PROFILE", "RAMP CACHE", "RAMP UV", "ROOM", "ROUTE",
    "RUNTIME", "SECTOR 33 ENTRY", "SESSION", "SHOTGUN CACHE", "SIMULATION", "SKY", "SOAK", "SPAWN",
    "TEX BIND", "TEX SOURCE", "USB", "TEXTURE DIAGNOSTIC", "TICK HANDLERS", "UV MODE", "WALK",
    "WEAPON SWITCH", "WORLD", "XGKICK",
}


# =============================================================================
# PARSER
# =============================================================================

# Keep the original event sequence for JSON and for investigating a truncated log.
# A missing field should trigger --check rather than silently turning into zero.
EVENTS = {
    "TIMER": ["frame=# prev_sector=# us=# usb_pending=# network=# mixer=# calls=# available=# write=# voices=# decode=# read=#"],
    "RUN": [r"\S+ frames=# health=# kills=#"],
    "SPU END": ["active=# bytes=# starts=# peak=# batches=# errors=# env_mask=[a-fA-F0-9]+"],
    "ALLOC FAIL": [r"frame=# sector=# op=\S+ bytes=# align=# ra=\w+ origin=\w+"],
    "HOST IO": [r"manifest=\S+ skip=# reuse=#(?: world=#)?",
                r"\S+ elapsed_ms=# skipped=# members=# reused=# reads=# payload_KiB=#"],
    "WORLD IO": [r"open .+ window=#", r"fallback .+",
                 r"close elapsed_ms=# fills=# fetched=# consumed=# rewinds=# seeks=# size_calls=#"],
    "TRACK": [r"(?:IMA|VORBIS) .+ -> .+"],
    "HEAP SNAP": [r".+ sector=# free=# top=# blocks=# largest_chunk=# frag_pct=#"],
    "IMA HOST": ["bytes=# read_us=# max_read_us=# calls=# decode_us=#"],
    "IMA CACHE": ["open=# peak_open=# resident=# peak_resident=# evictions=# fallback=#"],
    "VORBIS": ["calls=# samples=# reads=# bytes=# read_us=# decode_us=#"],
    "MIXER": ["writes=# short=# stalled=# errors=# recovered_bytes=# pending=# dropped_bytes=# last_req=# result=# err=#"],
    "GPU MARK": [r"frame=# sector=# stage=\S+ qwc=#"],
    "GPU ENTER": ["frame=# sector=#"],
    "GPU LIVE": ["frame=# sector=# marks=[a-fA-F0-9]+"],
    "GPU STOP": [r"reason=.+ stage=\S+ frame=# sector=# qwc=# marks=[a-fA-F0-9]+"],
    "GPU REGS": [r"csr=\w+ gif=\w+ vif1=\w+ d1=\w+/# d2=\w+/#"],
    "LAST TEXTURE": [r".*"],
    "TRAIL": [r"frame=# sector=# stage=\S+ detail=.* arg0=# arg1=#"],
    "IO": [r"frame=# sector=# last=\S+ pool=#/# poolBytes=# music=#/# musicBytes=# usb=#/# pending=# rpc=# discarded=#"],
    "ROOM VU1": ["frame=# sector=# triangles=# us=#"],
    "MESH PLAN": ["sector=# batches=# surfaces=# vertices=# spare_bytes=#"],
    "OPTIONS": [r"fx=\S+ video=\S+ freeze=\S+ pacing=\S+"],
    "MUSIC PACK": ["host tracks=# pool=# page=#", "unavailable or invalid, fallback VORBIS"],
    "SOUND MODE": [r"SPU2|PCM(?: FALLBACK)?"],
    **{k: [r"\S+"] for k in ("ROOM MODE", "FIRE MODE", "POOL MODE", "MUSIC REQUEST",
                              "SOUND REQUEST", "CORRIDOR SYNC LOG")},
}


def record_event(rep, match):
    kind, body = match.groups()
    fields = dict(re.findall(r"\b(\w+)=(\S+)", body))
    rep.events.append({"kind": kind, "text": body, "fields": fields})
    if kind == "RUN":
        rep.rendered_frames = int(fields["frames"])
        rep.level_kills = int(fields["kills"])
        rep.final_health = int(fields["health"])
    if kind == "GPU STOP":
        rep.fatal.append("GPU STOP " + body)


for kind, formats in EVENTS.items():
    for fmt in formats:
        pattern(kind, r"^SSPS2 (" + re.escape(kind) + r"):\s*(" + fmt.replace("#", r"-?\d+") + r")$")(record_event)


def event_metrics(rep):
    # The host/audio counters are snapshots. Never add repeated totals.
    metrics = {}
    for event in rep.events:
        kind, fields = event["kind"], event["fields"]
        if kind == "HOST IO" and event["text"].startswith("first-frame "):
            metrics.setdefault("First frame (ms)", int(fields["elapsed_ms"]))
        if kind == "ALLOC FAIL":
            metrics["Failed allocations"] = metrics.get("Failed allocations", 0) + 1
        if kind == "TIMER":
            metrics["Peak timer (us)"] = max(metrics.get("Peak timer (us)", 0), int(fields["us"]))
        if kind == "HEAP SNAP":
            for name, key, op in (("Minimum free (bytes)", "free", min),
                                  ("Peak fragmentation (%)", "frag_pct", max)):
                value = int(fields[key])
                if value >= 0:
                    metrics[name] = op(metrics.get(name, value), value)
        if kind in ("IMA HOST", "IMA CACHE", "VORBIS", "MIXER", "HOST IO"):
            for key in ("reads", "read_us", "max_read_us", "decode_us", "fallback",
                        "evictions", "short", "stalled", "errors", "dropped_bytes"):
                if key in fields:
                    metrics[kind + " " + key] = int(fields[key])
    return metrics


def event_summary(rep):
    latest = {}
    codecs = []
    trail = []
    for event in rep.events:
        kind, body = event["kind"], event["text"]
        if kind == "TRACK":
            codec = body.split()[0]
            if not codecs or codecs[-1] != codec:
                codecs.append(codec)
        elif kind == "TRAIL":
            trail.append(body)
        elif kind != "GPU STOP":
            label = "HOST IO manifest" if kind == "HOST IO" and body.startswith("manifest=") else kind
            latest[label] = body
    rows = [[k, v] for k, v in latest.items()]
    if codecs:
        rows.append(["Observed track codecs", " -> ".join(codecs)])
    return rows + [["TRAIL", t] for t in trail[-8:]]


def parse_text(text: str, path: str = "<text>") -> LogReport:
    report = LogReport(path=path)
    for raw_line in text.splitlines():
        line = raw_line.strip().replace("\x00", "")
        if "SSPS2" not in line:
            continue
        km = KIND_RE.search(line)
        if not km:
            continue
        kind = km.group(1).strip()
        line = line[km.start():]  # tolerate timestamps / emulator prefixes
        report.kind_counts[kind] += 1
        handlers = PATTERNS.get(kind)
        if handlers:
            for regex, fn in handlers:
                m = regex.search(line)
                if m:
                    fn(report, m)
                    report.parsed_lines += 1
                    break
            else:
                if kind not in FREEFORM_KINDS:
                    report.drift[kind].append(line[:200])
        elif kind not in INFO_KINDS and not kind.startswith("TEST "):
            report.unknown_kinds[kind] += 1
    return report


def parse_log(filepath: Path) -> LogReport:
    try:
        text = filepath.read_text(encoding="utf-8", errors="replace")
    except OSError as exc:
        raise RuntimeError(f"Unable to read log file '{filepath}': {exc}") from exc
    return parse_text(text, str(filepath))


# =============================================================================
# FORMATTING
# =============================================================================

def fmt_val(val, unit: str = "", decimals: int = 1) -> str:
    if val is None:
        return "n/a"
    if isinstance(val, int) or decimals == 0:
        return f"{int(round(val))}{unit}"
    return f"{val:.{decimals}f}{unit}"


def fmt_delta(base, cand, lower_is_better: bool = True, unit: str = "", decimals: int = 1) -> str:
    if base is None or cand is None:
        return "n/a"
    diff = cand - base
    if abs(diff) < 0.5 * 10 ** (-decimals):
        return "0 (same)"
    sign = "+" if diff > 0 else ""
    pct_str = f" ({sign}{(diff / abs(base)) * 100.0:.1f}%)" if base != 0 else ""
    tag = "BETTER" if ((diff < 0) if lower_is_better else (diff > 0)) else "WORSE"
    if decimals == 0:
        return f"{sign}{int(round(diff))}{unit}{pct_str} [{tag}]"
    return f"{sign}{diff:.{decimals}f}{unit}{pct_str} [{tag}]"


def render_table(headers: List[str], rows: List[List[str]], markdown: bool = False) -> str:
    if markdown:
        lines = ["| " + " | ".join(headers) + " |", "| " + " | ".join(["---"] * len(headers)) + " |"]
        lines += ["| " + " | ".join(c.replace("|", "\\|") for c in row) + " |" for row in rows]
        return "\n".join(lines)
    widths = [len(h) for h in headers]
    for row in rows:
        for i, cell in enumerate(row):
            widths[i] = max(widths[i], len(cell))
    sep = "+-" + "-+-".join("-" * w for w in widths) + "-+"
    head = "| " + " | ".join(h.ljust(widths[i]) for i, h in enumerate(headers)) + " |"
    body = ["| " + " | ".join(c.ljust(widths[i]) for i, c in enumerate(row)) + " |" for row in rows]
    return "\n".join([sep, head, sep, *body, sep])


AREA_ORDER = ["courtyard", "doorway", "pool", "final chamber"]


def ordered_areas(*reports: LogReport) -> List[str]:
    keys = set()
    for r in reports:
        keys |= set(r.hitches)
    return [a for a in AREA_ORDER if a in keys] + sorted(keys - set(AREA_ORDER))


def heading(markdown: bool, text: str) -> str:
    return f"## {text}" if markdown else f"=== {text} ==="


def format_single_report(rep: LogReport, markdown: bool = False) -> str:
    out: List[str] = [heading(markdown, f"SSPS2 Telemetry Report: {rep.label}")]
    out.append(f"File: {rep.path} | Build: {rep.build} (git={rep.git_rev}) | Upload: {rep.upload_mode} | "
               f"Logger: {rep.logger_mode} -> {rep.log_target} | FX: {rep.fx_mode} | Video: {rep.video}")
    out.append(f"Session: {fmt_val(rep.rendered_frames, decimals=0)} frames | Kills: {fmt_val(rep.level_kills, decimals=0)} | "
               f"Avg FPS: {fmt_val(rep.avg_fps, ' fps')} (min {fmt_val(rep.min_fps, decimals=0)}, "
               f"max {fmt_val(rep.max_fps, decimals=0)}) | Avg Busy: {fmt_val(rep.avg_busy_ms, ' ms')} | "
               f"Game speed: {fmt_val(rep.game_speed_pct, '%')} of real time | "
               f"Clean exit: {'yes' if rep.exit_complete else 'no'}")
    if rep.events:
        out.append(heading(markdown, "Latest telemetry and track changes"))
        out.append(render_table(["Record", "Last observation"], event_summary(rep), markdown))
        metrics = event_metrics(rep)
        if metrics:
            out.append(render_table(["Metric", "Value"], [[k, str(v)] for k, v in metrics.items()], markdown))
        out.append("")
    if rep.fatal:
        out.append("FATAL: " + " / ".join(rep.fatal))
    out.append("")

    if rep.hitches:
        out.append(heading(markdown, "Worst-Frame Hitches by Area"))
        rows = []
        for area in ordered_areas(rep):
            h = rep.hitches[area]
            rows.append([area.title(), str(h.sector), f"{h.total_ms:.1f} ms", f"{h.room_us / 1000:.1f} ms",
                         f"{h.game_us / 1000:.1f} ms", f"{h.effects_us / 1000:.1f} ms", f"{h.sound_us / 1000:.1f} ms",
                         f"{h.sector_load_us / 1000:.1f} ms", f"{h.packed_reads}/{h.decodes}"])
        out.append(render_table(["Area", "Sector", "Total", "Room", "Game", "Effects", "Sound", "SecLoad", "Reads/Dec"],
                                rows, markdown))
        out.append("")

    if rep.game_hitch_lines:
        out.append(heading(markdown, "Game-Tick Hitches (GAME HITCH)"))
        worst = sorted(rep.game_hitch_lines, key=lambda g: g.total_us, reverse=True)[:5]
        rows = [[str(g.frame), str(g.sector), f"{g.total_us / 1000:.1f} ms", f"{g.net_us / 1000:.1f} ms",
                 f"{g.stream_us / 1000:.1f} ms", f"{g.recv_us} us"] for g in worst]
        out.append(render_table(["Frame", "Sector", "Total", "Net", "Stream", "Recv"], rows, markdown))
        if rep.top_events:
            tops = ", ".join(f"event {k}: {v / 1000:.1f} ms" for k, v in rep.top_events.most_common(3))
            out.append(f"Top GAME PHASES events (summed): {tops}")
        out.append("")

    sector_summary = rep.sector_fps_summary()
    if sector_summary:
        out.append(heading(markdown, "Per-Sector FPS & Busy Time"))
        rows = [[f"Sector {sec}", str(int(d["samples"])), f"{d['avg_fps']:.1f}", str(int(d["min_fps"])),
                 str(int(d["max_fps"])), f"{d['avg_busy_ms']:.1f} ms", f"{int(d['worst_ms'])} ms",
                 str(int(d["max_triangles"]))] for sec, d in sector_summary.items()]
        out.append(render_table(["Sector", "Samples", "Avg FPS", "Min", "Max", "Avg Busy", "Worst Frame", "Max Tris"],
                                rows, markdown))
        out.append("")

    out.append(heading(markdown, "Hardware & Subsystem Health"))
    usb = "n/a"
    if rep.usb_writes:
        reasons = Counter(w.reason for w in rep.usb_writes)
        usb = (f"writes={len(rep.usb_writes)} | max io={fmt_val(rep.usb_max_io_ms, ' ms')} | "
               f"max main-thread={fmt_val(rep.usb_max_main_us, ' us', 0)} | reasons=" +
               ", ".join(f"{k}:{v}" for k, v in reasons.most_common()))
    rows = [
        ["Subsystem cost (ms/frame)", f"movers={fmt_val(rep.avg_movers_ms, 'ms', 2)} | clip={fmt_val(rep.avg_clip_ms, 'ms', 2)} | "
                                      f"sound={fmt_val(rep.avg_sound_ms, 'ms', 2)} | p95 traced slow frame={fmt_val(rep.p95_frame_ms, ' ms', 0)}"],
        ["Game pacing", f"speed={fmt_val(rep.game_speed_pct, '%')} | ticks={fmt_val(rep.pacing_ticks, decimals=0)} "
                        f"(max {fmt_val(rep.pacing_max, decimals=0)}/frame) | timer_drop={fmt_val(rep.pacing_timer_drop, decimals=0)} | "
                        f"deferred={fmt_val(rep.pacing_deferred, decimals=0)} | trace hitches={rep.game_hitches_total} "
                        f"(peak {fmt_val(None if rep.game_peak_us is None else rep.game_peak_us / 1000, ' ms')})"],
        ["Texture uploads", f"first={rep.first_upload or 'n/a'} | fast={fmt_val(rep.upload_fast, decimals=0)} | "
                            f"linear={fmt_val(rep.upload_linear, decimals=0)} | aligned8k={fmt_val(rep.upload_aligned8k, decimals=0)} | "
                            f"reduced={fmt_val(rep.upload_reduced, decimals=0)} | fallback={fmt_val(rep.upload_fallback, decimals=0)} | "
                            f"bind={fmt_val(rep.upload_bind_us, ' us', 0)}"
                            + (" | SWIZZLED PACK MISSING" if rep.swizzled_pack_missing else "")],
        ["Texture pack & regions", f"pack={fmt_val(rep.texture_pack_entries, decimals=0)} entries / "
                                   f"{fmt_val(rep.texture_pack_bytes, ' B', 0)} | pack downscales={len(rep.pack_reduced)} | "
                                   f"largest region={fmt_val(rep.max_region_texture_bytes, ' B', 0)} | "
                                   f"reuploads={rep.texture_reuploads_total} | recoveries={rep.texture_recoveries_total} | "
                                   f"TEX POP={rep.tex_pops}"],
        ["Memory & pool", f"ee_alloc_fail={len(rep.ee_alloc_fails)} | alloc_needs={len(rep.room_alloc_needs)} | "
                          f"pool_misses={len(rep.pool_misses)} | zone_hits={fmt_val(rep.pool_zone_hits, decimals=0)} | "
                          f"peak heap={fmt_val(rep.peak_heap_bytes, ' B', 0)} | final heap={fmt_val(rep.final_heap_bytes, ' B', 0)} | "
                          f"PCM releases={rep.heap_pcm_releases}"],
        ["EE heap calls", f"allocs/frame={fmt_val(rep.allocs_per_frame, '', 1)} | peak frame="
                          f"{fmt_val(max((a[3] for a in rep.alloc_samples), default=None), '', 0)} | "
                          f"level profile={rep.level_profile or 'n/a'}"],
        ["Pool prefetch", f"{rep.prefetch_mode or 'n/a'} {fmt_val(rep.prefetch_bytes, ' B', 0)} | "
                          f"longest service={fmt_val(rep.prefetch_longest_us, ' us', 0)} | "
                          f"lead={fmt_val(None if rep.prefetch_lead_us is None else rep.prefetch_lead_us / 1e6, ' s')} | "
                          f"release reclaimed={fmt_val(rep.pool_reclaimed_bytes, ' B', 0)}"],
        ["VU1", f"buffer reports={rep.vu1_buffer_lines} | Path 3 pressure={rep.vu1_path3_pressure} | "
                f"max send/wait={fmt_val(rep.vu1_max_send_wait_us, ' us', 0)} | EE fallbacks={len(rep.vu1_fallbacks)}"],
        ["Final chamber", f"frames={fmt_val(rep.chamber_frames, decimals=0)} | reads={fmt_val(rep.chamber_reads, decimals=0)} | "
                          f"decodes={fmt_val(rep.chamber_decodes, decimals=0)}"],
        ["Audio", f"cap={fmt_val(rep.audio_cap, decimals=0)} | opening={rep.opening_sounds or 'n/a'} | extra={rep.extra_sounds or 'n/a'} | "
                  f"peak_sfx={fmt_val(rep.audio_peak_sfx, decimals=0)} | limited_mixes={fmt_val(rep.audio_limited_mixes, decimals=0)} | "
                  f"skipped={fmt_val(rep.audio_skipped_segments, decimals=0)} | cached={fmt_val(rep.audio_cached_bytes, ' B', 0)}"],
        ["Logger / USB", f"dropped lines={fmt_val(rep.logger_dropped_lines, decimals=0)} | dropped bytes="
                         f"{fmt_val(rep.logger_dropped_bytes, decimals=0)} | {usb}"],
    ]
    out.append(render_table(["Category", "Telemetry"], rows, markdown))

    for title, items in (("EE alloc failures", rep.ee_alloc_fails), ("Allocation needs", rep.room_alloc_needs),
                         ("Pool misses", rep.pool_misses), ("Pack downscales", rep.pack_reduced),
                         ("VU1 EE fallbacks", rep.vu1_fallbacks), ("GS state at hitch", rep.hitch_gs[:3])):
        if items:
            out.append(f"{title}: " + "; ".join(items[:12]) + (" ..." if len(items) > 12 else ""))
    return "\n".join(out)


def diff_metrics(base: LogReport, cand: LogReport):
    """(name, base, cand, lower_is_better, unit, decimals)."""
    def hg(r: LogReport, attr: str):
        return getattr(r, attr)

    return [
        ("Average FPS", base.avg_fps, cand.avg_fps, False, " fps", 1),
        ("Minimum FPS", base.min_fps, cand.min_fps, False, " fps", 0),
        ("Avg busy time", base.avg_busy_ms, cand.avg_busy_ms, True, " ms", 1),
        ("p95 traced slow frame", base.p95_frame_ms, cand.p95_frame_ms, True, " ms", 0),
        ("Game speed (game/wall)", base.game_speed_pct, cand.game_speed_pct, False, "%", 1),
        ("Worst game-tick hitch", base.worst_game_hitch_ms, cand.worst_game_hitch_ms, True, " ms", 1),
        ("Timer drops", base.pacing_timer_drop, cand.pacing_timer_drop, True, "", 0),
        ("Avg movers cost", base.avg_movers_ms, cand.avg_movers_ms, True, " ms", 2),
        ("Avg clip cost", base.avg_clip_ms, cand.avg_clip_ms, True, " ms", 2),
        ("Avg sound cost", base.avg_sound_ms, cand.avg_sound_ms, True, " ms", 2),
        ("Fast uploads", base.upload_fast, cand.upload_fast, False, "", 0),
        ("Linear uploads", base.upload_linear, cand.upload_linear, True, "", 0),
        ("Upload bind time", base.upload_bind_us, cand.upload_bind_us, True, " us", 0),
        ("Texture downscales", base.upload_reduced, cand.upload_reduced, True, "", 0),
        ("Texture reuploads", base.texture_reuploads_total, cand.texture_reuploads_total, True, "", 0),
        ("EE alloc failures", len(base.ee_alloc_fails), len(cand.ee_alloc_fails), True, "", 0),
        ("Pool misses", len(base.pool_misses), len(cand.pool_misses), True, "", 0),
        ("Pool zone hits", base.pool_zone_hits, cand.pool_zone_hits, False, "", 0),
        ("Peak EE heap", base.peak_heap_bytes, cand.peak_heap_bytes, True, " B", 0),
        ("Chamber reads", base.chamber_reads, cand.chamber_reads, True, "", 0),
        ("Chamber decodes", base.chamber_decodes, cand.chamber_decodes, True, "", 0),
        ("Audio limited mixes", base.audio_limited_mixes, cand.audio_limited_mixes, True, "", 0),
        ("Audio skipped segments", base.audio_skipped_segments, cand.audio_skipped_segments, True, "", 0),
        ("VU1 max send/wait", base.vu1_max_send_wait_us, cand.vu1_max_send_wait_us, True, " us", 0),
        ("USB max write io", base.usb_max_io_ms, cand.usb_max_io_ms, True, " ms", 1),
        ("EE allocs per frame", base.allocs_per_frame, cand.allocs_per_frame, True, "", 1),
        ("Dropped log lines", base.logger_dropped_lines, cand.logger_dropped_lines, True, "", 0),
    ]


def format_diff_report(base: LogReport, cand: LogReport, markdown: bool = False) -> str:
    out: List[str] = [heading(markdown, f"SSPS2 Build Comparison: {base.label}  vs.  {cand.label}")]
    out.append(f"Baseline : {base.path} (git={base.git_rev}, {base.upload_mode}, {base.logger_mode})")
    out.append(f"Candidate: {cand.path} (git={cand.git_rev}, {cand.upload_mode}, {cand.logger_mode})")
    out.append("")

    areas = ordered_areas(base, cand)
    if areas:
        out.append(heading(markdown, "Worst-Frame Hitch Comparison (lower is better)"))
        rows = []
        for area in areas:
            b, c = base.hitches.get(area), cand.hitches.get(area)
            b_ms, c_ms = (b.total_ms if b else None), (c.total_ms if c else None)
            b_room, c_room = (b.room_us / 1000 if b else None), (c.room_us / 1000 if c else None)
            rows.append([area.title(), fmt_val(b_ms, " ms"), fmt_val(c_ms, " ms"),
                         fmt_delta(b_ms, c_ms, True, " ms"), f"{fmt_val(b_room, 'ms')} -> {fmt_val(c_room, 'ms')}"])
        out.append(render_table(["Area", "Baseline", "Candidate", "Delta", "Room Cost"], rows, markdown))
        out.append("")

    out.append(heading(markdown, "Core Performance, Upload & Memory Metrics"))
    rows = [[name, fmt_val(b, unit, dec), fmt_val(c, unit, dec), fmt_delta(b, c, lib, unit, dec)]
            for name, b, c, lib, unit, dec in diff_metrics(base, cand)]
    out.append(render_table(["Metric", "Baseline", "Candidate", "Delta"], rows, markdown))
    out.append("")

    left, right = event_metrics(base), event_metrics(cand)
    if left or right:
        rows = [[k, str(left.get(k, "n/a")), str(right.get(k, "n/a"))] for k in sorted(left.keys() | right.keys())]
        out.append(render_table(["Snapshot metric", "Baseline", "Candidate"], rows, markdown))
        out.append("")

    bs, cs = base.sector_fps_summary(), cand.sector_fps_summary()
    sectors = sorted(set(bs) | set(cs))
    if sectors:
        out.append(heading(markdown, "Per-Sector Average FPS Comparison"))
        rows = []
        for sec in sectors:
            b_fps = bs[sec]["avg_fps"] if sec in bs else None
            c_fps = cs[sec]["avg_fps"] if sec in cs else None
            b_w = bs[sec]["worst_ms"] if sec in bs else None
            c_w = cs[sec]["worst_ms"] if sec in cs else None
            rows.append([f"Sector {sec}", fmt_val(b_fps, " fps"), fmt_val(c_fps, " fps"),
                         fmt_delta(b_fps, c_fps, False, " fps"), f"{fmt_val(b_w, 'ms', 0)} -> {fmt_val(c_w, 'ms', 0)}"])
        out.append(render_table(["Sector", "Baseline Avg", "Candidate Avg", "FPS Delta", "Worst Frame"], rows, markdown))
    return "\n".join(out)


def format_check(rep: LogReport) -> str:
    total = sum(rep.kind_counts.values())
    out = [f"{rep.path}: {total} SSPS2 lines, {len(rep.kind_counts)} kinds, {rep.parsed_lines} parsed into metrics"]
    if rep.drift:
        out.append("FORMAT DRIFT (known kind, pattern did not match):")
        for kind, lines in sorted(rep.drift.items()):
            out.append(f"  {kind}: {len(lines)} line(s), e.g. {lines[0]}")
    else:
        out.append("No format drift.")
    if rep.unknown_kinds:
        out.append("NEW KINDS (not in this tool yet): " +
                   ", ".join(f"{k} x{v}" for k, v in rep.unknown_kinds.most_common()))
    return "\n".join(out)


def to_json(rep: LogReport) -> dict:
    skip = {"top_events", "kind_counts", "unknown_kinds", "drift", "hitches"}
    data = {f: asdict(getattr(rep, f)) if hasattr(getattr(rep, f), "__dataclass_fields__") else
            [asdict(x) if hasattr(x, "__dataclass_fields__") else x for x in getattr(rep, f)]
            if isinstance(getattr(rep, f), list) else getattr(rep, f)
            for f in rep.__dataclass_fields__ if f not in skip}
    data["hitches"] = {k: asdict(v) for k, v in rep.hitches.items()}
    data["drift"] = dict(rep.drift)
    for name in ("top_events", "kind_counts", "unknown_kinds"):
        data[name] = {str(k): v for k, v in getattr(rep, name).items()}
    for name in ("avg_fps", "min_fps", "max_fps", "avg_busy_ms", "worst_stats_ms", "peak_heap_bytes", "avg_movers_ms",
                 "avg_clip_ms", "avg_sound_ms", "game_speed_pct", "p95_frame_ms", "worst_game_hitch_ms", "usb_max_io_ms",
                 "allocs_per_frame"):
        data[name] = getattr(rep, name)
    data["event_metrics"] = event_metrics(rep)
    data["sectors"] = rep.sector_fps_summary()
    return data


# =============================================================================
# CLI
# =============================================================================

def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="Analyze one SSPS2LOG.TXT or diff two PS2 test runs.")
    parser.add_argument("logs", nargs="+", type=Path, help="1 log (report) or 2 logs (baseline candidate).")
    parser.add_argument("--markdown", "-m", action="store_true", help="Markdown tables for GitHub/Codex.")
    parser.add_argument("--json", action="store_true", help="Print parsed data as JSON.")
    parser.add_argument("--check", action="store_true",
                        help="Report format drift and unknown line kinds; exit 2 on drift.")
    args = parser.parse_args(argv)

    if len(args.logs) > 2 and not args.check:
        parser.error("Provide 1 log (report) or 2 logs (baseline vs candidate). --check accepts any number.")

    try:
        reports = [parse_log(p) for p in args.logs]
    except RuntimeError as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return 1

    if args.check:
        print("\n\n".join(format_check(r) for r in reports))
        return 2 if any(r.drift for r in reports) else 0
    if args.json:
        print(json.dumps([to_json(r) for r in reports] if len(reports) > 1 else to_json(reports[0]),
                         indent=2, default=str))
        return 0
    if len(reports) == 1:
        print(format_single_report(reports[0], markdown=args.markdown))
    else:
        print(format_diff_report(reports[0], reports[1], markdown=args.markdown))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
