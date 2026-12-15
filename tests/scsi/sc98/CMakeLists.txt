cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(sc98_scsi_tests C)
    enable_testing()
    set(EMU_BUILD_NUM 0)
    configure_file(../../../src/include/86box/version.h.in
        ${CMAKE_CURRENT_BINARY_DIR}/include/86box/version.h)
endif()

add_executable(sc98_tests ../sc98_test.c
    ../../../src/scsi/scsi_wd33c93b.c
    ../../../src/scsi/scsi_device.c)
target_include_directories(sc98_tests PRIVATE
    ../../../src/include ../../../src/cpu
    ${PROJECT_BINARY_DIR}/src/include ${CMAKE_CURRENT_BINARY_DIR}/include)
if(UNIX)
    target_link_libraries(sc98_tests PRIVATE m)
endif()
target_compile_features(sc98_tests PRIVATE c_std_11)
target_compile_definitions(sc98_tests PRIVATE "$<$<CONFIG:Release>:RELEASE_BUILD>")
target_compile_options(sc98_tests PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra>)
add_test(NAME sc98 COMMAND sc98_tests)
