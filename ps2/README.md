# Serious Sam TFE EE boot probe

The first PS2 executable exercises the engine CRC and linked-list code in a
standalone EE process. It needs no game data. See [PORT_PLAN.md](PORT_PLAN.md)
for the remaining world-load and renderer milestones.

From the repository root on the Ubuntu build VM, with the PS2DEV environment
loaded and its EE compiler on `PATH`:

```sh
cmake -S ps2 -B ps2/build -DCMAKE_TOOLCHAIN_FILE="$PS2DEV/share/ps2dev.cmake"
cmake --build ps2/build --parallel
```

Run `ps2/build/serioussam-boot.elf` in PCSX2 or launch the same ELF from
`mass:/` in uLaunchELF. In PCSX2 v2.8.2, the optional output logging toggle
is **Debug → Enable EE Console Logging** in the advanced menu. The probe prints
`SSPS2: engine CRC OK`, `SSPS2: engine list OK`, and
`SSPS2: PASS, exiting`. It keeps the result on the TV for three seconds
before returning. Keep the unstripped ELF and `serioussam-boot.map` together.
Use `ps2/build/compile_commands.json` for EE IntelliSense.

The RelWithDebInfo ELF displayed both engine checks and the exit marker on
PCSX2 v2.8.2. The emulator then returned to the PS2 browser. The same smoke
test on physical hardware is pending.

## GS diagnostic

Build the optional renderer probe with:

```sh
cmake --build ps2/build --target serioussam-gs-probe --parallel
```

`serioussam-gs-probe.elf` holds two generated checker textures in GS memory.
The left and right panels draw the same geometry in opposite submission
orders. The red triangle should obscure the blue triangle in both. The
trapezoid at the bottom should show a continuous checker across its diagonal,
with squares shrinking toward the top. The probe submits 180 frames and
shows a completion marker before it exits. Check the image as well as the
marker when evaluating the depth and texture path.

## Ubuntu headless runs

PCSX2 v2.8.2 can use a private Xvfb display. The runner uses a fresh PCSX2
profile per invocation and records `emu.log`, `host.log`, and an XWD frame
capture. It needs the installed emulator, a PS2 BIOS dump, `xvfb-run`,
`xauth`, and `xwd`. For the AppImage on the build VM, set `PCSX2_BIN`
to its path if `pcsx2` is outside `PATH`.

```sh
bash ps2/run-pcsx2-headless.sh "$BIOS" ps2/build/serioussam-boot.elf \
    ps2/build/runs 'SSPS2: PASS, exiting'
bash ps2/run-pcsx2-headless.sh "$BIOS" ps2/build/serioussam-gs-probe.elf \
    ps2/build/runs 'SSPS2 GS: submitted 180 frames' 'SSPS2 GS: textures uploaded'
```

On Ubuntu, the GS probe completed 180 frames in PCSX2 v2.8.2 under Xvfb.
The capture shows matching depth results for both draw orders and continuous
perspective-correct texture coordinates across the receding quad.

## World input

Build `serioussam-world-probe` and place a copy of your own TFE
`Levels/TechTest.wld` under `Levels/` beside the ELF. To exercise the engine's
inflater, omit the loose copy and place a deflated ZIP named `TechTest.gro`
beside the ELF with that same internal path. The engine's `CTFileStream`
validates the world signature and reads the complete file for its CRC32.

For a headless run, set `PCSX2_HOSTFS=1` to expose the directory containing
the ELF to the private emulator profile. Expect `SSPS2 WORLD: PASS`. On
hardware, use the same layout on USB with a launcher that exposes `mass:/`.
Geometry and textures are still outside this probe.

Both the loose and deflated copies matched the Ubuntu host checksum
`5f9ff548` across `2627091` bytes in PCSX2. With both inputs missing, the
engine's stream exception was caught and displayed. The EE link keeps the
unwind metadata needed by that path.

On a Unix build host, `cmake --build ps2/build --target ps2-room-objects`
builds the native entity compiler, generates the TFE entity C++ and headers
under the build directory, and cross-compiles the first world, stream, brush
and texture objects. Other hosts can supply an existing native Ecc through
`-DPS2_ECC_EXECUTABLE=/path/to/ecc`. The world probe links the stream
subsystem from those objects. Engine startup and world-surface submission
to the GS backend are still required for the textured-room milestone.
