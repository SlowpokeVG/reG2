cmake_minimum_required(VERSION 3.20)
project(gta2_vita C CXX)

# PS Vita build: the Linux port's sources (game, port/src, compat, the gbh_* layer) with the vitaGL renderer of this
# folder in place of the OpenGL ES 3 one, and the game folder on the memory card in place of the first-start setup.
# See port/docs/vita.md.
#   cmake -S port/vita -B build_vita -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/port/vita/toolchain-vita-clang.cmake \
#         -DSDL3_DIR=<prefix>/lib/cmake/SDL3

set(PORT ${CMAKE_CURRENT_LIST_DIR}/..)
set(ROOT ${PORT}/..)

set(GTA2_VERSION "1.3.0" CACHE STRING "reG2's version")
if(NOT GTA2_VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)")
    message(FATAL_ERROR "GTA2_VERSION ${GTA2_VERSION} does not start with x.y.z")
endif()
# The VPK's version: two digits each side of the dot.
math(EXPR vpk_minor "${CMAKE_MATCH_2} * 10 + ${CMAKE_MATCH_3}")
set(vpk_version "0${CMAKE_MATCH_1}.00")
if(vpk_minor LESS 10)
    set(vpk_version "0${CMAKE_MATCH_1}.0${vpk_minor}")
elseif(vpk_minor LESS 100)
    set(vpk_version "0${CMAKE_MATCH_1}.${vpk_minor}")
endif()
file(CONFIGURE OUTPUT reg2_version.h CONTENT "#define GTA2_VERSION \"${GTA2_VERSION}\"
#define GTA2_VERSION_RC 0,0,0,0
#define GTA2_APP_ID \"io.github.reG2_project.reG2\"
")

# The game sources are the VC6 build's gta2_lib_src list, as in port/CMakeLists.txt; NetPlay and NetUi are the
# netcode's (port/net), as there.
file(READ ${ROOT}/CMakeLists.txt top)
string(REGEX MATCH "set\\(gta2_lib_src\n([^)]*)\\)" _ "${top}")
string(REGEX MATCHALL "Source/[^\n ]+\\.cpp" lib_src "${CMAKE_MATCH_1}")
list(REMOVE_ITEM lib_src Source/ImGuiDebug.cpp)
list(FILTER lib_src EXCLUDE REGEX "^Source/(NetPlay|NetUi)\\.cpp$")
list(TRANSFORM lib_src PREPEND ${ROOT}/)

file(GLOB_RECURSE net_game_src CONFIGURE_DEPENDS ${PORT}/net/*.cpp)
list(FILTER net_game_src EXCLUDE REGEX "/(tests|enet)/")

# Everything the Linux build takes from port/, except the OpenGL renderer, the first-start setup and Android's touch
# controls.
file(GLOB port_src CONFIGURE_DEPENDS ${PORT}/src/*.cpp ${PORT}/src/rand/*.cpp ${PORT}/src/pool/*.cpp)
list(FILTER port_src EXCLUDE REGEX "/src/touch_controls\\.cpp$")
set(compat_src bink crt cursor dinput dll guids kernel log main miles mouse pad miles3d registry test_input video_port
    window kernel_posix wstr)
list(TRANSFORM compat_src PREPEND ${PORT}/compat/src/)
list(TRANSFORM compat_src APPEND .cpp)
file(GLOB renderer_src CONFIGURE_DEPENDS ${PORT}/renderer/*.cpp)
list(FILTER renderer_src EXCLUDE REGEX "/renderer/(gl_[a-z_]+|sdl_gl_context|haze)\\.cpp$")
file(GLOB vita_src CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/*.cpp)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(SDL3 REQUIRED CONFIG)

# ENet for the network game's code; no network play yet (GTA2_NET_PLAY), as on the web.
file(GLOB enet_src ${PORT}/net/enet/*.c)
add_library(enet STATIC ${enet_src})
target_include_directories(enet PUBLIC ${PORT}/net/enet/include)
target_include_directories(enet PRIVATE ${CMAKE_CURRENT_LIST_DIR}/enet_include)
target_compile_options(enet PRIVATE -w)
target_compile_definitions(enet PRIVATE HAS_OFFSETOF=1 HAS_SOCKLEN_T=1 HAS_POLL=1 HAS_FCNTL=1 HAS_GETADDRINFO=1 HAS_INET_PTON=1
    HAS_INET_NTOP=1 SOMAXCONN=128) # the Vita's newlib has no SOMAXCONN

# The Bink 1 decoder for the intro (port/3rdParty/libbink), vendored unmodified.
file(GLOB libbink_src ${PORT}/3rdParty/libbink/*.c)
add_library(bink STATIC ${libbink_src})
set_target_properties(bink PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
target_compile_options(bink PRIVATE -w)

# The game relies on what VC6 did with undefined behaviour (uninitialised locals returned on unused paths, null
# checks after use): clang must not optimise on it. ARM's char is unsigned, the game's signed.
add_compile_options(
    -fms-extensions -fshort-wchar -fsigned-char
    -fno-strict-aliasing -fwrapv -ftrivial-auto-var-init=zero -fno-delete-null-pointer-checks -w -Wno-address-of-temporary -Wno-c++11-narrowing)
# Static destructors would fill newlib's atexit slots, and would run while the sound thread still uses those statics.
add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fno-c++-static-destructors>)
add_compile_definitions(_CRT_SECURE_NO_WARNINGS _CRT_NON_CONFORMING_SWPRINTFS GTA2_PORT GTA2_PORT_SDL __NT__)

add_executable(gta2 ${lib_src} ${net_game_src} ${ROOT}/test.cpp ${ROOT}/StdAfx.cpp ${port_src} ${compat_src}
    ${renderer_src} ${vita_src})
set_source_files_properties(${PORT}/compat/src/miles.cpp ${PORT}/compat/src/miles3d.cpp PROPERTIES COMPILE_DEFINITIONS BUILD_MSS)
set_source_files_properties(${PORT}/compat/src/bink.cpp PROPERTIES COMPILE_DEFINITIONS BUILD_BINK)
target_compile_options(gta2 PRIVATE -include ${PORT}/compat/prelude.hpp
    -fno-builtin-wcslen -fno-builtin-wcscpy -fno-builtin-wcscmp -fno-builtin-wcsncmp -fno-builtin-wcschr
    -fno-builtin-wmemcpy -fno-builtin-wmemset -fno-builtin-wmemcmp)
target_include_directories(gta2 PRIVATE ${PORT}/compat/include ${PORT}/include ${PORT}/renderer ${ROOT}/Source ${ROOT}
    ${CMAKE_CURRENT_BINARY_DIR})

# The git commit, as port/CMakeLists.txt looks it up (build_id.cpp).
set(GTA2_COMMIT "$ENV{GTA2_COMMIT}" CACHE STRING "The git commit when git can't find it")
add_custom_target(reg2_commit BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/reg2_commit.h
    COMMAND ${CMAKE_COMMAND} -DSRC=${ROOT} -DOUT=${CMAKE_CURRENT_BINARY_DIR}/reg2_commit.h -DFALLBACK=${GTA2_COMMIT}
        -P ${PORT}/git_commit.cmake)
add_dependencies(gta2 reg2_commit)

# vitaGL with its run-time GLSL compiler (vitaShaRK, which needs ur0:data/libshacccg.suprx on the console), and the
# system modules it and SDL3 call.
# vita-elf-create reads the main thread's stack size from this symbol (platform_vita.cpp), which nothing references:
# --gc-sections would drop it, and the thread would get the default 256 KB.
target_link_options(gta2 PRIVATE -Wl,--undefined=sceUserMainThreadStackSize)
# The port's message boxes once vitaGL runs: vitaGL draws the system's dialog (vgl_context.cpp).
target_link_options(gta2 PRIVATE -Wl,--wrap=SDL_ShowSimpleMessageBox)
# Room for vita-elf-create's SCE data after the code, whatever its size (sce_room.ld)
target_link_options(gta2 PRIVATE -Wl,-T,${CMAKE_CURRENT_LIST_DIR}/sce_room.ld)
set_property(TARGET gta2 APPEND PROPERTY LINK_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/sce_room.ld)
# vitaGL from build_vitagl.sh: VitaSDK's package breaks its GPU heap when many textures are freed at once (a retry).
set(GTA2_VITAGL_PREFIX "" CACHE PATH "Where build_vitagl.sh installed vitaGL")
if(NOT EXISTS "${GTA2_VITAGL_PREFIX}/lib/libvitaGL.a")
    message(FATAL_ERROR "-DGTA2_VITAGL_PREFIX=<prefix> with vitaGL from port/vita/build_vitagl.sh (docs/vita.md)")
endif()
target_include_directories(gta2 BEFORE PRIVATE ${GTA2_VITAGL_PREFIX}/include)
target_link_libraries(gta2 PRIVATE bink enet SDL3::SDL3-static
    ${GTA2_VITAGL_PREFIX}/lib/libvitaGL.a vitashark SceShaccCgExt mathneon taihen_stub_weak SceShaccCg_stub
    SceAppMgr_stub SceAppUtil_stub SceAudio_stub SceAudioIn_stub SceCommonDialog_stub SceCtrl_stub SceDisplay_stub
    SceGxm_stub SceHid_stub SceIme_stub SceKernelDmacMgr_stub SceMotion_stub ScePower_stub SceSysmodule_stub
    SceTouch_stub SceNet_stub SceNetCtl_stub SceRtc_stub pthread m)

include($ENV{VITASDK}/share/vita.cmake REQUIRED)
set(GTA2_VITA_TITLE_ID "REGG00002" CACHE STRING "The VPK's title id: four capitals and five digits")
vita_create_self(eboot.bin gta2 UNSAFE)
set(sce_sys ${CMAKE_CURRENT_LIST_DIR}/sce_sys)
vita_create_vpk(reg2.vpk ${GTA2_VITA_TITLE_ID} eboot.bin
    VERSION ${vpk_version}
    NAME "reG2"
    FILE ${sce_sys}/icon0.png sce_sys/icon0.png
    FILE ${sce_sys}/livearea/contents/bg.png sce_sys/livearea/contents/bg.png
    FILE ${sce_sys}/livearea/contents/startup.png sce_sys/livearea/contents/startup.png
    FILE ${sce_sys}/livearea/contents/template.xml sce_sys/livearea/contents/template.xml)
