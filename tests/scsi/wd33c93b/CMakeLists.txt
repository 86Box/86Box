cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(wd33c93b_tests C)
    enable_testing()
    set(EMU_BUILD_NUM 0)
    configure_file(../../../src/include/86box/version.h.in
        ${CMAKE_CURRENT_BINARY_DIR}/include/86box/version.h)
endif()

# scsi_wd33c93b.c is included directly to drive its register-level state
# machine with deterministic bus-fault injection. The real shared SCSI
# device/bus engine is linked so command and data-phase tests cross it.
add_executable(wd33c93b_tests ../wd33c93b_test.c
    ../../../src/scsi/scsi_device.c)
target_include_directories(wd33c93b_tests PRIVATE
    ../../../src/include ../../../src/cpu
    ${PROJECT_BINARY_DIR}/src/include ${CMAKE_CURRENT_BINARY_DIR}/include)
if(UNIX)
    target_link_libraries(wd33c93b_tests PRIVATE m)
endif()
target_compile_features(wd33c93b_tests PRIVATE c_std_11)
target_compile_definitions(wd33c93b_tests PRIVATE "$<$<CONFIG:Release>:RELEASE_BUILD>")
target_compile_options(wd33c93b_tests PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra>)
add_test(NAME wd33c93b COMMAND wd33c93b_tests)
