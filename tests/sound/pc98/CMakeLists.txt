cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(pc98_sound_tests VERSION 0.0.0 LANGUAGES C CXX)
    enable_testing()
    set(EMU_BUILD_NUM 0)
    configure_file(../../../src/include/86box/version.h.in
        ${CMAKE_CURRENT_BINARY_DIR}/include/86box/version.h)
    # The OPN wrapper uses its resampler.
    add_subdirectory(../../../src/sound/resid-fp resid-fp)
endif()
add_executable(pc98_sound_tests
    ../pc98_sound_test.c
    ../../../src/ppi.c
    ../../../src/device/pc98_ppi8255.c
    ../../../src/pit_fast.c
    ../../../src/sound/snd_pc98_14.c
    ../../../src/sound/tms3631/tms3631.c
    ../../../src/sound/tms3631/tms3631_tone.c
    ../../../src/sound/tms3631/tms3631_stereo.c
    ../../../src/sound/snd_pc98_spb.c
    ../../../src/sound/snd_pc98_26k.c
    ../../../src/sound/snd_pc98_86.c
    ../../../src/sound/snd_pc98_pcm.c
    ../../../src/sound/snd_pc98_wsn.c
    ../../../src/sound/snd_pc98_opn.cpp
    ../../../src/sound/ymfm/ymfm_opn.cpp
    ../../../src/sound/ymfm/ymfm_ssg.cpp
    ../../../src/sound/ymfm/ymfm_adpcm.cpp
    ../../../src/sound/ymfm/ymfm_opl.cpp
    ../../../src/sound/ymfm/ymfm_pcm.cpp
    ../../../src/sound/ymfm/ymfm_misc.cpp)
target_include_directories(pc98_sound_tests PRIVATE ../../../src/include ../../../src/cpu ${PROJECT_BINARY_DIR}/src/include ${CMAKE_CURRENT_BINARY_DIR}/include)
target_link_libraries(pc98_sound_tests PRIVATE resid-fp)
target_compile_features(pc98_sound_tests PRIVATE c_std_11 cxx_std_17)
target_compile_definitions(pc98_sound_tests PRIVATE RELEASE_BUILD)
if(MINGW)
    # Keep the standalone harness runnable without host MinGW DLL paths.
    target_link_options(pc98_sound_tests PRIVATE -static)
endif()
add_test(NAME pc98_sound COMMAND pc98_sound_tests)
