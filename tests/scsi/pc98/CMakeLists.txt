cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(pc98_scsi_tests C)
    enable_testing()
    set(EMU_BUILD_NUM 0)
    configure_file(../../../src/include/86box/version.h.in
        ${CMAKE_CURRENT_BINARY_DIR}/include/86box/version.h)
endif()
add_executable(pc98_scsi_tests ../pc98_55_test.c
    ../../../src/disk/hdd.c
    ../../../src/disk/hdd_table.c
    ../../../src/scsi/scsi_wd33c9x.c
    ../../../src/scsi/scsi_device.c)
target_include_directories(pc98_scsi_tests PRIVATE
    ../../../src/include ../../../src/cpu
    ${PROJECT_BINARY_DIR}/src/include ${CMAKE_CURRENT_BINARY_DIR}/include)
if(UNIX)
    target_link_libraries(pc98_scsi_tests PRIVATE m)
endif()
target_compile_features(pc98_scsi_tests PRIVATE c_std_11)
target_compile_definitions(pc98_scsi_tests PRIVATE "$<$<CONFIG:Release>:RELEASE_BUILD>")
target_compile_options(pc98_scsi_tests PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra>)
add_test(NAME pc98_scsi COMMAND pc98_scsi_tests)

add_executable(pc98_scsi_disk_tests ../pc98_disk_test.c)
target_include_directories(pc98_scsi_disk_tests PRIVATE
    ../../../src/include ../../../src/cpu
    ${PROJECT_BINARY_DIR}/src/include ${CMAKE_CURRENT_BINARY_DIR}/include)
target_compile_features(pc98_scsi_disk_tests PRIVATE c_std_11)
add_test(NAME pc98_scsi_disk COMMAND pc98_scsi_disk_tests)
