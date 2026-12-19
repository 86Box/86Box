cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(pce_floppy_tests C)
    enable_testing()
endif()
add_executable(pce_floppy_tests pce_floppy_test.c
    ../../../src/floppy/fdd_pce_common.c
    ../../../src/floppy/fdd_psi.c
    ../../../src/floppy/fdd_pri.c
    ../../../src/floppy/fdd_pfi.c
    ../../../src/floppy/fdd_scp.c
    ../../../src/floppy/fdd_kryoflux.c
    ../../../src/floppy/fdd_img.c
    ../../../src/floppy/fdd_86f.c
    ../../../src/utils/fifo.c
    ../../../src/utils/crc.c)
target_include_directories(pce_floppy_tests PRIVATE ../../../src/include ../../../src/cpu)
target_compile_features(pce_floppy_tests PRIVATE c_std_11)
target_compile_definitions(pce_floppy_tests PRIVATE DISABLE_FDD_AUDIO "$<$<CONFIG:Release>:RELEASE_BUILD>")
target_compile_options(pce_floppy_tests PRIVATE $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>)
target_link_options(pce_floppy_tests PRIVATE
    $<$<PLATFORM_ID:Windows>:-mconsole>
    $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
    $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>)
if(NOT MSVC)
    target_link_libraries(pce_floppy_tests PRIVATE m)
endif()
add_test(NAME pce_floppy COMMAND pce_floppy_tests)
