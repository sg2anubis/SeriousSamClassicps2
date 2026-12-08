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
