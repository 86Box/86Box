if(BUILD_TESTING)
    add_executable(x87_f2xm1_tests x87_f2xm1_test.cpp)
    target_include_directories(x87_f2xm1_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/cpu)
    target_link_libraries(x87_f2xm1_tests PRIVATE softfloat3e)
    add_test(NAME x87_f2xm1_tests COMMAND x87_f2xm1_tests)

    add_executable(x87_underflow_tests x87_underflow_test.cpp)
    target_include_directories(x87_underflow_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/cpu)
    target_link_libraries(x87_underflow_tests PRIVATE softfloat3e)
    add_test(NAME x87_underflow_tests COMMAND x87_underflow_tests)

    add_executable(call_gate_params_tests call_gate_params_test.c)
    target_include_directories(call_gate_params_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME call_gate_params_tests COMMAND call_gate_params_tests)
    add_executable(x87_fyl2x_tests x87_fyl2x_test.cpp)
    target_include_directories(x87_fyl2x_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/cpu)
    target_link_libraries(x87_fyl2x_tests PRIVATE softfloat3e)
    add_test(NAME x87_fyl2x_tests COMMAND x87_fyl2x_tests)

    add_executable(x87_8087_status_tests x87_8087_status_test.c)
    target_include_directories(x87_8087_status_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME x87_8087_status_tests COMMAND x87_8087_status_tests)

    add_executable(pop_ss_tests pop_ss_test.c)
    target_include_directories(pop_ss_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(pop_ss_tests PRIVATE -Wno-unused-function)
    add_test(NAME pop_ss_tests COMMAND pop_ss_tests)

    # Both interpreters' handlers: the headers define the same names
    foreach(variant 386 2386)
        add_executable(iretd_real_mode_${variant}_tests iretd_real_mode_test.c)
        target_include_directories(iretd_real_mode_${variant}_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu
            ${PROJECT_BINARY_DIR}/src/include
        )
        target_compile_definitions(iretd_real_mode_${variant}_tests PRIVATE IRETD_${variant})
        target_compile_options(iretd_real_mode_${variant}_tests PRIVATE -Wno-unused-function)
        add_test(NAME iretd_real_mode_${variant}_tests COMMAND iretd_real_mode_${variant}_tests)
    endforeach()

    foreach(target enter_test enter_xlat_limit_test)
        add_executable(${target} ${target}.c)
        target_include_directories(${target} PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu
            ${PROJECT_SOURCE_DIR}/src/codegen
            ${PROJECT_BINARY_DIR}/src/include
        )
        target_compile_options(${target} PRIVATE
            $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections;-Wno-unused-function>
        )
        target_link_options(${target} PRIVATE
            $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
            $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
        )
        add_test(NAME ${target} COMMAND ${target})
    endforeach()
    add_executable(smm_test smm_test.c ${PROJECT_SOURCE_DIR}/src/cpu/x86.c)
    target_include_directories(smm_test PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/codegen
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_definitions(smm_test PRIVATE USE_DYNAREC)
    target_compile_options(smm_test PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections;-Wno-unused-function>
    )
    target_link_options(smm_test PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    target_link_libraries(smm_test PRIVATE softfloat3e)
    add_test(NAME smm_test COMMAND smm_test)
    add_executable(msr_fault_tests msr_fault_test.c)
    target_include_directories(msr_fault_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    # Only two of the ops it includes are run. At -O0 GCC keeps the others,
    # which do not link here
    target_compile_options(msr_fault_tests PRIVATE -O1 -Wno-unused-function)
    add_test(NAME msr_fault_tests COMMAND msr_fault_tests)

    add_executable(vme_int_tests vme_int_test.c)
    target_include_directories(vme_int_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/codegen
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_definitions(vme_int_tests PRIVATE USE_DYNAREC)
    target_compile_options(vme_int_tests PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-Wno-unused-function>
    )
    add_test(NAME vme_int_tests COMMAND vme_int_tests)

    add_executable(vme_iret_tests vme_iret_test.c)
    target_include_directories(vme_iret_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME vme_iret_tests COMMAND vme_iret_tests)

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
        )
        target_link_libraries(${target} PRIVATE GTest::gtest_main)
        include(GoogleTest)
        gtest_discover_tests(${target})
    endforeach()
endif()
