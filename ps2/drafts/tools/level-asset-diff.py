#!/usr/bin/env python3
"""
level-asset-diff.py - list what a Serious Sam level needs and what one level adds over another.

Zero-dependency Python 3.9+. Reads the level's .wld for asset paths, follows every
entity class through its SamTFE/Sources/Entities/*.es "components:" block
(classes, models, textures, sounds), and, with --gro, scans the .mdl/.amc/.smc
files it finds for further paths and reports sizes.

  # What does Karnak add over Hatshepsut? (levels inside the archive or as files)
  python3 ps2/drafts/tools/level-asset-diff.py Levels/01_Hatshepsut.wld Levels/12_Karnak.wld \\
      --gro 1_00c.gro --markdown > karnak-diff.md

  # One level's full closure
  python3 ps2/drafts/tools/level-asset-diff.py 01_Hatshepsut.wld --gro 1_00c.gro --json hat.json

  # A level you do not have yet, as a list of paths/classes (one per line)
  python3 ps2/drafts/tools/level-asset-diff.py 01_Hatshepsut.wld ps2/drafts/tools/level-lists/karnak-provisional.txt --gro 1_00c.gro

Sounds are estimated at 16-bit PCM and at SPU2 ADPCM (PCM / 3.5) so the
result can feed ps2/drafts/tools/pack-sfx-adpcm.py.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
import zipfile
from collections import defaultdict
from pathlib import Path
from typing import Dict, Iterable, List, Optional, Set, Tuple

PATH_RE = re.compile(
    rb"(?:Classes|Models|ModelsMP|Textures|TexturesMP|Sounds|SoundsMP|Music|Data|Animations|Fonts)"
    rb"[\\/][A-Za-z0-9 _+()./\\-]+?\.(?:ecl|mdl|tex|wav|ogg|mp3|smc|ani|amc|txt)", re.I)
COMPONENT_RE = re.compile(r'^\s*\d+\s+(class|model|texture|sound|editor\s+\w+)\s+\w+\s+"([^"]+)"', re.M)
BASE_RE = re.compile(r"class\s+(?:export\s+)?C(\w+)\s*:\s*C(\w+)")
SCAN_SUFFIXES = (".mdl", ".amc", ".smc", ".ecl")


def norm(path: str) -> str:
    return path.replace("\\\\", "/").replace("\\", "/").lstrip("/").lower()


def kind(path: str) -> str:
    ext = path.rsplit(".", 1)[-1]
    if path.startswith("classes/") or ext == "ecl":
        return "class"
    if ext in ("wav",):
        return "sound"
    if ext in ("ogg", "mp3"):
        return "music"
    if ext == "tex":
        return "model texture" if path.startswith(("models/", "modelsmp/")) else "world texture"
    if ext in ("mdl", "amc", "smc", "ani"):
        return "model"
    return "other"


class Archive:
    def __init__(self, gros: Iterable[Path]):
        self.files: Dict[str, Tuple[zipfile.ZipFile, zipfile.ZipInfo]] = {}
        for gro in gros:
            z = zipfile.ZipFile(gro)
            for info in z.infolist():
                self.files[norm(info.filename)] = (z, info)

    def size(self, path: str) -> Optional[int]:
        hit = self.files.get(path)
        return hit[1].file_size if hit else None

    def read(self, path: str) -> Optional[bytes]:
        hit = self.files.get(path)
        return hit[0].read(hit[1]) if hit else None


class Entities:
    """Entity class graph from the .es sources."""

    def __init__(self, root: Path):
        self.components: Dict[str, List[str]] = {}
        self.base: Dict[str, str] = {}
        for es in root.glob("*.es"):
            text = es.read_text(encoding="latin-1")
            cls = "classes/" + es.stem.lower() + ".ecl"
            body = text.split("components:", 1)[1].split("functions:", 1)[0] if "components:" in text else ""
            body = "\n".join(l for l in body.splitlines() if not l.lstrip().startswith("//"))
            self.components[cls] = [norm(p) for t, p in COMPONENT_RE.findall(body) if not t.startswith("editor")]
            m = BASE_RE.search(text)
            if m:
                self.base[es.stem.lower()] = m.group(2).lower()

    def is_enemy(self, cls: str) -> bool:
        name = Path(cls).stem.lower()
        seen = set()
        while name in self.base and name not in seen:
            seen.add(name)
            name = self.base[name]
            if name == "enemybase":
                return True
        return False


def direct_refs(data: bytes) -> Set[str]:
    return {norm(m.group().decode("latin-1")) for m in PATH_RE.finditer(data)}


def closure(seeds: Set[str], ents: Entities, arc: Optional[Archive]) -> Tuple[Set[str], Dict[str, str]]:
    """All assets reachable from the seeds; 'why' maps each asset to what pulled it in."""
    out: Set[str] = set()
    why: Dict[str, str] = {s: "level" for s in seeds}
    todo = list(seeds)
    while todo:
        item = todo.pop()
        if item in out:
            continue
        out.add(item)
        children: List[str] = []
        if item.endswith(".ecl"):
            children = ents.components.get(item, [])
        elif arc and item.endswith(SCAN_SUFFIXES):
            data = arc.read(item)
            if data:
                children = sorted(direct_refs(data) - {item})
        for child in children:
            if child not in out:
                why.setdefault(child, item)
                todo.append(child)
    return out, why


def load_level(spec: str, arc: Optional[Archive]) -> Tuple[str, Set[str]]:
    """A .wld path (file or inside the archives) or a text list of paths."""
    p = Path(spec)
    if p.suffix.lower() == ".txt" and p.exists():
        refs = {norm(l.split("#", 1)[0].strip()) for l in p.read_text().splitlines()}
        return p.stem, {r for r in refs if r}
    if p.exists():
        return p.stem, direct_refs(p.read_bytes())
    if arc:
        data = arc.read(norm(spec))
        if data:
            return Path(spec).stem, direct_refs(data)
    raise FileNotFoundError(f"{spec}: not a file and not in the --gro archives")


def summarize(assets: Set[str], ents: Entities, arc: Optional[Archive]) -> Dict[str, List[Tuple[str, Optional[int]]]]:
    groups: Dict[str, List[Tuple[str, Optional[int]]]] = defaultdict(list)
    for a in sorted(assets):
        k = kind(a)
        if k == "class" and ents.is_enemy(a):
            k = "enemy class"
        groups[k].append((a, arc.size(a) if arc else None))
    return groups


def fmt_bytes(n: Optional[int]) -> str:
    return "?" if n is None else f"{n:,}"


def render(title: str, groups, markdown: bool, why: Dict[str, str]) -> List[str]:
    order = ["enemy class", "class", "model", "model texture", "world texture", "sound", "music", "other"]
    lines = [f"## {title}" if markdown else f"=== {title} ==="]
    totals = []
    for k in order:
        items = groups.get(k, [])
        if not items:
            continue
        size = sum(s or 0 for _, s in items)
        extra = f", ~{size / 3.5 / 1024:,.0f} KiB as SPU2 ADPCM" if k == "sound" else ""
        totals.append(f"{k}: {len(items)} ({size / 1024:,.0f} KiB{extra})")
        lines.append(f"### {k} ({len(items)})" if markdown else f"-- {k} ({len(items)})")
        for name, s in items:
            src = why.get(name, "")
            via = f" (via {src})" if src and src != "level" else ""
            lines.append(f"- {name} {fmt_bytes(s)} B{via}" if markdown else f"  {name:70s} {fmt_bytes(s):>12} B{via}")
    lines.insert(1, "Totals: " + "; ".join(totals) if totals else "Totals: nothing")
    return lines


def default_entities() -> Path:
    relative = Path("SamTFE/Sources/Entities")
    for root in Path(__file__).resolve().parents:
        if (root / relative).is_dir():
            return root / relative
    return Path.cwd() / relative


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description="Asset closure of one level, or what level B adds over level A.")
    ap.add_argument("levels", nargs="+", help="1 or 2 levels: .wld file, path inside --gro, or .txt list")
    ap.add_argument("--gro", action="append", type=Path, default=[], help="game archive(s) for sizes and model scans")
    ap.add_argument("--entities", type=Path, default=default_entities())
    ap.add_argument("--markdown", action="store_true")
    ap.add_argument("--json", type=Path)
    args = ap.parse_args(argv)
    if len(args.levels) > 2:
        ap.error("give one or two levels")

    arc = Archive(args.gro) if args.gro else None
    ents = Entities(args.entities)
    if not ents.components:
        print(f"No .es files in {args.entities}", file=sys.stderr)
        return 1

    loaded = [load_level(l, arc) for l in args.levels]
    sets = [closure(refs, ents, arc) for _, refs in loaded]
    out: List[str] = []
    data = {}
    if len(loaded) == 1:
        (name, _), (assets, why) = loaded[0], sets[0]
        out += render(f"{name}: {len(assets)} assets", summarize(assets, ents, arc), args.markdown, why)
        data[name] = sorted(assets)
    else:
        (a_name, _), (b_name, _) = loaded
        (a, _), (b, why_b) = sets
        added, dropped, shared = b - a, a - b, a & b
        out.append(f"# {b_name} vs {a_name}" if args.markdown else f"{b_name} vs {a_name}")
        out.append(f"{a_name}: {len(a)} assets | {b_name}: {len(b)} | shared {len(shared)} | "
                   f"new in {b_name}: {len(added)} | only in {a_name}: {len(dropped)}")
        out.append("")
        out += render(f"New in {b_name}", summarize(added, ents, arc), args.markdown, why_b)
        out.append("")
        out += render(f"Only in {a_name} (can be released when {b_name} loads)",
                      summarize(dropped, ents, arc), args.markdown, {})
        data = {"added": sorted(added), "dropped": sorted(dropped), "shared": sorted(shared)}
    print("\n".join(out))
    if args.json:
        args.json.write_text(json.dumps(data, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
