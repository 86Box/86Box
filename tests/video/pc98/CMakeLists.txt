cmake_minimum_required(VERSION 3.16)
# Also usable standalone, without Qt or GoogleTest:
# cmake -S tests/video/pc98 -B build/pc98-tests
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(pc98_graphics_tests C)
    enable_testing()
endif()
add_executable(pc98_graphics_tests
    ../pc98_graphics_test.c
    ../../../src/video/vid_pc98_core.c
    ../../../src/video/vid_pc98_cg.c
    ../../../src/video/vid_egc.c
    ../../../src/video/vid_pegc.c
    ../../../src/video/vid_upd7220.c
)
target_include_directories(pc98_graphics_tests PRIVATE ../../../src/include)
target_compile_features(pc98_graphics_tests PRIVATE c_std_11)
add_test(NAME pc98_graphics COMMAND pc98_graphics_tests)

# The MELCO and I-O DATA C-bus GD54xx boards, with vid_cl54xx.c included
# into the test and everything around it stubbed.
add_executable(pc98_wab_cirrus_tests
    ../pc98_wab_cirrus_test.c
    ../../../src/video/vid_pc98_wab.c
)
target_include_directories(pc98_wab_cirrus_tests PRIVATE ../../../src/include ../../../src/cpu)
target_compile_features(pc98_wab_cirrus_tests PRIVATE c_std_11)
target_compile_options(pc98_wab_cirrus_tests PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
)
target_link_options(pc98_wab_cirrus_tests PRIVATE
    $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
    $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
)
if(NOT MSVC)
    target_link_libraries(pc98_wab_cirrus_tests PRIVATE m)
endif()
add_test(NAME pc98_wab_cirrus COMMAND pc98_wab_cirrus_tests)

# The I-O DATA GA-1280A, with vid_ga1280a.c included into the test.
add_executable(pc98_ga1280a_tests ../pc98_ga1280a_test.c)
target_include_directories(pc98_ga1280a_tests PRIVATE ../../../src/include ../../../src/cpu)
target_compile_features(pc98_ga1280a_tests PRIVATE c_std_11)
add_test(NAME pc98_ga1280a COMMAND pc98_ga1280a_tests)
