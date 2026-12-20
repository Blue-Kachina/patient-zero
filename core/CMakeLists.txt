# SPDX-License-Identifier: MIT
# sb-core: protocol, state, queues and pass-through. No host ABI, no Win32 headers.
add_library(sb-core STATIC
    src/protocol.cpp
    src/state.cpp
    src/receiver_policy.cpp
    src/playout.cpp
    src/drift.cpp
    src/sender.cpp
    src/transport_follow.cpp
    src/panel_model.cpp
    include/sb/bytes.hpp
    include/sb/clock.hpp
    include/sb/drift.hpp
    include/sb/passthrough.hpp
    include/sb/playout.hpp
    include/sb/protocol.hpp
    include/sb/receiver_policy.hpp
    include/sb/signals.hpp
    include/sb/spsc_queue.hpp
    include/sb/state.hpp
    include/sb/transport_follow.hpp
    include/sb/panel_model.hpp
    include/sb/wire_ring.hpp)
add_library(PatientZero::core ALIAS sb-core)
target_include_directories(sb-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
sb_target_defaults(sb-core)
set_target_properties(sb-core PROPERTIES OUTPUT_NAME sb-core)
