cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(pc98_floppy_lifecycle_tests C)
    enable_testing()
    set(EMU_BUILD_NUM 0)
    configure_file(../../../src/include/86box/version.h.in
        ${CMAKE_CURRENT_BINARY_DIR}/include/86box/version.h)
endif()
include(../pc98_floppy.cmake)
add_pc98_floppy_test(pc98_floppy_lifecycle pc98_lifecycle_test.c)
target_compile_options(pc98_floppy_lifecycle_tests PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-O1>)
