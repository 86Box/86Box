cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(pc98_machine_tests C)
    enable_testing()
endif()

# Use the actual machine registrations, avoiding dependencies on every other
# motherboard in the emulator. A changed or missing profile fails configuration.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/../../../src/machine/machine_table.c" table)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../src/machine/machine_table.c")
function(pc98_registration internal_name output)
    string(REGEX MATCH
        "\n    \\{\n(        [^\n]*\n)*        \\.internal_name[ \t]*=[ \t]*\"${internal_name}\",\n(        [^\n]*\n)*    \\},"
        entry "${table}")
    if(NOT entry)
        message(FATAL_ERROR "Cannot find machine registration for ${internal_name}")
    endif()
    set(${output} "${entry}" PARENT_SCOPE)
endfunction()
pc98_registration(pc9801vx vx_profile)
pc98_registration(pc9801bx4 bx4_profile)
pc98_registration(pc9821xe10 xe10_profile)
pc98_registration(pc9821ap2 ap2_profile)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/pc98_profiles.inc"
    "const machine_t machines[] = {\n${vx_profile}\n#ifdef PC98_EXPERIMENTAL\n${bx4_profile}\n${xe10_profile}\n#endif\n${ap2_profile}\n{ .cpu = { .package = CPU_PKG_286, .min_bus = 8000000, .max_bus = 10000000 } }\n};\n")

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/../../../src/include/86box/m_pc98.h" pc98_header)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/../../../src/machine/m_pc98.c" motherboard)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/../../../src/machine/m_pc9801.c" pc98_9801)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/../../../src/machine/m_pc9821.c" pc98_9821)
string(APPEND motherboard "\n${pc98_9801}\n${pc98_9821}\n${pc98_header}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../src/include/86box/m_pc98.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../src/machine/m_pc98.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../src/machine/m_pc9801.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../src/machine/m_pc9821.c")
# Extract only the definitions used by these tests, independently of other
# machines' configuration and motherboard descriptors.
function(pc98_definition declaration output)
    string(FIND "${motherboard}" "${declaration}" entry_start)
    if(entry_start LESS 0)
        message(FATAL_ERROR "Cannot find ${declaration}")
    endif()
    string(SUBSTRING "${motherboard}" ${entry_start} -1 entry)
    string(FIND "${entry}" "\n};" entry_end)
    if(entry_end LESS 0)
        message(FATAL_ERROR "Cannot find end of ${declaration}")
    endif()
    math(EXPR entry_size "${entry_end} + 3")
    string(SUBSTRING "${entry}" 0 ${entry_size} entry)
    set(${output} "${entry}" PARENT_SCOPE)
endfunction()
pc98_definition("static const device_config_t pc9801vx_config[]" vx_config)
pc98_definition("const device_t pc9801vx_device" vx_device)
pc98_definition("static const device_config_t pc9801bx4_config[] = {" bx4_config)
pc98_definition("const device_t pc9801bx4_device" bx4_device)
pc98_definition("const device_t pc9821xe10_device" xe10_device)
pc98_definition("static const device_config_t pc9821ap2_config[] = {" ap2_config)
pc98_definition("const device_t pc9821ap2_device" ap2_device)
string(REGEX MATCH "enum \\{[\n \t]+PC98_FLOPPY_DENSITY_AUTO[^}]+\\};" floppy_density "${motherboard}")
if(NOT floppy_density)
    message(FATAL_ERROR "Cannot find PC-9801VX floppy density values")
endif()
string(REGEX MATCH "enum \\{[\n \t]+PC98_HOST_KEYS_NATIVE[^}]+\\};" host_keyboard_layout "${motherboard}")
if(NOT host_keyboard_layout)
    message(FATAL_ERROR "Cannot find PC-9801VX host keyboard layout values")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/pc98_config.inc"
    "${floppy_density}\n${host_keyboard_layout}\n${vx_config}\n${vx_device}\n${bx4_config}\n${bx4_device}\n${xe10_device}\n${ap2_config}\n${ap2_device}\n")

add_executable(pc98_machine_tests
    ../pc98_machine_test.c
    ../../../src/cpu/cpu.c
    ../../../src/cpu/cpu_table.c
    ../../../src/utils/ini.c
    ../../../src/mem/pc98_rom.c)
target_include_directories(pc98_machine_tests PRIVATE
    ../../../src/include ../../../src/cpu "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_features(pc98_machine_tests PRIVATE c_std_11)
target_compile_definitions(pc98_machine_tests PRIVATE
    "$<$<CONFIG:Release>:RELEASE_BUILD>"
    "$<$<BOOL:${DEV_BRANCH}>:PC98_EXPERIMENTAL>"
    # cpu.c uses the Windows name; plat.h maps it only inside 86Box.
    "$<$<NOT:$<PLATFORM_ID:Windows>>:stricmp=strcasecmp>")
set_property(TARGET pc98_machine_tests PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
target_compile_options(pc98_machine_tests PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    # Windows LTO must optimize away CPU execution entry points for this host
    # adapter. Keep Debug's logging policy and symbols while doing that.
    $<$<AND:$<CONFIG:Debug>,$<C_COMPILER_ID:GNU,Clang,AppleClang>>:-O1>)
target_link_options(pc98_machine_tests PRIVATE
    $<$<AND:$<CONFIG:Debug>,$<C_COMPILER_ID:GNU,Clang,AppleClang>>:-O1>
    $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
    $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>)
add_test(NAME pc98_machine COMMAND pc98_machine_tests)

add_executable(pc98_video_mapping_tests ../pc98_video_mapping_test.c
    ../../../src/cpu/pc98_wait.c
    ../../../src/mem/pc98_rom.c
    ../../../src/mem/pc98_bios_patch.c
    ../../../src/video/vid_cga.c
    ../../../src/video/vid_pc98_core.c ../../../src/video/vid_upd7220.c)
target_include_directories(pc98_video_mapping_tests PRIVATE ../../../src/include)
target_include_directories(pc98_video_mapping_tests PRIVATE ../../../src/cpu)
set_property(TARGET pc98_video_mapping_tests PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
target_compile_options(pc98_video_mapping_tests PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    $<$<AND:$<CONFIG:Debug>,$<C_COMPILER_ID:GNU,Clang,AppleClang>>:-O1>)
target_link_options(pc98_video_mapping_tests PRIVATE
    $<$<AND:$<CONFIG:Debug>,$<C_COMPILER_ID:GNU,Clang,AppleClang>>:-O1>
    $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
    $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>)
target_compile_features(pc98_video_mapping_tests PRIVATE c_std_11)
target_compile_definitions(pc98_video_mapping_tests PRIVATE "$<$<CONFIG:Release>:RELEASE_BUILD>")
add_test(NAME pc98_video_mapping COMMAND pc98_video_mapping_tests)
