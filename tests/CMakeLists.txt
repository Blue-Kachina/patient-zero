# SPDX-License-Identifier: MIT
# Unit tests for sb-core. No host SDK, no sound card, no network.
add_library(sb-test-support OBJECT support/sbtest_main.cpp)
target_include_directories(sb-test-support PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/support")
target_link_libraries(sb-test-support PUBLIC sb-core)
target_compile_definitions(sb-test-support PUBLIC
    SB_VECTORS_DIR="${PROJECT_SOURCE_DIR}/verification/vectors")
sb_target_defaults(sb-test-support)

# Re-run configure if the frozen manifest changes (tests read it at run time).
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/verification/vectors/cases.json")

function(sb_add_unit_test name)
    cmake_parse_arguments(ARG "" "TIMEOUT;DIR" "LABELS;LIBS" ${ARGN})
    if(NOT ARG_DIR)
        set(ARG_DIR unit)
    endif()
    add_executable(${name} ${ARG_DIR}/${name}.cpp)
    target_link_libraries(${name} PRIVATE sb-test-support sb-core ${ARG_LIBS})
    sb_target_defaults(${name})
    add_test(NAME ${name} COMMAND ${name})
    if(NOT ARG_TIMEOUT)
        set(ARG_TIMEOUT 120)
    endif()
    set_tests_properties(${name} PROPERTIES TIMEOUT ${ARG_TIMEOUT} LABELS "unit;${ARG_LABELS}")
    if(SB_ENABLE_ASAN AND MSVC)
        # The MSVC ASan runtime DLL ships next to the toolset's linker; prepend it for test runs only.
        get_filename_component(sb_toolset_bin "${CMAKE_LINKER}" DIRECTORY)
        set_tests_properties(${name} PROPERTIES
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${sb_toolset_bin}")
    endif()
endfunction()

sb_add_unit_test(test_bytes LABELS M1)
sb_add_unit_test(test_header_isolation LABELS M1)
sb_add_unit_test(test_protocol_fixtures LABELS "M1;T01")
sb_add_unit_test(test_protocol_fuzz LABELS "M1;T02" TIMEOUT 600)
sb_add_unit_test(test_state LABELS "M1;T01;T02")
sb_add_unit_test(test_passthrough LABELS "M1;T03")
sb_add_unit_test(test_spsc_queue LABELS "M1;T04" TIMEOUT 300)
# Replaces global operator new/delete; incompatible with ASan interception.
if(NOT SB_ENABLE_ASAN)
    sb_add_unit_test(test_hotpath_alloc LABELS "M1;T04")
endif()
sb_add_unit_test(test_wire_ring LABELS "M1;T04" TIMEOUT 300)
sb_add_unit_test(test_clock LABELS M1)
sb_add_unit_test(test_receiver_policy LABELS M2)
sb_add_unit_test(test_playout LABELS M3a)
sb_add_unit_test(test_sender LABELS "M3b;T09;T10")
sb_add_unit_test(test_drift LABELS "M5")
sb_add_unit_test(test_transport_follow LABELS "M8")
sb_add_unit_test(test_panel_model LABELS "M9")
sb_add_unit_test(test_src_fidelity LIBS sb-src LABELS "M5;T15;T16" TIMEOUT 600)
sb_add_unit_test(test_src_faults LIBS sb-src LABELS "M5;T14" TIMEOUT 600)
sb_add_unit_test(test_clock_harness LIBS sb-src LABELS "M5;T13" TIMEOUT 1800)
if(WIN32)
    # In-process Win32 checks in a per-process test namespace; no second process, no host.
    sb_add_unit_test(test_win_ipc DIR win LIBS sb-win LABELS "M2;win")
    sb_add_unit_test(test_sender_worker DIR win LIBS sb-win LABELS "M3b;win")
    sb_add_unit_test(test_receiver_log DIR win LIBS sb-win LABELS "M6;win")
endif()

# Two-process SBIPC scenarios (docs/09 T05-T07). Opt-in: -DSB_ENABLE_INTEGRATION_TESTS=ON or
# the ipc-win-x64 preset. Each run uses its own Local\PatientZeroTest.<tag> namespace and stops
# every process it starts. RUN_SERIAL keeps timing-sensitive cases off a loaded machine.
if(SB_ENABLE_INTEGRATION_TESTS AND WIN32)
    find_program(SB_PWSH pwsh REQUIRED)
    set(sb_ipc_driver "${CMAKE_CURRENT_SOURCE_DIR}/integration/Invoke-IpcScenario.ps1")
    set(sb_ipc_scenarios
        "t05-accelerated-wraps|M2,T05" "t05-stereo-id|M2,T05" "t05-overload|M2,T05"
        "t06-reader-first|M2,T06" "t06-sender-first|M2,T06" "t06-second-writer|M2,T06" "t06-second-reader|M2,T06"
        "t06-inspector-running|M2,T06" "t06-restart|M2,T06" "t06-route-isolation|M2,T06" "t06-attach-detach|M2,T06"
        "t07-kill-writer-before-commit|M2,T07" "t07-kill-writer-after-commit|M2,T07"
        "t07-kill-reader-before-release|M2,T07" "t07-suspend-reader|M2,T07" "t07-writer-hang|M2,T07"
        "t07-existing-mapping|M2,T07" "t07-denied-access|M2,T07"
        "t05-realtime|M2,T05,long"
        "m3a-basic|M3a" "m3a-deactivate|M3a" "m3a-route-change|M3a" "m3a-publisher-restart|M3a"
        "m3a-format|M3a" "m3a-busy|M3a" "m3a-host-stall|M3a" "m3a-quiet|M3a"
        "m5-rates|M5" "m5-quiet|M5"
        "m6-four-routes|M6,T17" "m6-route-storm|M6" "m6-freeze-receiver|M6,T18" "m6-freeze-both|M6,T18"
        "m6-rate-change|M6,T18" "m6-inject|M6" "m6-idle-cpu|M6"
        "m8-transport|M8")
    foreach(entry IN LISTS sb_ipc_scenarios)
        string(REPLACE "|" ";" parts "${entry}")
        string(REPLACE "," ";" parts "${parts}")
        list(GET parts 0 scn)
        list(SUBLIST parts 1 -1 labels)
        add_test(NAME ipc_${scn}
            COMMAND ${SB_PWSH} -NoProfile -NonInteractive -File "${sb_ipc_driver}" -Scenario ${scn}
                    -BinDir "$<TARGET_FILE_DIR:sb-publish>" -WorkRoot "${CMAKE_BINARY_DIR}/itest")
        set(timeout 120)
        if(scn STREQUAL "t05-realtime")
            set(timeout 900)
        endif()
        set_tests_properties(ipc_${scn} PROPERTIES TIMEOUT ${timeout} RUN_SERIAL TRUE
            LABELS "integration;${labels}")
    endforeach()
endif()
