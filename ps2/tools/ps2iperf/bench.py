#!/usr/bin/env python3
"""One PS2IPERF session. Use --loopback for the native integration test."""
import subprocess as sp
import sys
import time
from datetime import datetime, timezone

test = sys.argv[1:] == ["--loopback"]
vm, ps2, port = ("127.0.0.1", "127.0.0.2", "15001") if test else ("10.10.12.2", "10.10.12.3", "5001")
def log(*args):
    print(datetime.now(timezone.utc).isoformat(timespec="seconds"), *args, flush=True)

def report(line, direction):
    log(direction, line.strip())
    row = line.strip().split(",")
    src,dst = (ps2,vm) if direction == "PS2 TX" else (vm,ps2)
    if len(row) < 9 or row[1] != src or row[3] != dst:
        return False
    if float(row[6].split("-")[-1]) < 8 or int(row[7]) <= 0:
        return False
    log(direction, f"{int(row[8])/1e6:.2f} Mbps")
    return True

args = ["iperf", "-C", "-B", vm, "-p", port, "-y", "C"]
with sp.Popen(["stdbuf","-oL","iperf","-s","-t","86400",*args[1:]],stdout=sp.PIPE,text=True) as server:
    try:
        log("Waiting for upload from",ps2,"on",vm,port)
        for line in server.stdout:
            if report(line,"PS2 TX"):
                break
        else:
            raise SystemExit("iperf server ended before upload")
    finally:
        server.terminate()
        try:
            server.wait(timeout=3)
        except sp.TimeoutExpired:
            server.kill()
time.sleep(0.4)
log("Starting download to",ps2)
result=sp.check_output(["iperf","-c",ps2,*args[1:],"-t","10"],text=True,timeout=25)
if not any(report(line,"PS2 RX") for line in result.splitlines()):
    raise SystemExit("Download summary missing")
log("Done")
