# PS2 room renderer regression harness

Run on the Ubuntu build VM with the release ISO and its matching sorted nm file. Each run uses a new output folder, PCSX2 configuration, virtual display and writable copy of the FAT32 USB template. Use a dedicated clean PS2 test USB image with an SSAM directory. Keep BIOS, content, traces, screenshots and GS dumps in private storage.

The VM needs Python 3.10+, xvfb-run, xauth, xdotool, zstd, libX11 and a PCSX2 Linux build with PINE and GS dump hotkeys. Supply your own BIOS. The VM example uses the already extracted emulator and X11 tools. For another machine adjust the paths. The matching ELF symbols are mandatory because the driver uses PINE to assist player placement in this emulator only. Use unused PINE slots. The gameplay test expects Hatshepsut and the standard test bindings in pcsx2.ini.

```bash
set -e
base="$HOME/codex-work"
export PCSX2="$base/pcsx2-test/squashfs-root/AppRun"
export PS2_BIOS="$base/pcsx2-test/bios/retail.bin"
export PATH="$base/x11-tools/extracted/usr/bin:$PATH"
export LD_LIBRARY_PATH="$base/x11-tools/extracted/usr/lib/x86_64-linux-gnu"
d="$base/ssam-librw-experiment/courtyard-build/overnight/release-001.91A"
t=ps2/tests/pcsx2
out=$(mktemp -d "$d/run-XXXXXXXX")
for mode in EE VU1; do
  bash "$t/run.sh" "$d/release/"*.iso "$d/release/symbols" "$d/baseline/usb.img" "$out/$mode" "$mode" 28729
done
cmp "$out/EE/iso.sha256" "$out/VU1/iso.sha256"
```

The assisted route boots with Square or Down + Square, enables temporary test assistance, repositions the player in stages, restores visibility, exercises combat and fire animation, records screenshots and GS dumps, and presses Start. The console and USB traces must agree on the selected path. The checker rejects missing corridor transitions, graphics timeouts, allocation failures, dropped trace data, missing fire or VIF events, missing dump files and missing console handoff. The checker reads the virtual USB image after emulator shutdown. To recheck an output directory, run `python3 ps2/tests/pcsx2/check.py VU1 /path/to/VU1`.

Review screenshots and PCSX2 dumps under config/PCSX2/snaps manually for artifacts. The checker verifies capture presence and compression integrity. It does not prove pixel equivalence or VU1 timing on a real console. Logging uses a null emulator audio backend. A normal test never injects an artificial timeout. A graphics stop is a failure, even if the BIOS handoff succeeds.
