# The PC Card controller against fake cards, I/O space, memory map,
# PIC and timer; and the emulated cards' CIS.  No test framework; each test
# returns non-zero on failure.
if(BUILD_TESTING)
    add_executable(pcmcia_pcic_tests
        pcic_test.c
        ../../src/pcmcia/pcic_pd6722.c
        ../../src/pcmcia/pcic_exca.c
    )
    target_include_directories(pcmcia_pcic_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Pcmcia.pcic COMMAND pcmcia_pcic_tests)

    # The CL-PD6729 on PCI: configuration space and BAR, its additions to
    # the register set, and its interrupt pins on ISA IRQs or on INTA#.
    add_executable(pcmcia_pd6729_tests
        pd6729_test.c
        ../../src/pcmcia/pcic_pd6729.c
        ../../src/pcmcia/pcic_exca.c
    )
    target_include_directories(pcmcia_pd6729_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Pcmcia.pd6729 COMMAND pcmcia_pd6729_tests)

    # The TI PCI1131: two PCI functions, socket registers, legacy ports.
    add_executable(pcmcia_pci1131_tests
        pci1131_test.c
        ../../src/pcmcia/pcic_pci1131.c
        ../../src/pcmcia/pcic_exca.c
    )
    target_include_directories(pcmcia_pci1131_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Pcmcia.pci1131 COMMAND pcmcia_pci1131_tests)

    # The cards' CIS: parsed by Linux cistpl.c's rules, Windows 9x IDs.
    add_executable(pcmcia_cis_tests
        cis_test.c
        ../../src/pcmcia/pccard_cis.c
    )
    target_include_directories(pcmcia_cis_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Pcmcia.cis COMMAND pcmcia_cis_tests)

    # Multi-function cards: the MFC CIS walked by cistpl.c's rules, the
    # functions' configuration registers, I/O routing and the shared IREQ.
    add_executable(pcmcia_mfc_tests
        mfc_test.c
        ../../src/pcmcia/pccard_mfc.c
        ../../src/pcmcia/pccard_cis.c
    )
    target_include_directories(pcmcia_mfc_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Pcmcia.mfc COMMAND pcmcia_mfc_tests)

    # The slots' hot plugging: cards put in, taken out, swapped, and put in
    # again with new settings (the PCMCIA settings' soft changes).
    add_executable(pcmcia_slots_tests
        slots_test.c
        ../../src/pcmcia/pcmcia.c
    )
    target_include_directories(pcmcia_slots_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Pcmcia.slots COMMAND pcmcia_slots_tests)

    # The Belkin F5U022 CardBus USB card on the OHCI core: configuration
    # space, the registers through the bridge's windows, CINT#, CRST#, and
    # the card out and back in with a device on its port.
    add_executable(pcmcia_f5u022_tests
        f5u022_test.c
        ../../src/usb_card.c
        ../../src/usb.c
        ../../src/usb_dev.c
    )
    target_include_directories(pcmcia_f5u022_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(pcmcia_f5u022_tests PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(pcmcia_f5u022_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    target_link_libraries(pcmcia_f5u022_tests PRIVATE m)
    add_test(NAME Pcmcia.f5u022 COMMAND pcmcia_f5u022_tests)

    add_executable(pcmcia_cf_tests
        cf_test.c
        cf_ide_stubs.c
        ../../src/disk/hdc_ide.c
        ../../src/disk/hdd_file_io.c
        ../../src/pcmcia/pccard_cf.c
        ../../src/pcmcia/pccard_cis.c
    )
    target_include_directories(pcmcia_cf_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT WIN32)
        target_compile_definitions(pcmcia_cf_tests PRIVATE _FILE_OFFSET_BITS=64 _LARGEFILE_SOURCE=1 _LARGEFILE64_SOURCE=1)
    endif()
    target_compile_options(pcmcia_cf_tests PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(pcmcia_cf_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    target_link_libraries(pcmcia_cf_tests PRIVATE minivhd)
    add_test(NAME Pcmcia.cf COMMAND pcmcia_cf_tests)
endif()
