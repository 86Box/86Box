add_executable(net_i8255x_tests net_i8255x_test.c)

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

add_executable(net_cs8900_tests net_cs8900_test.c)

target_include_directories(net_cs8900_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/src/include
    ${PROJECT_SOURCE_DIR}/src/cpu
    ${PROJECT_BINARY_DIR}/src/include
)

add_test(NAME net_cs8900 COMMAND net_cs8900_tests)
