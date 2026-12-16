cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(pc98_118_tests VERSION 0.0.0 LANGUAGES C CXX)
    enable_testing()
    set(EMU_BUILD_NUM 0)
    configure_file(../../../src/include/86box/version.h.in
        ${CMAKE_CURRENT_BINARY_DIR}/include/86box/version.h)
endif()
add_executable(pc98_118_tests
    ../pc98_118_test.c
    ../../../src/sound/snd_ad1848.c
    ../../../src/utils/fifo.c
    ../../../src/sound/snd_pc98_opn.cpp
    ../../../src/sound/ymfm/ymfm_opn.cpp
    ../../../src/sound/ymfm/ymfm_ssg.cpp
    ../../../src/sound/ymfm/ymfm_adpcm.cpp
    ../../../src/sound/ymfm/ymfm_opl.cpp
    ../../../src/sound/ymfm/ymfm_pcm.cpp
    ../../../src/sound/ymfm/ymfm_misc.cpp)
target_include_directories(pc98_118_tests PRIVATE ../../../src/cpu ../../../src/include ${PROJECT_BINARY_DIR}/src/include ${CMAKE_CURRENT_BINARY_DIR}/include)
target_compile_features(pc98_118_tests PRIVATE c_std_11 cxx_std_17)
target_compile_definitions(pc98_118_tests PRIVATE RELEASE_BUILD)
set_property(TARGET pc98_118_tests PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(pc98_118_tests PRIVATE -O1 -ffunction-sections -fdata-sections)
    if(NOT APPLE)
        target_link_options(pc98_118_tests PRIVATE -Wl,--gc-sections)
    endif()
endif()
if(MINGW)
    target_link_options(pc98_118_tests PRIVATE -static)
endif()
add_test(NAME pc98_118 COMMAND pc98_118_tests)
