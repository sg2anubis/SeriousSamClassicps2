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
subsystem from those objects.

`cmake --build ps2/build --target ps2-game-code --parallel` also compiles the
generated TFE entities and the game library for the EE. These static
archives are build targets. The room viewer and the probes still have
their own entry points.

## Technology Test room

Build `serioussam-room` with the same EE toolchain and native Ecc. In a
separate fixture directory, place the resulting ELF, your original TFE
`1_00c.gro`, and your `Levels/TechTest.wld` at their original relative paths.

```sh
cmake --build ps2/build --target serioussam-room --parallel
cp ps2/build/serioussam-room.elf "$FIXTURE/"
PCSX2_HOSTFS=1 bash ps2/run-pcsx2-headless.sh "$BIOS" \
    "$FIXTURE/serioussam-room.elf" ps2/build/runs \
    'SSPS2 ROOM: rendered 180 frames' 'SSPS2 ROOM: presenting'
```

The engine's GRO stream, filename dictionary, brush archive, and texture
decoder load the authored room. The viewer uses the saved triangles and the
engine's texture mapping for sector 3, clips against the view frustum, and
submits depth-tested, repeating ST/Q textures through gsKit. It renders the
opaque base layer for 180 frames. The view uses the first texture frame and
caps uploaded textures at 128 pixels per side. Entities, secondary texture
layers, and lighting are outside this viewer.

An optional `room-view.txt` beside the ELF accepts six space-separated values
in the order `sector x y z yaw pitch`. The angles are in degrees. The default
view is `3 -185 6 25 83 -5`.

To move around, put `pad` in `room-mode.txt` beside the ELF. The left stick
moves and strafes, the right stick turns and looks up or down, and Start exits.
The D-pad moves forward and backward or turns. L1 and R1 strafe. The viewer
keeps a fixed eye height and uses the sector's saved BSP to keep a small
sphere around the camera inside the room.
The PS2 platform library supplies these controls through the engine's
`CInput` joystick interface. It also turns button transitions into
the menu's key messages.

For a headless walk with the same movement and collision code, put `script`
in `room-mode.txt` and use these runner markers:

```sh
PCSX2_HOSTFS=1 bash ps2/run-pcsx2-headless.sh "$BIOS" \
    "$FIXTURE/serioussam-room.elf" ps2/build/runs \
    'SSPS2 WALK: PASS' 'SSPS2 WALK: frame 350'
```

The scripted walk submits 420 frames, backs into a wall, then moves away while
turning. It checks for movement, a blocked step, and visible geometry from a
final position inside the sector. Without `room-mode.txt`, the viewer runs
the original 180-frame fixed-camera test.

Controller mode also reads the authored portal links and permits crossing
openings shared by the loaded sectors. It keeps up to two links around the
current sector in the same brush mip, rebuilds this set after crossing, and
reuses meshes and decoded textures still in range. gsKit uploads visible
materials and manages their GS VRAM. Neighboring geometry is clipped to the
visible openings. This viewer supports convex openings with up to eight edges
and has a fixed eye height.

Put `tour` in `room-mode.txt` to run the 330-frame route through TechTest's
sectors 3, 4, and 18. Use the default tour camera (omit `room-view.txt`) and
look for `SSPS2 PORTAL: PASS`. Use `SSPS2 PORTAL: frame 0` or
`SSPS2 PORTAL: frame 285` as the runner's capture marker.

Put `route` in `room-mode.txt` to run a 650-frame route that continues from
sector 18 into sector 6, beyond the initial set. Look for `SSPS2 ROUTE: PASS`
and capture at `SSPS2 ROUTE: frame 600`. The `SSPS2 REGION` lines report
which sector anchors the loaded set and how many texture bytes it holds.

Use `soak` to repeat the route in three load/unload cycles, holding the last
view for the remaining frames of each cycle. The test checks 60 seconds of
rendering and compares retained EE heap allocations after the second and
third unloads. It logs sampled EE heap use, decoded texture bytes, GS
uploads, and render duration. For PCSX2, allow time for the archive loads
in addition to the 3,600 frames:

```sh
PCSX2_HOSTFS=1 PCSX2_TIMEOUT_SECONDS=160 bash ps2/run-pcsx2-headless.sh "$BIOS" \
    "$FIXTURE/serioussam-room.elf" ps2/build/runs \
    'SSPS2 SOAK: PASS' 'SSPS2 ROUTE: frame 600'
```

Headless PCSX2 v2.8.2 on the Ubuntu VM rendered 166 triangles from this sector
with four textures decoded from `1_00c.gro`. The frame capture confirms the
authored wall and floor patterns. Physical PS2 verification is pending.

## Hatshepsut preview

To preview the first campaign level, place your original
`Levels/01_Hatshepsut.wld` beside the ELF in the same fixture layout and put
`01_Hatshepsut.wld` in `room-world.txt`. The default preview starts in
sector 53. The usual `room-view.txt` override uses world coordinates.

The viewer reads the saved brush transforms from the version 9 world-state
records so the mesh, texture mapping, and collision BSP agree on positions.
It draws the brush-based background from the saved background viewer and
reserves a separate depth range so the foreground remains in front of it.
Without `room-mode.txt`, it runs the same 180-frame fixed-camera test.
The preview shows static brush geometry. Background models, gameplay and
lighting are outside its scope.

To preview selected saved model placements, put their entity IDs in
`room-models.txt`. The viewer uses their archived model, base texture,
position, rotation, and stretch. It draws the opaque surfaces of the first
model frame. For the two gold ornaments in Hatshepsut, put `938 936` in that
file and `53 0 38 -351.5 0 -4` in `room-view.txt`. Use `pad` to draw the
adjacent sectors through the doorway as well.

## Audio probe

Build `serioussam-audio-probe` and put the ELF, your original `1_00c.gro`,
and `$PS2SDK/iop/irx/audsrv.irx` together in a fixture directory. It opens
the original menu-select sample through the engine's GRO and PCM WAV readers
and sends 16-bit audio to the PS2's SPU2 through audsrv.

```sh
PCSX2_HOSTFS=1 bash ps2/run-pcsx2-headless.sh "$BIOS" \
    "$FIXTURE/serioussam-audio-probe.elf" ps2/build/runs 'SSPS2 AUDIO: PASS'
```

The probe streamed 3,402 bytes at 22,050 Hz. A separate run captured the
emulator's non-silent output at 48 kHz through SDL's disk driver.

[PS2SDK audsrv sample](https://github.com/ps2dev/ps2sdk/blob/master/ee/rpc/audsrv/samples/playwav/playwav.c)

## Engine runtime probe

Build the `serioussam-runtime-probe` CMake target. Copy its ELF, your
original `1_00c.gro`, `1_00_music.gro`, `1_00c_scripts.gro`, and
`$PS2SDK/iop/irx/audsrv.irx` into the same fixture directory. Put the
original `TechTest.wld` in its `Levels/` subdirectory. To test Hatshepsut,
copy `Levels/01_Hatshepsut.wld` there and write `01_Hatshepsut.wld` in
`runtime-world.txt` beside the ELF.
The fixture can also store either WLD at its original `Levels/` path
inside a deflated GRO.

```sh
PCSX2_HOSTFS=1 PCSX2_TIMEOUT_SECONDS=90 bash ps2/run-pcsx2-headless.sh "$BIOS" \
    "$FIXTURE/serioussam-runtime-probe.elf" ps2/build/runs \
    'SSPS2 RUNTIME: PASS' 'SSPS2 RUNTIME: CWorld loaded'
```

This probe starts the engine, checks the linked Player class and game
factory, loads all saved world entities through `CWorld`, and plays a
PCM menu sample through the engine mixer. In game, the PS2 loads WAV
sample data on demand and releases unused samples when its 1.5 MiB
PCM cache fills.

For fixed-camera rendering from the loaded engine world, add
`runtime-view.txt` beside the ELF. It takes the sector index, world
position, yaw and pitch in that order. Use `3 -185 6 25 83 -5` in TechTest
or `53 0 33.7 -327.25 0 -4` in Hatshepsut.
The probe projects the loaded sector's brush geometry and base textures
for 180 frames through the PS2 Graphics Synthesizer. Capture at
`SSPS2 LIVE: presenting` and check for `SSPS2 LIVE: PASS` in the log.
Walking, portal traversal and static models are available in the
separate `serioussam-room` viewer.

For the local single-player smoke test, put `single-player` in
`runtime-session.txt` next to the ELF. Use a writable copy of the
fixture with `Controls/`, `Data/Var/`, `Players/`, `Scripts/` and
`SaveGame/Player0/Quick/` directories. The game can save settings and
startup checkpoints to those directories. Use the same world and view
files to render a fixed view from the running session's world after the
simulation check.

```sh
PCSX2_HOSTFS=1 PCSX2_TIMEOUT_SECONDS=110 bash ps2/run-pcsx2-headless.sh "$BIOS" \
    "$FIXTURE/serioussam-runtime-probe.elf" ps2/build/runs \
    'SSPS2 RUNTIME: PASS' 'SSPS2 SESSION: 1 players'
```

This check requires one living player and three seconds of game time,
then shuts down the local session. To verify gameplay input as well,
set `runtime-session.txt` to `controller-check`. When the log shows
`SSPS2 CONTROLS: ready`, move with the left stick and turn with the right
stick. The check passes when both inputs move the actual player.
Square skips each skippable shot in the Hatshepsut intro.

The default game controls use Cross to jump, Circle to duck, Square to
use, Triangle for NETRICSA, R2 to fire, R1 to reload, and L1/L2 to cycle
weapons. Both sticks use a 14% deadzone and a gradual response near center.
Existing player control files take precedence.

For TechTest or Hatshepsut, set `runtime-session.txt` to `play` to draw
textured brush geometry, the visible sectors through portals, and the
authored brush background from the moving game camera. The renderer also
draws opaque and alpha-tested model surfaces and nearby detail brushes
in the camera's active sector.
The original first-person weapon and its animated attachments render in
a separate depth range. The left stick moves, the right stick looks, R2
fires, and R1 reloads. Square skips skippable intro shots. Pressing the left
stick (L3) saves a checkpoint, Select loads the most recent checkpoint, and
Start exits.

The PS2 backend submits the regular in-game HUD through the engine's 2D
triangles and preserves alpha for its graphics and fonts. The original
crosshair follows the active player's settings and game targeting.
Opaque world and model textures use 16-bit GS storage. Texture files
decode a scanline at a time to keep temporary memory bounded. Gameplay submits clipped
triangles in fixed-size GS batches and bounds each DMA queue before
submission. Portal openings outside the view are rejected before
projecting their sectors. Gameplay decodes brush textures when their
geometry first reaches the view and releases EE upload buffers for textures
held in GS VRAM. The play log reports health, level kills,
checkpoint reloads and EE heap at exit.

## Direct gameplay

Build the gameplay ELF with the same PS2 toolchain as the probes.

```sh
cmake --build ps2/build --target serioussam-ps2 --parallel
```

Place `serioussam-ps2.elf` in the runtime fixture. It starts TechTest
with the controller and audio enabled when there is no
`runtime-session.txt`. Set `runtime-world.txt` to `01_Hatshepsut.wld` to
start Hatshepsut from the same executable.

To resume after restarting the ELF, put `resume` in `runtime-session.txt`.
The game opens the newest single-player checkpoint for the active
profile and uses the world stored in the save. Remove the file to begin
a new run with the selected world.

The headless runner can drive the controller and check for the HUD,
movement and a clean exit. It needs `xdotool` inside its private Xvfb
display.

```sh
PCSX2_PLAY_SMOKE=techtest bash ps2/run-pcsx2-headless.sh "$BIOS" \
    "$FIXTURE/serioussam-ps2.elf" ps2/build/runs \
    'SSPS2 RUNTIME: PASS' 'SSPS2 PLAY: first-person model rendered'
```

For a Hatshepsut fixture, use `PCSX2_PLAY_SMOKE=hatshepsut` to skip
the intro, play and reload the startup checkpoint before exiting.

Use the combat stress run to repeat the opening fight and reload the
checkpoint between passes. It runs 12 passes by default. Set
`PCSX2_PLAY_CYCLES` to a positive integer to change the pass count.
Each completed pass is recorded in `input.log`.

```sh
PCSX2_PLAY_SMOKE=hatshepsut-stress bash ps2/run-pcsx2-headless.sh "$BIOS" \
    "$FIXTURE/serioussam-ps2.elf" ps2/build/runs \
    'SSPS2 RUNTIME: PASS' 'SSPS2 PLAY: first-person model rendered'
```

## Vorbis music

Hatshepsut's world references the original music archive. Include
`1_00_music.gro` in the fixture for both builds. The runtime links the
EE Vorbis libraries from `$PS2SDK/ports` when available. The build script
can install the pinned Xiph releases in a private VM directory.

```sh
bash ps2/build-vorbis.sh ps2/build/vorbis
cmake -S ps2 -B ps2/build -DCMAKE_TOOLCHAIN_FILE="$PS2DEV/share/ps2dev.cmake" \
    -DPS2_VORBIS_PREFIX="$PWD/ps2/build/vorbis/prefix"
cmake --build ps2/build --target serioussam-runtime-probe --parallel
```

With `1_00_music.gro` in the fixture, the probe decodes, rewinds and
plays Hatshepsut's original stereo Vorbis track through the engine's
SPU2 mixer. Check the log for `SSPS2 MUSIC: PASS`. The original TFE
music in this archive uses Vorbis. Large GRO entries use a 16 KiB
read window so the mixer can stream tracks during gameplay.
