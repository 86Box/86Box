#
# 86Box headless x86-64 dynarec benchmark and CPU validation harness.
#
# Links directly against the production dynarec, cpu, cgt, mem, and softfloat3e
# objects with minimal headless stubs so deterministic guest workloads and CPU
# validation suites can run under ctest, perf stat, and CODEGEN_PROFILE with
# zero GUI/audio/timer jitter.
#

find_package(Threads REQUIRED)

add_executable(dynarec_bench
    dynarec_bench.c
    dynarec_harness.c
    dynarec_validate.c
    dynarec_workloads.c
    harness_stubs.c
    ${PROJECT_SOURCE_DIR}/src/mem/mem.c
    ${PROJECT_SOURCE_DIR}/src/mem/mmu_2386.c
    ${PROJECT_SOURCE_DIR}/src/mem/row.c
    ${PROJECT_SOURCE_DIR}/src/mem/smram.c
)

target_link_libraries(dynarec_bench PRIVATE
    dynarec
    cpu
    cgt
    softfloat3e
    Threads::Threads
    m
)

set_target_properties(dynarec_bench PROPERTIES MACOSX_BUNDLE FALSE)

if(TIMING_TESTS OR BUILD_TESTING)
    add_test(NAME dynarec-validate COMMAND dynarec_bench --validate)
endif()
