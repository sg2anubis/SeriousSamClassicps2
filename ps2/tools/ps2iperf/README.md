# PS2IPERF 01

Single-stream TCP benchmark for a real PlayStation 2 with a wired Ethernet adapter. The ELF runs the PS2SDK TCP/IP stack on the EE and embeds DEV9, NETMAN and SMAP. It resets the IOP at launch, so any PS2Link session will disconnect.

## Run on hardware

1. Use a dedicated network with the PS2 at `10.10.12.3/24` and a Linux host at `10.10.12.2/24`. These addresses are built in. For another subnet, edit the address strings and IP4_ADDR calls in main.c and the host pair in bench.py, then rebuild. Avoid conflicting addresses.
2. Install Python 3, GNU coreutils and **iperf 2** on Linux (`sudo apt install iperf python3 coreutils` on Ubuntu). Allow TCP 5001 in both directions between the two machines. The helper binds only to the specified host IP.
3. Run `python3 -u bench.py 2>&1 | tee "bench-$(date +%s).log"` once per run. The helper waits up to 24 hours and exits after the two transfers.
4. Copy only [PS2IPERF.ELF](PS2IPERF.ELF) to a USB drive and launch it with wLaunchELF. The PS2 uploads for 10 seconds, then listens for the 10-second download from Linux. No HDD or extra IRX files are required.
5. Read the averages on the TV. Reset to exit. Use the receiver measurement in each direction. If the upload fails, check the listener and addresses. If only the download fails, check the return connection.

## Hardware baseline

A Sony adapter negotiated 100 Mbps full duplex. With iperf 2.2.1 in TCP compatibility mode, the PS2 reported 40.60 Mbps TX and 52.63 Mbps RX. Linux measured 40.59 Mbps received and 52.10 Mbps sent. These are single-run measurements. PS2Link uses a different stack and file protocol, so benchmark host file reads separately.

## Build and verify

Run `sha256sum -c SHA256SUMS` before rebuilding. With PS2DEV and PS2SDK set and the SDK tools on PATH, run:

```sh
make clean && make
mips64r5900el-ps2-elf-strip PS2IPERF.ELF
```

For a Linux loopback check, run `python3 bench.py --loopback` and then `gcc -O2 -DHOST_TEST main.c -o looptest && ./looptest` in a second terminal. This checks transfer direction, timing and reporting without exercising the PS2 hardware.

The build uses [PS2SDK](https://github.com/ps2dev/ps2sdk) and its TCP/IP sample makefile and initialization pattern. See [PS2SDK-LICENSE](PS2SDK-LICENSE) and [LWIP-LICENSE](LWIP-LICENSE) for dependency notices.
