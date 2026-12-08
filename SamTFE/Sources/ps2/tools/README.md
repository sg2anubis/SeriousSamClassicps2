# setup-ps2dev.sh: PS2 homebrew toolchain for Ubuntu 26.04

One script that builds a **pinned, reproducible** PlayStation 2 homebrew toolchain
from source on a fresh native Ubuntu 26.04 machine: the EE, IOP and VU toolchains,
PS2SDK, gsKit, ps2client/ps2link, Open VCL, and the PCSX2 emulator.

This is only the development environment: the script builds the toolchain on your
machine and never touches this repository. It lives here so that every commit of the
PS2 port carries the exact toolchain recipe (the `PIN_*` hashes) it was built with.

---

## What gets installed where

| What | Where | Notes |
|---|---|---|
| EE toolchain: `mips64r5900el-ps2-elf-gcc` (GCC 15.2, binutils 2.45.1, newlib 4.6) | `/usr/local/ps2dev/ee/` | Main CPU. Your game is compiled with this. |
| IOP toolchain: `mipsel-none-elf-gcc` (GCC 15.2) | `/usr/local/ps2dev/iop/` | I/O processor: drivers (`.irx`) |
| DVP: `dvp-as` (VU assembler) | `/usr/local/ps2dev/dvp/` | VU0/VU1 microcode |
| `masp`, `openvcl` (v0.4.0) | `/usr/local/ps2dev/bin/` | VU code preprocessors, built as part of the DVP toolchain |
| PS2SDK | `/usr/local/ps2dev/ps2sdk/` | Libraries, headers, IRX modules, samples, `ps2dev.cmake` in `/usr/local/ps2dev/share/` |
| gsKit + dmaKit (v1.5.1) | `/usr/local/ps2dev/gsKit/` | GS drawing; base of the future renderer |
| `ps2client`, `fsclient`, `ps2-packer` | `/usr/local/ps2dev/bin/` | Host-side tools |
| Build record | `/usr/local/ps2dev/VERSIONS.txt` | Every repo URL + commit hash + compiler version |
| Environment variables | `/etc/profile.d/ps2dev.sh` | `PS2DEV`, `PS2SDK`, `GSKIT`, `PATH` |
| Source trees and build dirs | `~/ps2dev-src/` | Kept so updates are incremental |
| ps2link for the console | `~/ps2dev-extras/ps2link/` | `PS2LINK.ELF`, `IPCONFIG.DAT`, `irx/` |
| Test ELFs | `~/ps2dev-extras/samples/` | `hello/hello.elf`, `helloworld/helloworld.elf`, `basic.elf`, `cube.elf` |
| PCSX2 v2.8.2 AppImage | `~/ps2dev-extras/pcsx2/` + `~/.local/bin/pcsx2` | Pinned by version and SHA-256 |
| Log | `~/ps2dev-setup.log` | Appended on every run |

### Deliberately not installed

- **ps2sdk-ports.** You only wanted it for zlib, and the engine already ships its own
  (`SamTFE/Sources/Engine/zlib`, enabled by `SE1_ZLIB=1` in the Dreamcast CMake build).
  The same bundled copy will work on PS2. Ports also builds SDL, Lua, libpng, ps2gl and
  so on, which adds a lot of build time and many more things that can break. If you
  later want ps2gl as a VU1 reference, add ports then.
- **jsvennevid/openvcl.** It was last changed in 2016 and builds with Tundra. ps2dev now
  maintains a modernised fork (v0.4.0, CMake, ps2gl-compatible), and the DVP toolchain
  builds and installs it automatically. A second, older `openvcl` would just shadow it.
  Your groundwork doc still links the old repo and could point to
  `github.com/ps2dev/openvcl` instead.
- **The `ps2dev/ps2toolchain` wrapper.** Its `toolchain.sh` only runs the
  `toolchain.sh` of `ps2toolchain-dvp`, `-iop` and `-ee`, in that order. The script runs
  those three directly, which allows exact pins and resuming per toolchain. The result
  is the same.

### Added beyond the brief

- **ps2-packer**, because ps2link's Makefile needs it to build `PS2LINK.ELF`.
- **fuse3**, so the PCSX2 AppImage can mount itself.

---

## Running it

```bash
chmod +x setup-ps2dev.sh
PS2_IP=192.168.1.50 PS2_GW=192.168.1.1 ./setup-ps2dev.sh
```

- Run it as **your normal user**, not with `sudo`. It asks for your password once,
  for apt, `/usr/local/ps2dev` and `/etc/profile.d`. All compiling runs as you.
- `PS2_IP` / `PS2_GW` are optional. They write ps2link's `IPCONFIG.DAT` for you (see
  "Running on the real PS2" for how to choose the IP). `PS2_NETMASK` defaults to
  `255.255.255.0`. If you leave them out, you edit the file by hand later.
- Time: roughly 30–45 minutes on 8+ cores, 1.5–3 hours on 2–4 cores. GCC is built three
  times (IOP, EE stage 1, EE stage 2). Peak disk use is about 10 GB; the script needs
  15 GB free.
- At the end it prints the compiler versions, builds four sample ELFs and tells you
  how to run them.

Then **log out and back in once**, so `/etc/profile.d/ps2dev.sh` and `~/.local/bin`
are loaded. Check it worked:

```bash
mips64r5900el-ps2-elf-gcc --version
echo $PS2SDK          # /usr/local/ps2dev/ps2sdk
cat $PS2DEV/VERSIONS.txt
```

### If it fails

Run it again. Finished steps are skipped and the failed step starts over. If the same
step keeps failing, send me the end of `~/ps2dev-setup.log`. The last ~100 lines before
`*** FAILED in step ...` are usually enough.

- A toolchain step (5–7) that keeps failing at the source download: delete that
  toolchain's `build` folder, e.g. `rm -rf ~/ps2dev-src/ps2toolchain-ee/build`, and
  re-run.
- "Cannot reach gnu.googlesource.com": the IOP toolchain gets GCC and binutils from
  there. You can point it at a mirror with upstream's override hook:
  `PS2DEV_CONFIG_OVERRIDE=/path/to/file.sh ./setup-ps2dev.sh`, where the file sets
  `PS2TOOLCHAIN_IOP_GCC_REPO_URL=...` and so on.
- Out of memory during GCC: the sub-toolchain scripts always use every core. Close
  other programs, or add swap.

---

## How it works (the short version)

The steps are: pre-flight checks, apt, prefix, environment, DVP, IOP, EE, PS2SDK,
host tools, gsKit, ps2link, PCSX2, `VERSIONS.txt`, verify. A few ideas are worth knowing
because they are how this kind of thing is done in real projects:

- **Pin everything to a commit hash, not a branch or "latest".** A branch moves, and a
  tag can be moved. A hash names exactly one tree of files. Upstream's `build-all.sh`
  clones `master` of everything, so two runs a month apart can give you different
  compilers. Here every repo is at a fixed hash, set in the `PIN_*` variables at the
  top of the script.
- **Pins go all the way down.** In ps2dev's forks of binutils, gcc and newlib, refs
  such as `ee-v15.2.0` are branches. So pinning `ps2toolchain-ee` alone would *not* pin
  GCC. The script feeds exact hashes into those nested clones through
  `PS2DEV_CONFIG_OVERRIDE`, a file that every ps2dev build script sources after its own
  config. That hook exists for this purpose.
- **Idempotent steps with fingerprints.** Each step writes a marker in
  `~/ps2dev-src/.state/` containing the pins it was built from, plus the pins of
  everything it builds on. On a re-run, a step whose fingerprint still matches is
  skipped. Change one pin and that step reruns, along with every step downstream of it.
- **Least privilege.** Root is used only for the three things that need it, and all of
  them happen at the start. The build runs as you, into a prefix you own. That also
  means sudo can't time out in the middle of a two-hour build.
- **Record what you built.** `VERSIONS.txt` lists the hash of every git tree that was
  actually compiled, including nested ones such as lwip and FatFs inside ps2sdk, plus
  the compiler version strings. Commit a copy next to your project when you cut a
  release, the same way the Dreamcast port records its GLdc revision.

**Why `/etc/profile.d` and not `~/.bashrc`:** profile.d is read by login shells, and on
Ubuntu the desktop session starts from one. So VS Code, CMake GUIs and launchers also
get `PS2SDK`, not just bash terminals. It's also one file the script owns outright: it
gets rewritten as a whole, so it can't be added twice, and deleting it is the uninstall.

**Why the PCSX2 AppImage and not Flatpak:**

- The AppImage is one file pinned by version and checksum, the same discipline as the
  toolchain. Flatpak updates itself, so the emulator could change between two test runs.
- The AppImage can read any file in your home folder, so `pcsx2 -elf ~/...elf` just
  works. Flatpak sandboxes file access.
- It needs no Flathub setup.

---

## Testing in PCSX2

PCSX2 needs a **BIOS dumped from your own PS2**. It can't legally be downloaded. Your
console runs FreeMcBoot, so dump the BIOS with a BIOS-dumper homebrew run from
uLaunchELF (PCSX2's website has a guide). Then:

```bash
pcsx2                    # first start: setup wizard, point it at the BIOS folder
pcsx2 -fastboot -elf ~/ps2dev-extras/samples/cube.elf
pcsx2 -elf ~/ps2dev-extras/samples/hello/hello.elf
pcsx2 -debugger -elf ~/ps2dev-extras/samples/hello/hello.elf   # break at the entry point
```

You can also drag an ELF onto the PCSX2 window, or use *System → Start File*.
`hello.elf`'s `printf` output appears in PCSX2's log window (*Tools → Show Log*, EE
console). PCSX2 is more forgiving than the real console (alignment, DMA, VU timing),
so treat a working emulator run as a first check, not a pass.

---

## Running on the real PS2 (ps2link + ps2client)

Your setup: fat PS2 with FreeMcBoot/uLaunchELF and the official network adapter, on
the same network as the Ubuntu PC.

**How it works:** ps2link is a small program that runs on the PS2. It brings up the
network adapter and waits. `ps2client` on the PC tells it to load an ELF. The `host:`
in `host:hello.elf` means "a file on the PC", and it is served over the same
connection from the folder `ps2client` was started in. Anything the program writes
with `printf` comes back to the PC.

### 1. Pick an IP address for the PS2

ps2link uses a fixed IP; it has no DHCP. Pick a free address on your home subnet that
is *outside* your router's DHCP range, or reserve one for the adapter's MAC address in
the router. For example, if the PC is `192.168.1.20` and the router is `192.168.1.1`,
use something like `192.168.1.50`.

`IPCONFIG.DAT` is one line: `IP NETMASK GATEWAY`, separated by single spaces, and the
filename must be uppercase:

```
192.168.1.50 255.255.255.0 192.168.1.1
```

If you didn't pass `PS2_IP`/`PS2_GW`, edit `~/ps2dev-extras/ps2link/IPCONFIG.DAT`. The
example file shipped with ps2link is not for your network. Without any `IPCONFIG.DAT`,
ps2link falls back to `192.168.1.10 / 255.255.255.0`.

### 2. Put ps2link on the PS2

1. Copy `PS2LINK.ELF` and `IPCONFIG.DAT` from `~/ps2dev-extras/ps2link/` into one
   folder on a FAT32 USB stick, e.g. `PS2LINK/`. The `irx/` folder isn't needed: this
   ps2link has those modules built in.
2. On the PS2, start uLaunchELF from FreeMcBoot and browse to `mass:/PS2LINK/`. Either
   run `PS2LINK.ELF` from there, or copy the folder to `mc0:/PS2LINK/` so you don't
   need the stick. uLaunchELF can copy and paste with the file browser's menu.
   Optionally, put it on a uLaunchELF launcher key or in the FreeMcBoot menu.
3. The PS2 shows ps2link's screen with its IP address. Leave it running.

### 3. Firewall (only if Ubuntu's firewall is on)

```bash
sudo ufw status
```

If it says `active`, allow ps2link's console output in. It arrives as **UDP port 18194**
from the PS2:

```bash
sudo ufw allow from 192.168.1.50 to any port 18194 proto udp comment 'ps2link console'
```

Use your PS2's IP. Restricting the rule to that one host is better than opening the port
to the whole network. Everything else is connections the PC *opens*: TCP 18193 for
`host:` files and UDP 18194 for commands. ufw lets the replies back in automatically,
so they need no rule. (Port reference: ps2client README, "Network ports".) Ubuntu
installs ufw but leaves it inactive by default.

### 4. Send a program

```bash
ping 192.168.1.50                       # is the adapter up at all?
cd ~/ps2dev-extras/samples/hello
ps2client -h 192.168.1.50 execee host:hello.elf
```

`hello.elf` prints five lines to both the TV and your terminal. `ps2client` keeps
running. It has to, because it is the file server for any `host:` paths the program
opens. Press **Ctrl+C** to detach; the program keeps running on the PS2.

```bash
ps2client -h 192.168.1.50 reset        # back to ps2link, ready for the next ELF
ps2client -h 192.168.1.50 listen       # just watch the log / serve host: files
```

`listen` attaches to a program that is already running, e.g. after you pressed
Ctrl+C. Only one `ps2client` can receive the log at a time; a second one fails with
"console port is in use". `reset` doesn't need the log port, so it can run from another
terminal while `execee` or `listen` is attached.

To avoid typing `-h` every time, put `export PS2HOSTNAME=192.168.1.50` in your
`~/.bashrc`. The sample Makefile then also has `make run` and `make reset`.

This newer ps2client also has `ping` (is ps2link answering?), `health` and
`resetcheck`. See `ps2client` with no arguments, or its README.

---

## Updating

1. Find the new commit you want, e.g. the current head of a repo:
   ```bash
   git ls-remote https://github.com/ps2dev/ps2sdk.git HEAD
   ```
   For the compilers, look at the new `ps2toolchain-ee` commit's
   `config/ps2toolchain-ee-config.sh`, and pin each ref it names
   (`PIN_EE_GCC` etc.) to that ref's current hash.
2. Edit the matching `PIN_*` line(s) at the top of the script.
3. Re-run `./setup-ps2dev.sh`. Only the changed steps and their dependants rebuild.
   If you change a toolchain pin, PS2SDK, gsKit, the host tools and ps2link rebuild too.
4. After a **major** toolchain jump (e.g. GCC 15 → 16), upstream recommends starting
   from an empty prefix:
   ```bash
   rm -rf /usr/local/ps2dev/* ~/ps2dev-src/.state
   ./setup-ps2dev.sh
   ```

Keep the old `VERSIONS.txt` (commit it somewhere) so you can always get back.

---

## Uninstalling

```bash
sudo rm -rf /usr/local/ps2dev
sudo rm -f /etc/profile.d/ps2dev.sh
rm -rf ~/ps2dev-src ~/ps2dev-extras ~/.local/bin/pcsx2 ~/ps2dev-setup.log
rm -rf ~/.config/PCSX2          # PCSX2 settings, memory cards, your BIOS copy
```

Then log out and back in. The apt packages stay. They are ordinary development
packages; remove them with `sudo apt remove ...` if you want (the list is
`APT_PACKAGES` in the script).

---

## Pages read for this

All read on 2026-12-07, at the commits pinned in the script:

- `ps2dev/ps2toolchain`: README, `toolchain.sh`, `config/`, `scripts/001-003`
- `ps2dev/ps2toolchain-ee`, `-iop`, `-dvp`: `config/*-config.sh`, all `scripts/*.sh`, `toolchain.sh`
- `ps2dev/ps2dev`: README (Ubuntu package list), `build-all.sh`, `config/ps2dev-config.sh`, `scripts/001-005`
- `ps2dev/ps2sdk`: README, `Makefile`, `download_dependencies.sh`, `samples/Makefile`, `ee/debug/samples/helloworld`
- `ps2dev/gsKit`: README, `Makefile`, `CMakeLists.txt`
- `ps2dev/ps2sdk-ports`: README, `Makefile`, `build-cmakelibs.sh` (zlib and gsKit handling)
- `ps2dev/ps2link`: README, `Makefile`, `ee/ps2link.c`, `include/hostlink.h`
- `ps2dev/ps2client`: README (commands, ports, exit codes), `Makefile`, `src/ps2link.c`
- `ps2dev/ps2-packer`: README, `Makefile`
- `ps2dev/openvcl` (README) and `jsvennevid/openvcl` (history)
- PCSX2: release v2.8.2 assets, `pcsx2-qt(6)` man page (command-line options)
- Ubuntu 26.04 "resolute" package index (every apt name in the script checked against it)
- `ps2dev.github.io` getting-started page
