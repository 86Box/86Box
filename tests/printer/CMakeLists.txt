cmake_minimum_required(VERSION 3.16)
# Also usable standalone, without Qt or GoogleTest:
# cmake -S tests/printer -B build/printer-tests
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(printer_tests C)
    enable_testing()
endif()

add_executable(prt_kanji_tests prt_kanji_test.c)
target_include_directories(prt_kanji_tests PRIVATE ../../src/include ../../src/cpu)
target_compile_features(prt_kanji_tests PRIVATE c_std_11)
if(STATIC_BUILD AND MINGW)
    # FreeType's static dependencies include HarfBuzz, which needs the C++ runtime.
    enable_language(CXX)
    set_target_properties(prt_kanji_tests PROPERTIES LINKER_LANGUAGE CXX)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(PRT_FREETYPE REQUIRED freetype2)
    target_include_directories(prt_kanji_tests PRIVATE ${PRT_FREETYPE_INCLUDE_DIRS})
    target_link_options(prt_kanji_tests PRIVATE -static)
    target_link_directories(prt_kanji_tests PRIVATE ${PRT_FREETYPE_STATIC_LIBRARY_DIRS})
    target_link_libraries(prt_kanji_tests PRIVATE ${PRT_FREETYPE_STATIC_LIBRARIES})
else()
    find_package(Freetype REQUIRED)
    target_link_libraries(prt_kanji_tests PRIVATE Freetype::Freetype)
endif()
if(NOT MSVC)
    target_link_libraries(prt_kanji_tests PRIVATE m)
endif()
add_test(NAME prt_kanji COMMAND prt_kanji_tests)

add_executable(prt_text_tests prt_text_test.c)
target_include_directories(prt_text_tests PRIVATE ../../src/include ../../src/cpu)
target_compile_features(prt_text_tests PRIVATE c_std_11)
add_test(NAME prt_text COMMAND prt_text_tests)

add_executable(prt_ps_tests prt_ps_test.c)
target_include_directories(prt_ps_tests PRIVATE ../../src/include ../../src/cpu)
target_compile_features(prt_ps_tests PRIVATE c_std_11)
add_test(NAME prt_ps COMMAND prt_ps_tests)

# FreeType is a stub here, only its headers are needed.
add_executable(prt_escp_tests prt_escp_test.c)
target_include_directories(prt_escp_tests PRIVATE ../../src/include ../../src/cpu
    ${FREETYPE_INCLUDE_DIRS} ${PRT_FREETYPE_INCLUDE_DIRS})
target_compile_features(prt_escp_tests PRIVATE c_std_11)
if(NOT MSVC)
    target_link_libraries(prt_escp_tests PRIVATE m)
endif()
add_test(NAME prt_escp COMMAND prt_escp_tests)
