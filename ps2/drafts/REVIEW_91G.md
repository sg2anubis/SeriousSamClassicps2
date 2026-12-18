# PS2 tools review for 001.91G

Validated against the Ubuntu game checkout at 3acdb0c. The separate tools checkout contains the patches. The executable, staged PS2Link files and game checkout were left unchanged.

## Use now

- Use the analyzer for comparable hardware runs. Track frame time, allocations per frame, minimum free bytes and fragmentation. Keep the same route, music, renderer and logging options. A GPU mark is only the last reported stage.
- For Hatshepsut use the preset below. It reproduced the installed 565,248-byte bank byte for byte with all 31 sounds resident. Ordinary classification left two stream candidates, which the current loader rejects. The current format also limits the entry count to 31 in spu_effects.cpp.
- Use the asset scanner before moving to another map. The Hatshepsut to Karnak run reproduced 578 and 616 static dependencies, with 352 shared, 264 added and 226 dropped. These are planning estimates. Measure actual loads before choosing FastLink cache pages. In a standalone copy pass --entities pointing at SamTFE/Sources/Entities.
- Use the ISO builder for disc packaging checks. A test using the 001.91C disc ELF and fixture reproduced all 13 files. Twelve matched exactly. LEVELS.GRO uses a fixed timestamp and its extracted world matched. MUSIC.PAK now appears in the sorted layout. No disc throughput or boot test was performed.

From ps2/drafts with GRO set to your own game archive and OUT set to a scratch directory, run

    python3 tools/pack-sfx-adpcm.py --gro "$GRO" --hatshepsut-91g --bank "$OUT/SFXBANK.PAK"
    python3 tools/level-asset-diff.py "$HAT" "$KARNAK" --gro "$GRO" --json "$OUT/changes.json"

## Try separately on hardware

1. After 91G startup is stable, compare the HUD patch with baseline. Check timing, resolution, UV mode and VU1 badge updates. Look for a drop in allocations during steady play.
2. Test model list reuse separately. Check the memory retained after a crowded room and across death or restart. A static vector retains peak capacity and assumes no recursive projection.
3. Try rumble behind a toggle. Verify firing, damage, overlap, unplug, pause and shutdown on a DualShock 2. The host mixer tests cannot exercise physical actuators.
4. Use the level profile patch for configurable temple sectors and opening or extra sounds. Verify Hatshepsut with and without LEVELS.TXT. The patch preserves built-in defaults, rejects truncated input and uses the host or disc path helper. Pool, ramp and other profile fields still need runtime integration. The 110-sound Karnak trial estimated 1,264,384 resident bytes and four streaming candidates. It needs a different loader and streaming plan.

## Keep separate

The existing game heap tracer already wraps the allocator. Linking the draft counter alongside it would duplicate wrappers. Its corrected interval peak test is useful for isolated experiments. Try the double-ended arena with bounded region scratch space. Keep the EE ring out of the IOP cache as described in LINK_NOTES.md.

All three patches passed git apply --check together and compiled to EE objects in isolation. No linked game or gameplay test. Run the two test commands in README.md for the Python and native suites.
