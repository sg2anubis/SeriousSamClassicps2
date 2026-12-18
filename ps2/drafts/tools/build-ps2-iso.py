#!/usr/bin/env python3
"""
build-ps2-iso.py - deterministic PS2 disc layout: mkisofs sort file, optional outer-track pad, ISO build, LBA check.

Zero-dependency Python 3.9+. Uses genisoimage/mkisofs for the image itself
(Codex's bundled copy lives in ~/codex-work/ss-iso-rrK20q/iso-tools/usr/bin).

Drop-in for ps2/pack-courtyard-iso.sh (same fixture names, same SYSTEM.CNF,
same LEVELS.GRO), plus a sort file and an LBA report:

  python3 ps2/drafts/tools/build-ps2-iso.py --elf serioussam-ps2.elf --fixture FIXTURE \\
      --disc-id SSAM_002.90 --volume SSAM_HAT_90 --out out/hat-90.iso

Layout plan only (no ISO, nothing written but the sort file):

  python3 ps2/drafts/tools/build-ps2-iso.py ... --dry-run --sort-file out/iso_sort.txt

Push the streamed packs to the outer edge of a burned CD with a DUMMY.BIN pad:

  python3 ps2/drafts/tools/build-ps2-iso.py ... --pad-outer auto

How the order works
-------------------
genisoimage -sort takes "path weight" lines; higher weights get lower LBAs.
Lower LBA = inner track. The PS2 drive is CAV (constant spin), so the outer
edge passes the laser faster: about 2.3x the inner rate on a full CD or DVD.
Boot files go first (SYSTEM.CNF, the ELF, IRX modules), then the optional
DUMMY.BIN, then data from least to most streamed, so the packs read during
play sit outermost.

The pad only helps a burned disc in a real drive. Under OPL from USB, SMB or
HDD the ISO is a file and there are no tracks; leave --pad-outer at 0 there,
because the pad only makes the image bigger.
"""

from __future__ import annotations

import argparse
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
from dataclasses import dataclass
from pathlib import Path
from typing import Dict, List, Optional, Sequence, Tuple

SECTOR = 2048
CD_SAFE_SECTORS = 333_000          # 650 MiB, fits every CD-R
DVD5_SECTORS = 2_295_104           # 4.38 GiB
OPL_FAT32_LIMIT = 4 * 1024 ** 3 - 1

# Fixture name -> disc name, as in ps2/pack-courtyard-iso.sh on ps2-hatshepsut-001.89a.
FIXTURE_MAP = [
    ("1_00c.gro", "GAME.GRO", True),
    ("1_00_music.gro", "MUSIC.GRO", True),
    ("1_00c_scripts.gro", "SCRIPTS.GRO", True),
    ("audsrv.irx", "AUDSRV.IRX", True),
    ("ROOMTEX.PAK", "ROOMTEX.PAK", False),
    ("ROOMSWZ.PAK", "ROOMSWZ.PAK", False),
    ("SFXBANK.PAK", "SFXBANK.PAK", False),
    ("MUSIC.PAK", "MUSIC.PAK", False),
    ("runtime-world.txt", "WORLD.TXT", False),
    ("LEVELS.TXT", "LEVELS.TXT", False),   # ps2/drafts/level-profile, once adopted
]
LEVEL = "Levels/01_Hatshepsut.wld"

# Data order, inner to outer: loaded once at boot -> streamed during play.
# MUSIC.GRO streams for the whole session and the texture packs are read by the
# pool prefetch while the player walks, so they go to the edge.
DEFAULT_DATA_ORDER = [
    "WORLD.TXT", "LEVELS.TXT", "LIBRW.TXT", "SCRIPTS.GRO", "LEVELS.GRO", "GAME.GRO",
    "SFXBANK.PAK", "ROOMSWZ.PAK", "ROOMTEX.PAK", "MUSIC.PAK", "MUSIC.GRO",
]


@dataclass
class Entry:
    dest: str          # name on the disc (ISO level 1: 8.3, upper case)
    source: Path
    size: int
    role: str          # boot | pad | data


def check_83(name: str) -> None:
    stem, _, ext = name.partition(".")
    ok = 1 <= len(stem) <= 8 and len(ext) <= 3 and all(c.isupper() or c.isdigit() or c == "_" for c in stem + ext)
    if not ok:
        raise ValueError(f"{name}: ISO level 1 needs an upper-case 8.3 name")


def sectors(size: int) -> int:
    return max(1, -(-size // SECTOR))


# ---------------------------------------------------------------------------
# CAV model (labelled as a model in every report line).
# ---------------------------------------------------------------------------
MEDIA = {
    # inner radius mm, mm^2 of disc area per 2048-byte sector, max rate at 58 mm in MB/s
    "cd": (25.0, 1.6e-3 * 1.2e3 / 75 / math.pi, 24 * 0.1536),   # 24x CAV
    "dvd": (24.0, 0.74e-3 * 3.49e3 / 676.3 / math.pi, 4 * 1.385),  # 4x CAV
}


def model_rate(media: str, lba: int) -> float:
    r0, per_sector, top = MEDIA[media]
    radius = math.sqrt(r0 * r0 + lba * per_sector)
    return top * min(radius, 58.0) / 58.0


# ---------------------------------------------------------------------------
# Plan
# ---------------------------------------------------------------------------

def plan(entries: List[Entry], data_order: Sequence[str]) -> List[Entry]:
    boot_rank = {"SYSTEM.CNF": 0}

    def key(e: Entry):
        if e.role == "boot":
            return (0, boot_rank.get(e.dest, 1 if e.dest.startswith("SSAM_") or e.dest.endswith(".ELF") else 2), e.dest)
        if e.role == "pad":
            return (1, 0, e.dest)
        rank = data_order.index(e.dest) if e.dest in data_order else len(data_order) - 1.5  # unknown packs: just inside the outermost
        return (2, rank, e.dest)

    return sorted(entries, key=key)


def sort_lines(ordered: List[Entry], stage: Path) -> List[str]:
    """Weights descend in plan order. genisoimage matches the staged path."""
    top = len(ordered) * 10
    return [f"{stage / e.dest} {top - i * 10}" for i, e in enumerate(ordered)]


def pad_size(ordered: List[Entry], media: str, pad: str, overhead_sectors: int = 300) -> int:
    if pad in ("0", "", "none"):
        return 0
    data = sum(sectors(e.size) for e in ordered if e.role != "pad")
    if pad == "auto":
        if media != "cd":
            raise ValueError("--pad-outer auto is for CD images; give a size in MiB for DVD")
        free = CD_SAFE_SECTORS - data - overhead_sectors
        return max(0, free) * SECTOR
    return int(float(pad) * 1024 * 1024) // SECTOR * SECTOR


# ---------------------------------------------------------------------------
# ISO9660 reader for the check (root directory only; the PS2 layout is flat).
# ---------------------------------------------------------------------------

def read_root(iso: Path) -> List[Tuple[str, int, int]]:
    with iso.open("rb") as f:
        f.seek(16 * SECTOR)
        pvd = f.read(SECTOR)
        if pvd[0] != 1 or pvd[1:6] != b"CD001":
            raise ValueError("no ISO9660 primary volume descriptor")
        root = pvd[156:190]
        lba, size = struct.unpack_from("<I", root, 2)[0], struct.unpack_from("<I", root, 10)[0]
        f.seek(lba * SECTOR)
        data = f.read(size)
    out = []
    pos = 0
    while pos < len(data):
        n = data[pos]
        if n == 0:
            pos = (pos // SECTOR + 1) * SECTOR
            continue
        rec = data[pos:pos + n]
        name_len = rec[32]
        name = rec[33:33 + name_len].decode("ascii", "replace")
        if name not in ("\x00", "\x01"):
            out.append((name.split(";")[0], struct.unpack_from("<I", rec, 2)[0], struct.unpack_from("<I", rec, 10)[0]))
        pos += n
    return sorted(out, key=lambda t: t[1])


# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------

def find_tool(explicit: Optional[str]) -> Optional[str]:
    if explicit:
        return explicit
    for name in ("genisoimage", "mkisofs"):
        hit = shutil.which(name)
        if hit:
            return hit
    bundled = Path.home() / "codex-work/ss-iso-rrK20q/iso-tools/usr/bin/genisoimage"
    return str(bundled) if bundled.exists() else None


def make_levels(fixture: Path, dest: Path, store: bool) -> None:
    compression = zipfile.ZIP_STORED if store else zipfile.ZIP_DEFLATED
    with zipfile.ZipFile(dest, "w", compression=compression, compresslevel=9) as archive:
        info = zipfile.ZipInfo(LEVEL, date_time=(2001, 3, 21, 0, 0, 0))  # fixed date: same bytes every build
        info.compress_type = compression
        info.compress_level = info._compresslevel = 9  # same bytes as pack-courtyard-iso.sh
        info.external_attr = 0o644 << 16
        archive.writestr(info, (fixture / LEVEL).read_bytes())


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description="Lay out and build a PS2 ISO with a deterministic sort file.")
    ap.add_argument("--elf", type=Path, required=True)
    ap.add_argument("--disc-id", required=True, help="SSAM_NNN.NN, also the boot file name")
    ap.add_argument("--volume", required=True, help="1-32 upper-case volume label")
    ap.add_argument("--out", type=Path, help="output ISO (refuses to overwrite, like pack-courtyard-iso.sh)")
    ap.add_argument("--fixture", type=Path, help="fixture folder with the pack-courtyard-iso.sh names")
    ap.add_argument("--librw-license", type=Path, help="LIBRW.TXT to include")
    ap.add_argument("--file", action="append", default=[], metavar="SRC=DEST", help="extra file (repeatable)")
    ap.add_argument("--irx", action="append", default=[], type=Path, help="extra IRX module placed with the boot files")
    ap.add_argument("--order", type=Path, help="text file of disc names, inner to outer")
    ap.add_argument("--pad-outer", default="0", help="DUMMY.BIN size: 0 (default), auto (fill a CD), or MiB")
    ap.add_argument("--media", choices=("auto", "cd", "dvd"), default="auto")
    ap.add_argument("--vmode", choices=("NTSC", "PAL"), default="NTSC")
    ap.add_argument("--store-level", action="store_true", help="store LEVELS.GRO uncompressed (SSPS2_STORE_LEVEL=1)")
    ap.add_argument("--sort-file", type=Path, help="also keep the sort file here")
    ap.add_argument("--dry-run", action="store_true", help="print the plan, build nothing")
    ap.add_argument("--tool", help="genisoimage/mkisofs path")
    args = ap.parse_args(argv)

    import re
    if not re.fullmatch(r"SSAM_\d{3}\.\d{2}", args.disc_id) or not re.fullmatch(r"[A-Z0-9_]{1,32}", args.volume):
        ap.error("use an SSAM_NNN.NN disc ID and a 1-32 character upper-case volume label")
    if args.out and args.out.exists():
        ap.error(f"output already exists: {args.out}")
    if not args.dry_run and not args.out:
        ap.error("--out is required unless --dry-run")

    work = Path(tempfile.mkdtemp(prefix="ps2iso-"))
    stage, gen = work / "stage", work / "gen"
    stage.mkdir()
    gen.mkdir()
    try:
        entries: List[Entry] = []

        def add(src: Path, dest: str, role: str) -> None:
            check_83(dest)
            if any(e.dest == dest for e in entries):
                raise ValueError(f"{dest} given twice")
            src = src.resolve(strict=True)
            (stage / dest).symlink_to(src)
            entries.append(Entry(dest, src, src.stat().st_size, role))

        cnf = stage / "SYSTEM.CNF"
        cnf.write_bytes(f"BOOT2 = cdrom0:\\{args.disc_id};1\r\nVER = 1.00\r\nVMODE = {args.vmode}\r\n".encode())
        entries.append(Entry("SYSTEM.CNF", cnf, cnf.stat().st_size, "boot"))
        add(args.elf, args.disc_id, "boot")

        if args.fixture:
            for src, dest, required in FIXTURE_MAP:
                path = args.fixture / src
                if path.exists():
                    add(path, dest, "boot" if dest.endswith(".IRX") else "data")
                elif required:
                    raise FileNotFoundError(path)
            if (args.fixture / LEVEL).exists():
                levels = gen / "LEVELS.GRO"
                make_levels(args.fixture, levels, args.store_level or os.environ.get("SSPS2_STORE_LEVEL") == "1")
                (stage / "LEVELS.GRO").symlink_to(levels)
                entries.append(Entry("LEVELS.GRO", levels, levels.stat().st_size, "data"))
        if args.librw_license:
            add(args.librw_license, "LIBRW.TXT", "data")
        for irx in args.irx:
            add(irx, irx.name.upper(), "boot")
        for spec in args.file:
            src, _, dest = spec.partition("=")
            add(Path(src), (dest or Path(src).name).upper(), "boot" if (dest or src).upper().endswith(".IRX") else "data")

        order = DEFAULT_DATA_ORDER
        if args.order:
            order = [l.split("#", 1)[0].strip().upper() for l in args.order.read_text().splitlines()]
            order = [o for o in order if o]

        total = sum(sectors(e.size) for e in entries)
        media = args.media if args.media != "auto" else ("cd" if total < CD_SAFE_SECTORS else "dvd")
        ordered = plan(entries, order)
        pad = pad_size(ordered, media, args.pad_outer)
        if pad:
            dummy = gen / "DUMMY.BIN"
            with dummy.open("wb") as f:
                f.truncate(pad)  # sparse on the build machine; zeros on the disc
            (stage / "DUMMY.BIN").symlink_to(dummy)
            entries.append(Entry("DUMMY.BIN", dummy, pad, "pad"))
            ordered = plan(entries, order)
        total = sum(sectors(e.size) for e in ordered)
        limit = CD_SAFE_SECTORS if media == "cd" else DVD5_SECTORS
        if total > limit:
            raise ValueError(f"{total} sectors do not fit a {media.upper()} ({limit})")

        sort_path = work / "sort.txt"
        sort_path.write_text("\n".join(sort_lines(ordered, stage)) + "\n")
        if args.sort_file:
            args.sort_file.parent.mkdir(parents=True, exist_ok=True)
            # Portable copy: names relative to the staging root.
            args.sort_file.write_text("\n".join(l.replace(str(stage) + "/", "") for l in sort_lines(ordered, stage)) + "\n")

        print(f"Plan ({media.upper()}, {total:,} data sectors, {total * SECTOR / 2**20:,.1f} MiB), inner to outer:")
        lba = 277  # first file LBA genisoimage gave with -udf on the 001.89A fixture
        for e in ordered:
            print(f"  {e.dest:14s} {e.role:4s} {e.size:>13,} B  ~LBA {lba:>9,}  model {model_rate(media, lba):.2f} MB/s")
            lba += sectors(e.size)
        if args.out and args.out.suffix and total * SECTOR > OPL_FAT32_LIMIT:
            print("WARNING: over 4 GiB; OPL on a FAT32 USB drive needs the image split.", file=sys.stderr)
        if args.dry_run:
            return 0

        tool = find_tool(args.tool)
        if not tool:
            print("genisoimage/mkisofs not found; pass --tool", file=sys.stderr)
            return 1
        args.out.parent.mkdir(parents=True, exist_ok=True)
        cmd = [tool, "-quiet", "-f", "-iso-level", "1", "-udf", "-V", args.volume, "-sort", str(sort_path),
               "-o", str(args.out), str(stage)]
        subprocess.run(cmd, check=True)

        layout = read_root(args.out)
        print(f"\nBuilt {args.out} ({args.out.stat().st_size:,} B). ISO9660 root, by LBA:")
        for name, l, size in layout:
            print(f"  {name:14s} LBA {l:>9,}  {size:>13,} B  model {model_rate(media, l):.2f}-"
                  f"{model_rate(media, l + sectors(size)):.2f} MB/s")
        got = [n for n, _, _ in layout]
        want = [e.dest for e in ordered]
        if got != want:
            print(f"ORDER MISMATCH: expected {want}, got {got}", file=sys.stderr)
            return 4
        print("Order verified: the image matches the plan.")
        return 0
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
