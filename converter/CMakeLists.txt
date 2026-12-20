# SPDX-License-Identifier: MIT (this file)
# sb-src: the product rate converter (docs/06 "Receiver algorithm"): libsamplerate 0.2.2,
# SRC_SINC_MEDIUM_QUALITY, one stereo state. libsamplerate is BSD-2-Clause
# (third_party/libsamplerate/COPYING) and is compiled here as a private static library from the
# pinned source (cmake/dependencies.lock.json), so only binaries that link sb-src contain it:
# the OBS adapter and receiver-side tools/tests. The VST3 sender never links it.
if(TARGET sb-src)
    return()
endif()
enable_language(C)
get_filename_component(sb_lsr "${CMAKE_CURRENT_LIST_DIR}/../third_party/libsamplerate" ABSOLUTE)
if(NOT EXISTS "${sb_lsr}/src/src_sinc.c")
    message(FATAL_ERROR "libsamplerate 0.2.2 source missing at ${sb_lsr} (see docs/07-build.md)")
endif()
add_library(sb-libsamplerate STATIC
    "${sb_lsr}/src/samplerate.c"
    "${sb_lsr}/src/src_sinc.c"
    "${sb_lsr}/src/src_linear.c"
    "${sb_lsr}/src/src_zoh.c")
target_include_directories(sb-libsamplerate PUBLIC "${sb_lsr}/include")
# Equivalent of its generated config.h for this build: only the medium sinc converter is compiled.
target_compile_definitions(sb-libsamplerate PRIVATE
    ENABLE_SINC_MEDIUM_CONVERTER HAVE_STDBOOL_H CPU_CLIPS_POSITIVE=0 CPU_CLIPS_NEGATIVE=0
    PACKAGE="libsamplerate" VERSION="0.2.2")
if(MSVC)
    target_compile_options(sb-libsamplerate PRIVATE /W0 /fp:precise)  # unmodified third-party source
    target_compile_definitions(sb-libsamplerate PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
if(SB_ENABLE_ASAN AND MSVC)
    target_compile_options(sb-libsamplerate PRIVATE /fsanitize=address /Zi)
endif()

add_library(sb-src STATIC src/src_converter.cpp include/sb/src_converter.hpp)
target_include_directories(sb-src PUBLIC "${CMAKE_CURRENT_LIST_DIR}/include")
target_link_libraries(sb-src PUBLIC sb-core PRIVATE sb-libsamplerate)
sb_target_defaults(sb-src)
