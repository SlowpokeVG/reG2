#!/bin/sh
# build_vitagl.sh <vitaGL source dir> <install prefix>: vitaGL with VitaSDK's GCC (VITASDK set) and its default options,
# as VitaSDK's package builds it, into <prefix>/lib and <prefix>/include. The CMake build takes it with
# -DGTA2_VITAGL_PREFIX=<prefix>.
# VitaSDK's package (mid-November 2026) has the garbage collector's thread move the purge lists' indices while the game's
# thread adds the textures it frees to them: entries lost, others freed twice, the GPU heap broken. A retry frees every
# texture at once, ran out of memory and crashed. vitaGL fixed it on 25 and 26 November (9da8357, f9990d6); tested with
# a226645.
set -e
SRC=$1; PREFIX=$2
PATH=$VITASDK/bin:$PATH make -C "$SRC" -j"$(nproc)"
mkdir -p "$PREFIX/lib" "$PREFIX/include"
cp "$SRC/libvitaGL.a" "$PREFIX/lib/"
cp "$SRC/source/vitaGL.h" "$PREFIX/include/"
