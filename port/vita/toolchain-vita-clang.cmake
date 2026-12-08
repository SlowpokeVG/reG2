# PS Vita: clang compiles (the game needs its MSVC extensions), VitaSDK's GCC links against newlib, libstdc++
# and the system's stubs. VITASDK comes from the environment (or -DVITASDK=<path>), as with VitaSDK's own
# toolchain file. See port/docs/vita.md.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR armv7-a)
set(VITA TRUE)

if(NOT VITASDK)
    set(VITASDK $ENV{VITASDK})
endif()
if(NOT VITASDK OR NOT EXISTS ${VITASDK}/bin/arm-vita-eabi-g++)
    message(FATAL_ERROR "VitaSDK not found: set VITASDK to its folder")
endif()
set(VITASDK ${VITASDK} CACHE PATH "VitaSDK's folder")
set(ENV{VITASDK} ${VITASDK})

# clang 19 or later (the port's #embed): the newest clang-<version> found, else plain clang; -DGTA2_VITA_CLANG_SUFFIX=-22
# for clang-22.
if(NOT DEFINED GTA2_VITA_CLANG_SUFFIX)
    set(suffix "")
    foreach(version 24 23 22 21 20 19)
        find_program(clang_found clang++-${version} NO_CACHE)
        if(clang_found)
            set(suffix -${version})
            break()
        endif()
    endforeach()
    set(GTA2_VITA_CLANG_SUFFIX "${suffix}" CACHE STRING "clang's version suffix: -22 for clang-22")
endif()
set(CMAKE_C_COMPILER clang${GTA2_VITA_CLANG_SUFFIX})
set(CMAKE_CXX_COMPILER clang++${GTA2_VITA_CLANG_SUFFIX})
set(CMAKE_AR ${VITASDK}/bin/arm-vita-eabi-ar CACHE FILEPATH "")
set(CMAKE_RANLIB ${VITASDK}/bin/arm-vita-eabi-ranlib CACHE FILEPATH "")
set(CMAKE_STRIP ${VITASDK}/bin/arm-vita-eabi-strip CACHE FILEPATH "")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

file(GLOB gcc_dirs LIST_DIRECTORIES true ${VITASDK}/arm-vita-eabi/include/c++/*)
list(GET gcc_dirs 0 cxx_inc)

# VitaSDK's ABI: Cortex-A9, NEON, hard float, Thumb-2. No unaligned accesses: the game reads its packed
# structures through casts that tell clang more alignment than they have, and LDRD/STRD/LDM fault on those.
# GCC's TLS is emulated (--disable-tls): clang's thread_local must be too.
set(arch "--target=armv7a-none-eabihf -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -mthumb -mno-unaligned-access -femulated-tls")
set(cxx_inc_flags "-nostdinc++ -isystem ${cxx_inc} -isystem ${cxx_inc}/arm-vita-eabi")
set(CMAKE_C_FLAGS_INIT "${arch} --sysroot=${VITASDK}/arm-vita-eabi -D__vita__ -ffunction-sections -fdata-sections")
set(CMAKE_CXX_FLAGS_INIT "${CMAKE_C_FLAGS_INIT} ${cxx_inc_flags}")

# -q keeps the relocations vita-elf-create needs. VitaSDK's GCC uses short enums and a 4-byte wchar_t, the game
# int-sized enums and a 2-byte one: the libraries the game shares structures with (SDL3) are built with
# -fno-short-enums, and the game's wide strings never reach newlib (compat/src/wstr.cpp).
set(link "${VITASDK}/bin/arm-vita-eabi-g++ -Wl,-q -Wl,-z,nocopyreloc -Wl,--gc-sections -Wl,--no-enum-size-warning,--no-wchar-size-warning")
set(CMAKE_CXX_LINK_EXECUTABLE "${link} <CMAKE_CXX_LINK_FLAGS> <LINK_FLAGS> <OBJECTS> -o <TARGET> <LINK_LIBRARIES>")
set(CMAKE_C_LINK_EXECUTABLE "${CMAKE_CXX_LINK_EXECUTABLE}")

set(VITA_ELF_CREATE ${VITASDK}/bin/vita-elf-create CACHE FILEPATH "")
set(VITA_MAKE_FSELF ${VITASDK}/bin/vita-make-fself CACHE FILEPATH "")
set(VITA_MKSFOEX ${VITASDK}/bin/vita-mksfoex CACHE FILEPATH "")
set(VITA_PACK_VPK ${VITASDK}/bin/vita-pack-vpk CACHE FILEPATH "")

set(CMAKE_FIND_ROOT_PATH ${VITASDK}/arm-vita-eabi)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)
