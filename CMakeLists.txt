# SPDX-License-Identifier: MIT
# StreamBridge portable core, standalone tools and tests.
# Builds without Cubase, OBS, Steinberg headers or a sound card (CLAUDE.md).
# Host adapters have independent entry points: adapters/vst3 and adapters/obs.
cmake_minimum_required(VERSION 3.25...4.0)

project(StreamBridge
    VERSION 0.1.0
    DESCRIPTION "StreamBridge portable core"
    LANGUAGES CXX)

if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
endif()

option(SB_BUILD_TESTS "Build StreamBridge unit tests" ${PROJECT_IS_TOP_LEVEL})
option(SB_ENABLE_ASAN "Build core and tests with AddressSanitizer" OFF)
# Integration tests touch real Win32 IPC or host binaries; they stay opt-in.
option(SB_ENABLE_INTEGRATION_TESTS "Register opt-in integration tests" OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(SbCompilerOptions)

add_subdirectory(core)
# Product rate converter (libsamplerate, BSD-2-Clause, static); linked only by receiver-side targets.
add_subdirectory(converter)
if(WIN32)
    # Win32 IPC adapters and the standalone M2 test tools. The core never depends on them.
    add_subdirectory(platform/win)
    add_subdirectory(tools/ipc)
endif()

if(SB_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
