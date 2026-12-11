# librw ramp replay

This PS2 executable renders the opening Hatshepsut ramp floor through
librw's native PS2 renderer. The port captures eight UV-corrected
triangles in camera space at the opening viewpoint and copies the
decoded 128×128 floor texture. librw receives an atomic with a
textured mesh, converts the raster, and submits VIF and VU1 work.
The replay uses a fixed camera and ignores controller input.
Keep the private capture, generated include and game assets out of Git.

## Capture and build

1. Configure the regular PS2 target with
   `-DSSPS2_CAPTURE_LIBRW_RAMP=ON`, build the ELF and run Hatshepsut
   from PCSX2 host storage. The first qualifying frame writes
   `ramp-capture.bin` next to the ELF and emits `RW CAPTURE DONE 24`.
   Use a separate copy of the fixture directory. The option defaults
   to OFF.
2. Check out librw at `18532c2e13efbc1aa43f0b00b4459831f9414de0`
   and freesce at `7ac3d873b54432ecb78e9de631f043ba5629c207`.
   Build freesce into its local `dist` directory. The ELF only
   needs the EE toolchain and libraries, so the freesce build can
   skip SKY and the IOP compiler.
3. In librw, run `premake5 gmake --freesce`, then
   `make -C build librw config=debug_ps2` with `FREESCE` pointing
   to the staged SDK and `FREESCE_GCC` pointing to its `ee/gcc`.
4. Run `bash ps2/experiments/librw/build-ramp.sh LIBRW_ROOT FREESCE_ROOT RAMP_CAPTURE BUILD_DIR`.
   The resulting ELF includes the ramp fixture and boots on its own.
5. To recreate the CD, copy the ELF into an empty staging directory
   as `SSAM_000.90`. Add `SYSTEM.CNF` with
   `BOOT2 = cdrom0:\SSAM_000.90;1`, `VER = 1.00` and
   `VMODE = NTSC` on separate lines. Pack the staging directory with
   `genisoimage -iso-level 1 -udf -V SSAM_LIBRW_RAMP -o Ramp.iso STAGING`.

Both builds booted headlessly in PCSX2, ran 600 frames at NTSC
480i and showed the textured ramp. PCSX2 logged VU1 execution.
The ps2-usbhdl parser accepted all 1,762 ISO sectors and produced a
128 MB APA install plan. Console testing is pending. A gameplay
speed comparison requires a matched workload.

## Opening courtyard comparison

The courtyard fixture contains 1,417 source triangles in 44 batches
with 43 textures. Capture starts at the first-person view in sector 54
and waits until the ramp is present. It includes static world brushes,
detail brushes and the sky. Both renderers use the same input geometry,
texture samples and camera path. Portal selection is baked at capture
time. The replays omit enemies, weapons, audio and gameplay.

Build the engine with `-DSSPS2_CAPTURE_LIBRW_COURTYARD=ON` and enter
first-person Hatshepsut in PCSX2 with host storage enabled. Copy the
private `courtyard-capture.bin` created beside the ELF after the
`COURTYARD CAPTURE DONE` marker.

For librw, apply `librw-texture-list.patch` to the pinned checkout
with `git apply --unidiff-zero` before building the PS2 archive. The patch computes the midpoint of
the texture DMA pointer array in elements. The original expression
used half the byte count as an array index. Pass `courtyard` as the
fifth argument to `build-ramp.sh` to generate the shared
`courtyard-data.inc` and build `serioussam-librw-courtyard.elf`.

For the port renderer, point `-DSSPS2_COURTYARD_FIXTURE` at the
directory containing that generated include and build the
`serioussam-courtyard-gs.elf` target. The target uses the existing
brush clipping and drawing path with XGKICK for the ramp when eligible.
The two disc IDs are SSAM_000.91 (port) and SSAM_000.92 (librw).

Both run a 60-frame warmup, a 360-frame camera sweep and a short
hold at the starting position. The sweep then loops. The EE console
reports CP0 Count ticks for total frame time and CPU preparation before
queue submission and the vertical blank wait. The comparison uses each
backend's own texture format, buffer format and texture upload path.
The 480i refresh caps the displayed rate. CPU preparation time excludes
the final DMA submission, VU1 execution and GS rendering completion.


The NTSC disc runs in PCSX2 averaged 16.68 ms per displayed frame
for both builds. Average EE preparation was 9.77 ms for the port
and 0.71 ms for librw over the 360-frame sweep. The port sent the
ramp directly through VU1 on 101 measured frames. Both final CD
images passed the ps2-usbhdl install-plan check. Console results
for this courtyard comparison are pending.

The owner's PS2 photos show the .91 ramp and rails without the long
texture streaks visible in .92. The .92 picture also shows vertical
stripes on the wall behind the ramp. This hardware difference was
absent from the emulator captures.

SSAM_000.93 repeats the .92 sweep with an offline UV correction for
all courtyard batches. Build it with `LIBRW_UV_TEXELS=1024` and a
separate output directory. The generator splits triangles along
their longest edge in texture repeats, then shifts the UVs by
whole repeats into [0, 1024) texels. The fixture rises from 1,417 to
8,340 triangles and retains the same camera, textures and geometry
coverage. The 360-frame PCSX2 disc run held 59.94 FPS and the
ps2-usbhdl install-plan check passed. The owner confirmed that the
ramp stayed clear of the long texture streaks throughout the sweep
on a physical PS2. Console frame timing remains unmeasured.

## Hardware timing overlay

SSAM_000.94 uses the .91 port replay. SSAM_000.95 uses the .93 librw
replay with the 1,024-texel UV limit. The new disc IDs let both
install alongside the earlier tests. Both render the same camera
sweep and show the renderer name in the upper-left HUD.

FPS updates every 30 measured frames. WORST is the longest measured
frame since the 60-frame startup warmup ended. Both values include
presentation and vertical blank waits. Restart the replay to reset
the measurements. The EE console still reports scene draw preparation
separately, sampled before HUD drawing.

Both discs completed the 360-frame PCSX2 check and displayed
59.9 FPS with 16.7 ms WORST. Both images passed the ps2-usbhdl
install-plan check.

The owner's PS2 photos show 59.9 FPS on both builds. At the time
of the photos, .94 (port) reported 33.4 ms WORST and .95 (librw)
reported 16.7 ms WORST. Those times are approximately two and
one NTSC refresh intervals, respectively. The HUD reports a
cumulative maximum and does not count how often frames go long.

## Live ramp experiment

SSAM_000.96 starts playable Hatshepsut with the standard in-game
FPS, MS MAX and MS BUSY HUD. In the default UV mode, the ramp-floor
batch uses the pinned librw default PS2 VU1 microprogram for triangles
fully inside the view. The port retains texture residency, Z depth
conventions, clipping, frame submission and gameplay. Triangles at
the frustum edges use the port's EE clipping path. The ramp cache
retains the hardware-tested 1,024-texel UV limit from .93. The HUD
shows LIBRW UV 1024 in this mode and VU1 on frames that used the
microprogram. The existing D-pad UV alternatives use the EE path
in this experimental build.

To reproduce, first build a librw PS2 replay ELF using the pinned
revision above. Use an ELF with the VU symbols intact. Extract its
linked, relocation-resolved upload and draw descriptor using
`extract-default-vu.py LIBRW_ELF OUT_DIR/courtyard_librw_program.h
--nm /path/to/mips64r5900el-ps2-elf-nm`. Then configure the port
with `-DSSPS2_RAMP_PATH=librw -DSSPS2_LIBRW_VU_DIR=OUT_DIR` and
build `serioussam-ps2`. Omit the capture flags for the playtest.
The ISO packer accepts `LICENSE.librw` as the sixth argument and
installs it in the image as LIBRW.TXT.

The final .96 disc passed the PCSX2 Hatshepsut gameplay smoke.
The log confirmed eight successful librw ramp draws with 58
triangles and a mixed frame with 52 VU1 triangles and six routed
to EE clipping. The ramp and timing HUD were visible at spawn
and while walking toward the ramp. The published ISO passed the
ps2-usbhdl CD install-plan check for all 136,368 sectors.
The owner's PS2 photo shows the playable ramp with its texture
visible and the LIBRW UV 1024 VU1 HUD indicator active at 640×448
and 480i. The HUD snapshot reads about 24 FPS, 50 ms MAX and
22 ms BUSY. This is one live gameplay sample with no matched
port-renderer timing for that camera position.

SSAM_000.97 is the playable port-renderer control for .96. It uses
the same engine source with `SSPS2_RAMP_PATH=xgkick`, the same
FPS/MS MAX/MS BUSY HUD, and byte-identical game asset files. The
port keeps its standard centered ±1,920-texel ramp cache (eight
triangles), while .96 uses 58 triangles with its 1,024-texel limit.
This compares the two playable configurations. The final .97 disc
passed the Hatshepsut gameplay smoke with eight confirmed 24-vertex
VU1 ramp draws and passed the ps2-usbhdl CD install-plan check.

The owner's .97 PS2 photo shows the ramp and rails at the same
640×448 / 480i setting, with 20 FPS and 51 ms MAX. The .96 photo
shows 24 FPS and 50 ms MAX. Neither photo shows the long UV
streaks. The VU1 projection indicator is visible in the .96
photo and absent in the .97 photo, so these are observations
of two live configurations rather than isolated VU1 timings.
The two HUD snapshots favor .96 as the next playtest baseline.
