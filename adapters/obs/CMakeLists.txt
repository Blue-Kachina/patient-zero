cmake_minimum_required(VERSION 3.28...3.30)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/bootstrap.cmake" NO_POLICY_SCOPE)

project(${_name} VERSION ${_version})

option(ENABLE_FRONTEND_API "Use obs-frontend-api for UI functionality" OFF)
option(ENABLE_QT "Use Qt functionality" OFF)

include(compilerconfig)
include(defaults)
include(helpers)

# Patient Zero: the shared core is C++20 (docs/07). The template's compiler_common defaults to 17.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED TRUE)
set(SB_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
include("${SB_ROOT}/cmake/SbCompilerOptions.cmake")
add_subdirectory("${SB_ROOT}/core" "${CMAKE_BINARY_DIR}/sb-core")
add_subdirectory("${SB_ROOT}/platform/win" "${CMAKE_BINARY_DIR}/sb-win")
# libsamplerate 0.2.2 (BSD-2-Clause), statically linked into this module only (docs/07).
add_subdirectory("${SB_ROOT}/converter" "${CMAKE_BINARY_DIR}/sb-src")

add_library(${CMAKE_PROJECT_NAME} MODULE)

find_package(libobs REQUIRED)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::libobs)

if(ENABLE_FRONTEND_API)
  find_package(obs-frontend-api REQUIRED)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::obs-frontend-api)
endif()

if(ENABLE_QT)
  find_package(Qt6 COMPONENTS Widgets Core)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE Qt6::Core Qt6::Widgets)
  target_compile_options(
    ${CMAKE_PROJECT_NAME}
    PRIVATE $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-quoted-include-in-framework-header -Wno-comma>
  )
  set_target_properties(
    ${CMAKE_PROJECT_NAME}
    PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON
  )
endif()

target_sources(${CMAKE_PROJECT_NAME} PRIVATE src/plugin-main.cpp src/patient-zero-source.cpp src/patient-zero-source.hpp)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE sb-src sb-win sb-core)
target_compile_options(${CMAKE_PROJECT_NAME} PRIVATE /W4 /WX)

set_target_properties_plugin(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME ${_name})

# M8 (docs/12, R6): optional companion module, a separate DLL installed only by users who want
# OBS recording to follow the Cubase transport. It alone links obs-frontend-api; the audio module
# above keeps ENABLE_FRONTEND_API and ENABLE_QT off (docs/05 "Module contract").
option(SB_BUILD_FOLLOW "Build the patient-zero-follow companion module" ON)
if(SB_BUILD_FOLLOW)
  find_package(obs-frontend-api REQUIRED)
  add_library(patient-zero-follow MODULE src/patient-zero-follow.cpp)
  target_include_directories(patient-zero-follow PRIVATE src)
  target_link_libraries(patient-zero-follow PRIVATE OBS::libobs OBS::obs-frontend-api sb-core)
  target_compile_options(patient-zero-follow PRIVATE /W4 /WX)
  set_target_properties(patient-zero-follow PROPERTIES PREFIX "" OUTPUT_NAME patient-zero-follow)
  install(
    TARGETS patient-zero-follow
    RUNTIME DESTINATION "patient-zero-follow/bin/64bit"
    LIBRARY DESTINATION "patient-zero-follow/bin/64bit"
  )
  install(
    FILES "$<TARGET_PDB_FILE:patient-zero-follow>"
    CONFIGURATIONS RelWithDebInfo Debug Release
    DESTINATION "patient-zero-follow/bin/64bit"
    OPTIONAL
  )
  add_custom_command(
    TARGET patient-zero-follow
    POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/rundir/$<CONFIG>"
    COMMAND
      "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:patient-zero-follow>"
      "$<$<CONFIG:Debug,RelWithDebInfo,Release>:$<TARGET_PDB_FILE:patient-zero-follow>>"
      "${CMAKE_CURRENT_BINARY_DIR}/rundir/$<CONFIG>"
    COMMENT "Copy patient-zero-follow to rundir"
    VERBATIM
  )
endif()

# M9 (docs/13, R7): optional dock module with the Specimen panel. It alone links Qt (OBS's own
# runtime, pinned by buildspec.json qt6); the audio module above still links neither Qt nor the
# frontend API. AUTOMOC stays off: the panel declares no signals or slots of its own.
option(SB_BUILD_PANEL "Build the patient-zero-panel dock module" ON)
if(SB_BUILD_PANEL)
  find_package(obs-frontend-api REQUIRED)
  find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
  add_library(patient-zero-panel MODULE src/patient-zero-panel.cpp)
  target_include_directories(patient-zero-panel PRIVATE src)
  target_link_libraries(
    patient-zero-panel
    PRIVATE OBS::libobs OBS::obs-frontend-api Qt6::Core Qt6::Gui Qt6::Widgets sb-core
  )
  target_compile_options(patient-zero-panel PRIVATE /W4 /WX /utf-8 /permissive- /Zc:__cplusplus)
  set_target_properties(patient-zero-panel PROPERTIES PREFIX "" OUTPUT_NAME patient-zero-panel AUTOMOC OFF)
  install(
    TARGETS patient-zero-panel
    RUNTIME DESTINATION "patient-zero-panel/bin/64bit"
    LIBRARY DESTINATION "patient-zero-panel/bin/64bit"
  )
  install(
    FILES "$<TARGET_PDB_FILE:patient-zero-panel>"
    CONFIGURATIONS RelWithDebInfo Debug Release
    DESTINATION "patient-zero-panel/bin/64bit"
    OPTIONAL
  )
  add_custom_command(
    TARGET patient-zero-panel
    POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/rundir/$<CONFIG>"
    COMMAND
      "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:patient-zero-panel>"
      "$<$<CONFIG:Debug,RelWithDebInfo,Release>:$<TARGET_PDB_FILE:patient-zero-panel>>"
      "${CMAKE_CURRENT_BINARY_DIR}/rundir/$<CONFIG>"
    COMMENT "Copy patient-zero-panel to rundir"
    VERBATIM
  )
endif()
