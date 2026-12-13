# 001.87 unified diagnostics

Disc `SSAM_001.87` on branch `ps2-hatshepsut-001.87`, code `224e825b66`. The ISO SHA-256 is `1645b3a896d669235a697845fe73f7b68689f7058867d47d17484b99e2b09dfc`.

## Real PS2 test

1. Hold **Square** until **UNIFIED selected** appears. Release it and look for green **[ LOGGING ON ] UNIFIED / USB**. Yellow indicates memory card fallback. If startup stalls, record the last numbered step and the pacing line.
2. Follow the same route from the courtyard through the temple to the sector 7 pickup. Check FPS at the entrance, near the fire and during combat. Note audio skips, stalls or a death and checkpoint reload.
3. Press **Start** once when finished. Note whether the Browser appears or the display stays black. Keep the USB drive connected through shutdown. Copy `SSAM/SSPS2LOG.TXT` before another logged boot.
4. Repeat with **X** or no button for an unlogged comparison. Keep the same graphics settings and route. For a pacing comparison use **L2 + Square** and check for **original**.

## How to read the log

The first small write confirms the log destination. Gameplay keeps a 48 KiB rolling text buffer and the last eight timing samples in RAM. Older messages can expire. Once the eight slots are full, one frame of at least 350 ms or three consecutive frames of at least 150 ms trigger a save. The next save requires ten consecutive frames below 150 ms and a 30-second cooldown since the previous trigger.

Look for `HISTORY` and `FRAME`. Frame duration is in milliseconds. Component timings are microseconds and can overlap. The write follows the captured frames. Its own cost appears on a later flush as `USB WRITE`. A freeze can lose unsaved data. Start saves the gameplay summary before teardown and the final stages before the BIOS call. Error paths can also save. `exec_osd` records the attempt to open the Browser. Only the actual display confirms success.

The experimental 001.86 music preload was removed after Square stalled on hardware and L2 + Square booted. The cause remains unconfirmed. Square retains the two-tick cap and collision optimizations. The BIOS handoff is unchanged.

## Verification

The installer dry run verified all 138,345 sectors. The embedded ELF matched the clean build. Host tests covered threshold boundaries, cooldown and recovery. In PCSX2 the final disc booted with both Square and L2 + Square. Both virtual USB files had one slowdown history, an exit history and the BIOS handoff marker. The Square run showed the live FPS overlay and the Browser after Start.

In a separate instrumented build, ten injected delays in sector 21 produced one slowdown save after frames of 315, 325 and 309 ms. An earlier assisted route before the eight-sample startup guard reached sector 7 under 720,896 bytes of extra memory pressure and switched to the shotgun. The release contains no test controls. Emulator timings do not establish hardware performance or the cause of the slowdown.
