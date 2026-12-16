cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(pc98_d88_tests C)
    enable_testing()
    set(EMU_BUILD_NUM 0)
    configure_file(../../../src/include/86box/version.h.in
        ${CMAKE_CURRENT_BINARY_DIR}/include/86box/version.h)
endif()
include(../../test_ipo.cmake)
add_executable(pc98_d88_tests ../pc98_d88_test.c
    ../../../src/floppy/fdd_d88.c
    ../../../src/floppy/fdd_img.c ../../../src/floppy/fdd_86f.c
    ../../../src/utils/fifo.c ../../../src/utils/crc.c
    ../../../src/ppi.c ../../../src/device/serial_i8251.c
    ../../../src/device/mouse_logibus.c)
if(NOT WIN32)
    target_link_libraries(pc98_d88_tests PRIVATE m)
endif()
target_include_directories(pc98_d88_tests PRIVATE
    ../../../src/include ../../../src/cpu
    ${PROJECT_BINARY_DIR}/src/include ${CMAKE_CURRENT_BINARY_DIR}/include)
target_compile_features(pc98_d88_tests PRIVATE c_std_11)
enable_test_ipo(pc98_d88_tests)
target_compile_definitions(pc98_d88_tests PRIVATE DISABLE_FDD_AUDIO "$<$<CONFIG:Release>:RELEASE_BUILD>")
add_test(NAME pc98_d88 COMMAND pc98_d88_tests)
