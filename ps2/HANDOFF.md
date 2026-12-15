# Serious Sam PS2 handoff

This is the shared handoff for every agent working on the port (Claude Code, Codex, or anyone else). Read it before starting. Update it before you stop: change **Current state** and **Next steps**, then add a line to **Log**. Keep it short and factual; put long research in [docs/](docs/).

Work on the [ps2-engine-bringup branch](https://github.com/sg2anubis/SeriousSamClassicps2/tree/ps2-engine-bringup) of sg2anubis/SeriousSamClassicps2. [PORT_PLAN.md](PORT_PLAN.md) describes the original milestones.

## Rules

- Keep the Dreamcast repository (remote `dreamcast`) read-only.
- Never commit game data, ISOs, BIOS dumps, or the owner's manuals, samples and SDK archives. ISOs go in `ps2/out/`, which is ignored. Those files stay in the owner's storage.
- PCSX2 hides this bug and does not report real performance. A real PS2 is the acceptance test. Record the disc ID, commit, and ISO SHA-256 for every hardware build.
- One hypothesis per hardware build, or a runtime switch that tests several on one disc, as in .14.
- Commit as the existing author (`sg2anubis`); don't change global git config.

## Current state (2026-12-14)

**001.91A graphics guards.** Disc SSAM_002.91 on ps2-hatshepsut-001.91a, code 237cb82e36, ISO SHA-256 42445d62f504d938b3633fab82b10faef58f3aed145fc48f6633c752adb94a25. [Controls and verification](docs/GUARD_001_91A.md). 001.91 VU1 froze on hardware in torch combat. The last saved sector was 21. EE reached 30. Precise cause unknown.

**001.91 VU1 room projection comparison.** Disc SSAM_001.91 on ps2-hatshepsut-001.91, code ef80a81119, ISO SHA-256 2ab877daaf4f375e80985b071ca6a1e41788dc03a0670fbfd13fb1995ce00328. [Controls, build flags and verification](docs/ROOM_001_91.md). 001.90B console run logged no allocation failures but 96% fragmentation at death.

**001.90B room mesh allocation.** Disc SSAM_003.90 on ps2-hatshepsut-001.90b, code f1edcbc188, ISO SHA-256 d6cc2dd2560efbd3acaccdb4ae9b1e93b42528cb5a6e8f6bc54d7602923e9df8. Geometry uses a reusable 256-job buffer to reserve mesh vertices per surface. ALLOC FAIL retains the first eight failures per interval with EE return addresses. Resolve ra and nonzero origin against release/symbols at address minus 8 for the MIPS call instruction. Counts include retry attempts.

**001.90A stereo music and heap diagnostics.** Disc SSAM_002.90 on ps2-hatshepsut-001.90a, code c8d2d1a1cc, ISO SHA-256 52c8c51731ed2423e923858439ba459f6d2c500251554b58666a25abccce3fef. [Repack and verification](docs/MUSIC_001_90A.md). Keep the 001.90 fixture and add MUSIC.PAK. USB archives the previous log under RUNnnnnn.TXT before starting a new file.

**001.90 audio comparison.** Disc SSAM_001.90, ps2-hatshepsut-001.90, code d331250bcd, ISO SHA-256 230666c09fd68e3fb915afba937b1af8416ab9576f5527764fcf7a35cc586a15. [Audio, timer investigation and repack](docs/AUDIO_001_90.md). Use the private audsrv module and 31-sound bank with the two 001.89A texture packs.

**001.89A upload comparison.** Disc `SSAM_002.89`, branch `ps2-hatshepsut-001.89a`, code `52a2630c98`, SHA-256 `d209b07205548bbee13e7150d8d4f3ad8dfebeb185a93c623294b3b8edfd1995`. [Tests and repack instructions](docs/UPLOAD_001_89A.md). Use ROOMTEX.PAK from 001.89 and matching ROOMSWZ.PAK. The numeric ID permits side-by-side installs. The modes share audio, pacing, HUD font retention, VRAM pool alignment and async logging.

**001.89 temple and combat.** Disc `SSAM_001.89`, branch `ps2-hatshepsut-001.89`, code `5022f78d70`, SHA-256 `c386e1b3045dfeb031813cbfffdc9a51288754c7b5f79960154abbb16784bf2e`. [Build and test notes](docs/COMBAT_001_89.md). Use the matching 158-entry ROOMTEX.PAK. On 001.88 hardware ASYNC logged 6 us main-thread submissions and no drops. Retain that logger. 001.89 budgets effects, preloads optional PCM, stages cache eviction, repacks the doorway and sector 7, and lights sector 24. Start handoff unchanged.

**001.88 USB logging comparison.** Disc `SSAM_001.88`, branch `ps2-hatshepsut-001.88`, code `d54f73e5e2`, SHA-256 `1ea4fcbdc6feaf2019225690cb8c773ad40f423292ebd3548c6ca2a91c166f09`. [Controls, timings and testing](docs/LOGGER_001_88.md). 001.87 hardware reached sector 7, logged four slowdown saves and reached exec_osd but Start still showed black. The worst final chamber hitch spent 591 ms in room processing. This disc isolates USB scheduling.

**001.87 unified diagnostics.** Disc `SSAM_001.87`, branch `ps2-hatshepsut-001.87`, code `224e825b66`, SHA-256 `1645b3a896d669235a697845fe73f7b68689f7058867d47d17484b99e2b09dfc`. [Test protocol and results](docs/UNIFIED_001_87.md). Square stalled on physical 001.86 while L2 + Square booted. Removed the experimental music preload and added six loading steps. The reported Start black screen remains open.

**001.86 combat pacing and Start.** Disc `SSAM_001.86`, branch `ps2-hatshepsut-001.86`, code `1bc77a015e`, SHA-256 `204cdbcd9e8fb46e93cdf24d63200803b025fbd2ff2a896dd984c4047e3628ee`. PCSX2 showed the Browser after Start in release and assisted negative-health runs. Forced stalls peaked at two ticks with the new settings and six with the original settings. [Controls, results and limitations](docs/PACING_001_86.md)

**001.85 temple fire.** Disc `SSAM_001.85`, branch `ps2-hatshepsut-001.85`, code `b0cc8b5c41`, SHA-256 `db1f9b9caaa4bfdbcb8862da7e5e3b3fd58439d86553b4db63ddd2aee95c0c27`. The 001.83 hardware log 70A4B3E5 failed at the sector 13 fire allocation. Three assisted runs now pass the pickup, including forced fire failure. [Fix and tests](docs/FIRE_001_85.md)

**001.84 startup confirmation.** Disc `SSAM_001.84`, branch `ps2-hatshepsut-001.84`, code `b340d07c3b`, SHA-256 `e4af2ffd4c6d78c42d642c86b25f0428a4e737e1e7f219cdfe33bbc7c0932ce4`. Installer dry run verified 138,343 sectors. PCSX2 startup screenshots confirmed Slim and Full USB success, timeout off and write failure with no usable media. Both USB files matched the selected modes. Successful card fallback and physical console still unverified. Same gameplay and pack as 001.83.

**001.83 hardware candidate.** Disc `SSAM_001.83`, branch `ps2-hatshepsut-001.83`, code `2ebafdbcd8`, ISO SHA-256 `e2b8700d810c619f205551633818af905f2fa3b2b938318f85d0e97ce3fa23c3`. Use the VM release-001.83/release image. Exact ISO passed PCSX2 startup and exit. Two assisted routes reached sector 7 with all 17 doorway requests served from RAM. [Build and checks](docs/EE_HATSHEPSUT_NOTES.md#memory-and-doorway-texture-pool-00183)

**001.82A physical crash (USB 4bf568aa).** Build 1845d50798 entered sector 21 from 54 after nine allocation reductions. Fatal new=65536 caller=0x1b351c free=592488 top=552. The matching ELF calls array new at 0x1b3514 for the frequency table in ps2/indexed_courtyard.h:67. FX returned to Lite and UV ended at 1920. Causality unknown. Sector 7 was never reached.

**001.82 combined hardware candidate.** Build `bbefaa7f96` on `ps2-hatshepsut-001.82` combines the memory changes and the FX Lite temple floor. Both release images passed PCSX2 startup and exit. The assisted comparisons used separate executables. [Checksums, route and timing results](docs/EE_HATSHEPSUT_NOTES.md#pickup-and-temple-lighting-00182)

**001.82A memory test.** The zone now has one owner and retained pixels use the ordinary texture budget. The assisted pickup with 819200 B of pressure reclaimed 770064 B and switched to 4. The unmodified physical route still needs console verification.

**Pool lifetime and logging 001.81.** Physical test of b4cee23 reached sector 7 and ended with Not enough memory! before a logged switch to 4. Pool release reclaimed 0 B. The following successful pickup result was from the test fixture only. The Hatshepsut pool starts reading on the sector 33 approach and releases its reservation after the corridor, including when prefetch never started. Under imposed heap pressure, the old reservation lifetime reproduced the sector 7 shotgun OOM. Releasing the reservation let the weapon equip and the game exit. The slim USB trace batches every ten seconds and preserves transition and exit checkpoints. [Disc hash and separate comparison results](docs/EE_HATSHEPSUT_NOTES.md#pool-lifetime-and-logging-00181)

**Controller response 001.80.** R2 fires, R1 reloads, and both sticks use a 14% deadzone and a progressive curve. Gameplay button presses sampled between ticks reach the next tick. This disc uses the 001.79 renderer, texture guard, PCM conversion and log profiles. [Disc hash and checks](docs/EE_HATSHEPSUT_NOTES.md#controller-response-00180)

**Block PCM conversion 001.79.** The PS2's 16-bit PCM block reader also handles the 4:1 conversion used by Hatshepsut's rain sound. It preserves the previous samples and buffer sizing, including partial final groups. [Comparison and disc hash](docs/EE_HATSHEPSUT_NOTES.md#block-pcm-conversion-00179)

**Slim USB diagnostics 001.78.** Square selects the slim trace and Triangle + Square selects the detailed trace. The texture-residency fix remains active in both. The build uses an empty build directory and a fresh, byte-checked asset stage. [Disc hash and tests](docs/EE_HATSHEPSUT_NOTES.md#slim-usb-diagnostics-00178)

**Evicted texture recovery 001.77.** The 001.76 hardware freeze log ends in sector 17 without an exit marker. Earlier records show 66 queued uploads with no EE texels and ten indexed binds without a CLUT. 001.77 checks gsKit residency before reusing a source-less texture and restages an evicted payload before binding. [Disc hash and test details](docs/EE_HATSHEPSUT_NOTES.md#evicted-texture-recovery-00177)

**Entity and texture-source diagnostics 001.76.** The Square trace identifies entity 2400 in sector 21 and resolves slow event/mover IDs to live classes and names. Texture records capture pre-bind EE pointers and pre/post GS placement. [Disc hash and test details](docs/EE_HATSHEPSUT_NOTES.md#entity-and-texture-source-diagnostics-00176)

**Batched USB diagnostics 001.75.** Square writes pending gameplay traces at most every 1.5 seconds and retains immediate shutdown checkpoints. The log measures USB write duration, deduplicates recent texture placements, and summarizes repeated reuploads and slower game updates. [Disc hash and comparison](docs/EE_HATSHEPSUT_NOTES.md#batched-usb-diagnostics-00175)

**Renderer and exit diagnostics 001.74.** Square keeps USB and 001.73 traces enabled and adds brush lighting snapshots, texture skips and reuploads, pool misses, EE heap context on downscales, and shutdown checkpoints. [Disc hash and details](docs/EE_HATSHEPSUT_NOTES.md#renderer-and-exit-diagnostics-00174)

**Texture and game-loop diagnostics 001.73.** Square enables USB logging and new texture upload plus game-loop traces. The 001.70 asset fixture and 001.72 gameplay settings carry forward. [Disc hash and details](docs/EE_HATSHEPSUT_NOTES.md#texture-and-game-loop-diagnostics-00173)

**USB trace test 001.72.** On an internal-HDD OPL boot, plug in a FAT32 drive and press Square at the startup video screen. Embedded PS2SDK modules provide `mass:/SSAM/SSPS2LOG.TXT` without a memory card. Key trace batches are committed after each relevant gameplay frame, with the usual card snapshots as fallback. X or the timeout keeps card logging. The ISO uses the 001.71 fixture and renderer. [Disc hash and test details](docs/EE_HATSHEPSUT_NOTES.md#usb-trace-logging-00172)

**Sector 33 hardware test 001.71.** VM branch `ps2-hatshepsut-001.71-sector33-hardware-test` uses the 001.70 fixture and stages the 23 verified textures automatically in sector 9. The playable build keeps the FPS and worst-frame overlay. The headless run confirmed all 23 reads staged and a 250 ms sector 33 entry with one packed read and no source decodes. The ps2-usbhdl dry run accepted the 138,251-sector CD. Console photos show an intact opening and later texture corruption across world surfaces and enemies in both 480i and 480p. [Disc hash and setup](docs/EE_HATSHEPSUT_NOTES.md#sector-33-hardware-test-00171)

**Retained sector 33 prewarm 001.70.** VM branch `ps2-hatshepsut-001.70-sector33-retained-prewarm` retained the staged reads and packed the missing Pillar07 format. In two matched PCSX2 replays, staging cut the first entry from 1,151–1,201 ms to 184–200 ms with zero packed reads and decodes on entry. The sector 9 hold had larger spikes from the incremental synchronous reads. The experiment defaults off. [Results](docs/EE_HATSHEPSUT_NOTES.md#retain-staged-entries-and-preconvert-pillar07-00170)

**Sector 33 entry profile 001.69.** Same-disc headless sector 9 replays traced 22 cold packed reads and a Pillar07 source decode on first entry. Staging at most one read per approach frame reduced the entry frame from 1,552–1,585 ms to 751 ms. Three packed reads and the source decode remain. [Results](docs/EE_HATSHEPSUT_NOTES.md#sector-9-to-33-exact-entry-profile-and-prewarm-00169)

**Earlier corridor prefetch 001.67–001.68.** VM branch `ps2-hatshepsut-001.67-early-sector-prefetch` starts async work on the first eligible sector 33 frame under an opt-in switch. It filled the original zone before the door and reduced first-frame packed reads to one. The 001.68 repacked fixture moved TallColumn02 into the same zone and reached zero first-frame reads in two PCSX2 passes, with about 184 ms worst doorway frames. The same-320-KiB comparison favored keeping the original chunk order for fewer disc reads. Compare on PS2/OPL before enabling automatic start. [Results](docs/EE_HATSHEPSUT_NOTES.md#earlier-sector-33-prefetch-00167)

**Sector 24 async priority 001.66.** VM branch `ps2-hatshepsut-001.66-door-async-priority` uses the existing zone buffer to fetch the doorway's chunks first. At the same 320 KiB ready, two headless PCSX2 passes cut the worst doorway frame from 768–868 ms to 667 ms and packed reads from 10–13 to 3. With the full zone ready both orders had zero doorway packed reads. All priority-loaded zone bytes verified against the pack. The experimental switch defaults off. [Results and disc hash](docs/EE_HATSHEPSUT_NOTES.md#prioritize-sector-24-in-the-async-pool-zone-00166)

**Frame tick budget 001.64.** VM branch `ps2-hatshepsut-001.64-frame-tick-budget` tested plane rejection and sqrtf together with a local-server budget of two new actions per rendered frame. In the heavy corridor, the cap raised median FPS from 5 to 7 and reduced the worst sampled frame from 304 to 203 ms relative to the same collision settings. It dropped 286–289 ticks per replay and advanced about 29% less game time. Doorway frames still took around 1.17–1.19 seconds. Weapon retention stayed enabled and the original 64-byte collision spheres stayed active. The cap defaults off. [Results](docs/EE_HATSHEPSUT_NOTES.md#local-server-tick-budget-per-rendered-frame-00164)

**Smooth gameplay audit 001.61–001.62.** VM branch `ps2-hatshepsut-001.61-smooth-audit` tested the three audit documents headless. Serializing pending packed reads shortened matched rushed doorway frames by about 117 ms, leaving 584–651 ms spikes. Plane rejection saved about 4.4 ms of clipping with a 7 FPS median in the loaded corridor. The server cap never triggered. Reciprocal math, aggressive enemy LOD, boot audio prewarm, and ZIP_STORED gave no useful gameplay gain in these runs. [Results and disc hashes](docs/EE_HATSHEPSUT_NOTES.md#smooth-gameplay-audit-0016100162)

**Viewmodel cache test 001.60.** VM branch `ps2-hatshepsut-001.60-viewmodel-cache` alternated Colt and knife in four headless PCSX2 replays. Keeping the cached materials reduced repeat switches from 245–385 ms to 2.16–2.35 ms in viewmodel projection and eliminated their packed reads and decodes. First knife use still decoded a texture. Two controller passes crossed the opening ramp with collision plane rejection off and on. Weapon retention defaults off on this experiment. [Results and disc hash](docs/EE_HATSHEPSUT_NOTES.md#viewmodel-texture-cache-comparison-00160)

**Collision audit test 001.59.** VM branch `ps2-hatshepsut-001.59-collision-audit` ran two headless PCSX2 replays per mode. Plane rejection cut sector 33 world clipping from 14.69 to 10.56 ms/frame, taking its median from 10 to 11 FPS. Sector 24 stayed at 13 FPS. The sqrtf path emitted sqrt.s and gave no comparable improvement. The sampled local sessions ran 1.65–1.80 authoritative ticks/frame and zero predicted ticks. Both collision options default off. [Results and disc hash](docs/EE_HATSHEPSUT_NOTES.md#collision-audit-comparison-00159)

**Static brush projection experiment 001.58.** The VM branch `ps2-hatshepsut-001.58-brush-projection` tested reuse of projections across sectors of the same static brush. Two same-disc PCSX2 pairs sampled 6–7 FPS in the torch corridor in both modes. Reuse skipped about 0.49% of projections and world clips stayed near 0.73 ms per call. Keep this experiment separate from 001.57. [Results](docs/EE_HATSHEPSUT_NOTES.md#static-brush-projection-reuse-00158)

**Resident pool texture binding 001.57.** VM branch `ps2-hatshepsut-001.57-zone-resident` binds completed zone texels from the reserved buffer. In two comparable headless PCSX2 replays the slowest pool frame fell from 567 ms to 317–334 ms, with zero fallback decodes. Both used the same 001.54 texture pack. Fixed-view pool captures retained the room textures. Physical PS2 and OPL timing are pending. [Test details and hash](docs/EE_HATSHEPSUT_NOTES.md#resident-pool-texture-binding-00157)

**Async pool reader 001.56.** The VM branch `ps2-hatshepsut-001.56-async-zone` uses the 001.54 pack and a reserved 736 KiB buffer. Two same-disc headless PCSX2 async runs filled the buffer before the doorway, with at most 0.682 ms in one reader service call versus 429–430 ms for the synchronous controls. All 753,664 bytes matched the pack. R3 selects async. R3 plus D-pad Right selects sync. An immediate doorway pass had only 192 KiB ready and still hit a 1.00 s doorway frame through the normal fallback path. Physical timing, audible audio, and on-console OPL behavior are pending. [Results and SHA-256](docs/EE_HATSHEPSUT_NOTES.md#async-pool-reader-00156)

**Pool texture profiling and offline conversion 001.53–001.55.** The VM branch `ps2-hatshepsut-001.53-pool-profile` found 1.17 s in four fallback texture loads on a 1.45 s pool frame, with about 1.15 s in file/stream input work. 001.54 preconversion reduced the pool-entry maximum to 0.50 s and retained Ivy01 at 128×128 with a 428 ms synchronous corridor preload. Horns03 still fell back to GAME.GRO. 001.55 tested a larger 768 KiB block with an alternate Horns03 format. The prefetch failed to stage the block in that run, so 001.54 remains the useful comparison. [Results and hashes](docs/EE_HATSHEPSUT_NOTES.md#pool-fallback-texture-profiling-and-offline-conversion)

**Contiguous pool pack 001.52.** Two matched headless PCSX2 pairs on VM branch `ps2-hatshepsut-001.51-pool-zone` used the same disc and checkpoint with R3 prefetch off/on. The worst doorway frame dropped from 1.22 s to 0.62 s, and pool entry from 2.30–2.34 s to 1.35–1.37 s. Pool entry packed reads dropped from 19 to zero. The 576 KiB synchronous corridor read took 357 ms in both tests, and both enabled runs reduced Ivy01 from 128×128 to 64×64 under memory pressure. Hardware timing is pending. [Method and hashes](docs/EE_HATSHEPSUT_NOTES.md#contiguous-pool-pack-00152)

**Hitch profiler and pool experiment 001.49–001.50.** The VM branch `ps2-hatshepsut-001.49-hitch` retains the slowest frame per section and dumps timings after play. 001.49's controller run reached the final chamber. The 2.20 s entry frame had 12 packed reads, while a later 2 FPS fight sample had zero reads and 149 ms/frame in movers. On 001.50, two matched PCSX2 comparisons moved three packed reads out of the doorway frame with R3 prefetch. Pool entry still made 19 reads. Finish and physical timing are pending. [Results and disc hashes](docs/EE_HATSHEPSUT_NOTES.md#0014900150-hitch-profiler-and-pool-prefetch)

**Hatshepsut route test 001.48.** The shipped ISO reached the pool and final chamber with controller movement in headless PCSX2 Software at 640×448, 480i, FX Lite. The harness restored health 40 times, with no position edits in that pass. The game logged seven kills and a clean shutdown. The exit remained unverified and the completion flag was clear. Ninety-nine sampled windows had a 14 FPS median, a 3–28 FPS range, and a 787 ms worst frame. [Route results](docs/EE_HATSHEPSUT_NOTES.md#00148-hatshepsut-route-test)

**VIF1 reference-chain diagnostic 001.48.** The VM branch `ps2-hatshepsut-001.47-vu1-ref` (code `ddc5d83`) caches the ramp's 168 vertices with live storm tint in the draw constants. Sixteen alternating PCSX2 comparisons per path reduced rewritten packet bytes from 11,232 to 592 and EE construction from 40.9 to 5.9 µs. Send/wait time remained about 13 µs. The same ramp tags matched and two opening enemies were killed before a clean exit. The reference path remains opt-in with the VU1 buffer diagnostic. Physical testing is pending. [Disc hash and timings](docs/EE_HATSHEPSUT_NOTES.md)

**Hatshepsut torches and sector stalls 001.37.** Code commit `c166136` is on Ubuntu VM branch `ps2-hatshepsut-001.37`. Authored Fire03 textures now animate on torch models. The renderer also keeps up to eight recent textures across boundaries and reuses the room if the camera leaves zoning then returns to the same sector. In one matched eight-second PCSX2 camera stress test, corridor 33 loaded once on 001.37 and 13 times on 001.36. Sampled windows reached 28–30 FPS with a 50 ms maximum after entry, compared with 3–6 FPS and up to 1,802 ms during repeated loads. The test used an emulator-assisted camera and does not measure combat or hardware. The exact disc rendered the original courtyard ramp through VU1, displayed an animated torch in the corridor, and exited cleanly. ps2-usbhdl checked all 137,737 sectors. ISO SHA-256 `ba3e21b084f375aee1eb75ed61054fae6889d55c78993eb01a1a5cd79d7f0362`. See [the Emotion Engine and timing notes](docs/EE_HATSHEPSUT_NOTES.md).

**Hatshepsut opening-fight performance 001.29.** Code commit `f594c40` on VM branch `ps2-hatshepsut-001.29` preloads 20 WAVs into the existing PCM cache, halves the weather sample rate to 11,025 Hz, and preloads three bullet-impact textures. Two fresh headless PCSX2 software runs at 640×448 with FX Lite cleared the opening fight with two kills and exited cleanly. Their five sampled windows each measured 14–20 and 13–19 FPS, with worst frames of 155 and 139 ms. The 001.27 diagnostic baseline measured 2–20 FPS, a nine-FPS median, an 863 ms worst frame, and 20 cold sample loads of at least 5 ms during the fight. Both 001.29 runs logged zero such loads during the fight. ps2-usbhdl checked all 137,734 CD sectors. ISO SHA-256 `ee7e2a5a0f7482588ce01aad22f11b6273f53c8476680af0c53447f9301bdcf0`. Physical PS2 performance and whole-level completion remain to be measured.

**Hatshepsut performance comparison 001.25.** Code commit `fe05ed2` is on the VM branch `ps2-hatshepsut-001.25`. FX LITE defaults to a sparser rain field and half the blood and slime particle samples. D-pad Left selects FX FULL and Right selects FX LITE. Up and Down still choose the UV diagnostic. Same-camera PCSX2 software replay at 640×448 gave 20 FPS in both modes, 48 to 47 ms median busy time and 11 to 2 particle triangles per frame. At 320×224, Full and Lite also reached 20 FPS in the same opening view. Lite rendered gameplay lightning, recorded two kills and exited cleanly at both framebuffer sizes. The ps2-usbhdl parser verified all 137,732 sectors. ISO SHA-256 `afe3a03bd3b578fda17af156123cc69d960593c29caaae98c17f90be1cd0eb40`. Physical performance is pending.

**Playable Hatshepsut 001.24.** Code commit `6c0f192` is on the Ubuntu VM branch `ps2-hatshepsut-001.24`. A smaller gsKit queue allocation returns 304 KiB to the EE heap. The engine retries failed allocations when it can reclaim idle PCM buffers. The exact CD passed the unskipped intro, first fight, nine combat passes with two restarts, all three display modes, the TechTest/audio probes, and the virtual-card log. The ps2-usbhdl parser checked all 137,732 CD sectors. A separate practical test installed this ISO from a virtual FAT32 USB device using ps2-usbhdl, launched it from the OPL HDD menu, played the first encounter, and exited cleanly. ISO SHA-256 `baef772424a017cb6a66cbb96ae22218af3fa2c0378c9cf895f10a2a02717e9c`. Physical console testing and full-level completion are pending.

**Playable Hatshepsut 001.21.** The Ubuntu VM branch `ps2-hatshepsut-001.21` contains code commit `29cc80d`. The disc includes the 001.13 renderer and texture path plus block reads and 2:1 downsampling for 16-bit PCM. The PCSX2 diagnostic measured first rain at about 0.38 seconds, down from 1.20 seconds. The exact disc passed the full intro and first fight with two kills. The combat run passed nine scripted cycles, including two death restarts, and reached sector 21 beyond the first ramp. All three video modes and the virtual memory-card log passed. A separate exact-disc capture shows the blue materialization, purple gameplay lightning and complete Rocketman bodies. The ps2-usbhdl parser checked all 137,731 sectors. ISO SHA-256 `0ee217242dc0c06374c967e09d9ab70a099d8eaa2c1b4f8fb957bae2cd9e8519`. Physical testing and full-level completion are pending. See [the Emotion Engine research and timing notes](docs/EE_HATSHEPSUT_NOTES.md).

**Playable Hatshepsut .98.** The Ubuntu VM's `ps2-librw-experiment` branch contains code commit `7fbb64e`. It keeps the .96 librw VU1 ramp and restores the sky, storm materials, temple facade, lightning, player materialization, intro framing, and enemies around the ramp. The exact SSAM_000.98 image passed a full intro and two-kill combat route with PCSX2's software renderer. The HostFS stress run completed three combat passes and restarted after death. The ps2-usbhdl parser verified the 136,396-sector CD install plan. The .98 ISO SHA-256 is `f7e21abe8445e44370cbcf4d69d09c9840cc5a15feb1fe2ca96717711d48c945`. The console run is pending. See [the Emotion Engine research and timing notes](docs/EE_HATSHEPSUT_NOTES.md).

**Texture pack .99.** Code commit `575b417` is on the Ubuntu VM's `ps2-preconverted-textures` branch. .99 uses the same scene and renderer with 105 GS textures in an optional pack. Two paired PCSX2 disc comparisons reduced the interval from input-ready to the first playable frame from 3.45–3.74 seconds to 2.27–2.53 seconds. The full intro and combat run passed with the software renderer. ps2-usbhdl accepted the 137,988-sector CD plan. SSAM_000.99 ISO SHA-256 `421f58afd5153d7f0f665b820d8bf0770817c1c79d5446c847ea5511a8ffae41`. Compare .98 and .99 on the same physical console and storage source.

**Authored lighting 001.00.** Code commit `c06f98c` is on the Ubuntu VM's `ps2-hatshepsut-001.00` branch. It keeps the .99 texture pack and samples the original static shadow layers as brush tint. The software-renderer disc test passed the full intro and first fight. The ps2-usbhdl parser verified a 137,989-sector CD. ISO SHA-256 `f91123145696507542eb2bbe68cb1ada66fe9b078ad820ee70788544a6eeffaf`. Use this build as the lighting reference. An extended restart run ran out of EE memory.

**Playable Hatshepsut 001.07.** Code commit `3df4f4d` is on the Ubuntu VM's `ps2-hatshepsut-001.07` branch. The .96 librw ramp path remains selected. The build keeps the authored brush shading and adds sky flares, camera-facing model effects, extra native textures, and recovery from fragmented texture allocations. The exact PCSX2 software-renderer disc run rendered the full intro and the first fight, including 42 submitted triangles on a cinematic bolt and 50 on a gameplay bolt. The combat route recorded two kills. A separate run completed nine combat passes and three restarts. The ps2-usbhdl parser verified all 137,731 CD sectors. ISO SHA-256 `372a1380a5138759304d39f3d2e5e4ade5ca15c358014d4d738be714e572b125`. Physical console verification is pending.

**Playable Hatshepsut 001.13.** Code commit `254220b` is on the Ubuntu VM's `ps2-hatshepsut-001.13` branch. It uses the 001.07 visuals and reads each aligned native texture payload directly. Two paired PCSX2 comparisons of the read path took 1.25–1.48 seconds after input-ready, compared with 2.64–2.95 seconds with buffered reads. The exact 001.13 software disc run passed the unskipped intro and reached two kills. The stress route completed nine combat passes and three restarts. The TechTest runtime probe rendered 166 triangles with four textures. All three startup modes reached gameplay and the formatted virtual card wrote the build log. The ps2-usbhdl parser verified the 137,731-sector CD. ISO SHA-256 `dec8f0616b63fb143fb34935ebd781bcf7129c70ddc196eb34fb6bb2cf96e3fe`. Physical console verification is pending.

### Original renderer and video tests

**Bug:** perspective texture streaks on the first stone ramp in the Hatshepsut courtyard. They appear on a real PS2 but never in PCSX2, in both GIF submission paths, with indexed and direct 16-bit textures.

**Leading hypothesis:** the texture coordinates are too large for the GS. The ramp floor (Floor1.tex, 128×128) spans about 76 repeats in S, roughly 5,500–9,600 texels. The GS truncates the low S/T/Q mantissa bits and, per the GS manual §3.4.4–3.4.5, only handles about ±2,047 texels. PCSX2 applies its truncation only to sprites and constant-Z draws, so a perspective floor looks correct there. **Confirmed on hardware 2026-12-10:** on SSAM_000.15 in the default UV 1920 mode the ramp floor is clean (owner's photo, booted through OPL). Full sweep on hardware, same view up the ramp (HUD numbers from the owner's photos):

| Mode | Ramp on real PS2 | FPS / worst frame |
|---|---|---|
| UV 1920 | Clean | FPS cut off / 39 ms |
| UV +-1920 | Clean | 30 / 50 ms |
| UV 1024 | Clean | 20 / 51 ms |
| UV 512 | Clean | 4 / 769 ms |
| UV WHOLE+SHIFT | **Streaks** (moiré fan up the ramp) | 30 / 39 ms |

So the per-triangle texel span is the cause; shifting whole triangles toward zero is not enough. Negative coordinates work on hardware, and keeping each piece within about ±1,920 texels of zero is enough, consistent with the ±2,047 limit. UV +-1920 costs nothing measurable against the unsplit mode (both 30 FPS, which is likely the vsync cap). UV ORIGINAL wasn't photographed this round; .09–.12 already showed it streaking.

**Fix under test (feb7702, disc SSAM_000.14):** in [room_render.cpp](room_render.cpp), `SubdivideByRepeats` splits each clipped triangle along its longest edge until it fits a texel cap. `RecenterRepeats` then shifts each piece by whole repeats, which is invisible under REPEAT wrap. The cap is a runtime mode. **D-pad Up/Down** cycles it, and the label under the top-left HUD shows `FPS  worst-ms MAX  mode`:

| Mode | Behaviour | Courtyard triangles (PCSX2) |
|---|---|---|
| UV 1920 | Pieces within [0, 1920) texels | ~1,325 |
| UV +-1920 (default since .16) | Centred on zero; negative coordinates work on hardware | ~839 |
| UV 1024 | Tighter cap | ~3,007 |
| UV 512 | Tightest (same cost as .13) | ~10,327 |
| UV WHOLE+SHIFT | No split, whole-repeat shift only | ~746 |
| UV ORIGINAL | Old behaviour, should still streak | ~746 |

**Cached ramp on VU1 (.17, ef4bebf):** The default UV +-1920 mode splits and centers the selected opaque Floor1.tex brush batch on cache insertion. The unchanged comparison modes still use the original mesh. The cached batch has 8 triangles (24 vertices), up from 4. When the batch fits the view frustum, VU1 projects it and submits through GIF Path 1 with XGKICK. The EE clips the same cached vertices when needed. PCSX2 confirmed the cached projection marker and a complete gameplay smoke test. The HUD moves inward and displays VU1 during frames with direct VU1 projection. The owner’s opening-platform photo from disc SSAM_000.17 on a physical PS2 shows UV +-1920 and VU1 active, with 20 FPS, about 39 ms BUSY, and 51 ms MAX. The ramp has no obvious long streaks in the still. The owner says the live TV image looks worse. The photo does not show the enemy encounter. Every 5 seconds the log prints `SSPS2 STATS: fps, worst ms, triangles, sector, mode, heap`. A one-time `SSPS2 RAMP UV:` line logs the ramp's repeat range.

**Partial enemy models on the first ramp (.18, 95ea95a):** The owner reports missing bodies or whole enemies. A baseline PCSX2 climb spawned Rocketmen, registered damage, and logged the model triangle budget dropping their body and attachments. The new renderer allocates the existing budget to visible live enemies before effects and scenery models, selects a coarser complete model tree when needed, and stops drawing attachments if their parent submitted no geometry. The ISO playthrough logged a fitted 420-triangle tree and captured two Rocketman bodies on the ramp. Hardware verification is pending. Sector visibility and asset availability remain possible explanations for other missing enemies.

**Video comparison (.19, 792b305):** At the startup prompt, X or timeout selects standard interlaced, L1 selects a half-resolution interlaced framebuffer, and R1 selects 480p output. The NTSC comparison is 640x448 at 480i, 320x224 at 480i, and 640x448 at 480p. The lower-resolution mode retains the same output timing and display span. The progressive mode keeps the same render dimensions as the standard NTSC mode. The selected mode is on the HUD and resets each boot. All three paths passed PCSX2 and exercised cached VU1. Console display compatibility and performance are pending.

**Memory card log (.15):** the owner has no network adapter yet and boots through OPL, which owns the USB port, so the game can't write to a flash drive. Instead every `TraceRoom` line is kept in a 48 KB RAM buffer (oldest half dropped when full). When booted from disc, the buffer is written to `mc0:/SSAM/SSPS2LOG.TXT` on every UV mode change, every 60 s of play, when Start ends the session, and on PASS/FAIL. Each write rewrites the whole file and blocks briefly; the frame timer is reset after it so the write doesn't show up as a slow frame. The owner copies the file to USB with wLaunchELF. Startup now calls `mcInit`/`mcGetInfo` (libmc) before touching mc0, because MCMAN rejects file access until it has seen the card's insertion. The engine's own `mc0:/SSAM/SeriousSam.log` is written with fflush on every line; watch it as a possible source of hitches.

**Disc history:**

| Disc ID | What changed | Result |
|---|---|---|
| SSAM_000.09 | VU1 transform, EE readback, PATH3 | PCSX2 good, hardware streaks |
| SSAM_000.11 | VU1 projects and XGKICKs directly (PATH1) | PCSX2 good, hardware streaks |
| SSAM_000.12 | .09 path with direct 16-bit courtyard textures | Owner said "same" (probably still streaks) |
| SSAM_000.13 | b3aab19: split to ≤4 repeats + recenter | Not hardware-tested. About 8 FPS in PCSX2, so it was replaced |
| SSAM_000.14 | feb7702: runtime UV sweep above. ISO sha256 `21bb008386f9299bfafade782398c1b4e3af0877efe1cd175f2bd76d0e3e4315` | Superseded by .15 before testing |
| SSAM_000.19 | 792b305: boot-time video comparison. ISO SHA-256 `d6dc8db52a9ce99f546a5198d462ae0c02a7ae519006c8865a3ff916a5c1e1c4` | Three modes verified in PCSX2. ps2-usbhdl parser passed. Physical test pending |
| SSAM_000.18 | 95ea95a: enemy model-budget sharing and LOD. ISO SHA-256 `15947d95fe85c053b1de528ba09795efd91a315f9ae63c5fa9835804fced61d8` | PCSX2 reached ramp fight, exercised coarser enemy LOD and passed; ps2-usbhdl parser passed. Hardware test pending |
| SSAM_000.17 | ef4bebf: cached centered ramp UVs, VU1 projection via XGKICK. ISO SHA-256 `8fb0e9fd9953d10b7c4cdc9f5fbd2aee0741b221e9214f7484a3e69029f58e6a` | PCSX2 gameplay smoke and ps2-usbhdl parser passed. Owner confirmed VU1 active in the opening view on hardware |
| SSAM_000.16 | UV +-1920 default, BUSY ms on HUD and in STATS. ISO sha256 `f7c83484b35e8d97741bc16284050aff4253eb54916255172d31385479be80b3` | **Waiting on the owner's BUSY reading** |
| SSAM_000.15 | .14 plus the memory card log. ISO sha256 `009ba9d637fe49194bbd2b1de7feb90761c0b53c8d0b092f077570bda12c7457` | **UV 1920 fixes the streaks on hardware.** The memory card log was not produced on hardware (cause unknown; works in PCSX2 from disc) |

## Next steps

Test 001.91A on hardware. Square now defaults to EE. Hold Down then press Square for VU1. Keep ASYNC USB and compare torch combat, GPU MARK, GPU STOP, GPU REGS and ROOM END. Preserve both logs. Audio changes deferred.

Install one SSAM_001.82 image at a time. Start with 001.82A (1845d50798) for memory isolation, then use 001.82 (bbefaa7f96) with default FX Lite to check the temple. Select Square at startup. Check the first line for the build revision, pool reclamation before sector 7, switch to 4, firing, and return to loader. Save the USB trace before rebooting.

Test 001.80 from the internal HDD with the Square trace. Verify the trigger layout and slow stick movement, then replay the route through sectors 54, 21 and 17. Copy the USB log before booting again and note the sector of any corruption or freeze. Use the detailed trace only if the slim run needs follow-up.

Check the opening rain hitch on hardware with 001.79. PCM cache eviction and remaining first-use sound stalls are separate from the conversion cost.

Run 001.78 from the internal HDD with Square and replay the sector 17 freeze route. Compare the saved breadcrumbs and write timings with the earlier run. Use Triangle + Square only if a full texture trace is needed. The rain load remains a separate performance investigation.

Try 001.77 on the same sector 9 to 17 route through the courtyard. Watch for further rainbow textures or a freeze and send the FAT32 log. Compare USB write costs and room/game timing separately when investigating remaining stutter.

Test 001.76 on the internal HDD with Square. In sector 21, match `ENTITY ID` with `GAME PHASES`. At the first rainbow texture, compare nearby `TEX SOURCE` records with the corresponding `TEX BIND` lines.

Compare 001.75 and 001.74 on the same sector 21 route with Square selected and the same video and FX modes. Use `USB WRITE` and `GAME HITCH` to separate write stalls from gameplay stalls. If testing a freeze, copy the saved prefix before the next Square run.

Capture a 001.74 internal-HDD run with Square selected. Record where the first texture corruption, delayed textures, or dark room appears. Exit with Start if possible and copy the log before the next run. If it hangs, the last persisted EXIT stage names the cleanup step that was about to start.

Run 001.73 from the internal HDD. Press Square and send the USB log after the first rainbow-texture occurrence. Record the approximate location and stop soon afterward to identify the relevant uploads. Use any GAME HITCH and GAME PHASES pairs to isolate slow gameplay work.

On physical PS2/OPL internal HDD, select Square with a FAT32 stick and reproduce the rainbow corruption. Copy `SSAM/SSPS2LOG.TXT` from the stick before starting another USB logging run. The no-stick fallback remains `mc0:/SSAM/SSPS2LOG.TXT`.

Reproduce the console texture corruption on the same route with the exact 001.71 fixture and with sector 33 staging disabled. Use the memory-card trace to locate the first affected sector. If both builds show it, instrument shared gsKit texture residency and upload ordering. Compare doorway pacing once the visuals are stable.

Test a bounded asynchronous approach read path for the sector 33 manifest, with the synchronous staging results as a control. Compare the approach and entry together.

Compare early arming and the original chunk priority on physical PS2/OPL with the tick cap off. Check the 001.68 fixture and watch approach pacing and audio. Any follow-up simulation pacing experiment should compare game-time advance as well as frame pacing.


Carry the weapon-cache experiment into a physical test. For the doorway, inventory the remaining packed reads and validate the serialized path against other GRO reads on OPL. Keep the three small player/pickup PCM assets available through first-room memory recovery before repeating sound prewarm.


Test retained Colt and knife textures with a physical PS2, then switch through a larger arsenal while tracking EE staging, GS evictions and worst frame times.

Validate the 001.56 async mode on a physical PS2 with the owner’s intended storage path and audio enabled. Test an earlier trigger or resident fallback mips for fast doorway entry. Repeat the 001.59 plane rejection test on hardware and profile authoritative ticks, mover passes and world clips during the final wave. Keep stream acknowledgements intact during any simulation pacing experiments. Audit shared synchronous disc reads before enabling async prefetch on hardware. Test a small prewarm for Jump, Land and Weapon WAVs separately, and repeat the route through the final exit to verify completion. Physical validation should also use the v4 hardware checklist.

Compare 001.48 against 001.44 on hardware using the same courtyard view. Profile submission over several static brush batches before extending the cache.

Measure individual first-use texture reads and decodes alongside mover timings through the first enemy wave. Compare 001.40 with 001.37 on hardware before moving further collision math to VU0.

Compare 001.37 with 001.29 on the PS2 from the same HDD and video mode. Check animated torches in the first dark corridor, pause at the pool doorway, then record FPS and MAX in the final shotgun fight. The target remains a 50 ms frame budget in combat. Profile remaining first-visit stalls separately from steady combat. Move one additional opaque brush batch to VU1 only with a matched frame-time test, including VIF1 and GIF wait time.

Use 001.29 for the opening-fight A/B against 001.25 on the physical PS2. Record the minimum sustained FPS, MAX, and BUSY at the first shot, the Rocketman spawn, and the lightning burst. To hold 20 FPS, aim for a 50 ms frame budget. The remaining slow samples show both render work and game simulation cost. Changing the GS queue size and lowering distant enemy LOD did not reliably improve the minimum FPS in PCSX2.

The separate VM branch `ps2-hatshepsut-001.26` tested frustum outcodes with unchanged geometry and no measurable courtyard speedup. Keep 001.25 for the hardware A/B. Compare FX FULL and FX LITE on the same physical PS2 with OPL HDD, first at 640×448 and then with the half-resolution startup selection. The 30 FPS budget is 33.3 ms. Also test the final exit after the shotgun wave. In a separate 001.24 PCSX2 run the player reached the exit after an emulator-assisted fight, but collision stopped movement around z = −446.25 and the finish flag stayed clear. The final chamber entry recorded a 2.37 s worst frame with 12 packed reads and six texture decodes in its sample window. Keep the door trigger and streaming investigations separate.

Boot 001.24 with the same console display mode and storage source as .96. Let the intro play through the daylight and storm, then walk up the ramp to the first Rocketmen. Record the FPS and MAX frame time while facing the ramp and during the fight. The game writes its log to `mc0:/SSAM/SSPS2LOG.TXT` when available. Compare three positions in the same run before choosing more VU1 work. The opening courtyard is the current verification route.

### Earlier hardware comparisons

1. **Follow up on the physical PS2 report.** Check whether the worse live image on .17 is moving texture shimmer, persistent streaks, or frame pacing. Match the .16 view and compare BUSY and MAX. Look around or walk up the ramp to exercise both direct projection and EE clipping.
   - For .18, walk uphill into the first Rocketman fight and check that each attacking enemy has a visible body. Compare the same route on .17 if needed.
   - On .19, use the same ramp view and TV aspect mode. Compare standard and 480p for motion clarity. Compare standard and half-res at the same output timing for BUSY and FPS.
2. **Profile before expanding batches.** The opening ramp's cached geometry has a working Path 1 route in PCSX2. Use the hardware result before extending the cache to other materials or moving more work to VU1. The memory-card log remains a lower priority. Compare the sky background with PCSX2 before calling it a hardware bug.
3. **Hardware profiling loop.** The owner's network adapter arrives the weekend of 2026-12-12. Set up PS2Link + ps2client so the ELF loads over Ethernet and `SSPS2 STATS` lines stream to the PC. Measure on the console before any big rewrite.
4. **Performance, after measuring** (ranked in [docs/PS2_HARDWARE_GUIDE.md](docs/PS2_HARDWARE_GUIDE.md)): static world geometry as pre-built VIF packets run by a double-buffered VU1 program over PATH1 (librw-style). Then indexed T8/T4 textures, sorted by texture, with early uploads and mipmaps. Then remove `double` from hot paths (the EE emulates it in software) and keep DMA data cache-coherent (`SyncDCache`).

## Source map

- [room_render.cpp](room_render.cpp): texture decode, brush UVs, clipping, UV subdivision/recentering, projection, submission. `UvModes[]`, `CycleUvMode`, `UvModeLabel`.
- [runtime_render.cpp](runtime_render.cpp): play loop. D-pad mode switch, worst-frame tracking, `SSPS2 STATS` logging.
- [runtime_hud.cpp](runtime_hud.cpp) / [runtime_hud.h](runtime_hud.h): HUD and the FPS/mode label.
- [runtime_brushes.cpp](runtime_brushes.cpp): ramp experiment is brush entity 14 in camera sector 54. Byte-bounded brush mesh cache.
- [indexed_courtyard.h](indexed_courtyard.h): indexed courtyard textures and palette quantization.
- [courtyard_vu1.h](courtyard_vu1.h)/[.dsm](courtyard_vu1.dsm): VU1 readback route. VU1 data at EE address 0x1100c000, microcode at 0x11008000.
- [courtyard_xgkick.h](courtyard_xgkick.h)/[.dsm](courtyard_xgkick.dsm): VU1 XGKICK route. Regenerate headers with [regenerate-courtyard-vu.sh](regenerate-courtyard-vu.sh) after editing assembly.
- [RuntimeBuild.cmake](RuntimeBuild.cmake) selects the EE, VU1 readback, XGKICK or librw ramp. It also controls the optional room texture pack and authored shadow sampling.
- [courtyard_librw.h](courtyard_librw.h) submits the selected ramp packets. [runtime_particles.cpp](runtime_particles.cpp) draws weather and world effects. [runtime_models.cpp](runtime_models.cpp) renders animated actors and camera-facing surfaces.

## Build and test

Toolchain on the VM: EE GCC 15.2.0, PS2SDK 50896537637a35f7df44585803bbbc5026e65b23, gsKit 8ef73d05f022d14b3ded7c70cba670fe333ed61a. Export PS2DEV, PS2SDK and GSKIT and put the EE tools on PATH. See [README.md](README.md) for native entity code generation and [build-vorbis.sh](build-vorbis.sh) for audio.

~~~sh
cmake -S ps2 -B ps2/build \
  -DCMAKE_TOOLCHAIN_FILE="$PS2DEV/share/ps2dev.cmake" \
  -DSSPS2_RAMP_PATH=librw -DSSPS2_LIBRW_VU_DIR="$LIBRW_VU_DIR" \
  -DSSPS2_USE_ROOM_TEXTURE_PACK=ON -DSSPS2_ROOM_STATIC_SHADOWS=ON \
  -DPS2_VORBIS_PREFIX="$HOME/codex-work/ps2-vorbis-script-M9aU95/prefix"
cmake --build ps2/build --target serioussam-ps2 --parallel
ps2/pack-courtyard-iso.sh ps2/build/serioussam-ps2.elf "$FIXTURE" ps2/out/ssam-NEXT.iso SSAM_001.13 SSAM_001_13 "$LIBRW_LICENSE"
PCSX2_MEDIA=disc PCSX2_FAST_SMOKE=1 PCSX2_PLAY_SMOKE=hatshepsut \
  bash ps2/run-pcsx2-headless.sh "$BIOS" ps2/out/ssam-NEXT.iso /tmp/ssam-runs \
  'SSPS2 RUNTIME: PASS' 'SSPS2 PLAY: first-person model rendered'
~~~

On the VM, use `~/codex-work/ssam-librw-experiment/courtyard-build/live-librw` for the librw program and `courtyard-build/overnight/spawn-001.07/packed-fixture` inside that checkout for the Hatshepsut fixture. The fixture has the 116-texture `ROOMTEX.PAK`. The packer adds it at the ISO root. `ps2/pack-room-textures.py` builds it from captured native GS uploads.

- The runner needs PCSX2, Xvfb, xauth, xdotool, xwd. The ISO packer needs genisoimage. On the VM, xdotool and genisoimage aren't installed system-wide; their .debs are in `~/codex-work/x11-tools` and `~/codex-work/ss-iso-rrK20q/iso-tools`. Extract them and set PATH/LD_LIBRARY_PATH.
- Fixture (owner's private files, never commit): `~/codex-work/ps2-xgkick-clean-IxSbRa/extracted/Serious Sam PS2 XGKICK`, verified by its SHA256SUMS.txt. For a host run put the ELF beside the assets and omit `PCSX2_MEDIA`.
- PCSX2 creates blank (unformatted) memory cards, so mc0 writes fail in a fresh headless profile. Copy a formatted card into `$profile/memcards/Mcd001.ps2` before launch; Codex's save tests left some under `~/codex-work/ss-iso-rrK20q/save-runs/`. `strings` on the card image shows the log text.
- Fixed-camera PCSX2 baseline: 40 warm-up and 120 measured frames, whole scene about 30 FPS. Triangle counts are reliable in PCSX2; FPS is noisy.

## References

- [docs/PS2_HARDWARE_GUIDE.md](docs/PS2_HARDWARE_GUIDE.md): ranked hardware research with citations (GS precision, VU1 pipelines, DMA, caches, profiling).
- [librw](https://github.com/aap/librw) (reviewed at 18532c2) for a RenderWare-style VU1 pipeline. Read-only reference.
- The owner's PlayStation 2 folder in Drive has the EE, VU and GS manuals and the RenderWare PS2 guide. EE manual pp. 111–113 and VU manual pp. 52 and 196 cover GIF sync and XGKICK; EE manual p. 153 covers PACKED-mode Q.
- Hardware photos (.09: 1000004113.jpg, .11: 1000004111.jpg, PCSX2: 1000004112.png) are in the Codex workspace attachments.

## Log

- 2026-12-14 Codex. Verified 001.90A ISO, both PCSX2 music modes, two prior USB logs, level-end flush, decoder and heap measurements. Console test pending.

- 2026-12-14 Codex. Verified 001.90 disc plan and both release PCSX2 audio selections. Awaiting hardware.

- 2026-12-13 Codex. Built 001.89A with both upload formats. Verified the pack round trip, installer plan and Windows checksum. Hardware comparison pending.

- 2026-12-13 Codex. Verified both release audio modes and ISO. On two instrumented PCSX2 routes the 506 KiB zone covered all 17 door requests and the final chamber logged zero fallback decodes through pickup.

- 2026-12-13 Codex. Built 001.88 with selectable async and sync USB saves. Verified both modes in PCSX2 and exercised the worker under memory pressure. Physical A/B pending.

- 2026-12-13 Codex. Built 001.87 and verified both pacing modes, USB frame histories, assisted slowdown and PCSX2 Browser. Real PS2 pending.

- Codex. Verified 001.86 tick budget, assisted route and Browser screenshots. Physical acceptance pending.

- Codex. Verified 001.85 slot ownership, failure recovery, three assisted routes and clean ISO startup. Physical acceptance pending.

- Codex. Added startup input acknowledgement and first-write status in 001.84. Verified four startup cases with the release ISO.

- Codex. Fixed the 001.82A quantizer allocation, tested memory pressure before changing prefetch, validated pack padding and prepared 001.83 for hardware.

- Codex. Symbolized the physical 001.82A texture conversion failure against the saved hardware ELF.

- Codex. Verified both release images, compared the floor at fixed cameras and tested the sector 7 pickup under pressure. Hardware acceptance pending.

- Codex. Tested the 001.82A memory changes in PCSX2 with async prefetch and the pickup handler. The real console remains the acceptance test.

- Codex. Physical slim log 32cee9ac matches .81. Sector 33 async prefetch, 770048 B ready, 15 of 16 DOOR PACK loads from zone, 0 B reclaimed before sector 36, 12 texture reductions, fatal OOM in sector 7. All 18 interval writes met the ten-second threshold (37.5 to 61.5 ms each).

- Codex. USB log 313f9016 reached sector 7 with 14 allocation reductions, no switch to 4, fatal or exit. 73 of 76 slim interval writes were below ten seconds, consistent with .80. USB ISO matches .81, installed build unknown.

- Codex. Verified the 001.81 release ISO on the VM and the Windows copy against the recorded SHA-256. The owner confirmed the hardware run is pending.

- Codex. Replayed the sector 7 pickup under EE heap pressure and tested the pool lifetime, prefetch, and USB batching changes independently for 001.81.

- Codex. Applied the controller audit to the PS2 pad path and built 001.80 with the existing slim trace and texture guard.

- Codex. Extended block PCM reads to the 4:1 rain conversion and verified sample parity with the previous path.

- Codex. Added the slim USB profile and rebuilt the 001.78 disc with a fresh asset stage.

- Codex. Found queued null uploads in the physical 001.76 freeze log and restored EE payloads when gsKit had evicted their GS blocks.

- Codex. Added live entity identification and the pre-bind texture-source audit in 001.76.

- Codex. Batched USB trace writes and bounded repeat logging for the 001.75 sector 21 comparison.

- Codex. Extended the 001.73 USB diagnostic run with renderer, pool, heap and exit traces in 001.74.

- Codex. Added texture-upload tracing and game-loop timings to the 001.73 test disc.

- Codex. Added opt-in USB trace logging and the memory-card fallback on the 001.72 hardware test disc.

- Codex. Recorded the 001.71 console photos and marked the later texture corruption for a matched staging comparison.

- Codex. Packaged a controller-only 001.71 disc with the verified sector 33 staging list enabled.

- Codex. Tested retained approach payloads and the offline Pillar07 variant through the sector 9 to 33 transition.

- Codex. Identified the exact sector 33 entry reads and timed a matched incremental sector 9 staging comparison.

- Codex. Tested early sector 33 async arming, a Doors03-first ordering, and the verified TallColumn02 zone repack in 001.67–001.68.

- Codex. Traced sector 24 pack requests, compared sequential and prioritized async chunks at equal doorway readiness, and validated the reordered buffer byte for byte.

- Codex. Verified that 001.64 capped the local server across rendered frames, and compared corridor pacing, game-time advance, and doorway hitches with the weapon cache enabled.

- Codex. Reviewed the three gameplay audit documents and ran matched LOD, clipping, server tick, pool read, PCM, and level archive comparisons on 001.61–001.62.

- Codex. Replayed warm and cold Colt/knife switches on 001.60 and walked the opening ramp with both collision modes.

- Codex. Tested plane rejection and sqrtf separately and counted authoritative and prediction ticks in the 001.59 replay.

- Codex. Reviewed the v1/v2 audits and ran the isolated static-brush projection reuse comparison.
- Codex. Bound pool textures from the resident zone directly and verified the 001.57 replay before publishing its branch.
- Codex. Tested reserved-buffer asynchronous CDVD reads in 001.56, verified the loaded bytes, and exercised early-entry fallback.
- Codex. Isolated fallback stream work and tested the first preconverted pool textures.
- Codex. Captured the pool texture manifest, verified the repack and repeated the contiguous zone comparison with the run order reversed.
- Codex. Tested per-frame hitch capture and the limited pool prefetch experiment. Reviewed the v4 porting guide against the local EE toolchain and DMA path.
- Codex. Profiled 001.48 through the final chamber in PCSX2 and documented the exit and frame-time results.
- Codex. Verified cached ramp geometry and the librw MSCNT continuation with VIF1 source chains in 001.48.

- Codex. Measured mover and world clip cost and verified deferred particle mip evaluation over four disc boots (9856a52).

- Codex. Restored authored torch animation and verified corridor region reuse on the 001.37 disc in PCSX2 (c166136).

- 2026-12-11, Codex. Verified opening-fight audio and impact texture preloads across two fresh boots on 001.29 (f594c40).

- 2026-12-11, Codex. Added and verified the 001.25 reversible FX comparison in PCSX2 (fe05ed2).

- 2026-12-11, Codex. 001.24 reclaims EE allocation headroom and passes exact CD and virtual OPL HDD gameplay (6c0f192).
- 2026-12-11, Codex. 001.21 reduces first-play rain audio time and verifies both enemy materialization and purple bolts on the exact disc (29cc80d).
- 2026-12-11, Codex. 001.13 uses direct texture payload reads and passed the full intro, combat restarts, video modes and virtual memory-card log (254220b).
- 2026-12-11, Codex. 001.07 restored authored sky flares and camera-facing effects, verified cinematic and gameplay lightning, expanded the native texture pack, and stress-tested Hatshepsut on the VM (3df4f4d).
- 2026-12-11 – Codex restored Hatshepsut sky, materialization, lightning and visible enemies in .98. Verified the ISO in PCSX2 and added the EE research notes.

Newest first. One line per session: date, agent, what changed, commit.

- 2026-12-10, Codex: .19 adds a startup video mode comparison and HUD label. All three settings booted in PCSX2 and exercised cached VU1 (792b305).
- 2026-12-10, owner: opening-platform photo 1000004127.jpg shows UV +-1920 and VU1 active on hardware. Owner reports worse live appearance than in the photo. Owner confirmed SSAM_000.17. Enemy visibility on .18 is unconfirmed.
- 2026-12-10, Codex: traced ramp enemy rendering to the triangle budget and tested .18 model-budget sharing in PCSX2 (95ea95a).
- 2026-12-10, Codex: .17 cached centered ramp UVs, confirmed 24-vertex cached VU1 projection in PCSX2 and moved the HUD inward (ef4bebf).
- 2026-12-10, Claude: SSAM_000.16, UV +-1920 default and HUD BUSY time. PCSX2 disc run passes with all six modes.
- 2026-12-10, owner: .15 sweep photos. +-1920, 1024 and 512 clean; WHOLE+SHIFT streaks. +-1920 runs 30 FPS.
- 2026-12-10, owner: SSAM_000.15 on a real PS2 via OPL, UV 1920 removes the ramp streaks. Memory card log not produced.
- 2026-12-10, Claude: SSAM_000.15, trace log saved to the memory card for OPL testing without a network adapter. Verified in PCSX2 from disc with a formatted card and a full D-pad sweep.
- 2026-12-10, Claude: built SSAM_000.14 with the runtime UV sweep, HUD FPS label and STATS logging (feb7702). Turned this file into the shared handoff and added the hardware guide in docs/.
- 2026-12-10, Claude: texel subdivision and recentering, SSAM_000.13 (b3aab19).
- Before 2026-12-10, Codex: .09–.12 ramp experiments, VU1 readback and XGKICK paths, handoff (2a152cb).

- 2026-12-14 Codex. Verified 001.90B release ISO and PCSX2 startup, movement, USB and exec_osd. Separate assisted geometry test reached sector 7, pickup and simulated level-end save. Five room-pack tests and synthetic allocation failure checks passed.

- 2026-12-14 Codex. Verified 001.91 ISO and both PCSX2 release startup paths through gameplay and exec_osd. Real console comparison pending.

- 2026-12-14 Codex. Verified 001.91A release, both assisted PCSX2 renderer runs, GS dump capture and separate injected FINISH timeout on virtual USB. Console testing pending.
