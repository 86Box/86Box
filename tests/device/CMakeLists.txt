if(BUILD_TESTING AND CMAKE_C_COMPILER_ID STREQUAL "GNU")
    add_executable(usb_hubs_tests usb_hubs_test.c)
    target_include_directories(usb_hubs_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(usb_hubs_tests PRIVATE -O1 -flto -fwhole-program)
    target_link_options(usb_hubs_tests PRIVATE -flto)
    add_test(NAME usb_hubs COMMAND usb_hubs_tests)
endif()

if(BUILD_TESTING)
    add_executable(usb_hub_reset_tests usb_hub_reset_test.c)
    target_include_directories(usb_hub_reset_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME usb_hub_reset COMMAND usb_hub_reset_tests)

    add_executable(port_6x_failsafe_tests port_6x_failsafe_test.c)
    target_include_directories(port_6x_failsafe_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME port_6x_failsafe COMMAND port_6x_failsafe_tests)
endif()

# Relies on the linker leaving out the parts of pit.c it does not call
if(BUILD_TESTING AND NOT WIN32)
    add_executable(pit_tests
        pit_test.c
        ../../src/timer.c
    )
    target_include_directories(pit_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(pit_tests PRIVATE
        $<$<COMPILE_LANG_AND_ID:C,GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(pit_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    if(UNIX)
        target_link_libraries(pit_tests PRIVATE m)
    endif()
    add_test(NAME pit COMMAND pit_tests)
endif()

if(BUILD_TESTING)
    add_subdirectory(pc98)
    add_executable(cartridge_tests
        cartridge_test.cpp
        ../../src/device/cart_media.c
        ../../src/device/cart_mindset.c
        ../../src/device/cart_pcjr.c
    )

    target_include_directories(cartridge_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(cartridge_tests PRIVATE
        $<$<COMPILE_LANG_AND_ID:C,GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
        $<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(cartridge_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<CXX_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    target_link_libraries(cartridge_tests PRIVATE GTest::gtest_main)

    include(GoogleTest)
    gtest_discover_tests(cartridge_tests)
endif()

if(BUILD_TESTING)
    add_executable(serial_backend_tests
        serial_backend_test.cpp
        ../../src/device/serial_backend.c
    )
    target_include_directories(serial_backend_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(serial_backend_tests PRIVATE GTest::gtest_main)
    include(GoogleTest)
    gtest_discover_tests(serial_backend_tests)
endif()

if(BUILD_TESTING)
    add_executable(mouse_microtouch_tests
        mouse_microtouch_test.cpp
        ../../src/device/mouse_microtouch_touchscreen.c
        ../../src/device/serial_backend.c
        ../../src/device/serial_host.c
        ../../src/utils/fifo8.c
    )
    target_compile_definitions(mouse_microtouch_tests PRIVATE IS_TEST)
    target_include_directories(mouse_microtouch_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(mouse_microtouch_tests PRIVATE GTest::gtest_main)

    include(GoogleTest)
    gtest_discover_tests(mouse_microtouch_tests)
endif()

if(BUILD_TESTING)
    add_executable(kbc_vectra_tests kbc_vectra_test.cpp)
    target_link_libraries(kbc_vectra_tests PRIVATE GTest::gtest_main)
    include(GoogleTest)
    gtest_discover_tests(kbc_vectra_tests)
endif()

if(BUILD_TESTING)
    add_executable(isamem_sixpak286_tests isamem_sixpak286_test.c)
    target_include_directories(isamem_sixpak286_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME isamem_sixpak286 COMMAND isamem_sixpak286_tests)
endif()

if(BUILD_TESTING)
    add_executable(isamem_everex_tests
        isamem_everex_test.c
        ../../src/mem/nmc93cxx.c
    )
    target_include_directories(isamem_everex_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME isamem_everex COMMAND isamem_everex_tests)
endif()

if(BUILD_TESTING)
    add_executable(isamem_iab_tests isamem_iab_test.c)
    add_test(NAME isamem_iab COMMAND isamem_iab_tests)
    add_executable(isamem_iab_glue_tests isamem_iab_glue_test.c)
    target_include_directories(isamem_iab_glue_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME isamem_iab_glue COMMAND isamem_iab_glue_tests)
endif()

if(BUILD_TESTING)
    add_executable(isamem_ec1834_tests isamem_ec1834_test.c)
    target_include_directories(isamem_ec1834_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME isamem_ec1834 COMMAND isamem_ec1834_tests)
endif()

if(BUILD_TESTING)
    add_executable(kbc_ec1834_tests
        kbc_ec1834_test.c
        ../../src/ppi.c
    )
    target_include_directories(kbc_ec1834_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME kbc_ec1834 COMMAND kbc_ec1834_tests)
endif()

if(BUILD_TESTING)
    add_executable(serial_board_ask_tests
        serial_board_ask_test.c
        ../../src/device/serial_z80sio.c
        ../../src/ppi.c
    )
    target_include_directories(serial_board_ask_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME serial_board_ask COMMAND serial_board_ask_tests)
endif()

if(BUILD_TESTING)
    add_executable(serial_board_mca_tests
        serial_board_mca_test.c
    )
    target_include_directories(serial_board_mca_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME serial_board_mca COMMAND serial_board_mca_tests)
endif()

if(BUILD_TESTING)
    add_executable(ibm_pc700_power_tests
        ibm_pc700_power_test.cpp
        ../../src/device/ibm_pc700_power.c
    )

    target_include_directories(ibm_pc700_power_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(ibm_pc700_power_tests PRIVATE GTest::gtest_main)

    include(GoogleTest)
    gtest_discover_tests(ibm_pc700_power_tests)
endif()

if(BUILD_TESTING)
    add_executable(nand_tests nand_test.c)
    target_compile_definitions(nand_tests PRIVATE _FILE_OFFSET_BITS=64 _LARGEFILE64_SOURCE=1)
    target_include_directories(nand_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(nand_tests PRIVATE minivhd)
    add_test(NAME nand COMMAND nand_tests)
endif()

if(BUILD_TESTING)
    foreach(DOC_TEST diskonchip isarom)
        add_executable(${DOC_TEST}_tests ${DOC_TEST}_test.c)
        target_compile_definitions(${DOC_TEST}_tests PRIVATE _FILE_OFFSET_BITS=64 _LARGEFILE64_SOURCE=1)
        target_include_directories(${DOC_TEST}_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu
            ${PROJECT_BINARY_DIR}/src/include
        )
        target_link_libraries(${DOC_TEST}_tests PRIVATE minivhd)
        add_test(NAME ${DOC_TEST} COMMAND ${DOC_TEST}_tests)
    endforeach()
endif()

add_subdirectory(modem)

if(BUILD_TESTING)
    add_executable(virtio_tests
        virtio_test.c
    )

    target_include_directories(virtio_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )

    add_test(NAME virtio COMMAND virtio_tests)
endif()

if(BUILD_TESTING)
    add_executable(firewire_tests
        firewire_test.c
        ../../src/firewire.c
        ../../src/firewire_card.c
        ../../src/firewire_sbp2.c
        ../../src/firewire_kd.c
    )

    target_include_directories(firewire_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )

    add_test(NAME firewire COMMAND firewire_tests)
endif()
