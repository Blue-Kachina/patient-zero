# SPDX-License-Identifier: MIT
# Long-lived M2 test tools (docs/08). Windows only.
function(sb_add_ipc_tool name source)
    add_executable(${name} ${source} common.hpp)
    target_link_libraries(${name} PRIVATE sb-win sb-core)
    sb_target_defaults(${name})
endfunction()

sb_add_ipc_tool(sb-publish sb_publish.cpp)
sb_add_ipc_tool(sb-consume sb_consume.cpp)
sb_add_ipc_tool(sb-inspect sb_inspect.cpp)
sb_add_ipc_tool(sb-testhelper sb_testhelper.cpp)
sb_add_ipc_tool(sb-receive sb_receive.cpp)
# sb-receive --src runs the product converter (libsamplerate, BSD-2-Clause) for M5 checks.
if(NOT TARGET sb-src)
    add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../../converter" "${CMAKE_CURRENT_BINARY_DIR}/sb-src")
endif()
target_link_libraries(sb-receive PRIVATE sb-src)
