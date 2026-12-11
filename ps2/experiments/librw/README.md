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
