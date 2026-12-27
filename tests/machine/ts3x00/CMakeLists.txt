add_executable(ts3100_rom_card_tests
    ../ts3100_rom_card_test.c
    ../../../src/mem/rom.c
    ../../../src/mem/sst_flash.c
)
target_include_directories(ts3100_rom_card_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/src/include
    ${PROJECT_SOURCE_DIR}/src/cpu
    ${PROJECT_BINARY_DIR}/src/include
)
add_test(NAME ts3100_rom_card COMMAND ts3100_rom_card_tests)
