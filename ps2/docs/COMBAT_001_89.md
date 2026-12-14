# 001.89 Hatshepsut hardware test

Disc `SSAM_001.89` · branch `ps2-hatshepsut-001.89` · code `5022f78d70`

ISO SHA-256 `c386e1b3045dfeb031813cbfffdc9a51288754c7b5f79960154abbb16784bf2e`

## Test on PS2

1. Hold **Square** at startup. Release on selection. Check for **8 effects + music** and green **[ LOGGING ON ] ASYNC / USB**. Leave L2 released and keep FX Lite for the first test.
2. Play through the courtyard and fight in the temple. Check for audio skips or missing sounds during the first attacks. Watch the FPS counter and note the biggest pauses.
3. Check the doorway floor, column artwork, ivy edges and sky. Enter the pool room, then reach sector 7 and try the pickup during combat. Note any texture corruption, missing effects, or delay on the first switch.
4. Press Start once when finished. The BIOS handoff is unchanged. After shutdown, save `SSAM/SSPS2LOG.TXT` as `001.89-square.txt` before the next logged boot, which replaces it.
5. For an audio comparison, hold **R2 first, then Square**. Check for **original** audio and **ASYNC** logging. Repeat the same route and save a separate log. This keeps the new textures and lighting while restoring the earlier audio behavior.

Triangle + Square still selects synchronous USB. X or timeout leaves USB disabled.

## What changed

- The 506 KiB prefetch zone covers 30 texture variants. Prioritize the doorway, preserve the 001.88 prewarm IDs and keep up to 512 KiB through the temple trim. The emergency allocator can still release pages.
- Twelve 128×128 textures use indexed color with a 256-entry palette. Palette creation keeps pixels on their original side of the GS alpha test. All three alpha masks passed a texel-by-texel comparison. Check color banding and edges on a TV.
- Added packed variants for sector 7 enemies, effects, pickups, HUD and level surfaces. A pack hit can still require a disc read.
- FX Lite applies the temple brightness floor to sector 24 and other listed interiors where each ambient RGB channel is below 32.
- The default mixer selects up to eight loudest PCM effects when overloaded. Music and encoded streams are exempt. Unselected effects advance through delay, pitch and looping. Optional preloads leave 128 KiB of PCM cache space. A memory retry can release large idle sounds first. This remains software audio.
- Compare `AUDIO`, `PREWARM`, `AUDIO END`, `COST`, `DOOR PACK`, `POOL MISS`, `LIGHT STATE`, `CHAMBER`, `CHAMBER DECODE` and `USB WRITE` lines with 001.88. The chamber totals include pickup and HUD work. A triggered slowdown save is followed by its timing record on the next flush.

## Repack

Use the verified 001.83–001.88 ROOMTEX.PAK and the matching owner-supplied 1_00c.gro. The output path must be new.

~~~sh
python3 ps2/pack-room-textures.py old/ROOMTEX.PAK new/ROOMTEX.PAK --gro old/1_00c.gro --hatshepsut-combat
~~~

Expected ROOMTEX.PAK SHA-256 `ab049972f95b4c672078696a69bdfd68c508dcea6212ff08a94c5afb7e3a2f8c`. Keep the executable and pack together.

## Verification

The installer dry run covered 138,870 sectors. The release image contains the clean ELF and verified 158-entry pack. The Windows and VM ISO hashes matched. Host tests covered palette masks, layout, stable IDs, voice selection, delay, pitch, loops and end-of-sample behavior.

Separate instrumented PCSX2 tests used the release pack, forced movement and ten looping test effects. Both the normal route and the route with 720,896 bytes of extra heap pressure served 17 doorway requests from memory with zero reported pool misses. Sector 24 logged floor 64. Sector 7 reported 24 packed reads and zero fallback decodes on each route. The switch to the shotgun took 18–19 ms in these two runs, down from about 337 ms before packing the remaining pickup and room textures. Under forced concurrency the mixer saw 11–12 effects and exercised the eight-effect limit.

The test route still had an 883–900 ms entry hitch in PCSX2 with 17 reads on that frame. Console performance requires hardware testing. The test route does not reproduce every enemy wave. The release has no teleport, forced allocation or sound test hooks.

Both release audio modes reached gameplay and the BIOS handoff in PCSX2 with complete USB exit records and no dropped lines. Square loaded 23 opening and five optional sounds, adding 104,258 bytes. R2 + Square loaded the opening set only. Peak effect counts are collected only with the cap enabled. The initial memory retry still releases idle PCM and can lead to later audio reads. Check sound cost and audibility in real combat.
