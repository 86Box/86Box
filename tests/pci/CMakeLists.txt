if(BUILD_TESTING)
    include(../test_ipo.cmake)

    add_executable(pci_slot_pin_test pci_slot_pin_test.c ${PROJECT_SOURCE_DIR}/src/pci_slot_pin.c)
    target_include_directories(pci_slot_pin_test PRIVATE ${PROJECT_SOURCE_DIR}/src/include)
    add_test(NAME pci_slot_pin_test COMMAND pci_slot_pin_test)

    # The real slot registration of pci.c, across machine changes.
    add_executable(pci_slot_pin_machine_test pci_slot_pin_machine_test.c
        ${PROJECT_SOURCE_DIR}/src/pci.c
        ${PROJECT_SOURCE_DIR}/src/pci_slot_pin.c
        ${PROJECT_SOURCE_DIR}/src/utils/ini.c)
    target_include_directories(pci_slot_pin_machine_test PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include)
    target_compile_features(pci_slot_pin_machine_test PRIVATE c_std_11)
    enable_test_ipo(pci_slot_pin_machine_test)
    add_test(NAME pci_slot_pin_machine_test COMMAND pci_slot_pin_machine_test)
endif()
