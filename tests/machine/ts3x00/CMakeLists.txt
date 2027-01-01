add_executable(ts3100_rom_card_tests
    ../ts3100_rom_card_test.c
    ../../../src/device/diskonchip.c
    ../../../src/device/diskonchip_socket.c
    ../../../src/device/flash_nand.c
    ../../../src/disk/diskonchip_image.c
    ../../../src/disk/hdd_file_io.c
    ../../../src/mem/rom.c
    ../../../src/mem/sst_flash.c
)
target_compile_definitions(ts3100_rom_card_tests PRIVATE _FILE_OFFSET_BITS=64 _LARGEFILE64_SOURCE=1)
target_include_directories(ts3100_rom_card_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/src/include
    ${PROJECT_SOURCE_DIR}/src/cpu
    ${PROJECT_BINARY_DIR}/src/include
)
target_link_libraries(ts3100_rom_card_tests PRIVATE minivhd)
add_test(NAME ts3100_rom_card COMMAND ts3100_rom_card_tests)

add_executable(ts3x00_socket_tests ../ts3x00_socket_test.c)
target_compile_definitions(ts3x00_socket_tests PRIVATE _FILE_OFFSET_BITS=64 _LARGEFILE64_SOURCE=1)
target_include_directories(ts3x00_socket_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/src/include
    ${PROJECT_SOURCE_DIR}/src/cpu
    ${PROJECT_BINARY_DIR}/src/include
)
target_link_libraries(ts3x00_socket_tests PRIVATE minivhd)
add_test(NAME ts3x00_socket COMMAND ts3x00_socket_tests)

# Both have a DiskOnChip with the same file.
set_tests_properties(ts3100_rom_card ts3x00_socket PROPERTIES RESOURCE_LOCK ts3x00_files)
