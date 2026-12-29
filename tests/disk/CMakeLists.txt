if(BUILD_TESTING)
    add_executable(hdd_image_tests
        hdd_image_test.cpp
        qcow2_test.cpp
        qcow2_features_test.cpp
        ../../src/disk/hdd_file_io.c
        ../../src/disk/hdd_image.c
        ../../src/disk/qcow2.c
        ../../src/disk/qcow2_bitmap.c
        ../../src/disk/qcow2_meta.c
        ../../src/disk/qcow2_open.c
    )
    target_compile_definitions(hdd_image_tests PRIVATE IS_TEST)
    target_include_directories(hdd_image_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(hdd_image_tests PRIVATE GTest::gtest_main minivhd)

    find_package(ZLIB REQUIRED)
    target_link_libraries(hdd_image_tests PRIVATE ZLIB::ZLIB)
    if(NOT TARGET zstd::zstd)
        list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/src/cdrom/libchdr/cmake")
        find_package(zstd MODULE QUIET)
    endif()
    if(TARGET zstd::zstd)
        target_compile_definitions(hdd_image_tests PRIVATE QCOW2_HAVE_ZSTD)
        target_link_libraries(hdd_image_tests PRIVATE zstd::zstd)
    endif()

    # Interoperability checks against QEMU's own tools run when they exist.
    # They drive the tools through a POSIX shell.
    if(NOT WIN32)
        find_program(QEMU_IMG_EXECUTABLE qemu-img)
        if(QEMU_IMG_EXECUTABLE)
            target_compile_definitions(hdd_image_tests PRIVATE "QEMU_IMG=\"${QEMU_IMG_EXECUTABLE}\"")
        endif()
        find_program(QEMU_IO_EXECUTABLE qemu-io)
        if(QEMU_IO_EXECUTABLE)
            target_compile_definitions(hdd_image_tests PRIVATE "QEMU_IO=\"${QEMU_IO_EXECUTABLE}\"")
        endif()
    endif()

    include(GoogleTest)
    gtest_discover_tests(hdd_image_tests)
endif()

if(BUILD_TESTING)
    add_executable(diskonchip_image_tests diskonchip_image_test.c)
    target_compile_definitions(diskonchip_image_tests PRIVATE _FILE_OFFSET_BITS=64 _LARGEFILE64_SOURCE=1)
    target_include_directories(diskonchip_image_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(diskonchip_image_tests PRIVATE minivhd)
    add_test(NAME diskonchip_image COMMAND diskonchip_image_tests)
endif()
