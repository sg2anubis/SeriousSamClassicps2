"""Validate the emulator console, the saved FAT32 trace and GS captures."""
import lzma
from pathlib import Path
import re
import subprocess
import sys

mode, directory = sys.argv[1:]
root = Path(directory)
def require(ok, reason):
    if not ok:
        raise SystemExit("FAIL: "+reason)

require(mode in ("EE","VU1"), "expected EE or VU1")
console=(root/"emu.log").read_text(errors="replace")
usb=(root/"usb.log").read_text(errors="replace")
for label,data in (("console",console),("USB",usb)):
    for term in ("SSPS2 ROOM MODE: "+mode,"LOGGER: mode=ASYNC","UPLOAD MODE: SWIZZLED",
                 "MUSIC REQUEST: IMA","SOUND REQUEST: SPU2","GPU ENTER:",
                 "FIRE: animated","FIRE: upload=","stage=fire-bound","stage=presented",
                 "LOGGER END: dropped_bytes=0 dropped_lines=0"):
        require(term in data,label+" missing "+term)
    require(re.search(r"presenting sector 21,.*?presenting sector 13,.*?presenting sector 9,",data,re.S),
            label+" incomplete corridor route")
    require(not re.search(r"GPU STOP:|RUNTIME: FAIL|EE projection fallback|ALLOC FAIL:|failed=[1-9]",data),
            label+" runtime failure")
    summary=re.search(r"ROOM END: mode=(\w+) world_tri=(\d+) ramp_tri=(\d+).*?failed=(\d+)",data)
    require(summary and summary[1]==mode and summary[4]=="0",label+" renderer summary")
    require((int(summary[2])>0 if mode=="VU1" else int(summary[2])+int(summary[3])==0),label+" wrong path")
    for stage in ("vif-send","xgkick-wait","vif-idle"):
        require(("stage="+stage in data)==(mode=="VU1"),label+" "+stage)
require("stage=exec_osd" in console,"missing shutdown")
def build_id(text):
    match = re.search(r"SSPS2 LOG: build (\S+) git=([a-f0-9]+)(?:\s|$)", text)
    require(match is not None, "missing clean build ID")
    return match.groups()
require(build_id(console)==build_id(usb), "USB and console builds differ")
for n in (3,4,6):
    screen = root/f"corridor-{n}.png"
    require(screen.is_file() and screen.stat().st_size>2048, f"missing or empty {screen.name}")
captures=[p for p in (root/"config/PCSX2/snaps").rglob("*") if p.name.endswith((".gs",".gs.xz",".gs.zst"))]
require(len(captures)>=3,"missing GS dump")
for p in captures:
    if p.suffix==".zst":
        subprocess.run(["zstd","-tq",str(p)],check=True)
    elif p.suffix==".xz":
        require(len(lzma.decompress(p.read_bytes()))>4096,"short dump")
    require(p.stat().st_size>4096,"short GS dump")
print("PASS",mode,summary[0],"GS captures",len(captures))
