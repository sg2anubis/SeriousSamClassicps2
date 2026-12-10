# Serious Sam PS2 handoff

Continue The First Encounter PS2 port on the [ps2-engine-bringup branch](https://github.com/sg2anubis/SeriousSamClassicps2/tree/ps2-engine-bringup) of sg2anubis/SeriousSamClassicps2. Start with the hardware texture streaks in the opening Hatshepsut courtyard. Keep the Dreamcast repository read-only. [PORT_PLAN.md](PORT_PLAN.md) describes the original milestones.

## Reproduction on PS2

Start Hatshepsut, skip or finish the intro, and look straight up the first stone ramp from the opening platform. The ramp and the rails are present on the real PS2. The floor texture stretches into long streaks that follow the ramp's perspective. A wall band also appears stretched in the hardware photos. Uniform fine lines across the photograph may be display moiré. The perspective-aligned streaks are the symptom to investigate.

| Disc ID | Renderer for the ramp | Courtyard format | Result |
| --- | --- | --- | --- |
| SSAM_000.09 | VU1 transforms the 12 vertices, then EE reads them back and submits via GIF Path 3 | 8-bit indexed for selected textures | Good in PCSX2, streaks on the real PS2 |
| SSAM_000.11 | VU1 transforms and projects fully visible triangles and sends the packet directly to the GS via XGKICK | Same 8-bit indexed set | Good in PCSX2, streaks on the real PS2 |
| SSAM_000.12 | Same VU1 readback renderer as .09 | Direct 16-bit color for previously indexed courtyard textures | PCSX2 verified. The user replied “same” after .12 was suggested, which likely means the streaks remained. Confirm the disc ID before treating that as definitive. |

The user also confirmed older builds look like our captures in their own PCSX2 setup. The behavior occurs in two different GIF submission paths on hardware. Start with the shared texture-coordinate, GS texture sampling, or texture-data setup. The hardware report does not yet establish which field or stage is responsible. Keep the camera and display chain fixed for hardware comparisons.

Suggested first isolation pass:

1. Reproduce with the EE-only ramp path and direct 16-bit textures. Compare from the opening platform and on the ramp.
2. Add a diagnostic for one ramp material that varies one GS setting per build. Test nearest versus linear filtering, bounded positive texture repetitions versus the current coordinates, and an explicit draw with a known checker texture. Compare to the existing GS checker probe before changing global rendering state.
3. Inspect the values actually sent to the GS for ST, Q, TEX0, TEX1, CLAMP, and texture buffer width. Check wrap behavior at negative and large coordinates. Register packing and texture upload layout are shared across the two paths.
4. Use the hardware result as the acceptance check. Keep the PCSX2 fixed-camera baseline to detect regressions while testing each change.

## Current source and build

- [room_render.cpp](room_render.cpp) decodes textures, computes brush UVs, clips and projects triangles, and submits geometry. The selected material is Hatshepsut's Floor1.tex.
- [runtime_brushes.cpp](runtime_brushes.cpp) limits the experiment to brush entity 14 in camera sector 54 of Hatshepsut. The rails are separate brushes. The brush mesh cache is byte-bounded and uncached meshes reuse decoded textures.
- [indexed_courtyard.h](indexed_courtyard.h) defines the selected indexed textures and palette quantization.
- [courtyard_vu1.h](courtyard_vu1.h) and [courtyard_vu1.dsm](courtyard_vu1.dsm) implement the readback route. The EE-mapped VU1 **data** address is 0x1100c000. 0x11008000 is microcode memory.
- [courtyard_xgkick.h](courtyard_xgkick.h) and [courtyard_xgkick.dsm](courtyard_xgkick.dsm) implement direct submission. Clipped geometry uses EE clipping and can still submit via XGKICK. The probe drains queued Path 3 work before Path 1 and fences packet reuse. The extra waits are part of the measured cost.
- [RuntimeBuild.cmake](RuntimeBuild.cmake) exposes three ramp paths and the direct-color diagnostic. The default is the .11 route. Regenerate the checked-in microcode headers with [regenerate-courtyard-vu.sh](regenerate-courtyard-vu.sh) after editing the assembly.

Configure on Ubuntu with PS2DEV, PS2SDK and GSKIT exported and the EE tools on PATH. The VM's installed toolchain uses EE GCC 15.2.0, PS2SDK 50896537637a35f7df44585803bbbc5026e65b23, and gsKit 8ef73d05f022d14b3ded7c70cba670fe333ed61a. See [README.md](README.md) for native entity code generation and [build-vorbis.sh](build-vorbis.sh) for the optional audio dependencies. The existing VM Vorbis prefix is under ~/codex-work/ps2-vorbis-script-M9aU95/prefix.

~~~sh
cmake -S ps2 -B ps2/build \
  -DCMAKE_TOOLCHAIN_FILE="$PS2DEV/share/ps2dev.cmake" \
  -DSSPS2_RAMP_PATH=xgkick \
  -DSSPS2_COURTYARD_DIRECT16=OFF
cmake --build ps2/build --target serioussam-ps2 --parallel
~~~

Use SSPS2_RAMP_PATH=readback for .09 and .12, or ee for the pure EE comparison. Enable SSPS2_COURTYARD_DIRECT16 for the .12 test. The original artifacts used the VM Vorbis prefix via -DPS2_VORBIS_PREFIX.

Use your own fixture files beside the ELF for a host filesystem or USB test. The tested fixture has 1_00c.gro, 1_00c_scripts.gro, 1_00_music.gro, audsrv.irx, runtime-world.txt containing 01_Hatshepsut.wld, and Levels/01_Hatshepsut.wld. On the VM, the exact clean extracted fixture is ~/codex-work/ps2-xgkick-clean-IxSbRa/extracted/Serious Sam PS2 XGKICK. Its SHA256SUMS.txt verifies the contents. Package with [pack-courtyard-iso.sh](pack-courtyard-iso.sh). The CD path has its own expected asset names and packages the WLD as LEVELS.GRO.

~~~sh
ps2/pack-courtyard-iso.sh ps2/build/serioussam-ps2.elf "$FIXTURE" /tmp/ssam-ramp.iso SSAM_000.13 SSAM_RAMP_TEST
PCSX2_MEDIA=disc PCSX2_FAST_SMOKE=1 PCSX2_PLAY_SMOKE=hatshepsut \
  bash ps2/run-pcsx2-headless.sh "$BIOS" /tmp/ssam-ramp.iso /tmp/ssam-runs \
  'SSPS2 RUNTIME: PASS' 'SSPS2 PLAY: first-person model rendered'
~~~

The runner requires PCSX2, Xvfb, xauth, xdotool and xwd. For host filesystem runs put the rebuilt ELF in the fixture beside the assets and omit PCSX2_MEDIA. The repository contains source and build procedures. The existing tests used privately supplied game files and a BIOS dump, and those stay with the owner.

## Evidence and references

- The fresh .11 ISO was installed from virtual FAT32 USB to an emulated APA HDD with ps2-usbhdl and booted via OPL 1.1.0. It reached the courtyard and logged that eight VU1-projected ramp packets were verified. The .12 ISO passed the installer parser and was booted directly in PCSX2. Images, logs, captures and in-progress experiments are in ~/codex-work and the Windows workspace outputs folder. VM pointer files include ps2-xgkick-courtyard-current.txt, ps2-xgkick-clean-iso-current.txt, ps2-courtyard-ct16-hw-current.txt and ps2-vu1-courtyard-current.txt.
- The fixed-camera PCSX2 comparison used 40 warm-up frames and 120 measured frames. Whole-scene FPS stayed near 30. EE timer ticks per ramp pass were about 10,237 for the EE baseline, 14,091 for VU1 readback, and 31,348 for XGKICK including the queue flush and waits. The direct GS path submitted the selected 12 vertices every measured frame. In two comparisons, 407 of 67,200 pixels in the ramp and rails crop changed by at most 8 counts per channel.
- Original hardware photos are in the Codex workspace attachments. The .09 photo is 1000004113.jpg. The .11 photo is 1000004111.jpg, and 1000004112.png is the PCSX2 comparison. Use the user's PlayStation 2 folder in Drive for the PS2 SDK manuals and samples and RenderWare references. EE User’s Manual pp. 111–113 and VU User’s Manual pp. 52 and 196 cover GIF synchronization and XGKICK. The public [librw source](https://github.com/aap/librw) was reviewed at 18532c2 as a read-only reference. Keep the supplied manuals, samples and SDK archives in the owner's storage.
