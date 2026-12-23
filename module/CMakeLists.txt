cmake_minimum_required(VERSION 3.20)
project(pbs LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# The shipped build is RelWithDebInfo (tools/build-module.ps1), whose CMake default /Ob1 inlines only
# functions marked inline: small hot helpers such as the way search's Length stayed calls. /Ob2 as
# in Release (round 14: the way search 1.8x on gm_construct and 3x on a big map, the ray tests
# 1.6x); /Zi and the PDBs stay.
string(REPLACE "/Ob1" "/Ob2" CMAKE_C_FLAGS_RELWITHDEBINFO "${CMAKE_C_FLAGS_RELWITHDEBINFO}")
string(REPLACE "/Ob1" "/Ob2" CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")

# The binaries name their PDB by file name only, not by its full path, so a shipped DLL or exe
# doesn't carry the folder it was built in (with the builder's user name). Debuggers still find
# the PDB next to the binary or through a symbol path.
add_link_options(/PDBALTPATH:%_PDB%)
# With debug info the linker keeps code nothing calls and the slack for incremental links: about a
# third of the DLL, and the release zip has to stay under 20 MiB.
add_link_options("$<$<CONFIG:RelWithDebInfo>:/INCREMENTAL:NO;/OPT:REF;/OPT:ICF>")

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "PBS targets the 64-bit GMod client only (gmcl_pbs_win64.dll).")
endif()

set(THIRD_PARTY ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
set(STEAMAUDIO_DIR ${THIRD_PARTY}/steamaudio)
if(NOT EXISTS ${STEAMAUDIO_DIR}/include/phonon.h)
    message(FATAL_ERROR "Steam Audio not found. Run tools/fetch-deps.ps1 first.")
endif()
set(PHONON_LIB ${STEAMAUDIO_DIR}/lib/windows-x64/phonon.lib)
set(PHONON_DLL ${STEAMAUDIO_DIR}/lib/windows-x64/phonon.dll)

add_subdirectory(${THIRD_PARTY}/gmod-module-base/include gmod-module-base)

# The engine: everything except the Lua bindings, so the offline tests use the same code.
add_library(pbs_engine STATIC
    src/engine/types.h
    src/engine/coords.h
    src/engine/spsc_queue.h
    src/engine/distance.h
    src/engine/distance.cpp
    src/engine/limiter.h
    src/engine/limiter.cpp
    src/engine/sound_bank.h
    src/engine/sound_bank.cpp
    src/engine/engine.h
    src/engine/filters.h
    src/engine/room_reverb.h
    src/engine/room_reverb.cpp
    src/engine/engine.cpp
    src/engine/loopback.h
    src/engine/loopback.cpp
    src/engine/miniaudio_impl.cpp
    src/geometry/bsp.h
    src/geometry/bsp.cpp
    src/geometry/lzma.cpp
    src/geometry/world.h
    src/geometry/world.cpp
    src/acoustics/early_reflections.h
    src/acoustics/early_reflections.cpp
    src/acoustics/wall_sound.h
    src/acoustics/wall_sound.cpp
    src/acoustics/way_round.h
    src/acoustics/way_round.cpp
    src/acoustics/occlusion.h
    src/acoustics/occlusion.cpp
    src/acoustics/reflections.h
    src/acoustics/reflections.cpp
    src/acoustics/far_echo.h
    src/acoustics/far_echo.cpp
    src/soundmap/sound_map.h
    src/soundmap/sound_map.cpp
    src/soundmap/bake.h
    src/soundmap/bake.cpp
    src/soundmap/adaptive.h
    src/soundmap/adaptive.cpp
    src/soundmap/door_split.h
    src/soundmap/door_split.cpp
    src/soundmap/propagation.h
    src/soundmap/propagation.cpp
    src/soundmap/bake_process.h
    src/soundmap/bake_process.cpp
    src/soundmap/room_rays.h
    src/soundmap/room_rays.cpp
    src/soundmap/handover.h
    src/soundmap/handover.cpp
    src/acoustics/reflections_pathing.cpp
    src/cache/cache_file.h
    src/cache/cache_file.cpp
    src/acoustics/bake_job.h
    src/acoustics/bake_job.cpp
)
target_include_directories(pbs_engine PUBLIC src ${STEAMAUDIO_DIR}/include ${THIRD_PARTY}/miniaudio)
target_compile_definitions(pbs_engine PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(pbs_engine PRIVATE /W4 /permissive- /utf-8)
set_source_files_properties(src/engine/miniaudio_impl.cpp PROPERTIES COMPILE_OPTIONS "/W0")

# The GMod client module.
add_library(pbs SHARED
    src/module.cpp
    src/map_bindings.cpp
    src/map_bindings.h
    src/soundmap_bindings.cpp
    src/soundmap_bindings.h
    src/diagnostics.cpp
    src/diagnostics.h
    src/loader.cpp
    src/version.h
    src/loader.h
)
target_include_directories(pbs PRIVATE src)
target_compile_options(pbs PRIVATE /W4 /permissive- /utf-8)

# Steam Audio is delay-loaded so the module can load phonon.dll by full path from
# garrysmod/lua/bin (see loader.cpp) instead of relying on the DLL search order.
target_link_libraries(pbs PRIVATE pbs_engine gmod-module-base ${PHONON_LIB} delayimp)
target_link_options(pbs PRIVATE /DELAYLOAD:phonon.dll)

set_gmod_suffix_prefix(pbs)
set_target_properties(pbs PROPERTIES PREFIX "gmcl_")   # client module, not gmsv_

# The pathing baker: bakes run in their own process (src/acoustics/bake_job.h).
add_executable(pbs_baker src/baker/baker_main.cpp)
target_link_libraries(pbs_baker PRIVATE pbs_engine ${PHONON_LIB})
target_compile_options(pbs_baker PRIVATE /W4 /permissive- /utf-8)
target_link_options(pbs_baker PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup)
add_custom_command(TARGET pbs_baker POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PHONON_DLL} $<TARGET_FILE_DIR:pbs_baker>)

# Sound map bake tests (PBS 2).
add_executable(pbs_soundmap_tests tests/soundmap_tests.cpp tests/full_speed.cpp)
target_link_libraries(pbs_soundmap_tests PRIVATE pbs_engine ${PHONON_LIB})
target_compile_options(pbs_soundmap_tests PRIVATE /W4 /permissive- /utf-8)
# The addon's Lua (round 14): the estimate constants cl_soundmap.lua shares with bake_process.h.
target_compile_definitions(pbs_soundmap_tests PRIVATE PBS_ADDON_LUA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../addon/physically_based_sound/lua/pbs")
add_custom_command(TARGET pbs_soundmap_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PHONON_DLL} $<TARGET_FILE_DIR:pbs_soundmap_tests>)

# Offline tests (plan A19).
add_executable(pbs_tests tests/offline_tests.cpp tests/full_speed.cpp)
target_link_libraries(pbs_tests PRIVATE pbs_engine ${PHONON_LIB})
target_compile_options(pbs_tests PRIVATE /W4 /permissive- /utf-8)
add_custom_command(TARGET pbs_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PHONON_DLL} $<TARGET_FILE_DIR:pbs_tests>)
