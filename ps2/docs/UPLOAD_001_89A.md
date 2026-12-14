# 001.89A upload comparison

Disc `SSAM_002.89` · branch `ps2-hatshepsut-001.89a` · code `52a2630c98`

The numeric ID lets this disc coexist with SSAM_001.89. Use the on-screen 001.89A version and the USB log header to distinguish them.

## Real PS2 test

1. Start with **Square**. Look for **Upload SWIZZLED** and green **ASYNC / USB**. Leave the shoulder buttons released. Keep FX Lite in both runs.
2. Follow the same route from the courtyard through the temple floor, doorway, pool and sector 7. Watch the FPS counter, floor tiles, column artwork, ivy, sky and pickup. Note any scrambled pixels, seams, color changes, stutters or missing text.
3. When done press Start once. The existing BIOS handoff is unchanged. After shutdown, save `SSAM/SSPS2LOG.TXT` as `001.89A-swizzled.txt` before another logged boot replaces it.
4. Hold **Circle first**, then press **Square** while holding Circle. Verify **Upload LINEAR** and **ASYNC / USB**. Repeat the route and save `001.89A-linear.txt`.

X or timeout leaves logging off. Triangle with Square changes the USB writer, R2 changes audio and L2 changes pacing. Keep these settings the same for both runs.

## How the comparison works

Both packs share the 001.89 entry table, palettes, zone and byte offsets. The alternate pack stores 29 pre-swizzled 128×128 indexed images. For these full-size uploads only, the renderer checks the queued transfer for the correct target, format, direction and dimensions. It changes the transfer to 64×64 CT32 while retaining normal T8 sampling and CLUT handling. Low-memory reductions use inverse addressing and linear uploads. If the expected packet is missing, the renderer restores linear pixels before DMA.

Both modes initialize the VRAM pool on an 8 KiB boundary. Individual blocks retain gsKit placement to avoid padding every texture. Non-fogged rendering starts with fog disabled. Existing UI and flare clamping, authored world clamp flags and tiling remain. The prefetch path already uses 128-byte-aligned storage and nominal spin. Both HUD font atlases load after world reset and stay in the HUD cache.

Compare UPLOAD MODE, FIRST UPLOAD and UPLOAD END. The fast and linear counters count eligible full-size uploads. aligned8k counts page-aligned destinations. reduced counts swizzled source reductions. fallback counts unexpected packet layouts. bind_us measures EE work while queuing uploads and excludes subsequent GS completion. Compare actual frame, room and hitch timings across equivalent runs. No hardware speedup is assumed.

## Repack

Run `python3 ps2/pack-room-textures.py ROOMTEX.PAK ROOMSWZ.PAK --swizzle` on the verified 001.89 linear pack. Include both files with the release ELF. The swizzled pack SHA-256 is `be8af277184bee1ed3ba193f48ea73f4fc777a255bb4e89857133a0963d1ccb4`.

## Verification

ISO SHA-256 `d209b07205548bbee13e7150d8d4f3ad8dfebeb185a93c623294b3b8edfd1995`. The installer dry run checked all 141,249 sectors. The clean executable and both complete packs were located inside the image. The Windows checksum matched. All five host pack tests passed and an independent inverse permutation reproduced the entire 001.89 pack byte for byte.

Both release runs booted in PCSX2, performed 35 eligible uploads in the selected mode and saved through exec_osd. Separate instrumented routes reached sector 7 and the pickup with zero chamber decodes and zero packet fallbacks. The swizzled route counted 148 CT32 transfers and one linear transfer. Runtime-generated indexed textures remain linear. The conventional route counted 149 linear transfers. EE bind totals were 3,095 and 3,046 microseconds respectively, with no established speed gain. The overlay stayed readable. The temple views differed in brightness and animation timing, so check those on the console. Start behavior is unchanged.
