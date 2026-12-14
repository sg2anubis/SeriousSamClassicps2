# Serious Sam Classic PS2 roadmap

Source: the owner's whiteboard export `SeriousSamPS2_Roadmap_001_90.md`
(34 items, 4 done). The order, phases and targets below are the owner's.
Two columns were added: **Ready in this repo** names the tool or draft that
already covers an item, and **Notes** records corrections found while
checking the item against the code.

- **Current baseline:** 001.89A (`git=52a2630c98`)
- **Next target:** 001.90+: SPU2 hardware ADPCM voices, then VU1/VIF1 PATH1, then the 16 KiB SPR and GS VRAM work
- **Progress:** 4 of 34 items done in the game. On branch `claude/parallel-tools`, 5 more have finished tools (the loop-flag item only in part) and 7 have full or partial drafts (not wired into the game)

Status key:
- **Done**: shipped in a game build.
- **Tool done**: the Python tool exists and is tested; nothing to wire into the game.
- **Draft**: code is in `ps2/drafts/`, compiled for the EE and tested on PC, but not in the game.
- **Open**: no work yet.

## Done (001.88-001.89A)

| Area | Item | Result |
|---|---|---|
| EE/SPR & memory | Async USB telemetry logger | 0 dropped lines; 6-8 us main-thread overhead |
| SPU2 | Simulation tick cap (max=2) and audio cap (cap=8) | `game_hitches=0`; no skipped segments |
| GS VRAM | Pre-swizzled GS texture uploads and zone prefetch | 168/168 fast uploads. Temple doorway hitch down 49% (300 ms), pool room down 54% (200 ms) |
| GS VRAM | Temple and sector 24 ambient floor (64) | No pitch-black indoor Hatshepsut regions |

## Phase 2: 001.90 SPU2

| Item | Target | Status | Ready in this repo | Notes |
|---|---|---|---|---|
| SPU2 hardware ADPCM voices (24 SFX channels) | Under 1 ms audio cost, down from 11-37 ms | Open (Codex) | SFX1 bank and APCM files from `ps2/drafts/tools/pack-sfx-adpcm.py` | The port's audsrv plays samples on **CORE1** voices and uploads from SPU2 address `0x5010`. The whiteboard's CORE0/libsd wording should be checked before coding: switching to libsd means replacing audsrv |
| Retire the 1.5 MiB EE PCM cache; fix 2 `alloc_fail`s | +1.5 MiB EE heap | Open | Measured: `PREWARM cached=1,433,568 B`. The same 31 sounds take 558,816 B as ADPCM | The `Boneman.tex`/`BonesSpill01.tex` failures are heap fragmentation; see the arena items |
| Offline ADPCM sound bank packer | 4:1 ratio | **Tool done** | `ps2/drafts/tools/pack-sfx-adpcm.py` with resident and stream tiers, `--budget`, `--loop-list` and a Markdown report | The real ratio against 16-bit PCM is **3.5:1** (16 bytes per 28 samples). SNR is 2-5 dB better than `adpenc` |

## Phase 3: 001.91 VU1/VIF1

| Item | Target | Status | Ready in this repo | Notes |
|---|---|---|---|---|
| Generalize the VU1 PATH1 microcode to all brushes | PATH1 world mesh | Open (Codex) | `ps2/drafts/docs/PS2_HARDWARE_BUDGET.md` (paths, VU1 memory) | Do the per-surface UV split first (audit 1.2): the large-UV streaks happen on any surface, not just the ramp |
| Quantized 16-bit vertices (V4-16) and double-buffered VIF1 | 2x DMA bandwidth | Open | `ps2::PingPongRing` for the EE side | |
| Data-driven ambient lighting instead of sector IDs | All 15 levels | **Draft (partial)** | Patch 0003 moves `TempleInterior` sectors to `LEVELS.TXT` | Patch 0003 moves the list to data; it does not yet use the `bsc_colAmbient` threshold. The profile removes the hardcoded list either way |

## Phases 4-5: 001.92+ hardware and stress test

| Item | Target | Status | Ready in this repo | Notes |
|---|---|---|---|---|
| 16 KiB scratchpad packet and collision staging | Zero-wait SPR | Draft (partial) | `PingPongRing` takes SPR (two 8 KiB halves, no flush) | Collision staging not drafted |
| VU0 macro mode math; distant enemy tick cadence | -40% mover/clip | Open | | |
| Fixed static memory arenas (no runtime `malloc`) | No fragmentation | **Draft** | `ps2/drafts/modules/ps2_arena.h`, `alloc_counter.cpp`, heap audit (8 sites) and patches 0001/0002 | Measure with the `SSPS2 ALLOC:` counter first |
| Double-buffered ping-pong DMA rings | Zero-copy DMA | **Draft** | `ps2::PingPongRing` (64-byte aligned, waits on the reused half, `SyncDCache` on close) | |
| Karnak worst-case stress benchmark | 700+ enemies | Draft (asset diff done) | `ps2/drafts/tools/level-asset-diff.py` and the Karnak checklist in `ps2/drafts/AUDIT_001_89A.md` | Karnak is file **12** (`Levels/12_Karnak.wld`), not 11. Diff from the real level (`ps2/drafts/audits/KARNAK_ASSET_DIFF.md`). The risk is model memory: 14.5 MB of models against about 8.9 MB for Hatshepsut, with 1.7 MB of heap free. World textures are smaller (12.6 vs 18.0 MB raw). Its sound bank is measured: 1.48 MB ADPCM, 61% of SPU2 resident (`ps2/drafts/tools/sfx-lists/karnak-all.txt`) |

## Parking lot and polish

| Area | Item | Status | Ready in this repo / notes |
|---|---|---|---|
| DualShock 2 | Dual-motor rumble | **Draft** | `ps2/drafts/modules/pad_rumble.*`: libpad `padSetActAlign`/`padSetActDirect`, weapon table matching TFE's `WeaponType`, damage and explosion pulses |
| DualShock 2 | Pressure-sensitive buttons | Open | Needs `padEnterPressMode`; same port and slot handling as rumble |
| SPU2 | Hardware hall/echo reverb zones | Open | Could be keyed per sector from `LEVELS.TXT` |
| UX/Save | 480p and 16:9 toggle | Open | |
| UX/Save | Memory card saves and 3D icon | Open | |
| GS VRAM | High-res texture tiers for weapons and bosses | Open | Only about 2.47 MB of VRAM is free after CT16/Z16 buffers (see the budget doc) |
| UX/Save | Level select and custom `.wld` USB launcher | Open | Removing the hardcoded boot level (audit 1.1) comes first |
| r_backend_t | Unified PS2/DC renderer and perf HUD | Open | |
| UX/Save | TFE + TSE on one DVD | Open | `build-ps2-iso.py` takes extra files; a two-game layout needs two sort groups |
| EE/SPR & memory | LAN/online co-op (ps2ip + SMAP) | Open | |
| UX/Save | ISO LBA ordering and outer-track padding | **Tool done** | `ps2/drafts/tools/build-ps2-iso.py --pad-outer auto`. Modelled reads for the streaming packs go from about 2.4 to about 3.5 MB/s on a 682 MB image. No help for OPL from USB/HDD |
| r_backend_t | One-command asset compiler (`build-ps2-assets.py`) | Open (parts exist) | The SFX packer, level asset diff and `LEVELS.TXT` profile are the pieces. Texture quantize/swizzle stays in Codex's `pack-room-textures.py` |
| r_backend_t | Automatic ISO builder (`build-ps2-iso.py`) | **Tool done** | Deterministic sort file, `DUMMY.BIN` pad, verifies the order in the built image |
| r_backend_t | Log analyzer and build diff (`analyze-ps2-log.py`) | **Tool done** | Checked against 81 run logs (001.50-001.89A) with 0 format drift. `--markdown`, `--json`, `--check`. Also reads the new `ALLOC` and `LEVEL` lines |
| VU1/VIF1 | PCSX2 GS dump and VU1 regression harness | Open | |
| UX/Save | Lightweight on-TV debug overlay | Open | |
| SPU2 | ADPCM 16-byte loop flags and per-core reverb isolation | **Tool done (flags)** | The packer writes the loop-start, repeat and end flags and has tests for them. Reverb isolation is open |
| VU1/VIF1 | packet2 VIF1 double-buffer and `SyncDCache` discipline | Draft (EE side) | `PingPongRing::Close()` flushes the cache. packet2 wiring is open |
| r_backend_t | Host/PCSX2 fast-iteration workflow | Open | PS2Link + ps2client once the network adapter is set up |

## Rules for parallel work

1. Codex owns the C++ engine branches (`ps2-hatshepsut-*`) during 001.90 and 001.91. Claude works in `ps2/drafts/tools/`, `ps2/drafts/` and these docs, and does not edit game code.
2. Every hardware build gets a unique disc ID (`SSAM_NNN.NN`) and a matching `ROOMTEX.PAK`/`ROOMSWZ.PAK`.
3. Save `SSPS2LOG.TXT` after each test boot and compare runs with `ps2/drafts/tools/analyze-ps2-log.py --markdown`.
4. Measure on the console before any big rewrite: PCSX2 hides GS precision, page misses and DMA contention.
5. Private game files, BIOS, manuals and SDK archives stay with the owner. Never commit game data or ISOs.
