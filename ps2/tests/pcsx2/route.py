"""Exercise both renderers on an unchanged release using a private emulator."""
import os, socket, struct, subprocess, sys, time
from pathlib import Path

emu, iso, symfile, mode, slot = sys.argv[1:]
log = Path("emu.log")
symbols = {a[2]:int(a[0],16) for line in Path(symfile).read_text().splitlines()
           if len(a:=line.split()) == 3}
def tap(key, duration=.2):
    subprocess.run(["xdotool","keydown",key],check=True)
    time.sleep(duration)
    subprocess.run(["xdotool","keyup",key],check=True)
def wait_for(text, seconds, advance=False):
    deadline=time.monotonic()+seconds
    while time.monotonic()<deadline:
        if game.poll() is not None:
            raise RuntimeError("PCSX2 exited before "+text)
        lines=log.read_text(errors="replace") if log.exists() else ""
        if "SSPS2 GPU STOP:" in lines:
            time.sleep(2)
            raise RuntimeError("guard fired during gameplay")
        if text in lines:
            return
        if advance: tap("space")
        time.sleep(.2)
    raise TimeoutError(text)

def exercise():
    wait_for("waiting for startup selection",60)
    time.sleep(.25)
    if mode=="VU1":
        subprocess.run(["xdotool","keydown","4"],check=True)
        time.sleep(.3)
    tap("space",1.1)
    if mode=="VU1": subprocess.run(["xdotool","keyup","4"],check=True)
    wait_for("ROOM MODE: "+mode,15)
    wait_for("first-person model rendered",165,True)
    # PINE controls only the test process. Use the exact matching ELF symbols.
    with socket.socket(socket.AF_UNIX) as sock:
        sock.settimeout(6)
        sock.connect(os.environ.get("XDG_RUNTIME_DIR",f"/run/user/{os.getuid()}")+"/pcsx2.sock."+slot)
        def rec(n):
            data=sock.recv(n,socket.MSG_WAITALL)
            if len(data)!=n: raise EOFError()
            return data
        def cmd(data):
            sock.sendall(struct.pack("<I",len(data)+4)+data)
            size,status=struct.unpack("<IB",rec(5))
            if status or not 5<=size<=4096: raise RuntimeError("PINE error")
            return rec(size-5)
        def read(addr):
            v=struct.unpack("<I",cmd(struct.pack("<BI",2,addr)))[0]
            if not 0x100000 <= v < 0x2000000: raise ValueError("check ELF symbols")
            return v
        player=read(read(read(read(symbols["_pNetwork"])+40)+4)+4)
        for key in ("cht_bGod","cht_bInvisible"):
            cmd(struct.pack("<BII",6,symbols[key],1))
        def guide(start,end):
            steps=max(1,int(max(abs(a-b) for a,b in zip(start,end))/1.2))
            for j in range(1,steps+1):
                data=b"".join(struct.pack("<BIf",6,player+32+4*i,a+(b-a)*j/steps)
                              for i,(a,b) in enumerate(zip(start,end)))
                cmd(data)
                time.sleep(.06)
        def spot():
            return struct.unpack("<fff",cmd(b"".join(struct.pack("<BI",2,player+32+i*4)
                                                     for i in range(3))))
        time.sleep(2)
        tap("w",2)
        tap("F8")
        time.sleep(2)
        # Follow the side approach, then cross the torch corridor.
        for i,target in enumerate([(0,31,-234),(47,32.04,-277.6),(32,32.04,-277.6),
                                   (22,32.04,-277.6),(16,32.04,-277.6),(7,32.04,-277.6),(0,32.04,-284),(0,32.04,-300)]):
            guide(spot(),target)
            if i in (3,6): tap("d",.65)
            if i==1:
                tap("a",.32)
                cmd(struct.pack("<BII",6,symbols["cht_bInvisible"],0))
            tap("m",.65)
            time.sleep(1.4)
            print(mode,i,spot(),flush=True)
            if i in (3,4,6):
                tap("F8")
                subprocess.run([sys.executable,str(Path(__file__).with_name("shot.py")),
                                f"corridor-{i}.png"],check=True)
        time.sleep(2)
    tap("Return",.6)
    wait_for("stage=exec_osd",25)
    time.sleep(2)

with open("host.log","w") as host:
    game=subprocess.Popen([emu,"-nogui","-unlimited","-fastboot",iso,
                           "-logfile",str(log.resolve())],stdout=host,stderr=host)
    try: exercise()
    finally:
        if game.poll() is None: game.terminate()
        try: game.wait(8)
        except subprocess.TimeoutExpired:
            game.kill()
            game.wait()
