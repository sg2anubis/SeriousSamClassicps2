# ps2/drafts/

Work from the parallel task packet (Claude, December 2026), kept in one
folder so it stays apart from the game code.

**Nothing here is part of the game build.** C++ changes are drafts and
patches now target the 001.91G tree at 3acdb0c. See [validation and recommendations](REVIEW_91G.md). No game data is
included: the tools read the owner's own `.gro` and `.wld` files.

Run everything from the repository root:

```bash
python3 -m unittest discover -s ps2/drafts/tools/tests   # 38 Python tests
bash ps2/drafts/run-tests.sh                             # C++ PC tests + EE compile
```

## Tools (finished and tested)

| Tool | What it does |
|---|---|
| [tools/analyze-ps2-log.py](tools/analyze-ps2-log.py) | Reads `SSPS2LOG.TXT` and compares two runs. `--markdown`, `--json`, `--check`. Rewritten from `ps2/analyze-ps2-log.py`, which is left unchanged |
| [tools/pack-sfx-adpcm.py](tools/pack-sfx-adpcm.py) | Encodes sounds to SPU2 ADPCM and builds a resident/streamed SFX bank with a budget report |
| [tools/build-ps2-iso.py](tools/build-ps2-iso.py) | Builds the disc image with a fixed file order and optional outer-track padding, then verifies the order |
| [tools/level-asset-diff.py](tools/level-asset-diff.py) | Lists every model, texture and sound a level uses, or what one level adds over another |
| [tools/sfx-lists/](tools/sfx-lists) | Sound lists: Hatshepsut prewarm and loops, all of Karnak |

```bash
python3 ps2/drafts/tools/analyze-ps2-log.py linear.txt swizzled.txt --markdown > diff.md
python3 ps2/drafts/tools/pack-sfx-adpcm.py --gro 1_00c.gro --list ps2/drafts/tools/sfx-lists/karnak-all.txt --report bank.md
python3 ps2/drafts/tools/level-asset-diff.py Levels/01_Hatshepsut.wld Levels/12_Karnak.wld --gro 1_00c.gro --markdown
```

## Audits

| File | What |
|---|---|
| [AUDIT_001_89A.md](AUDIT_001_89A.md) | Hatshepsut-only code (13 items), heap churn (8 sites), Karnak against Hatshepsut, with priorities |
| [audits/KARNAK_ASSET_DIFF.md](audits/KARNAK_ASSET_DIFF.md) | Every asset Karnak adds or drops, with sizes, from the stock `12_Karnak.wld` |
| [audits/KARNAK_SFX_BANK.md](audits/KARNAK_SFX_BANK.md) | Karnak's 110 sounds encoded: 1.48 MB ADPCM, 61% of SPU2 resident |

## Draft code (not applied)

| Item | What | Checked |
|---|---|---|
| [patches/0001-hud-reuse-label-strings.patch](patches/0001-hud-reuse-label-strings.patch) | Stop two `CTString` allocations per frame in the FPS label | `git apply --check` on 001.91G and EE object compilation |
| [patches/0002-models-reuse-candidate-list.patch](patches/0002-models-reuse-candidate-list.patch) | Reuse the model candidate vector | same |
| [patches/0003-level-profile-temple-and-prewarm.patch](patches/0003-level-profile-temple-and-prewarm.patch) | Add `ps2/level_profile.h`; temple sectors and prewarm sounds come from `LEVELS.TXT` | same |
| [level-profile/](level-profile) | Fixed-size `LEVELS.TXT` parser (no heap) holding every Hatshepsut constant | PC test; EE compile |
| [alloc-counter/alloc_counter.cpp](alloc-counter/alloc_counter.cpp) | `--wrap=malloc` counter that logs `SSPS2 ALLOC:` each second | EE compile; the analyzer reads it |
| [modules/ps2_arena.h](modules/ps2_arena.h) | Bump allocator, double-ended arena, ping-pong DMA ring | PC test under ASan/UBSan; EE compile |
| [modules/pad_rumble.h](modules/pad_rumble.h) | DualShock 2 rumble mixer and libpad glue | same |

To try a patch, apply it on an isolated branch of 001.91G using the patch path from this tools checkout:

```bash
git apply ps2/drafts/patches/0003-level-profile-temple-and-prewarm.patch
```

Patch 0003 supports optional `LEVELS.TXT` on the disc; `build-ps2-iso.py` picks it
up from the fixture folder.

## Docs

| File | What |
|---|---|
| [docs/ROADMAP.md](docs/ROADMAP.md) | The owner's whiteboard roadmap (34 items), with what is ready for each item |
| [docs/PS2_HARDWARE_BUDGET.md](docs/PS2_HARDWARE_BUDGET.md) | RAM, VRAM, SPU2, scratchpad and DMA limits beside 001.89A measurements |
| [docs/PS2 hardware rendering guide.md](docs/PS2%20hardware%20rendering%20guide.md) | Research report on GS, VU1 and EE behaviour on real hardware |
| [docs/Serious Sam PS2 parallel task report.docx](docs/Serious%20Sam%20PS2%20parallel%20task%20report.docx) | Word report of all of the above |
