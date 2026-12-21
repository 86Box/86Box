cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(ec1834_fdc_tests C)
    enable_testing()
endif()
add_executable(ec1834_fdc_tests ../ec1834_fdc_test.c
    ../../../src/floppy/fdd_img.c
    ../../../src/floppy/fdd_86f.c
    ../../../src/utils/fifo.c
    ../../../src/utils/crc.c)
target_include_directories(ec1834_fdc_tests PRIVATE ../../../src/include ../../../src/cpu)
target_compile_features(ec1834_fdc_tests PRIVATE c_std_11)
target_compile_definitions(ec1834_fdc_tests PRIVATE DISABLE_FDD_AUDIO "$<$<CONFIG:Release>:RELEASE_BUILD>")
target_compile_options(ec1834_fdc_tests PRIVATE $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>)
target_link_options(ec1834_fdc_tests PRIVATE
    $<$<PLATFORM_ID:Windows>:-mconsole>
    $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
    $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>)
if(NOT MSVC)
    target_link_libraries(ec1834_fdc_tests PRIVATE m)
endif()
add_test(NAME ec1834_fdc COMMAND ec1834_fdc_tests)
