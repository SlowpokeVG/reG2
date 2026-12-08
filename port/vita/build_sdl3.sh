#!/bin/sh
# build_sdl3.sh <SDL3 source dir> <install prefix>: SDL3 for the Vita, with VitaSDK's GCC (VITASDK set).
# -fno-short-enums: VitaSDK's GCC makes enums as small as their values, the game is built with clang's int-sized ones,
# and the two share SDL's structs (SDL_AudioSpec, the events). The system's structs are unaffected: their enums are
# 4 bytes either way (each has a 0xFFFFFFFF value). VitaSDK's toolchain file ignores CFLAGS: -DCMAKE_C_FLAGS.
set -e
SRC=$1; PREFIX=$2; B=$PREFIX/build
cmake -S "$SRC" -B "$B" -G Ninja -DCMAKE_TOOLCHAIN_FILE=$VITASDK/share/vita.toolchain.cmake \
    -DCMAKE_C_FLAGS="$CFLAGS -fno-short-enums" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX" -DSDL_SHARED=OFF -DSDL_STATIC=ON \
    -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF
ninja -C "$B"
cmake --install "$B"
