# Hatshepsut 001.86

Disc `SSAM_001.86`, branch `ps2-hatshepsut-001.86`, code `1bc77a015e`. ISO SHA-256 `204cdbcd9e8fb46e93cdf24d63200803b025fbd2ff2a896dd984c4047e3628ee`. The installer dry run verified 138,345 sectors. The Windows copy matched the VM. The VM release folder is `~/codex-work/ssam-librw-experiment/courtyard-build/overnight/release-001.86/release`.

## Console test

Press Square for the default slim USB log. Check for green LOGGING ON and Combat pacing 2 ticks. Play through the courtyard fight and the temple entrance with default settings. Watch enemy speed, responsiveness, music during combat and whether the fire animates. Press Start after dying and check whether the PS2 Browser appears. Save `SSAM/SSPS2LOG.TXT` before the next launch. For comparison, hold L2 before pressing Square at startup. Release both when SLIM is accepted. This selects the original pacing and collision settings and omits the new audio warmup. Start uses the same exit path in both modes.

## What changed

The 001.85 hardware log DD334EA9 reached eight simulation ticks on one rendered frame. The original timer already limited catch-up to five timer calls. Calls, server actions and processed simulation ticks are different counters. The default now budgets two timer calls, two local server actions and two processed simulation ticks per gameplay frame. Whole excess timer intervals are dropped. Previously queued actions stay in sequence for the next frame. Session setup, network games, demo playback and game loading are outside the normal gameplay budget.

At 20 simulation ticks per second, two ticks cover 100 ms. Below 10 rendered frames per second for sustained periods the game can slow down. The slim log includes sampled game and wall time, peak ticks, dropped timer intervals and deferred stream work. The counters include loading stalls. Compare game_ms and wall_ms within the same sample. Clip time is part of mover time.

The emulator identified entity 1458 as a Headman named ARocketman BlDf. Enemy AI and collision remain active. The optimized mode uses the existing conservative polygon plane rejection and single-precision collision square root. It also decodes the first stereo sample of a paused Vorbis music stream in advance and replays that sample when mixing starts. This moves initial decoder work to startup. It cannot remove every audio or file read stall.

Start finishes engine and log shutdown, then requests the PS2 Browser through the SDK's ExecOSD. The last USB line should be `SSPS2 EXIT: stage=exec_osd`. It marks a handoff request. Only the screen can confirm the result.

## Test method

A separate instrumented executable inserted ten 240 ms waits before processing gameplay. The original mode processed 2, 5, 5, 4, 6, 5, 5, 5, 5, 5 ticks. The optimized mode processed two every time. An assisted route with 704 KiB held, changed settings, scripted movement, invulnerability and scripted pickup reached sector 7, equipped and fired the shotgun. The release image contains none of those test controls. PCSX2 timing cannot establish PS2 frame rates or controller feel.

The clean release took Start at 100 health. A separate assisted run set player health to -5 and pressed Start. Both virtual FAT32 files contained the final exec_osd marker after emulator shutdown. In both cases PCSX2 reported a rom0:OSDSYS ELF lookup warning and an OHCI DMA error during reset, then screenshots showed the PS2 Browser with memory card icons. These checks do not establish the result on OPL hardware. The negative-health case exercised the exit path without recreating a full fatal encounter.
