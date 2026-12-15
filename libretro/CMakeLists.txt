# SPDX-FileCopyrightText: Copyright 2026 EmuDEN contributors & FullDex contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Builds fulldex_libretro — unified DS + GBA Pokemon FullDex libretro core.
# Zero SDL2, zero Qt, zero external data files, 100% ROM-free portable build.
cmake_minimum_required(VERSION 3.16)
project(fulldex_libretro LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

get_filename_component(FULLDEX_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(FULLDEX_DEPS "${FULLDEX_ROOT}/build-deps" CACHE PATH "Folder holding patched mgba and DS decomp symbol files")
set(FULLDEX_GEN "${CMAKE_CURRENT_BINARY_DIR}/gen")

find_package(Python3 REQUIRED COMPONENTS Interpreter)

# Generate all ROM-free portable tables (SoulSilver/HeartGold watch metadata, embedded DS
# function tables, and embedded GBA widescreen IPS + safety tables) at configure time.
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${FULLDEX_ROOT}/tools/gen_portable_tables.py"
            --deps "${FULLDEX_DEPS}"
            --out "${FULLDEX_GEN}"
    RESULT_VARIABLE _gen_rc
)
if(NOT _gen_rc EQUAL 0)
    message(FATAL_ERROR "gen_portable_tables.py failed (exit ${_gen_rc})")
endif()

# ---------------------------------------------------------------------------
# 1. melonDS core (BIOS-free via FreeBIOS, software + wide 3D, JIT enabled)
set(BUILD_QT_SDL OFF CACHE BOOL "" FORCE)
set(ENABLE_OGLRENDERER OFF CACHE BOOL "" FORCE)
set(ENABLE_GDBSTUB OFF CACHE BOOL "" FORCE)
set(ENABLE_JIT ON CACHE BOOL "" FORCE)
set(ENABLE_LTO_RELEASE OFF CACHE BOOL "" FORCE)
set(SSR_PORTABLE_X86 ON CACHE BOOL "" FORCE)
add_subdirectory("${FULLDEX_ROOT}/melonDS" "${CMAKE_CURRENT_BINARY_DIR}/melonDS" EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------------------
# 2. Patched mGBA static core (GBA only, zero optional frontends/libraries)
set(FULLDEX_MGBA "${FULLDEX_DEPS}/mgba")
if(NOT EXISTS "${FULLDEX_MGBA}/include/mgba/internal/gba/video.h")
    message(FATAL_ERROR "Patched mGBA not found at ${FULLDEX_MGBA}")
endif()
foreach(_opt
    BUILD_QT BUILD_SDL BUILD_LIBRETRO BUILD_GL BUILD_GLES2 BUILD_GLES3 BUILD_SHARED BUILD_PYTHON
    BUILD_TEST BUILD_SUITE BUILD_CINEMA BUILD_EXAMPLE BUILD_PERF BUILD_UPDATER BUILD_DOCGEN
    BUILD_HEADLESS BUILD_ROM_TEST
    USE_FFMPEG USE_LUA USE_SQLITE3 USE_ELF USE_EPOXY USE_DISCORD_RPC USE_LIBZIP USE_MINIZIP
    USE_ZLIB USE_PNG USE_FREETYPE USE_LZMA USE_EDITLINE USE_JSON_C USE_GDB_STUB
    ENABLE_GDB_STUB ENABLE_DEBUGGERS ENABLE_SCRIPTING M_CORE_GB)
    set(${_opt} OFF CACHE BOOL "" FORCE)
endforeach()
set(BUILD_STATIC ON CACHE BOOL "" FORCE)
set(M_CORE_GBA ON CACHE BOOL "" FORCE)
set(SKIP_GIT ON CACHE BOOL "" FORCE)
add_subdirectory("${FULLDEX_MGBA}" "${CMAKE_CURRENT_BINARY_DIR}/mgba" EXCLUDE_FROM_ALL)
target_compile_definitions(mgba PRIVATE crc32=gbaw_crc32)

# Grab mGBA's compile definitions so gba_runner.cpp matches mGBA's exact struct layout
get_target_property(FULLDEX_MGBA_DEFS mgba COMPILE_DEFINITIONS)
if(NOT FULLDEX_MGBA_DEFS)
    set(FULLDEX_MGBA_DEFS "")
endif()

# ---------------------------------------------------------------------------
# 3. fulldex_libretro shared library
set(FULLDEX_PK_WIDE
    "${FULLDEX_ROOT}/gba/frontend/pokedaisy/pk_wide.c"
    "${FULLDEX_ROOT}/gba/frontend/pokedaisy/pk_wide_gb_none.c"
)
set_source_files_properties(${FULLDEX_PK_WIDE} PROPERTIES COMPILE_DEFINITIONS PK_WIDE_NO_GUARD)

add_library(fulldex_libretro SHARED
    libretro_core.cpp
    ds_runner.cpp
    gba_runner.cpp
    "${FULLDEX_ROOT}/frontend/platform.cpp"
    "${FULLDEX_ROOT}/frontend/launcher_fonts.cpp"
    "${FULLDEX_ROOT}/frontend/launcher_cjk.cpp"
    "${FULLDEX_ROOT}/frontend/trade_evolutions.cpp"
    "${FULLDEX_ROOT}/frontend/pokedaisy/pk_nds_field.cpp"
    "${FULLDEX_ROOT}/frontend/pokedaisy/pk_nds_field_gpu.cpp"
    "${FULLDEX_ROOT}/frontend/pokedaisy/pk_nds_call.cpp"
    "${FULLDEX_ROOT}/frontend/pokedaisy/pk_nds_call_melonds.cpp"
    "${FULLDEX_ROOT}/runtime/recomp_rt.cpp"
    "${FULLDEX_ROOT}/runtime/recomp_mem.cpp"
    "${FULLDEX_GEN}/apps_table.cpp"
    "${FULLDEX_GEN}/rc_tables.cpp"
    "${FULLDEX_GEN}/rc_portable.cpp"
    "${FULLDEX_GEN}/embedded_funcs.cpp"
    ${FULLDEX_PK_WIDE}
    "${FULLDEX_ROOT}/gba/frontend/pokedaisy/pk_call_lite.c"
    "${FULLDEX_ROOT}/gba/frontend/pokedaisy/pk_flight.c"
    "${FULLDEX_ROOT}/gba/frontend/third_party/xbrz/xbrz.cpp"
)

# Zero-SDL2 shim MUST come first so <SDL.h> / <SDL2/SDL.h> resolve without real SDL2
target_include_directories(fulldex_libretro BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/sdl_stub"
)
target_include_directories(fulldex_libretro PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${FULLDEX_GEN}"
    "${FULLDEX_ROOT}/frontend"
    "${FULLDEX_ROOT}/runtime"
    "${FULLDEX_ROOT}/melonDS/src"
    "${FULLDEX_ROOT}/gba/frontend"
    "${FULLDEX_MGBA}/include"
    "${CMAKE_CURRENT_BINARY_DIR}/mgba/include"
)

target_compile_definitions(fulldex_libretro PRIVATE
    ${FULLDEX_MGBA_DEFS}
    SSR_NO_PNG
    GBAW_EMBEDDED
    crc32=gbaw_crc32
)

find_package(Threads REQUIRED)
target_link_libraries(fulldex_libretro PRIVATE core mgba Threads::Threads)

# Platform naming, symbol visibility, and standalone runtime linking
set_target_properties(fulldex_libretro PROPERTIES PREFIX "")
if(ANDROID)
    set_target_properties(fulldex_libretro PROPERTIES OUTPUT_NAME "fulldex_libretro_android")
    target_link_libraries(fulldex_libretro PRIVATE android log m)
    target_link_options(fulldex_libretro PRIVATE
        "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/libretro.T"
        "-Wl,-z,max-page-size=16384"
        "-Wl,-z,common-page-size=16384"
        "-Wl,--no-undefined"
    )
elseif(WIN32)
    set_target_properties(fulldex_libretro PROPERTIES OUTPUT_NAME "fulldex_libretro")
    if(MINGW)
        # Bundle MinGW C/C++/pthread runtime statically so fulldex_libretro.dll has zero non-OS DLL deps
        target_link_options(fulldex_libretro PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
    target_link_libraries(fulldex_libretro PRIVATE ws2_32)
else()
    set_target_properties(fulldex_libretro PROPERTIES OUTPUT_NAME "fulldex_libretro")
    target_link_libraries(fulldex_libretro PRIVATE m ${CMAKE_DL_LIBS})
    target_link_options(fulldex_libretro PRIVATE
        "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/libretro.T"
    )
endif()
