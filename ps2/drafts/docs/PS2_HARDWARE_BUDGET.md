# PS2 hardware budget

A shared reference for Claude and Codex. **Measured** figures come from the
001.89A run logs, ELF and fixture (`release-001.89A`, code `52a2630c98`).
Everything else is the hardware's fixed limit. For why these limits matter,
see [ps2/drafts/docs/PS2 hardware rendering guide.md](PS2%20hardware%20rendering%20guide.md).

## Summary

| Resource | Size | Used today (001.89A) | Headroom | Main rule |
|---|---|---|---|---|
| EE main RAM (RDRAM) | 32 MiB, first 1 MiB kernel | 5.1 MB static ELF + 25.8-26.5 MB heap in use | 1.67 MB free after the pool release | No per-frame `malloc`; fixed arenas |
| GS VRAM | 4 MiB | 1.72 MB frame and Z buffers | about 2.47 MB for textures and CLUTs | Palettize (T8/T4); upload early |
| SPU2 RAM | 2 MiB | audsrv starts uploads at `0x5010` | 2,076,656 B for samples | Resident SFX as ADPCM; stream the rest |
| IOP RAM | 2 MiB | IOP modules (audsrv, PADMAN, USB, CDVD) | not measured | Keep the IRX set small |
| EE scratchpad (SPR) | 16 KiB at `0x70000000` | not used by the port yet | 16 KiB | Two 8 KiB DMA halves |
| VU1 data memory | 16 KiB (1024 qwords) | 3 kicks per resident batch | | Double-buffer with BASE/OFFSET |
| VU1 micro memory | 16 KiB (2048 instructions) | | | |
| Frame time at 20 fps | 50 ms | 40-146 ms "busy" in STATS | | Measure on the console |

## EE main memory (32 MiB)

- User memory runs from `0x00100000` to `0x02000000` (31 MiB); the kernel owns the first 1 MiB.
- **Measured static image:** `text 4,153,512 + data 179,396 + bss 776,944 = 5,109,852 B` (`mips64r5900el-ps2-elf-size serioussam-ps2.elf`).
- **Measured heap:** STATS `heap` is `mallinfo().uordblks`, the bytes allocated. It ranges from 25,799,432 to 26,495,096 B on the 001.89A swizzled route.
- **Measured free:** `POOL RELEASE: reclaimed=518272 B free=1665000`. 001.82A crashed on a 64 KiB `new` with 592,488 B free: fragmentation, not total size, is the limit.
- **Largest users:** prewarmed PCM `cached=1,433,568 B`; ROOMTEX/ROOMSWZ staging (`TEXTURE PACK: 158 entries, 4,866,048 bytes` per pack); brush mesh cache 512 KiB; the stock engine world and entity data.
- Rules:
  1. Nothing on the frame path calls `malloc`/`new`. See [ps2/drafts/AUDIT_001_89A.md](../AUDIT_001_89A.md) section 2 and [ps2/drafts/modules/ps2_arena.h](../modules/ps2_arena.h).
  2. Measure with [ps2/drafts/alloc-counter](../alloc-counter/alloc_counter.cpp) before and after each change.
  3. Avoid `double` in hot code: the EE FPU is single precision, and doubles are emulated in software.

## Caches and DMA alignment

| Item | Size | Rule |
|---|---|---|
| EE instruction cache | 16 KiB, 2-way | Keep hot loops small |
| EE data cache | 8 KiB, 2-way, 64-byte lines | |
| DMA transfer unit | 16 bytes (1 qword) | Every DMA source address and size is a multiple of 16 |
| Cache line | 64 bytes | Align DMA buffers to 64 so `SyncDCache` never writes back a neighbour |
| Uncached-accelerated alias | `addr \| 0x30000000` | Write packets through it to skip the flush |
| Scratchpad | 16 KiB | Not cached; SPR DMA to VIF1/GIF; good for per-frame packet building |

## GS VRAM (4 MiB)

- **Measured setup:** `640x448 framebuffer, 480i output`, `PSM = GS_PSM_CT16`, `PSMZ = GS_PSMZ_16` (`room_render.cpp:1647`).
- One 640x448 CT16 buffer is 10x7 pages of 8 KiB = 573,440 B. Two colour buffers plus Z = **1,720,320 B**.
- That leaves **about 2.47 MB** for textures, CLUTs and the font. CT32 or Z24 would cost another 1.15-1.72 MB.
- Texel cost:
  - CT32: 4 B/texel
  - CT16: 2 B
  - T8: 1 B + 1 KiB CLUT
  - T4: 0.5 B + 64 B CLUT
  - A 256x256 texture is 256 KiB in CT32 and 64 KiB in T8.
- The texture cache is 8 KiB. Page misses stall the GS, so draw sorted by texture.
- Hardware note: the GS has 4 fractional bits for XY and limited UV precision. Large texture coordinates streak on hardware but not in PCSX2: that is the current ramp bug. Keep coordinates within a 2047-texel span per triangle (audit item 1.2).

## SPU2 RAM (2 MiB)

- audsrv reserves the first `0x5010` bytes, which leaves **2,076,656 B** for samples. CORE1 voices play the samples.
- ADPCM is 16 bytes per 28 samples (about 3.5:1 against 16-bit PCM).
- **Measured, from `ps2/drafts/tools/pack-sfx-adpcm.py`:**
  - The 31 Hatshepsut prewarm sounds take 558,816 B as ADPCM, against 1,433,568 B of EE PCM today.
  - The whole `1_00c.gro`: 330 sounds, 27.3 MB PCM, 7.8 MB ADPCM. 211 of them fit resident.
  - Karnak (`12_Karnak.wld`), measured: 110 sounds, 5.2 MB PCM, 1,481,056 B ADPCM. 106 are resident in 1,264,384 B (61% of the budget); 4 long ones stream.
- Music stays streamed from disc (`MUSIC.GRO`, 71.8 MB of Ogg).

## Render paths to the GS

| Path | Route | Priority | Use it for |
|---|---|---|---|
| PATH1 | VU1 `XGKICK` from VU1 data memory | Highest | Transformed world and model geometry (librw-style VU1 pipeline) |
| PATH2 | VIF1 `DIRECT`/`DIRECTHL` | Middle | Small register setups inline with VU1 packets |
| PATH3 | GIF DMA channel 2 from RAM | Lowest; yields at packet ends | Texture uploads (`IMAGE` mode), EE-built primitives |

- **Measured:** `VU1 BUFFER: resident alternating, 3 kicks, tags 48/60, send/wait 13 us`. This is the courtyard ramp only today.
- PATH3 texture uploads can overlap PATH1 drawing, but a large upload delays the next PATH1 kick. Upload early, between rooms.
- Use `DIRECTHL` instead of `DIRECT` when an `IMAGE` transfer might be in flight.

## Disc and storage

- The DVD drive spins at constant angular velocity: the outer tracks read faster.
- `ps2/drafts/tools/build-ps2-iso.py` models the reads. With `--pad-outer auto` on a 682 MB image, ROOMTEX/ROOMSWZ move from about 2.4 to about 3.5 MB/s, and MUSIC from about 2.5 to 3.5-3.7 MB/s.
- OPL loading from USB or HDD gets nothing from the padding. A long seek on a real disc costs on the order of 100 ms, so keep related files next to each other.
- Read whole packs in large aligned chunks (2048-byte sectors). Stream music from a dedicated region.

## Frame budget

| Target | Budget | Today (001.89A swizzled STATS) |
|---|---|---|
| 30 fps | 33.3 ms | |
| 20 fps | 50 ms | 17 and 13 reach 18-20 fps |
| 15 fps floor | 66.7 ms | 21, 33, 7 and 53 sit at 6-11 fps; worst frames 232-359 ms |

Measure on the console: PCSX2 does not model GS page misses, DMA contention
or texture cache behaviour. Use `ps2/drafts/tools/analyze-ps2-log.py` to compare runs
(`--markdown` for the A/B table, `--check` for format drift).
