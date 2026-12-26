if(BUILD_TESTING)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(MCN_SNDFILE REQUIRED IMPORTED_TARGET sndfile)
    find_package(ZLIB REQUIRED)
    find_package(Iconv REQUIRED)
    add_executable(cdrom_mcn_tests
        cdrom_mcn_test.cpp
        cdrom_image_toc_test.cpp
        cdrom_image_nrg_test.cpp
        ../../src/cdrom/cdrom.c
        ../../src/cdrom/cdrom_table.c
        ../../src/cdrom/cdrom_image.c
        ../../src/utils/crc.c
        ../../src/utils/crc32.c
        ../../src/utils/fs_name.c
        ../../src/utils/mdsx_dll.c
    )
    target_compile_definitions(cdrom_mcn_tests PRIVATE IS_TEST)
    target_include_directories(cdrom_mcn_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include ${PROJECT_BINARY_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu)
    target_compile_definitions(cdrom_mcn_tests PRIVATE
        $<$<PLATFORM_ID:Linux>:_LARGEFILE64_SOURCE>)
    target_compile_options(cdrom_mcn_tests PRIVATE
        $<$<C_COMPILER_ID:MSVC>:/Gy;/Gw>
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>)
    target_link_options(cdrom_mcn_tests PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/OPT:REF>
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<CXX_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>)
    target_link_libraries(cdrom_mcn_tests PRIVATE
        GTest::gtest_main PkgConfig::MCN_SNDFILE ZLIB::ZLIB Iconv::Iconv ${CMAKE_DL_LIBS})
    if(APPLE)
        target_link_libraries(cdrom_mcn_tests PRIVATE "-framework CoreFoundation")
    endif()
    include(GoogleTest)
    gtest_discover_tests(cdrom_mcn_tests)

    add_executable(cdrom_media_tests
        cdrom_media_test.cpp
        ../../src/cdrom/cdrom.c
        ../../src/cdrom/cdrom_table.c
        ../../src/scsi/scsi_cdrom.c
        ../../src/scsi/scsi_pd.c
        ../../src/utils/crc.c
        ../../src/utils/crc32.c
    )
    target_compile_definitions(cdrom_media_tests PRIVATE IS_TEST)
    target_include_directories(cdrom_media_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include ${PROJECT_BINARY_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu)
    target_compile_definitions(cdrom_media_tests PRIVATE
        $<$<PLATFORM_ID:Linux>:_LARGEFILE64_SOURCE>)
    target_compile_options(cdrom_media_tests PRIVATE
        $<$<C_COMPILER_ID:MSVC>:/Gy;/Gw>
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>)
    target_link_options(cdrom_media_tests PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/OPT:REF>
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<CXX_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>)
    target_link_libraries(cdrom_media_tests PRIVATE GTest::gtest_main)
    gtest_discover_tests(cdrom_media_tests)

    add_executable(cdrom_ioctl_toc_tests
        cdrom_ioctl_toc_test.cpp
        ../../src/plat/cdrom_ioctl_toc.c
    )
    target_include_directories(cdrom_ioctl_toc_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include ${PROJECT_BINARY_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu)
    target_link_libraries(cdrom_ioctl_toc_tests PRIVATE GTest::gtest_main)
    gtest_discover_tests(cdrom_ioctl_toc_tests)

    if(UNIX)
        find_package(Threads REQUIRED)
        add_executable(cdrom_ioctl_scsi_tests
            cdrom_ioctl_scsi_test.cpp
            ../../src/cdrom/cdrom.c
            ../../src/cdrom/cdrom_table.c
            ../../src/plat/cdrom_ioctl_scsi.c
            ../../src/plat/cdrom_ioctl_toc.c
            ../../src/utils/crc.c
            ../../src/utils/crc32.c
        )
        target_compile_definitions(cdrom_ioctl_scsi_tests PRIVATE IS_TEST
            $<$<PLATFORM_ID:Linux>:_LARGEFILE64_SOURCE>)
        target_include_directories(cdrom_ioctl_scsi_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include ${PROJECT_BINARY_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu)
        target_compile_options(cdrom_ioctl_scsi_tests PRIVATE -ffunction-sections -fdata-sections)
        target_link_options(cdrom_ioctl_scsi_tests PRIVATE
            $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
            $<$<NOT:$<PLATFORM_ID:Darwin>>:-Wl,--gc-sections>)
        target_link_libraries(cdrom_ioctl_scsi_tests PRIVATE GTest::gtest_main Threads::Threads)
        gtest_discover_tests(cdrom_ioctl_scsi_tests)
    endif()

    # Skipped at run time unless libaaruformat.so can be loaded.
    if(UNIX)
        add_executable(cdrom_burn_tests
            cdrom_burn_test.cpp
            cdrom_burn_drive_test.cpp
            ../../src/cdrom/cdrom.c
            ../../src/cdrom/cdrom_table.c
            ../../src/scsi/scsi_cdrom.c
            ../../src/scsi/scsi_pd.c
            ../../src/cdrom/cdrom_aaru.c
            ../../src/cdrom/cdrom_image_writable.c
            ../../src/utils/crc.c
            ../../src/utils/crc32.c
        )
        target_include_directories(cdrom_burn_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include ${PROJECT_BINARY_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu)
        target_compile_definitions(cdrom_burn_tests PRIVATE
            $<$<PLATFORM_ID:Linux>:_LARGEFILE64_SOURCE>)
        target_compile_options(cdrom_burn_tests PRIVATE -ffunction-sections -fdata-sections)
        target_link_options(cdrom_burn_tests PRIVATE
            $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
            $<$<NOT:$<PLATFORM_ID:Darwin>>:-Wl,--gc-sections>)
        target_link_libraries(cdrom_burn_tests PRIVATE GTest::gtest_main ${CMAKE_DL_LIBS})
        include(GoogleTest)
        gtest_discover_tests(cdrom_burn_tests)
    endif()

    add_executable(sony_cdrom_tests cdrom_sony_test.cpp ../../src/cdrom/cdrom_sony.c)
    target_include_directories(sony_cdrom_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/include ${PROJECT_BINARY_DIR}/src/include)
    target_link_libraries(sony_cdrom_tests PRIVATE GTest::gtest_main)
    include(GoogleTest)
    gtest_discover_tests(sony_cdrom_tests)

    add_executable(cm100_core_tests
        cm100_core_test.c
        ../../src/cdrom/cm100.c
        ../../src/cdrom/cm100_protocol.c
        ../../src/cdrom/cm100_datapath.c
    )
    target_include_directories(cm100_core_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/include)
    add_test(NAME CM100.Core COMMAND cm100_core_tests)

    add_executable(cm153_uart_tests
        cm153_uart_test.c
        ../../src/cdrom/cm153_uart.c
        ../../src/cdrom/cm100.c
        ../../src/cdrom/cm100_protocol.c
        ../../src/cdrom/cm100_datapath.c
    )
    target_include_directories(cm153_uart_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cdrom
    )
    add_test(NAME CM153.UART COMMAND cm153_uart_tests)

    add_executable(philips_cdrom_tests cdrom_philips_test.cpp ../../src/cdrom/cdrom_philips.c)
    target_include_directories(philips_cdrom_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/include ${PROJECT_BINARY_DIR}/src/include)
    target_link_libraries(philips_cdrom_tests PRIVATE GTest::gtest_main)
    include(GoogleTest)
    gtest_discover_tests(philips_cdrom_tests)

    add_executable(hitachi_cdrom_tests
        cdrom_hitachi_test.cpp
        ../../src/cdrom/cdrom_hitachi.c
    )
    target_include_directories(hitachi_cdrom_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(hitachi_cdrom_tests PRIVATE GTest::gtest_main)
    include(GoogleTest)
    gtest_discover_tests(hitachi_cdrom_tests)

    add_executable(mke_cdrom_tests
        cdrom_mke_test.cpp
        ../../src/cdrom/cdrom_mke.c
        ../../src/cdrom/cdrom_table.c
        ../../src/utils/fifo8.c
    )
    target_include_directories(mke_cdrom_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(mke_cdrom_tests PRIVATE GTest::gtest_main)
    include(GoogleTest)
    gtest_discover_tests(mke_cdrom_tests)

    add_executable(mitsumi_cdrom_tests
        cdrom_mitsumi_test.cpp
        ../../src/cdrom/cdrom_table.c
    )
    target_compile_definitions(mitsumi_cdrom_tests PRIVATE IS_TEST)
    target_include_directories(mitsumi_cdrom_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include ${PROJECT_BINARY_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu)
    target_compile_definitions(mitsumi_cdrom_tests PRIVATE
            $<$<PLATFORM_ID:Linux>:_LARGEFILE64_SOURCE>)
    target_compile_options(mitsumi_cdrom_tests PRIVATE
            $<$<C_COMPILER_ID:MSVC>:/Gy;/Gw>
            $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>)
    target_link_options(mitsumi_cdrom_tests PRIVATE
            $<$<CXX_COMPILER_ID:MSVC>:/OPT:REF>
            $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
            $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<CXX_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>)
    target_link_libraries(mitsumi_cdrom_tests PRIVATE
            GTest::gtest_main PkgConfig::MCN_SNDFILE ZLIB::ZLIB)

    include(GoogleTest)
    gtest_discover_tests(mitsumi_cdrom_tests)
endif()

if(BUILD_BENCHMARKS)
    add_executable(mitsumi_cdrom_benchmarks
        cdrom_mitsumi_benchmark.cpp
        ../../src/cdrom/cdrom_table.c
    )
    target_include_directories(mitsumi_cdrom_benchmarks PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(mitsumi_cdrom_benchmarks PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(mitsumi_cdrom_benchmarks PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<CXX_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    target_link_libraries(mitsumi_cdrom_benchmarks PRIVATE benchmark::benchmark_main)
endif()
