# These harnesses compile whole emulator modules but provide host services
# only for the code they exercise. MinGW needs optimization during LTO to
# discard unused entry points even when CMAKE_BUILD_TYPE is empty.
function(enable_test_ipo target)
    set_property(TARGET ${target} PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
    if(MINGW AND CMAKE_C_COMPILER_ID STREQUAL "GNU")
        # MinGW GCC processes LTO partitions serially. Parallelize across test targets instead.
        target_link_options(${target} PRIVATE -flto-partition=one)
    endif()
    if(CMAKE_C_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
        set(opt "$<$<OR:$<CONFIG:Debug>,$<CONFIG:>>:-O1>")
        target_compile_options(${target} PRIVATE ${opt} -ffunction-sections -fdata-sections)
        target_link_options(${target} PRIVATE ${opt})
    endif()
    target_link_options(${target} PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>)
endfunction()
