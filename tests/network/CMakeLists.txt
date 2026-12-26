add_executable(net_i8255x_tests net_i8255x_test.c)

target_include_directories(net_i8255x_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/src/include
    ${PROJECT_SOURCE_DIR}/src/cpu
    ${PROJECT_BINARY_DIR}/src/include
)

add_test(NAME net_i8255x COMMAND net_i8255x_tests)
