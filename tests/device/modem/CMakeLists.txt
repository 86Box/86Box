if(BUILD_TESTING)
    find_package(ZLIB REQUIRED)
    include(GoogleTest)

    set(modem_test_includes
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )

    function(add_modem_test target test_source)
        add_executable(${target} ${test_source} ${ARGN})
        target_include_directories(${target} PRIVATE ${modem_test_includes})
        target_link_libraries(${target} PRIVATE GTest::gtest_main)
        gtest_discover_tests(${target})
    endfunction()

    add_library(modem_test_crypto OBJECT
        ../../../src/device/modem/modem_crypto.c
    )
    target_include_directories(modem_test_crypto PRIVATE ${modem_test_includes})

    add_library(modem_test_smb OBJECT
        ../../../src/network/services/net_smb.c
        ../../../src/network/services/net_smb_fs.c
        ../../../src/network/services/net_smb_rap.c
    )
    target_include_directories(modem_test_smb PRIVATE ${modem_test_includes})

    add_library(modem_test_ppp OBJECT
        ../../../src/device/modem/modem_ppp.c
        ../../../src/device/modem/modem_pap.c
        ../../../src/device/modem/modem_chap.c
        ../../../src/device/modem/modem_ccp.c
        ../../../src/device/modem/modem_ccp_codec.c
        ../../../src/device/modem/modem_eap.c
        ../../../src/device/modem/modem_ipcp.c
        ../../../src/device/modem/modem_ipv6cp.c
        ../../../src/device/modem/modem_nbfcp.c
        ../../../src/device/modem/modem_ipxcp.c
        ../../../src/device/modem/modem_lapb.c
        ../../../src/device/modem/modem_cslip.c
        ../../../src/device/modem/modem_mppe.c
        ../../../src/device/modem/modem_mppp.c
    )
    target_include_directories(modem_test_ppp PRIVATE ${modem_test_includes})
    target_link_libraries(modem_test_ppp PUBLIC ZLIB::ZLIB)
    if(WIN32)
        target_link_libraries(modem_test_ppp INTERFACE bcrypt)
    endif()

    add_modem_test(modem_crypto_tests modem_crypto_test.cpp)
    target_link_libraries(modem_crypto_tests PRIVATE modem_test_crypto)

    add_modem_test(modem_profile_tests modem_profile_test.cpp
        ../../../src/device/modem/modem_profile.c
    )
    add_modem_test(modem_pnp_tests modem_pnp_test.cpp
        ../../../src/device/modem/modem_pnp.c
    )
    add_modem_test(modem_flow_tests modem_flow_test.cpp
        ../../../src/device/modem/modem_flow.c
    )
    add_modem_test(modem_eap_tests modem_eap_test.cpp
        ../../../src/device/modem/modem_eap.c
    )
    target_link_libraries(modem_eap_tests PRIVATE modem_test_crypto)

    add_modem_test(modem_ppp_tests modem_ppp_test.cpp)
    target_link_libraries(modem_ppp_tests PRIVATE modem_test_ppp modem_test_crypto)

    add_modem_test(modem_ras_tests modem_ras_test.cpp
        ../../../src/device/modem/modem_ras.c
    )
    target_link_libraries(modem_ras_tests PRIVATE modem_test_crypto)

    add_modem_test(modem_mppp_tests modem_mppp_test.cpp
        ../../../src/device/modem/modem_mppp.c
    )
    add_modem_test(modem_pap_tests modem_pap_test.cpp
        ../../../src/device/modem/modem_pap.c
    )
    target_link_libraries(modem_pap_tests PRIVATE modem_test_crypto)

    add_modem_test(modem_chap_tests modem_chap_test.cpp
        ../../../src/device/modem/modem_chap.c
        ../../../src/device/modem/modem_mppe.c
    )
    target_link_libraries(modem_chap_tests PRIVATE modem_test_crypto)

    add_modem_test(modem_mppe_tests modem_mppe_test.cpp
        ../../../src/device/modem/modem_mppe.c
    )
    target_link_libraries(modem_mppe_tests PRIVATE modem_test_crypto)

    add_modem_test(modem_ccp_tests modem_ccp_test.cpp
        ../../../src/device/modem/modem_ccp.c
        ../../../src/device/modem/modem_ccp_codec.c
        ../../../src/device/modem/modem_mppe.c
    )
    target_link_libraries(modem_ccp_tests PRIVATE modem_test_crypto ZLIB::ZLIB)

    add_modem_test(modem_ipcp_tests modem_ipcp_test.cpp
        ../../../src/device/modem/modem_ipcp.c
    )
    add_modem_test(modem_nbns_tests modem_nbns_test.cpp
        ../../../src/network/services/net_nbns.c
    )

    add_modem_test(modem_nbf_tests modem_nbf_test.cpp
        ../../../src/network/services/net_nbf.c
        ../../../src/device/modem/modem_ras.c
        ../../../src/network/services/net_browser.c
    )
    target_link_libraries(modem_nbf_tests PRIVATE modem_test_smb modem_test_crypto)

    add_modem_test(modem_ipx_tests modem_ipx_test.cpp
        ../../../src/network/services/net_ipx.c
        ../../../src/network/services/net_browser.c
    )
    target_link_libraries(modem_ipx_tests PRIVATE modem_test_smb modem_test_crypto)

    add_modem_test(modem_pptp_tests modem_pptp_test.cpp
        ../../../src/device/modem/modem_pptp.c
        ../../../src/device/modem/modem_ras.c
        ../../../src/network/services/net_vserver.c
        ../../../src/network/services/net_nbns.c
        ../../../src/network/services/net_nbf.c
        ../../../src/network/services/net_ipx.c
        ../../../src/network/services/net_browser.c
    )
    target_link_libraries(modem_pptp_tests PRIVATE modem_test_ppp modem_test_smb modem_test_crypto)

    add_modem_test(modem_vserver_eth_tests modem_vserver_eth_test.cpp
        ../../../src/device/modem/modem_ras.c
        ../../../src/network/services/net_vserver_eth.c
        ../../../src/network/services/net_ipx.c
        ../../../src/network/services/net_vserver.c
        ../../../src/network/services/net_nbns.c
        ../../../src/network/services/net_nbf.c
        ../../../src/network/services/net_browser.c
    )
    target_link_libraries(modem_vserver_eth_tests PRIVATE modem_test_smb modem_test_crypto)

    add_modem_test(modem_smb_tests modem_smb_test.cpp)
    target_link_libraries(modem_smb_tests PRIVATE modem_test_smb modem_test_crypto)

    add_modem_test(modem_vserver_tests modem_vserver_test.cpp
        ../../../src/network/services/net_vserver.c
        ../../../src/network/services/net_nbns.c
        ../../../src/network/services/net_browser.c
    )
    target_link_libraries(modem_vserver_tests PRIVATE modem_test_smb modem_test_crypto)

    # Build the file service sources with their FTP definition.
    add_modem_test(modem_file_services_tests modem_file_services_test.cpp
        ../../../src/network/services/net_vserver.c
        ../../../src/network/services/net_nbns.c
        ../../../src/network/services/net_browser.c
        ../../../src/network/services/net_smb.c
        ../../../src/network/services/net_smb_fs.c
        ../../../src/network/services/net_smb_rap.c
        ../../../src/network/services/net_ftp.c
        ../../../src/device/modem/modem_crypto.c
    )
    target_compile_definitions(modem_file_services_tests PRIVATE ENABLE_VSERVER_FTP)

    add_modem_test(modem_cslip_tests modem_cslip_test.cpp
        ../../../src/device/modem/modem_cslip.c
    )
    add_modem_test(modem_slip_tests modem_slip_test.cpp
        ../../../src/device/modem/modem_slip.c
    )
    add_modem_test(modem_slip_auth_tests modem_slip_auth_test.cpp
        ../../../src/device/modem/modem_slip_auth.c
    )
    target_link_libraries(modem_slip_auth_tests PRIVATE modem_test_crypto)

    add_executable(modem_softmodem_tests modem_softmodem_test.c
        ../../../src/device/modem/modem_slip.c
        ../../../src/device/modem/modem_cslip.c
        ../../../src/utils/fifo8.c
    )
    target_include_directories(modem_softmodem_tests PRIVATE ${modem_test_includes})
    if(NOT MSVC)
        target_link_libraries(modem_softmodem_tests PRIVATE m)
    endif()
    if(WIN32)
        target_link_libraries(modem_softmodem_tests PRIVATE ws2_32)
    endif()
    add_test(NAME modem_softmodem_tests COMMAND modem_softmodem_tests)

    add_modem_test(modem_voice_tests modem_voice_test.cpp
        ../../../src/device/modem/modem_voice.c
    )
    if(NOT MSVC)
        target_link_libraries(modem_voice_tests PRIVATE m)
    endif()

    add_modem_test(courier_tests courier_test.cpp
        ../../../src/char/courier/c5x_core.cpp
        ../../../src/char/courier/courier.cpp
        ../../../src/char/courier/settings.cpp
    )
    if(NOT WIN32)
        find_package(Threads REQUIRED)
        add_modem_test(char_courier_sip_tests char_courier_sip_test.cpp
            ../../../src/char/char_courier_sip.cpp
        )
        target_link_libraries(char_courier_sip_tests PRIVATE modem_test_crypto Threads::Threads)
    endif()

    # LTO and section GC discard unrelated emulator code from the included modem.
    if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
        foreach(config IN ITEMS normal advanced)
            set(target char_modem_tests)
            if(config STREQUAL "advanced")
                string(APPEND target "_advanced")
            endif()
            add_executable(${target} char_modem_test.c
                ../../../src/utils/fifo8.c
                ../../../src/device/modem/modem_pnp.c
                ../../../src/device/modem/modem_profile.c
                ../../../src/device/modem/modem_flow.c
            )
            target_include_directories(${target} PRIVATE ${modem_test_includes})
            target_compile_definitions(${target} PRIVATE ENABLE_MODEM_LOG ENABLE_MODEM_RAW_CAPTURE)
            if(config STREQUAL "advanced")
                target_compile_definitions(${target} PRIVATE ENABLE_MODEM_ADVANCED_CONFIG)
            endif()
            target_compile_options(${target} PRIVATE -O1 -flto -ffunction-sections -fdata-sections)
            target_link_options(${target} PRIVATE
                -flto
                $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
                $<$<NOT:$<PLATFORM_ID:Darwin>>:-Wl,--gc-sections>
            )
            add_test(NAME ${target} COMMAND ${target})
        endforeach()
    endif()

    foreach(ring_count IN ITEMS default 0)
        set(target modem_sound_tests_${ring_count})
        add_executable(${target} modem_sound_test.cpp
            ../../../src/device/modem/modem_sound.c
        )
        target_include_directories(${target} PRIVATE ${modem_test_includes})
        target_link_libraries(${target} PRIVATE GTest::gtest_main)
        if(NOT ring_count STREQUAL "default")
            target_compile_definitions(${target} PRIVATE MODEM_SOUND_RING_COUNT=${ring_count})
        endif()
        if(NOT MSVC)
            target_link_libraries(${target} PRIVATE m)
        endif()
        gtest_discover_tests(${target} TEST_PREFIX "${ring_count}.")
    endforeach()
endif()
