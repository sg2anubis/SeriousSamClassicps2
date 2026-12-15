# 001.90A • Music streaming, USB history and memory measurements

Disc `SSAM_002.90` • branch `ps2-hatshepsut-001.90a` • code `c8d2d1a1cc`

ISO SHA-256 `52c8c51731ed2423e923858439ba459f6d2c500251554b58666a25abccce3fef`

## Test on a real PS2

1. Press **Square** for IMA stereo music, SPU2 effects, SWIZZLED uploads and ASYNC USB. Check the confirmation and green logging indicator. Release the buttons. Keep FX Lite enabled.
2. Listen for gaps, pitch, stereo balance, missing instruments and changes between tracks. Play the courtyard fight, cross the doorway, enter the pool and continue through sector 7. Note any new stalls or visual glitches.
3. If the level ends or restarts, allow the save to complete. Press Start once to end the session. Let the USB device finish writing before disconnecting it.
4. For a comparison on the same disc, hold **Select** first and press **Square**. Check that the music selection says Vorbis. Keep R2 released in both runs so the effects stay on SPU2. R2 selects the older PCM effects mode independently.

The latest logged boot writes `SSAM/SSPS2LOG.TXT`. On the next logged boot, the old file moves to the next unused `SSAM/RUN00001.TXT`, `RUN00002.TXT` and so on. Check the ARCHIVE line for the previous filename. If the archive rename fails, the logger appends to the existing file. These protections apply to USB. The emergency memory card snapshot still uses one file.

Within a boot, RUN SAVE marks a boundary in the same log. Level end, level change, death, checkpoint reload and restart trigger a flush. Periodic saves also run every 360 rendered frames. A crash or power loss can still lose the last unflushed frames. Use the newest 001.90A log to check the build ID. Do not boot an earlier build with logging enabled until the latest file has been copied because older builds truncate it.

## What to compare

- MUSIC shows decoder selections, decoded stereo frames, page requests, read-ahead, demand waits and errors. TRACK shows how legacy MP3 names resolve to the actual assets. Vorbis stays available for comparison and for missing pack entries.
- TIMER separates the mixer from network work. Decode includes the stream read or demand wait, so the two values overlap. TIMER END counts calls taking at least 50 ms and records the maximum time across all measured frames.
- ALLOC reports wrapped allocator requests, frees, requested bytes, failures, and independent peaks for frame calls and frame bytes. These counts exclude startup and are not a measure of live memory. Internal allocator calls may bypass linker wrapping.
- HEAP SNAP measures the free space already managed by newlib. The largest free chunk includes allocator overhead. A request may also use uncommitted memory, so this is not the largest guaranteed successful allocation. Fragmentation is the percentage of free bytes outside the largest chunk. A value of -1 means the bin walk did not match mallinfo and should be ignored. Compare snapshots before and after pool release, on texture allocation failures and at sector 7.

## Build and checks

Use the 001.90 fixture with the same SPU2 bank, private AUDSRV.IRX, original MUSIC.GRO source and both texture packs. Run `python3 ps2/pack-music.py 1_00_music.gro MUSIC.PAK` with a new output path on Ubuntu with cc and libsndfile.so.1. The pack contains 55 stereo tracks at 22,050 Hz. Each 2,048-byte IMA block holds 2,041 stereo frames. Each playing decoder uses two 16 KiB pages. Music and pool prefetch coordinate use of the optical read channel.

The generated MUSIC.PAK SHA-256 is `c6e55bd4b00329f8e7d70dec235bd97bdfebe9d20b3a6bae2c867cbc7f0b501c`. Use the ordinary pack-courtyard-iso.sh with volume SSAM_HAT_90A. Keep game files local.

All 102,769,344 decoded stereo frames matched libsndfile's decode of the packed IMA data. This checks the decoder, not fidelity to the original lossy Vorbis tracks. Five room pack tests passed. The disc installer dry run verified 191,925 sectors. The release ELF, both music formats, sound bank, audio module and both texture packs were checked inside the ISO.

## Emulator results

Two short PCSX2 release runs used SPU2, ASYNC USB and SWIZZLED. IMA played 238,525 stereo frames with 15 of 17 reads prefetched, two demand waits and zero music errors. The largest timer measurement was 4.336 ms in IMA and 174.257 ms in Vorbis. These courtyard checks covered 172 and 160 rendered game-camera frames on slightly different routes. They do not establish console performance. Both logs reached exec_osd with zero dropped lines. Both prior virtual USB logs survived under RUN00001.TXT and RUN00002.TXT with byte-for-byte matches. The emulator used a null audio backend. Physical listening, timing and browser return remain unverified.

A separate instrumented run traversed the pool, reached sector 7 and exercised the pickup. A simulated game-finished signal produced RUN SAVE at frame 1699 and a completed USB boundary write. It recorded 119 of 122 music reads ahead, zero music errors and a 5.059 ms peak timer call. The 518,272-byte pool release increased total free space from 1,372,968 to 1,891,240 bytes while the largest free chunk remained 272,656 bytes. All reported free-bin totals matched newlib. Test controls are absent from the release image.
