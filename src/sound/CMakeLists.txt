#
# 86Box    A hypervisor and IBM PC system emulator that specializes in
#          running old operating systems and software designed for IBM
#          PC systems and compatibles from 1981 through fairly recent
#          system designs based on the PCI bus.
#
#          This file is part of the 86Box distribution.
#
#          CMake build script.
#
# Authors: David Hrdlička, <hrdlickadavid@outlook.com>
#          Jasmine Iwanek, <jriwanek@gmail.com>
#
#          Copyright 2020-2021 David Hrdlička.
#          Copyright 2024-2026 Jasmine Iwanek.
#

if (QT)
    set_property(SOURCE sound.c snd_source.c midi.c APPEND PROPERTY COMPILE_DEFINITIONS QT_RECORDING)
endif()

add_library(snd OBJECT
    sound.c
    snd_backend.c
    snd_source.c
    fm_radio.c
    snd_opl.c
    snd_opl2_nuked.c
    snd_opl3_nuked.c
    snd_cqm_nuked.c
    snd_opl_ymfm.cpp
    snd_resid.cpp
    midi.c
    midi_lcd.c
    midi_lcd_mt32.c
    midi_lcd_sc55.c
    snd_speaker.c
    snd_lpt_adlipt.c
    snd_lpt_cms.c
    snd_lpt_dac.c
    snd_lpt_dss.c
    snd_lpt_msound.c
    snd_lpt_tndlpt.c
    snd_pssj.c
    snd_ac97_codec.c
    snd_ac97_via.c
    snd_ps1.c
    snd_acpa.c
    snd_adlib.c
    snd_adlibgold.c
    snd_ad1816.c
    snd_ad1848.c
    snd_audiopci.c
    snd_vortex2.c
    snd_vortex2_core.c
    snd_azt2316a.c
    snd_azt2320.c
    snd_cms.c
    snd_csm.c
    snd_cmi8x38.c
    snd_solo1.c
    snd_covox.c
    snd_cs423x.c
    snd_ibm_speech.c
    snd_imfc.c
    snd_imfc_opp.cpp
    snd_imfc_hle.cpp
    z80/z80_wrap.c
    snd_gus.c
    snd_sb.c
    snd_sb_dsp.c
    snd_emu8k.c
    snd_emu8k_fx.c
    snd_emu8008.c
    snd_mindset.c
    snd_mmb.c
    snd_mozart.c
    snd_mpu401.c
    snd_pas16.c
    snd_jazz16.c
    snd_smwave.c
    mcs51/mcs51.c
    snd_saaym.c
    snd_sn76489.c
    snd_sscape.c
    snd_es5506.c
    musashi/m68kcpu.c
    musashi/m68kops.c
    musashi/softfloat/softfloat.c
    snd_ssi2001.c
    snd_tms320c25.c
    snd_tms5220.c
    snd_cvsd.c
    snd_wss.c
    snd_ym7128.c
    snd_ymz263b.c
    snd_optimc.c
    snd_opl_esfm.c
    snd_worker.c
    snd_pc98_opn.cpp
    snd_pc98_26k.c
    snd_pc98_86.c
    snd_pc98_118.c
    snd_pc98_pcm.c
    snd_pc98_spb.c
    snd_pc98_14.c
    snd_pc98_wsn.c
    tms3631/tms3631.c
    tms3631/tms3631_tone.c
    tms3631/tms3631_stereo.c
    snd_ps1_midi.c
    snd_sensation.c
    snd_ymf701.c
    snd_ymf71x.c
    snd_ymf7xx.c
    sound_util.c
    # NEC PC-9801-26K / PC-9801-86
    snd_pc98_opn.cpp
    snd_pc98_26k.c
    snd_pc98_86.c
    snd_pc98_118.c
    snd_pc98_pcm.c
    snd_pc98_spb.c
)

# Vendored Musashi 68000 core (Ensoniq Soundscape on-board processor)
set_source_files_properties(
    musashi/m68kcpu.c
    musashi/m68kops.c
    musashi/softfloat/softfloat.c
    z80/z80_wrap.c
    PROPERTIES COMPILE_OPTIONS "$<IF:$<C_COMPILER_ID:MSVC>,/w,-w>"
)


# Sound backends: every backend that is available on the platform is built,
# and the one to use is selected in the Preferences dialog.
set(SND_BACKEND_FOUND OFF)

if(AUDIO4)
    target_sources(snd PRIVATE snd_backend_audio4.c)
    target_compile_definitions(snd PRIVATE SND_BACKEND_AUDIO4)
    set(SND_BACKEND_FOUND ON)
endif()

if(SNDIO)
    target_sources(snd PRIVATE snd_backend_sndio.c)
    target_compile_definitions(snd PRIVATE SND_BACKEND_SNDIO)
    set(SND_BACKEND_FOUND ON)
    find_package(PkgConfig REQUIRED)

    pkg_check_modules(SNDIO IMPORTED_TARGET sndio)
    if(SNDIO_FOUND)
        target_link_libraries(86Box PkgConfig::SNDIO)
    else()
        find_path(SNDIO_INCLUDE_DIR NAMES "sndio.h")
        find_library(SNDIO_LIBRARY sndio)

        target_link_libraries(86Box ${SNDIO_LIBRARY})
    endif()

    include_directories(${SNDIO_INCLUDE_DIRS})
endif()

if(VCPKG_TOOLCHAIN)
    find_package(OpenAL CONFIG REQUIRED)
elseif(MINGW)
    find_package(OpenAL MODULE REQUIRED)
else()
    find_package(OpenAL REQUIRED)
endif()

if(TARGET OpenAL::OpenAL)
    target_link_libraries(86Box OpenAL::OpenAL)
    target_link_libraries(snd PRIVATE OpenAL::OpenAL)
    if(WIN32 AND STATIC_BUILD)
        target_link_libraries(OpenAL::OpenAL INTERFACE avrt)
    endif()
else()
    target_link_libraries(86Box ${OPENAL_LIBRARY})
    target_include_directories(snd PRIVATE ${OPENAL_INCLUDE_DIR})
    if(WIN32 AND STATIC_BUILD)
        target_link_libraries(${OPENAL_LIBRARY} INTERFACE avrt)
    endif()
endif()

include_directories(${OPENAL_INCLUDE_DIR})

target_sources(snd PRIVATE snd_backend_openal.c)
target_compile_definitions(snd PRIVATE SND_BACKEND_OPENAL)
set(SND_BACKEND_FOUND ON)

if(WIN32)
    option(FAUDIO "Use FAudio instead of XAudio2" OFF)
else()
    # FAudio, a reimplementation of XAudio2, is offered wherever it is installed.
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(FAUDIO_PROBE QUIET FAudio)
    option(FAUDIO "Use FAudio as the XAudio2 backend" ${FAUDIO_PROBE_FOUND})
endif()

if(WIN32 OR FAUDIO)
    target_sources(snd PRIVATE snd_backend_xaudio2.c)
    target_compile_definitions(snd PRIVATE SND_BACKEND_XAUDIO2)

    if(NOT WIN32 OR FAUDIO)
        find_package(PkgConfig REQUIRED)

        # Use FAudio, a reimplementation of XAudio2
        pkg_check_modules(FAUDIO IMPORTED_TARGET FAudio)
        if(FAUDIO_FOUND)
            target_link_libraries(86Box PkgConfig::FAUDIO)
        else()
            find_path(FAUDIO_INCLUDE_DIR NAMES "FAudio.h")
            find_library(FAUDIO_LIBRARY FAudio)

            target_link_libraries(86Box ${FAUDIO_LIBRARY})
        endif()

        include_directories(${FAUDIO_INCLUDE_DIRS})

        set_property(SOURCE snd_backend_xaudio2.c PROPERTY COMPILE_DEFINITIONS USE_FAUDIO)
    endif()
endif()

if(RTMIDI)
    if(VCPKG_TOOLCHAIN)
        # vcpkg includes a config file for rtmidi
        find_package(RtMidi REQUIRED)
        target_link_libraries(86Box RtMidi::rtmidi)
    else()
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(RTMIDI REQUIRED IMPORTED_TARGET rtmidi)
        target_link_libraries(86Box PkgConfig::RTMIDI)

        if(WIN32)
            target_link_libraries(PkgConfig::RTMIDI INTERFACE winmm)
        endif()
     endif()

     target_compile_definitions(snd PRIVATE USE_RTMIDI)
     target_sources(snd PRIVATE midi_rtmidi.cpp)
endif()

if(FLUIDSYNTH)
    if(NOT STATIC_BUILD)
        # Shared libraries do not need the private dependencies queried by pkg-config.
        find_package(FluidSynth CONFIG QUIET)
    endif()

    if(NOT STATIC_BUILD AND TARGET FluidSynth::libfluidsynth)
        target_link_libraries(86Box FluidSynth::libfluidsynth)
        target_link_libraries(snd PRIVATE FluidSynth::libfluidsynth)
    else()
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(FLUIDSYNTH REQUIRED IMPORTED_TARGET fluidsynth)
        target_link_libraries(86Box PkgConfig::FLUIDSYNTH)
        target_link_libraries(snd PRIVATE PkgConfig::FLUIDSYNTH)
        if(STATIC_BUILD)
            target_link_libraries(86Box -static ${FLUIDSYNTH_STATIC_LIBRARIES} -fopenmp)
            if(WIN32)
                add_compile_definitions(FLUIDSYNTH_NOT_A_DLL)

                if(CMAKE_SYSTEM_PROCESSOR STREQUAL "ARM64")
                    target_link_libraries(86Box psapi)
                endif()
            endif()
        endif()
    endif()

    target_compile_definitions(snd PRIVATE USE_FLUIDSYNTH)
    target_sources(snd PRIVATE midi_fluidsynth.c)
endif()

if(MUNT)
    target_compile_definitions(snd PRIVATE USE_MUNT)
    target_sources(snd PRIVATE midi_mt32.c)

    option(MUNT_EXTERNAL "Link against the system-provided MUNT library" OFF)
    mark_as_advanced(MUNT_EXTERNAL)

    if(MUNT_EXTERNAL)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(MT32EMU REQUIRED IMPORTED_TARGET mt32emu)
        target_link_libraries(86Box PkgConfig::MT32EMU)
    else()
        add_subdirectory(munt)
        target_link_libraries(86Box mt32emu)
    endif()
endif()

add_subdirectory(ayumi)
target_link_libraries(86Box ayumi)

add_subdirectory(esfmu)
target_link_libraries(86Box esfmu)

add_subdirectory(ymfm)
target_link_libraries(86Box ymfm)

add_subdirectory(saasound)
target_link_libraries(86Box saasound)

target_sources(snd PRIVATE midi_opl4.c midi_opl4_yrw801.c)

if(SOUNDCANVAS)
    target_compile_definitions(snd PRIVATE USE_SOUNDCANVAS)
    target_sources(snd PRIVATE
        midi_soundcanvas.c
        midi_88emu.c
        clap/clap_event_list.c
        clap/clap_host.c
    )
    if(NOT WIN32)
        target_link_libraries(86Box ${CMAKE_DL_LIBS})
    endif()
endif()

if(ENABLE_VORTEX2_LOG)
    target_compile_definitions(snd PRIVATE ENABLE_VORTEX2_LOG)
endif()

if(SOFTMODEM)
    target_compile_definitions(snd PRIVATE USE_SOFTMODEM)
endif()

find_package(PkgConfig)
if(APPLE)
    pkg_check_modules(SERIALPORT IMPORTED_TARGET libserialport)
else()
    pkg_check_modules(SERIALPORT libserialport)
endif()

if(SERIALPORT_FOUND OR DEFINED LIBSERIALPORT_ROOT)
    add_compile_definitions(USE_LIBSERIALPORT=1)

    if(APPLE)
        if(DEFINED LIBSERIALPORT_ROOT)
            include_directories(${LIBSERIALPORT_ROOT}/include)
            target_link_libraries(86Box "${LIBSERIALPORT_ROOT}/lib/libserialport.dylib")
        else()
            target_link_libraries(snd PRIVATE PkgConfig::SERIALPORT)
            target_link_libraries(86Box PkgConfig::SERIALPORT)
        endif()
    elseif(WIN32)
        include_directories(${SERIALPORT_INCLUDE_DIRS})
        target_link_libraries(86Box ${SERIALPORT_LIBRARIES} SetupAPI)
    else()
        include_directories(${SERIALPORT_INCLUDE_DIRS})
        target_link_libraries(86Box ${SERIALPORT_LINK_LIBRARIES})
    endif()
    target_sources(snd PRIVATE
    snd_opl2board.c
    snd_opl_opl2board.cpp
)
endif()

add_subdirectory(resid-fp)
# snd_pc98_opn.cpp and snd_imfc_opp.cpp use reSID-fp's resampler.
set_property(SOURCE snd_resid.cpp snd_pc98_opn.cpp snd_imfc_opp.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}/resid-fp")
target_link_libraries(86Box resid-fp)

if(PHYSICAL_STORAGE)
    set_property(SOURCE sound.c snd_source.c APPEND PROPERTY COMPILE_DEFINITIONS PHYSICAL_STORAGE)
endif()
