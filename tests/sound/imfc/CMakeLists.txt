cmake_minimum_required(VERSION 3.16)
add_executable(imfc_tests
    ../imfc_test.cpp
    ../../../src/sound/snd_imfc.c
    ../../../src/sound/z80/z80_wrap.c
    ../../../src/device/pc98_ppi8255.c
    ../../../src/pit_exact.c
    ../../../src/sound/ymfm/ymfm_opm.cpp)
target_include_directories(imfc_tests PRIVATE
    ../../../src/include
    ../../../src/sound
    ${PROJECT_BINARY_DIR}/src/include
    ${CMAKE_CURRENT_BINARY_DIR}/include)
target_compile_features(imfc_tests PRIVATE c_std_11 cxx_std_17)
target_compile_definitions(imfc_tests PRIVATE RELEASE_BUILD)
set_source_files_properties(../../../src/sound/z80/z80_wrap.c
    PROPERTIES COMPILE_OPTIONS "$<IF:$<C_COMPILER_ID:MSVC>,/w,-w>")
if(MINGW)
    target_link_options(imfc_tests PRIVATE -static)
endif()
add_test(NAME imfc COMMAND imfc_tests)
