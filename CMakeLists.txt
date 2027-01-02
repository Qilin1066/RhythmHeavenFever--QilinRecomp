cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/cmake/pinned_sources.cmake")
# macOS: what players run (the runtime) is built for macOS 10.15, the oldest
# macOS a Vulkan 1.3 MoltenVK runs on; so runtime code avoids std::format,
# which Apple's libc++ only has from 13.3. The developer tools (qilin, the
# tests) need 13.3 and are built for it.
if(APPLE AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET 10.15 CACHE STRING "oldest macOS the runtime runs on")
endif()
# iPadOS and iOS (-DCMAKE_SYSTEM_NAME=iOS, tools/player-kit/ios.cmake): iOS
# 16, the oldest the iOS kit is built for (docs/platforms.md, the iPad).
if(CMAKE_SYSTEM_NAME STREQUAL "iOS" AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET 16.0 CACHE STRING "oldest iOS the runtime runs on")
endif()
# The single source of the version number (see CHANGELOG.md for the scheme).
project(BeatTheBeatQilinRecomp VERSION 0.24.0 LANGUAGES C CXX)

# ---- Language: C++23 everywhere (recompiler, runtime, generated code) ----
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# No C++ modules anywhere: without this, Ninja builds scan every C++ source
# for them with clang-scan-deps, which zig's Clang (the Linux download's
# compiler, and a Windows PC's without LLVM) doesn't have.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# Minimum compilers for the C++23 language and library features we use:
# GCC 14, Clang 19, Xcode 16 (AppleClang 16), Visual Studio 2022 17.10
# (std::expected, std::print, std::ranges, std::string::contains).
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 14)
    message(FATAL_ERROR "GCC ${CMAKE_CXX_COMPILER_VERSION} is too old: C++23 <print> needs GCC 14 or newer")
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 19)
    # Clang 18 lacks the C++20 concepts level libstdc++ requires for std::expected.
    message(FATAL_ERROR "Clang ${CMAKE_CXX_COMPILER_VERSION} is too old: needs Clang 19 or newer")
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 16)
    message(FATAL_ERROR "AppleClang ${CMAKE_CXX_COMPILER_VERSION} is too old: needs Xcode 16 or newer")
elseif(MSVC AND MSVC_VERSION LESS 1940)
    message(FATAL_ERROR "MSVC ${MSVC_VERSION} is too old: needs Visual Studio 2022 17.10 or newer")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "64-bit hosts only (see docs/roadmap-and-design-targets.md)")
endif()

option(QILIN_WERROR "Treat warnings in our own code as errors" OFF)
# iPadOS and iOS: the game's runtime only (the iOS kit, which the Mac
# download carries for "Play on iPad"), for a device or the Simulator.
# QILIN_IOS is defined for every compile: the runtime's iOS side
# (recomp/runtime/ios.cpp, and the #if defined(QILIN_IOS) parts elsewhere).
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(QILIN_IOS ON)
    add_compile_definitions(QILIN_IOS=1)
    enable_language(OBJC)  # recomp/runtime/ios_audio.m: the audio session's I/O buffer
else()
    set(QILIN_IOS OFF)
endif()
# Android (experimental; the NDK's toolchain file sets ANDROID): the game's
# runtime only, for ARM64 phones and tablets (the Android kit,
# tools/player-kit/android.cmake). QILIN_ANDROID is defined for every
# compile: the #if defined(QILIN_ANDROID) parts of the runtime, and the
# touch controls' bridge (recomp/runtime/android_touch.cpp).
if(ANDROID)
    # x86_64 only for CI's self-test APK (android-apk.yml), which the emulator runs natively
    if(NOT CMAKE_ANDROID_ARCH_ABI MATCHES "^(arm64-v8a|x86_64)$")
        message(FATAL_ERROR "the experimental Android kit supports arm64-v8a (and x86_64, for CI's self-test) only")
    endif()
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)  # linked into the app's shared library
    add_compile_definitions(QILIN_ANDROID=1)
endif()

# Sanitizers (GCC and Clang; Mario Kart's option): -DQILIN_SANITIZE=address,undefined
# builds everything with them, and the first report stops the program. CI runs the
# unit tests that way. (QILIN_UBSAN, below, is the differential test's own.)
set(QILIN_SANITIZE "" CACHE STRING "Sanitizers to build with, e.g. address,undefined (GCC, Clang)")
if(QILIN_SANITIZE)
    if(MSVC)
        message(FATAL_ERROR "QILIN_SANITIZE is for GCC and Clang")
    endif()
    add_compile_options(-fsanitize=${QILIN_SANITIZE} -fno-sanitize-recover=all -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=${QILIN_SANITIZE})
endif()

# ---- Warnings for our own targets ----
add_library(qilin_warnings INTERFACE)
if(MSVC)
    target_compile_options(qilin_warnings INTERFACE /W4 /permissive- /utf-8 /Zc:__cplusplus /Zc:preprocessor)
    # fopen/strerror etc. are standard C++; MSVC's "use the _s variants" advice is not.
    target_compile_definitions(qilin_warnings INTERFACE _CRT_SECURE_NO_WARNINGS)
    if(QILIN_WERROR)
        target_compile_options(qilin_warnings INTERFACE /WX)
    endif()
else()
    target_compile_options(qilin_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow)
    if(QILIN_WERROR)
        target_compile_options(qilin_warnings INTERFACE -Werror)
    endif()
endif()

# Developer tools on macOS: macOS 13.3 or later (std::format).
function(qilin_tool target)
    if(APPLE AND NOT QILIN_IOS)
        target_compile_options(${target} PRIVATE -mmacosx-version-min=13.3)
        target_link_options(${target} PRIVATE -mmacosx-version-min=13.3)
    endif()
endfunction()

# ---- The DOL loader: runtime code too (no std::format) ----
# builds.cpp: each known build's description (builds.hpp), which the tools and the runtime read.
add_library(qilin_dol STATIC recomp/src/dol.cpp recomp/src/builds.cpp recomp/src/sha256.cpp recomp/src/sha1.cpp)
target_include_directories(qilin_dol PUBLIC recomp/src recomp/runtime)  # recomp/runtime: path.hpp, command_line.hpp
target_link_libraries(qilin_dol PRIVATE qilin_warnings)

# ---- Compressed disc images (compressed_disc.hpp): GCZ, WIA and RVZ, read in place ----
# The decompressors come from libchdr (BSD-3-Clause) v0.3.0, fetched and
# pinned as in Toy Commander, of which only the libraries it bundles are built:
# the LZMA SDK's decoder (public domain; LZMA, and LZMA2's chunks on top of
# it), miniz (Unlicense; zlib, for GCZ) and zstd's decompressor (taken under
# its BSD licence; RVZ). Its own CMake project is added by hand (SOURCE_SUBDIR
# points nowhere) so its test programs stay out of the build; its CHD library
# is never built (nothing links it). Runtime code: no std::format.
include(FetchContent)
qilin_declare_archive(libchdr https://github.com/rtissera/libchdr/archive/93d8c239ff0d4e8d7722985992649fce12d2463b.tar.gz
    f38fb1b3e907c8927271a57ad6e3c02347eaa2d5803f910880b4b3c3021b3657 SOURCE_SUBDIR no-cmake)
FetchContent_MakeAvailable(libchdr)
set(qilin_saved_shared ${BUILD_SHARED_LIBS})
set(BUILD_SHARED_LIBS OFF)
set(WITH_SYSTEM_ZLIB OFF CACHE BOOL "" FORCE)
set(WITH_SYSTEM_ZSTD OFF CACHE BOOL "" FORCE)
set(WITH_LZMA_ASM OFF CACHE BOOL "" FORCE)  # plain C: no assembler needed on any target
add_subdirectory(${libchdr_SOURCE_DIR} ${libchdr_BINARY_DIR} EXCLUDE_FROM_ALL SYSTEM)
set(BUILD_SHARED_LIBS ${qilin_saved_shared})
# bzip2 is a separate dependency for WIA and RVZ. Build the library only.
qilin_declare_archive(bzip2 https://sourceware.org/pub/bzip2/bzip2-1.0.8.tar.gz
    ab5a03176ee106d3f0fa90e381da478ddae405918153cca248e682cd0c4a2269 SOURCE_SUBDIR no-cmake)
FetchContent_MakeAvailable(bzip2)
add_library(qilin_bzip2 STATIC
    ${bzip2_SOURCE_DIR}/blocksort.c ${bzip2_SOURCE_DIR}/huffman.c
    ${bzip2_SOURCE_DIR}/crctable.c ${bzip2_SOURCE_DIR}/randtable.c
    ${bzip2_SOURCE_DIR}/compress.c ${bzip2_SOURCE_DIR}/decompress.c
    ${bzip2_SOURCE_DIR}/bzlib.c)
target_include_directories(qilin_bzip2 SYSTEM PUBLIC ${bzip2_SOURCE_DIR})
# bzlib.h uses DLL function pointers on Windows unless BZ_EXPORT is defined.
target_compile_definitions(qilin_bzip2 PUBLIC
    $<$<PLATFORM_ID:Windows>:BZ_EXPORT;NOMINMAX>)
configure_file("${bzip2_SOURCE_DIR}/LICENSE" "${CMAKE_BINARY_DIR}/_deps/bzip2-LICENSE.txt" COPYONLY)
set(QILIN_DECOMPRESSORS chdr-lzma miniz zstd qilin_bzip2)
foreach(library IN LISTS QILIN_DECOMPRESSORS)
    set_target_properties(${library} PROPERTIES POSITION_INDEPENDENT_CODE ON)
    if(MSVC)
        target_compile_options(${library} PRIVATE /W0)  # third-party code: its warnings aren't ours
    else()
        target_compile_options(${library} PRIVATE -w)
    endif()
endforeach()
add_library(qilin_compressed STATIC recomp/src/compressed_disc.cpp)
target_include_directories(qilin_compressed PUBLIC recomp/src)
target_include_directories(qilin_compressed SYSTEM PRIVATE ${libchdr_SOURCE_DIR}/deps/lzma-25.01/include
                           ${libchdr_SOURCE_DIR}/deps/miniz-3.1.1 ${libchdr_SOURCE_DIR}/deps/zstd-1.5.7)
target_link_libraries(qilin_compressed PRIVATE ${QILIN_DECOMPRESSORS} qilin_warnings)
set_target_properties(qilin_compressed PROPERTIES POSITION_INDEPENDENT_CODE ON)
# zstd's licence text, which libchdr's copy of its code doesn't carry: for the
# downloads' LICENSES folder (libchdr's LICENSE.txt, the LZMA SDK's LICENSE and
# miniz's notice at the top of miniz.c are in ${libchdr_SOURCE_DIR}).
set(QILIN_ZSTD_LICENSE "${CMAKE_BINARY_DIR}/_deps/zstd-LICENSE.txt")
if(NOT EXISTS "${QILIN_ZSTD_LICENSE}")
    qilin_fetch_file(https://raw.githubusercontent.com/facebook/zstd/v1.5.7/LICENSE "${QILIN_ZSTD_LICENSE}"
                     7055266497633c9025b777c78eb7235af13922117480ed5c674677adc381c9d8)
endif()

# ---- Recompiler core ----
add_library(qilin_core STATIC
    recomp/src/dol_json.cpp
    recomp/src/decoder.cpp
    recomp/src/cfg.cpp
    recomp/src/lifter.cpp
    recomp/src/hwaccess.cpp
    recomp/src/libraries.cpp
    recomp/src/identify.cpp
    recomp/src/extract.cpp
    recomp/src/symbols.cpp
)
target_include_directories(qilin_core PUBLIC recomp/src)
target_link_libraries(qilin_core PUBLIC qilin_dol qilin_compressed PRIVATE qilin_warnings)
qilin_tool(qilin_core)

add_executable(qilin recomp/src/main.cpp)
target_link_libraries(qilin PRIVATE qilin_core qilin_warnings)
if(WIN32)
    target_link_libraries(qilin PRIVATE shell32)  # CommandLineToArgvW (command_line.hpp)
endif()
qilin_tool(qilin)
target_compile_definitions(qilin PRIVATE QILIN_VERSION="${PROJECT_VERSION}")

# ---- Guest runtime (header-only) and the floating-point rules lifted code needs ----
# Lifted code must be bit-exact: no multiply-add contraction and no fast-math.
add_library(qilin_runtime INTERFACE)
target_include_directories(qilin_runtime INTERFACE recomp/runtime host/include)
if(MSVC)
    target_compile_options(qilin_runtime INTERFACE /fp:precise)
else()
    target_compile_options(qilin_runtime INTERFACE -ffp-contract=off -fno-fast-math)
endif()

# Lifted code from `qilin lift` (needs your own main.dol):
#   qilin lift main.dol --out gen && cmake -B build -DQILIN_GEN_DIR=$PWD/gen
# qilin_difftest runs it against the original code (tools/difftest), with
# checked memory: an access outside the mapped guest memory stops.
set(QILIN_GEN_DIR "" CACHE PATH "qilin lift output directory")
# The differential test under UBSan: any undefined behaviour in lifted code
# or the runtime stops the harness (and so the test) with the report.
# MSVC has no UBSan; on Windows, tools/difftest/build_ubsan.py builds the
# harness with zig's Clang instead.
option(QILIN_UBSAN "Build lifted code and qilin_difftest with UBSan (GCC or Clang)" OFF)
if(QILIN_UBSAN AND MSVC)
    message(FATAL_ERROR "QILIN_UBSAN needs GCC or Clang; on Windows use tools/difftest/build_ubsan.py")
endif()
if(QILIN_GEN_DIR)
    file(GLOB QILIN_GEN_SOURCES CONFIGURE_DEPENDS "${QILIN_GEN_DIR}/*.cpp")
    add_library(qilin_gen_checked STATIC ${QILIN_GEN_SOURCES} recomp/runtime/dispatch.cpp recomp/runtime/timebase.cpp)
    target_include_directories(qilin_gen_checked PUBLIC "${QILIN_GEN_DIR}")
    target_compile_definitions(qilin_gen_checked PUBLIC QILIN_CHECKED_MEMORY QILIN_DETERMINISTIC_TIME)
    target_link_libraries(qilin_gen_checked PUBLIC qilin_runtime PRIVATE qilin_warnings)
    if(MSVC)
        # C4702 (unreachable code) comes from MSVC's optimiser after inlining,
        # e.g. after a call to a lifted function that always stops: it follows
        # inlining decisions, not anything the lifter can see or avoid.
        target_compile_options(qilin_gen_checked PRIVATE /wd4702)
    endif()
    add_executable(qilin_difftest tools/difftest/harness.cpp)
    target_link_libraries(qilin_difftest PRIVATE qilin_gen_checked qilin_dol qilin_warnings)
    qilin_tool(qilin_difftest)
    if(QILIN_UBSAN)
        foreach(t qilin_gen_checked qilin_difftest qilin_dol)
            target_compile_options(${t} PRIVATE -fsanitize=undefined -fno-sanitize-recover=all)
        endforeach()
        target_link_options(qilin_difftest PRIVATE -fsanitize=undefined)
    endif()
endif()

enable_testing()

# The downloads' launcher (tools/player-kit/launcher, the same files in every
# QilinRecomp project, copied unchanged from Toy Commander's: ADOPTING.md
# there): its core and tests here, its program in the host section below
# (where SDL3, Dear ImGui and volk are known). Its build test runs the real
# build with stand-in children, and qilin's identify.
option(QILIN_REQUIRE_LAUNCHER_TESTS "Require the launcher's build test (CI): a native build, not a cross-compile" OFF)
if(QILIN_REQUIRE_LAUNCHER_TESTS AND CMAKE_CROSSCOMPILING)
    message(FATAL_ERROR "the launcher's build test needs a native build")
endif()
set(QILIN_LAUNCHER_QILIN qilin)
include(tools/player-kit/launcher/launcher.cmake)

# The game's runtime: qilin_run's own sources (the native functions register
# from static initialisers, so they are the executable's sources, or an
# archive linked whole: a plain static library would drop them), and the
# host side (a window, Vulkan, audio and the keyboard) unless headless.
set(QILIN_RUN_SOURCES
    recomp/runtime/run.cpp
    recomp/runtime/machine.cpp
    host/src/thread_priority.cpp
    recomp/runtime/native.cpp
    recomp/runtime/os.cpp
    recomp/runtime/os_font.cpp
    recomp/runtime/threads.cpp
    recomp/runtime/interrupts.cpp
    recomp/runtime/dvd.cpp
    recomp/runtime/gx.cpp
    recomp/runtime/gx_fifo.cpp
    recomp/runtime/vi.cpp
    recomp/runtime/wpad.cpp
    recomp/runtime/input.cpp
    recomp/runtime/audio.cpp
    recomp/runtime/nand.cpp
    recomp/runtime/save_history.cpp
    recomp/runtime/profile.cpp
    recomp/runtime/coherence.cpp
    recomp/runtime/settings.cpp
    recomp/runtime/bot.cpp
    recomp/runtime/report.cpp
    recomp/runtime/restart.cpp
    recomp/runtime/short_memory.cpp
)
set(QILIN_RUN_HOST_SOURCES recomp/runtime/host.cpp host/src/thread_priority_desktop.cpp recomp/runtime/host_end.cpp recomp/runtime/gx_vulkan.cpp recomp/runtime/fine_condition.cpp recomp/runtime/sent_messages.cpp recomp/runtime/gx_texture.cpp
                           recomp/runtime/menu.cpp recomp/runtime/pause.cpp recomp/runtime/texture_packs.cpp recomp/runtime/texture_png.cpp
                           recomp/runtime/capture.cpp recomp/runtime/png_read.cpp recomp/runtime/png_write.cpp recomp/runtime/phone.cpp
                           recomp/runtime/fsr_constants.cpp)
# AMD's FSR 1 header, built for the CPU as its sample does: its warnings aren't ours.
set_source_files_properties(recomp/runtime/fsr_constants.cpp PROPERTIES COMPILE_OPTIONS "$<IF:$<CXX_COMPILER_ID:MSVC>,/W0,-w>")
if(WIN32)
    list(APPEND QILIN_RUN_HOST_SOURCES recomp/runtime/wasapi.cpp)  # exclusive-mode audio
endif()
if(QILIN_IOS)
    # The app's start-up, Documents and messages; MoltenVK's loader (linked
    # in); the audio session's I/O buffer (docs/platforms.md, the iPad).
    list(APPEND QILIN_RUN_HOST_SOURCES recomp/runtime/ios.cpp recomp/runtime/moltenvk.cpp recomp/runtime/ios_audio.m)
endif()
if(ANDROID)
    # The touch controls' bridge: the app's Java overlay to the Wii Remote's buttons.
    list(APPEND QILIN_RUN_HOST_SOURCES recomp/runtime/android_touch.cpp)
endif()
# Compiled with the lifted code in a developer's build (qilin_gen_runtime),
# into the player kit's runtime otherwise.
set(QILIN_RUN_GEN_SIDE_SOURCES recomp/runtime/dispatch.cpp recomp/runtime/timebase.cpp)
# winmm: timeBeginPeriod (1 ms timers for the audio clock); dwmapi: the
# compositor's vblank times (the vblank lock); ole32: COM for WASAPI's
# exclusive mode; dbghelp: the sampling profiler's names. (avrt.dll is asked
# for as the game runs: recomp/runtime/multimedia_class.hpp.)
set(QILIN_RUN_WIN32_LIBRARIES winmm dwmapi ole32 dbghelp shell32)  # shell32: CommandLineToArgvW
set_source_files_properties(recomp/runtime/menu.cpp PROPERTIES COMPILE_DEFINITIONS QILIN_VERSION="${PROJECT_VERSION}")  # the menu's About
set_source_files_properties(recomp/runtime/run.cpp PROPERTIES COMPILE_DEFINITIONS QILIN_VERSION="${PROJECT_VERSION}")  # the log's first line

# Lifted code from `qilin lift --runtime` (a second directory: the
# difftest's lifts every library, this one calls native code for the
# replaced ones), for a developer's qilin_run:
#   qilin symbols main.dol --decomp third_party/rhf/SOME01 -o pal_symbols.txt
#   qilin lift main.dol --out gen-rt --runtime --symbols pal_symbols.txt
#   cmake -B build-rt -DQILIN_RUNTIME_GEN_DIR=$PWD/gen-rt
set(QILIN_RUNTIME_GEN_DIR "" CACHE PATH "qilin lift --runtime output directory")
option(QILIN_HEADLESS_ONLY "Build qilin_run without a window, Vulkan or audio" OFF)
# The players' downloads (tools/player-kit): the runtime without the lifted
# code, as archives the launcher links the player's own lifted code with.
option(QILIN_PLAYER_KIT "Build the player kit (tools/player-kit): the game's runtime as archives, for the downloads" OFF)
# The launcher's program on its own (it comes with the player kit).
option(QILIN_LAUNCHER "Build the players' launcher program (fetches SDL3, Dear ImGui and volk)" OFF)
if(QILIN_PLAYER_KIT AND QILIN_RUNTIME_GEN_DIR)
    message(FATAL_ERROR "the player kit is built without lifted code: leave QILIN_RUNTIME_GEN_DIR empty")
endif()
if(QILIN_PLAYER_KIT AND QILIN_HEADLESS_ONLY)
    message(FATAL_ERROR "the player kit is the windowed game: leave QILIN_HEADLESS_ONLY off")
endif()

# Embed the open Western replacement font in the runtime and font test.
set(rom_font "${CMAKE_CURRENT_SOURCE_DIR}/third_party/romfont/font_western.bin")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${rom_font}")
file(READ "${rom_font}" rom_font_hex HEX)
string(REGEX REPLACE "(..)" "0x\\1, " rom_font_bytes "${rom_font_hex}")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/font_western.inc" CONTENT "${rom_font_bytes}\n")
set_source_files_properties(recomp/runtime/os_font.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")

# ---- The host side's libraries ----
# Third-party code is fetched at configure time, pinned by hash, and never
# committed: SDL3 (zlib licence; a system SDL3 is used if there is one, but
# never for the player kit, which needs SDL built statically), Khronos'
# Vulkan headers (Apache-2.0; the loader comes through SDL, so no Vulkan SDK
# is needed), Dear ImGui (MIT) and, for the launcher only, volk (MIT). The
# shaders' SPIR-V is committed beside their GLSL (recomp/runtime/shaders/spirv,
# our own code compiled); a stamp of the GLSL's hashes stops the configure if
# they drift apart, and QILIN_BUILD_SHADERS=ON fetches glslang
# (BSD-3/Apache-2.0) to regenerate them. Only fetched when something needs
# them: the game's build (not QILIN_HEADLESS_ONLY), the player kit, the launcher.
if((QILIN_RUNTIME_GEN_DIR AND NOT QILIN_HEADLESS_ONLY) OR QILIN_PLAYER_KIT OR QILIN_LAUNCHER)
    include(FetchContent)
    if(NOT QILIN_PLAYER_KIT)
        find_package(SDL3 CONFIG QUIET)
    endif()
    if(NOT SDL3_FOUND)
        set(SDL_SHARED OFF CACHE BOOL "" FORCE)
        set(SDL_STATIC ON CACHE BOOL "" FORCE)
        set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
        set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(SDL_TESTS OFF CACHE BOOL "" FORCE)
        set(SDL_INSTALL OFF CACHE BOOL "" FORCE)    # the kit installs only its own files
        set(SDL_X11_XTEST OFF CACHE BOOL "" FORCE)  # synthetic input: not needed
        if(ANDROID)
            # Not used on Android: OpenGL ES (the renderer is Vulkan's) and the camera.
            set(SDL_OPENGLES OFF CACHE BOOL "" FORCE)
            set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
        endif()
        if(QILIN_IOS)
            # Not used on iPadOS: OpenGL ES (no OpenGL anywhere), the camera,
            # and HIDAPI, whose Bluetooth controllers would need a Bluetooth
            # permission; controllers come through Apple's GameController.
            set(SDL_OPENGLES OFF CACHE BOOL "" FORCE)
            set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
            set(SDL_HIDAPI OFF CACHE BOOL "" FORCE)
        endif()
        qilin_declare_archive(SDL3 https://github.com/libsdl-org/SDL/archive/refs/tags/release-3.4.20.tar.gz
            5cb56d4223a41283f3c2baf6f1263fba171692409ae405a50417a7c8e7e28deb)
        FetchContent_MakeAvailable(SDL3)
        # SDL's Wayland protocol headers, made from its own XML, before the
        # system's (as Toy Commander's): SDL adds them as a system folder, and
        # zig's compiler (the Linux download's) searches the system's
        # /usr/include first, whose older wayland-client-protocol.h (Ubuntu
        # 22.04's) lacks what SDL uses. SDL includes them in quotes, and
        # -iquote folders come before every -I and -isystem one.
        if(TARGET SDL3-static AND EXISTS "${sdl3_BINARY_DIR}/wayland-generated-protocols" AND NOT MSVC)
            target_compile_options(SDL3-static BEFORE PRIVATE "-iquote${sdl3_BINARY_DIR}/wayland-generated-protocols")
        endif()
    endif()
    qilin_declare_archive(VulkanHeaders https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/v1.3.299.tar.gz
        95bb8fe731469b9e1be532b9d3b4d7d33e28ddbd99a926da7f0eca82a134b92f)
    FetchContent_MakeAvailable(VulkanHeaders)
    # The shaders: GLSL in recomp/runtime/shaders, SPIR-V headers
    # (uint32_t arrays) in its spirv folder, and the GLSL's SHA-256
    # (line endings normalised) in spirv/sources.sha256.
    set(QILIN_SHADERS gx.vert gx.frag gx_ztex.frag copy.vert copy.frag clear.frag present.vert crt.frag plain.frag)
    set(QILIN_SHADER_SRC "${CMAKE_CURRENT_SOURCE_DIR}/recomp/runtime/shaders")
    set(QILIN_SHADER_DIR "${QILIN_SHADER_SRC}/spirv")
    # The passes before the picture is shown (settings: smaa, fsr): SMAA 1x's
    # three, each a vertex and a fragment shader from one source, and AMD FSR
    # 1's two (EASU, RCAS), from one compute source (Billy Hatcher
    # QilinRecomp's). Each: its header's name, its source, glslang's options.
    set(QILIN_POST_VARIANTS
        "smaa1_vert|post/smaa.glsl|-DPASS=1,-DVERTEX,-S,vert" "smaa1_frag|post/smaa.glsl|-DPASS=1,-DFRAGMENT,-S,frag"
        "smaa2_vert|post/smaa.glsl|-DPASS=2,-DVERTEX,-S,vert" "smaa2_frag|post/smaa.glsl|-DPASS=2,-DFRAGMENT,-S,frag"
        "smaa3_vert|post/smaa.glsl|-DPASS=3,-DVERTEX,-S,vert" "smaa3_frag|post/smaa.glsl|-DPASS=3,-DFRAGMENT,-S,frag"
        "fsr_easu|post/fsr.comp|-DEASU" "fsr_rcas|post/fsr.comp|-DRCAS"
        # The picture's last pass with the player's own colours (grade.glsl).
        "plain_graded_frag|plain.frag|-DGRADED" "crt_graded_frag|crt.frag|-DGRADED")
    # Their authors' own sources (SMAA's and FSR 1's, both MIT), pinned by URL
    # and SHA-256 in shaders/post/third_party.txt and never committed: the
    # shaders include them, and the runtime compiles in SMAA's tables and
    # FSR's constants (gx_vulkan.cpp, fsr_constants.cpp).
    set(QILIN_POST_SOURCES "${CMAKE_BINARY_DIR}/_deps/qilin_post")
    qilin_fetch_pinned_sources("${QILIN_SHADER_SRC}/post/third_party.txt" "${QILIN_POST_SOURCES}")
    set(stamp "")
    foreach(shader ${QILIN_SHADERS} gx_tev.glsl grade.glsl post/smaa.glsl post/fsr.comp)
        file(READ "${QILIN_SHADER_SRC}/${shader}" text)
        string(REPLACE "\r" "" text "${text}")
        string(SHA256 hash "${text}")
        string(APPEND stamp "${hash}  ${shader}\n")
        # an edited shader re-runs the configure, so the check (or the stamp) follows it
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${QILIN_SHADER_SRC}/${shader}")
    endforeach()
    option(QILIN_BUILD_SHADERS "Fetch glslang and regenerate the committed SPIR-V from the GLSL" OFF)
    if(QILIN_BUILD_SHADERS)
        set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
        set(ENABLE_HLSL OFF CACHE BOOL "" FORCE)
        set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
        set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
        set(ENABLE_GLSLANG_BINARIES ON CACHE BOOL "" FORCE)
        set(BUILD_EXTERNAL OFF CACHE BOOL "" FORCE)
        qilin_declare_archive(glslang https://github.com/KhronosGroup/glslang/archive/refs/tags/16.6.0.tar.gz
            9c09b901149c729df745057dafa815278aaa101b84d2b6e14f16a42de52f97f2)
        FetchContent_MakeAvailable(glslang)
        set(QILIN_SHADER_HEADERS "")
        foreach(shader ${QILIN_SHADERS})
            string(REPLACE "." "_" name "${shader}")
            set(out "${QILIN_SHADER_DIR}/${name}.h")
            add_custom_command(OUTPUT "${out}"
                COMMAND glslang-standalone -V --target-env vulkan1.3 --vn "k_${name}" -o "${out}" "${QILIN_SHADER_SRC}/${shader}"
                DEPENDS "${QILIN_SHADER_SRC}/${shader}" "${QILIN_SHADER_SRC}/gx_tev.glsl" glslang-standalone
                VERBATIM)
            list(APPEND QILIN_SHADER_HEADERS "${out}")
        endforeach()
        foreach(variant ${QILIN_POST_VARIANTS})
            string(REPLACE "|" ";" parts "${variant}")
            list(GET parts 0 name)
            list(GET parts 1 source)
            list(SUBLIST parts 2 -1 options)
            string(REPLACE "," ";" options "${options}")
            set(out "${QILIN_SHADER_DIR}/${name}.h")
            add_custom_command(OUTPUT "${out}"
                COMMAND glslang-standalone -V --target-env vulkan1.3 --vn "k_${name}" ${options}
                        "-I${QILIN_POST_SOURCES}/smaa" "-I${QILIN_POST_SOURCES}/fsr1" -o "${out}" "${QILIN_SHADER_SRC}/${source}"
                DEPENDS "${QILIN_SHADER_SRC}/${source}" "${QILIN_SHADER_SRC}/grade.glsl" glslang-standalone
                VERBATIM)
            list(APPEND QILIN_SHADER_HEADERS "${out}")
        endforeach()
        file(WRITE "${QILIN_SHADER_DIR}/sources.sha256" "${stamp}")
        add_custom_target(qilin_shaders DEPENDS ${QILIN_SHADER_HEADERS})
    else()
        file(READ "${QILIN_SHADER_DIR}/sources.sha256" committed)
        string(REPLACE "\r" "" committed "${committed}")
        if(NOT committed STREQUAL stamp)
            message(FATAL_ERROR "The shaders' GLSL changed since their SPIR-V was generated: "
                                "configure once with -DQILIN_BUILD_SHADERS=ON and commit recomp/runtime/shaders/spirv")
        endif()
    endif()

    # Dear ImGui (MIT) for the settings menu, as the other Qilin recomps
    # draw theirs: the same release (v1.93.0), its core and its SDL3 and
    # Vulkan backends, fetched and pinned like SDL3. Its Vulkan backend
    # loads the functions through the renderer's loader (no prototypes).
    qilin_declare_archive(imgui https://github.com/ocornut/imgui/archive/c1aaac65e896a45f81f47a4d68f9959e0f86c859.tar.gz
        b3d8f99838bb3ff05e14185562345f85e00c032da4d8fc277608d7898d847114)
    FetchContent_MakeAvailable(imgui)
    add_library(qilin_imgui STATIC
        ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_draw.cpp ${imgui_SOURCE_DIR}/imgui_tables.cpp
        ${imgui_SOURCE_DIR}/imgui_widgets.cpp ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp)
    target_include_directories(qilin_imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
    target_compile_definitions(qilin_imgui PUBLIC IMGUI_IMPL_VULKAN_NO_PROTOTYPES VK_NO_PROTOTYPES IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
    target_link_libraries(qilin_imgui PUBLIC SDL3::SDL3 Vulkan::Headers)
    if(MSVC)
        target_compile_options(qilin_imgui PRIVATE /W0)  # third-party code: its warnings aren't ours
    else()
        target_compile_options(qilin_imgui PRIVATE -w)
    endif()

    # volk (MIT), for the launcher's Vulkan check only (the game loads Vulkan
    # through SDL): one C file, fetched and pinned, without its own CMake
    # project (SOURCE_SUBDIR points nowhere).
    qilin_declare_archive(volk https://github.com/zeux/volk/archive/refs/tags/vulkan-sdk-1.3.296.0.tar.gz
        8ffd0e81e29688f4abaa39e598937160b098228f37503903b10d481d4862ab85 SOURCE_SUBDIR no-cmake)
    FetchContent_MakeAvailable(volk)
    add_library(qilin_volk STATIC ${volk_SOURCE_DIR}/volk.c)
    target_include_directories(qilin_volk PUBLIC ${volk_SOURCE_DIR})
    target_link_libraries(qilin_volk PUBLIC Vulkan::Headers ${CMAKE_DL_LIBS})
    target_compile_definitions(qilin_volk PUBLIC VK_NO_PROTOTYPES)

    # The sound for a playback device of a low rate (audio_band_limit.hpp), through SDL's change of rate.
    if(NOT QILIN_IOS AND NOT ANDROID)
        add_executable(qilin_band_limit_test recomp/tests/band_limit_test.cpp)
        target_include_directories(qilin_band_limit_test PRIVATE recomp/runtime)
        target_link_libraries(qilin_band_limit_test PRIVATE SDL3::SDL3 qilin_warnings)
        qilin_tool(qilin_band_limit_test)
        add_test(NAME qilin_band_limit_test COMMAND qilin_band_limit_test)
    endif()

    # The downloads' launcher, `Play Beat the Beat` (Windows: .exe; macOS:
    # the app's program), which reads kit/game.txt (tools/player-kit/launcher).
    find_package(Threads REQUIRED)
    if(NOT QILIN_IOS AND NOT ANDROID)  # the launcher is the Mac's: the iOS and Android kits are the game alone
        qilin_launcher_program(IMGUI_DIR ${imgui_SOURCE_DIR} LIBRARIES qilin_imgui qilin_volk SDL3::SDL3 Threads::Threads)
    endif()
    if(WIN32)
        # The launcher's icon for the game too, which the player's PC links
        # (the player kit's icon.o; QILIN_WINDOWS_RESOURCES is launcher.cmake's).
        if(QILIN_WINDOWS_RESOURCES)
            # (recomp/res/game.rc: the icon and the game's manifest, UTF-8 and long paths)
            add_library(qilin_game_icon OBJECT recomp/res/game.rc)
        elseif(QILIN_PLAYER_KIT)
            message(FATAL_ERROR "the player kit needs QILIN_WINDOWS_RESOURCES=ON (the game's icon and manifest)")
        endif()
    endif()
endif()

# Windows: the game's manifest (UTF-8 for every narrow path and string, long paths, so a data
# folder deeper than 260 characters works): MSVC's linker takes the .manifest, MinGW links the
# resource (where there is a resource compiler: QILIN_WINDOWS_RESOURCES, launcher.cmake's).
function(beatthebeat_manifest target)
    if(MSVC)
        target_sources(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/recomp/res/beatthebeat.manifest)
    elseif(WIN32 AND QILIN_WINDOWS_RESOURCES)
        target_sources(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/recomp/res/game.rc)
    endif()
endfunction()
# qilin too (the launcher runs it to unpack a disc image): paths past 260 characters, as deep
# staging folders under OneDrive make them, where Windows allows them; before, "can't create
# ...: No such file or directory" and the extraction stopped.
if(MSVC)
    target_sources(qilin PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/recomp/res/beatthebeat.manifest)
elseif(WIN32 AND QILIN_WINDOWS_RESOURCES)
    target_sources(qilin PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/recomp/res/tool.rc)
endif()

# The game: qilin_run, from `qilin lift --runtime` output.
# Checked memory for now (bring-up): an access outside the memory lifted code
# may use stops with the address and the instruction.
if(QILIN_RUNTIME_GEN_DIR)
    file(GLOB QILIN_RUNTIME_GEN_SOURCES CONFIGURE_DEPENDS "${QILIN_RUNTIME_GEN_DIR}/*.cpp")
    add_library(qilin_gen_runtime STATIC ${QILIN_RUNTIME_GEN_SOURCES} ${QILIN_RUN_GEN_SIDE_SOURCES})
    target_include_directories(qilin_gen_runtime PUBLIC "${QILIN_RUNTIME_GEN_DIR}")
    # QILIN_APPROX_ESTIMATES: frsqrte/fres approximated where Broadway's table
    # is needed (guest.hpp); the difftest's build keeps stopping there.
    target_compile_definitions(qilin_gen_runtime PUBLIC QILIN_APPROX_ESTIMATES)
    # Checked memory: every lifted load and store tested against the regions
    # lifted code may use, stopping with the address and the instruction.
    # For bring-up (the default); OFF for speed once a run is known good.
    option(QILIN_RUNTIME_CHECKED "Check every guest memory access of lifted code (bring-up)" ON)
    if(QILIN_RUNTIME_CHECKED)
        target_compile_definitions(qilin_gen_runtime PUBLIC QILIN_CHECKED_MEMORY)
    endif()
    target_link_libraries(qilin_gen_runtime PUBLIC qilin_runtime PRIVATE qilin_warnings)
    if(MSVC)
        target_compile_options(qilin_gen_runtime PRIVATE /wd4702)  # as for qilin_gen_checked
    endif()
    add_executable(qilin_run ${QILIN_RUN_SOURCES})
    beatthebeat_manifest(qilin_run)
    target_link_libraries(qilin_run PRIVATE qilin_gen_runtime qilin_dol qilin_warnings)
    if(WIN32)
        target_link_libraries(qilin_run PRIVATE ${QILIN_RUN_WIN32_LIBRARIES})
    endif()
    # Debug symbols in an optimised build, for the sampling profiler
    # (QILIN_SAMPLE=1) and debuggers: the same code, with names.
    option(QILIN_DEBUG_SYMBOLS "Debug symbols in the game's optimised build (profiling)" OFF)
    if(QILIN_DEBUG_SYMBOLS)
        if(MSVC)
            target_compile_options(qilin_gen_runtime PRIVATE /Zi)
            target_compile_options(qilin_run PRIVATE /Zi)
            target_link_options(qilin_run PRIVATE /DEBUG /OPT:REF /OPT:ICF)
        else()
            target_compile_options(qilin_gen_runtime PRIVATE -g)
            target_compile_options(qilin_run PRIVATE -g)
        endif()
    endif()
    # Link-time optimisation: lifted functions call each other across the
    # generated files; LTO lets the compiler inline across them. Slower to
    # build.
    option(QILIN_LTO "Link-time optimisation for the game's code" OFF)
    if(QILIN_LTO)
        include(CheckIPOSupported)
        check_ipo_supported(RESULT qilin_ipo OUTPUT qilin_ipo_why)
        if(NOT qilin_ipo)
            message(FATAL_ERROR "QILIN_LTO: this toolchain can't do link-time optimisation: ${qilin_ipo_why}")
        endif()
        set_property(TARGET qilin_gen_runtime qilin_run PROPERTY INTERPROCEDURAL_OPTIMIZATION ON)
    endif()
    # QILIN_HEADLESS_ONLY builds without a window, Vulkan or audio
    # (QILIN_HEADLESS=1 also runs a full build without a window).
    if(QILIN_HEADLESS_ONLY)
        target_compile_definitions(qilin_run PRIVATE QILIN_HEADLESS_ONLY)
    else()
        if(QILIN_BUILD_SHADERS)
            add_dependencies(qilin_run qilin_shaders)
        endif()
        target_sources(qilin_run PRIVATE ${QILIN_RUN_HOST_SOURCES})
        target_include_directories(qilin_run PRIVATE "${QILIN_SHADER_DIR}" "${QILIN_POST_SOURCES}")
        target_link_libraries(qilin_run PRIVATE SDL3::SDL3 Vulkan::Headers qilin_imgui)
    endif()
endif()

# ---- The player kit: everything the game needs but the code lifted from main.dol ----
# For the downloads (tools/player-kit), as Toy Commander's and Punch-Out's:
#   kit/lib/libbeatthebeat_kit.a   the runtime (qilin_run's sources, the
#                                  dispatcher and time base), linked whole:
#                                  its native functions register themselves
#   kit/lib/libbeatthebeat_libs.a  what it links: the DOL loader, Dear ImGui, SDL3
#   kit/include/                   the headers the lifted code includes
#   kit/qilin, kit/rhf/            the recompiler, and the decomp's symbols
#                                  and splits that `qilin symbols` ports
#   kit/build-flags.txt            how the launcher (tools/player-kit/launcher,
#                                  build.cpp) compiles and links the code it
#                                  lifts from the player's own main.dol
# Windows: cross-compiled on Linux with llvm-mingw (package.sh). Linux: built
# with the zig the download bundles, so the archives' libc++ is the one the
# player's compiles link with (package-linux.sh). macOS: universal, with
# Apple's clang (package-macos.sh, tools/player-kit/macos.cmake). The
# memory checks are off, as the installer's default build.
# What the lifted code is compiled with, in build-flags.txt: as
# qilin_gen_runtime's (CMake's Release flags, qilin_runtime's floating-point
# rules, QILIN_APPROX_ESTIMATES).
set(QILIN_LIFTED_OPTIONS -ffp-contract=off -fno-fast-math -DQILIN_APPROX_ESTIMATES)
# The iOS kit (iPadOS and iOS, a device or the Simulator) is the Mac
# download's too, but built for iOS: tools/player-kit/ios.cmake. The
# experimental Android kit (ARM64) is a download of its own, which builds an
# app on the player's PC: tools/player-kit/android.cmake.
if(ANDROID)
    include(tools/player-kit/android.cmake)
elseif(QILIN_IOS)
    include(tools/player-kit/ios.cmake)
elseif(APPLE)
    include(tools/player-kit/macos.cmake)
endif()
# The runtime without lifted code, wherever the host side's libraries are
# there and no lifted code is: the player kit's, and (QILIN_LAUNCHER) a
# check that the whole game program compiles and links with stand-ins for
# the lifted code (beatthebeat_runtime_check, tools/player-kit/link_check.cpp).
if(TARGET qilin_imgui AND NOT QILIN_RUNTIME_GEN_DIR)
    add_library(beatthebeat_runtime STATIC ${QILIN_RUN_SOURCES} ${QILIN_RUN_HOST_SOURCES} ${QILIN_RUN_GEN_SIDE_SOURCES})
    target_compile_definitions(beatthebeat_runtime PRIVATE QILIN_APPROX_ESTIMATES)
    target_include_directories(beatthebeat_runtime PRIVATE "${QILIN_SHADER_DIR}" "${QILIN_POST_SOURCES}")
    target_link_libraries(beatthebeat_runtime PRIVATE qilin_runtime qilin_dol SDL3::SDL3 Vulkan::Headers qilin_imgui qilin_warnings)
    if(WIN32)
        target_link_libraries(beatthebeat_runtime PRIVATE ${QILIN_RUN_WIN32_LIBRARIES})
    endif()
    if(MINGW)
        # Windows 10's API (SetProcessInformation and the like): MinGW's
        # headers default to an older Windows, MSVC's SDK to the newest.
        # zig c++ already defines _WIN32_WINNT as Windows 10; defining it
        # again is a -Wmacro-redefined error under QILIN_WERROR.
        include(CheckCXXSourceCompiles)
        check_cxx_source_compiles("
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#error older Windows
#endif
int main() { return 0; }" QILIN_WIN32_WINNT_IS_WIN10)
        if(NOT QILIN_WIN32_WINNT_IS_WIN10)
            target_compile_definitions(beatthebeat_runtime PRIVATE _WIN32_WINNT=0x0A00)
        endif()
        target_compile_definitions(beatthebeat_runtime PRIVATE WINVER=0x0A00)
    endif()
    if(QILIN_BUILD_SHADERS)
        add_dependencies(beatthebeat_runtime qilin_shaders)
    endif()
    if(QILIN_IOS)
        # A Metal window and MoltenVK's Vulkan types (VK_EXT_metal_surface).
        target_compile_definitions(beatthebeat_runtime PRIVATE VK_USE_PLATFORM_METAL_EXT)
    endif()
    if(NOT QILIN_PLAYER_KIT AND NOT QILIN_IOS AND NOT ANDROID)
        add_executable(beatthebeat_runtime_check tools/player-kit/link_check.cpp)
        beatthebeat_manifest(beatthebeat_runtime_check)
        target_include_directories(beatthebeat_runtime_check PRIVATE recomp/runtime)
        target_link_libraries(beatthebeat_runtime_check PRIVATE "$<LINK_LIBRARY:WHOLE_ARCHIVE,beatthebeat_runtime>" qilin_warnings)
        # The renderer's pictures, from GX state and draws made by hand (a window that is never shown; skipped
        # without a Vulkan 1.3 device).
        add_executable(qilin_render_test recomp/tests/render_test.cpp)
        target_include_directories(qilin_render_test PRIVATE recomp/runtime)
        target_link_libraries(qilin_render_test PRIVATE beatthebeat_runtime qilin_runtime SDL3::SDL3 qilin_warnings)
        qilin_tool(qilin_render_test)
        add_test(NAME qilin_render_test COMMAND qilin_render_test)
        add_test(NAME qilin_efb_idle_copy_test COMMAND qilin_render_test --idle-copy)
        add_test(NAME qilin_first_surfaces_test COMMAND qilin_render_test --first-surfaces)
        set_tests_properties(qilin_efb_idle_copy_test qilin_first_surfaces_test PROPERTIES SKIP_RETURN_CODE 77)
        set_tests_properties(qilin_render_test PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
        add_executable(qilin_png_test recomp/tests/png_test.cpp)
        target_include_directories(qilin_png_test PRIVATE recomp/runtime)
        target_link_libraries(qilin_png_test PRIVATE beatthebeat_runtime qilin_runtime SDL3::SDL3 qilin_warnings)
        qilin_tool(qilin_png_test)
        add_test(NAME qilin_png_test COMMAND qilin_png_test)
        # The host side (host.cpp) with SDL's own virtual controllers, no window shown and no sound heard.
        add_executable(qilin_host_test recomp/tests/host_test.cpp)
        target_include_directories(qilin_host_test PRIVATE recomp/runtime)
        target_link_libraries(qilin_host_test PRIVATE beatthebeat_runtime qilin_runtime qilin_dol SDL3::SDL3 Vulkan::Headers qilin_imgui qilin_warnings)
        if(WIN32)
            target_link_libraries(qilin_host_test PRIVATE ${QILIN_RUN_WIN32_LIBRARIES})
        endif()
        qilin_tool(qilin_host_test)
        add_test(NAME qilin_host_test COMMAND qilin_host_test)
        # The settings menu in its languages: every text has its phrase (menu_text.hpp), and every page fits a
        # computer's window and, drawn as a phone or tablet has it, theirs. No window and no graphics card.
        add_executable(qilin_menu_text_test recomp/tests/menu_text_test.cpp)
        target_include_directories(qilin_menu_text_test PRIVATE recomp/runtime)
        target_link_libraries(qilin_menu_text_test PRIVATE qilin_imgui qilin_warnings)
        qilin_tool(qilin_menu_text_test)
        add_test(NAME qilin_menu_text_test COMMAND qilin_menu_text_test ${CMAKE_SOURCE_DIR}/recomp/runtime)
        foreach(test qilin_menu_layout_test qilin_menu_layout_phone_test)
            add_executable(${test} recomp/tests/menu_layout_test.cpp)
            target_include_directories(${test} PRIVATE recomp/runtime)
            target_link_libraries(${test} PRIVATE beatthebeat_runtime qilin_runtime qilin_dol SDL3::SDL3 Vulkan::Headers qilin_imgui qilin_warnings)
            qilin_tool(${test})
            add_test(NAME ${test} COMMAND ${test})
        endforeach()
        target_compile_definitions(qilin_menu_layout_phone_test PRIVATE QILIN_MENU_HANDHELD=1)
        if(NOT MSVC)  # menu.cpp's Vulkan structures, {sType} with the rest zeroed
            set_source_files_properties(recomp/tests/menu_layout_test.cpp PROPERTIES COMPILE_OPTIONS -Wno-missing-field-initializers)
        endif()
    endif()
endif()
if(QILIN_PLAYER_KIT)
    if(NOT TARGET SDL3-static)
        message(FATAL_ERROR "the player kit needs SDL3 built statically (it is fetched: no system SDL3)")
    endif()
    if(MSVC)
        # Its archives are merged with GNU ar's scripts and linked by the kit's own MinGW clang;
        # MSVC's lib.exe built everything first and then failed at the last step, with "The
        # archiver succeeded without writing the player-kit archive".
        message(FATAL_ERROR "the Windows player kit is built with LLVM-MinGW or GCC (MinGW), not MSVC: "
                            "configure with tools/player-kit/mingw-cross.cmake or a MinGW toolchain, or without -DQILIN_PLAYER_KIT=ON")
    endif()
    set(kit_whole beatthebeat_runtime)
    set(kit_libraries qilin_dol qilin_imgui SDL3-static)
    set(kit_runtime "${CMAKE_BINARY_DIR}/kit/libbeatthebeat_kit.a")
    set(kit_archive "${CMAKE_BINARY_DIR}/kit/libbeatthebeat_libs.a")
    string(JOIN " " lifted_text ${QILIN_LIFTED_OPTIONS})
    if(ANDROID)
        qilin_player_kit_android()  # tools/player-kit/android.cmake
    elseif(QILIN_IOS)
        qilin_player_kit_ios()  # tools/player-kit/ios.cmake
    elseif(APPLE)
        qilin_player_kit_macos()  # tools/player-kit/macos.cmake
    else()
        set(mri "CREATE ${kit_archive}\n")
        foreach(library IN LISTS kit_libraries)
            string(APPEND mri "ADDLIB $<TARGET_FILE:${library}>\n")
        endforeach()
        string(APPEND mri "SAVE\nEND\n")
        file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/kit/beatthebeat_libs.mri" CONTENT "${mri}")
        add_custom_command(OUTPUT "${kit_archive}" "${kit_runtime}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/kit"
            COMMAND "${CMAKE_COMMAND}" "-DAR=${CMAKE_AR}" "-DMRI=${CMAKE_BINARY_DIR}/kit/beatthebeat_libs.mri" "-DOUT=${kit_archive}"
                    -P "${CMAKE_SOURCE_DIR}/tools/player-kit/merge.cmake"
            COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:${kit_whole}>" "${kit_runtime}"
            DEPENDS ${kit_libraries} ${kit_whole} "${CMAKE_BINARY_DIR}/kit/beatthebeat_libs.mri"
            COMMENT "Merging the player kit's libraries" VERBATIM)
        add_custom_target(beatthebeat_kit ALL DEPENDS "${kit_archive}" "${kit_runtime}")
        if(WIN32)
            # The system libraries SDL3 and the runtime need (MinGW names).
            # The main thread's stack, 8 MB as on Linux. The threads that run
            # guest code set their own, the same size (kGuestStackBytes,
            # recomp/runtime/machine.hpp): lifted calls nest as deeply as the guest's.
            set(kit_system_libraries -lm -lkernel32 -luser32 -lgdi32 -lwinmm -limm32 -lole32 -loleaut32 -lversion -luuid -ladvapi32
                -lsetupapi -lshell32 -ldinput8 -lwinspool -lcomdlg32 -ldwmapi -ldbghelp)
            set(kit_ldflags "-static -O2 -Wl,--stack,8388608")
            set(kit_icon " $kit/lib/icon.o")
            set(kit_native "")  # the launcher's default, -march=native
        elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            # SDL3 loads X11, Wayland, the sound servers and Vulkan at run
            # time: the game links only glibc's own libraries (and zig's libc++).
            set(kit_system_libraries -lm -ldl -lpthread -lrt)
            set(kit_ldflags "-O2")
            # -g0: zig c++ writes debug information of its own accord. It took 27 to 35 % of a compile's
            # time and made its object 7 to 14 times as large (measured on lifted code, zig 0.17.1).
            string(PREPEND lifted_text "-g0 ")
            set(kit_icon "")
            # For the player's processor: x86-64's -march. ARM64 stays portable, as the packaged runtime is: a
            # processor can be known by a name whose instructions (SVE) its firmware or kernel doesn't offer, and
            # the game then ends with "illegal instruction". zig also builds C++ support libraries as it links, so
            # the link is told the same (MetropolisStreetRacer--QilinRecomp#4).
            if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
                set(kit_native "native = -mcpu=generic\n")
                string(APPEND kit_ldflags " -mcpu=generic")
            else()
                set(kit_native "native = -march=native\n")
            endif()
            # The system the game is compiled for, named: the C library this kit was built on, not the player's. Left
            # out, zig looks at the player's system (/usr/bin/env, its libc, /usr/include) at each call, and the game
            # asks for that C library's newest parts: it then stops starting where another one is in place (a Flatpak's
            # or Steam's container, Bazzite and Silverblue gone back to an earlier image).
            if(CMAKE_CXX_COMPILER MATCHES "zig")
                execute_process(COMMAND getconf GNU_LIBC_VERSION OUTPUT_VARIABLE kit_glibc ERROR_QUIET)
                if(NOT kit_glibc MATCHES "^glibc ([0-9]+\\.[0-9]+)")
                    message(FATAL_ERROR "getconf names no glibc version (${kit_glibc}): the player kit's compiler needs it")
                endif()
                string(REPLACE arm64 aarch64 kit_target "-target ${CMAKE_SYSTEM_PROCESSOR}-linux-gnu.${CMAKE_MATCH_1}")
                string(PREPEND lifted_text "${kit_target} ")
                string(PREPEND kit_ldflags "${kit_target} ")
            endif()
        else()
            message(FATAL_ERROR "no player kit for ${CMAKE_SYSTEM_NAME} yet")
        endif()
        string(JOIN " " kit_system_text ${kit_system_libraries})
        # Read by the launcher (tools/player-kit/launcher/build.cpp): `name = value`
        # lines, $kit the kit's folder. The runtime's archive is linked whole.
        set(kit_whole_flags "-Wl,--whole-archive $kit/lib/libbeatthebeat_kit.a -Wl,--no-whole-archive")
        file(WRITE "${CMAKE_BINARY_DIR}/kit/build-flags.txt"
            "# Written by CMake for the player kit (QILIN_PLAYER_KIT).\n"
            "cxxflags = -O2 -DNDEBUG -std=c++23 -w ${lifted_text} -I$kit/include\n"
            "${kit_native}"
            "ldflags = ${kit_ldflags}\n"
            "libs = ${kit_whole_flags} $kit/lib/libbeatthebeat_libs.a${kit_icon} ${kit_system_text}\n")
        # Linked with stand-ins for the lifted code: the kit is complete.
        add_executable(beatthebeat_kit_link_check tools/player-kit/link_check.cpp)
        target_include_directories(beatthebeat_kit_link_check PRIVATE recomp/runtime)
        target_link_libraries(beatthebeat_kit_link_check PRIVATE -Wl,--whole-archive "${kit_runtime}" -Wl,--no-whole-archive
                              "${kit_archive}" ${kit_system_libraries})
        add_dependencies(beatthebeat_kit_link_check beatthebeat_kit)
        if(WIN32)
            target_link_options(beatthebeat_kit_link_check PRIVATE -static)
            # The game's icon (the launcher's) and manifest, linked into it on the player's PC.
            add_dependencies(beatthebeat_kit qilin_game_icon)
            install(FILES $<TARGET_OBJECTS:qilin_game_icon> DESTINATION kit/lib RENAME icon.o COMPONENT beatthebeat)
        endif()
        install(TARGETS qilin RUNTIME DESTINATION kit COMPONENT beatthebeat)
        install(FILES "${kit_runtime}" "${kit_archive}" DESTINATION kit/lib COMPONENT beatthebeat)
        install(FILES "${CMAKE_BINARY_DIR}/kit/build-flags.txt" DESTINATION kit COMPONENT beatthebeat)
    endif()
    # What the lifted code includes, and what `qilin symbols` reads (the
    # decomp's files, CC0: the player's computer ports the names to their own
    # main.dol, game.txt's step.1).
    install(FILES recomp/runtime/guest.hpp recomp/runtime/native.hpp recomp/runtime/native_memory.hpp
            DESTINATION kit/include COMPONENT beatthebeat)
    install(FILES third_party/rhf/SOME01/symbols.txt third_party/rhf/SOME01/splits.txt DESTINATION kit/rhf COMPONENT beatthebeat)
endif()

# ---- Tests (no game files needed) ----
find_package(Threads REQUIRED)  # (dvd.cpp reads on a thread of its own)
add_executable(qilin_nand_io_test recomp/tests/nand_io_test.cpp)
target_include_directories(qilin_nand_io_test PRIVATE recomp/runtime)
target_link_libraries(qilin_nand_io_test PRIVATE qilin_warnings)
add_test(NAME qilin_nand_io_test COMMAND qilin_nand_io_test)
add_executable(qilin_tests recomp/tests/tests.cpp recomp/runtime/native.cpp recomp/runtime/interrupts.cpp recomp/runtime/timebase.cpp
    recomp/runtime/gx_texture.cpp recomp/runtime/input.cpp recomp/runtime/profile.cpp recomp/runtime/settings.cpp recomp/runtime/bot.cpp
    recomp/runtime/texture_packs.cpp)
target_link_libraries(qilin_tests PRIVATE qilin_core qilin_bzip2 qilin_runtime qilin_warnings)
target_compile_definitions(qilin_tests PRIVATE QILIN_HEADLESS_ONLY)  # input.cpp without the host side
if(WIN32)
    target_link_libraries(qilin_tests PRIVATE dbghelp)  # profile.cpp's sampler names
endif()
qilin_tool(qilin_tests)
add_test(NAME qilin_tests COMMAND qilin_tests)
# The builds' descriptions (builds.hpp): choosing one by main.dol, the PAL build's values, and the
# USA build's table against the decomp's own files.
# The recompiler's front end without a disc: a GameCube disc extracted from ISO, CISO and GCZ
# images, Unicode and deep folders, a Wii CISO, a damaged RVZ header, jump tables past dcbz_l.
add_executable(qilin_frontend_test recomp/tests/frontend_test.cpp)
target_link_libraries(qilin_frontend_test PRIVATE qilin_core qilin_bzip2 qilin_warnings)
qilin_tool(qilin_frontend_test)
add_test(NAME qilin_frontend_test COMMAND qilin_frontend_test)
add_executable(qilin_build_test recomp/tests/build_test.cpp)
target_link_libraries(qilin_build_test PRIVATE qilin_core qilin_warnings)
target_compile_definitions(qilin_build_test PRIVATE QILIN_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
qilin_tool(qilin_build_test)
add_test(NAME qilin_build_test COMMAND qilin_build_test)
# The disc's reads (dvd.cpp) on a synthetic extracted disc.
add_executable(qilin_dvd_test recomp/tests/dvd_test.cpp recomp/runtime/native.cpp recomp/runtime/interrupts.cpp
    recomp/runtime/timebase.cpp recomp/runtime/coherence.cpp)
target_link_libraries(qilin_dvd_test PRIVATE qilin_core qilin_runtime qilin_warnings Threads::Threads)
qilin_tool(qilin_dvd_test)
add_test(NAME qilin_dvd_test COMMAND qilin_dvd_test)
# The interrupts' delivery (interrupts.cpp) after a stall of the host, on a clock of the test's own.
add_executable(qilin_interrupts_test recomp/tests/interrupts_test.cpp)
target_link_libraries(qilin_interrupts_test PRIVATE qilin_runtime qilin_warnings Threads::Threads)
qilin_tool(qilin_interrupts_test)
add_test(NAME qilin_interrupts_test COMMAND qilin_interrupts_test)
# WPAD's guest API with simulated host gamepads.
add_executable(qilin_wpad_test recomp/tests/wpad_test.cpp recomp/runtime/input.cpp)
target_link_libraries(qilin_wpad_test PRIVATE qilin_runtime qilin_warnings)
qilin_tool(qilin_wpad_test)
add_test(NAME qilin_wpad_test COMMAND qilin_wpad_test)
# The DSP mixer and AI (audio.cpp) on synthetic guest memory: ADPCM, loops, SRC, mixing, the command list's checks.
add_executable(qilin_audio_test recomp/tests/audio_test.cpp recomp/runtime/native.cpp recomp/runtime/interrupts.cpp
    recomp/runtime/timebase.cpp recomp/runtime/coherence.cpp recomp/runtime/settings.cpp)
target_link_libraries(qilin_audio_test PRIVATE qilin_core qilin_runtime qilin_warnings)
qilin_tool(qilin_audio_test)
add_test(NAME qilin_audio_test COMMAND qilin_audio_test)
# OS font metrics and texture materialization on synthetic guest memory.
add_executable(qilin_os_font_test recomp/tests/os_font_test.cpp recomp/runtime/coherence.cpp)
target_include_directories(qilin_os_font_test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(qilin_os_font_test PRIVATE qilin_runtime qilin_warnings)
qilin_tool(qilin_os_font_test)
add_test(NAME qilin_os_font_test COMMAND qilin_os_font_test)
# GX display lists (gx_fifo.cpp) called from synthetic guest memory.
add_executable(qilin_gx_fifo_test recomp/tests/gx_fifo_test.cpp host/src/thread_priority.cpp recomp/runtime/gx.cpp recomp/runtime/native.cpp
    recomp/runtime/interrupts.cpp recomp/runtime/timebase.cpp recomp/runtime/coherence.cpp recomp/runtime/settings.cpp)
target_link_libraries(qilin_gx_fifo_test PRIVATE qilin_core qilin_runtime qilin_warnings)
qilin_tool(qilin_gx_fifo_test)
add_test(NAME qilin_gx_fifo_test COMMAND qilin_gx_fifo_test)
add_executable(qilin_fifo_store_test recomp/tests/fifo_store_test.cpp host/src/thread_priority.cpp recomp/runtime/gx.cpp recomp/runtime/native.cpp
    recomp/runtime/interrupts.cpp recomp/runtime/timebase.cpp recomp/runtime/coherence.cpp recomp/runtime/settings.cpp)
target_link_libraries(qilin_fifo_store_test PRIVATE qilin_core qilin_runtime qilin_warnings)
qilin_tool(qilin_fifo_store_test)
add_test(NAME qilin_fifo_store_test COMMAND qilin_fifo_store_test)
add_executable(qilin_gx_texture_test recomp/tests/gx_texture_test.cpp host/src/thread_priority.cpp recomp/runtime/gx.cpp recomp/runtime/gx_texture.cpp
    recomp/runtime/native.cpp recomp/runtime/interrupts.cpp recomp/runtime/timebase.cpp recomp/runtime/coherence.cpp
    recomp/runtime/settings.cpp)
target_link_libraries(qilin_gx_texture_test PRIVATE qilin_core qilin_runtime qilin_warnings)
qilin_tool(qilin_gx_texture_test)
add_test(NAME qilin_gx_texture_test COMMAND qilin_gx_texture_test)
# The OS's natives (os.cpp): OSPanic's formatting with its arguments as the EABI passes them.
add_executable(qilin_os_test recomp/tests/os_test.cpp recomp/runtime/native.cpp recomp/runtime/interrupts.cpp
    recomp/runtime/timebase.cpp recomp/runtime/coherence.cpp)
target_link_libraries(qilin_os_test PRIVATE qilin_core qilin_runtime qilin_warnings Threads::Threads)
qilin_tool(qilin_os_test)
add_test(NAME qilin_os_test COMMAND qilin_os_test)
# The crash handler (recomp/runtime/report.cpp), run once for each kind of
# end and judged by the report it writes: a bad access on a named host
# thread, a stack overflow (which needs the handler's own stack) and an
# exception nothing caught. Punch-Out's test. Not under the sanitizers,
# which take these faults themselves.
if(NOT QILIN_SANITIZE)
add_executable(qilin_crash_report_test recomp/tests/crash_report_test.cpp recomp/runtime/report.cpp recomp/runtime/machine.cpp
               host/src/thread_priority.cpp recomp/runtime/settings.cpp)
target_include_directories(qilin_crash_report_test PRIVATE recomp/runtime)
find_package(Threads REQUIRED)
target_link_libraries(qilin_crash_report_test PRIVATE qilin_runtime qilin_warnings Threads::Threads)
if(WIN32)
    target_link_libraries(qilin_crash_report_test PRIVATE ${QILIN_RUN_WIN32_LIBRARIES})
endif()
add_test(NAME qilin_crash_report_test_fault COMMAND qilin_crash_report_test fault)
set_tests_properties(qilin_crash_report_test_fault PROPERTIES TIMEOUT 60
    PASS_REGULAR_EXPRESSION "crashed: (an access violation|a segmentation fault|a bus error)[^\n]*\nqilin_run: on the test's thread\nqilin_run: build: the test's build 1.2.3\nqilin_run: .the details")
add_test(NAME qilin_crash_report_test_overflow COMMAND qilin_crash_report_test overflow)
set_tests_properties(qilin_crash_report_test_overflow PROPERTIES TIMEOUT 60
    PASS_REGULAR_EXPRESSION "crashed: (a stack overflow|a segmentation fault|a bus error)[^\n]*\nqilin_run: on the test's thread\nqilin_run: build: the test's build 1.2.3\nqilin_run: .the details")
# abort() (an assert, a library giving up): reported too, on Windows as well (before, __fastfail
# went past the exception filter without a word).
add_test(NAME qilin_crash_report_test_abort COMMAND qilin_crash_report_test abort)
set_tests_properties(qilin_crash_report_test_abort PROPERTIES TIMEOUT 60
    PASS_REGULAR_EXPRESSION "crashed: (an abort[^\n]*)\nqilin_run: on the test's thread\nqilin_run: build: the test's build 1.2.3\nqilin_run: .the details")
add_test(NAME qilin_crash_report_test_exception COMMAND qilin_crash_report_test exception)
set_tests_properties(qilin_crash_report_test_exception PROPERTIES TIMEOUT 60
    PASS_REGULAR_EXPRESSION "crashed: an exception nothing caught: the test's exception\nqilin_run: on the test's thread\nqilin_run: build: the test's build 1.2.3\nqilin_run: .the details")
# The log's 64 MiB cap (machine.cpp): 80 MiB written, a crash's report after.
add_test(NAME qilin_crash_report_test_log COMMAND qilin_crash_report_test log)
set_tests_properties(qilin_crash_report_test_log PROPERTIES TIMEOUT 120 FIXTURES_REQUIRED qilin_log_cap)
# The run before's log kept as qilin_run.old.log while another program holds it for a moment.
add_test(NAME qilin_crash_report_test_old_log COMMAND qilin_crash_report_test old-log)
set_tests_properties(qilin_crash_report_test_old_log PROPERTIES TIMEOUT 60 FIXTURES_REQUIRED qilin_log_cap)
add_test(NAME qilin_crash_report_test_old_log_stuck COMMAND qilin_crash_report_test old-log-stuck)
set_tests_properties(qilin_crash_report_test_old_log_stuck PROPERTIES TIMEOUT 60 FIXTURES_REQUIRED qilin_log_cap)
# Their folders (the 80 MiB log's) removed after them, however they ended (it can't itself: the log is open until it exits).
add_test(NAME qilin_crash_report_test_log_cleanup COMMAND qilin_crash_report_test log-cleanup)
set_tests_properties(qilin_crash_report_test_log_cleanup PROPERTIES FIXTURES_CLEANUP qilin_log_cap)
add_test(NAME qilin_crash_report_test_guest_fault COMMAND qilin_crash_report_test guest-fault)
set_tests_properties(qilin_crash_report_test_guest_fault PROPERTIES TIMEOUT 60
    PASS_REGULAR_EXPRESSION "crashed: (an access violation|a segmentation fault|a bus error)[^\n]*guest address C0001234: MEM1's uncached mirror[^\n]*\nqilin_run: on the test's thread\nqilin_run: build: the test's build 1.2.3\nqilin_run: .the details")
# A save under way on another thread as the program crashes: waited for, after the report.
add_test(NAME qilin_crash_report_test_saving COMMAND qilin_crash_report_test saving)
set_tests_properties(qilin_crash_report_test_saving PROPERTIES TIMEOUT 60
    PASS_REGULAR_EXPRESSION "crashed: (an access violation|a segmentation fault|a bus error)[^\n]*\nqilin_run: build: the test's build 1.2.3\nqilin_run: .the details.\r?\nqilin_run: .the file is written")
add_test(NAME qilin_crash_report_test_stuck COMMAND qilin_crash_report_test stuck-report)
set_tests_properties(qilin_crash_report_test_stuck PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "the crash report didn't finish")
add_test(NAME qilin_crash_report_test_two_faults COMMAND qilin_crash_report_test two-faults)
set_tests_properties(qilin_crash_report_test_two_faults PROPERTIES TIMEOUT 60
    PASS_REGULAR_EXPRESSION "crashed: (an access violation|a segmentation fault|a bus error)[^\n]*\nqilin_run: on the test's thread\nqilin_run: build: the test's build 1.2.3\nqilin_run: .the details"
    FAIL_REGULAR_EXPRESSION "crashed:.*crashed:")
endif()
# A capture's files (F9: capture.cpp's PNG and tar writers), read back by an
# independent reading of each format (Ridge Racer 7's, Mario Kart: Double
# Dash!!'s and Billy Hatcher's test, copied).
add_executable(qilin_capture_test recomp/tests/capture_test.cpp recomp/runtime/capture.cpp recomp/runtime/png_write.cpp)
target_include_directories(qilin_capture_test PRIVATE recomp/runtime)
target_link_libraries(qilin_capture_test PRIVATE qilin_warnings Threads::Threads)  # (F9's PNGs made on a thread, as the file thread does)
add_test(NAME qilin_capture_test COMMAND qilin_capture_test)
# The rules of the sound's shape, the picture's colours, a menu at rest and what holds the frame rate back.
add_executable(qilin_sound_picture_test recomp/tests/sound_picture_test.cpp)
target_include_directories(qilin_sound_picture_test PRIVATE recomp/runtime)
target_link_libraries(qilin_sound_picture_test PRIVATE qilin_warnings)
add_test(NAME qilin_sound_picture_test COMMAND qilin_sound_picture_test)
# The file thread F9 captures are written on in play (recomp/runtime/file_worker.hpp).
find_package(Threads REQUIRED)
add_executable(qilin_file_worker_test recomp/tests/file_worker_test.cpp)
target_include_directories(qilin_file_worker_test PRIVATE recomp/runtime)
target_link_libraries(qilin_file_worker_test PRIVATE qilin_warnings Threads::Threads)
add_test(NAME qilin_file_worker_test COMMAND qilin_file_worker_test)
set_tests_properties(qilin_file_worker_test PROPERTIES TIMEOUT 60)
# The pipelines' save bookkeeping (pipeline_saves.hpp): a save on the file thread, the game's thread not held by it.
add_executable(qilin_pipeline_saves_test recomp/tests/pipeline_saves_test.cpp)
target_include_directories(qilin_pipeline_saves_test PRIVATE recomp/runtime)
target_link_libraries(qilin_pipeline_saves_test PRIVATE qilin_warnings Threads::Threads)
add_test(NAME qilin_pipeline_saves_test COMMAND qilin_pipeline_saves_test)
set_tests_properties(qilin_pipeline_saves_test PROPERTIES TIMEOUT 60)
# Timed waits that sleep (fine_condition.hpp).
add_executable(qilin_fine_condition_test recomp/tests/fine_condition_test.cpp recomp/runtime/fine_condition.cpp recomp/runtime/sent_messages.cpp)
target_include_directories(qilin_fine_condition_test PRIVATE recomp/runtime)
target_link_libraries(qilin_fine_condition_test PRIVATE qilin_warnings Threads::Threads)
add_test(NAME qilin_fine_condition_test COMMAND qilin_fine_condition_test)
set_tests_properties(qilin_fine_condition_test PROPERTIES TIMEOUT 60)
# Blocking natives (blocking.hpp): the run token given up while the host works, the caller woken by
# an interrupt on another guest thread; two guest threads on host threads stand in for the SDK's.
add_executable(qilin_blocking_test recomp/tests/blocking_test.cpp)
target_link_libraries(qilin_blocking_test PRIVATE qilin_runtime qilin_warnings Threads::Threads)
add_test(NAME qilin_blocking_test COMMAND qilin_blocking_test)
set_tests_properties(qilin_blocking_test PROPERTIES TIMEOUT 60)
# The data folder (BEATTHEBEAT_SAVE_DIR, QILIN_SAVE_DIR) and its lock (settings.cpp), a case a
# process: the folder is worked out once a run (Punch-Out's paths and folder lock tests).
add_executable(qilin_data_folder_test recomp/tests/data_folder_test.cpp recomp/runtime/settings.cpp)
target_include_directories(qilin_data_folder_test PRIVATE recomp/runtime)
target_link_libraries(qilin_data_folder_test PRIVATE qilin_runtime qilin_warnings)
foreach(mode game launcher settings lock move move-held move-into-launcher xdg-relative no-folder)
    add_test(NAME qilin_data_folder_test_${mode} COMMAND qilin_data_folder_test ${mode})
endforeach()
# The save history (save_history.cpp) and what the NAND keeps before a change: Wii Sports/Play's test.
# The host side's parsing and conversions without a window: paths both ways, Windows' quoted arguments,
# the menu's toggle times, pad layouts, settings under the wrong section, the profile's counters.
add_executable(qilin_settings_test recomp/tests/settings_test.cpp recomp/runtime/settings.cpp)
target_include_directories(qilin_settings_test PRIVATE recomp/runtime)
target_link_libraries(qilin_settings_test PRIVATE qilin_runtime qilin_warnings Threads::Threads)
add_test(NAME qilin_settings_test COMMAND qilin_settings_test)
add_executable(qilin_host_rules_test recomp/tests/host_rules_test.cpp recomp/runtime/short_memory.cpp)
target_include_directories(qilin_host_rules_test PRIVATE recomp/runtime)
target_link_libraries(qilin_host_rules_test PRIVATE qilin_warnings Threads::Threads)
add_test(NAME qilin_host_rules_test COMMAND qilin_host_rules_test)
add_executable(qilin_save_history_test recomp/tests/save_history_test.cpp recomp/runtime/save_history.cpp recomp/runtime/settings.cpp)
target_include_directories(qilin_save_history_test PRIVATE recomp/runtime)
target_link_libraries(qilin_save_history_test PRIVATE qilin_runtime qilin_warnings)
add_test(NAME qilin_save_history_test COMMAND qilin_save_history_test)
# The flash's replacements (nand.cpp) called as the game calls them, on a temporary folder.
add_executable(qilin_nand_test recomp/tests/nand_test.cpp recomp/runtime/native.cpp recomp/runtime/interrupts.cpp
    recomp/runtime/timebase.cpp recomp/runtime/coherence.cpp recomp/runtime/settings.cpp recomp/runtime/save_history.cpp)
target_link_libraries(qilin_nand_test PRIVATE qilin_core qilin_runtime qilin_warnings Threads::Threads)  # (asynchronous closes commit on a thread)
qilin_tool(qilin_nand_test)
add_test(NAME qilin_nand_test COMMAND qilin_nand_test)
if(WIN32 AND (MSVC OR QILIN_WINDOWS_RESOURCES))  # the manifest at work: paths in any script, and long ones
    add_executable(qilin_utf8_paths_test recomp/tests/utf8_paths_test.cpp recomp/runtime/settings.cpp)
    target_include_directories(qilin_utf8_paths_test PRIVATE recomp/runtime)
    target_link_libraries(qilin_utf8_paths_test PRIVATE qilin_runtime qilin_warnings)
    beatthebeat_manifest(qilin_utf8_paths_test)
    add_test(NAME qilin_utf8_paths_test COMMAND qilin_utf8_paths_test)
    # A data folder past 260 characters: skipped where the system doesn't allow long paths.
    add_test(NAME qilin_long_paths_test COMMAND qilin_utf8_paths_test long)
    set_tests_properties(qilin_long_paths_test PROPERTIES SKIP_RETURN_CODE 77)
endif()
# qilin identify run as the launcher runs it, on a folder with a Japanese and accented name.
add_test(NAME qilin_identify_unicode COMMAND qilin_tests --identify-unicode $<TARGET_FILE:qilin>)
# The sound queue's clock (audio_clock.hpp) against a simulated device: a refresh change, the
# vblank lock's steering, bursts and stalls; and the renderer's wait that keeps the interrupts coming (#13).
add_executable(qilin_audio_clock_test recomp/tests/audio_clock_test.cpp)
target_include_directories(qilin_audio_clock_test PRIVATE recomp/runtime)
target_link_libraries(qilin_audio_clock_test PRIVATE qilin_warnings)
qilin_tool(qilin_audio_clock_test)
add_test(NAME qilin_audio_clock_test COMMAND qilin_audio_clock_test)
# The Android touch controls' bridge (android_touch.cpp, its JNI side left out): the Wii Remote's
# buttons the overlay holds, and when the game must not see them (the settings menu, the background).
add_executable(qilin_touch_test recomp/tests/touch_test.cpp recomp/runtime/android_touch.cpp)
target_include_directories(qilin_touch_test PRIVATE recomp/runtime)
target_link_libraries(qilin_touch_test PRIVATE qilin_warnings)
qilin_tool(qilin_touch_test)
add_test(NAME qilin_touch_test COMMAND qilin_touch_test)
# The Android overlay's own pointer model (TouchLayout.java) on a desktop JVM, where there is one.
find_package(Python3 COMPONENTS Interpreter QUIET)
# GitHub's runners put an older Java first and name a 17 in JAVA_HOME_17_X64 (or _ARM64): FindJava looks at JAVA_HOME first.
foreach(home "$ENV{JAVA_HOME_17_X64}" "$ENV{JAVA_HOME_17_ARM64}")
    if(home AND NOT DEFINED Java_JAVAC_EXECUTABLE)
        set(ENV{JAVA_HOME} "${home}")
        break()
    endif()
endforeach()
find_package(Java QUIET COMPONENTS Runtime Development)
if(Python3_Interpreter_FOUND)
    # The pinned files' downloads, against a server of the test's own: refused, wrong, gone.
    # The Android app's texts: every one has a phrase in each language (tools/player-kit/android, Say.java).
    add_test(NAME qilin_android_text_test COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/android_text_test.py)
    add_test(NAME qilin_fetch_file_test COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/fetch_file_test.py --cmake ${CMAKE_COMMAND})
    set_tests_properties(qilin_fetch_file_test PROPERTIES TIMEOUT 300)
endif()
if(Python3_FOUND AND Java_FOUND)
    add_test(NAME qilin_android_touch_layout_test COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/android_touch_test.py
             --java ${Java_JAVA_EXECUTABLE} --javac ${Java_JAVAC_EXECUTABLE})
    # The app's own build of the game (DeviceBuild.java) with stand-ins for Android and the compilers: cut short, ended
    # for memory, removed. Skipped where no C compiler is on the PATH; the app's Java (List.of) needs 11 or later.
    if(NOT Java_VERSION VERSION_LESS 11)
        add_test(NAME qilin_android_build_test COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/android_build_test.py
                 --java ${Java_JAVA_EXECUTABLE} --javac ${Java_JAVAC_EXECUTABLE})
        set_tests_properties(qilin_android_build_test PROPERTIES SKIP_RETURN_CODE 77)
    endif()
    # The Android app's Java compiled against the SDK (ANDROID_HOME, or -DQILIN_ANDROID_SDK) with
    # SDL's Java, where SDL's sources were fetched: otherwise only CI's APK job compiles it.
    set(QILIN_ANDROID_SDK "$ENV{ANDROID_HOME}" CACHE PATH "Android SDK, for the app's Java compile test")
    file(GLOB qilin_android_jars "${QILIN_ANDROID_SDK}/platforms/android-*/android.jar")
    if(qilin_android_jars AND sdl3_SOURCE_DIR AND EXISTS "${sdl3_SOURCE_DIR}/android-project")
        list(SORT qilin_android_jars COMPARE NATURAL ORDER DESCENDING)
        list(GET qilin_android_jars 0 qilin_android_jar)
        add_test(NAME qilin_android_java_test COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/android_java_test.py
                 --javac ${Java_JAVAC_EXECUTABLE} --android-jar ${qilin_android_jar} --sdl ${sdl3_SOURCE_DIR})
    endif()
endif()
# guest.hpp's floating-point and quantisation helpers against the differential test's own model
# (tools/difftest/paired.py), on seeded random operands: no disc needed.
if(Python3_FOUND)
    add_test(NAME qilin_paired_model_test COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/paired_model_test.py
             --tests $<TARGET_FILE:qilin_tests>)
    # The replaced functions with no native code, from the decomp's symbols and the runtime's
    # registrations (tools/analysis/unregistered_natives.py): no disc needed.
    add_test(NAME qilin_unregistered_natives_test COMMAND Python3::Interpreter -I
             ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/unregistered_natives_test.py)
endif()


# Texture worker lifecycle: deterministic I/O stand-ins, no game or graphics.
find_package(Threads REQUIRED)  # (the crash report test's, above, isn't built under the sanitizers)
add_executable(qilin_texture_queue_test recomp/tests/texture_queue_test.cpp recomp/runtime/texture_packs.cpp)
target_include_directories(qilin_texture_queue_test PRIVATE recomp/runtime host/include)
target_link_libraries(qilin_texture_queue_test PRIVATE qilin_warnings Threads::Threads)
add_test(NAME qilin_texture_queue_test COMMAND qilin_texture_queue_test "${CMAKE_CURRENT_BINARY_DIR}/packs-queue-rhythm-$<CONFIG>")
set_tests_properties(qilin_texture_queue_test PROPERTIES TIMEOUT 60)

# Bounded DOL loading, including an allocation-limited oversized-file regression.
# Not under the sanitizers: the test replaces the global operator new, which their runtimes
# define too (Clang's, linked whole, clash with it at the link).
if(NOT QILIN_SANITIZE)
    add_executable(qilin_dol_load_test recomp/tests/dol_load_test.cpp)
    target_link_libraries(qilin_dol_load_test PRIVATE qilin_dol qilin_warnings)
    if(COMMAND qilin_tool)
        qilin_tool(qilin_dol_load_test)
    endif()
    add_test(NAME qilin_dol_load_test COMMAND qilin_dol_load_test "${CMAKE_CURRENT_BINARY_DIR}/dol-load-check-$<CONFIG>")
endif()

# Requested texture dumps survive normal shutdown of the asynchronous worker.
add_executable(qilin_texture_shutdown_test recomp/tests/texture_shutdown_test.cpp recomp/runtime/texture_packs.cpp)
target_include_directories(qilin_texture_shutdown_test PRIVATE recomp/src recomp/runtime runtime/include host/include)
target_link_libraries(qilin_texture_shutdown_test PRIVATE qilin_warnings Threads::Threads)
qilin_tool(qilin_texture_shutdown_test)
add_test(NAME qilin_texture_shutdown_test COMMAND qilin_texture_shutdown_test "${CMAKE_CURRENT_BINARY_DIR}/packs-shutdown-check-$<CONFIG>")
set_tests_properties(qilin_texture_shutdown_test PROPERTIES TIMEOUT 60)

# The threads a picture waits for, ahead of the rest (host/include/qilin/host/thread_priority.hpp).
add_executable(qilin_thread_priority_test host/tests/thread_priority_test.cpp host/src/thread_priority.cpp)
target_include_directories(qilin_thread_priority_test PRIVATE host/include)
target_link_libraries(qilin_thread_priority_test PRIVATE qilin_warnings Threads::Threads ${CMAKE_DL_LIBS})
add_test(NAME qilin_thread_priority_test COMMAND qilin_thread_priority_test)
add_test(NAME qilin_thread_priority_off_test COMMAND qilin_thread_priority_test off)
set_tests_properties(qilin_thread_priority_off_test PROPERTIES ENVIRONMENT "QILIN_PRIORITY=normal")
