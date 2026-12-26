add_executable(dma_i8257_tests
    ../dma_i8257_test.c
    ../../../src/dma.c
    ../../../src/dma_i8257.c
)
target_include_directories(dma_i8257_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/src/include
    ${PROJECT_SOURCE_DIR}/src/cpu
    ${PROJECT_BINARY_DIR}/src/include
)
add_test(NAME dma_i8257 COMMAND dma_i8257_tests)
