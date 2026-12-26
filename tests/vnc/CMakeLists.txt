# The test connects over a real socket, with the POSIX interface.
if(UNIX AND VNC)
    find_package(LibVNCServer)
    if(LibVNCServer_FOUND)
        add_executable(vnc_tests vnc_test.c ../../src/vnc.c)
        target_include_directories(vnc_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_BINARY_DIR}/src/include
        )
        target_link_libraries(vnc_tests PRIVATE LibVNCServer::vncserver)
        add_test(NAME VNC COMMAND vnc_tests)
    endif()
endif()
