cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(pc98_disk_tests C)
    enable_testing()
    add_subdirectory(../../../src/disk/minivhd minivhd)
    target_include_directories(minivhd PRIVATE ../../../src/include ../../../src/cpu)
endif()
add_executable(pc98_disk_tests ../pc98_disk_test.c
    ../../../src/disk/hdd_image.c
    ../../../src/disk/qcow2.c
    ../../../src/disk/qcow2_bitmap.c
    ../../../src/disk/qcow2_compact.c
    ../../../src/disk/qcow2_crypto.c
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
