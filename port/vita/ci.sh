#!/bin/sh
# ci.sh <work folder>: the Vita build from nothing, as .github/workflows/vita.yml runs it, into <work>/build
# (reg2.vpk, and gta2, the ELF a crash dump is read with). Into <work> first, each only when it isn't there yet:
#   vitasdk  VitaSDK, and from its package manager the libraries vitaGL needs (vitaShaRK, SceShaccCgExt, mathneon,
#            taihen);
#   prefix   SDL3 (build_sdl3.sh) and vitaGL (build_vitagl.sh), the versions docs/vita.md names.
# The workflow keeps those two in its cache, keyed on this script and the two it runs: a change here builds them again.
# Everything it downloads is pinned, the archives checked against their SHA-256. Needs curl, git, cmake, ninja, make
# and clang 19 or later. GTA2_VERSION, when set, is the build's version (else port/vita/CMakeLists.txt's).
set -eu

VITASDK_RELEASE=sdk-snapshot-20260825.611.1
VITASDK_FILE=vitasdk-x86_64-linux-gnu-2026-08-25_12-51-16.tar.bz2
VITASDK_SHA256=ff0e1aa1d968222a98836fcb90ed2cd3e6f5b53074e94d69f8057c718b607a06
VDPM_CHANNEL=2026.08
SDL3_VERSION=3.4.18
SDL3_SHA256=9c75cf16330322c217dedd2e0609f1124f1b54b8633e763467b4684d0f4334a3
VITAGL_COMMIT=a226645aa83088ec6824b3e2c695c9bdf5b51217

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
mkdir -p "$1"
WORK=$(cd "$1" && pwd)
PREFIX=$WORK/prefix
DL=$WORK/dl
export VITASDK="$WORK/vitasdk"
mkdir -p "$DL"

# fetch <url> <file> <sha256>: into $DL, once, checked.
fetch() {
    if [ ! -f "$DL/$2" ]; then
        curl -fsSL --retry 3 -o "$DL/$2.part" "$1"
        mv "$DL/$2.part" "$DL/$2"
    fi
    echo "$3  $DL/$2" | sha256sum -c -
}

if [ ! -x "$VITASDK/bin/arm-vita-eabi-gcc" ]; then
    echo "== VitaSDK $VITASDK_RELEASE"
    fetch "https://github.com/vitasdk/autobuilds/releases/download/$VITASDK_RELEASE/$VITASDK_FILE" "$VITASDK_FILE" \
        "$VITASDK_SHA256"
    rm -rf "$VITASDK"
    tar xjf "$DL/$VITASDK_FILE" -C "$WORK"
    "$VITASDK/bin/vdpm" refresh "$VDPM_CHANNEL"
    # vitaGL itself comes from build_vitagl.sh below; the package brings what it links with.
    yes | "$VITASDK/bin/vdpm" install vitaGL
fi

if [ ! -f "$PREFIX/lib/libSDL3.a" ]; then
    echo "== SDL3 $SDL3_VERSION"
    fetch "https://github.com/libsdl-org/SDL/releases/download/release-$SDL3_VERSION/SDL3-$SDL3_VERSION.tar.gz" \
        "SDL3-$SDL3_VERSION.tar.gz" "$SDL3_SHA256"
    rm -rf "$WORK/src/SDL3-$SDL3_VERSION" "$PREFIX/build"
    mkdir -p "$WORK/src"
    tar xzf "$DL/SDL3-$SDL3_VERSION.tar.gz" -C "$WORK/src"
    "$ROOT/port/vita/build_sdl3.sh" "$WORK/src/SDL3-$SDL3_VERSION" "$PREFIX"
fi

if [ ! -f "$PREFIX/lib/libvitaGL.a" ]; then
    echo "== vitaGL $VITAGL_COMMIT"
    rm -rf "$WORK/src/vitaGL"
    git init -q "$WORK/src/vitaGL"
    git -C "$WORK/src/vitaGL" fetch -q --depth 1 https://github.com/Rinnegatamante/vitaGL.git "$VITAGL_COMMIT"
    git -C "$WORK/src/vitaGL" checkout -q FETCH_HEAD
    "$ROOT/port/vita/build_vitagl.sh" "$WORK/src/vitaGL" "$PREFIX"
fi

echo "== reG2"
set -- -DCMAKE_TOOLCHAIN_FILE="$ROOT/port/vita/toolchain-vita-clang.cmake" -DSDL3_DIR="$PREFIX/lib/cmake/SDL3" \
    -DGTA2_VITAGL_PREFIX="$PREFIX" -DCMAKE_BUILD_TYPE=RelWithDebInfo
if [ -n "${GTA2_VERSION:-}" ]; then
    set -- "$@" -DGTA2_VERSION="$GTA2_VERSION"
fi
cmake -S "$ROOT/port/vita" -B "$WORK/build" -G Ninja "$@"
ninja -C "$WORK/build"
ls -l "$WORK/build/reg2.vpk" "$WORK/build/gta2"
