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
