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

add_library(saasound STATIC
    SAAAmp.cpp
    SAADevice.cpp
    SAAEnv.cpp
    SAAFreq.cpp
    SAAImpl.cpp
    SAANoise.cpp
    SAASndC.cpp
)

target_compile_definitions(saasound PRIVATE HAVE_CONFIG_H=1)
target_include_directories(saasound PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(saasound PROPERTIES CXX_STANDARD 11 CXX_STANDARD_REQUIRED ON)
