# StreamBridge Send: VST3 audio effect (docs/04, docs/07 "VST3 entry point").
# Independent Steinberg CMake entry point. Builds the bundle, runs the SDK validator after each
# build, and builds the SDK-based test host used by the M3b integration scenarios.
#
#   cmake -S adapters/vst3 -B out/send -G "Visual Studio 17 2022" -A x64
#   cmake --build out/send --config RelWithDebInfo
cmake_minimum_required(VERSION 3.25.0)

set(SB_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(vst3sdk_SOURCE_DIR "${SB_ROOT}/third_party/vst3sdk" CACHE PATH "Pinned VST3 SDK checkout (cmake/dependencies.lock.json)")
if(NOT EXISTS "${vst3sdk_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "VST3 SDK not found at ${vst3sdk_SOURCE_DIR}; see docs/07-build.md")
endif()

# Never let configure or build touch a real plug-in folder (CLAUDE.md, docs/07).
set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)
set(SMTG_PLUGIN_TARGET_USER_PROGRAM_FILES_COMMON OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VSTGUI_SUPPORT OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "")
set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES ON CACHE BOOL "")  # validator
set(SMTG_RUN_VST_VALIDATOR ON CACHE BOOL "")

project(streambridge-send
    VERSION 0.1.0.0
    DESCRIPTION "StreamBridge Send"
    LANGUAGES C CXX)

add_subdirectory("${vst3sdk_SOURCE_DIR}" "${PROJECT_BINARY_DIR}/vst3sdk")
smtg_enable_vst3_sdk()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
include("${SB_ROOT}/cmake/SbCompilerOptions.cmake")
add_subdirectory("${SB_ROOT}/core" "${PROJECT_BINARY_DIR}/sb-core")
add_subdirectory("${SB_ROOT}/platform/win" "${PROJECT_BINARY_DIR}/sb-win")

smtg_add_vst3plugin(streambridge-send
    source/ids.hpp
    source/version.h
    source/factory.cpp
    source/processor.hpp
    source/processor.cpp
    source/controller.hpp
    source/controller.cpp
)
target_compile_features(streambridge-send PRIVATE cxx_std_20)
target_link_libraries(streambridge-send PRIVATE sdk sb-core sb-win)
# /wd4458: shadowing warning inside the pinned SDK header pluginfactory_constexpr.h (not our code).
target_compile_options(streambridge-send PRIVATE /W4 /WX /permissive- /utf-8 /wd4458)
smtg_target_configure_version_file(streambridge-send)
if(SMTG_WIN)
    target_sources(streambridge-send PRIVATE resource/info.rc)
endif()

# SDK-based test host (test only, never shipped). Loads the bundle by path.
add_executable(sb-vst3-host
    "${SB_ROOT}/tools/vst3host/sb_vst3_host.cpp"
    # Same hosting sources the SDK validator compiles (not part of sdk_hosting).
    "${vst3sdk_SOURCE_DIR}/public.sdk/source/common/memorystream.cpp"
    "${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/hosting/plugprovider.cpp"
    "${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/hosting/module.cpp"
    "${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/hosting/module_win32.cpp"
    "${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/moduleinfo/moduleinfoparser.cpp")
target_compile_features(sb-vst3-host PRIVATE cxx_std_20)
target_link_libraries(sb-vst3-host PRIVATE sdk_hosting sb-core sb-win)
target_include_directories(sb-vst3-host PRIVATE "${SB_ROOT}/tools/ipc")
target_compile_options(sb-vst3-host PRIVATE /W3 /utf-8)

# ---- Tests (opt-in integration, product route names; see tests/integration/Invoke-SendScenario.ps1)
add_subdirectory("${SB_ROOT}/tools/ipc" "${PROJECT_BINARY_DIR}/sb-tools")  # sb-consume, sb-inspect
enable_testing()
add_test(NAME vst3_validator
    COMMAND $<TARGET_FILE:validator> "${PROJECT_BINARY_DIR}/VST3/$<CONFIG>/streambridge-send.vst3")
add_test(NAME vst3_validator_extensive
    COMMAND $<TARGET_FILE:validator> -e "${PROJECT_BINARY_DIR}/VST3/$<CONFIG>/streambridge-send.vst3")
set_tests_properties(vst3_validator vst3_validator_extensive PROPERTIES LABELS "M3b;T09;validator" TIMEOUT 600)
find_program(SB_PWSH pwsh)
if(SB_PWSH)
    foreach(scn m3b-basic m3b-double-variable m3b-modes m3b-bypass m3b-level m3b-duplicate m3b-restore
                m3b-reactivate m3b-flush)
        add_test(NAME send_${scn}
            COMMAND ${SB_PWSH} -NoProfile -NonInteractive -File "${SB_ROOT}/tests/integration/Invoke-SendScenario.ps1"
                    -Scenario ${scn} -SendDir "${PROJECT_BINARY_DIR}" -BinDir "$<TARGET_FILE_DIR:sb-consume>"
                    -WorkRoot "out/m3b/ctest")
        set_tests_properties(send_${scn} PROPERTIES LABELS "M3b;integration" TIMEOUT 120 RUN_SERIAL TRUE)
    endforeach()
endif()
