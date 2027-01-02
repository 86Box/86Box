add_executable(net_i8255x_tests
    net_i8255x_test.c
    ../../src/mem/nmc93cxx.c
)

target_include_directories(net_i8255x_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/src/include
    ${PROJECT_SOURCE_DIR}/src/cpu
    ${PROJECT_BINARY_DIR}/src/include
)

add_test(NAME net_i8255x COMMAND net_i8255x_tests)

add_executable(net_3c503_tests net_3c503_test.c)

target_include_directories(net_3c503_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/src/include
    ${PROJECT_SOURCE_DIR}/src/cpu
    ${PROJECT_BINARY_DIR}/src/include
)

add_test(NAME net_3c503 COMMAND net_3c503_tests)

add_executable(net_3c501_tests net_3c501_test.c)

target_include_directories(net_3c501_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/src/include
    ${PROJECT_SOURCE_DIR}/src/cpu
    ${PROJECT_BINARY_DIR}/src/include
)

add_test(NAME net_3c501 COMMAND net_3c501_tests)

# network.c lists every network card, but this test needs none of their code:
# define an empty device for each name in the list.
set(network_source ${PROJECT_SOURCE_DIR}/src/network/network.c)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${network_source})
file(STRINGS ${network_source} network_device_lines REGEX "&[a-z0-9_]+_device")
set(network_device_names)
foreach(line IN LISTS network_device_lines)
    string(REGEX MATCH "&([a-z0-9_]+_device)" match "${line}")
    list(APPEND network_device_names ${CMAKE_MATCH_1})
endforeach()
list(REMOVE_DUPLICATES network_device_names)
set(network_devices)
foreach(name IN LISTS network_device_names)
    string(APPEND network_devices "const device_t ${name};\n")
endforeach()
file(GENERATE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/network_reset_devices.h CONTENT "${network_devices}")

add_executable(network_reset_tests network_reset_test.c)

target_include_directories(network_reset_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/src/include
    ${PROJECT_SOURCE_DIR}/src/cpu
    ${PROJECT_BINARY_DIR}/src/include
    ${CMAKE_CURRENT_BINARY_DIR}
)

if(WIN32)
    target_link_libraries(network_reset_tests PRIVATE ws2_32)
endif()

add_test(NAME network_reset COMMAND network_reset_tests)
add_executable(net_cs8900_tests net_cs8900_test.c)

target_include_directories(net_cs8900_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/src/include
    ${PROJECT_SOURCE_DIR}/src/cpu
    ${PROJECT_BINARY_DIR}/src/include
)

add_test(NAME net_cs8900 COMMAND net_cs8900_tests)
