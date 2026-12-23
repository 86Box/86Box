#
# 86Box    A hypervisor and IBM PC system emulator that specializes in
#          running old operating systems and software designed for IBM
#          PC systems and compatibles from 1981 through fairly recent
#          system designs based on the PCI bus.
#
#          This file is part of the 86Box distribution.
#
#          CMake build script.
#
# Authors: David Hrdlička, <hrdlickadavid@outlook.com>
#
#          Copyright 2020-2021 David Hrdlička.
#

set(CMAKE_CXX_STANDARD 17)

# Autoconf substitutions for the vendored libresidfp core.
set(PACKAGE_VERSION "1.3.1-spicelite")
set(RESIDFP_INLINING 1)
set(RESIDFP_INLINE inline)
set(RESIDFP_BRANCH_HINTS 1)
set(HAVE_BUILTIN_EXPECT 0)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT MSVC)
    set(HAVE_BUILTIN_EXPECT 1)
endif()
configure_file(siddefs-fp.h.in siddefs-fp.h @ONLY)

add_library(resid-fp STATIC AnalogProfile.cpp SpiceLite.cpp
    Dac.cpp EnvelopeGenerator.cpp ExternalFilter.cpp
    Filter.cpp Filter6581.cpp Filter8580.cpp FilterModelConfig.cpp
    FilterModelConfig6581.cpp FilterModelConfig8580.cpp FilterProfiles.cpp
    Integrator6581.cpp Integrator8580.cpp OpAmp.cpp SID.cpp State.cpp version.cc
    Spline.cpp WaveformCalculator.cpp WaveformGenerator.cpp resample/SincResampler.cpp)

target_include_directories(resid-fp PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" PUBLIC "${CMAKE_CURRENT_BINARY_DIR}")
