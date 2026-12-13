cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(pc98_mouse_tests C)
    enable_testing()
    set(EMU_BUILD_NUM 0)
    configure_file(../../../src/include/86box/version.h.in
        ${CMAKE_CURRENT_BINARY_DIR}/include/86box/version.h)
endif()
add_executable(pc98_mouse_tests ../pc98_mouse_test.c
    ../../../src/device/mouse_logibus.c ../../../src/ppi.c
    ../../../src/device/serial_i8251.c ../../../src/device/serial_host.c
    ../../../src/device/serial_backend.c
    ../../../src/device/lpt.c ../../../src/utils/fifo.c)
target_include_directories(pc98_mouse_tests PRIVATE ../../../src/include ../../../src/cpu
    ${CMAKE_CURRENT_BINARY_DIR}/include ${PROJECT_BINARY_DIR}/src/include)
target_compile_features(pc98_mouse_tests PRIVATE c_std_11)
set_property(TARGET pc98_mouse_tests PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
target_compile_definitions(pc98_mouse_tests PRIVATE "$<$<CONFIG:Release>:RELEASE_BUILD>")
target_compile_options(pc98_mouse_tests PRIVATE
    $<$<AND:$<CONFIG:Debug>,$<C_COMPILER_ID:GNU,Clang,AppleClang>>:-O1>
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>)
target_link_options(pc98_mouse_tests PRIVATE
    $<$<AND:$<CONFIG:Debug>,$<C_COMPILER_ID:GNU,Clang,AppleClang>>:-O1>
    $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
    $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>)
add_test(NAME pc98_mouse COMMAND pc98_mouse_tests)
