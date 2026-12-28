cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(pc98_disk_tests C)
    enable_testing()
    set(EMU_BUILD_NUM 0)
    configure_file(../../../src/include/86box/version.h.in
        ${CMAKE_CURRENT_BINARY_DIR}/include/86box/version.h)
    add_subdirectory(../../../src/disk/minivhd minivhd)
    target_include_directories(minivhd PRIVATE ../../../src/include ../../../src/cpu)
endif()
add_executable(pc98_disk_tests ../pc98_disk_test.c
    ../../../src/disk/hdd_image.c
    ../../../src/disk/hdd_file_io.c
    ../../../src/disk/qcow2.c
    ../../../src/disk/qcow2_bitmap.c
    ../../../src/disk/qcow2_meta.c
    ../../../src/disk/qcow2_open.c
    ../../../src/disk/pc98_hdi_import.c
    ../../../src/disk/pc98_sasi.c)
target_compile_definitions(pc98_disk_tests PRIVATE IS_TEST)
target_include_directories(pc98_disk_tests PRIVATE ../../../src/include)
target_link_libraries(pc98_disk_tests PRIVATE minivhd)
find_package(ZLIB REQUIRED)
target_link_libraries(pc98_disk_tests PRIVATE ZLIB::ZLIB)
target_compile_features(pc98_disk_tests PRIVATE c_std_11)
target_compile_options(pc98_disk_tests PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Werror>)
add_test(NAME pc98_disk COMMAND pc98_disk_tests)

add_executable(pc98_ide_channels_tests ../pc98_ide_channels_test.c
    ../../../src/disk/hdc_ide_pc98.c)
target_compile_definitions(pc98_ide_channels_tests PRIVATE IS_TEST)
target_include_directories(pc98_ide_channels_tests PRIVATE
    ../../../src/include ../../../src/cpu
    ${PROJECT_BINARY_DIR}/src/include ${CMAKE_CURRENT_BINARY_DIR}/include)
target_compile_features(pc98_ide_channels_tests PRIVATE c_std_11)
target_compile_options(pc98_ide_channels_tests PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Werror>)
add_test(NAME pc98_ide_channels COMMAND pc98_ide_channels_tests)
