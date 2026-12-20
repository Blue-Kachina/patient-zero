# SPDX-License-Identifier: MIT
# sb-win: Win32 IPC adapters. Windows only; depends on sb-core, never the reverse.
add_library(sb-win STATIC
    src/ipc.cpp
    src/receiver.cpp
    src/sender_worker.cpp
    include/sb/win/ipc.hpp
    include/sb/win/receiver.hpp)
add_library(StreamBridge::win ALIAS sb-win)
target_include_directories(sb-win PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(sb-win PUBLIC sb-core PRIVATE advapi32 bcrypt)
sb_target_defaults(sb-win)
