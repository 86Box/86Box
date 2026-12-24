cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(removable_disk_tests C)
    enable_testing()
    set(EMU_BUILD_NUM 0)
    configure_file(../../../src/include/86box/version.h.in
        ${CMAKE_CURRENT_BINARY_DIR}/include/86box/version.h)
endif()
add_executable(removable_disk_tests ../removable_disk_test.c
    ../../../src/disk/mo.c
    ../../../src/disk/rdisk.c)
target_include_directories(removable_disk_tests PRIVATE
    ../../../src/include ../../../src/cpu
    ${PROJECT_BINARY_DIR}/src/include ${CMAKE_CURRENT_BINARY_DIR}/include)
target_compile_features(removable_disk_tests PRIVATE c_std_11)
target_compile_definitions(removable_disk_tests PRIVATE
    $<$<PLATFORM_ID:Linux>:_LARGEFILE64_SOURCE>)
add_test(NAME removable_disk COMMAND removable_disk_tests)
