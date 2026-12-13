cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(pc98_dma_tests C)
    enable_testing()
endif()
# Exercise both the default DMA implementation and the optional 8237 rewrite.
foreach(target pc98_dma_tests pc98_dma_rewrite_tests)
    add_executable(${target} ../pc98_dma_test.c)
    target_include_directories(${target} PRIVATE ../../../src/include ../../../src/cpu)
    target_compile_features(${target} PRIVATE c_std_11)
    target_compile_definitions(${target} PRIVATE "$<$<CONFIG:Release>:RELEASE_BUILD>")
    set_property(TARGET ${target} PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
    target_compile_options(${target} PRIVATE
        $<$<AND:$<CONFIG:Debug>,$<C_COMPILER_ID:GNU,Clang,AppleClang>>:-O1>
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>)
    target_link_options(${target} PRIVATE
        $<$<AND:$<CONFIG:Debug>,$<C_COMPILER_ID:GNU,Clang,AppleClang>>:-O1>
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>)
endforeach()
target_compile_definitions(pc98_dma_rewrite_tests PRIVATE DMA_FORCE_REWRITE)
add_test(NAME pc98_dma_rewrite COMMAND pc98_dma_rewrite_tests)
add_test(NAME pc98_dma COMMAND pc98_dma_tests)
