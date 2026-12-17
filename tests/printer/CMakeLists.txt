cmake_minimum_required(VERSION 3.16)
# Also usable standalone, without Qt or GoogleTest:
# cmake -S tests/printer -B build/printer-tests
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(printer_tests C)
    enable_testing()
endif()

find_package(Freetype REQUIRED)

add_executable(prt_kanji_tests prt_kanji_test.c)
target_include_directories(prt_kanji_tests PRIVATE ../../src/include ../../src/cpu)
target_compile_features(prt_kanji_tests PRIVATE c_std_11)
target_link_libraries(prt_kanji_tests PRIVATE Freetype::Freetype)
if(NOT MSVC)
    target_link_libraries(prt_kanji_tests PRIVATE m)
endif()
add_test(NAME prt_kanji COMMAND prt_kanji_tests)
