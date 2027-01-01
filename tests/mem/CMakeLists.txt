if(BUILD_TESTING)
    add_executable(remap_top_test remap_top_test.c)
    set_property(TARGET remap_top_test PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
    target_include_directories(remap_top_test PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(remap_top_test PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(remap_top_test PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    add_test(NAME remap_top_test COMMAND remap_top_test)

    add_executable(row_boundary_test row_boundary_test.c)
    target_include_directories(row_boundary_test PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(row_boundary_test PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(row_boundary_test PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    add_test(NAME row_boundary_test COMMAND row_boundary_test)

    find_package(Threads REQUIRED)
    add_executable(phys_read_thread_test phys_read_thread_test.c)
    # The _hi lookup tables exist only with the recompiler.
    target_compile_definitions(phys_read_thread_test PRIVATE USE_DYNAREC)
    target_include_directories(phys_read_thread_test PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(phys_read_thread_test PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
        # The test includes mem.c, where Clang warns that the inline
        # mem_phys_written() calls a static function; the warning is about
        # mem.c's layout, not about the test.
        $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-static-in-inline>
    )
    target_link_options(phys_read_thread_test PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    target_link_libraries(phys_read_thread_test PRIVATE Threads::Threads)
    add_test(NAME phys_read_thread_test COMMAND phys_read_thread_test)

    add_executable(phys_write_thread_test phys_write_thread_test.c)
    target_include_directories(phys_write_thread_test PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(phys_write_thread_test PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
        # As for phys_read_thread_test: the warning is about mem.c's layout.
        $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-static-in-inline>
    )
    target_link_options(phys_write_thread_test PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    target_link_libraries(phys_write_thread_test PRIVATE Threads::Threads)
    add_test(NAME phys_write_thread_test COMMAND phys_write_thread_test)

    # The recompiler's page flush, from codegen_block.c
    if(DYNAREC)
        add_executable(written_over_page_test written_over_page_test.c)
        # Drops what the two sources need for the functions not used here;
        # --gc-sections comes too late for that on Windows.
        set_property(TARGET written_over_page_test PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
        target_include_directories(written_over_page_test PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu
            ${PROJECT_SOURCE_DIR}/src/codegen
            ${PROJECT_BINARY_DIR}/src/include
        )
        target_compile_definitions(written_over_page_test PRIVATE USE_DYNAREC)
        target_compile_options(written_over_page_test PRIVATE
            $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
            # As for phys_read_thread_test: the warning is about mem.c's layout.
            $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-static-in-inline>
        )
        target_link_options(written_over_page_test PRIVATE
            $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
            $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
        )
        add_test(NAME written_over_page_test COMMAND written_over_page_test)
    endif()

    add_executable(page_fault_test page_fault_test.c ${PROJECT_SOURCE_DIR}/src/mem/mmu_2386.c)
    target_include_directories(page_fault_test PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(page_fault_test PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
        # As for phys_read_thread_test: the warning is about mem.c's layout.
        $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-static-in-inline>
    )
    target_link_options(page_fault_test PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    add_test(NAME page_fault_test COMMAND page_fault_test)
endif()
