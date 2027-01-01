if(BUILD_TESTING)
    add_executable(x87_f2xm1_tests x87_f2xm1_test.cpp)
    target_include_directories(x87_f2xm1_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/cpu)
    target_link_libraries(x87_f2xm1_tests PRIVATE softfloat3e)
    add_test(NAME x87_f2xm1_tests COMMAND x87_f2xm1_tests)

    add_executable(x87_underflow_tests x87_underflow_test.cpp)
    target_include_directories(x87_underflow_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/cpu)
    target_link_libraries(x87_underflow_tests PRIVATE softfloat3e)
    add_test(NAME x87_underflow_tests COMMAND x87_underflow_tests)

    add_executable(x87_8087_status_tests x87_8087_status_test.c)
    target_include_directories(x87_8087_status_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME x87_8087_status_tests COMMAND x87_8087_status_tests)

    add_executable(codegen_reuse_tests codegen_reuse_test.cpp)
    set(cpu_test_targets codegen_reuse_tests)
    foreach(target ${cpu_test_targets})
        target_include_directories(${target} PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu
            ${PROJECT_BINARY_DIR}/src/include
        )
        target_compile_options(${target} PRIVATE
            $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
        )
        target_link_options(${target} PRIVATE
            $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
            $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<CXX_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
            $<$<PLATFORM_ID:Windows>:-mconsole>
        )
        target_link_libraries(${target} PRIVATE GTest::gtest_main)
        include(GoogleTest)
        gtest_discover_tests(${target})
    endforeach()

    add_executable(cpu_80186_multi_instance_test
        cpu_80186_multi_instance_test.c
        ${PROJECT_SOURCE_DIR}/src/cpu/808x.c
        ${PROJECT_SOURCE_DIR}/src/cpu/808x_common.c
        ${PROJECT_SOURCE_DIR}/src/cpu/i8080.c
        ${PROJECT_SOURCE_DIR}/src/chipset/intel_8018x.c
    )
    add_executable(cpu_smp_context_test
        cpu_smp_context_test.c
        ${PROJECT_SOURCE_DIR}/src/cpu/cpu.c
        ${PROJECT_SOURCE_DIR}/src/mem/mem.c
    )
    foreach(target cpu_80186_multi_instance_test cpu_smp_context_test)
        target_include_directories(${target} PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu
            ${PROJECT_BINARY_DIR}/src/include
        )
        target_compile_options(${target} PRIVATE
            $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
        )
        target_link_options(${target} PRIVATE
            $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
            $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<CXX_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
            $<$<PLATFORM_ID:Windows>:-mconsole>
        )
        add_test(NAME ${target} COMMAND ${target})
    endforeach()
    target_link_libraries(cpu_80186_multi_instance_test PRIVATE softfloat3e)
endif()
