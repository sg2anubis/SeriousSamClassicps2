# 001.89A audit: Hatshepsut-only code, heap churn, Karnak assets

Audited source: `ps2-hatshepsut-001.89a` at `0c6ab88` (local branch, Codex's
`~/codex-work/ssam-hatshepsut-001.25` worktree), read from a `git archive`
copy so Codex's checkout was never touched. No game code was changed: the
fixes below are drafts in [`ps2/drafts/`](README.md), checked with `git apply
--check` and an EE GCC 15.2 `-fsyntax-only` compile that used 001.89A's real
build flags.

Priority: **P0** breaks or badly degrades another level, **P1** costs frame
time or RAM on every level, **P2** cleanup or diagnostics.

## 1. Hatshepsut-only code

| # | P | Where (001.89a) | What is hardcoded | What breaks elsewhere | Draft fix |
|---|---|---|---|---|---|
| 1 | P0 | `runtime_probe.cpp:121` | The disc path always loads `Levels\01_Hatshepsut.wld` | No way to start another level from the disc | Read the start level from `LEVELS.TXT` or the menu; honour `WorldLink` level changes |
| 2 | P0 | `room_render.cpp:1067-1070`, `runtime_brushes.cpp:99-100`, `room_render.cpp:2236-2300`, `courtyard_*.h` | The UV split/recenter fix and the VU1 path apply only to entity 14 in sector 54 with `Floor1.tex` | Any floor with a large texel span streaks on real hardware: PCSX2 hides it, as the ramp showed | Decide per surface at cache time: if a triangle spans more than 2047 texels, split and recenter it (`SubdivideByRepeats`/`RecenterRepeats` already exist). Then retire the entity-14 check |
| 3 | P0 | `pack-room-textures.py`, `room_render.cpp:81-85` (`ps2Sector33PrewarmEntries`), zone = pool | `ROOMTEX.PAK`/`ROOMSWZ.PAK` are captured from Hatshepsut, and the prewarm IDs index that pack | Other levels' textures miss the pack and are decoded on the EE at run time, which caused the Hatshepsut chamber stalls before the pack existed | Build one pack per level (or a shared pack plus a level pack). Move the prewarm IDs and the zone to `LEVELS.TXT` (`prewarm_pack_entries`, `pool`) |
| 4 | P0 | `runtime_render.cpp:702-766` `PreloadHatshepsutAssets()`, `runtime_particles.cpp:191-197` | The opening and extra sound lists, the shotgun precache and the impact textures run only when the world name matches | Every other level hitches the first time each sound or effect plays | **Patch 0003** moves the sound lists to `LEVELS.TXT`. The same profile can carry `impact_textures` |
| 5 | P1 | `indexed_courtyard.h:9-30` `UsesPalette()` | 21 Hatshepsut textures plus 4 others get 8-bit palettes; all other textures stay CT16 | Other levels use about twice the VRAM per opaque texel | The pack already stores `psm`; decide at pack time, and trust the pack entry at run time instead of a name list |
| 6 | P1 | `room_render.cpp:671-676` `IndexedCutout()`, `:1831` Rocks01 | Cutout palettes and the shade-detail layer are named by file | Other levels' alpha textures upload as CT32 (4 bytes per texel) | Same as #5: carry the cutout and detail flags in the pack |
| 7 | P1 | `runtime_render.cpp:778-786` `TempleInterior()`, `:1151` | The unlit-temple list holds 10 sector numbers and is gated on `profileHatshepsut` | Other dark interiors get no FX Lite unlit path | **Patch 0003**: `temple_sectors` in `LEVELS.TXT` |
| 8 | P1 | `Engine/Sound/SoundData.cpp` (engine diff, about line 2116) | rain, wind and thunder are capped at 11025 Hz by name | Other levels' long ambient beds keep full rate in the PCM cache | `low_rate_sounds` in `LEVELS.TXT`, or better, move them to the SPU2 bank (`ps2/drafts/tools/pack-sfx-adpcm.py --loop-list`) |
| 9 | P1 | `runtime_render.cpp:838, 905, 1101-1143` | Pool reserve/prefetch/release are gated on `profileHatshepsut`, and the z limits are -315, -318..-343 and -381 | Other levels never get background prefetch | `pool = sector start_z release_z capture_min capture_max` in `LEVELS.TXT`; one or more zones per level |
| 10 | P2 | `runtime_particles.cpp:70` | `Raindrop.tex` gets special handling | A rain texture under another name won't get it | Flag the particle texture in the profile |
| 11 | P2 | `runtime_render.cpp:912`, `:1001`, `:1106-1118`, `room_render.cpp:697` | HITCH section names, the watched entity, sector 17/33 breadcrumbs, sector 24 doorway trace, sector 7 chamber decode trace | HITCH lines are mislabelled in other levels | `profile_sections = name:sector ...` in `LEVELS.TXT` |
| 12 | P2 | `room_viewer.cpp:190, 374-381` | Start view and portal test sectors are hardcoded | Test tool only | Leave, or read them from `runtime-view.txt` |
| 13 | P2 | `RuntimeBuild.cmake:57-80` | `SSPS2_RAMP_PATH`, `SSPS2_COURTYARD_*` options | Build options named for the ramp | Rename once #2 generalizes the VU1 path |

**Biggest win after #1:** item 2. Splitting by texel span is a hardware
correctness fix, and the general VU1 brush path it opens is the main
performance lever.

## 2. Heap churn on frame, room and audio paths

How to measure before changing anything: link
[`alloc-counter/alloc_counter.cpp`](alloc-counter/alloc_counter.cpp) with
`-Wl,--wrap=malloc,--wrap=free,--wrap=realloc,--wrap=calloc,--wrap=memalign`,
call `PS2AllocFrame()` per frame and `PS2AllocReport(sector)` next to STATS.
`ps2/drafts/tools/analyze-ps2-log.py` already parses the `SSPS2 ALLOC:` line and adds
"EE allocs per frame" to the A/B diff.

| # | P | Where | Path | What allocates | Draft fix |
|---|---|---|---|---|---|
| 1 | P1 | `runtime_brushes.cpp:90-125` `RuntimeBrushes::Project` | Every frame | Brushes that miss the 512 KiB mesh cache call `LoadSurfaces` every frame and build `std::vector<DrawSurface>` plus mesh vectors, then free them | Give brush meshes a region arena (`ps2_arena.h` `DoubleEndedArena`). Evict whole regions instead of skipping the cache, and log a counter when a brush stays uncached |
| 2 | P1 | `runtime_models.cpp:80-92`, `MaxCachedModelTextures = 20` | Every frame, combat | Past 20 model textures, `scene.models.erase()` frees a batch and `push_back` plus `mesh.reserve(192)` allocate a new one. Karnak's 9 enemy types with guns and flares will cycle this every frame | A fixed pool of 32 to 48 batch slots with preallocated meshes, LRU-reused in place |
| 3 | P1 | `room_render.cpp:2470-2548`, `AddPortals` `:921-967` | Every sector change | The region rebuild pushes `scene.meshes`, `LoadSurfaces` vectors, `std::vector<INDEX> sectors`, `recent`, and a `RoomPortal::edges` vector per portal | `RoomPortal::edges` becomes `std::array<Edge, MaxPortalEdges>` plus a count (`MaxPortalEdges = 8` already exists). Region data comes from a bump arena reset on each region swap |
| 4 | P1 | `Engine/Sound/SoundData.cpp` (`LoadPS2PCM`, `malloc(allocation)`), `ReclaimPS2Memory` loops in `Memory.cpp` | First play of each sound; low memory | PCM decode buffers. The `HEAP`/`ZIP MEMORY` "released idle PCM" lines show the heap fighting itself | Move the hot set to SPU2 RAM: `ps2/drafts/tools/pack-sfx-adpcm.py` puts the 31 prewarm sounds in 559 KB of SPU2 instead of about 1.43 MB of EE heap (`SSPS2 PREWARM cached=1433568 B`) |
| 5 | P2 | `runtime_models.cpp:170` | Every frame | `std::vector<Candidate> candidates` is built and freed per call | **Patch 0002** (reuse with `clear()`) |
| 6 | P2 | `runtime_hud.cpp:179-184` | Every frame with the FPS label | Two `CTString::PrintF` calls, each a free plus malloc | **Patch 0001** (rebuild only when a value changes) |
| 7 | P2 | `room_render.cpp:1762-1790` `UpdateRoomFireTexture` | First fire frame per texture | `memalign` pixels and `malloc` frames, retrying through `ReclaimPackedRoomStaging` | Already slot-backed (`fire_pixels::Acquire`). Reserve the frame buffer in the same slot |
| 8 | P2 | Engine, stock | Combat | `CWorld::CreateEntity` per projectile, debris, bullet hit and effect; `CTString`/`CTFileName` temporaries in `Obtain_t` | Measure with the counter first. If high, add free lists for `CBasicEffect`/`CProjectile`/`CBullet` entities |

Already fine: `surface.vertices` and `localBrushes` are cleared, not freed,
so capacity is kept after warm-up. `TraceRoom` writes to a static buffer.

## 3. Karnak (`Levels/12_Karnak.wld`) compared with Hatshepsut

Karnak is file **12** (`12_Karnak.wld`), not 11. This section comes from the
real level file, which the owner supplied on 2026-12-14 (the `.wld` stays out
of git). A second copy, from the owner's install with the stock `1_00c.gro`, was
byte-for-byte identical, and the archive has no Dreamcast-converted textures
or sounds. The full list, every asset with its size, is in
[`audits/KARNAK_ASSET_DIFF.md`](audits/KARNAK_ASSET_DIFF.md). To regenerate it:

```bash
python3 ps2/drafts/tools/level-asset-diff.py Levels/01_Hatshepsut.wld Levels/12_Karnak.wld --gro 1_00c.gro --markdown
```

Sizes are the raw files in `1_00c.gro`. Karnak references 616 assets:
352 are shared with Hatshepsut, 264 are new, and 226 of Hatshepsut's are not used.

### The whole level, side by side

| Group | Hatshepsut | Karnak | What it means on the PS2 |
|---|---|---|---|
| Models | about 8.9 MB | **14.5 MB** (178 files) | **The main risk.** About 5.6 MB more model data, against 1.67 MB of free EE heap in 001.89A. Needs compact frames (the Dreamcast cut 0.15-0.51 MB per enemy) or streamed animations |
| Model textures | about 18.7 MB | 17.8 MB (177) | About the same. The new enemies still need palettized textures to fit about 2.47 MB of free VRAM |
| World textures | about 18.0 MB (76) | **12.6 MB** (57) | Smaller than Hatshepsut, so a Karnak `ROOMTEX` pack should be no bigger than the current 4.87 MB one |
| Sounds | about 5.8 MB PCM | 5.2 MB PCM (110 in the archive), **1,481,056 B ADPCM, measured** | Fits in SPU2 RAM (2,076,656 B). 106 sounds are resident in 1,264,384 B (61%); 4 sounds over 4 s stream. See [`audits/KARNAK_SFX_BANK.md`](audits/KARNAK_SFX_BANK.md) |
| Music | 4 tracks | 8 (Karnak peace/medium, fight01, 4 cutscenes, intro) | Streamed; no RAM budget |

### New over Hatshepsut (264 assets)

| Group | Count | Raw size | Largest items and notes |
|---|---|---|---|
| Enemy classes | 8 | | Beast, Scorpman, Werebull, Gizmo, Fish (with `EnemyDive`), `EnemyRunInto`, and **Elemental** (the lava elemental, which the provisional list missed) |
| Models | 59 | 7.5 MiB | `beast.mdl` 1.48 MB, `scorpman.mdl` 0.98 MB, `elementallava.mdl` 0.76 MB, `fish.mdl` 0.65 MB, `werebull.mdl` 0.58 MB, Amon 0.38 MB, Toth monkey 0.37 MB, sphinx 0.28 MB |
| Model textures | 56 | 8.3 MiB | `beast.tex`, `beastbig.tex` and `fish1.tex` at 1 MB each; Scorpman soldier and general at 0.77 MB each; lava elemental detail 0.39 MB |
| World textures | 49 | 11.5 MiB | `karnakentercomplex` (14 files, including three at 0.77 MB: wall01, wall02, doors01blank), `test/betterquality` (12), `background/spacestation03` (12), `night01` sky (8) |
| Sounds | 52 | 3.0 MiB PCM | About 874 KiB as ADPCM. Chimes 256 KB, waves03 198 KB, lava elemental idle and death 181 and 141 KB, night ambience 155 KB |
| Gameplay classes | 16 | | Teleport, switch, key item, gravity marker and router, mirror marker, fog marker, enemy counter |

Three things to check in the engine before packing:

- **`models/ihvtest/curvedsurfaces.mdl` (740 KB)** is a hardware-vendor test model that some Karnak entity references. Find which entity and whether it is ever visible. If not, keep it off the disc.
- **Editor-only models** (gravity marker and router, navigation marker, warp entrance and exit, watch players, fog: about 140 KB) are probably loaded with their entities even though they are hidden in play. Skipping them in the PS2 build saves the RAM.
- **`Elemental` pulls in every elemental variant** through its components: 42 entries (airman, iceman, stoneman, waterman and their effects) have no file in `1_00c.gro`. Only the lava elemental is placed in Karnak. The loader must not try to precache the rest.

Released when Karnak loads (only in Hatshepsut): 53 models (2.0 MiB), 55
model textures (9.2 MiB), 68 world textures (16.7 MiB, mostly
`levels/hatshepsut` and the animated `background/hatshepsut` frames) and 35
sounds (3.8 MiB PCM). The level-change path must free these before Karnak's
packs load.

### Karnak checklist

1. P0: **model memory**. About 14.5 MB of models against about 1.7 MB of free heap. Use compact frames or streamed animations and a release on level change. Measure with the alloc counter.
2. P0: per-level texture pack and `LEVELS.TXT` entry (audit 1.3, patch 0003). The world texture set is 12.6 MB raw, smaller than Hatshepsut's.
3. P0: span-based UV split for every surface (audit 1.2). Karnak's courtyards have long floors.
4. P1: model batch pool sized for 9 or more enemy types (heap 2.2).
5. P1: palettized model-texture pack for the new enemies (about 8.3 MB raw), with a VRAM budget check in the packer.
6. P1: SFX bank: `ps2/drafts/tools/pack-sfx-adpcm.py --list ps2/drafts/tools/sfx-lists/karnak-all.txt` encodes all 110 sounds in about 4 s: 1.48 MB ADPCM, 1.26 MB resident (61% of SPU2), 4 streamed (chimes, waves03, lava elemental idle, scorpman thunder). The lowest SNR is 20.5 dB (Scorpman sight). Which ambience sounds loop in Karnak still needs checking in the level's sound holders before adding a `--loop-list`.
7. P1: collision cost for Gizmo slides and Werebull runs. Reuse the Dreamcast clip/projection findings (`flycast-karnak-clip-projection-reuse.md`).
8. P2: drop `ihvtest/curvedsurfaces.mdl`, the editor-only models and the unused elemental variants from the Karnak precache.
9. P2: music tracks and `profile_sections` for Karnak HITCH lines.
