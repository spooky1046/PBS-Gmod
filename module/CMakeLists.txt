cmake_minimum_required(VERSION 3.20)
project(pbs LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "PBS targets the 64-bit GMod client only (gmcl_pbs_win64.dll).")
endif()

set(THIRD_PARTY ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
set(STEAMAUDIO_DIR ${THIRD_PARTY}/steamaudio)
if(NOT EXISTS ${STEAMAUDIO_DIR}/include/phonon.h)
    message(FATAL_ERROR "Steam Audio not found. Run tools/fetch-deps.ps1 first.")
endif()

add_subdirectory(${THIRD_PARTY}/gmod-module-base/include gmod-module-base)

add_library(pbs SHARED
    src/module.cpp
    src/loader.cpp
    src/version.h
    src/loader.h
)

target_include_directories(pbs PRIVATE
    src
    ${STEAMAUDIO_DIR}/include
    ${THIRD_PARTY}/miniaudio
)

target_compile_definitions(pbs PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(pbs PRIVATE /W4 /permissive- /utf-8)

# Steam Audio is delay-loaded so the module can load phonon.dll by full path from
# garrysmod/lua/bin (see loader.cpp) instead of relying on the DLL search order.
target_link_libraries(pbs PRIVATE gmod-module-base ${STEAMAUDIO_DIR}/lib/windows-x64/phonon.lib delayimp)
target_link_options(pbs PRIVATE /DELAYLOAD:phonon.dll)

set_gmod_suffix_prefix(pbs)
set_target_properties(pbs PROPERTIES PREFIX "gmcl_")   # client module, not gmsv_
