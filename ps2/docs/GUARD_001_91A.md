# 001.91A · Graphics wait diagnostics

Disc `SSAM_002.91` · release code `237cb82e36` · branch `ps2-hatshepsut-001.91a`

ISO SHA-256 `42445d62f504d938b3633fab82b10faef58f3aed145fc48f6633c752adb94a25`

## Console comparison

1. Press Square for **EE**. Confirm the renderer and green ASYNC USB logging indicator.
2. Repeat the 001.91 route, especially the combat in the torch corridor. Note any freeze, missing flame or visible rendering corruption. When done, save the USB log.
3. On the same disc, hold D-pad Down before pressing Square for **VU1**. Check the selection, then release both buttons. Repeat the route with other settings unchanged. The VU1 HUD label only appears when a frame actually uses VU1.
4. If the game exits unexpectedly, save SSAM/SSPS2LOG.TXT before another boot. Look for GPU STOP and GPU REGS. If it freezes, a picture of the HUD and a note about continuing sound are useful. The preceding run is normally preserved as RUNnnnnn.TXT on the next logged boot.

## What changed

EE is now the default. SPU2, IMA, SWIZZLED, ASYNC and FX Lite keep their previous defaults. The build keeps the 001.90B memory diagnostics. The VU1 test still offloads eligible room geometry and the ramp. No new double buffering or vertex compression was introduced.

The game links bounded GS FINISH, GIF DMA and vertical sync waits ahead of gsKit's archive definitions. The fast DMA wait covers the configured GIF channel. VIF1 has separate bounded waits, including a pre-submission idle check. Fire refresh and binding check for VIF1 and PATH1 completion in VU1 mode. The VIF packet capacity check includes vertex padding and command overhead. A failed guarded wait records the stage and hardware registers, attempts a trace flush and requests the PS2 Browser without sending further draws. This can end the session. It cannot recover a CPU lock, a stalled USB writer or a BIOS handoff failure.

GPU ENTER, GPU MARK and GPU LIVE track sectors 21, 13, 9 and 33. Markers record the first occurrence of each stage per sector visit to limit logging cost. The presence of two stages in the same visit does not by itself establish a simultaneous transfer. Missing final log lines remain possible if the system stops between USB writes.

## Verification

The installer dry run verified all 191,930 sectors. The embedded executable, texture packs, music pack, audio module and sound bank matched the build inputs. Linked disassembly showed calls to the guarded FINISH and DMA waits inside gsKit queue submission, and guarded DMA and vertical sync waits during flip. A separate fault build forced a FINISH timeout at frame 48. The virtual USB log contained GPU STOP, GPU REGS and worker drain. This injection is absent from the release ISO. Five room pack tests passed.

[Regression harness](../tests/pcsx2/README.md) at commit eeb4881. The two assisted release runs entered sectors 21, 13, 9 and 33, logged the fire upload, saved four GS dumps each and reached exec_osd with zero reported line drops. The VU1 run submitted 52,286 static triangles. Frame 654 in sector 13 recorded VIF1 idle, fire refresh, bind and presentation in order. EE submitted zero VU1 triangles. The emulator does not establish the cause of the prior console hang. The camera turns and assisted positions do not reproduce the exact console combat scene. Physical console testing remains pending.
