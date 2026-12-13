# Emotion Engine notes for the Hatshepsut port

The `.96` hardware comparison selected the librw VU1 program for the opening ramp. The playable build still uses the Serious Engine directly for simulation, animation, BSP visibility, material data and effects. The ramp is the only surface with the librw microprogram. Its view-contained triangles go to VU1 through VIF1. The EE clips the edge cases, and gsKit submits the rest of the scene.

## How the PS2 divides the work

| Component | What it does | Application to this port |
| --- | --- | --- |
| R5900 EE core and COP1 | The retail EE runs at about 295 MHz. Its in-order design can issue some instruction pairs. Ordinary integer operations use the 64-bit part of the 128-bit registers. COP1 supplies single-precision scalar floating point. The 16 KiB instruction cache and 8 KiB data cache favor short loops over repeated traversal of large structures. | Keep event dispatch, simulation, BSP walk and ambiguous triangle clipping here. Hoist model frame offsets and compression factors outside the vertex loop. Keep asset decoding off the critical path when memory allows. |
| MMI | Packed integer arithmetic and packing operations cover lanes of 8, 16, 32, or 64 bits within an EE register. Alignment matters for quadword loads and stores. | A candidate for batches of integer texel conversion or packed model input. Measure separately against read/decompression time. These instructions do not replace a floating-point transform. |
| VU0 / VIF0 | VU0 shares the vector ISA with VU1 and has 4 KiB each for microcode and data. The core can issue VU0 macro instructions as COP2 or launch a microprogram. VIF0 handles its DMA-fed input. VU0 has no XGKICK path to the GS. | Use macro mode for small independent transform or shading kernels only after measuring transfer/setup costs. Use micro mode for a sufficiently large independent batch with work to overlap on the EE. Preserve the CPU path where engine ordering or raw data access dominates. |
| VU1 / VIF1 | VU1 has 16 KiB each for microcode and data. The micro-ISA issues upper and lower instructions together, subject to register and pipeline hazards. VIF1 can unpack quantized data and use BASE/OFFSET/TOPS to alternate input buffers. XGKICK feeds GIF Path 1. | Preserve the verified librw ramp path. For expansion, build indexed material batches that share a camera, pack inputs once and alternate buffers. Budget separate input, temporary, output and GIF-read ranges. Never overwrite an unfinished XGKICK packet. |
| EE DMAC and scratchpad | The ten channels connect VIF0/1, GIF, from/to IPU, SIF0/1/2 and from/to scratchpad. Chain tags allow gathering linked packets and referencing payloads without copying. The 16 KiB scratchpad is software-managed SRAM also accessible by DMA. | Use aligned chains and keep DMA references alive until completion. Scratchpad is appropriate for small camera-space geometry or conversion tiles with a defined owner and a measured reuse benefit. Double-buffer work so the EE and DMA can overlap. |
| GIF and GS | Path 1 is VU1 XGKICK, Path 2 is VIF1 DIRECT/DIRECTHL, and Path 3 is normal GIF DMA. The GIF arbitrates whole packets according to its state. The GS rasterizes and blends, with 4 MiB local memory shared by framebuffers, depth, textures and CLUTs. | Maintain explicit ordering of state, uploads, draw packets and depth-write changes. Keep repeated textures local and sort opaque work within visibility constraints. Treat indexed textures as a memory trade-off, and measure GS behavior on a real console. |
| DRAMC, main memory and other interfaces | Retail main memory is 32 MiB RDRAM. The memory interface feeds EE and DMA clients, and peak interface rates are higher than throughput in a mixed game frame. VU local memory, scratchpad, GS VRAM and SPU2 RAM are separate pools. | Keep explicit budgets by pool. A 1 MiB EE texture staging cache exhausted the heap during the first combat test. Limit staging and keep the game's allocation headroom. Simply moving work onto another unit does not remove shared-bus traffic. |
| IPU | The image unit implements parts of MPEG video-layer decode, bitstream operations, inverse DCT and supported macroblock color conversions. Inbound and outbound DMA have separate channels. | Useful for movie playback or specifically authored video-like data. The port's GRO/ZIP deflate, Serious Engine .tex assets and particles do not fit that hardware stream. No IPU dependency for this courtyard. |
| SIF, IOP and SPU2 | SIF carries EE↔IOP DMA and command/RPC traffic. The IOP mediates devices and modules such as pads, CDs, USB, and audio. SPU2 is a separate sound processor. | Batch audio and file transfers to limit blocking RPC during rendering. Profile with the same storage source. Track IOP and SPU2 storage separately from EE heap usage. |
| INTC, timers, and COP0 counters | The EE uses interrupts for device events and has hardware timers, a CP0 cycle counter and two event counters with a fixed event selection per counter. | Time gameplay, room/model submission, particles and presentation before tuning instructions. Use hardware event counters on fixed inner loops to separate stalls from instruction count. Compare worst frame time as well as FPS. |

The graphics and I/O paths share main memory and the DMA controller. Each unit has its own work and transfer timing.

```mermaid
flowchart LR
    Core["R5900, COP1 and MMI"] --> Ram["EE main memory"]
    Core <-->|"COP2 macro mode"| Vu0["VU0"]
    Ram <-->|"DMA channels"| Dmac["EE DMAC"]
    Dmac <-->|"scratchpad channels"| Spr["16 KiB scratchpad"]
    Dmac -->|"VIF0"| Vu0
    Dmac -->|"VIF1 UNPACK"| Vu1["VU1"]
    Vu1 -->|"Path 1 XGKICK"| Gif["GIF"]
    Dmac -->|"Path 2 VIF1 DIRECT"| Gif
    Dmac -->|"Path 3 GIF DMA"| Gif
    Gif --> Gs["GS and local video memory"]
    Dmac <-->|"IPU input and output"| Ipu["IPU"]
    Dmac <-->|"SIF channels"| Iop["IOP and device modules"]
    Iop --> Spu["SPU2"]
```

In the playable port, the EE runs the game and gathers the BSP sectors, gsKit submits most world and model packets through Path 3, and the librw ramp program emits Path 1 packets from VU1. The ramp submits its texture state through Path 2 with explicit ordering. The texture pack supplies the same native texels and CLUTs directly, with the existing VIF input, GIF packets and GS shading.

Sony's hardware documentation and training used here include *EE Overview Manual* sections 1–2, *EE Core User's Manual* section 7, *EE User's Manual* DMAC/VIF/GIF/IPU chapters, *VU User's Manual* sections 1 and 3, the DMA/GIF/IPU/IOP Starting Guides, and DevCon presentations *EE Optimization and PS2 CPU Performance*, *Maximizing VU1 Memory Performance*, *Data Design for Optimized Pipelines*, and *The Performance Analyzer – A Case Study*. Public references are the [Toshiba/Sony Emotion Engine paper](https://past.date-conference.com/proceedings-archive/2001/DATE01/PDFFILES/09E_1.PDF), [Sony PS2 programming optimization slides](https://lukasz.dk/files/PS2Optimisations.pdf), and [PS2tek hardware register reference](https://israpps.github.io/ps2tek/).

## How production teams used the units

- **Naughty Dog, Jak and Daxter.** OpenGOAL's tfrag documentation reconstructs a pipeline with an EE visibility decision and DMA/VIF batches feeding dedicated VU programs for background geometry. The lesson for the courtyard is to build repeatable brush/material packets from the portal-visible room set. Keep broad-phase culling upstream and leave edge clipping a separate case. [OpenGOAL tfrag notes](https://opengoal.dev/docs/porting-info/drawable_and_tfrag/porting_tfrag/)
- **Acclaim, Shadow Man 2.** Martin Fuller describes moving geometry lighting to the vector pipeline to match the workload to the hardware. Bringing that pattern to Serious Sam would start with the authored ambient and light placement, then move a measured lighting kernel. Animating a rigid mesh and lighting it are separable jobs. [Martin Fuller's development account](https://martinfullerblog.wordpress.com/2023/01/29/ps2-vector-unit-lighting-on-shadowman2/)
- **Secret Level, SCEA DevCon 2002.** *A Flexible Rendering Architecture for the VU1* describes modular VU work and double-buffering. Sony's *A Weighted Character Render in VU1* shows a character pipeline with packed input organized for the microprogram. Serious Sam uses vertex-frame animation here, so interpolation and transform are the relevant kernels.
- **Rockstar Toronto, The Warriors.** Its PS2 disc uses a BSP layout plus streamed RenderWare sector geometry. A sector can carry compact signed position/UV data and byte colors, with prebuilt DMA chains unpacking each batch directly into VU1. The asset audit also identifies an IOP audio path that batches EE commands and streams ADPCM into SPU2. These are practical patterns for keeping render and sound work out of the EE frame loop. [Coney streamed world audit](https://ryubara.github.io/coney/research/world/) · [Coney sound device audit](https://ryubara.github.io/coney/research/sound-device/)
- **Sony Performance Analyzer case study.** The production guidance connects preformatted PS2 assets, indexed GS textures and independent VU jobs to lower EE load. The courtyard texture pack applies that first step and preserves the original files as a fallback. The optional VU0 port was measured separately before deciding what to ship. [Sony's GDC Performance Analyzer presentation](https://lukasz.dk/mirror/research-scea/research/pdfs/GDC2003_Intro_Performance_Analyzer_18Mar03.pdf#page=35)
- **VU0 physics example.** The GDC Verlet presentation describes PS2 macro-VU0 vector math for constraints. It shows the intended role of small EE-adjacent vector kernels. The courtyard priorities are texture residency, visibility and animated model submission, so unrelated physics work stays out of this change. [GDC presentation](https://media.gdcvault.com/gdc04/slides/using_verlet_integration.pdf)

## Hatshepsut comparison

The PC reference shows stars, a blue daylight sky with clouds, a transition to a dark storm, tall violet lightning directed at the spawn platform, then platform arcs and enemy-spawn effects in play. Use those events, the first ramp and a repeatable combat route to judge a build. Compare actual game-frame time and hardware screenshots separately from emulator results.

### Changes made for .98

- Follow background portals from the authored sky viewer. Preserve the clamped texture mapping, scrolling cloud layers, sunny and storm mountain maps, and the world script's lightning and storm colors.
- Draw the rocky mountain detail as a GS alpha mask. The mask uses a PSMT8 image with a PSMCT32 CLUT. Its 128×128 allocation is 17,408 bytes, including the CLUT, compared with 65,536 bytes for a 32-bit image. The lookup preserves all 129 GS opacity steps. The mask supplies dark detail, while the base maps supply color and highlights.
- Run the engine's world particles and let the authored lightning, platform arcs, rain, and player materialization reach the PS2 renderer. Sample rain on a 16×16 grid over the original 40 m square. Limit the number of branches per bolt and stop the branch calculations once opacity reaches zero.
- Draw detail brushes and enemies from visible adjacent sectors. Preserve bodies before spending the model budget on attachments, use the authored model color and fade, and draw alpha and additive materials after solid ones. Use the cutscene's animated FOV and fade and display the engine's timed center messages.
- Reuse decoded textures within separate EE staging budgets, and retain upload storage until GIF DMA completes. Use a short clipping path for triangles already in the view and skip the UV subdivision loop when a triangle already fits the texel range.
- Restart the current level after death when there is no quicksave. The earlier HostFS stress run stopped on that path. The updated run completed three combat passes and a restart.

### Changes through 001.06

- Preconvert the textures to the GS layout for this scene. In four matched PCSX2 disc runs, elapsed time from input-ready to the first playable frame was 3.45–3.74 seconds from the original files and 2.27–2.53 seconds with the 105-texture pack. Warm frame rate overlapped. A separate test of storing the world ZIP member uncompressed saved only about 0.36 seconds across two starts per configuration and added about 2.4 MiB to the image. The disc still uses the compressed world member.
- Sample the actual brush shadow layers using the engine's layer mixer and apply the result per polygon. A bounded 8×8 sampling grid gives the ramp and the temple depth at substantially lower cost than a separate lightmap pass. It cannot reproduce sharp shadow boundaries.
- Read the original sky light and flare definitions. Draw additive sprites for the sun and their colored reflections as the camera moves. Test occlusion with engine rays in both the background and foreground coordinate spaces at up to 10 Hz, and keep a short opacity transition. Rain rendering now resolves its static height map once per pass, and projects the shared corners of indexed particle quads once.
- On restart, release the outgoing HUD and level assets and copy the full network session-property block. Texture staging remains bounded. If a full-size aligned allocation fails because the heap is fragmented, decode a smaller image with the original UV scale. The combat route exercised that fallback on decals, effects, weapon textures and storm layers.

### 001.07 combat validation

- The same authored lightning particle calls execute in the intro and in gameplay. A PCSX2 software disc run recorded 42 cinematic bolt triangles and 50 gameplay bolt triangles, progressed to the first Rocketmen and recorded two kills. The runtime also follows the PC model rules for full and half camera-facing meshes, including effect and weapon attachments. The original level still chooses when and where each effect occurs.
- The native texture pack now includes 116 entries, including the sun flare sprites. The packer separates linear texel data from GS allocation padding and zeroes the unused padding. The native pixel and palette values are preserved.
- A separate disc test completed nine scripted combat passes and three deaths followed by restarts. Some large textures used a smaller image under fragmentation. Full-level completion and physical PS2 timing still need verification.

### Direct texture reads in 001.13

The EE timing trace found that some 32 KiB texture reads consumed about 100–170 ms of emulated time in the middle of frames. The pack files already begin each texture on a CD sector and allocate an aligned EE upload buffer. The follow-up reads each payload with POSIX file operations so the IOP gets one read request per contiguous payload in the common case. It retains the same texture and palette values and falls back to the original texture if the pack or a particular read is unavailable.

Two matched PCSX2 disc starts per variant measured 2.64–2.95 seconds from input-ready to the first playable frame with buffered reads and 1.25–1.48 seconds with aligned direct reads. Host-side variation makes the initial level load less comparable. Compiling at GCC `-O3` did not improve the comparable steady gameplay FPS in those samples. Reserving three large texture staging slots also failed to eliminate size reductions under heavy memory pressure, so the standard build retains the validated per-cache limits and an adaptive decode fallback.

The PS2SDK advises using POSIX file calls through its C library. Its FILEIO implementation takes care of unaligned portions. The native texture upload buffer is directly aligned, and the existing GS DMA fence still controls its lifetime. [PS2SDK FILEIO implementation](https://github.com/ps2dev/ps2sdk/blob/master/ee/kernel/src/fileio.c) · [PS2SDK fileXio header guidance](https://github.com/ps2dev/ps2sdk/blob/master/common/include/fileXio.h)

### Additional renderer experiments

- Frustum outcodes skipped unnecessary clipping planes in the 001.14 trial. All four paired emulator routes reached gameplay and exited. Warm median FPS remained 15–16 across both paths, and the room/model timing ranges overlapped. The 001.13 release uses the existing clipper.
- The 001.15 trial sampled the original brush lights under live enemy models and applied a single diffuse color per mesh. The full intro and first fight passed. Enemy bodies were substantially darker in the storm, and a single diffuse color lacked the original per-surface variation. The release uses the authored model colors and restores full camera-facing mesh rendering.

### Audio loading in 001.21

Time the game's first-play PCM path separately from SPU2 mixing. During the opening storm, the 001.17 diagnostic disc spent about 1.20 seconds on the first rain sample, 0.51 seconds on wind, and 0.18 seconds on the first Rocketman shot. The per-frame mixer was much smaller in those windows. A stock-resource trace by itself missed those PCM reads because precaching only reads the sound format and sample length.

At the 22.05 kHz mix rate, 16-bit source audio already at that rate now uses a block read into the PCM buffer. The 44.1 kHz rain path reads pairs in blocks and computes the same rounded average as the generic resampler. A comparison covered 285,178 sample pairs across seven mono and stereo 44.1 kHz WAV files. Other ratios and sample sizes use the existing converter.

With the same original game archives and the same diagnostic logging, first rain fell from approximately 1,201 ms to 383 ms on PCSX2. Reading same-rate samples in a single block saved only about 5–6 ms for the sampled wind, materialization and Rocketman sounds. A separate trial stored 23 observed PCM source files uncompressed and aligned in LEVELS.GRO. It reduced the comparable wind read from about 502 to 352 ms and Sam's arrival sound from 458 to 364 ms, at the cost of a larger disc and another asset packaging step. The 001.21 disc keeps the existing compressed game archives and includes the block conversion.

A faster EE resampler leaves synchronous archive reads and short playback-cache misses on the game thread. The intro and first encounter still hitch while those sounds and textures arrive. A future IOP/SPU2 path should preserve the original spatial and pitch controls and be profiled for bus traffic, cache churn and output timing using the real hardware.

### EE heap recovery and packet queues in 001.24

Two extended 001.21 PCSX2 runs failed after combat restarts while zlib was allocating memory to open a blood decal and Sam's head texture. 001.22 added a zlib allocation retry after reclaiming unused PCM. A separate diagnostic forced that retry while opening a footstep after the intro. It reclaimed 483,040 bytes and the game went on to record three kills. The exact 001.22 stress run also exposed a different C++ allocation failure.

The 001.24 build applies the same idle-PCM retry to the EE engine's new, malloc and realloc failure paths. The sound cache never releases a sample with a linked sound object. The smaller live gsKit queues free 304 KiB of EE main RAM. There are two one-shot buffers, reduced from 256 to 128 KiB each, and one persistent buffer, reduced from 64 to 16 KiB. The renderer already flushes its queue before submitting packets that would exceed capacity. The queue sizes change EE staging memory. The GS framebuffers, depth buffer and texture layout still use the same GS local memory. [gsKit queue implementation](https://github.com/ps2dev/gsKit/blob/master/ee/gs/src/gsCore.c)

The exact 001.24 disc passed the full intro, first fight and nine combat passes with two restarts, plus the three display modes, the TechTest probe and the virtual-card log. The archive retry can still fail if no idle PCM is available or if the reclaimed memory cannot fit the request. The longer tests exercise that boundary under changing combat and texture loads.

### Measurements and follow-up

- In matched warm PCSX2 samples with both renderers using the same assets, the optional COP2 model transform reduced the measured transform subset from 0.456 ms to 0.304 ms at the opening view. Later samples were about 0.21 ms on the EE and 0.15 ms on VU0. Frame rates were similar. The console build keeps the scalar path and the validated librw VU1 ramp. Enable `SSPS2_MODEL_VU0=ON` in CMake to reproduce the optional test.
- Prior to bounding the lightning work, a combat sample spent about 36 ms in the particle stage. Afterward the comparable busy samples were about 8–10 ms. The timings include the engine's particle generation and GS packet submission. The effect stage also still runs during the authored intro. The runtime reports room and model submission, model transform, world particles, simulation, sound and texture decodes.
- Keep emulator frame timing and console frame timing separate. The disc boot exercises a different I/O path from HostFS. On the console use the same video mode and the same route as .96, and capture the FPS, worst frame, and busy-time readings when facing up the ramp and during the first encounter.
- Remaining graphics differences include full brush lightmaps, per-model lighting, some blend modes and the PC renderer’s full-screen lens glare. A larger VU1 effort should target reusable material batches and overlapping VIF/GIF transfer. Use a bounded batch with a stable UV range and measure the GIF wait before expanding it.

### Native texture pack comparison for .99

Build .99 uses the same LODs, geometry and effects as .98. Its optional ROOMTEX.PAK contains 105 native GS textures captured through the port's existing decoder. These textures occupy 3,256,320 bytes including the index and alignment. When the pack is present, the renderer reads the staged texels and CLUTs directly. Unlisted textures and loose-file setups without the pack use the ordinary .tex decoder. The asset capture and packing workflow is private to the user-owned game data.

| PCSX2 software-renderer disc trial | Input-ready to first playable frame | Worst sampled frame |
| --- | ---: | ---: |
| Pack absent, trial 1 | 3.45 s | 945 ms |
| Pack absent, trial 2 | 3.74 s | 949 ms |
| Pack present, trial 1 | 2.27 s | 772 ms |
| Pack present, trial 2 | 2.53 s | 252 ms |

Both discs used the same executable and the same route. With the pack, the input-ready interval averaged 2.40 seconds across the two runs, compared with 3.60 seconds without it. Warm performance overlapped. The short tests show a repeatable improvement in this interval and variable peak frame times. The exact .99 ISO also passed the full intro and a two-kill combat route in the software renderer. The installer dry run verified all 137,988 sectors. Console timing is still pending.

### Authored brush lighting in SSAM_001.00

The 001.00 build takes a coarse sample of the original static shadow layers at brush mesh load. It uses the engine's layer mixer with a scratch buffer capped at 64 texels and applies the average as a GS vertex tint. The world script still controls storm darkness and lightning flashes. The ramp and adjacent temple walls pick up directional shading and colored ambient light without a second GS lightmap draw. Fine shadow edges, animated lightmaps and full character lighting still differ from the PC reference.

Build options for the tested image are `SSPS2_RAMP_PATH=librw`, `SSPS2_USE_ROOM_TEXTURE_PACK=ON`, and `SSPS2_ROOM_STATIC_SHADOWS=ON`. The optional macro-VU0 model transform is OFF. Ps2-usbhdl reported a valid 137,989-sector CD install plan. The exact image completed the full intro and a two-kill courtyard route using PCSX2's software renderer. Console timing is pending.

### Torch animation and room transitions in 001.37

The flame quad uses `Models/Effects/Fire03/Fire.tex`. Its base asset is a heat-to-color palette. The old model path treated that palette as the finished image and displayed orange bars. The PS2 path now runs the existing engine fire simulation and uses its 32×64 output, preserving the authored UV scale and surface blending. Each shared fire texture updates at most once per game tick while it has a staging buffer. gsKit invalidates the texture for upload before drawing, with an EE DMA wait before reusing staging memory that could be in flight. Sony's GS manual §3.4.2 covers the texture page buffer and §3.8 covers blending. Its supplement describes the cost of read-modify-write and overdraw.

Room transitions retain up to eight recently sampled unused textures under the existing 160 KiB staging budget. If the camera briefly has no sector, the renderer keeps the loaded region and reuses it when the camera returns. It still loads a new region when the camera actually changes sectors. This targets repeated work at boundaries. First visits still read genuinely cold assets, and later battles still spend significant time in simulation, timer handlers and sound.

The playable build uses the EE core for gameplay and most projection and clipping. The librw ramp uses VIF1 DMA, VU1 and GIF Path 1. The gsKit path sends the rest through GIF DMA to the GS. SIF carries audio and file requests to the IOP and SPU2 plays the mixed PCM. The trial VU0 model transform is off. Earlier emulator tests timed only a small transform benefit. The game has no dedicated VIF0, scratchpad streaming or IPU pipeline. The IPU's MPEG decoding function has no planned role in the current level.

Sony's EE Overview §1.3 describes VU0 as a partner for the core and VU1 as a separate geometry pipeline. The VU manual §3.4.9 and the XGKICK instruction notes explain why input and output buffers must stay valid across overlap. The SCEE VU1 memory presentation shows that VIF writes and GIF reads can stall a fast VU program when they contend for its data memory. Jak's terrain renderer illustrates how reusable DMA buckets and double buffering overlap geometry submission with game work. For this port the next renderer experiment is a reusable opaque interior brush batch with bounded UVs and an EE fallback for clipping. Time DMA and GIF waits as well as CPU submission. [GDC clipping presentation](https://lukasz.dk/files/final-gdc2002-clippingps2.pdf#page=9) · [OpenGOAL's Jak terrain analysis](https://www.opengoal.dev/docs/porting-info/drawable_and_tfrag/porting_tfrag/) · [PS2SDK VIF packet documentation](https://ps2dev.github.io/ps2sdk/group__packet2__types.html)

Both 001.36 and 001.37 were tested from fresh disc boots in PCSX2 software mode with 640×448 output, FX Lite and the same eight-second emulator-assisted corridor camera placement. The camera was repeatedly placed at x = −1, y = 32.03, z = −286 to exercise brief losses of the zoning sector. The 001.36 log recorded 13 loads of sector 33 and sampled windows of 3–6 FPS with a 1,802 ms maximum. 001.37 loaded sector 33 once. Three subsequent windows were 30, 28 and 30 FPS with worst frames of 49, 50 and 48 ms. All three windows recorded zero packed texture reads. A separate camera view in the same run showed the restored orange flame. The test confirms elimination of the repeated reload. The 20 FPS combat floor, cold entry and physical PS2 timing are still open.

A separate fresh 001.37 boot replayed the opening fight with normal pad input. It cleared both Rocketmen with 75 health and exited cleanly. Five recorded windows from the scripted combat period were 15, 9, 15, 19 and 19 FPS, with a maximum of 379 ms. The slow window averaged about 51 ms in room and model submission and 20 ms in particles. It included one packed texture read and one decode. No PCM loads of at least 5 ms were logged during that combat interval. This run still misses the 20 FPS floor.

### Mover profiling and deferred particle mip calculations

The 001.39 diagnostic adds elapsed time for the session's mover pass and the calls to `CWorld::ClipMove`. Clip time overlaps mover time when physics calls it. The two figures should be read separately. The first opening-fight run measured 7.4–15.9 ms per frame in movers, including 1.4–5.8 ms per frame of world clips. Room and model rendering took 20.4–31.0 ms per frame in those same windows. Particle submission took 7.7–15.4 ms. These are PCSX2 game timings and the diagnostics add two clock reads per measured call.

Every visible particle candidate previously computed a distance and a logarithm for particle mip selection, including models with no active effect. 001.40 defers that same calculation until an emitter calls `Particle_GetMipFactor`, then shares the result across calls from that emitter. The test preserves the distance formula, effect counts, material quality and existing D-pad FX modes. It retains the 001.39 timers for comparison.

Four fresh PCSX2 software boots ran the same timed pad route at 640×448 in FX Lite. Each began with an eight-second stationary sample before moving and firing. The indoor torch and VU1 ramp code come from 001.37.

| Trial | Warm particle median | Opening fight particle median | Combat FPS | Combat worst frame | Kills |
|---|---:|---:|---:|---:|---:|
| 001.39 A1 | 8.265 ms | 9.101 ms | 12–19 | 168 ms | 2 |
| 001.40 B1 | 4.060 ms | 4.943 ms | 10–19 | 202 ms | 3 |
| 001.40 B2 | 4.060 ms | 5.067 ms | 10–20 | 274 ms | 2 |
| 001.39 A2 | 8.266 ms | 9.008 ms | 12–20 | 358 ms | 3 |

All stationary samples averaged two particle triangles per frame. Each measured 20 FPS and a worst frame of 51 ms. Gameplay lightning submitted triangles in all four runs, and all four fights cleared with a clean exit. The combat windows differ in particle counts, enemy timing and asset loads. The optimized disc reliably saves about 4.2 ms in the stationary case. The worst combat frames do not improve consistently. A slow 001.40 window spent about 31 ms per frame in movers, with about 11 ms in world clips, and also logged two packed texture reads. The other slow 001.40 window logged a blood texture decode, so time texture loads directly alongside physics in the next round.

The 001.40 ISO is sourced from `9856a52`. Its embedded ELF matched the stripped ELF, and ps2-usbhdl verified all 137,737 sectors. ISO SHA-256 `532ce20234bd8d30fc0ca146b1f45d102e3456aca2826fff82289daccb96e520`. Physical PS2 timing is pending.

### Reusable VIF1 geometry payload on the courtyard ramp

001.48 uses `MSCAL` for the first batch and librw's restart branch with `MSCNT` for subsequent batches. The existing double-buffer layout and final FLUSHA remain in use. A DMA source chain interleaves CNT commands with REF tags pointing to the cached input. The EE updates the camera and GS state each draw. It writes back the REF payload separately when it first creates it. A fully visible cached ramp with 168 vertices consumes 10,752 bytes of aligned EE memory.

The first prototype cached the current vertex color and repacked the geometry as storm lighting changed. 001.48 instead stores unit vertex color in the cache and applies the live modulation through the existing librw color scale. The software-renderer disc replay logged one cached vertex payload across the whole run. Partially visible ramp triangles continue to use the existing inline and EE clipping paths.

At the fixed opening view, the same disc alternated 16 inline draws with 16 REF draws. Both submitted 56 triangles in three kicks, with the expected 48/60 final GIFtag counts. The inline packet rebuilt 11,232 bytes per draw and averaged 40.9 µs of packet construction. REF rebuilt 592 bytes and averaged 5.9 µs of construction, excluding the one-time cache setup, the visibility test and the common Path 3 fence. Measured send-and-drain time was 12.8 µs inline and 12.6 µs with REF. The DMAC still reads the cached vertex bytes. These measurements show reduced EE packing work for one batch. Whole-frame and physical-console gains remain unmeasured.

The exact disc cleared two opening enemies and exited cleanly. Code commit `ddc5d83`. ps2-usbhdl verified 137,738 sectors. ISO SHA-256 `a34a6a87731157e5352826c40a99a287524642a253a1b779446322200528fc20`.

## 001.48 Hatshepsut route test

Tested the shipped 001.48 ISO from code `ddc5d83`, SHA-256 `a34a6a87731157e5352826c40a99a287524642a253a1b779446322200528fc20`, using headless PCSX2 Software, 640×448, 480i, FX Lite. The replay skipped the intro and used controller movement and combat throughout. The harness restored health in emulator memory 40 times. The game logged seven kills, 7,855 rendered gameplay frames, and a clean startup and shutdown. The replay reached the far end of the final chamber but the exit did not open on the attempts made, and `IsGameFinished()` stayed false.

The engine logs one-second samples at five-second game-time intervals. The 99 sampled windows ranged from 3 to 28 FPS, with a 14 FPS median. These are emulator readings.

| Route section | Sampled FPS | Worst observed frame |
| --- | ---: | ---: |
| Courtyard and raised terrace | 4–20 | 452 ms |
| Entering torch corridor | 3–6 | 397 ms |
| Fighting at the pool door | 5–19 | 458 ms |
| Pool crossing and far bank | 9–28 | 639 ms |
| Final chamber fight | 3–12 | 787 ms |

The 639 ms pool window logged six packed texture reads. The 787 ms final-fight window logged two texture decodes, zero packed reads, and elevated entity tick and mover costs. A separate camera-assisted pass recorded 1,256 ms alongside 16 packed reads at the pool door. Profile cold texture reads and decodes separately from final-wave tick and mover costs before extending the VIF1 ramp optimization. Hardware timing and level completion are pending.

VM logs are under `~/codex-work/ssam-librw-experiment/courtyard-build/overnight/release-001.48/` in `retry/run-p295Zr/emu.log` and the directory named in `full-run/current`.

## 001.49–001.50 hitch profiler and pool prefetch

The profiler takes EE timer deltas around frame work, queue submission and flip, captures VIF1/GIF status on either side of submission, and emits the slowest snapshot per route section on session exit. Its frame timings can exceed the sample guide's 16-bit Timer 0 window. Both discs booted in headless PCSX2 Software with 640×448 480i and FX Lite, and the ps2-usbhdl dry-run parser matched their CD IDs and logical sector counts.

The 001.49 controller replay reached the final wall with health restoration enabled. Completion remained false. The slowest final-chamber entry frame took 2,202 ms, including 1,992 ms in room/model rendering with 12 packed reads and five decodes. Later the active fight sampled 2 FPS with a 570 ms worst frame. That window had zero reads and zero decodes, averaged 339 ms/frame in game work and 107 ms/frame in sound, and contained 372 world clips in two frames. Movers averaged 149 ms/frame, including 92 ms/frame in world clips.

001.50 adds an opt-in R3 experiment that stages packed brush textures for sectors 24 and 53 in EE RAM one per frame in corridor 33. It uses the existing pack and synchronous I/O. Two camera-assisted A/B pairs started from the same PCSX2 save state with pair order reversed, at the same corridor, doorway and pool coordinates. The harness restored low health during all four passes. Each enabled pass staged three of ten candidates.

| Pass | Doorway max and packed reads | Pool entry max and packed reads |
| --- | ---: | ---: |
| Control 1 | 1,235 ms / 16 | 2,302 ms / 19 |
| Prefetch 1 | 1,168 ms / 13 | 2,302 ms / 19 |
| Prefetch 2 | 1,168 ms / 13 | 2,136 ms / 19 |
| Control 2 | 1,301 ms / 16 | 2,386 ms / 19 |

The doorway result repeated. The active pool view still requested 19 packed textures on its slowest frame. Build a texture manifest from actual pool entry requests before selecting a contiguous zone payload. For final-fight gameplay work, prioritize counts and costs of world clip candidates ahead of VU0 migration. These experiments do not measure real disc seeks, EE cache costs, or GS fill limits.

The v4 guide adds DMA coherency techniques, VIF unpack layouts, GS overlay batching, audio routing, and toolchain and controller notes. The current ramp code already uses range-based `SyncDCache`. The VM's installed EE compiler reported four-byte `long`, `int`, and pointers under its default ABI. The guide's ABI warning should be checked per build configuration.

- SSAM_001.49, 138,107 sectors. SHA-256 `6414bbb184f9b0f8566023eb2409abb6c05cc7965999d7d6b9fa110577bb4e9d`.
- SSAM_001.50, 138,111 sectors. SHA-256 `4b95db6e0ea99e8e5c307ff0960d9ffbcb0af3fc8ac862c8d423cf074c265229`.

VM logs are in the runs named by `release-001.49/replay/current` and `release-001.50/replay/current` under the overnight build directory.

## Contiguous pool pack 001.52

001.51 logged 22 distinct packed asset/format pairs across a fixed doorway and pool replay, including linked brush sectors and enemy model textures. `pack-room-textures.py --pool-manifest` reordered those entries into one sector-aligned 589,824-byte prefix of the texture payload. A byte comparison confirmed that all 116 texture payloads and descriptors retained their contents. The runtime still reads version 1 packs. Version 2 adds a zone offset and size. R3 enables a synchronous range read once in corridor 33. The resident zone supplies original texels when those textures are requested. Normal reads still handle assets outside the zone.

The 001.52 A/B ran on headless PCSX2 Software at 640×448 480i, FX Lite, with the same disc, save state and camera coordinates. The second pair reversed pass order. The harness held camera positions and restored health once per pass. All four passes reached the same pool view and exited cleanly. There was no full-level or console test in this comparison.

| Pass | Doorway maximum and packed reads | Pool entry maximum and packed reads |
| --- | ---: | ---: |
| Control 1 | 1,218 ms / 16 | 2,302 ms / 19 |
| Zone 1 | 617 ms / 1 | 1,352 ms / 0 |
| Zone 2 | 617 ms / 1 | 1,368 ms / 0 |
| Control 2 | 1,218 ms / 16 | 2,336 ms / 19 |

The corridor prefetch took 357 ms per enabled replay. Each enabled replay logged 37 zone hits. Four texture decodes remained in each pool-entry maximum, and both enabled replays logged a memory-pressure reduction of Ivy01 from 128×128 to 64×64. The matching pool captures showed the same visible room geometry and materials in the tested view. This is proof that the contiguous payload can remove the burst of packed reads. The synchronous prefetch and extra EE residency still need work. Keep the experiment opt-in for physical validation.

- SSAM_001.51 capture disc, 138,110 sectors. SHA-256 `c41340937f72365b8fe607bde0172a9db9874a2b39f75baca416079b8d08e04d`.
- SSAM_001.52 A/B disc, 138,110 sectors. SHA-256 `bae648e41fa91d6b4abe171487ba2912b0c503117dfb526878cbd31927d4b4c1`.

The ps2-usbhdl host parser verified both install plans. Logs are in the VM runs named by `release-001.51/replay/current` and `release-001.52/replay/current` under the overnight build directory.

## Pool fallback texture profiling and offline conversion

001.53 separated the fallback texture load, file open, source input, texture bind and queue drain timings while keeping the existing rendering and timer. With R3 prefetch enabled, its 1,452 ms pool-entry frame included 1,173 ms in four fallback loads. Opening the sources accounted for 467 ms, and source reads, scanline unpacking and seeks accounted for 687 ms. The remainder of the fallback bucket was about 20 ms. Texture binds and inline submission, including 24 uploads queued, took about 1 ms of EE time. These bindings are asynchronous with GS consumption, so the figure is not a measurement of GS transfer completion. The older packed-read counter measures ROOMTEX.PAK only and does not count fallback reads from GAME.GRO.

The host converter reads selected static version 4 assets from the user's GRO and writes the sampled 128×128 direct-color pixels in the format consumed by the existing gsKit texture manager. It converts CT16 RGB and scales CT32 alpha to the GS range. It leaves authored source data and other packed entries intact.

001.54 packed Doors03, Torch03, Horns03 and Ivy01 and tested the same fixed camera positions on a fresh headless PCSX2 boot. Ivy retained 128×128. The pool-entry frame took 501 ms with one fallback. The remaining source load was Horns03, which the model pass requests as CT32. The new 736 KiB zone still blocked the corridor for 428 ms. The engine reclaimed idle PCM memory to recover a later ZIP buffer allocation. Keep the experiment opt-in.

- SSAM_001.53 profiling disc, 138,111 sectors. SHA-256 `428755b3cb172d7df1fc893cfabb8d78a1fff95e5c097485b800a6cc5c085109`.
- SSAM_001.54 conversion disc, 138,191 sectors. SHA-256 `e12ca205cb65f479a655bf26927aa10481496524d9e5fb4a256e41a6f2065605`.

001.55 added Horns03 in CT32 and expanded the zone to 786,432 bytes. The prefetch attempt returned zero bytes in 7 us in this run. That result is consistent with the buffer allocation failing before a disc read. The runtime fell back to ordinary texture loads and exited cleanly. Pool entry reached 1,719 ms with 21 packed reads and one Horns03 fallback. The expected Horns03 format and its packed load success remain to be verified under stable memory conditions.

- SSAM_001.55 alternate format disc, 138,207 sectors. SHA-256 `426bc5daafcc3f1631af3f516f4ad38d1b846e962ba8896f6cc640e82f47aeef`.

All three discs passed the ps2-usbhdl host install-plan check. All engine timings are software-rendered headless PCSX2 measurements from fixed camera samples on separate boots with FX Lite. Real PS2 timing, async reads, low-resolution resident mips, and direct borrowed upload buffers remain untested.

## Async pool reader 001.56

Uses the unchanged 001.54 texture pack and reserves its 753,664-byte pool zone before gameplay. R3 selects asynchronous prefetch. R3 plus D-pad Right selects the synchronous reference. The async reader resolves the disc file extent, uses 64 KiB `sceCdRead` requests, polls `sceCdSync(1)`, and invalidates completed cache ranges. Available textures can use the verified prefix while a later chunk drains. Misses fall back to the existing per-texture path.

The comparison used the same 001.56 disc, PCSX2 save state and fixed camera route at 640×448 480i, FX Lite. Sound output was null. One intended sync trial missed the button chord and is the no-prefetch control. Two actual sync runs and two async runs reached the full zone before the doorway. A separate debugger check compared every async byte against the pack.

| Mode | Longest reader service | Bytes ready at door | Doorway worst | Pool entry worst |
| --- | ---: | ---: | ---: | ---: |
| Sync, two passes | 429–430 ms | 753,664 | 317–334 ms | 567–1,201 ms |
| Async, two passes | 0.682 ms | 753,664 | 334 ms | 567 ms |
| Async, forced early entry | 0.682 ms | 196,608 | 1,001 ms | 634 ms |
| Prefetch off | 0 ms | 0 | 984 ms | 1,602 ms |

Both full async passes logged one packed read in the worst doorway frame and zero in the worst pool-entry frame. The short-lead pass fell back to 16 packed reads at the door and finished staging while the camera was inside. One runtime texture decode remained in the worst pool-entry frame even with async complete. Async timing measures start and poll calls, not the time the disc spent transferring the data. These camera samples do not establish sustained gameplay FPS.

The debugger comparison matched all 753,664 bytes, SHA-256 `f3ecaada0dc21bd0c3867df70359b39c8a5de061b34a605430f02ad7576b0741`. SSAM_001.56 ISO SHA-256 `cae2de775a10107a66b7ff54026e0ef345fb39fdc1729e974379d827a945c611`. The ps2-usbhdl dry-run parser verified the 138,194-sector install plan. Verify physical CD/HDD behavior, audio, and faster controller approaches before enabling this by default.

## Resident pool texture binding 001.57

Completed packed textures now alias immutable texels in the reserved pool zone. Materials keep the backing allocation alive while they reference it. The regular texture staging budget tracks separately allocated copies, while packed entries outside the completed range use the usual path.

The texture pack was byte-identical to 001.56. Two eligible headless PCSX2 replays used 640×448 480i and FX Lite, with the same fixed corridor, door and pool cameras used in the 001.56 comparison. Startup gameplay varied between disc builds. One preliminary repeat was discarded because controller sampling began before the save state had restored the player. Both eligible replays exited cleanly and the inspected pool capture retained the same visible materials.

| Build and mode | Doorway maximum | Pool maximum | Pool reads and fallback decodes |
| --- | ---: | ---: | ---: |
| 001.56, async | 334 ms | 567 ms | 0 reads, 1 decode |
| 001.57, async | 300 ms | 317–334 ms | 0 reads, 0 decodes |

001.56 repeatedly logged Pillar02 loading through the fallback path despite its format being in the pack. It also logged ZIP memory recovery at the same transition. 001.57's two slowest pool frames had zero fallback texture time and 245–253 ms in game update work. The corridor windows still sampled 6–7 FPS. Those readings motivate profiling the game loop and collision path independently. The 001.56 first-use sound loads for Jump, Land and Weapon were 163, 55 and 165 ms. Prewarming them was outside this comparison.

SSAM_001.57 ISO SHA-256 `220f1f7e5ef1b0f1408c4603e4e7129a0681b38ae62258baf1aefebae2623a75`. The ps2-usbhdl host parser verified the 138,198-sector CD plan. Physical PS2, OPL and full-level completion remain pending.

## Static brush projection reuse 001.58

Adapted static-brush projection reuse from the shared engine to PS2. It reuses results across sectors of the same static brush within one clip and invalidates the remembered brush when projections rebuild. Moving-brush collision, sphere and vertex storage, and simulation pacing keep their existing behavior.

The four confirmed headless PCSX2 passes restored the same 001.58 save state, used a fixed corridor camera, and changed the reuse flag in emulator memory. The harness restored health once per pass. Preliminary passes were excluded from the comparison. All four confirmed passes exited cleanly. Full-level behavior and real-hardware timing are pending.

| Mode | Windows | Sampled FPS | Median world clip time per call | Projections |
| --- | ---: | ---: | ---: | ---: |
| Reuse off | 8 | 6–7 | about 0.73 ms | 206,254 built |
| Reuse on | 8 | 6–7 | about 0.73 ms | 201,294 built, 983 reused |

Reuse skipped about 0.49% of attempted projections with no measurable FPS gain in this corridor. The experiment remains on its own branch. Count authoritative ticks, prediction ticks, mover passes, and collision candidates before changing simulation pacing.

Audit v2 items verified in source include the four-QW librw input, the Path 3 finish wait used by the courtyard path, per-draw palette loads on the XGKICK path, runtime texture quantizer allocations, compressed LEVELS.GRO and double accumulators in render profiling. The level archive change targets startup. VU1/GS synchronization and CLUT changes need a real-hardware comparison. The 001.57 zone changes already remove extra texture copies. Rushed-door async reads can still overlap synchronous fallbacks, including other archive consumers. The risk needs a dedicated guard and real PS2/OPL validation.

SSAM_001.58 SHA-256 `b5307d44c22b53c44410095b7e3a6012f74d1f03b7788a66953c5008d94c150c`. The ps2-usbhdl host parser verified all 138,198 sectors.

## Collision audit comparison 001.59

One headless PCSX2 disc and six restores of the same assisted checkpoint in sector 33. The player walked toward the doorway with controller input between the fixed-camera sector 33 and 24 samples. The harness restored health when low. The two collision switches selected independently were plane rejection with a 0.01 world-unit margin and sqrtf at the two discriminant sites. Replays used the order baseline, plane, sqrtf, sqrtf, plane, baseline. The first possibly mixed window at each checkpoint and door entry was excluded from steady-state metrics. Frame steps, input handling, and sync acknowledgements kept their existing behavior.

| Sector | Mode | Windows | Median FPS | Median busy ms | Median clip ms/frame | Median clip us/call | Worst sampled frame |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 33 | Baseline | 18 | 10 | 90 | 14.69 | 834.7 | 210 ms |
| 33 | Plane | 18 | 11 | 80 | 10.56 | 692.4 | 217 ms |
| 33 | sqrtf | 17 | 10 | 90 | 14.69 | 834.7 | 210 ms |
| 24 | Baseline | 12 | 13 | 68 | 9.99 | 464.2 | 264 ms |
| 24 | Plane | 12 | 13 | 71 | 11.26 | 434.9 | 215 ms |
| 24 | sqrtf | 12 | 13 | 69 | 11.36 | 482.0 | 252 ms |

Plane rejection skipped 44.6% of eligible polygon sweep edge and vertex passes in sector 33. Its 28% lower clip time per frame accompanied a 17% reduction per clip call. The player approached the doorway to z = -318.25 in all six runs before the sampling position was applied. The observed doorway-entry hitch still reached 1.25 s, with 15 packed reads and two decodes. Authoritative ticks averaged 1.65–1.80 per frame and prediction processed zero ticks in these windows. Disassembly of the exact collision functions shows that GCC emits the EE sqrt.s instruction for sqrtf while the original path calls sqrt. The default stays with the original collision math. The playable ramp rendered through librw and one opening frame showed two VU1 triangles and 54 sent to EE clipping. The audit's XGKICK branch scheduling patch targets a separate build path.

Headless shutdown passed. SSAM_001.59 SHA-256 `8ee49789bad079b98cf760935d41d78a735f301a3af7403cf152079465a04147`. ps2-usbhdl accepted the 138,199-sector CD install plan. Physical PS2 timing and full-level collision validation are pending.

## Viewmodel texture cache comparison 001.60

Four restores of the same playable courtyard save in headless PCSX2, in clear, retain, retain, clear order. Each replay used left shoulder button inputs to alternate between Colt and knife twice. The timer spans viewmodel projection, including texture setup before drawing, with identical instrumentation for both modes. The retain option keeps the existing per-frame 96 KiB staging trim and clears the cache when the material count reaches the existing model cache threshold at a switch.

| Switch | Clears textures | Retains textures |
| --- | ---: | ---: |
| Back to Colt | 245–246 ms, five packed reads | 2.35 ms, zero reads and decodes |
| Repeat switch to knife | 384–385 ms, one packed read and one decode | 2.16 ms, zero reads and decodes |
| First switch to knife | 453–455 ms | 340–341 ms, one decode |

The retained set reached six materials. A capture after the repeat switches shows the Colt still rendering. Startup and shutdown passed. This measures the timed viewmodel work in PCSX2. Frame pacing and cache pressure with the full arsenal on hardware are pending.

A separate controller-only ramp smoke test restarted from the same courtyard save with plane rejection off and on and weapon retention off. Both runs walked from z = -143.50 up the opening ramp, reached floor height y = 32.00 at z near -224, then reached z near -239 with 90 health. The log submitted 822 triangles for enemy 2272 at 36 m in both runs. Enemy visibility throughout the level remains unverified.

SSAM_001.60 SHA-256 `da3ea7825d6aed39207f6095d3d09be9c7abb3a7d77dc4bcd0a6a32e62b4c407`. ps2-usbhdl accepted the 138,199-sector CD install plan.

## Smooth gameplay audit 001.61–001.62

Reviewed the v5 C++ audit, the companion patch document, and the smooth-gameplay playbook against 001.60. Ran the new switches independently on SSAM_001.61 in PCSX2 Software with FX Lite, 640×448 480i and null host audio. Controller-driven runs covered the opening ramp and early combat, with emulator-assisted checkpoints for repeatable corridor and pool sampling. The first mixed statistics window was excluded from each corridor sample.

| Sector 33 arm | Windows | Median FPS | Median busy ms | Median world-clip ms/frame | Median world-clip us/call | Worst sampled frame |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Baseline | 10 | 7 | 135 | 37.05 | 699.0 | 191 ms |
| Reciprocal and degenerate-motion guard | 11 | 7 | 139 | 38.72 | 704.1 | 207 ms |
| Two ticks per ServerLoop call | 10 | 7 | 135 | 37.05 | 699.0 | 191 ms |
| Polygon plane rejection, 0.01 margin | 11 | 7 | 141 | 32.68 | 642.4 | 202 ms |

The per-call cap encountered zero calls requesting more than two ticks. The baseline processed 2.21 authoritative ticks per rendered frame on average because TimerLoop can invoke ServerLoop several times before a render. Keep stream acknowledgements and timer semantics intact. Reciprocal math gave no steady gain. Plane rejection still saved roughly 4.4 ms per frame of clipping in this heavier checkpoint, with overlapping FPS results. The prefetch bounds check was present in all arms.

The 18 m and 30 m enemy LOD bias took enemy 2272 from 822 to 30 triangles at 36 m in two paired opening passes. Both modes settled at 20 FPS and 46 ms busy with a 59–60 ms worst sample. The overly coarse silhouette is a poor trade for this workload. The 001.60 Colt and knife cache improvement still applies.

The pool comparison used four confirmed restores with the player and both sampling sectors checked. One preliminary replay series contained stale player pointers after shutdown and was excluded. Packed-read serialization waited 14.7–14.9 ms when exercised. With 320 KiB ready at the door, the worst entry frame fell from 768 to 651 ms. With 448 KiB ready, it fell from 701 to 584 ms. Pool timing overlaps across the four runs. This tests the packed texture read path, including the cache writeback and the completed-chunk error check. Other synchronous GRO consumers and physical PS2/OPL still need validation.

The 8-SFX prewarm loaded every file and added about 0.26 s before input on its cold boot. First-room memory recovery released idle PCM. Jump, Land, and Weapon then loaded again during gameplay at 164, 95, and 165 ms. Boot-only prewarming with the current eviction behavior does not address these stutters.

The compressed 001.61 and ZIP_STORED 001.62 discs used the same ELF and byte-identical level payload. Each had two fresh boots. Session start to input-ready measured 38.32–39.18 s compressed and 38.33–39.17 s stored. Both reported 22,357,704 bytes of used heap at session-ready. The stored image added 2,527,232 bytes. ps2-usbhdl parsed 138,200 and 139,434 sectors respectively as CD layouts.

Existing PS2 code already checks the full particle index stored in each four-slot projection cache, retains local brush vector capacity across frames, prunes idle model batches under a 20-cache-entry limit with 14 active batches, and guards DualShock mode setup. The card log path clears on the first open failure and has one registration in runtime startup. The fast sound path uses 22.05 kHz and SetFormat calls in the playable route occur at session start and shutdown. The scene and model Texture caches retain distinct owners and staging budgets. Filename-only texture matching, multiplayer checksum bypass, global precision flags, new voice limits, and DVD placement were outside these headless comparisons.

ISO SHA-256 for SSAM_001.61 `6a7d439b9f5cd5ec277118f698824cd239251174be00a3bb8804677e204c9ae3` and SSAM_001.62 `9ca17bbe858ea13c097ac59f91b92c8fbed576c83ec7eb69b5c2810ffc4c8902`.

## Local server tick budget per rendered frame 001.64

Built on 001.61 with the original 64-byte collision spheres. Weapon texture retention remained enabled for every arm. A separate controller switch check warmed Colt and knife and measured repeat projection at 2.15–2.35 ms with zero packed reads or decodes.

The 001.61 cap applied to each ServerLoop call and never fired. The 001.64 option caps generation of new local actions at two per rendered frame, across all ServerLoop calls. It drops excess whole ticks before creating their network stream blocks, preserving the normal sequence and acknowledgement path. The cap defaults off.

Two replays per arm restored the same assisted sector 33 checkpoint and fixed the camera. The first potentially mixed window was excluded. The three modes used the same CD, PCSX2 Software and FX Lite at 640×448 480i with null host audio.

| Mode | Windows | Median FPS | Worst sampled frame | Median busy | Median movers | Median world clipping | Authoritative ticks per frame |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Original collision and pacing | 14 | 4 | 332 ms | 250 ms | 174.99 ms | 104.99 ms | 3.34 |
| Plane rejection and sqrtf | 14 | 5 | 304 ms | 213.5 ms | 147.18 ms | 83.51 ms | 2.83 |
| Plane rejection, sqrtf and tick cap | 13 | 7 | 203 ms | 140 ms | 72.61 ms | 41.24 ms | 2.05 |

Both combined runs confirmed a live cap. It limited 226 and 229 frames and dropped 286 and 289 ticks in the respective sampled intervals. At the same 14 seconds of host time in unlimited PCSX2, the capped arms advanced 28.25–29.70 seconds of game time and the same collision settings without a cap advanced 40.55–41.30 seconds. This is about 29% less simulation progress. The guest accumulated no prediction ticks in the sampled windows. The capped result is a frame-pacing tradeoff and remains experimental. Disassembly confirms sqrt.s in the selected float branches.

SSAM_001.64 ISO SHA-256 `dead1866122d741ca96fa9e19b3cf4a362894c3421cf37108037f40e8c07b8fe`. The ps2-usbhdl dry run identified a 138,200-sector CD. Physical timing and final-level behavior remain unverified.

Two assisted doorway and pool passes per arm isolated the cap with plane rejection and sqrtf on throughout. The doorway worst frame remained about 1.17–1.19 seconds, with 17 packed reads and about 0.78 s in the room phase in all four passes. The cap dropped 130 and 121 ticks in the two enabled doorway and pool passes. Each replay reached the pool camera and shut down cleanly.

## Prioritize sector 24 in the async pool zone 001.66

The 001.65 exact packed-read trace found that all 15 first-frame sector 24 pack requests were already covered once the existing zone had finished loading. This ruled out a separate synchronous prewarm cache for that case. The 001.66 experiment gives those existing sector 24 assets first access to the async reader. It reuses the same zone buffer and exact filename and PSM checks. A chunk is available only after CDVD reports success and its cache range is invalidated. Textures that straddle chunks wait for all of their chunks. The packed-read serialization guard was enabled in both arms.

The test used PCSX2 Software at 640×448 with FX Lite and null host audio. It restored the same corridor checkpoint for each pass, used the same disc and kept the tick cap off. The selected one-based 64 KiB chunk order for this pack was `6, 8, 11, 10, 5, 9, 1, 7, 2, 3, 4, 12`. The harness supplied this order. The experimental priority flag defaults off.

| Rushed doorway with async active | Bytes ready at door | Packed reads on worst doorway frame | Room preparation | Worst doorway frame |
| --- | ---: | ---: | ---: | ---: |
| Sequential 1 | 327,680 | 13 | 588 ms | 768 ms |
| Doorway priority 1 | 327,680 | 3 | 303 ms | 667 ms |
| Doorway priority 2 | 327,680 | 3 | 303 ms | 667 ms |
| Sequential 2 | 327,680 | 10 | 590 ms | 868 ms |

An initial fixed-duration sequential replay missed the async toggle and was excluded. The confirmed replays waited for the enable marker and a measured zone-read threshold. With the full 736 KiB ready, both orders produced zero doorway packed reads and about 9 ms in room preparation. Their total doorway maxima were 367 and 434 ms, and both approach samples had a 6 FPS median. Longest async service in the matched rushed runs was 316 us in the priority runs and 450–454 us in the sequential runs. No idle PCM releases were logged in those four passes. Each reached the pool and shut down cleanly.

A separate priority run compared all 753,664 bytes of the completed EE zone against the pack. Both SHA-256 values were `f3ecaada0dc21bd0c3867df70359b39c8a5de061b34a605430f02ad7576b0741`. Physical PS2/OPL remains pending. Out-of-order reads can incur different seek costs on physical discs.

SSAM_001.66 ISO SHA-256 `73044e9057b8d9559adbd6dccc52d1c311fe445fef616b1343f1757c3adc2196`. The ps2-usbhdl dry run identified a 138,200-sector CD.

## Earlier sector 33 prefetch 001.67

Reviewed the revised doorway guide against the current TEX1 v2 pack and trace. Entry 113 is TallColumn02 in CT16 at relative offset 3,319,808, outside the original 753,664-byte zone. ColumnArtwork01 spans chunks 7 and 8. Doors03 uses chunk 1. Existing completions use the chunk mask and check the CDVD error before publishing data. The experiment keeps exact PSM matching, shared zone ownership, the packed-read guard, weapon caching, and the original sphere layout. The tick cap stays off.

SSAM_001.67 adds an opt-in automatic async arm on the first eligible sector 33 frame. It records elapsed EE time from the first prefetch issue to the doorway. The existing manual control remains available. Replays used PCSX2 Software and FX Lite with null host audio and the same fixed corridor checkpoint for the 001.67 comparisons.

| Arm | Valid passes | Bytes ready at the door | Packed reads on the first sector 24 frame | Largest doorway frame | Door phase serialized wait |
| --- | ---: | ---: | ---: | ---: | ---: |
| Late, original priority | 2 | 327,680 | 3 | 367–551 ms | 57–127 ms |
| Late, Doors03 chunk first | 3 | 327,680 | 4 | 417–450 ms | 56–58 ms |
| Early, either priority order | 3 | 753,664 | 1 | 267–317 ms | None observed |

The first late-original attempt used sequential chunk order after restoring a state and was excluded. Only runs with the expected queued order are included. Early runs recorded 42 zone hits and around 7.3–8.3 seconds of EE-timer lead versus 0.8–1.1 seconds with late arming. The remaining first-frame disk read was TallColumn02. The first corridor sample dropped from 7 to 6 FPS and its worst frame rose from 181 to 264 ms in the early arms. The lower total doorway frames accompanied some extra approach work. The Doors03-first ordering traded away one packed hit under the 320 KiB budget and had overlapping doorway times with the original order.

SSAM_001.67 SHA-256 `78f4798527bc96fd7560cf2abad7a733e49b20eef7b06d372b33ce213c6ea5c7`. The ps2-usbhdl dry run identified a 138,201-sector CD. Physical PS2 and OPL timing are pending.

### TallColumn02 in the existing zone 001.68

Repacked the private fixture with the existing 16 KiB CT16 TallColumn02 at the tail of the contiguous zone. The original zone had no trailing padding. The new zone is 770,048 bytes and still spans 12 async chunks. All 120 texture records and their payload bytes verified against the original pack, ignoring entry order and file offsets. 001.68 and 001.67 use a byte-identical ELF.

Two headless early-arm passes with the new fixture reached the doorway with all 770,048 bytes ready. Both logged TallColumn02 as a zone hit and recorded zero first-frame packed reads. Neither recorded a serialized doorway wait or idle PCM release. The largest doorway frame was about 184 ms in both passes, and the approach's worst sampled frame was 254 ms at a 7 FPS median. The 001.67 original-pack early passes used their own restored checkpoint. They ran at 267–317 ms worst doorway time with one first-frame packed read. The separate boots give direct evidence for removing the read and only an indicative frame-time comparison. Both builds reached the pool and shut down cleanly.

SSAM_001.68 SHA-256 `b8824b6ea09eac76be7d62b11f350fc00a7d8758a4dfc8c152688f13b171ee38`. The ps2-usbhdl dry run identified a 138,201-sector CD. The fixture stays on the Ubuntu VM. Physical PS2 and OPL timing remain pending.

## Sector 9 to 33 exact entry profile and prewarm 001.69

The controller replay saved inside sector 9 before the first sector 33 entry. Each run held the same approach camera, then used the controller for the crossing. The new trace times each packed read and source decode on the first rendered entry frame. The discovery replay logged 22 different packed entries and one decode. The packed operations accounted for about 1.01 s. Pillar07 took 376 ms. The most expensive packed reads were Pillar03 at 108 ms, WallFrame01 at 108 ms, and ColumnArtwork01 at 59 ms.

| Same-disc comparison | First entry frame | Packed reads on entry | Source decodes on entry |
| --- | ---: | ---: | ---: |
| Original 1 | 1,552 ms | 22 | 1 |
| Stage 1 | 751 ms | 3 | 1 |
| Stage 2 | 751 ms | 3 | 1 |
| Original 2 | 1,585 ms | 22 | 1 |

Staging read one manifest entry per sector 9 frame with a 512 KiB cap and consumed by exact pack ID. The retained peak was 522,752 bytes. Both staged runs used 19 staged entries in the entry frame. Pillar03, Pillar03Horizontal and ColumnArtwork01 were requested again after the staging entries had been consumed earlier. Pillar07 still decoded. The staged reads took 1.18 seconds in total, with a 115 ms maximum single read. Sector 9 sampling during the controlled hold recorded 204–309 ms worst windows with staging versus 201 ms in the two controls. The test shifted substantial read work earlier and reduced the size of the transition spike. It did not demonstrate an increase in sustained FPS.

SSAM_001.69 SHA-256 `84eb6c07d2f589b714565f494394b3874ec6f10fafcd652d8f1a91adbb5013fe` used the 001.68 fixture. The ps2-usbhdl dry run identified a 138,202-sector CD.

### Retain staged entries and preconvert Pillar07 001.70

The retained experiment holds staged payloads through the entry frame with shared ownership, including textures used earlier in sector 9. The 001.70 private fixture adds CT16 and CT32 versions of Pillar07 through the existing offline converter. It preserves all 120 original packed entries and the 770,048-byte pool zone and offsets. The route requested the new CT16 entry. Its unstaged read took about 45 ms, compared with the previous 374–376 ms source decode.

| Same-disc natural crossing | First entry frame | Room phase | Packed reads | Source decodes |
| --- | ---: | ---: | ---: | ---: |
| Retained control 1 | 1,201 ms | 1,044 ms | 23 | 0 |
| Retained staging 1 | 200 ms | 62 ms | 0 | 0 |
| Retained staging 2 | 184 ms | 63 ms | 0 | 0 |
| Retained control repeat | 1,151 ms | 1,044 ms | 23 | 0 |

A preliminary control entered by assisted camera repositioning after the controller failed to cross and was excluded. The matched tests held a checkpoint camera in sector 9 before the controller crossing. The harness restored health when needed. The staged payload peak was 555,520 B and both runs used all 23 of those entries. The sector 9 hold worst frame rose from 115 ms in the controls to 349–384 ms with staging, with median FPS 10–10.5 versus 11–11.5. Staging took 1.22 seconds in total. This path distributes the cost across the approach and leaves a much smaller entry spike. The staging switch defaults off and physical PS2/OPL timing remains pending.

SSAM_001.70 SHA-256 `bf1caf419a9edab4bb8b6392c7f14e06bd037fc400c7407ff3e1c06ab75e6a37`. The ps2-usbhdl dry run identified a 138,251-sector CD.

## Sector 33 hardware test 001.71

Sector 9 automatically stages the 23 entries from the 001.70 replay manifest, totaling 555,520 bytes. The disc uses the same ROOMTEX.PAK as 001.70. The FPS and MAX HUD, weapon texture retention, and original 64-byte collision spheres are active. The local server tick cap defaults off. The earlier pool zone experiment remains opt-in. Compare approach and doorway frame times on both a normal and fast pass. The reads still run synchronously, one per eligible frame.

The ps2-usbhdl dry run identified `SSAM_001.71` as a 138,251-sector single-layer CD with disc type `0x12`. SHA-256 `49702648858ca3c969400d4dfe39dde0029e433c2a297f16917d317aa79245e1`.

The exact disc booted into playable Hatshepsut and exited cleanly in headless PCSX2. The scripted route held the camera in sector 9 and the disc staged all 23 textures with its built-in settings. The first sector 33 frame took 250 ms with one packed read and no source decodes. The approach profiler recorded a 751 ms maximum on this route. Console and HDD performance remain to be measured.

Console photos show the opening courtyard and ramp intact, followed by rainbow blocks on world surfaces and enemy meshes while the HUD and Colt stay legible. The photos include an affected 640×448 480p view at 24 FPS / 142 ms MAX and an affected 480i view at 15 FPS / 77 ms MAX. The scene and camera differ, so these are individual readings. The first affected sector and cause are unconfirmed. Compare with staging disabled on the identical fixture before tying this to the new default.

## USB trace logging 001.72

For an internal-HDD OPL boot, plug in a FAT32 drive and hold Square at the startup video screen. Square selects USB trace and the standard video mode. Square with R1 selects 480p. Square with L1 selects half-resolution interlaced. X or the startup timeout uses the original memory-card workflow. The game sees a disc boot path for both HDD and USB OPL launches, so it only tries to load USB drivers when the operator selects Square. Use an internal HDD boot with OPL USB games and USB peripherals disabled for this test.

The ELF embeds the PS2SDK iomanX, fileXio, USBD, BDM, FatFs and USB mass-storage modules. USB write batches append only the pending trace data and close the FatFs file. The first open of a new run replaces the previous USB trace. Stats, sector transitions and other diagnostic checkpoints flush after the frame. If either USB startup or a later write fails, the logger writes the usual recent RAM snapshot to the memory card. USB I/O is synchronous, so use the card mode when measuring frame pacing without USB logging overhead.

The ps2-usbhdl dry run identified `SSAM_001.72` as a 138,309-sector single-layer CD. SHA-256 `41761d25c3891d6fc1b274b2dc22ad44564e675e655b2330a0e719fab961282f`.

Headless PCSX2 tests of this ISO read back the FAT32 file and verified sector and STATS lines before shutdown, then verified RUNTIME PASS after exit. With the USB device absent, the memory card received the fallback trace. Physical HDD/OPL testing is pending.

## Texture and game-loop diagnostics 001.73

The Square startup option enables diagnostics and keeps the 001.72 USB transport and memory-card fallback. The renderer records queued texture uploads on first placement or when placement, format, or payload source changes, with failed binds also traced. The record includes render-frame sequence and sector, packed/zone/warm or decoded/procedural source, pixel and CLUT formats, size, TBW, TBP/CBP in 256-byte units, and EE texel and palette pointers. These are submission records. They do not read back GS data. USB writes remain batched at frame boundaries and can add overhead.

GameMainLoop frames of at least 100 ms print elapsed time and the previous presented sector. The network time includes receive, game-stream and prediction phases. The authoritative tick breakdown covers actions, timers, movers, world tick/events, sync and the tick script. the separate total mover and clip measurements are durations measured inside the broader game-loop window. Top event and mover IDs identify the longest individual event dispatch and DoMoving call, respectively. Nested timings should not be added together.

The ps2-usbhdl dry run identified `SSAM_001.73` as a 138,312-sector single-layer CD. SHA-256 `cadc598d959fae42da3704917a479e7255a6d217e77f7ae4508ad7e0231f40ab`.

The final disc booted headless in PCSX2. Both new tags were read from the virtual FAT32 file before exit at the normal 100 ms threshold, and RUNTIME PASS was saved after exit. One sector 54 frame spent approximately 1.49 s in entity timer handling, alongside first-use rain and wind PCM loads. Physical console timing and the rainbow-corruption diagnosis remain pending.

## Renderer and exit diagnostics 001.74

The Square option keeps the 001.73 bind and game-loop diagnostics. `TEX POP` records observed reuploads, budget or decode failures that skip particle draws, failed GS binds, and a later successful bind after a recorded skip. Reupload records alone do not establish when an eviction happened. Procedural animation refreshes are excluded from the reupload tag.

`LIGHT STATE` samples submitted brush batches at sector changes and FX toggles. It includes authored sector ambient, non-default static tint, shade layers, shadow blend, near-black modulation, and the number of authored sky flare sources. The PS2 brush path uses color modulation and does not bind a separate lightmap. No stand-in values are used for dynamic light counts. Pool misses during doorway/pool capture show pack variant or zone readiness, the offset and length of the zone, and the actual chunk mask. The session summary indicates whether pool prefetch was requested.

Texture downscales report the EE allocation failure and free-heap and top-of-heap bytes. Those figures are distinct from GS VRAM. The USB logger batches gameplay records and immediately saves each EXIT marker before its cleanup step. The kit does not report total free GS VRAM through the existing bind path.

The ps2-usbhdl dry run identified `SSAM_001.74` as a 138,315-sector single-layer CD. SHA-256 `ac9b9df4593f937c0c40236d688b3af3ea6840554cdd91e0ed282ad2700c4914`.

An exact-disc headless PCSX2 replay used an assisted camera at the doorway and pool. The FAT32 log contained eight lighting records, 23 pool misses, EE allocation warnings with heap context, and nine shutdown markers followed by RUNTIME PASS. The sector 21 sample found near-black modulation in 132 of 216 submitted brush batches. No texture-skip or reupload event occurred in this replay. Physical testing is pending.

A separate headless run verified the FX FULL lighting snapshot and final PASS in the FAT32 file. PCSX2 reported an OHCI DMA error after control returned to the BIOS in that run. The file remained readable and contained the completed shutdown trace.

## Batched USB diagnostics 001.75

Square still uses the embedded PS2SDK USB path and memory-card fallback. Gameplay records wait for a rendered frame boundary at least 1.5 seconds after the previous USB commit. Intro frames without a player also service the same timer. Mode changes and periodic card snapshots leave the USB schedule intact. Startup, each exit checkpoint, and the final PASS or FAIL still force a write. An interrupted run can lose the pending batch. The bounded buffer counts any unsaved bytes lost to overflow.

`USB WRITE` measures the previous gameplay write's open, append and close in microseconds, along with the interval since the preceding commit. It goes into the next batch and does not schedule I/O of its own. Repeat bind records use a bounded recent-placement cache. The first reupload per texture and sector visit is detailed. Game-loop samples start at 200 ms with a 30-rendered-frame cooldown, except for a new record at least 25 ms above the previously logged maximum. `TRACE COUNTS` summarizes suppressed hitches and reuploads at the next stats report or shutdown. This changes trace behavior only, without changing assets, lighting, or simulation settings.

The ps2-usbhdl dry run identified `SSAM_001.75` as a 138,316-sector single-layer CD. SHA-256 `4d551e7ff97483f5953fa750a2742c1056c0c9706c2a10eaa822e9376122a2e1`.

Both exact ISOs booted in headless PCSX2 and used the same scripted approach and assisted camera in sector 21. Both FAT32 logs saved all nine EXIT checkpoints and final PASS. 001.75 recorded 13 sector 21 writes, all spaced at least 1.517 seconds after the previous commit, and no unsaved buffer loss. The sector 21 write took 30.1 ms median and 50.6 ms maximum in emulated time. Across the full run, 001.74 emitted 20 game-hitch records and 001.75 emitted four. This route did not produce a nonzero suppression rollup.

Sector 21 median sampled FPS was 27 on 001.74 and 13 on 001.75, with worst sampled frames of 64 and 277 ms. The two runs differed in combat damage and game/audio load despite the shared camera. The comparison confirms the USB cadence, but it does not isolate the effect on frame pacing. Repeat on the physical PS2 with the same route, video/FX settings and early combat behavior.

## Entity and texture-source diagnostics 001.76

The 001.75 batching, hitch cooldown, texture placement deduplication, and immediate exit saves remain in use. `ENTITY ID` logs the class and authored name of the watched entity 2400 on arrival in sector 21 and the live top event and mover IDs from slow game-loop frames. The trace deduplicates IDs within the sector visit. It records an absent or deleted entity as not live at sampling time.

`TEX BIND` records the EE texel and CLUT pointers immediately before gsKit binds, along with pre/post GS addresses in 256-byte units. `TEX SOURCE` distinguishes resident binds without an EE copy, queued binds with a null texel pointer, and indexed binds without a CLUT. The gsKit return value can indicate texels or CLUT queued and does not certify DMA completion or GS memory contents.

The ps2-usbhdl dry run identified `SSAM_001.76` as a 138,318-sector single-layer CD. SHA-256 `3d669ea96bed99716d561ef96c35cce929347a35520f5ed7bc5dceb775366576`.

The exact disc booted headless and wrote both probes to the FAT32 file before exit, followed by all shutdown checkpoints and RUNTIME PASS. Entity 2400 was not live in the assisted-camera sector 21 run. A slow event did identify 613 as MusicHolder. Hand.tex and other null-EE-source binds used resident GS allocations with no upload queued. The test produced no queued-null-source or missing-CLUT records. Physical behavior remains unverified.

## Evicted texture recovery 001.77

The 001.76 hardware USB trace ends during sector 17 around render frame 849, with no shutdown marker. It contains 66 queued-null-texel records and ten missing-CLUT records. Two queued-null records at render frame 845 involve Frame0004.tex and Storm3.tex. This establishes an invalid upload path. The buffered trace cannot locate the exact instruction that froze the console. Gameplay USB writes were still substantial, with a 174 ms maximum in the preserved log.

The stock gsKit allocator drops the texture owner when evicting its block while retaining the old addresses on the texture object. The port now checks the pinned gsKit block list before binding a texture whose EE source was trimmed. It permits resident binds, invalidates stale GS addresses, and reloads nonresident texels and CLUT through the existing decoder and pack loader. A missing upload source fails before queue submission. This uses the installed gsKit private block layout, version 8ef73d0 on the build VM. [gsKit allocator and bind implementation](https://github.com/ps2dev/gsKit/blob/8ef73d05f022d14b3ded7c70cba670fe333ed61a/ee/gs/src/gsTexManager.c)

The ps2-usbhdl dry run identified `SSAM_001.77` as a 138,318-sector single-layer CD. SHA-256 `89bb2d4479df39765fd8da6803ddc8f3ba393205ffd45cb640cbc2fd55392f73`.

The exact 001.77 disc passed a headless PCSX2 eviction test with 416 KiB of free GS memory reserved in the emulator. The assisted route reached the recorded sector 17 position and produced 16 recovery records and 141 logged queued binds. All queued binds had texel sources, indexed queued binds had CLUT sources, and the FAT32 log ended with RUNTIME PASS. The imposed pressure and geometry traversal do not establish physical frame pacing or identify the hardware freeze instruction.

## Slim USB diagnostics 001.78

Square enables the slim trace. Triangle + Square enables the detailed 001.77 trace. Slim mode suppresses healthy bind and resident-source records and counts recovered textures in the stats summaries. It retains abnormal texture and allocation records, coarse FPS, lighting snapshots, and 250 ms game hitches with the existing cooldown. Top event or mover identity records normally require 50 ms in the slim trace. The ID 2400 watch remains available.

Slim mode batches USB traffic every two seconds when records are pending. It saves a breadcrumb before the first sector 17 and first sector 33 rendering transition, and flushes immediately before each shutdown step. Detailed mode retains the 1.5-second interval. USB timing lines identify interval writes and breadcrumb writes. The 001.77 texture recovery and the established USB/card transport carry forward.

The ELF was built from an empty build directory. The user-owned fixture was staged as fresh regular files and checked against the validated 001.70 inputs. The rain audio path was kept for a separate performance experiment.

Extracted ISO members matched the staged game, music and script archives, texture pack, level, audio driver, world selector, license and freshly built ELF. The ps2-usbhdl dry run identified `SSAM_001.78` as a 138,319-sector single-layer CD. SHA-256 `3d2087be5492b487c4f656c33e904939d9d64b9f947d89a78b2b551e63f2b3ba`.

Headless PCSX2 booted this exact ISO in both trace modes. The slim run used an assisted sector 17 and 33 route under GS memory pressure. Its FAT32 log recorded both entry breadcrumbs and successful shutdown without healthy bind or resident-source messages. The full mode retained those messages. Both runs verified their interval, exit stages, and final PASS in the USB file. Physical performance remains pending.

## Block PCM conversion 001.79

The opening rain is 16-bit stereo at 44,100 Hz and converts to 11,025 Hz on PS2. The 001.78 trace showed the same asset load twice, once during prewarm and again after idle PCM eviction. The new 4:1 block path reduces per-sample input and resampling work, while keeping the same sample rate, cache size, and PCM values. Wind uses the existing 2:1 ratio and provides a timing control. A host harness compiled both the original and revised conversion functions and confirmed byte parity across 16,420 deterministic mono and stereo cases, including partial groups and block boundaries.

The ISO uses fresh copies of the 001.78 staged inputs, verified against their checksums. The ps2-usbhdl dry run found 138,319 sectors. SHA-256 `de50b851fceb8ffa19ffa5ba75329a5428c27e048bea4894817af5b7237303b2`.

One paired headless PCSX2 opening replay used the exact 001.78 and 001.79 ISOs with the same staged data and full trace mode. Initial rain prewarm took 1,006 ms on 001.78 and 382 ms on 001.79. Both runs released idle PCM during the opening. The gameplay rain reload took 987 ms on 001.78 and 382 ms on 001.79, a 61% reduction. Wind still took 502 ms on its 001.79 gameplay load. The worst logged opening game-loop spike remained around 1.1 seconds on both runs, with different events and memory recovery paths. This isolates the rain conversion improvement without establishing a whole-frame speedup. Both USB logs recorded a clean shutdown. Physical PS2 timing remains unverified.

## Controller response 001.80

The PS2 defaults place primary fire on R2 and reload on R1. Cross, Circle, Square, Triangle and L1/L2 retain their existing gameplay actions. Start exits the playable test, and D-pad diagnostics stay available. Existing control files can supply their own mappings.

Both sticks use a 14% deadzone with a blend of linear and quadratic response outside it. The playable loop samples the pad before the timer handlers, even on frames without a tick. The next authoritative scan uses the current axes and consumes sampled gameplay presses. A host replay with the actual pad backend and stubbed libpad verified a press released between scans, held and released buttons, the diagnostic button boundary, disconnect cancellation, and the full analog range.

001.80 carries the 001.77 texture residency check, 001.78 slim USB profile and 001.79 block PCM conversion. The release uses fresh copies of the checksum-verified 001.78 fixture. The ps2-usbhdl dry run identifies `SSAM_001.80` as a 138,319-sector single-layer CD. SHA-256 `d76bed25021a7c89c5d2e4bd3eceff2ebf145c3b86de74440e0e01268a40d26c`.

Headless PCSX2 booted the packaged ISO and verified the fire and reload controls on press and release. Left-stick input moved the player and right-stick input changed yaw. In the slim run, the FAT32 trace included gameplay stats and all shutdown checkpoints through `return_to_loader`. PCSX2 console output showed `RUNTIME: PASS`. The run covered the opening courtyard. Stick feel, the sector 17 freeze, and the rainbow textures still need testing on the console.

## Pool lifetime and logging 001.81

The physical 001.80 slim log reached sector 7 after 14 texture allocation downscales. It contained zero queued-null-texel or missing-CLUT records and ended without an exit checkpoint or a fatal line. Its `STATS heap` value measures used heap, and the `heap_top` allocation field measures the free tail of the arena.

The test fixture teleports the player using the engine and invokes entity 1402's actual single-shotgun pickup handler. The original lifetime accepted the pickup without extra allocations. With heap pressure introduced in 64 KiB blocks, it failed inside the pickup handler with `Not enough memory!` while holding 1,114,112 B of test allocations. Free heap at pickup was 823,464 B. Releasing the no-longer-needed pool reservation after the corridor allowed the pickup and first-person weapon switch from 2 to 4 with 1,400,000 B held and 1,273,864 B free at pickup. That replay fired the weapon and shut down. The original physical allocator state was unavailable, and the exact allocation site within the pickup handler remains unknown. The test inputs and allocator do not ship in the ISO.

Separate headless runs used the same assisted corridor route. The prefetch run had all 770,048 B ready at the door. Of the 17 logged `DOOR PACK` loads, the control read 17 from disc and the prefetch run served all 17 from the zone. The worst frame in the doorway section was 1,384 ms in the control and 466 ms with prefetch. The prefetch run still logged two packed reads and one decode in that frame. Hardware timing remains to be measured.

In the USB-only run prefetch stayed off. Interval writes fell from 13 to 5 and their cumulative EE time fell from 380 ms to 196 ms. The worst single interval write was 60 ms, compared with 48 ms in the control. Both runs persisted the two transition breadcrumbs and the final shutdown checkpoint. The short corridor replay did not exercise enemy draw logging. That trace is restricted to detailed mode in the release. The 48 KiB RAM buffer remains in use. Slim batches every ten seconds, detailed batches every 1.5 seconds, and an engine fatal attempts an immediate log write when diagnostics are active.

The fixture was copied fresh and verified against the 001.78 checksums. ps2-usbhdl dry run accepted `SSAM_001.81` as a 138,319-sector single-layer CD. SHA-256 `8580e53334f6b0cb7df77b411967f96c8d1caaa570850fd92c1ff5e82f34aaf0`.

The exact release ISO booted headless with the slim trace, accepted movement and fire, and wrote gameplay stats plus `return_to_loader` to FAT32. Two steady-state interval writes were about ten simulated seconds apart. The guest console reported `RUNTIME: PASS`. The sector 7 and corridor comparisons used instrumented builds.

## Pickup and temple lighting 001.82

The physical 001.81 run (USB hash prefix 32cee9ac) freed 0 bytes before sector 36 and reported a fatal allocation failure in sector 7. No switch to 4 was logged. The allocation size and caller were absent. The remaining free heap and its tail are different measurements.

### Memory-only 001.82A

Disc `SSAM_001.82`, code `1845d50798`, 138,316 sectors. SHA-256 `3c9fab9f69d79cdba212a5caca2c065dd67a6a48de660350090af8fac83fc48e`. The hardware ISO booted, rendered the first-person model, saved a slim trace with the expected revision, and reached return_to_loader in PCSX2. Source builds now refresh the version and git revision independently of the timestamp in runtime_probe.cpp. The EE runtime records failed ordinary scalar and array new requests and return addresses for matching with the build symbols.

The packed disc range is transient. Materials own aligned copies of ready texels and palettes. Approach warmup is capped at 256 KiB. Each consumed buffer moves into normal DMA-safe texture eviction, and the rest is cleared at the end of the approach. Startup obtains both shotgun component sets through the engine, adding 631,744 bytes in the test, and warms three sound buffers in the reclaimable PCM cache. An idle sample can still reload during firing. The longer route logged 185 ms to reload the single-shotgun firing sample.

With async prefetch and 1,179,648 bytes held in 8 KiB blocks, the old renderer reclaimed 0 bytes, had 294,264 free at pickup and downscaled the handle to 64x64. The patched renderer reclaimed 770,064 bytes, had 589,816 free at pickup and logged no handle reduction. Both switched from 2 to 4 and reached runtime PASS. The patched heap tail at pickup was 8,456 bytes. The freed zone was an interior block. No minimum heap tail or absence of new allocations is established. A longer assisted replay with 819,200 bytes held had 1,156,088 free at pickup, switched to 4, fired and exited. Teleports, pressure allocations and scripted pickup of entity 1402 are test-only. The control did not reproduce the exact hardware fatal. Some emulator runs including the control reported OHCI DMA errors during IOP reset after runtime PASS. Console testing is pending.

### Lighting comparison

FX Lite applies a minimum of 64 per RGB channel after shadow and tint modulation in the base world brush pass in nine Hatshepsut interiors with zero authored ambient. The path uses no extra lightmap pass. Background, translucent layers, additive effects and view models keep their prior modulation. FX Full leaves the floor off.

The first lighting replay was discarded after the player died and restarted. The repeat used a test-only floor switch with the engine's invulnerability and invisibility controls in PCSX2, leaving memory changes fixed. FX Lite reported floor=64 in sectors 21, 17, 13, 9, 33, 53, 36, 39 and 7. Sector 24 kept floor=0. At a fixed sector 33 camera, dark batches went from 145 of 216 to 0 of 216. Median sampled FPS was 6 in both modes (5 off, 4 on). At the sector 7 entry, dark batches went from 14 of 138 to 0 of 138. Median FPS was 10 in both modes (5 samples each). These short emulator samples cannot predict physical performance.

The repeat held 819,200 extra bytes, reclaimed 770,064 bytes and had 923,000 free with a 2,024-byte heap tail at the pickup. It switched to 4, fired and reached return_to_loader without a logged texture downscale. The firing sound reloaded in 228 ms. PCSX2 reported an OHCI DMA error after runtime PASS during reset. Confirm the actual return on console.

### Combined hardware image

Disc `SSAM_001.82`, code `bbefaa7f96`, branch `ps2-hatshepsut-001.82`. SHA-256 `8503448e9dc4c30c1177de17167158d70c429e57ca830de192be2df365b34862`. The installer host check verified 138,316 sectors. The exact ISO booted, rendered the first-person model, received movement and R2 input, and wrote the expected build header and return_to_loader checkpoint. The assisted route used a separate test executable. Both hardware images use the same OPL partition ID. Install one at a time and preserve the USB trace between runs.

## Memory and doorway texture pool 001.83

Use disc `SSAM_001.83`, code `2ebafdbcd8` on `ps2-hatshepsut-001.83`. The release contains 138,342 sectors. SHA-256 is `e2b8700d810c619f205551633818af905f2fa3b2b938318f85d0e97ce3fa23c3`. The earlier local image at `998fe85d4d` (SHA-256 `56d3545c20577a1ad9176470c36379af6ff33685475f5e153660407cc29042f0`) was superseded during pack validation. Its armor entry lacked GS page padding.

### Changes and reproduction

The 001.82A physical failure at caller 0x1b351c was the quantizer's 65,536-byte array allocation. Commit `8731979` moved the serialized conversion to 128 KiB of reusable static storage. Indexed conversion now writes directly into the retained allocation. CT16, CT32 and indexed packed sources can shrink under fragmentation without reopening the compressed archive. Failed engine and zip allocations may release idle audio and optional staging.

The memory-only PCSX2 checks preceded renderer optimization. All three separate assisted runs held 720,896 extra bytes, passed 54 to 21, reached sector 7, switched from 2 to 4, fired and returned to the loader. The forced fallback used 81 palette conversions. The two unmodified packs lost the full preload area and read 17 doorway entries from disc each.

The optimized implementation loads 64 KiB pages in priority order, drains pending reads before reclaiming pages and releases the tail first. The first eight pages hold the common doorway textures. Material eviction uses the original oldest-first policy without a temporary vector or sort. The UV label now reports the world setting, initially ±1920. The separate courtyard ramp cache retains its 1024 limit. gsKit still controls GS residency. Hard pinning, speculative cutscene uploads and fire DMA changes remain untested and disabled. USB writes were already incremental.

Reproduce the pack from the owner's 001.82 fixture. Replace ROOMTEX.PAK in a separate copy of that fixture with the new output before building the ISO.

```sh
python3 ps2/pack-room-textures.py "$OLD/ROOMTEX.PAK" "$OUT/ROOMTEX.PAK" --hatshepsut-door --gro "$OLD/1_00c.gro"
python3 ps2/tests/test_room_pack.py
g++ -std=c++17 -O2 ps2/tests/quantize.cpp -o /tmp/ssps2-quantize && /tmp/ssps2-quantize
```

Pack SHA-256 is `a6b0f57e76f853345747958080986ca7b2f46f6f8040450c381da12a70d6b330`. The original 122 table indices, metadata and payloads matched. Five static variants were added. All 127 texture sizes and palettes matched gsKit. The zone holds 34 entries in 753,664 bytes, down from 770,048. Host checks covered 384 palette conversions, 390 packed reductions and 180 simulated page trimming and read error scenarios.

### Release checks

The VM release directory is `~/codex-work/ssam-librw-experiment/courtyard-build/overnight/release-001.83/release`. The host installer verified every sector in a dry run. The clean image contains the stripped release ELF and no assisted test symbols. Assisted PCSX2 tests use teleportation, god mode, invisibility and a scripted pickup event. Their dirty build headers identify instrumented executables. They cannot establish physical frame rates or validate the natural pickup trigger.

The exact image booted in PCSX2, rendered first person, received movement and fire input and saved the expected USB header and return_to_loader. Four textures downscaled in the opening area. The corrected pack was byte-identical in the assisted and release images.

| Assisted route | Free EE bytes at pickup | Sector 24 RAM / disc reads | Pool misses | Packed reductions |
| --- | ---: | ---: | ---: | ---: |
| Default | 1,855,992 | 17 / 0 | 10 | 5 |
| 001.82A FX and UV sequence plus 720,896 bytes held | 1,248,344 | 17 / 0 | 10 | 4 |

Both routes crossed 54 to 21, reached 7, equipped and fired the shotgun, and exited cleanly. Both kept 524,288 bytes for the doorway. All ten misses per route were outside the retained zone. No missing source or CLUT errors appeared. An additional forced-miss run before the armor padding correction exercised 81 conversions. Physical acceptance remains open.
