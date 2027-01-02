if(BUILD_TESTING)
    add_executable(dstn_tests vid_dstn_test.c ../../src/video/vid_dstn.c)
    target_include_directories(dstn_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/video)
    if(NOT MSVC)
        target_link_libraries(dstn_tests PRIVATE m)
    endif()
    add_test(NAME Video.DSTN COMMAND dstn_tests)

    add_subdirectory(pc98)

    add_executable(vid_upd7220_tests
        vid_upd7220_test.c
        ../../src/video/vid_upd7220.c
    )
    target_include_directories(vid_upd7220_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/include)
    add_test(NAME Upd7220 COMMAND vid_upd7220_tests)

    add_executable(mindset_interlace_tests mindset_interlace_test.c)
    add_test(NAME Mindset.Interlace COMMAND mindset_interlace_tests)

    add_executable(mindset_overscan_tests mindset_overscan_test.c)
    add_test(NAME Mindset.Overscan COMMAND mindset_overscan_tests)

    add_executable(mindset_tv_mode_tests mindset_tv_mode_test.c)
    add_test(NAME Mindset.TV COMMAND mindset_tv_mode_tests)

    # The COL adapter is included as C.
    add_executable(vid_ec1834_col_tests
        vid_ec1834_col_test.c
        ../../src/video/vid_upd7220.c
    )
    target_include_directories(vid_ec1834_col_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(vid_ec1834_col_tests PRIVATE m)
    endif()
    add_test(NAME EC1834.COL COMMAND vid_ec1834_col_tests)

    if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
        add_executable(neomagic_panel_tests vid_neomagic_panel_test.c ../../src/video/vid_dstn.c)
        add_executable(neomagic_timing_tests vid_neomagic_timing_test.c)
        foreach(target neomagic_panel_tests neomagic_timing_tests)
            target_include_directories(${target} PRIVATE
                ${PROJECT_SOURCE_DIR}/src/include
                ${PROJECT_SOURCE_DIR}/src/cpu
                ${PROJECT_BINARY_DIR}/src/include
            )
            # Eliminate unrelated devices from the included NeoMagic implementation.
            target_compile_options(${target} PRIVATE -O2 -flto -fwhole-program)
            target_link_options(${target} PRIVATE -flto -fwhole-program)
            target_link_libraries(${target} PRIVATE m)
        endforeach()
        add_test(NAME Video.NeoMagicTiming COMMAND neomagic_timing_tests)
        add_test(NAME Video.NeoMagicPanel COMMAND neomagic_panel_tests)

        add_executable(ega_secondary_tests vid_ega_secondary_test.c)
        target_include_directories(ega_secondary_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu
            ${PROJECT_BINARY_DIR}/src/include
        )
        # Eliminate unrelated devices from the included EGA implementation.
        target_compile_options(ega_secondary_tests PRIVATE -O2 -flto -fwhole-program)
        target_link_options(ega_secondary_tests PRIVATE -flto -fwhole-program)
        add_test(NAME EGA.Secondary COMMAND ega_secondary_tests)
    endif()

    add_executable(s3_display_tests
        vid_s3_display_test.c
        vid_s3_test_stubs.c
        ../../src/video/vid_svga_render.c
        ../../src/video/clockgen/vid_clockgen_ics2494.c
        ../../src/video/clockgen/vid_clockgen_icd2061.c
        ../../src/video/clockgen/vid_clockgen_av9194.c
    )
    target_include_directories(s3_display_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(s3_display_tests PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(s3_display_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    add_test(NAME S3.Display COMMAND s3_display_tests)

    add_executable(s3_accel_tests
        vid_s3_accel_test.c
        vid_s3_test_stubs.c
        ../../src/video/vid_svga_render.c
        ../../src/video/clockgen/vid_clockgen_ics2494.c
        ../../src/video/clockgen/vid_clockgen_icd2061.c
        ../../src/video/clockgen/vid_clockgen_av9194.c
    )
    target_include_directories(s3_accel_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(s3_accel_tests PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(s3_accel_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    if(NOT MSVC)
        target_link_libraries(s3_accel_tests PRIVATE m)
    endif()
    add_test(NAME S3.Accel COMMAND s3_accel_tests)

    add_executable(s3_virge_tests
        vid_s3_virge_test.c
        vid_s3_test_stubs.c
    )
    target_include_directories(s3_virge_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(s3_virge_tests PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(s3_virge_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    if(NOT MSVC)
        target_link_libraries(s3_virge_tests PRIVATE m)
    endif()
    add_test(NAME S3.Virge COMMAND s3_virge_tests)

    add_executable(wd90c31_tests
        wd90c31_test.cpp
        ../../src/video/vid_wd90c31.c
    )
    target_include_directories(wd90c31_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(wd90c31_tests PRIVATE GTest::gtest_main)
    include(GoogleTest)
    gtest_discover_tests(wd90c31_tests)

    # The Mach64 tests include the sources they test.
    add_executable(mach64_accel_tests vid_ati_mach64_accel_test.c)
    target_include_directories(mach64_accel_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Mach64.Accel COMMAND mach64_accel_tests)

    add_executable(mach64_3d_tests vid_ati_mach64_3d_test.c)
    target_include_directories(mach64_3d_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Mach64.3D COMMAND mach64_3d_tests)
    add_test(NAME Mach64.Palette COMMAND mach64_3d_tests --palette)
    add_test(NAME Mach64.VQ COMMAND mach64_3d_tests --vq)
    add_test(NAME Mach64.Mip COMMAND mach64_3d_tests --mip)
    add_test(NAME Mach64.Dither COMMAND mach64_3d_tests --dither)
    add_test(NAME Mach64.Composite COMMAND mach64_3d_tests --composite)
    add_test(NAME Mach64.Bilinear COMMAND mach64_3d_tests --bilinear)
    add_test(NAME Mach64.Modulate COMMAND mach64_3d_tests --modulate)
    add_test(NAME Mach64.Rage2 COMMAND mach64_3d_tests --rage2)

    add_executable(mach64_busmaster_tests vid_ati_mach64_busmaster_test.c)
    target_include_directories(mach64_busmaster_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Mach64.BusMaster COMMAND mach64_busmaster_tests)

    add_executable(mach64_idct_tests vid_ati_mach64_idct_test.c)
    target_include_directories(mach64_idct_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Mach64.IDCT COMMAND mach64_idct_tests)
    if(UNIX)
        target_link_libraries(mach64_idct_tests PRIVATE m)
    endif()

    foreach(target mach64_accel_tests mach64_3d_tests mach64_busmaster_tests)
        target_sources(${target} PRIVATE ../../src/video/vid_ati_mach64_idct.c)
        if(UNIX)
            target_link_libraries(${target} PRIVATE m)
        endif()
    endforeach()

    add_executable(mach64_display_tests vid_ati_mach64_display_test.c)
    target_include_directories(mach64_display_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Mach64.Display COMMAND mach64_display_tests)


    add_executable(ogc_deb_tests vid_ogc_deb_test.c)
    target_include_directories(ogc_deb_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME OGC.DEB COMMAND ogc_deb_tests)

    # The Voodoo LOD test includes the renderer it tests.
    add_executable(voodoo_lod_log2_tests vid_voodoo_lod_log2_test.c)
    target_include_directories(voodoo_lod_log2_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC AND (ARCH STREQUAL "i386" OR ARCH STREQUAL "x86_64"))
        target_compile_options(voodoo_lod_log2_tests PRIVATE "-msse2")
    endif()
    if(NOT MSVC)
        target_link_libraries(voodoo_lod_log2_tests PRIVATE m)
    endif()
    add_test(NAME Voodoo.LodLog2 COMMAND voodoo_lod_log2_tests)

    # TMS34010 core: known-answer rows, coverage gate, and a boot test that
    # runs when TMS34010_TIGAGM names a TIGA graphics manager file.
    add_executable(tms34010_tests
        vid_tms34010_test.c
        ../../src/video/vid_tms34010.c
        ../../src/video/vid_tms34010_ops.c
    )
    target_include_directories(tms34010_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME TMS34010 COMMAND tms34010_tests)

    # The GB1024 test includes the board and RAMDAC sources it tests and
    # links the svga, VGA and TMS34010 code they use.
    add_executable(gb1024_tests
        vid_gb1024_test.c
        ../../src/video/ramdac/vid_ramdac_bt481.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga.c
        ../../src/video/vid_tms34010.c
        ../../src/video/vid_tms34010_ops.c
    )
    target_include_directories(gb1024_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(gb1024_tests PRIVATE m)
    endif()
    add_test(NAME GB1024 COMMAND gb1024_tests)
    add_test(NAME GB1024.PlainVGA COMMAND gb1024_tests --plain-vga)
    # Row 9 hangs if the line callback never returns.
    set_tests_properties(GB1024 GB1024.PlainVGA PROPERTIES TIMEOUT 60)

    # The shared SVGA core against reference copies of itself.
    add_executable(svga_core_tests
        vid_svga_core_test.c
        vid_svga_core_stubs.c
        svga_ref/vid_svga_render_ref.c
        svga_ref/vid_svga_mem_ref.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
    )
    target_include_directories(svga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(svga_core_tests PRIVATE m)
    endif()
    add_test(NAME Svga.Core.Render COMMAND svga_core_tests --render)
    add_test(NAME Svga.Core.Memory COMMAND svga_core_tests --memory)
    add_test(NAME Svga.Core.IBM COMMAND svga_core_tests --ibm-vga)
    set_tests_properties(Svga.Core.Render Svga.Core.Memory PROPERTIES TIMEOUT 120)

    # The IBM VGA against measurements of a real one.
    add_executable(ibm_vga_tests
        vid_ibm_vga_test.c
        vid_svga_core_stubs.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga.c
    )
    target_include_directories(ibm_vga_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(ibm_vga_tests PRIVATE m)
    endif()
    add_test(NAME Svga.IbmVga COMMAND ibm_vga_tests)

    # The VGA modes of SVGA cards against measurements of real ones.
    add_executable(svga_cards_tests
        vid_svga_cards_test.c
        vid_svga_core_stubs.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/ramdac/vid_ramdac_tvp3026.c
    )
    target_include_directories(svga_cards_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(svga_cards_tests PRIVATE m)
    endif()
    add_test(NAME Svga.Cards COMMAND svga_cards_tests)

    # The renderers of the IBM RGB528, in the same way. Includes its source.
    add_executable(rgb528_tests
        vid_ramdac_ibm_rgb528_test.c
        vid_svga_core_stubs.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
    )
    target_include_directories(rgb528_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(rgb528_tests PRIVATE m)
    endif()
    add_test(NAME Svga.Rgb528 COMMAND rgb528_tests)
    set_tests_properties(Svga.Rgb528 PROPERTIES TIMEOUT 120)

    add_subdirectory(rage128)

    add_executable(vid_video_input_tests
        vid_video_input_test.c
        ../../src/video/vid_video_input.c
        ../../src/video/vid_video_input_native.c
    )
    set_target_properties(vid_video_input_tests PROPERTIES WIN32_EXECUTABLE OFF)
    target_include_directories(vid_video_input_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(RDV2X_FOUNDATION AND RDV2X_REGISTER_RESEARCH_CARDS)
        target_compile_definitions(vid_video_input_tests PRIVATE RDV2X_RESEARCH_CARD)
    endif()
    add_test(NAME VideoInput.Shared COMMAND vid_video_input_tests)

    if(QT)
        if(USE_QT6)
            set(_vid_qt_major 6)
        else()
            set(_vid_qt_major 5)
        endif()
        find_package(Qt${_vid_qt_major} COMPONENTS Core Gui Widgets REQUIRED)
        add_executable(qt_video_input_image_tests
            qt_video_input_image_test.cpp
            ../../src/qt/qt_video_input.cpp
            ../../src/video/vid_video_input.c
            ../../src/video/vid_video_input_native.c
            ../../src/sound/fm_radio.c
        )
        set_target_properties(qt_video_input_image_tests PROPERTIES AUTOMOC ON WIN32_EXECUTABLE OFF)
        target_include_directories(qt_video_input_image_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/qt
            ${PROJECT_BINARY_DIR}/src/include
        )
        target_link_libraries(qt_video_input_image_tests PRIVATE
            Qt${_vid_qt_major}::Core
            Qt${_vid_qt_major}::Gui
            Qt${_vid_qt_major}::Widgets
        )
        get_target_property(_vid_qt_type Qt${_vid_qt_major}::Gui TYPE)
        if(_vid_qt_type STREQUAL "STATIC_LIBRARY")
            if(TARGET Qt${_vid_qt_major}::QGifPlugin)
                target_link_libraries(qt_video_input_image_tests PRIVATE Qt${_vid_qt_major}::QGifPlugin)
                target_compile_definitions(qt_video_input_image_tests PRIVATE HAVE_QT_GIF_PLUGIN)
            endif()
            if(TARGET Qt${_vid_qt_major}::QJpegPlugin)
                target_link_libraries(qt_video_input_image_tests PRIVATE Qt${_vid_qt_major}::QJpegPlugin)
                target_compile_definitions(qt_video_input_image_tests PRIVATE HAVE_QT_JPEG_PLUGIN)
            endif()
        endif()
        add_test(NAME VideoInput.QtImage COMMAND qt_video_input_image_tests)
    endif()

    add_executable(vid_capture_cards_tests
        vid_capture_cards_test.c
        ../../src/video/vid_saa7110.c
        ../../src/video/vid_s3_scenic_mx2.c
        ../../src/video/vid_video_input.c
        ../../src/video/vid_video_input_native.c
        ../../src/video/vid_tv_i2c.c
        ../../src/video/vid_philips_tuner.c
        ../../src/video/vid_tv_station.c
        ../../src/sound/fm_radio.c
        ../../src/video/vid_vpx3225d.c
        ../../src/video/vid_vpx3225d_i2c.c
        ../../src/video/vid_msp3405d.c
        ../../src/video/vid_msp3405d_i2c.c
        ../../src/video/vid_svga_render.c
        ../../src/device/i2c.c
        ../../src/device/i2c_gpio.c
        ../../src/mem/i2c_eeprom.c
        ../../src/video/vid_ddc.c
    )
    set_target_properties(vid_capture_cards_tests PROPERTIES WIN32_EXECUTABLE OFF)
    target_include_directories(vid_capture_cards_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(vid_capture_cards_tests PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(vid_capture_cards_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    if(NOT MSVC)
        target_link_libraries(vid_capture_cards_tests PRIVATE m)
    endif()
    add_test(NAME VideoInput.CaptureCards COMMAND vid_capture_cards_tests)

    add_executable(vid_bt848_tests
        vid_bt848_test.c
        ../../src/video/vid_philips_tuner.c
        ../../src/video/vid_tv_station.c
        ../../src/sound/fm_radio.c
        ../../src/video/vid_video_input.c
        ../../src/video/vid_video_input_native.c
        ../../src/device/i2c.c
        ../../src/device/i2c_gpio.c
        ../../src/mem/i2c_eeprom.c
    )
    set_target_properties(vid_bt848_tests PROPERTIES WIN32_EXECUTABLE OFF)
    target_include_directories(vid_bt848_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(vid_bt848_tests PRIVATE m)
    endif()
    add_test(NAME VideoInput.Bt848Audio COMMAND vid_bt848_tests)

    add_executable(vid_philips_tuner_tests
        vid_philips_tuner_test.c
        ../../src/video/vid_philips_tuner.c
        ../../src/video/vid_tv_station.c
        ../../src/sound/fm_radio.c
        ../../src/video/vid_video_input.c
        ../../src/video/vid_video_input_native.c
        ../../src/device/i2c.c
    )
    set_target_properties(vid_philips_tuner_tests PROPERTIES WIN32_EXECUTABLE OFF)
    target_include_directories(vid_philips_tuner_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(vid_philips_tuner_tests PRIVATE m)
    endif()
    add_test(NAME VideoInput.PhilipsTuner COMMAND vid_philips_tuner_tests)

    add_executable(vid_tda9850_tests
        vid_tda9850_test.c
        ../../src/video/vid_tda9850.c
        ../../src/video/vid_video_input.c
        ../../src/video/vid_video_input_native.c
        ../../src/device/i2c.c
    )
    set_target_properties(vid_tda9850_tests PROPERTIES WIN32_EXECUTABLE OFF)
    target_include_directories(vid_tda9850_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(vid_tda9850_tests PRIVATE m)
    endif()
    add_test(NAME VideoInput.TDA9850 COMMAND vid_tda9850_tests)

    add_executable(vid_msp3405d_tests
        vid_msp3405d_test.c
        ../../src/video/vid_msp3405d.c
    )
    set_target_properties(vid_msp3405d_tests PROPERTIES WIN32_EXECUTABLE OFF)
    target_include_directories(vid_msp3405d_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(vid_msp3405d_tests PRIVATE m)
    endif()
    add_test(NAME VideoInput.MSP3405D COMMAND vid_msp3405d_tests)

    # Bt829A decoder: register model through the 86Box I2C bus, status,
    # output field size and data, decimation.
    add_executable(vid_bt829_tests
        vid_bt829_test.c
        ../../src/video/vid_bt829.c
        ../../src/device/i2c.c
    )
    set_target_properties(vid_bt829_tests PROPERTIES WIN32_EXECUTABLE OFF)
    target_include_directories(vid_bt829_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(vid_bt829_tests PRIVATE m)
    endif()
    add_test(NAME VideoInput.Bt829 COMMAND vid_bt829_tests)
endif()

# It needs no benchmark library, so a test build can make it too, on request.
add_executable(svga_render_benchmark EXCLUDE_FROM_ALL
    vid_svga_render_benchmark.c
    vid_svga_core_stubs.c
    svga_ref/vid_svga_render_ref.c
    svga_ref/vid_svga_mem_ref.c
    ../../src/video/vid_svga.c
    ../../src/video/vid_svga_render.c
)
target_include_directories(svga_render_benchmark PRIVATE
    ${PROJECT_SOURCE_DIR}/src/include
    ${PROJECT_SOURCE_DIR}/src/cpu
    ${PROJECT_BINARY_DIR}/src/include
)
# Equal code must take equal time, wherever the linker puts it.
target_compile_options(svga_render_benchmark PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-falign-functions=64;-falign-loops=64>
)
if(NOT MSVC)
    target_link_libraries(svga_render_benchmark PRIVATE m)
endif()
if(BUILD_BENCHMARKS)
    set_target_properties(svga_render_benchmark PROPERTIES EXCLUDE_FROM_ALL OFF)
endif()
