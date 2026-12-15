cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(ct2720_tests C)
    enable_testing()
endif()
add_executable(ct2720_tests ../ct2720_test.c ../../../src/sound/snd_sb_dsp_hle.c)
target_include_directories(ct2720_tests PRIVATE ../../../src/include ../../../src/cpu)
target_compile_features(ct2720_tests PRIVATE c_std_11)
target_compile_definitions(ct2720_tests PRIVATE RELEASE_BUILD)
set_property(TARGET ct2720_tests PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
target_compile_options(ct2720_tests PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>)
target_link_options(ct2720_tests PRIVATE
    $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
    $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>)
add_test(NAME ct2720 COMMAND ct2720_tests)
