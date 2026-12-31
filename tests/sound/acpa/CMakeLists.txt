cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(acpa_tests C)
    enable_testing()
endif()
include(../../test_ipo.cmake)
add_executable(acpa_tests
    ../acpa_test.c
    ../../../src/sound/snd_tms320c25.c
)
target_include_directories(acpa_tests PRIVATE ../../../src/include ../../../src/cpu)
target_compile_features(acpa_tests PRIVATE c_std_11)
target_compile_definitions(acpa_tests PRIVATE RELEASE_BUILD)
enable_test_ipo(acpa_tests)
add_test(NAME acpa COMMAND acpa_tests)
