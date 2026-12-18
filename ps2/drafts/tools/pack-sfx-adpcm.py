#!/usr/bin/env python3
"""
pack-sfx-adpcm.py - encode WAV sound effects to SPU2 4-bit ADPCM and build a sound bank.

Zero-dependency Python 3.9+. Input can be WAV files, folders, or the game's
.gro (zip) archives. Nothing is uploaded or committed: output goes where you say.

  # Encode the 001.89 opening sounds from the user's own game archive
  python3 ps2/drafts/tools/pack-sfx-adpcm.py --gro 1_00c.gro --list ps2/drafts/tools/sfx-lists/hatshepsut-prewarm.txt \
      --bank out/SFXBANK.PAK --report out/sfx-report.md

  # Every WAV in a folder, capped at 22050 Hz, with audsrv .adp files for a quick test
  python3 ps2/drafts/tools/pack-sfx-adpcm.py Sounds/ --rate 22050 --bank out/SFX.PAK --apcm-dir out/adp

Format
------
SPU2 ADPCM: 16-byte blocks, 28 samples each. Byte 0 = (filter << 4) | shift,
byte 1 = loop flags, bytes 2..15 = 28 signed nibbles (low nibble first).
Loop flags follow ps2sdk tools/adpenc: 0x04 loop start, 0x02 inside the loop,
0x03 last block of a loop (jump back), 0x01 last block of a one-shot (stop),
and a trailing silent block with 0x07.

The encoder is closed-loop: for each block it tries every filter with the
shifts around the estimated one, runs the exact integer SPU2 decoder, and
keeps the lowest error. It reports the SNR of the decoded result.

Bank layout (little-endian, like ROOMTEX.PAK):
  Header, 32 bytes: "SFX1", version=1, count, entry_size=128, table_offset=32,
                    data_offset (2048-aligned), resident_bytes, data_bytes
  Entry, 128 bytes: name[96] (lower-case, '/'), fnv1a32(name), offset (from data_offset),
                    size, sample_rate, pitch u16 (rate*4096/48000, as audsrv), flags u8
                    (1 loop, 2 resident, 4 stream), channels u8, loop_offset, samples, reserved
  Entries are sorted by hash so the game can binary-search. Resident sounds
  come first as one contiguous 64-byte-aligned block (one sceSdVoiceTrans);
  stream candidates follow, each starting on a 2048-byte sector.

--apcm-dir writes one audsrv-compatible file per sound: the 16-byte "APCM"
header from ps2sdk adpenc (id, version, channels, loop, reserved, pitch,
samples) followed by the blocks, ready for audsrv_load_adpcm().
"""

from __future__ import annotations

import argparse
import fnmatch
import io
import json
import math
import os
import struct
import sys
import wave
import zipfile
from concurrent.futures import ProcessPoolExecutor
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, Iterable, List, Optional, Sequence, Tuple

BLOCK_SAMPLES = 28
BLOCK_BYTES = 16
SECTOR = 2048
SPU_ALIGN = 64
SPU2_RAM = 2 * 1024 * 1024
AUDSRV_ADPCM_BASE = 0x5010  # iop/sound/audsrv/src/adpcm.c: first sample address
DEFAULT_BUDGET = SPU2_RAM - AUDSRV_ADPCM_BASE

F0 = (0, 60, 115, 98, 122)
F1 = (0, 0, -52, -55, -60)

FLAG_END = 0x01
FLAG_REPEAT = 0x02
FLAG_START = 0x04

BANK_HEADER = struct.Struct("<4s7I")
BANK_ENTRY = struct.Struct("<96sIIIIHBBIII")
APCM_HEADER = struct.Struct("<4sBBBBII")
ENTRY_SIZE = BANK_ENTRY.size
assert BANK_HEADER.size == 32 and ENTRY_SIZE == 128 and APCM_HEADER.size == 16


def align(value: int, to: int) -> int:
    return (value + to - 1) // to * to


def fnv1a32(text: str) -> int:
    h = 0x811C9DC5
    for b in text.encode("utf-8"):
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


def normalize_name(name: str) -> str:
    return name.replace("\\", "/").lstrip("./").lower()


# =============================================================================
# WAV input
# =============================================================================

@dataclass
class Pcm:
    name: str
    rate: int
    channels: int
    samples: List[int]          # mono 16-bit (after downmix)
    loop: Optional[Tuple[int, int]] = None  # (start, end) in samples, end exclusive
    source_bytes: int = 0


def parse_wav(name: str, data: bytes) -> Pcm:
    """Read 8/16-bit PCM WAV with an optional 'smpl' loop. Stereo is downmixed."""
    if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise ValueError(f"{name}: not a RIFF/WAVE file")
    pos, fmt, pcm, loop = 12, None, None, None
    while pos + 8 <= len(data):
        cid, size = data[pos:pos + 4], struct.unpack_from("<I", data, pos + 4)[0]
        body = data[pos + 8:pos + 8 + size]
        if cid == b"fmt ":
            fmt = struct.unpack_from("<HHIIHH", body)
        elif cid == b"data":
            pcm = body
        elif cid == b"smpl" and len(body) >= 36:
            count = struct.unpack_from("<I", body, 28)[0]
            if count and len(body) >= 36 + 24:
                _, _, start, end, _, _ = struct.unpack_from("<6I", body, 36)
                loop = (start, end + 1)  # smpl end is inclusive
        pos += 8 + size + (size & 1)
    if fmt is None or pcm is None:
        raise ValueError(f"{name}: missing fmt or data chunk")
    tag, channels, rate, _, _, bits = fmt
    if tag != 1 or bits not in (8, 16) or channels not in (1, 2):
        raise ValueError(f"{name}: only 8/16-bit PCM mono/stereo is supported (tag {tag}, {bits} bits)")
    if bits == 16:
        count = len(pcm) // 2
        raw = struct.unpack(f"<{count}h", pcm[:count * 2])
    else:
        raw = [(b - 128) << 8 for b in pcm]
    if channels == 2:
        raw = [(raw[i] + raw[i + 1]) // 2 for i in range(0, len(raw) - 1, 2)]
    return Pcm(normalize_name(name), rate, channels, list(raw), loop, len(pcm))


def resample(pcm: Pcm, target: int) -> Pcm:
    """Downsample with a 16-tap windowed-sinc low-pass. Never upsamples."""
    if target <= 0 or pcm.rate <= target:
        return pcm
    ratio = pcm.rate / target
    cutoff = 0.5 / ratio * 0.95
    taps = 16
    src = pcm.samples
    n_out = int(len(src) / ratio)
    out = []
    half = taps // 2
    for i in range(n_out):
        center = i * ratio
        base = int(center)
        acc = 0.0
        wsum = 0.0
        for k in range(base - half + 1, base + half + 1):
            if 0 <= k < len(src):
                x = k - center
                sinc = 2 * cutoff if x == 0 else math.sin(2 * math.pi * cutoff * x) / (math.pi * x)
                w = 0.5 + 0.5 * math.cos(math.pi * x / half) if abs(x) < half else 0.0
                acc += src[k] * sinc * w
                wsum += sinc * w
        out.append(max(-32768, min(32767, int(round(acc / wsum if wsum else 0)))))
    loop = None
    if pcm.loop:
        loop = (int(pcm.loop[0] / ratio), min(n_out, int(pcm.loop[1] / ratio)))
    return Pcm(pcm.name, target, pcm.channels, out, loop, pcm.source_bytes)


# =============================================================================
# SPU2 ADPCM codec
# =============================================================================

def decode_block(block: bytes, s1: int, s2: int) -> Tuple[List[int], int, int]:
    """Exact integer SPU2 decode of one 16-byte block."""
    shift, filt = block[0] & 0x0F, (block[0] >> 4) & 0x07
    if shift > 12:
        shift = 9  # hardware treats 13-15 like 9
    f0, f1 = F0[min(filt, 4)], F1[min(filt, 4)]
    out = []
    for i in range(BLOCK_SAMPLES):
        nib = (block[2 + i // 2] >> (4 * (i & 1))) & 0x0F
        if nib & 8:
            nib -= 16
        s = ((nib << 12) >> shift) + ((s1 * f0 + s2 * f1 + 32) >> 6)
        s = -32768 if s < -32768 else (32767 if s > 32767 else s)
        out.append(s)
        s2, s1 = s1, s
    return out, s1, s2


def decode(adpcm: bytes) -> List[int]:
    out: List[int] = []
    s1 = s2 = 0
    for pos in range(0, len(adpcm), BLOCK_BYTES):
        block = adpcm[pos:pos + BLOCK_BYTES]
        samples, s1, s2 = decode_block(block, s1, s2)
        out.extend(samples)
        if block[1] & FLAG_END and not block[1] & FLAG_REPEAT:
            break
    return out


def _try(samples: Sequence[int], s1: int, s2: int, filt: int, shift: int):
    f0, f1 = F0[filt], F1[filt]
    err = 0
    nibs = []
    scale = 1 << (12 - shift)
    for x in samples:
        pred = (s1 * f0 + s2 * f1 + 32) >> 6
        d = x - pred
        q = (d + (scale >> 1)) // scale if d >= 0 else -((-d + (scale >> 1)) // scale)
        q = -8 if q < -8 else (7 if q > 7 else q)
        s = ((q << 12) >> shift) + pred
        s = -32768 if s < -32768 else (32767 if s > 32767 else s)
        e = x - s
        err += e * e
        nibs.append(q & 0x0F)
        s2, s1 = s1, s
    return err, nibs, s1, s2


def encode_block(samples: Sequence[int], s1: int, s2: int):
    """Closed-loop search over 5 filters x 3 shifts around the open-loop estimate."""
    best = None
    for filt in range(5):
        f0, f1 = F0[filt], F1[filt]
        # Open-loop residual peak to estimate the shift.
        a1, a2, peak = s1, s2, 0
        for x in samples:
            r = x - ((a1 * f0 + a2 * f1 + 32) >> 6)
            peak = max(peak, abs(r))
            a2, a1 = a1, x
        # Largest shift (finest step) whose 4-bit range still covers the residual.
        est = 12
        while est > 0 and (7 << (12 - est)) < peak:
            est -= 1
        for shift in {max(0, est - 1), est, min(12, est + 1)}:
            result = _try(samples, s1, s2, filt, shift)
            if best is None or result[0] < best[0]:
                best = (result[0], filt, shift, result[1], result[2], result[3])
    _, filt, shift, nibs, s1, s2 = best
    data = bytearray(BLOCK_BYTES)
    data[0] = (filt << 4) | shift
    for i in range(0, BLOCK_SAMPLES, 2):
        data[2 + i // 2] = nibs[i] | (nibs[i + 1] << 4)
    return data, s1, s2


@dataclass
class Encoded:
    name: str
    rate: int
    samples: int
    source_rate: int
    source_bytes: int
    pcm_bytes: int
    data: bytes
    loop_offset: Optional[int]
    snr_db: float
    padded_front: int = 0
    resident: bool = False
    stream: bool = False

    @property
    def duration(self) -> float:
        return self.samples / self.rate if self.rate else 0.0

    @property
    def pitch(self) -> int:
        return min(0x3FFF, self.rate * 4096 // 48000)


def encode_pcm(pcm: Pcm, keep_loop: bool = True) -> Encoded:
    samples = list(pcm.samples)
    pad_front = 0
    loop = pcm.loop if keep_loop else None
    if loop:
        start, end = loop
        start = max(0, min(start, len(samples)))
        end = max(start + 1, min(end, len(samples)))
        # The SPU2 loops on block boundaries: move the loop start onto one by
        # padding silence in front, and cut the tail at the loop end.
        pad_front = (-start) % BLOCK_SAMPLES
        samples = [0] * pad_front + samples[:end]
        start += pad_front
        loop = (start, len(samples))
    n_blocks = max(1, align(len(samples), BLOCK_SAMPLES) // BLOCK_SAMPLES)
    if loop:
        # Pad the loop tail by repeating the loop body so the block holds real audio.
        body = samples[loop[0]:]
        while len(samples) < n_blocks * BLOCK_SAMPLES:
            samples.append(body[(len(samples) - loop[0]) % len(body)])
    else:
        samples += [0] * (n_blocks * BLOCK_SAMPLES - len(samples))

    out = bytearray()
    s1 = s2 = 0
    loop_block = loop[0] // BLOCK_SAMPLES if loop else None
    for b in range(n_blocks):
        block, s1, s2 = encode_block(samples[b * BLOCK_SAMPLES:(b + 1) * BLOCK_SAMPLES], s1, s2)
        flags = 0
        if loop_block is not None:
            if b >= loop_block:
                flags |= FLAG_REPEAT
            if b == loop_block:
                flags |= FLAG_START
            if b == n_blocks - 1:
                flags |= FLAG_END  # 0x03: jump back to the loop start
        elif b == n_blocks - 1:
            flags = FLAG_END  # 0x01: stop the voice
        block[1] = flags
        out += block
    out += bytes([0, FLAG_START | FLAG_REPEAT | FLAG_END]) + bytes(14)  # adpenc trailing block

    decoded = decode(bytes(out))[:len(samples)]
    sig = sum(x * x for x in samples) or 1
    noise = sum((a - b) ** 2 for a, b in zip(samples, decoded)) or 1
    snr = 10 * math.log10(sig / noise) if sig > 1 else 0.0
    return Encoded(
        name=pcm.name, rate=pcm.rate, samples=len(pcm.samples), source_rate=pcm.rate,
        source_bytes=pcm.source_bytes, pcm_bytes=len(pcm.samples) * 2, data=bytes(out),
        loop_offset=(loop_block * BLOCK_BYTES) if loop else None, snr_db=snr, padded_front=pad_front)


# =============================================================================
# Inputs
# =============================================================================

def read_list(path: Optional[Path]) -> List[str]:
    if not path:
        return []
    names = []
    for line in path.read_text(encoding="utf-8").splitlines():
        line = line.split("#", 1)[0].strip()
        if line:
            names.append(normalize_name(line))
    return names


def gather(inputs: Sequence[Path], gros: Sequence[Path], wanted: List[str], pattern: str) -> Dict[str, bytes]:
    """Collect WAV bytes keyed by normalized name. Later sources override earlier ones."""
    found: Dict[str, bytes] = {}
    want = set(wanted)

    def accept(name: str) -> bool:
        n = normalize_name(name)
        if not n.endswith(".wav"):
            return False
        if want:
            return n in want
        return fnmatch.fnmatch(n, pattern)

    for gro in gros:
        with zipfile.ZipFile(gro) as z:
            for info in z.infolist():
                if accept(info.filename):
                    found[normalize_name(info.filename)] = z.read(info)
    for inp in inputs:
        if inp.is_dir():
            for p in sorted(inp.rglob("*")):
                rel = p.relative_to(inp).as_posix()
                if p.is_file() and accept(rel):
                    found[normalize_name(rel)] = p.read_bytes()
        elif inp.is_file():
            if accept(inp.name) or not want:
                found[normalize_name(inp.name)] = inp.read_bytes()
        else:
            raise FileNotFoundError(inp)
    return found


def _work(args):
    name, data, rate, keep_loop, force_loop = args
    pcm = parse_wav(name, data)
    if force_loop and pcm.loop is None:
        pcm.loop = (0, len(pcm.samples))  # Serious Sam loops ambient sounds at play time (SOF_LOOP)
    source_rate = pcm.rate
    pcm = resample(pcm, rate)
    enc = encode_pcm(pcm, keep_loop)
    enc.source_rate = source_rate
    return enc


# =============================================================================
# Bank
# =============================================================================

def classify(sounds: List[Encoded], resident_names: Iterable[str], budget: int, stream_seconds: float) -> None:
    """Force-listed sounds are always resident (the report warns if they overflow the
    budget); the rest go smallest-first until the budget is full."""
    forced = set(resident_names)
    used = 0
    for s in sorted(sounds, key=lambda s: (s.name not in forced, len(s.data))):
        size = align(len(s.data), SPU_ALIGN)
        too_long = s.duration > stream_seconds and s.loop_offset is None
        if s.name in forced or (not too_long and used + size <= budget):
            s.resident = True
            used += size
        else:
            s.stream = True


def write_bank(path: Path, sounds: List[Encoded]) -> Dict[str, int]:
    ordered = sorted(sounds, key=lambda s: fnv1a32(s.name))
    for s in ordered:
        if len(s.name.encode()) >= 96:
            raise ValueError(f"name longer than 95 bytes: {s.name}")
    data_offset = align(BANK_HEADER.size + ENTRY_SIZE * len(ordered), SECTOR)
    offsets: Dict[str, int] = {}
    cursor = 0
    for s in [s for s in sounds if s.resident]:
        offsets[s.name] = cursor
        cursor = align(cursor + len(s.data), SPU_ALIGN)
    resident_bytes = cursor
    cursor = align(cursor, SECTOR)
    for s in [s for s in sounds if not s.resident]:
        offsets[s.name] = cursor
        cursor = align(cursor + len(s.data), SECTOR)
    data_bytes = cursor

    blob = bytearray(data_offset + data_bytes)
    BANK_HEADER.pack_into(blob, 0, b"SFX1", 1, len(ordered), ENTRY_SIZE, BANK_HEADER.size,
                          data_offset, resident_bytes, data_bytes)
    for i, s in enumerate(ordered):
        flags = (1 if s.loop_offset is not None else 0) | (2 if s.resident else 0) | (4 if s.stream else 0)
        BANK_ENTRY.pack_into(blob, BANK_HEADER.size + i * ENTRY_SIZE, s.name.encode(), fnv1a32(s.name),
                             offsets[s.name], len(s.data), s.rate, s.pitch, flags, 1,
                             s.loop_offset or 0, s.samples, 0)
        start = data_offset + offsets[s.name]
        blob[start:start + len(s.data)] = s.data
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(bytes(blob))
    return {"data_offset": data_offset, "resident_bytes": resident_bytes, "data_bytes": data_bytes,
            "file_bytes": len(blob)}


def read_bank(path: Path) -> List[dict]:
    blob = path.read_bytes()
    magic, version, count, esize, toff, doff, rbytes, dbytes = BANK_HEADER.unpack_from(blob)
    if magic != b"SFX1" or version != 1 or esize != ENTRY_SIZE:
        raise ValueError("not an SFX1 bank")
    out = []
    for i in range(count):
        (name, h, off, size, rate, pitch, flags, ch, loop, samples, _) = BANK_ENTRY.unpack_from(blob, toff + i * esize)
        name = name.rstrip(b"\0").decode()
        out.append({"name": name, "hash": h, "offset": off, "size": size, "rate": rate, "pitch": pitch,
                    "flags": flags, "loop_offset": loop, "samples": samples,
                    "data": blob[doff + off:doff + off + size]})
    return out


def apcm_file(s: Encoded) -> bytes:
    """audsrv_load_adpcm() input: ps2sdk adpenc header + blocks."""
    header = APCM_HEADER.pack(b"APCM", 1, 1, 1 if s.loop_offset is not None else 0, 0, s.pitch, s.samples)
    return header + s.data


def vag_file(s: Encoded) -> bytes:
    """Standard big-endian VAGp (version 0x20) with a leading zero block."""
    body = bytes(16) + s.data
    name = Path(s.name).stem.encode()[:16]
    return struct.pack(">4sIIIII12s16s", b"VAGp", 0x20, 0, len(body), s.rate, 0, bytes(12), name) + body


# =============================================================================
# Report
# =============================================================================

def report(sounds: List[Encoded], budget: int, bank: Optional[dict], markdown: bool) -> str:
    rows = []
    for s in sorted(sounds, key=lambda s: (not s.resident, -len(s.data))):
        rows.append([s.name, f"{s.source_rate}->{s.rate}" if s.source_rate != s.rate else str(s.rate),
                     f"{s.duration:.2f}", f"{s.pcm_bytes:,}", f"{len(s.data):,}",
                     f"{s.pcm_bytes / max(1, len(s.data)):.2f}", f"{s.snr_db:.1f}",
                     "yes" if s.loop_offset is not None else "", "resident" if s.resident else "stream"])
    head = ["Sound", "Hz", "Sec", "PCM B", "ADPCM B", "Ratio", "SNR dB", "Loop", "Class"]
    res = [s for s in sounds if s.resident]
    res_bytes = sum(align(len(s.data), SPU_ALIGN) for s in res)
    total_pcm = sum(s.pcm_bytes for s in sounds)
    total_adp = sum(len(s.data) for s in sounds)
    lines = []
    if markdown:
        lines.append("# SPU2 ADPCM sound bank report\n")
        lines.append("| " + " | ".join(head) + " |")
        lines.append("|" + "---|" * len(head))
        lines += ["| " + " | ".join(r) + " |" for r in rows]
    else:
        widths = [max(len(h), *(len(r[i]) for r in rows)) if rows else len(h) for i, h in enumerate(head)]
        lines.append("  ".join(h.ljust(widths[i]) for i, h in enumerate(head)))
        lines += ["  ".join(c.ljust(widths[i]) for i, c in enumerate(r)) for r in rows]
    lines.append("")
    lines.append(f"Sounds: {len(sounds)} | 16-bit PCM {total_pcm:,} B -> ADPCM {total_adp:,} B "
                 f"({total_pcm / max(1, total_adp):.2f}:1)")
    lines.append(f"Resident: {len(res)} sounds, {res_bytes:,} B of a {budget:,} B SPU2 budget "
                 f"({100.0 * res_bytes / max(1, budget):.1f}%) | stream candidates: {len(sounds) - len(res)}")
    if res_bytes > budget:
        lines.append(f"WARNING: resident sounds exceed the budget by {res_bytes - budget:,} B")
    if sounds:
        worst = min(sounds, key=lambda s: s.snr_db)
        lines.append(f"Lowest SNR: {worst.name} {worst.snr_db:.1f} dB")
    if bank:
        lines.append(f"Bank: {bank['file_bytes']:,} B file, data at {bank['data_offset']}, "
                     f"resident block {bank['resident_bytes']:,} B (one sceSdVoiceTrans)")
    return "\n".join(lines)


# =============================================================================
# CLI
# =============================================================================

def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description="Encode WAVs to SPU2 ADPCM and build an SFX1 bank.")
    ap.add_argument("inputs", nargs="*", type=Path, help="WAV files or folders")
    ap.add_argument("--gro", action="append", type=Path, default=[], help="game .gro/zip archive (repeatable)")
    ap.add_argument("--list", type=Path, help="text file of sound paths to include (# comments)")
    ap.add_argument("--resident-list", type=Path, help="sound paths that must be resident")
    ap.add_argument("--glob", default="*.wav", help="filter when no --list is given (default *.wav)")
    ap.add_argument("--rate", type=int, default=0, help="downsample anything above this rate (e.g. 22050)")
    ap.add_argument("--no-loops", action="store_true", help="ignore WAV smpl loops")
    ap.add_argument("--loop-list", type=Path, help="sound paths to encode as whole-sound loops (wind, rain)")
    ap.add_argument("--budget", type=int, default=DEFAULT_BUDGET,
                    help=f"resident SPU2 bytes (default {DEFAULT_BUDGET}: 2 MiB minus audsrv's base 0x5010)")
    ap.add_argument("--stream-seconds", type=float, default=4.0, help="one-shots longer than this stream")
    ap.add_argument("--bank", type=Path, help="write the SFX1 bank here")
    ap.add_argument("--apcm-dir", type=Path, help="write audsrv APCM .adp files here")
    ap.add_argument("--vag-dir", type=Path, help="write VAGp .vag files here")
    ap.add_argument("--wav-dir", type=Path, help="write decoded WAVs here to listen to the result")
    ap.add_argument("--report", type=Path, help="write the report here (.md gives Markdown)")
    ap.add_argument("--json", type=Path, help="write a JSON manifest here")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 1)
    ap.add_argument("--hatshepsut-91g", action="store_true",
                    help="use the 31 resident sounds and ambient loops required by 001.91G")
    args = ap.parse_args(argv)
    if args.hatshepsut_91g:
        if args.list or args.resident_list or args.loop_list or args.no_loops or args.rate:
            ap.error("the 91G preset controls sound lists, loops and sample rates")
        lists = Path(__file__).resolve().parent / "sfx-lists"
        args.list = args.resident_list = lists / "hatshepsut-prewarm.txt"
        args.loop_list = lists / "hatshepsut-loops.txt"

    if not args.inputs and not args.gro:
        ap.error("give WAV files, folders or --gro archives")
    wanted = read_list(args.list)
    if args.hatshepsut_91g and len(set(wanted)) != 31:
        ap.error("expected 31 unique sounds for 91G")
    files = gather(args.inputs, args.gro, wanted, args.glob)
    missing = [n for n in wanted if n not in files]
    if missing and args.hatshepsut_91g:
        ap.error("incomplete 91G bank, missing " + ", ".join(missing))
    if missing:
        print("Missing from the inputs: " + ", ".join(missing), file=sys.stderr)
    if not files:
        print("No WAV files found.", file=sys.stderr)
        return 1

    loops = set(read_list(args.loop_list))
    work = [(n, d, args.rate, not args.no_loops, n in loops) for n, d in sorted(files.items())]
    errors = []
    sounds: List[Encoded] = []
    if args.jobs > 1 and len(work) > 1:
        with ProcessPoolExecutor(args.jobs) as pool:
            futures = [(w[0], pool.submit(_work, w)) for w in work]
            for name, fut in futures:
                try:
                    sounds.append(fut.result())
                except ValueError as exc:
                    errors.append(str(exc))
    else:
        for w in work:
            try:
                sounds.append(_work(w))
            except ValueError as exc:
                errors.append(str(exc))
    for e in errors:
        print("Skipped: " + e, file=sys.stderr)

    classify(sounds, read_list(args.resident_list), args.budget, args.stream_seconds)
    if args.hatshepsut_91g:
        if errors or len(sounds) != 31 or {s.name for s in sounds} != set(wanted):
            ap.error("incomplete 91G sound set")
        if any(not s.resident or not (32 <= len(s.data) <= 131072) or
               not (0 < s.rate <= 48000) or not s.samples for s in sounds):
            ap.error("sound outside 91G loader limits")
        if sum(align(len(s.data), SPU_ALIGN) for s in sounds) > min(args.budget, 1500000):
            ap.error("91G sound bank exceeds resident budget")
    bank = write_bank(args.bank, sounds) if args.bank else None

    for directory, maker, ext in ((args.apcm_dir, apcm_file, ".adp"), (args.vag_dir, vag_file, ".vag")):
        if directory:
            for s in sounds:
                target = directory / Path(s.name).with_suffix(ext)
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(maker(s))
    if args.wav_dir:
        for s in sounds:
            target = args.wav_dir / s.name
            target.parent.mkdir(parents=True, exist_ok=True)
            pcm = decode(s.data)[s.padded_front:]
            with wave.open(str(target), "wb") as w:
                w.setnchannels(1)
                w.setsampwidth(2)
                w.setframerate(s.rate)
                w.writeframes(struct.pack(f"<{len(pcm)}h", *pcm))

    text = report(sounds, args.budget, bank, markdown=bool(args.report and args.report.suffix == ".md"))
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(text + "\n", encoding="utf-8")
    print(text)
    if args.json:
        manifest = [{k: v for k, v in s.__dict__.items() if k != "data"} | {"adpcm_bytes": len(s.data),
                     "hash": f"{fnv1a32(s.name):08x}"} for s in sounds]
        args.json.write_text(json.dumps({"bank": bank, "sounds": manifest}, indent=2), encoding="utf-8")
    return 0 if not errors else 3


if __name__ == "__main__":
    raise SystemExit(main())
