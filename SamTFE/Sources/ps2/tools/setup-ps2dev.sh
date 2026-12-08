#!/usr/bin/env bash
# =============================================================================
#  setup-ps2dev.sh - build a pinned PlayStation 2 homebrew toolchain from source
#  Target: fresh native Ubuntu 26.04 (amd64). Run as your normal user:
#
#      chmod +x setup-ps2dev.sh && ./setup-ps2dev.sh
#
#  Safe to re-run: every finished step leaves a "done" marker, and a re-run
#  skips it. If a step fails, fix the cause and run the script again; it picks
#  up at the step that failed.
#
#  Everything is logged to ~/ps2dev-setup.log as well as the screen.
# =============================================================================
#
# HOW THE PS2 TOOLCHAIN IS PUT TOGETHER (read this once)
#
# The PS2 has three different processors you can write code for, so you need
# three cross toolchains ("cross" = runs on your PC, produces code for another
# CPU):
#
#   EE   Emotion Engine, the main CPU (MIPS R5900). Your game runs here.
#        Compiler: mips64r5900el-ps2-elf-gcc (GCC 15)  -> $PS2DEV/ee/bin
#   IOP  I/O Processor (the PS1's CPU). Drivers (.irx modules) for pad, USB,
#        network, sound run here.
#        Compiler: mipsel-none-elf-gcc (GCC 15)        -> $PS2DEV/iop/bin
#   DVP  the vector units VU0/VU1. Only an assembler (dvp-as), plus two
#        preprocessors that make VU code bearable to write: masp and
#        openvcl.                                       -> $PS2DEV/dvp/bin, $PS2DEV/bin
#
# On top of the compilers sits PS2SDK (kernel calls, pad, memory card, network,
# sound, libc glue), and on top of that gsKit (Graphics Synthesizer drawing).
#
# The upstream project ships two "do everything" scripts:
#   ps2dev/ps2dev       build-all.sh -> toolchain, ps2sdk, ps2sdk-ports,
#                                       ps2-packer, ps2client
#   ps2dev/ps2toolchain toolchain.sh -> runs ps2toolchain-dvp, -iop and -ee,
#                                       each of which has its own toolchain.sh
# Both clone everything at "master" (or "main"), so two runs a month apart give
# you two different compilers. That is exactly what we don't want: like the
# Dreamcast port recording its GLdc revision, we want to rebuild the identical
# toolchain later. So this script does what build-all.sh does, in the same
# order, but clones every repository at an exact commit (the PIN_* variables
# below) and runs each sub-toolchain's own toolchain.sh itself. The
# ps2toolchain wrapper repo is skipped because it only calls those three
# scripts; calling them directly also lets a re-run resume per toolchain
# instead of rebuilding all three.
#
# The pins are the heads of each repo's main branch on 2026-12-07, i.e. the
# same set ps2dev's own build-all.sh would have built that day. The compiler
# source trees (binutils, gcc, newlib) are fixed by named release tags inside
# the pinned ps2toolchain-ee/-iop/-dvp commits, so pinning those three pins the
# compilers. VERSIONS.txt records the exact commit hash of every tree that was
# actually built, including those nested ones.
#
# The script uses sudo for exactly three things, all near the start:
#   apt packages, creating/chowning /usr/local/ps2dev, writing
#   /etc/profile.d/ps2dev.sh. All compiling runs as you. Doing the sudo parts
#   first also means the multi-hour build can't stall on a password prompt
#   after sudo's 15-minute credential cache runs out.
# =============================================================================

set -Eeuo pipefail
#  -E  let the error trap below fire inside functions too
#  -e  stop at the first command that fails (instead of carrying on and
#      producing a half-built toolchain that fails mysteriously later)
#  -u  treat a misspelt/unset variable as an error, not an empty string
#  -o pipefail  a pipeline fails if any part fails, not just the last command

# -----------------------------------------------------------------------------
# Settings. Override any of them from the command line, e.g.
#   PS2_IP=192.168.1.50 PS2_GW=192.168.1.1 ./setup-ps2dev.sh
# -----------------------------------------------------------------------------
PS2DEV="${PS2DEV:-/usr/local/ps2dev}"          # install prefix (no spaces!)
SRC_DIR="${SRC_DIR:-$HOME/ps2dev-src}"         # source trees + build dirs
EXTRAS_DIR="${EXTRAS_DIR:-$HOME/ps2dev-extras}" # ps2link files, samples, PCSX2
LOG_FILE="${LOG_FILE:-$HOME/ps2dev-setup.log}"
STATE_DIR="$SRC_DIR/.state"                    # "step done" markers
MIN_FREE_GB="${MIN_FREE_GB:-15}"               # needed during the build
ALLOW_OTHER_UBUNTU="${ALLOW_OTHER_UBUNTU:-0}"  # 1 = skip the 26.04 check

# ps2link network settings, written to IPCONFIG.DAT. Leave empty to keep the
# example file from the ps2link repo and edit it by hand later.
PS2_IP="${PS2_IP:-}"
PS2_NETMASK="${PS2_NETMASK:-255.255.255.0}"
PS2_GW="${PS2_GW:-}"

# -----------------------------------------------------------------------------
# Version pins. To update: change a hash, re-run. The changed step and every
# step that depends on it rebuild; the rest are skipped. (See README.)
# A tag name works too, but a hash is the only thing that can never move.
# -----------------------------------------------------------------------------
PIN_DVP_URL="https://github.com/ps2dev/ps2toolchain-dvp.git"
PIN_DVP="b69d51504e641475195fbc71fc5ce561cd42bf99"   # 2026-11-11: binutils dvp-v2.45.1, masp v0.1.16, openvcl v0.4.0
PIN_IOP_URL="https://github.com/ps2dev/ps2toolchain-iop.git"
PIN_IOP="615c1bce6cbac1a554e4ee207dfefd05267e593f"   # 2026-11-11: binutils 2.45.1, gcc 15.2.0
PIN_EE_URL="https://github.com/ps2dev/ps2toolchain-ee.git"
PIN_EE="9652fddb8d63b6b4d3ac8aa2e6cd5a1179cc1370"    # 2026-11-11: binutils ee-v2.45.1, gcc ee-v15.2.0, newlib ee-v4.6.0
PIN_PS2SDK_URL="https://github.com/ps2dev/ps2sdk.git"
PIN_PS2SDK="50896537637a35f7df44585803bbbc5026e65b23" # 2026-12-03
PIN_PACKER_URL="https://github.com/ps2dev/ps2-packer.git"
PIN_PACKER="d43ac514cd9bcce3e04f0ea54509d88d1f4b9719" # 2026-10-08
PIN_PS2CLIENT_URL="https://github.com/ps2dev/ps2client.git"
PIN_PS2CLIENT="fb229094179a0abd73d1904979b90c7d952df56b" # 2026-11-17
PIN_GSKIT_URL="https://github.com/ps2dev/gsKit.git"
PIN_GSKIT="8ef73d05f022d14b3ded7c70cba670fe333ed61a"  # tag v1.5.1 (2026-09-16), same version ps2sdk-ports pins
PIN_PS2LINK_URL="https://github.com/ps2dev/ps2link.git"
PIN_PS2LINK="b815f41adbb51708a76ba6a81b9929ae6327f08e" # 2026-11-24

# Nested pins: the compiler sources themselves.
# The toolchain repos above don't fix these: their config files name refs
# like "ee-v15.2.0", and in ps2dev's forks of binutils/gcc/newlib those are
# BRANCHES, which can get new commits at any time. So the same toolchain repo
# commit could build a different GCC next year. Every ps2dev build script
# sources the file named in $PS2DEV_CONFIG_OVERRIDE after its own config,
# which is the upstream hook for exactly this; we generate that file from
# the values below (step 5). Each hash is the head of the named ref on
# 2026-12-07.
PIN_EE_BINUTILS="616e51fa6ed9d1e8f4bda7d0087fac30c5398aa9"   # branch ee-v2.45.1
PIN_EE_GCC="df77d03bc1bd5765b40de554918a5ff541202548"        # branch ee-v15.2.0
PIN_EE_NEWLIB="e5ad2eca1e2209e4501dadc0aa355ccf0fb49327"     # branch ee-v4.6.0 (also used for newlib-nano)
PIN_EE_PTHREAD="47a5f4d2504810f5f61750e06abcc0e5c28b7962"    # branch platform_agnostic
PIN_DVP_BINUTILS="3eb45ea37f0efd498d1de3cf9562de07197aefa8"  # branch dvp-v2.45.1
PIN_DVP_MASP="ddb4fa5fb1546e74662979a4e417217c27201c3f"      # tag v0.1.16
PIN_DVP_OPENVCL="5d432985669f9ed2ecde7058a8d2faeb0396b2d4"   # tag v0.4.0
# The IOP compiler is plain upstream GNU (binutils-2_45_1 and
# releases/gcc-15.2.0 from gnu.googlesource.com). Those are official GNU
# release tags, which are never moved, so they are left as upstream names them.

# PCSX2: official AppImage, pinned by version AND checksum. If the download
# is ever swapped or corrupted, sha256sum refuses it.
PCSX2_VERSION="v2.8.2"
PCSX2_URL="https://github.com/PCSX2/pcsx2/releases/download/${PCSX2_VERSION}/pcsx2-${PCSX2_VERSION}-linux-appimage-x64-Qt.AppImage"
PCSX2_SHA256="0c46bb6a88aa2782b10853a7b07cf3387ba99cbef2b966372cd2315b8571abea"

# Ubuntu packages. Upstream's lists (ps2toolchain README: "gcc/clang, make,
# patch, git, texinfo, flex, bison, gsl, gmp, mpfr, mpc and gettext"; ps2dev
# README adds cmake, wget, zlib, autopoint) mapped to 26.04 package names.
# Every name below was checked against the 26.04 ("resolute") archive.
APT_PACKAGES=(
  build-essential gcc g++ make   # host compiler: builds the cross compilers
  patch git                      # fetching and patching sources
  texinfo                        # makeinfo: binutils/gcc refuse to build without it
  flex bison                     # lexer/parser generators used by binutils/gcc
  gettext autopoint              # message catalogs (gcc/binutils configure)
  libgmp-dev libmpfr-dev libmpc-dev  # big-number maths libraries GCC itself needs
  libgsl-dev                     # listed by ps2toolchain's README
  zlib1g-dev                     # ps2-packer links host zlib; gcc's -gz debug compression
  cmake pkgconf                  # masp, openvcl, gsKit build with CMake + pkg-config
  autoconf automake libtool      # not needed today; ps2sdk-ports needs them if you add it later
  wget curl ca-certificates      # downloads
  file                           # used by the verify step
  fuse3                          # PCSX2's AppImage runtime mounts itself with FUSE 3
)

# -----------------------------------------------------------------------------
# Plumbing: logging, step counter, error trap
# -----------------------------------------------------------------------------
TOTAL_STEPS=14
CURRENT_STEP=0
CURRENT_TITLE="startup"
JOBS="$(nproc)"

# Send everything (stdout and stderr) through tee: you see it live and it is
# appended to the log. Process substitution keeps this one line instead of
# wrapping every command.
mkdir -p "$(dirname "$LOG_FILE")"
exec > >(tee -a "$LOG_FILE") 2>&1

say()  { printf '\n\033[1;36m==> %s\033[0m\n' "$*"; }
info() { printf '    %s\n' "$*"; }
warn() { printf '\033[1;33m    WARNING: %s\033[0m\n' "$*"; }
die()  { printf '\n\033[1;31mERROR: %s\033[0m\n' "$*"; exit 1; }

on_error() {
  local code=$? line=$1
  (( BASH_SUBSHELL == 0 )) || return 0   # report once, from the main shell
  printf '\n\033[1;31m*** FAILED in step %s/%s (%s), line %s, exit code %s ***\033[0m\n' \
    "$CURRENT_STEP" "$TOTAL_STEPS" "$CURRENT_TITLE" "$line" "$code"
  printf 'Fix the cause and run the script again: finished steps are skipped,\n'
  printf 'this one starts over. Full log: %s\n' "$LOG_FILE"
  printf 'When sending the log, the lines just above this message matter most.\n'
}
trap 'on_error $LINENO' ERR

# run_step N "title" "fingerprint" function
# A step is skipped when its marker file holds the same fingerprint. The
# fingerprint is the pin (commit hash) of that step plus the pins of the steps
# it builds on, so changing a pin automatically re-runs that step and
# everything downstream of it, and nothing else.
run_step() {
  local n=$1 title=$2 fp=$3 fn=$4
  local marker
  marker="$STATE_DIR/step-$(printf '%02d' "$n").done"
  CURRENT_STEP=$n; CURRENT_TITLE=$title
  say "[step $n/$TOTAL_STEPS] $title"
  if [[ -f "$marker" && "$(cat "$marker")" == "$fp" ]]; then
    info "already done, skipping (delete $marker to force it)"
    return 0
  fi
  local t0=$SECONDS
  "$fn"
  mkdir -p "$STATE_DIR"
  printf '%s' "$fp" > "$marker"
  info "done in $(( (SECONDS - t0) / 60 )) min $(( (SECONDS - t0) % 60 )) s"
}

# clone_pinned DIR URL REF
# Puts DIR at exactly REF. Uses "git init + fetch <hash>" instead of
# "git clone -b", because clone -b only takes branch or tag names, while
# GitHub lets you fetch any commit by its hash. --depth 1 skips the history
# we don't need (gcc's full history is several GB).
clone_pinned() {
  local dir=$1 url=$2 ref=$3
  if [[ ! -d "$dir/.git" ]]; then
    git init -q "$dir"
    git -C "$dir" remote add origin "$url"
  else
    git -C "$dir" remote set-url origin "$url"
  fi
  if [[ "$(git -C "$dir" rev-parse -q --verify 'HEAD^{commit}' 2>/dev/null || true)" == "$ref" ]]; then
    info "$(basename "$dir") already at ${ref:0:12}"
    return 0
  fi
  info "fetching $(basename "$dir") @ ${ref:0:12}"
  git -C "$dir" fetch -q --depth 1 origin "$ref"
  git -C "$dir" checkout -q --force FETCH_HEAD    # "detached HEAD" at the pin
}

# The environment the build itself needs. The same values go into
# /etc/profile.d in step 4 for your future shells; here they are exported so
# this script works before you have logged out and in again.
export PS2DEV
export PS2SDK="$PS2DEV/ps2sdk"
export GSKIT="$PS2DEV/gsKit"
export PATH="$PATH:$PS2DEV/bin:$PS2DEV/ee/bin:$PS2DEV/iop/bin:$PS2DEV/dvp/bin:$PS2SDK/bin"
unset PS2SDKSRC   # a stale PS2SDKSRC from your shell would confuse ps2sdk's Makefile

printf '\n\n############################################################\n'
printf '# setup-ps2dev.sh started %s\n' "$(date -Is)"
printf '############################################################\n'

# -----------------------------------------------------------------------------
# Step 1: pre-flight checks. Fail early and cheaply, not two hours in.
# -----------------------------------------------------------------------------
step_preflight() {
  [[ $EUID -ne 0 ]] || die "Run this as your normal user, not with sudo. It asks for sudo itself when needed."

  # Not WSL / not a container: you asked for a native install, and both have
  # their own quirks (WSL's slow /mnt/c, no FUSE for the AppImage).
  if grep -qi microsoft /proc/sys/kernel/osrelease 2>/dev/null; then
    die "This looks like WSL. This script targets native Ubuntu."
  fi
  [[ ! -f /.dockerenv ]] || warn "This looks like a Docker container; that is not what this script was written for."

  # Ubuntu version. Other versions probably work, but package names were only
  # checked for 26.04, so it's opt-in.
  # shellcheck disable=SC1091
  . /etc/os-release
  info "OS: $PRETTY_NAME, kernel $(uname -r), $(uname -m)"
  [[ "$(uname -m)" == x86_64 ]] || die "Only x86_64 is supported (the PCSX2 AppImage is x86_64)."
  if [[ "${ID:-}" != ubuntu || "${VERSION_ID:-}" != "26.04" ]]; then
    [[ "$ALLOW_OTHER_UBUNTU" == 1 ]] \
      || die "Expected Ubuntu 26.04, found ${PRETTY_NAME:-unknown}. Re-run with ALLOW_OTHER_UBUNTU=1 to try anyway."
    warn "Not Ubuntu 26.04; continuing because ALLOW_OTHER_UBUNTU=1."
  fi

  # PS2DEV path must not contain spaces (upstream requirement; the Makefiles
  # don't quote paths).
  [[ "$PS2DEV" != *" "* && "$PS2DEV" == /* ]] || die "PS2DEV must be an absolute path without spaces: '$PS2DEV'"

  # Disk space. Sources plus build trees of two GCCs peak at roughly 10 GB;
  # the finished toolchain is about 1.5 GB.
  local d free
  for d in "$HOME" "$(dirname "$PS2DEV")"; do
    free=$(df -BG --output=avail "$d" | tail -1 | tr -dc '0-9')
    info "free space on $(df --output=target "$d" | tail -1 | tr -d ' '): ${free} GB"
    (( free >= MIN_FREE_GB )) || die "Need at least ${MIN_FREE_GB} GB free for $d."
  done

  # Internet: GitHub for almost everything, gnu.googlesource.com for the IOP
  # compiler sources. "git ls-remote" tests exactly what the build will do.
  info "checking github.com ..."
  timeout 30 git ls-remote -q "$PIN_PS2SDK_URL" HEAD >/dev/null \
    || die "Cannot reach github.com with git. Check the network/proxy."
  # (Every ps2dev build script sources $PS2DEV_CONFIG_OVERRIDE if it is set,
  #  which is the upstream way to swap a repo URL, e.g. for a mirror. If you
  #  use one, this check is skipped; see README "Troubleshooting".)
  if [[ -n "${PS2DEV_CONFIG_OVERRIDE:-}" ]]; then
    info "PS2DEV_CONFIG_OVERRIDE=$PS2DEV_CONFIG_OVERRIDE is set; skipping the gnu.googlesource.com check"
  else
    info "checking gnu.googlesource.com ..."
    timeout 30 git ls-remote -q https://gnu.googlesource.com/gcc HEAD >/dev/null \
      || die "Cannot reach gnu.googlesource.com (the IOP toolchain clones GCC from there)."
  fi

  # Time and memory warning. GCC is the slow part; it is built three times
  # (IOP, EE stage 1, EE stage 2). The sub-toolchain scripts always use all
  # cores themselves (getconf _NPROCESSORS_ONLN); we use -j$JOBS elsewhere.
  local mem_gb
  mem_gb=$(awk '/MemTotal/ {printf "%d", $2/1024/1024}' /proc/meminfo)
  info "CPU cores: $JOBS, RAM: ${mem_gb} GB"
  info "Expect roughly 30-45 min on 8+ cores, 1.5-3 h on 2-4 cores."
  (( mem_gb >= JOBS / 2 )) || warn "Less than 0.5 GB RAM per core; a parallel GCC build may run out of memory."
}

# -----------------------------------------------------------------------------
# Step 2: apt packages. Skips sudo entirely if everything is already installed.
# -----------------------------------------------------------------------------
step_apt() {
  local missing=() p
  for p in "${APT_PACKAGES[@]}"; do
    dpkg-query -W -f='${Status}' "$p" 2>/dev/null | grep -q "install ok installed" || missing+=("$p")
  done
  if (( ${#missing[@]} == 0 )); then
    info "all ${#APT_PACKAGES[@]} packages already installed"
    return 0
  fi
  info "installing: ${missing[*]}"
  sudo apt-get update
  sudo DEBIAN_FRONTEND=noninteractive apt-get install -y "${missing[@]}"
}

# -----------------------------------------------------------------------------
# Step 3: /usr/local/ps2dev, owned by you. Upstream's recommended setup: the
# prefix is system-wide (one place, outside your home), but owned by your user
# so builds and "make install" never need root.
# -----------------------------------------------------------------------------
step_prefix() {
  if [[ -d "$PS2DEV" && -O "$PS2DEV" && -w "$PS2DEV" ]]; then
    info "$PS2DEV exists and is yours"
  else
    sudo mkdir -p "$PS2DEV"
    sudo chown -R "$(id -un):$(id -gn)" "$PS2DEV"
  fi
  mkdir -p "$SRC_DIR" "$EXTRAS_DIR" "$STATE_DIR"
}

# -----------------------------------------------------------------------------
# Step 4: environment variables in /etc/profile.d/ps2dev.sh
#
# Why profile.d and not ~/.bashrc:
#  - /etc/profile.d/*.sh is read by every login shell, and on Ubuntu the
#    desktop session itself is started from one. So the variables also reach
#    programs that are not started from a bash prompt: VS Code, a CMake GUI,
#    a launcher icon. ~/.bashrc only runs for interactive bash.
#  - It is one file this script owns completely. Writing it is "replace the
#    whole file", so it can never be added twice, and uninstalling is
#    deleting it. Appending to ~/.bashrc needs grep-guards and leaves edits
#    in a file you also edit by hand.
#  The cost: it is read at login, so log out and back in once (or
#  "source /etc/profile.d/ps2dev.sh" in an open terminal).
#
# PATH is appended to, not prepended, so a PS2 tool can never shadow a host
# tool. The case guard stops PATH growing if the file is sourced twice.
# -----------------------------------------------------------------------------
PROFILE_FILE=/etc/profile.d/ps2dev.sh
profile_content() {
  cat <<EOF
# PlayStation 2 homebrew toolchain - written by setup-ps2dev.sh
# Remove this file (and $PS2DEV) to uninstall.
export PS2DEV=$PS2DEV
export PS2SDK="\$PS2DEV/ps2sdk"
export GSKIT="\$PS2DEV/gsKit"
case ":\$PATH:" in
  *":\$PS2DEV/ee/bin:"*) ;;
  *) export PATH="\$PATH:\$PS2DEV/bin:\$PS2DEV/ee/bin:\$PS2DEV/iop/bin:\$PS2DEV/dvp/bin:\$PS2SDK/bin" ;;
esac
EOF
}
step_profile() {
  if [[ -f "$PROFILE_FILE" ]] && [[ "$(cat "$PROFILE_FILE")" == "$(profile_content)" ]]; then
    info "$PROFILE_FILE already up to date"
    return 0
  fi
  profile_content | sudo tee "$PROFILE_FILE" >/dev/null
  sudo chmod 644 "$PROFILE_FILE"
  info "wrote $PROFILE_FILE"
}

# -----------------------------------------------------------------------------
# Steps 5-7: the three cross toolchains. Same order as ps2toolchain's
# toolchain.sh (dvp, iop, ee). Each repo's own toolchain.sh clones its
# binutils/gcc/newlib sources into <repo>/build at the tags named in its
# config/*.sh, configures, builds with all cores and installs into $PS2DEV.
#
# If one of these fails half way and keeps failing on re-run, delete
# $SRC_DIR/<repo>/build so its sources are fetched fresh.
# -----------------------------------------------------------------------------
#
# Nested pinning, in detail: the sub-scripts get a source tree with
#     git clone --depth 1 -b "$REF" ...      (first time)
#     git fetch origin "$REF"; checkout FETCH_HEAD   (folder already exists)
# "clone -b" refuses a commit hash, "fetch <hash>" accepts one. So before
# running toolchain.sh we create each pinned folder as an empty repo with an
# "origin" remote (ps2sdk-ports' fetch.sh does the same); the sub-script then
# takes the fetch path and lands on our exact commit.
# -----------------------------------------------------------------------------
USER_CONFIG_OVERRIDE="${PS2DEV_CONFIG_OVERRIDE:-}"
OVERRIDE_FILE="$SRC_DIR/pins-override.sh"
write_override() {
  mkdir -p "$SRC_DIR"
  cat > "$OVERRIDE_FILE" <<EOF
# Generated by setup-ps2dev.sh: sourced by every ps2toolchain-* config file.
PS2TOOLCHAIN_EE_BINUTILS_DEFAULT_REPO_REF="$PIN_EE_BINUTILS"
PS2TOOLCHAIN_EE_GCC_DEFAULT_REPO_REF="$PIN_EE_GCC"
PS2TOOLCHAIN_EE_NEWLIB_DEFAULT_REPO_REF="$PIN_EE_NEWLIB"
PS2TOOLCHAIN_EE_PTHREAD_EMBEDDED_DEFAULT_REPO_REF="$PIN_EE_PTHREAD"
PS2TOOLCHAIN_DVP_BINUTILS_DEFAULT_REPO_REF="$PIN_DVP_BINUTILS"
PS2TOOLCHAIN_DVP_MASP_DEFAULT_REPO_REF="$PIN_DVP_MASP"
PS2TOOLCHAIN_DVP_OPENVCL_DEFAULT_REPO_REF="$PIN_DVP_OPENVCL"
EOF
  # Your own override file, if you had one (e.g. mirror URLs), wins.
  if [[ -n "$USER_CONFIG_OVERRIDE" ]]; then
    [[ -f "$USER_CONFIG_OVERRIDE" ]] || die "PS2DEV_CONFIG_OVERRIDE=$USER_CONFIG_OVERRIDE does not exist"
    printf 'source "%s"\n' "$USER_CONFIG_OVERRIDE" >> "$OVERRIDE_FILE"
  fi
  export PS2DEV_CONFIG_OVERRIDE="$OVERRIDE_FILE"
}

preseed() {   # toolchain-dir folder url
  local d="$1/build/$2"
  [[ -d "$d/.git" ]] && return 0
  git init -q "$d"
  git -C "$d" remote add origin "$3"
}

build_toolchain() {   # name url pin [folder url]...
  local name=$1 dir="$SRC_DIR/$1"
  clone_pinned "$dir" "$2" "$3"
  shift 3
  while (( $# )); do preseed "$dir" "$1" "$2"; shift 2; done
  write_override
  info "running $name/toolchain.sh (output is long; this is the slow part)"
  ( cd "$dir" && ./toolchain.sh )
}
step_dvp() {
  build_toolchain ps2toolchain-dvp "$PIN_DVP_URL" "$PIN_DVP" \
    binutils-gdb https://github.com/ps2dev/binutils-gdb.git \
    masp         https://github.com/ps2dev/masp.git \
    openvcl      https://github.com/ps2dev/openvcl.git
}
step_iop() {
  build_toolchain ps2toolchain-iop "$PIN_IOP_URL" "$PIN_IOP"
}
step_ee() {
  build_toolchain ps2toolchain-ee "$PIN_EE_URL" "$PIN_EE" \
    binutils-gdb     https://github.com/ps2dev/binutils-gdb.git \
    gcc              https://github.com/ps2dev/gcc.git \
    newlib           https://github.com/ps2dev/newlib.git \
    pthread-embedded https://github.com/ps2dev/pthread-embedded.git
}

# -----------------------------------------------------------------------------
# Step 8: PS2SDK. Same commands as ps2dev's scripts/002-ps2sdk.sh.
# -----------------------------------------------------------------------------
step_ps2sdk() {
  local dir="$SRC_DIR/ps2sdk"
  clone_pinned "$dir" "$PIN_PS2SDK_URL" "$PIN_PS2SDK"
  cd "$dir"
  make -j "$JOBS" clean
  # ps2sdk is a big recursive Makefile. Upstream builds in parallel and, if
  # that trips over a race, falls back to a single job. We do the same.
  if ! make -j "$JOBS"; then
    warn "parallel build failed; retrying with one job (upstream does the same)"
    make -j 1
  fi
  make -j "$JOBS" install     # "install" = copy the release tree into $PS2SDK

  # GCC's default link line asks for -lcglue, -lkernel etc. as part of the C
  # library. Those live in ps2sdk, so the EE compiler can only link a program
  # once these symlinks exist in its own lib directory. Upstream does exactly
  # this; relative links keep the tree relocatable.
  local lib
  for lib in libcglue libpthreadglue libprofglue libkernel libcdvd; do
    ln -sf "../../../ps2sdk/ee/lib/$lib.a" "$PS2DEV/ee/mips64r5900el-ps2-elf/lib/$lib.a"
  done
  cd - >/dev/null
}

# -----------------------------------------------------------------------------
# Step 9: host tools. ps2-packer compresses ELFs (ps2link's own build needs
# it); ps2client is the PC side of ps2link. Both install into $PS2DEV/bin.
# -----------------------------------------------------------------------------
step_hosttools() {
  clone_pinned "$SRC_DIR/ps2-packer" "$PIN_PACKER_URL" "$PIN_PACKER"
  make -C "$SRC_DIR/ps2-packer" clean
  make -C "$SRC_DIR/ps2-packer" -j "$JOBS"
  make -C "$SRC_DIR/ps2-packer" install

  clone_pinned "$SRC_DIR/ps2client" "$PIN_PS2CLIENT_URL" "$PIN_PS2CLIENT"
  make -C "$SRC_DIR/ps2client" clean
  make -C "$SRC_DIR/ps2client" -j "$JOBS"
  make -C "$SRC_DIR/ps2client" install
}

# -----------------------------------------------------------------------------
# Step 10: gsKit (+ dmaKit). We call CMake directly with the toolchain file
# ps2sdk installs ($PS2DEV/share/ps2dev.cmake), exactly as ps2sdk-ports does.
# (gsKit's convenience Makefile points at $PS2SDK/ps2dev.cmake, which current
# ps2sdk no longer installs.) gsKit installs into $GSKIT. Without
# ps2sdk-ports it is built without its optional PNG/JPEG/TIFF loaders, which
# the engine doesn't need: it has its own texture formats.
# Two examples are built for the verify step.
# -----------------------------------------------------------------------------
step_gskit() {
  local dir="$SRC_DIR/gsKit"
  clone_pinned "$dir" "$PIN_GSKIT_URL" "$PIN_GSKIT"
  rm -rf "$dir/build"
  cmake -S "$dir" -B "$dir/build" -Wno-dev \
    -DCMAKE_TOOLCHAIN_FILE="$PS2DEV/share/ps2dev.cmake" \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DBUILD_SHARED_LIBS=OFF \
    -DBUILD_EXAMPLES="basic;cube"
  cmake --build "$dir/build" -j "$JOBS"
  cmake --install "$dir/build"
}

# -----------------------------------------------------------------------------
# Step 11: ps2link, the program that runs on the console and waits for
# ps2client. Current ps2link embeds all its IRX modules inside PS2LINK.ELF,
# so on the memory card / USB stick you only need PS2LINK.ELF and
# IPCONFIG.DAT. The loose IRX files are copied too, as asked, for reference
# and for older loaders that expect them next to the ELF.
# -----------------------------------------------------------------------------
step_ps2link() {
  local dir="$SRC_DIR/ps2link" out="$EXTRAS_DIR/ps2link"
  clone_pinned "$dir" "$PIN_PS2LINK_URL" "$PIN_PS2LINK"
  make -C "$dir" clean
  make -C "$dir"            # small; its Makefile isn't written for -j
  rm -rf "$out"; mkdir -p "$out/irx"
  cp "$dir/bin/PS2LINK.ELF" "$out/"

  if [[ -n "$PS2_IP" ]]; then
    [[ -n "$PS2_GW" ]] || die "PS2_IP is set but PS2_GW (your router's IP) is not."
    # Format: "IP NETMASK GATEWAY", single spaces, one line. Name must be uppercase.
    printf '%s %s %s' "$PS2_IP" "$PS2_NETMASK" "$PS2_GW" > "$out/IPCONFIG.DAT"
    info "IPCONFIG.DAT: $(cat "$out/IPCONFIG.DAT")"
  else
    cp "$dir/bin/IPCONFIG.DAT" "$out/"
    warn "IPCONFIG.DAT is ps2link's example ($(head -c 60 "$out/IPCONFIG.DAT" | tr -d '\r\n')). Edit it for your network (see README)."
  fi

  cp "$dir/iop/ps2link.irx" "$out/irx/PS2LINK.IRX"
  local m
  for m in ps2dev9 ps2ip-nm netman smap ioptrap poweroff udptty; do
    cp "$PS2SDK/iop/irx/$m.irx" "$out/irx/${m^^}.IRX"
  done
  cat > "$out/README.txt" <<'EOF'
Copy PS2LINK.ELF and IPCONFIG.DAT into the same folder on a USB stick
(FAT32) or memory card, e.g. mass:/PS2LINK/, and start PS2LINK.ELF from
uLaunchELF. IPCONFIG.DAT = "PS2_IP NETMASK GATEWAY" on one line.

The irx/ folder is reference only: this ps2link has those modules built in.
EOF
}

# -----------------------------------------------------------------------------
# Step 12: PCSX2.
#
# AppImage vs Flatpak: both are official. AppImage wins here because
#  - it is one file pinned to one version and checksum, the same discipline
#    as the toolchain pins. Flatpak auto-updates by design, so an emulator
#    update could change behaviour between two test runs without you noticing.
#  - it sees your whole home directory, so "pcsx2 -elf ~/anything.elf" just
#    works. Flatpak sandboxes file access unless you add overrides.
#  - nothing else to install (no Flathub remote, no runtimes).
# Flatpak's advantages (sandboxing, desktop integration, auto-update) matter
# more for playing games than for a test bench.
# The AppImage uses the new static "type2" runtime: no libfuse2 needed, only
# fusermount3 from the fuse3 package (installed in step 2).
# -----------------------------------------------------------------------------
step_pcsx2() {
  local dir="$EXTRAS_DIR/pcsx2" file
  file="$dir/pcsx2-${PCSX2_VERSION}.AppImage"
  mkdir -p "$dir" "$HOME/.local/bin"
  if [[ ! -f "$file" ]] || ! echo "$PCSX2_SHA256  $file" | sha256sum -c --quiet - 2>/dev/null; then
    curl -fL --retry 3 -o "$file.part" "$PCSX2_URL"
    echo "$PCSX2_SHA256  $file.part" | sha256sum -c --quiet - \
      || die "PCSX2 download checksum mismatch; not installing it."
    mv "$file.part" "$file"
  fi
  chmod +x "$file"
  # ~/.local/bin is on PATH in Ubuntu's default ~/.profile (once it exists,
  # after the next login), so "pcsx2" works from any terminal.
  ln -sfn "$file" "$HOME/.local/bin/pcsx2"
  info "PCSX2 $PCSX2_VERSION: $file (command: pcsx2)"
}

# -----------------------------------------------------------------------------
# Step 13: VERSIONS.txt. Runs every time (cheap), so it always describes
# what is actually installed. It lists every git tree under $SRC_DIR,
# including the nested binutils/gcc/newlib/lwip/... clones that the pinned
# repos fetched by tag, so the record holds even if a tag is ever moved.
# -----------------------------------------------------------------------------
step_versions() {
  local out="$PS2DEV/VERSIONS.txt" g d
  {
    echo "PS2 toolchain build record"
    echo "Built:   $(date -Is) by setup-ps2dev.sh"
    # shellcheck disable=SC1091
    echo "Host:    $(. /etc/os-release; echo "$PRETTY_NAME"), $(uname -srm)"
    echo "Host cc: $(gcc --version | head -1)"
    echo "PS2DEV:  $PS2DEV"
    echo
    echo "== Compilers =="
    echo "EE   $(mips64r5900el-ps2-elf-gcc --version | head -1)"
    echo "EE   $(mips64r5900el-ps2-elf-ld --version | head -1)"
    echo "IOP  $(mipsel-none-elf-gcc --version | head -1)"
    echo "IOP  $(mipsel-none-elf-ld --version | head -1)"
    echo "DVP  $(dvp-as --version | head -1)"
    echo "     openvcl: $(openvcl --version 2>&1 | head -1 || true)"
    echo
    echo "== Source trees built (URL  commit  describe) =="
    while IFS= read -r g; do
      d=$(dirname "$g")
      printf '%-62s %s  %s\n    %s\n' \
        "${d#"$SRC_DIR"/}" \
        "$(git -C "$d" rev-parse HEAD)" \
        "$(git -C "$d" describe --tags --always 2>/dev/null || true)" \
        "$(git -C "$d" remote get-url origin 2>/dev/null || echo '?')"
    done < <(find "$SRC_DIR" -maxdepth 5 -name .git -type d | sort)
    echo
    echo "== Emulator =="
    echo "PCSX2 $PCSX2_VERSION  sha256 $PCSX2_SHA256"
    echo "      $PCSX2_URL"
    echo
    echo "== Pins used (paste back into setup-ps2dev.sh to rebuild this exact set) =="
    set | grep -E '^PIN_[A-Z0-9_]+=' | grep -v '_URL='
  } > "$out"
  info "wrote $out"
}

# -----------------------------------------------------------------------------
# Step 14: verify. Prove the compiler runs, a PS2SDK sample and a gsKit sample
# link into ELFs, and build a tiny "hello" that prints over the network.
# Samples are copied to ~/ps2dev-extras/samples so the installed SDK stays
# untouched (treat $PS2DEV as read-only once installed).
# -----------------------------------------------------------------------------
step_verify() {
  local s="$EXTRAS_DIR/samples"
  mkdir -p "$s"

  info "EE compiler:  $(command -v mips64r5900el-ps2-elf-gcc)"
  mips64r5900el-ps2-elf-gcc --version | head -1 | sed 's/^/    /'
  info "IOP compiler: $(mipsel-none-elf-gcc --version | head -1)"
  info "VU assembler: $(dvp-as --version | head -1)"
  info "openvcl:      $(command -v openvcl || echo MISSING)"
  info "ps2client:    $(command -v ps2client || echo MISSING)"

  # 1) Official PS2SDK sample: draws text on the TV with the debug library.
  rm -rf "$s/helloworld"
  cp -r "$PS2SDK/samples/debug/helloworld" "$s/helloworld"
  make -C "$s/helloworld" clean all

  # 2) Our own hello: prints to the TV *and* to stdout. Under ps2link, stdout
  #    travels over UDP to ps2client, so this one shows the network log path.
  mkdir -p "$s/hello"
  cat > "$s/hello/hello.c" <<'EOF'
/* hello.c - smallest useful ps2link test.
 * printf()     -> stdout -> ps2link's udptty module -> UDP 18194 -> ps2client
 * scr_printf() -> the debug font on the TV
 */
#include <stdio.h>
#include <unistd.h>
#include <kernel.h>
#include <sifrpc.h>
#include <debug.h>

int main(void)
{
    sceSifInitRpc(0);          /* talk to the IOP (needed by the debug lib) */
    init_scr();                /* set up the GS for the debug text console */

    for (int i = 1; i <= 5; i++) {
        printf("hello from the EE, line %d\n", i);
        scr_printf("hello from the EE, line %d\n", i);
        sleep(1);
    }
    printf("done - use 'ps2client reset' to get back to ps2link\n");
    scr_printf("done\n");
    SleepThread();             /* park here instead of returning */
    return 0;
}
EOF
  cat > "$s/hello/Makefile" <<'EOF'
# Minimal PS2SDK project: name the ELF and objects, pull in the SDK rules.
EE_BIN  = hello.elf
EE_OBJS = hello.o
EE_LIBS = -ldebug

all: $(EE_BIN)

clean:
	rm -f $(EE_BIN) $(EE_OBJS)

# Send to the console (set PS2HOSTNAME or pass -h).
run: $(EE_BIN)
	ps2client execee host:$(EE_BIN)

reset:
	ps2client reset

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.eeglobal
EOF
  make -C "$s/hello" clean all

  # 3) gsKit samples built in step 10.
  cp "$SRC_DIR/gsKit/build/basic.elf" "$SRC_DIR/gsKit/build/cube.elf" "$s/"

  local elf
  for elf in "$s/helloworld/helloworld.elf" "$s/hello/hello.elf" "$s/basic.elf" "$s/cube.elf"; do
    [[ -s "$elf" ]] || die "expected $elf was not built"
    file "$elf" | grep -q 'MIPS' || die "$elf is not a MIPS ELF: $(file -b "$elf")"
    info "OK  $elf"
    info "    $(file -b "$elf" | cut -c1-90)"
  done
}

# -----------------------------------------------------------------------------
# Run it
# -----------------------------------------------------------------------------
DVP_FP="$PIN_DVP $PIN_DVP_BINUTILS $PIN_DVP_MASP $PIN_DVP_OPENVCL"
IOP_FP="$PIN_IOP"
EE_FP="$PIN_EE $PIN_EE_BINUTILS $PIN_EE_GCC $PIN_EE_NEWLIB $PIN_EE_PTHREAD"
SDK_FP="$DVP_FP $IOP_FP $EE_FP $PIN_PS2SDK"

if [[ $EUID -ne 0 ]] && ! sudo -n true 2>/dev/null; then
  say "sudo is needed for apt, /usr/local/ps2dev and /etc/profile.d (steps 2-4)."
  info "Everything after that runs as $(id -un)."
fi

run_step 1  "Pre-flight checks"                       "always-$(date +%s)" step_preflight
run_step 2  "Ubuntu build dependencies (apt)"         "${APT_PACKAGES[*]}" step_apt
run_step 3  "Install prefix $PS2DEV"                  "$PS2DEV $(id -un)"  step_prefix
run_step 4  "Environment ($PROFILE_FILE)"             "$(profile_content | sha256sum)" step_profile
run_step 5  "DVP toolchain (VU assembler, masp, openvcl)" "$DVP_FP"         step_dvp
run_step 6  "IOP toolchain (mipsel-none-elf GCC)"     "$IOP_FP"           step_iop
run_step 7  "EE toolchain (mips64r5900el-ps2-elf GCC + newlib)" "$EE_FP"   step_ee
run_step 8  "PS2SDK"                                  "$SDK_FP"            step_ps2sdk
run_step 9  "Host tools: ps2-packer, ps2client"       "$SDK_FP $PIN_PACKER $PIN_PS2CLIENT" step_hosttools
run_step 10 "gsKit + dmaKit"                          "$SDK_FP $PIN_GSKIT" step_gskit
run_step 11 "ps2link for the console"                 "$SDK_FP $PIN_PACKER $PIN_PS2LINK $PS2_IP $PS2_NETMASK $PS2_GW" step_ps2link
run_step 12 "PCSX2 $PCSX2_VERSION (AppImage)"         "$PCSX2_SHA256"      step_pcsx2
run_step 13 "Write $PS2DEV/VERSIONS.txt"              "always-$(date +%s)" step_versions
run_step 14 "Verify"                                  "always-$(date +%s)" step_verify

say "All done."
cat <<EOF

    Toolchain:  $PS2DEV        (record: $PS2DEV/VERSIONS.txt)
    Sources:    $SRC_DIR
    ps2link:    $EXTRAS_DIR/ps2link/   -> copy to USB stick / memory card
    Samples:    $EXTRAS_DIR/samples/
    Log:        $LOG_FILE

    1. Log out and back in once (loads /etc/profile.d/ps2dev.sh and ~/.local/bin).
       Or, in this terminal only:  source /etc/profile.d/ps2dev.sh

    2. Try a sample in PCSX2 (first start runs a setup wizard; it needs a
       BIOS dumped from your own PS2, see README):
         pcsx2 -elf $EXTRAS_DIR/samples/hello/hello.elf
         pcsx2 -elf $EXTRAS_DIR/samples/cube.elf

    3. On the real PS2 (ps2link running, see README):
         cd $EXTRAS_DIR/samples/hello
         ps2client -h <ps2-ip> execee host:hello.elf
EOF
