# PS2Link diagnostics through 001.91G

From ps2/drafts run the following commands with your own paths.

    python3 tools/analyze-ps2-log.py run.log --check
    python3 tools/analyze-ps2-log.py run.log --json
    python3 tools/analyze-ps2-log.py baseline.log candidate.log --markdown
    python3 -B -m unittest discover -s tools/tests

The JSON events array preserves the order of supported link, guard, heap and audio records. Host and audio totals use the last reported counter. First frame uses the first reported host timestamp. Heap extrema cover snapshots only. Compare equivalent runs and logging settings. A truncated log only identifies the last reported operation. Track changes show observed codecs and do not establish why they changed.

## FastLink 03 staging assessment

    g++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined modules/test_fastlink_ring.cpp -o /tmp/test_ring && /tmp/test_ring

The native test checks 4096 alternating 8192-byte transfers and verifies contents at simulated completion before reuse. It checks bounds and 128-byte alignment from a deliberately offset buffer. This does not measure throughput or emulate DMA.

Keep FastLink 03's two IOP cache pages. They track archive ownership, file offsets and revisits under a filesystem semaphore. The EE ring only provides alternating scratch space. Evaluate it for an asynchronous EE consumer if profiling shows a benefit. Use a real completion callback, reserve 16 KiB aligned to 64 bytes for two full pages, and drain both halves before reset. Close flushes CPU writes for outbound DMA. Inbound transfers need their own cache coherency handling. Preserve actual payload lengths separately from rounded DMA spans.
