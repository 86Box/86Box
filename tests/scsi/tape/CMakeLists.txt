cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(scsi_tape_tests C)
    enable_testing()
    set(EMU_BUILD_NUM 0)
    configure_file(../../../src/include/86box/version.h.in
        ${CMAKE_CURRENT_BINARY_DIR}/include/86box/version.h)
endif()

# A block device behaves like this only on Unix hosts.
if(NOT UNIX)
    return()
endif()

add_executable(scsi_tape_tests ../scsi_tape_test.c)
target_include_directories(scsi_tape_tests PRIVATE
    ../../../src/include ../../../src/cpu
    ${PROJECT_BINARY_DIR}/src/include ${CMAKE_CURRENT_BINARY_DIR}/include)
target_compile_features(scsi_tape_tests PRIVATE c_std_11)
target_compile_definitions(scsi_tape_tests PRIVATE
    _FILE_OFFSET_BITS=64 _LARGEFILE_SOURCE=1 _LARGEFILE64_SOURCE=1
    "$<$<CONFIG:Release>:RELEASE_BUILD>")
# The test uses a few functions of the drive; the linker drops the others.
target_compile_options(scsi_tape_tests PRIVATE $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>)
target_link_options(scsi_tape_tests PRIVATE
    $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
    $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>)
add_test(NAME scsi_tape COMMAND scsi_tape_tests)
