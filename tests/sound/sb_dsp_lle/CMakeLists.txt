cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(sb_dsp_lle_tests C)
    enable_testing()
endif()

get_filename_component(SB_DSP_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
add_library(sb_dsp_mcu_test_core STATIC
    "${SB_DSP_ROOT}/src/sound/mcs51/mcs51.c"
    "${SB_DSP_ROOT}/src/sound/ct1351.c"
    "${SB_DSP_ROOT}/src/sound/ct1748.c"
    "${SB_DSP_ROOT}/src/sound/ct1741.c")
target_include_directories(sb_dsp_mcu_test_core PUBLIC "${SB_DSP_ROOT}/src/sound")
target_compile_features(sb_dsp_mcu_test_core PUBLIC c_std_11)

# ctypes tests load the measured CSP diagnostic subset from this shared library.

add_library(ct1748_diag_core SHARED
    "${SB_DSP_ROOT}/src/sound/ct1748_alu.c"
    "${SB_DSP_ROOT}/src/sound/ct1748_exec.c")
target_include_directories(ct1748_diag_core PUBLIC "${SB_DSP_ROOT}/src/sound")
target_compile_features(ct1748_diag_core PUBLIC c_std_11)
set_target_properties(ct1748_diag_core PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)

add_executable(mcs51_core_tests "${SB_DSP_ROOT}/tools/test_mcs51.c")
target_link_libraries(mcs51_core_tests PRIVATE sb_dsp_mcu_test_core)
add_test(NAME mcs51_core COMMAND mcs51_core_tests)

add_executable(ct1748_tests ct1748_test.c)
target_sources(ct1748_tests PRIVATE
    "${SB_DSP_ROOT}/src/sound/ct1748_alu.c"
    "${SB_DSP_ROOT}/src/sound/ct1748_exec.c")
target_link_libraries(ct1748_tests PRIVATE sb_dsp_mcu_test_core)
add_test(NAME ct1748_memory COMMAND ct1748_tests)

add_executable(ct1748_allocation_tests ct1748_allocation_test.c
    "${SB_DSP_ROOT}/src/sound/ct1748_alu.c")
target_include_directories(ct1748_allocation_tests PRIVATE "${SB_DSP_ROOT}/src/sound")
target_compile_features(ct1748_allocation_tests PRIVATE c_std_11)
add_test(NAME ct1748_allocation_failures COMMAND ct1748_allocation_tests)
set_tests_properties(ct1748_allocation_failures PROPERTIES TIMEOUT 15)

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME ct1748_alu_py COMMAND ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_LIST_DIR}/test_ct1748_alu.py" $<TARGET_FILE:ct1748_diag_core>)
    add_test(NAME ct1748_c_core_py COMMAND ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_LIST_DIR}/test_ct1748_c_core.py" $<TARGET_FILE:ct1748_diag_core>)
    add_test(NAME ct1748_c_limits_py COMMAND ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_LIST_DIR}/test_ct1748_c_limits.py" $<TARGET_FILE:ct1748_diag_core>)
    add_test(NAME ct1748_c_advance_py COMMAND ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_LIST_DIR}/test_ct1748_c_advance.py" $<TARGET_FILE:ct1748_diag_core>)
    add_test(NAME ct1748_c_host_events_py COMMAND ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_LIST_DIR}/test_ct1748_c_host_events.py" $<TARGET_FILE:ct1748_diag_core>)
    add_test(NAME ct1748_c_encoded_py COMMAND ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_LIST_DIR}/test_ct1748_c_encoded.py" $<TARGET_FILE:ct1748_diag_core>)
    add_test(NAME ct1748_c_rejections_py COMMAND ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_LIST_DIR}/test_ct1748_c_rejections.py" $<TARGET_FILE:ct1748_diag_core>)
    add_test(NAME ct1748_c_randomized_parity_py COMMAND ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_LIST_DIR}/test_ct1748_c_randomized_parity.py" $<TARGET_FILE:ct1748_diag_core>)
    set_tests_properties(ct1748_alu_py ct1748_c_randomized_parity_py PROPERTIES TIMEOUT 120)
    set_tests_properties(ct1748_c_host_events_py PROPERTIES TIMEOUT 120)
    set_tests_properties(ct1748_c_core_py ct1748_c_limits_py ct1748_c_advance_py ct1748_c_encoded_py ct1748_c_rejections_py
        PROPERTIES TIMEOUT 60)
else()
    message(STATUS "CT1748 diagnostic Python tests skipped: Python 3 not found")
endif()

add_executable(sb_dsp_firmware_tests "${SB_DSP_ROOT}/tools/test_sb_dsp_lle.c")
target_link_libraries(sb_dsp_firmware_tests PRIVATE sb_dsp_mcu_test_core)
add_executable(sb_dsp_midi_empty_tests "${SB_DSP_ROOT}/tools/test_sb_dsp_midi_empty.c")
target_link_libraries(sb_dsp_midi_empty_tests PRIVATE sb_dsp_mcu_test_core)
add_executable(sb_dsp_adc_fifo_tests "${SB_DSP_ROOT}/tools/test_sb_dsp_adc_fifo.c")
target_link_libraries(sb_dsp_adc_fifo_tests PRIVATE sb_dsp_mcu_test_core)
include("${SB_DSP_ROOT}/tests/test_ipo.cmake")
add_executable(sb_dsp_resource_tests resources_test.c)
target_include_directories(sb_dsp_resource_tests PRIVATE
    "${SB_DSP_ROOT}/src/include" "${SB_DSP_ROOT}/src/cpu")
target_compile_definitions(sb_dsp_resource_tests PRIVATE RELEASE_BUILD)
target_link_libraries(sb_dsp_resource_tests PRIVATE sb_dsp_mcu_test_core)
enable_test_ipo(sb_dsp_resource_tests)
set(SB_DSP_FIRMWARE_DIR "" CACHE PATH "Directory containing original Creative DSP ROMs (not supplied)")
function(add_sb_firmware_test name file major minor)
    if(SB_DSP_FIRMWARE_DIR AND EXISTS "${SB_DSP_FIRMWARE_DIR}/${file}")
        add_test(NAME "sb_dsp_${name}" COMMAND sb_dsp_firmware_tests
            "${SB_DSP_FIRMWARE_DIR}/${file}" "${major}" "${minor}")
        set_tests_properties("sb_dsp_${name}" PROPERTIES TIMEOUT 15)
        add_test(NAME "sb_dsp_resources_${name}" COMMAND sb_dsp_resource_tests
            "${SB_DSP_FIRMWARE_DIR}/${file}" "${major}" "${minor}")
        set_tests_properties("sb_dsp_resources_${name}" PROPERTIES TIMEOUT 15)
        if(major EQUAL 4)
            add_test(NAME "sb_dsp_adc_fifo_${name}" COMMAND sb_dsp_adc_fifo_tests
                "${SB_DSP_FIRMWARE_DIR}/${file}" "${minor}")
            set_tests_properties("sb_dsp_adc_fifo_${name}" PROPERTIES TIMEOUT 30)
        endif()
        if(major EQUAL 4 AND (minor EQUAL 13 OR minor EQUAL 16))
            add_test(NAME "sb_dsp_empty_mpu_${name}" COMMAND sb_dsp_midi_empty_tests
                "${SB_DSP_FIRMWARE_DIR}/${file}" "${minor}")
            set_tests_properties("sb_dsp_empty_mpu_${name}" PROPERTIES TIMEOUT 15)
        endif()
        if(major EQUAL 4 AND NOT minor EQUAL 16)
            add_test(NAME "ct1748_dsp_${name}" COMMAND ct1748_tests
                "${SB_DSP_FIRMWARE_DIR}/${file}" "${major}" "${minor}")
            set_tests_properties("ct1748_dsp_${name}" PROPERTIES TIMEOUT 15)
        endif()
    endif()
endfunction()
add_sb_firmware_test(202 sbv202.bin 2 2)
add_sb_firmware_test(302 v302_4k_4701c5fc.bin 3 2)
add_sb_firmware_test(404 v404-8k_49fc3869.bin 4 4)
add_sb_firmware_test(405 v405-8k_e51aff23.bin 4 5)
add_sb_firmware_test(411 v411-8k_4d75e821.bin 4 11)
add_sb_firmware_test(412 v412-8k_e5d3a248.bin 4 12)
add_sb_firmware_test(413 v413-8k_e22e9001.bin 4 13)
add_sb_firmware_test(416 v416-8k_b15514ef.bin 4 16)

set(SB_CSP_FIRMWARE_DIR "" CACHE PATH "Directory containing original CSP packets (not supplied)")
if(EXISTS "${SB_DSP_FIRMWARE_DIR}/v413-8k_e22e9001.bin")
    foreach(packet mulaw_main alaw_main ima_adpcm_init)
        if(SB_CSP_FIRMWARE_DIR AND EXISTS "${SB_CSP_FIRMWARE_DIR}/${packet}.csp")
            set(packet_path "${SB_CSP_FIRMWARE_DIR}/${packet}.csp")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${packet_path}")
            # Stop positions apply only to the packet bytes used for the diagnostic measurements.
            file(SHA256 "${packet_path}" packet_sha256)
            set(diagnostic_stop)
            if((packet STREQUAL "mulaw_main" AND packet_sha256 STREQUAL "43d509a43a1429ca5a7b8245847870e5cc3434ba4bf176674a6501ff991656bf") OR
               (packet STREQUAL "alaw_main" AND packet_sha256 STREQUAL "80c412c663d0c254e9b2a1866a736fcc12b976e2149b68fe14369ee64457152b"))
                list(APPEND diagnostic_stop 11 "PC=00b: extended transfer fields")
            elseif(packet STREQUAL "ima_adpcm_init" AND packet_sha256 STREQUAL "4c6b1125a3211c38bbfcabdf2984449b81be97deed3ad8e903a1d001481672ce")
                list(APPEND diagnostic_stop 256 "PC=100: enabled peripheral/external interrupt source is not modeled")
            endif()
            add_test(NAME "ct1748_upload_${packet}" COMMAND ct1748_tests
                "${SB_DSP_FIRMWARE_DIR}/v413-8k_e22e9001.bin" 4 13
                "${packet_path}" ${diagnostic_stop})
            set_tests_properties("ct1748_upload_${packet}" PROPERTIES TIMEOUT 15)
        endif()
    endforeach()
endif()
