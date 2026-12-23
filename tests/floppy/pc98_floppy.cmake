include("${CMAKE_CURRENT_LIST_DIR}/../test_ipo.cmake")

function(add_pc98_floppy_test name source)
    set(target ${name}_tests)
    add_executable(${target} ../${source}
        ../../../src/floppy/fdd_img.c
        ../../../src/floppy/fdd_86f.c
        ../../../src/utils/fifo.c
        ../../../src/utils/crc.c
        ../../../src/ppi.c
        ../../../src/device/serial_i8251.c
        ../../../src/device/mouse_logibus.c
        ${ARGN})
    if(NOT DEFINED PC98_BOARD_SOURCE)
        target_sources(${target} PRIVATE
            ../../../src/device/pc98_board.c
            ../../../src/device/pc98_bx4_xe10.c
            ../../../src/device/pc98_dma.c
            ../../../src/device/pc98_ppi.c
            ../../../src/device/pc98_rtc.c
            ../../../src/device/pc98_serial.c
            ../../../src/device/pc98_timer.c)
    endif()
    target_include_directories(${target} PRIVATE
        ../../../src/include ../../../src/cpu
        ${PROJECT_BINARY_DIR}/src/include ${CMAKE_CURRENT_BINARY_DIR}/include)
    target_compile_features(${target} PRIVATE c_std_11)
    if(NOT WIN32)
        target_link_libraries(${target} PRIVATE m)
    endif()
    enable_test_ipo(${target})
    target_compile_definitions(${target} PRIVATE DISABLE_FDD_AUDIO
        "$<$<CONFIG:Release>:RELEASE_BUILD>")
    foreach(override PC98_FDC_SOURCE PC98_FDD_SOURCE PC98_BOARD_SOURCE)
        if(DEFINED ${override})
            target_compile_definitions(${target} PRIVATE ${override}="${${override}}")
        endif()
    endforeach()
    add_test(NAME ${name} COMMAND ${target})
endfunction()
