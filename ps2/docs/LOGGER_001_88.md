# 001.88 USB logging comparison

Disc `SSAM_001.88` · branch `ps2-hatshepsut-001.88` · code `d54f73e5e2`

ISO SHA-256 `1ea4fcbdc6feaf2019225690cb8c773ad40f423292ebd3548c6ca2a91c166f09`

## Hardware test

1. Hold **Square** until ASYNC is selected. Release it. Check for green **[ LOGGING ON ] ASYNC / USB**. If startup stalls, note the last on-screen step.
2. Use the same graphics settings and follow the same route through the temple and sector 7 in both runs. Watch for stutters when entering rooms, combat slowdowns and audio interruptions. Press Start once at the end. Note whether the Browser appears.
3. After shutdown copy `SSAM/SSPS2LOG.TXT` to `001.88-async.txt`. **Another logged boot replaces the USB file.**
4. Hold **Triangle first**, then press **Square** while holding Triangle. Check for green **[ LOGGING ON ] SYNC / USB**. Repeat the route and save `001.88-sync.txt`.
5. Leave L2 released for both runs. L2 changes simulation pacing. X or timeout leaves USB logging off. A memory card fallback or a switch to synchronous writes invalidates the async comparison.

## Interpreting the results

Both arms use the 001.87 gameplay settings, HUD and slowdown thresholds. Both also save near capacity (14 KiB) so the smaller buffers can keep up with long sessions. A boot write checks USB and creates the log. Startup, exit and caught error saves remain synchronous.

Find `LOGGER` to confirm the selected writer. Each `USB WRITE` records the frame and sector at submission, bytes and reason. Compare `main_us` (time to submit or perform the write) with `io_us` (elapsed time inside the writer, including waits). These fields are in microseconds. The timing line is stored with the next batch. Check the cumulative dropped byte and line counts plus busy saves at exit. A short submission does not rule out contention with game I/O.

The worker runs at EE priority 96 using an 8 KiB stack. The game fills one of two 16 KiB buffers while the worker owns the other. The main thread checks for a dormant worker before reusing the buffer. If USB fails, the card snapshot includes the failed batch and current buffer. Exit waits for any outstanding write before deleting the worker. A hard freeze or stuck device can still prevent the final save. The 001.87 Start handoff and room rendering code are unchanged.

## Verification

The installer dry run verified all 138,346 sectors. The embedded ELF matched the clean build. A host harness exercised busy submission, restart, exit drain, worker startup failure, USB failure, card ordering and overflow with a simulated kernel. A separate instrumented PCSX2 route under 720,896 bytes of extra memory pressure reached sector 7, switched to the shotgun and completed two async saves with zero dropped lines.

In PCSX2, the release ISO showed the green confirmation for each mode. At sector 54 the async run reported 1 microsecond to submit 5,309 bytes and 98,147 microseconds in the worker. The sync run reported 56,914 microseconds on the game thread for 5,377 bytes. These are individual emulator measurements. Actual PS2 performance and the Start black screen remain open.
