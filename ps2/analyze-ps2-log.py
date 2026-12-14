#!/usr/bin/env python3
"""
analyze-ps2-log.py — Serious Sam Classic PS2 (SSPS2LOG.TXT) Telemetry Analyzer & Build Diff CLI

Zero-dependency Python 3 tool for inspecting single PS2 hardware test runs or
comparing two runs side by side (e.g., SWIZZLED vs. LINEAR, or 001.89A vs. 001.90).

Usage:
  Single log report:
    python analyze-ps2-log.py SSPS2LOG.TXT

  Side-by-side A/B diff (Baseline vs. Candidate):
    python analyze-ps2-log.py SSPS2LOG_001.89A_SWIZZLED.TXT SSPS2LOG_001.89A_LINEAR.TXT

  Export comparison as Markdown (great for Codex / GitHub):
    python analyze-ps2-log.py baseline.txt candidate.txt --markdown
"""

from __future__ import annotations

import argparse
import re
import statistics
import sys
from collections import defaultdict
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, List, Optional, Tuple


# =============================================================================
# DATA STRUCTURES
# =============================================================================

@dataclass
class HitchEntry:
    """Represents a single 'SSPS2 HITCH:' end-of-session worst-frame summary."""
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
    """Represents one periodic 'SSPS2 STATS:' sample."""
    fps: int
    worst_ms: int
    busy_ms: int
    triangles: int
    sector: int
    heap_bytes: int


@dataclass
class CostSample:
    """Represents one periodic 'SSPS2 COST:' sample (microseconds/frame)."""
    movers_us: int
    clip_us: int
    sound_us: int
    rejected_num: int
    rejected_den: int


@dataclass
class FrameSample:
    """Represents a detailed per-frame 'SSPS2 FRAME:' trace line."""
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
class LogReport:
    """Aggregated telemetry parsed from a single SSPS2LOG.TXT file."""
    path: str
    build: str = "unknown"
    git_rev: str = "unknown"
    upload_mode: str = "unknown"
    logger_mode: str = "unknown"
    fx_mode: str = "unknown"
    audio_cap: Optional[int] = None
    opening_pcm_bytes: Optional[int] = None
    pacing_local_cap: Optional[int] = None

    # Periodic samples
    stats_samples: List[StatsSample] = field(default_factory=list)
    cost_samples: List[CostSample] = field(default_factory=list)
    frame_samples: List[FrameSample] = field(default_factory=list)

    # End-of-run worst-frame hitches keyed by normalized area name
    hitches: Dict[str, HitchEntry] = field(default_factory=dict)

    # Memory, texture, and pool diagnostics
    ee_alloc_fails: List[str] = field(default_factory=list)
    pack_reduced_count: int = 0
    pool_misses: List[str] = field(default_factory=list)
    pool_zone_hits: Optional[int] = None
    prefetch_bytes: Optional[int] = None
    prefetch_longest_us: Optional[int] = None

    # Upload summary
    upload_fast: Optional[int] = None
    upload_linear: Optional[int] = None
    upload_aligned8k: Optional[int] = None
    upload_reduced: Optional[int] = None
    upload_fallback: Optional[int] = None
    upload_bind_us: Optional[int] = None

    # Final chamber summary
    chamber_frames: Optional[int] = None
    chamber_reads: Optional[int] = None
    chamber_decodes: Optional[int] = None

    # Audio & pacing summaries
    audio_peak_sfx: Optional[int] = None
    audio_limited_mixes: Optional[int] = None
    audio_skipped_segments: Optional[int] = None
    audio_cached_bytes: Optional[int] = None

    pacing_ticks: Optional[int] = None
    pacing_max: Optional[int] = None
    pacing_timer_drop: Optional[int] = None
    pacing_action_drop: Optional[int] = None
    pacing_deferred: Optional[int] = None

    # Trace counts (summed across intervals)
    game_hitches_total: int = 0
    texture_reuploads_total: int = 0
    texture_recoveries_total: int = 0

    # Logger & session completion
    logger_dropped_bytes: Optional[int] = None
    logger_dropped_lines: Optional[int] = None
    rendered_frames: Optional[int] = None
    level_kills: Optional[int] = None
    checkpoint_reloads: Optional[int] = None
    final_heap_bytes: Optional[int] = None

    @property
    def label(self) -> str:
        return f"{self.build} ({self.upload_mode}/{self.logger_mode})"

    @property
    def avg_fps(self) -> Optional[float]:
        if not self.stats_samples:
            return None
        return statistics.mean(s.fps for s in self.stats_samples)

    @property
    def min_fps(self) -> Optional[int]:
        return min((s.fps for s in self.stats_samples), default=None)

    @property
    def max_fps(self) -> Optional[int]:
        return max((s.fps for s in self.stats_samples), default=None)

    @property
    def avg_busy_ms(self) -> Optional[float]:
        if not self.stats_samples:
            return None
        return statistics.mean(s.busy_ms for s in self.stats_samples)

    @property
    def worst_stats_ms(self) -> Optional[int]:
        return max((s.worst_ms for s in self.stats_samples), default=None)

    @property
    def avg_movers_ms(self) -> Optional[float]:
        if not self.cost_samples:
            return None
        return statistics.mean(c.movers_us for c in self.cost_samples) / 1000.0

    @property
    def avg_clip_ms(self) -> Optional[float]:
        if not self.cost_samples:
            return None
        return statistics.mean(c.clip_us for c in self.cost_samples) / 1000.0

    @property
    def avg_sound_ms(self) -> Optional[float]:
        if not self.cost_samples:
            return None
        return statistics.mean(c.sound_us for c in self.cost_samples) / 1000.0

    def sector_fps_summary(self) -> Dict[int, Dict[str, float]]:
        """Group STATS samples by sector ID to inspect per-room performance."""
        grouped: Dict[int, List[StatsSample]] = defaultdict(list)
        for sample in self.stats_samples:
            grouped[sample.sector].append(sample)

        summary: Dict[int, Dict[str, float]] = {}
        for sector, samples in sorted(grouped.items()):
            summary[sector] = {
                "samples": float(len(samples)),
                "avg_fps": statistics.mean(s.fps for s in samples),
                "min_fps": float(min(s.fps for s in samples)),
                "max_fps": float(max(s.fps for s in samples)),
                "worst_ms": float(max(s.worst_ms for s in samples)),
                "avg_busy_ms": statistics.mean(s.busy_ms for s in samples),
            }
        return summary


# =============================================================================
# REGEX PATTERNS FOR SSPS2LOG.TXT
# =============================================================================

RE_BUILD = re.compile(r"SSPS2 LOG:\s*build\s+(\S+)\s+git=(\S+)")
RE_UPLOAD_MODE = re.compile(r"SSPS2 UPLOAD MODE:\s*(\S+)")
RE_LOGGER_MODE = re.compile(r"SSPS2 LOGGER:\s*mode=(\S+)")
RE_FX_MODE = re.compile(r"SSPS2 FX:\s*([^(]+)")
RE_PACING_BOOT = re.compile(r"SSPS2 PACING:\s*local_cap=(\d+)")
RE_AUDIO_BOOT = re.compile(r"SSPS2 AUDIO:\s*cap=(\d+)\s+opening_pcm=(\d+)\s*B")

RE_STATS = re.compile(
    r"SSPS2 STATS:\s*(\d+)\s*fps,\s*worst\s*(\d+)\s*ms,\s*busy\s*(\d+)\s*ms,\s*"
    r"(\d+)\s*triangles,\s*sector\s*(\d+),.*?heap\s*(\d+)\s*B"
)
RE_COST = re.compile(
    r"SSPS2 COST:\s*us/frame\s*movers=(\d+)\s+clip=(\d+)\s+sound=(\d+)\s+rejected=(\d+)/(\d+)"
)
RE_TRACE = re.compile(
    r"SSPS2 TRACE COUNTS:\s*frame=\d+\s+game_hitches=(\d+)\s+game_peak_us=\d+\s+"
    r"texture_reuploads=(\d+)\s+texture_recoveries=(\d+)"
)
RE_FRAME = re.compile(
    r"SSPS2 FRAME:\s*frame=(\d+)\s+sector=(\d+)\s+ms=(\d+)\s+ticks=(\d+)\s+us\s+"
    r"game=(\d+)\s+mover=(\d+)\s+clip=(\d+)\s+sound=(\d+)\s+load=(\d+)\s+"
    r"room=(\d+)\s+effects=(\d+)\s+reads=(\d+)\s+decodes=(\d+)"
)
RE_HITCH = re.compile(
    r"SSPS2 HITCH:\s*(.+?)\s+frame\s+(\d+)\s+sector\s+(\d+)\s+total\s+(\d+)\s*us,\s*"
    r"tick\s+(\d+),\s*game\s+(\d+)\s*\(mover\s+(\d+),\s*clip\s+(\d+)/\d+\),\s*"
    r"sound\s+(\d+),\s*sector load\s+(\d+),\s*room\s+(\d+),\s*effects\s+(\d+),\s*"
    r"submit\s+(\d+),\s*flip\s+(\d+),\s*packed reads\s+(\d+),\s*decodes\s+(\d+)"
)
RE_ALLOC_FAIL = re.compile(r"SSPS2 ROOM ALLOCATION:\s*(\S+).*reason=ee_alloc_fail")
RE_POOL_MISS = re.compile(r"SSPS2 POOL MISS:.*?\s(\S+\.tex)\s*$")
RE_POOL_HITS = re.compile(r"SSPS2 POOL ZONE HITS:\s*(\d+)")
RE_PREFETCH = re.compile(r"SSPS2 PREFETCH:\s*async\s+(\d+)\s+bytes,.*?longest service\s+(\d+)\s*us")
RE_UPLOAD_END = re.compile(
    r"SSPS2 UPLOAD END:\s*fast=(\d+)\s+linear=(\d+)\s+aligned8k=(\d+)\s+"
    r"reduced=(\d+)\s+fallback=(\d+)\s+bind_us=(\d+)"
)
RE_CHAMBER = re.compile(r"SSPS2 CHAMBER:\s*frames=(\d+)\s+reads=(\d+)\s+decodes=(\d+)")
RE_AUDIO_END = re.compile(
    r"SSPS2 AUDIO END:\s*peak_sfx=(\d+)\s+limited_mixes=(\d+)\s+"
    r"skipped_segments=(\d+)\s+cached=(\d+)\s*B"
)
RE_PACING_END = re.compile(
    r"SSPS2 PACING END:\s*ticks=(\d+)\s+max=(\d+)\s+timer_drop=(\d+)\s+"
    r"action_drop=(\d+)\s+deferred=(\d+)"
)
RE_LOGGER_END = re.compile(
    r"SSPS2 LOGGER END:\s*dropped_bytes=(\d+)\s+dropped_lines=(\d+)"
)
RE_PLAY_KILLS = re.compile(
    r"SSPS2 PLAY:\s*final health\s*-?\d+,\s*level kills\s*(\d+),\s*"
    r"(\d+)\s*checkpoint reloads,\s*EE heap\s*(\d+)\s*B"
)
RE_PLAY_FRAMES = re.compile(r"SSPS2 PLAY:\s*rendered\s+(\d+)\s+game-camera frames")


# =============================================================================
# LOG PARSER
# =============================================================================

def parse_log(filepath: Path) -> LogReport:
    """Parse an SSPS2LOG.TXT file into a structured LogReport."""
    report = LogReport(path=str(filepath))

    try:
        text = filepath.read_text(encoding="utf-8", errors="replace")
    except OSError as exc:
        raise RuntimeError(f"Unable to read log file '{filepath}': {exc}") from exc

    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line:
            continue

        if m := RE_BUILD.search(line):
            report.build, report.git_rev = m.group(1), m.group(2)
        elif m := RE_UPLOAD_MODE.search(line):
            report.upload_mode = m.group(1)
        elif m := RE_LOGGER_MODE.search(line):
            report.logger_mode = m.group(1)
        elif m := RE_FX_MODE.search(line):
            report.fx_mode = m.group(1).strip()
        elif m := RE_PACING_BOOT.search(line):
            report.pacing_local_cap = int(m.group(1))
        elif m := RE_AUDIO_BOOT.search(line):
            report.audio_cap = int(m.group(1))
            report.opening_pcm_bytes = int(m.group(2))
        elif m := RE_STATS.search(line):
            report.stats_samples.append(
                StatsSample(
                    fps=int(m.group(1)),
                    worst_ms=int(m.group(2)),
                    busy_ms=int(m.group(3)),
                    triangles=int(m.group(4)),
                    sector=int(m.group(5)),
                    heap_bytes=int(m.group(6)),
                )
            )
        elif m := RE_COST.search(line):
            report.cost_samples.append(
                CostSample(
                    movers_us=int(m.group(1)),
                    clip_us=int(m.group(2)),
                    sound_us=int(m.group(3)),
                    rejected_num=int(m.group(4)),
                    rejected_den=int(m.group(5)),
                )
            )
        elif m := RE_TRACE.search(line):
            report.game_hitches_total += int(m.group(1))
            report.texture_reuploads_total += int(m.group(2))
            report.texture_recoveries_total += int(m.group(3))
        elif m := RE_FRAME.search(line):
            report.frame_samples.append(
                FrameSample(
                    frame=int(m.group(1)),
                    sector=int(m.group(2)),
                    ms=int(m.group(3)),
                    ticks=int(m.group(4)),
                    game_us=int(m.group(5)),
                    mover_us=int(m.group(6)),
                    clip_us=int(m.group(7)),
                    sound_us=int(m.group(8)),
                    load_us=int(m.group(9)),
                    room_us=int(m.group(10)),
                    effects_us=int(m.group(11)),
                    reads=int(m.group(12)),
                    decodes=int(m.group(13)),
                )
            )
        elif m := RE_HITCH.search(line):
            area = m.group(1).strip().lower()
            report.hitches[area] = HitchEntry(
                area=area,
                frame=int(m.group(2)),
                sector=int(m.group(3)),
                total_us=int(m.group(4)),
                tick_us=int(m.group(5)),
                game_us=int(m.group(6)),
                mover_us=int(m.group(7)),
                clip_us=int(m.group(8)),
                sound_us=int(m.group(9)),
                sector_load_us=int(m.group(10)),
                room_us=int(m.group(11)),
                effects_us=int(m.group(12)),
                submit_us=int(m.group(13)),
                flip_us=int(m.group(14)),
                packed_reads=int(m.group(15)),
                decodes=int(m.group(16)),
            )
        elif m := RE_ALLOC_FAIL.search(line):
            report.ee_alloc_fails.append(m.group(1))
        elif line.startswith("SSPS2 PACK REDUCED:"):
            report.pack_reduced_count += 1
        elif m := RE_POOL_MISS.search(line):
            report.pool_misses.append(m.group(1))
        elif m := RE_POOL_HITS.search(line):
            report.pool_zone_hits = int(m.group(1))
        elif m := RE_PREFETCH.search(line):
            report.prefetch_bytes = int(m.group(1))
            report.prefetch_longest_us = int(m.group(2))
        elif m := RE_UPLOAD_END.search(line):
            report.upload_fast = int(m.group(1))
            report.upload_linear = int(m.group(2))
            report.upload_aligned8k = int(m.group(3))
            report.upload_reduced = int(m.group(4))
            report.upload_fallback = int(m.group(5))
            report.upload_bind_us = int(m.group(6))
        elif m := RE_CHAMBER.search(line):
            report.chamber_frames = int(m.group(1))
            report.chamber_reads = int(m.group(2))
            report.chamber_decodes = int(m.group(3))
        elif m := RE_AUDIO_END.search(line):
            report.audio_peak_sfx = int(m.group(1))
            report.audio_limited_mixes = int(m.group(2))
            report.audio_skipped_segments = int(m.group(3))
            report.audio_cached_bytes = int(m.group(4))
        elif m := RE_PACING_END.search(line):
            report.pacing_ticks = int(m.group(1))
            report.pacing_max = int(m.group(2))
            report.pacing_timer_drop = int(m.group(3))
            report.pacing_action_drop = int(m.group(4))
            report.pacing_deferred = int(m.group(5))
        elif m := RE_LOGGER_END.search(line):
            report.logger_dropped_bytes = int(m.group(1))
            report.logger_dropped_lines = int(m.group(2))
        elif m := RE_PLAY_KILLS.search(line):
            report.level_kills = int(m.group(1))
            report.checkpoint_reloads = int(m.group(2))
            report.final_heap_bytes = int(m.group(3))
        elif m := RE_PLAY_FRAMES.search(line):
            report.rendered_frames = int(m.group(1))

    return report


# =============================================================================
# FORMATTING HELPERS
# =============================================================================

def fmt_val(val: Optional[float], unit: str = "", decimals: int = 1) -> str:
    """Format numeric value cleanly or return 'n/a' when missing."""
    if val is None:
        return "n/a"
    if isinstance(val, int) or decimals == 0:
        return f"{int(round(val))}{unit}"
    return f"{val:.{decimals}f}{unit}"


def fmt_delta(
    base: Optional[float],
    cand: Optional[float],
    lower_is_better: bool = True,
    unit: str = "",
    decimals: int = 1,
) -> str:
    """Compute signed delta and percentage change between baseline and candidate."""
    if base is None or cand is None:
        return "n/a"
    diff = cand - base
    if diff == 0:
        return "0 (same)"

    sign = "+" if diff > 0 else ""
    pct_str = ""
    if base != 0:
        pct = (diff / abs(base)) * 100.0
        pct_str = f" ({sign}{pct:.1f}%)"

    improved = (diff < 0) if lower_is_better else (diff > 0)
    tag = "BETTER" if improved else "WORSE"

    if decimals == 0:
        return f"{sign}{int(round(diff))}{unit}{pct_str} [{tag}]"
    return f"{sign}{diff:.{decimals}f}{unit}{pct_str} [{tag}]"


def render_table(headers: List[str], rows: List[List[str]], markdown: bool = False) -> str:
    """Render either a Markdown pipe table or an aligned plain-text ASCII table."""
    if markdown:
        lines = [
            "| " + " | ".join(headers) + " |",
            "| " + " | ".join(["---"] * len(headers)) + " |",
        ]
        for row in rows:
            lines.append("| " + " | ".join(row) + " |")
        return "\n".join(lines)

    widths = [len(h) for h in headers]
    for row in rows:
        for idx, cell in enumerate(row):
            widths[idx] = max(widths[idx], len(cell))

    sep = "+-" + "-+-".join("-" * w for w in widths) + "-+"
    header_line = "| " + " | ".join(h.ljust(widths[i]) for i, h in enumerate(headers)) + " |"
    body_lines = [
        "| " + " | ".join(cell.ljust(widths[i]) for i, cell in enumerate(row)) + " |"
        for row in rows
    ]
    return "\n".join([sep, header_line, sep, *body_lines, sep])


# =============================================================================
# SINGLE LOG REPORT
# =============================================================================

def format_single_report(rep: LogReport, markdown: bool = False) -> str:
    """Build a complete telemetry report for one SSPS2LOG.TXT file."""
    out: List[str] = []
    h_prefix = "## " if markdown else "=== "
    h_suffix = "" if markdown else " ==="

    out.append(f"{h_prefix}SSPS2 Telemetry Report: {rep.label}{h_suffix}")
    out.append(
        f"File: {rep.path} | Build: {rep.build} (git={rep.git_rev}) | "
        f"Upload: {rep.upload_mode} | Logger: {rep.logger_mode} | FX: {rep.fx_mode}"
    )
    out.append(
        f"Session: {fmt_val(rep.rendered_frames, decimals=0)} frames | "
        f"Kills: {fmt_val(rep.level_kills, decimals=0)} | "
        f"Avg FPS: {fmt_val(rep.avg_fps, ' fps')} "
        f"(min {fmt_val(rep.min_fps, decimals=0)}, max {fmt_val(rep.max_fps, decimals=0)}) | "
        f"Avg Busy: {fmt_val(rep.avg_busy_ms, ' ms')}"
    )
    out.append("")

    # 1. Worst-frame hitches
    if rep.hitches:
        out.append(f"{h_prefix}Worst-Frame Hitches by Area{h_suffix}")
        rows = []
        for area in ["courtyard", "doorway", "pool", "final chamber", *sorted(rep.hitches.keys())]:
            if area in rep.hitches and not any(r[0].lower() == area for r in rows):
                h = rep.hitches[area]
                rows.append([
                    area.title(),
                    str(h.sector),
                    f"{h.total_ms:.1f} ms",
                    f"{h.room_us / 1000.0:.1f} ms",
                    f"{h.game_us / 1000.0:.1f} ms",
                    f"{h.sound_us / 1000.0:.1f} ms",
                    f"{h.sector_load_us / 1000.0:.1f} ms",
                    f"{h.packed_reads}/{h.decodes}",
                ])
        out.append(
            render_table(
                ["Area", "Sector", "Total", "Room", "Game", "Sound", "SecLoad", "Reads/Dec"],
                rows,
                markdown=markdown,
            )
        )
        out.append("")

    # 2. Per-sector FPS breakdown
    sector_summary = rep.sector_fps_summary()
    if sector_summary:
        out.append(f"{h_prefix}Per-Sector FPS & Busy Time{h_suffix}")
        rows = []
        for sec, data in sector_summary.items():
            rows.append([
                f"Sector {sec}",
                str(int(data["samples"])),
                f"{data['avg_fps']:.1f}",
                str(int(data["min_fps"])),
                str(int(data["max_fps"])),
                f"{data['avg_busy_ms']:.1f} ms",
                f"{int(data['worst_ms'])} ms",
            ])
        out.append(
            render_table(
                ["Sector", "Samples", "Avg FPS", "Min FPS", "Max FPS", "Avg Busy", "Worst Frame"],
                rows,
                markdown=markdown,
            )
        )
        out.append("")

    # 3. Subsystem, Upload, Memory & Health Summary
    out.append(f"{h_prefix}Hardware & Subsystem Health{h_suffix}")
    health_rows = [
        ["Avg Subsystem Cost (ms/frame)", f"movers={fmt_val(rep.avg_movers_ms, 'ms')} | clip={fmt_val(rep.avg_clip_ms, 'ms')} | sound={fmt_val(rep.avg_sound_ms, 'ms')}"],
        ["Texture Uploads (UPLOAD END)", f"fast={fmt_val(rep.upload_fast, decimals=0)} | linear={fmt_val(rep.upload_linear, decimals=0)} | reduced={fmt_val(rep.upload_reduced, decimals=0)} | fallback={fmt_val(rep.upload_fallback, decimals=0)} | bind={fmt_val(rep.upload_bind_us, ' us', 0)}"],
        ["Memory & Pool Health", f"ee_alloc_fail={len(rep.ee_alloc_fails)} | pool_misses={len(rep.pool_misses)} | pool_zone_hits={fmt_val(rep.pool_zone_hits, decimals=0)} | final_heap={fmt_val(rep.final_heap_bytes, ' B', 0)}"],
        ["Final Chamber (CHAMBER)", f"frames={fmt_val(rep.chamber_frames, decimals=0)} | reads={fmt_val(rep.chamber_reads, decimals=0)} | decodes={fmt_val(rep.chamber_decodes, decimals=0)}"],
        ["Audio (AUDIO END)", f"peak_sfx={fmt_val(rep.audio_peak_sfx, decimals=0)} | limited_mixes={fmt_val(rep.audio_limited_mixes, decimals=0)} | skipped={fmt_val(rep.audio_skipped_segments, decimals=0)} | cached={fmt_val(rep.audio_cached_bytes, ' B', 0)}"],
        ["Pacing & Logger", f"ticks={fmt_val(rep.pacing_ticks, decimals=0)} (max={fmt_val(rep.pacing_max, decimals=0)}) | timer_drop={fmt_val(rep.pacing_timer_drop, decimals=0)} | action_drop={fmt_val(rep.pacing_action_drop, decimals=0)} | dropped_log_lines={fmt_val(rep.logger_dropped_lines, decimals=0)}"],
    ]
    out.append(render_table(["Category", "Telemetry"], health_rows, markdown=markdown))

    if rep.ee_alloc_fails:
        out.append("")
        out.append("EE Alloc Failures: " + ", ".join(rep.ee_alloc_fails))
    if rep.pool_misses:
        out.append("Pool Misses: " + ", ".join(rep.pool_misses))

    return "\n".join(out)


# =============================================================================
# TWO-LOG SIDE-BY-SIDE COMPARISON
# =============================================================================

def format_diff_report(base: LogReport, cand: LogReport, markdown: bool = False) -> str:
    """Build a side-by-side comparison table between a baseline and candidate log."""
    out: List[str] = []
    h_prefix = "## " if markdown else "=== "
    h_suffix = "" if markdown else " ==="

    out.append(f"{h_prefix}SSPS2 Build Comparison: {base.label}  vs.  {cand.label}{h_suffix}")
    out.append(f"Baseline : {base.path} (git={base.git_rev}, {base.upload_mode}, {base.logger_mode})")
    out.append(f"Candidate: {cand.path} (git={cand.git_rev}, {cand.upload_mode}, {cand.logger_mode})")
    out.append("")

    # 1. Worst-frame hitches comparison
    all_areas: List[str] = []
    for preferred in ["courtyard", "doorway", "pool", "final chamber"]:
        if preferred in base.hitches or preferred in cand.hitches:
            all_areas.append(preferred)
    for extra in sorted(set(base.hitches.keys()) | set(cand.hitches.keys())):
        if extra not in all_areas:
            all_areas.append(extra)

    if all_areas:
        out.append(f"{h_prefix}Worst-Frame Hitch Comparison (Lower is Better){h_suffix}")
        hitch_rows = []
        for area in all_areas:
            b_h = base.hitches.get(area)
            c_h = cand.hitches.get(area)
            b_ms = b_h.total_ms if b_h else None
            c_ms = c_h.total_ms if c_h else None
            b_room = (b_h.room_us / 1000.0) if b_h else None
            c_room = (c_h.room_us / 1000.0) if c_h else None
            hitch_rows.append([
                area.title(),
                fmt_val(b_ms, " ms"),
                fmt_val(c_ms, " ms"),
                fmt_delta(b_ms, c_ms, lower_is_better=True, unit=" ms"),
                f"{fmt_val(b_room, 'ms')} -> {fmt_val(c_room, 'ms')}",
            ])
        out.append(
            render_table(
                ["Area", "Baseline", "Candidate", "Delta", "Room Cost"],
                hitch_rows,
                markdown=markdown,
            )
        )
        out.append("")

    # 2. Core performance & health metrics comparison
    out.append(f"{h_prefix}Core Performance, Upload & Memory Metrics{h_suffix}")
    metric_rows: List[Tuple[str, Optional[float], Optional[float], bool, str, int]] = [
        ("Average FPS", base.avg_fps, cand.avg_fps, False, " fps", 1),
        ("Minimum FPS", base.min_fps, cand.min_fps, False, " fps", 0),
        ("Maximum FPS", base.max_fps, cand.max_fps, False, " fps", 0),
        ("Avg Busy Time", base.avg_busy_ms, cand.avg_busy_ms, True, " ms", 1),
        ("Avg Movers Cost", base.avg_movers_ms, cand.avg_movers_ms, True, " ms", 2),
        ("Avg Clip Cost", base.avg_clip_ms, cand.avg_clip_ms, True, " ms", 2),
        ("Avg Sound Cost", base.avg_sound_ms, cand.avg_sound_ms, True, " ms", 2),
        ("Fast Uploads", base.upload_fast, cand.upload_fast, False, "", 0),
        ("Linear Uploads", base.upload_linear, cand.upload_linear, True, "", 0),
        ("Upload Bind Time", base.upload_bind_us, cand.upload_bind_us, True, " us", 0),
        ("Texture Downscales", base.upload_reduced, cand.upload_reduced, True, "", 0),
        ("EE Alloc Failures", len(base.ee_alloc_fails), len(cand.ee_alloc_fails), True, "", 0),
        ("Pool Misses", len(base.pool_misses), len(cand.pool_misses), True, "", 0),
        ("Pool Zone Hits", base.pool_zone_hits, cand.pool_zone_hits, False, "", 0),
        ("Chamber Reads", base.chamber_reads, cand.chamber_reads, True, "", 0),
        ("Chamber Decodes", base.chamber_decodes, cand.chamber_decodes, True, "", 0),
        ("Audio Limited Mixes", base.audio_limited_mixes, cand.audio_limited_mixes, True, "", 0),
        ("Dropped Log Lines", base.logger_dropped_lines, cand.logger_dropped_lines, True, "", 0),
    ]

    formatted_metrics = [
        [
            name,
            fmt_val(b_val, unit, dec),
            fmt_val(c_val, unit, dec),
            fmt_delta(b_val, c_val, lower_is_better=lower_better, unit=unit, decimals=dec),
        ]
        for name, b_val, c_val, lower_better, unit, dec in metric_rows
    ]
    out.append(
        render_table(
            ["Metric", "Baseline", "Candidate", "Delta"],
            formatted_metrics,
            markdown=markdown,
        )
    )
    out.append("")

    # 3. Shared sector-by-sector FPS comparison
    base_sec = base.sector_fps_summary()
    cand_sec = cand.sector_fps_summary()
    shared_sectors = sorted(set(base_sec.keys()) | set(cand_sec.keys()))
    if shared_sectors:
        out.append(f"{h_prefix}Per-Sector Average FPS Comparison{h_suffix}")
        sec_rows = []
        for sec in shared_sectors:
            b_fps = base_sec[sec]["avg_fps"] if sec in base_sec else None
            c_fps = cand_sec[sec]["avg_fps"] if sec in cand_sec else None
            b_worst = base_sec[sec]["worst_ms"] if sec in base_sec else None
            c_worst = cand_sec[sec]["worst_ms"] if sec in cand_sec else None
            sec_rows.append([
                f"Sector {sec}",
                fmt_val(b_fps, " fps"),
                fmt_val(c_fps, " fps"),
                fmt_delta(b_fps, c_fps, lower_is_better=False, unit=" fps"),
                f"{fmt_val(b_worst, 'ms', 0)} -> {fmt_val(c_worst, 'ms', 0)}",
            ])
        out.append(
            render_table(
                ["Sector", "Baseline Avg", "Candidate Avg", "FPS Delta", "Worst Frame"],
                sec_rows,
                markdown=markdown,
            )
        )

    return "\n".join(out)


# =============================================================================
# CLI ENTRY POINT
# =============================================================================

def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        description="Analyze one SSPS2LOG.TXT file or diff two PS2 hardware test runs side by side."
    )
    parser.add_argument(
        "logs",
        nargs="+",
        type=Path,
        help="Path to 1 log file (single report) or 2 log files (baseline vs. candidate diff).",
    )
    parser.add_argument(
        "--markdown",
        "-m",
        action="store_true",
        help="Format output tables as Markdown for pasting into Codex, GitHub, or docs.",
    )

    args = parser.parse_args(argv)

    if len(args.logs) > 2:
        parser.error("Provide either 1 log file (single report) or 2 log files (baseline vs. candidate).")

    try:
        reports = [parse_log(p) for p in args.logs]
    except RuntimeError as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return 1

    if len(reports) == 1:
        print(format_single_report(reports[0], markdown=args.markdown))
    else:
        print(format_diff_report(reports[0], reports[1], markdown=args.markdown))

    return 0


if __name__ == "__main__":
    raise SystemExit(main())