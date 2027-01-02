#
# 86Box    A hypervisor and IBM PC system emulator that specializes in
#          running old operating systems and software designed for IBM
#          PC systems and compatibles from 1981 through fairly recent
#          system designs based on the PCI bus.
#
#          This file is part of the 86Box distribution.
#
#          CMake build script.
#
# Authors: David Hrdlička, <hrdlickadavid@outlook.com>
#          dob205
#
#          Copyright 2020-2022 David Hrdlička.
#          Copyright 2021      dob205.
#          Copyright 2024-2026 Jasmine Iwanek.
#

if(NOT CMAKE_TOP_LEVEL_PROCESSED)
    message(FATAL_ERROR "Incorrect source directory specified. Delete your build directory and retry with the top-level directory instead")
endif()

if(APPLE)
    set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)
endif()

add_executable(86Box
    86box.c
    runctl.c
    debugger.c
    debugger_register.c
    config.c
    input_routing.c
    timer.c
    io.c
    acpi.c
    apm.c
    dma.c
    dma_i8257.c
    ddma.c
    nmi.c
    pci_dummy.c
    pic.c
    pit.c
    pit_fast.c
    port_6x.c
    port_92.c
    ppi.c
    pci.c
    eisa.c
    mca.c
    usb.c
    usb_audio.c
    usb_card.c
    usb_card_via.c
    usb_dev.c
    usb_flash.c
    usb_hid.c
    usb_hub.c
    usb_legacy.c
    usb_msd.c
    device.c
    upi42.c
    nvr.c
    nvr_at.c
    nvr_ps2.c
    indicator.c
    media.c
)

if(CMAKE_SYSTEM_NAME MATCHES "Linux")
    add_compile_definitions(_FILE_OFFSET_BITS=64 _LARGEFILE_SOURCE=1 _LARGEFILE64_SOURCE=1)
endif()

if(CPPTHREADS)
    target_sources(86Box PRIVATE thread.cpp)
endif()

if(GDBSTUB)
    add_compile_definitions(USE_GDBSTUB)
    target_sources(86Box PRIVATE gdbstub.c)
endif()

if(AUTOMATION)
    add_compile_definitions(USE_AUTOMATION)
    target_sources(86Box PRIVATE automation.c)
    if(WIN32)
        target_link_libraries(86Box ws2_32)
    endif()
endif()

if(RELEASE)
    # Explicit Debug configurations retain diagnostics even in a release
    # packaging checkout.
    add_compile_definitions("$<$<NOT:$<CONFIG:Debug>>:RELEASE_BUILD>")
endif()

if(DYNAREC)
    add_compile_definitions(USE_DYNAREC)
endif()

# Keep the PC-9801-27 experimental until we have a verified board ROM.
if(DEV_BRANCH)
    add_compile_definitions(USE_PC9801_27)
endif()

if(DISCORD)
    add_compile_definitions(DISCORD)
endif()

if(SCREENSHOT_MODE)
    add_compile_definitions(SCREENSHOT_MODE)
endif()

if(VNC)
    find_package(LibVNCServer)
    if(LibVNCServer_FOUND)
        add_compile_definitions(USE_VNC)
        add_library(vnc OBJECT
            vnc.c
            vnc_keymap.c
        )
        target_link_libraries(86Box vnc LibVNCServer::vncserver)
        if(WIN32)
            target_link_libraries(86Box ws2_32)
        endif()
    endif()
endif()

if(CMAKE_SYSTEM_NAME MATCHES "Linux")
    if(VFIO)
        include(CheckIncludeFile)
        check_include_file("linux/vfio.h" VFIO_AVAILABLE)
        if(VFIO_AVAILABLE)
            add_compile_definitions(USE_VFIO)
        endif()
    endif()
endif()

if(INSTRUMENT)
    add_compile_definitions(USE_INSTRUMENT)
endif()

target_link_libraries(86Box
    cpu
    char
    chipset
    mch
    dev
    mem
    fdd
    game
    cdrom
    rdisk
    mo
    md
    hdd
    net
    print
    scsi
    sio
    snd
    mdsx_dll
    utils
    vid
    voodoo
    plat
    plat_common
    ui
)

if(HAIKU)
    target_link_libraries(86Box be)
endif()

if(STATIC_BUILD)
    if(MINGW OR UNIX)
        target_link_options(86Box PRIVATE "-static")
        set(CMAKE_FIND_LIBRARY_SUFFIXES ".a")
    endif()

    if(MINGW AND NOT $ENV{MSYSTEM} MATCHES "MINGW")
        target_link_libraries(86Box ucrt)
    endif()
endif()

if(APPLE)
    # Force using the newest library if it's installed by homebrew
    set(CMAKE_FIND_FRAMEWORK LAST)

    # setting our compilation target to macOS 10.15 Catalina if targeting Qt6,
    # macOS 10.14 Mojave for vulkan support, 10.13 High Sierra otherwise,
    # unless a target was specified
    if(NOT CMAKE_OSX_DEPLOYMENT_TARGET)
        if (USE_QT6)
            set(CMAKE_OSX_DEPLOYMENT_TARGET "10.15")
        else()
            if(MOLTENVK)
                set(CMAKE_OSX_DEPLOYMENT_TARGET "10.14")
            else()
                set(CMAKE_OSX_DEPLOYMENT_TARGET "10.13")
            endif()
        endif()
    endif()
endif()

find_package(Freetype REQUIRED)
include_directories(${FREETYPE_INCLUDE_DIRS})
if(FREETYPE_INCLUDE_DIR_ft2build)
    include_directories(${FREETYPE_INCLUDE_DIR_ft2build})
endif()
if(APPLE)
    # Freetype is dynamically loaded by the emulator, however, we link it
    # on macOS so it gets copied to the bundle by the installation process
    target_link_libraries(86Box Freetype::Freetype)
endif()

find_package(PNG REQUIRED)
include_directories(${PNG_INCLUDE_DIRS})
target_link_libraries(86Box PNG::PNG)

configure_file(include/86box/version.h.in include/86box/version.h @ONLY)
include_directories(${CMAKE_CURRENT_BINARY_DIR}/include)

include_directories(include)
if(DYNAREC)
    include_directories(cpu codegen)
else()
    include_directories(cpu)
endif()

option(PHYSICAL_STORAGE "Build the C storage mechanics and audio DLL" ON)
option(STORAGE_DETAILED "Substep storage motor electronics and acoustics" OFF)
if(PHYSICAL_STORAGE)
    add_subdirectory(storage/physical)
    set_property(SOURCE config.c 86box.c APPEND PROPERTY COMPILE_DEFINITIONS PHYSICAL_STORAGE)
    if(STORAGE_DETAILED)
        set_source_files_properties(storage/host.c PROPERTIES COMPILE_DEFINITIONS STORAGE_DETAILED)
    endif()
    target_sources(86Box PRIVATE storage/host.c storage/host_cooling.c storage/host_motors.c)
    target_link_libraries(86Box physical_storage)
    if(WIN32)
        add_custom_command(TARGET 86Box POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:physical_storage> $<TARGET_FILE_DIR:86Box>)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        include(GNUInstallDirs)
        file(RELATIVE_PATH storage_libdir "${CMAKE_INSTALL_FULL_BINDIR}" "${CMAKE_INSTALL_FULL_LIBDIR}")
        set_property(TARGET 86Box APPEND PROPERTY INSTALL_RPATH "$ORIGIN/${storage_libdir}")
        set_property(TARGET 86Box PROPERTY BUILD_RPATH_USE_ORIGIN TRUE)
    endif()
endif()

# Ninja starts equally deep objects in directory order. Keep the directories with
# the slowest files first, so that none of those hold up the end of the build.
add_subdirectory(cpu)
if(DYNAREC)
    add_subdirectory(codegen)
endif()

if(MINITRACE)
    add_compile_definitions(MTR_ENABLED)
    add_library(minitrace OBJECT minitrace/minitrace.c)
    target_link_libraries(86Box minitrace)
endif()

add_subdirectory(video)
add_subdirectory(osd)
add_subdirectory(sound)

if((WIN32 AND WINDOWS_PORTABLE_INSTALL) OR (APPLE AND CMAKE_MACOSX_BUNDLE))
    # Copy the binary to the root of the install prefix on Windows and macOS
    install(TARGETS 86Box DESTINATION ".")
else()
    # Copy the binary to the `bin` folder.
    install(TARGETS 86Box)
endif()

if(APPLE AND CMAKE_MACOSX_BUNDLE)
    # Ghostscript is dynamically loaded by the emulator. MacPorts and Homebrew
    # both build it with --disable-compile-inits, so libgs looks for its
    # PostScript resources at an absolute path from the build machine. Copy the
    # resources to the bundle; prt_ps.c points Ghostscript at them at runtime.
    find_library(GHOSTSCRIPT_LIBRARY NAMES gs)
    if(GHOSTSCRIPT_LIBRARY)
        # Resolve symlinks (Homebrew links into the Cellar), then go from lib/ to the prefix
        get_filename_component(GHOSTSCRIPT_REALPATH "${GHOSTSCRIPT_LIBRARY}" REALPATH)
        get_filename_component(GHOSTSCRIPT_PREFIX "${GHOSTSCRIPT_REALPATH}/../.." ABSOLUTE)

        # The data directory is versioned or unversioned depending on the package
        file(GLOB GHOSTSCRIPT_INIT
            "${GHOSTSCRIPT_PREFIX}/share/ghostscript/*/Resource/Init/gs_init.ps"
            "${GHOSTSCRIPT_PREFIX}/share/ghostscript/Resource/Init/gs_init.ps")

        if(GHOSTSCRIPT_INIT)
            list(GET GHOSTSCRIPT_INIT 0 GHOSTSCRIPT_INIT)
            get_filename_component(GHOSTSCRIPT_DATA_DIR "${GHOSTSCRIPT_INIT}/../../.." ABSOLUTE)
            message(STATUS "Ghostscript resources: ${GHOSTSCRIPT_DATA_DIR}")

            foreach(GHOSTSCRIPT_SUBDIR Resource lib iccprofiles)
                if(EXISTS "${GHOSTSCRIPT_DATA_DIR}/${GHOSTSCRIPT_SUBDIR}")
                    install(DIRECTORY "${GHOSTSCRIPT_DATA_DIR}/${GHOSTSCRIPT_SUBDIR}"
                        DESTINATION "86Box.app/Contents/Resources/ghostscript"
                        COMPONENT Runtime)
                endif()
            endforeach()
        else()
            message(WARNING "Ghostscript resources not found under ${GHOSTSCRIPT_PREFIX}; "
                            "PostScript to PDF conversion will not work in the app bundle")
        endif()
    endif()
endif()

if(CMAKE_SYSTEM_NAME MATCHES "Linux")
    include(GNUInstallDirs)

    set(ASSETS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/unix/assets")

    # Icons
    foreach(ICON_SIZE 16 20 24 32 40 48 64 72 128 256)
        install(FILES "${ASSETS_DIR}/${ICON_SIZE}x${ICON_SIZE}/net.86box.86Box.png"
            DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/${ICON_SIZE}x${ICON_SIZE}/apps")
    endforeach()

    # Desktop entry
    install(FILES "${ASSETS_DIR}/net.86box.86Box.desktop"
        DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/applications")

    # AppStream metadata
    install(FILES "${ASSETS_DIR}/net.86box.86Box.metainfo.xml"
        DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/metainfo")

    # VFIO device preparation helper, and its polkit policy translated from the UI's .po files
    if(VFIO AND VFIO_AVAILABLE)
        install(PROGRAMS "${CMAKE_CURRENT_SOURCE_DIR}/device/vfio-setup.sh"
            DESTINATION "${CMAKE_INSTALL_LIBEXECDIR}/86box" RENAME vfio-setup)

        set(VFIO_POLICY "${CMAKE_CURRENT_BINARY_DIR}/net.86box.86Box.vfio-setup.policy")
        file(GLOB VFIO_POLICY_PO "${CMAKE_CURRENT_SOURCE_DIR}/qt/languages/*.po")
        add_custom_command(OUTPUT "${VFIO_POLICY}"
            COMMAND "${CMAKE_COMMAND}" "-DIN=${ASSETS_DIR}/net.86box.86Box.vfio-setup.policy.in"
                    "-DOUT=${VFIO_POLICY}" "-DPO_DIR=${CMAKE_CURRENT_SOURCE_DIR}/qt/languages"
                    "-DHELPER=${CMAKE_INSTALL_FULL_LIBEXECDIR}/86box/vfio-setup"
                    -P "${PROJECT_SOURCE_DIR}/cmake/PolkitPolicy.cmake"
            DEPENDS "${ASSETS_DIR}/net.86box.86Box.vfio-setup.policy.in" ${VFIO_POLICY_PO}
                    "${PROJECT_SOURCE_DIR}/cmake/PolkitPolicy.cmake"
            COMMENT "Generating the VFIO polkit policy")
        add_custom_target(vfio-policy ALL DEPENDS "${VFIO_POLICY}")
        # polkit only reads policies from its own directory, usually under /usr.
        install(FILES "${VFIO_POLICY}" DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/polkit-1/actions")
    endif()
endif()


# Install our dependencies if using vcpkg
if(VCPKG_TOOLCHAIN AND (NOT WIN32 OR WINDOWS_PORTABLE_INSTALL))
    x_vcpkg_install_local_dependencies(TARGETS 86Box DESTINATION ".")
endif()


# Install other dependencies
if(WIN32 AND WINDOWS_PORTABLE_INSTALL)
    install(CODE "
        include(BundleUtilities)
        get_filename_component(CMAKE_INSTALL_PREFIX_ABSOLUTE \${CMAKE_INSTALL_PREFIX} ABSOLUTE)
        fixup_bundle(\"\${CMAKE_INSTALL_PREFIX_ABSOLUTE}/$<TARGET_FILE_NAME:86Box>\" \"\" \"\")"
    COMPONENT Runtime)
elseif(APPLE AND NOT QT)
    install(CODE "
        include(BundleUtilities)
        get_filename_component(CMAKE_INSTALL_PREFIX_ABSOLUTE \${CMAKE_INSTALL_PREFIX} ABSOLUTE)
        fixup_bundle(\"\${CMAKE_INSTALL_PREFIX_ABSOLUTE}/86Box.app\" \"\" \"\")"
    COMPONENT Runtime)
endif()

# Install the PDB file on Windows builds
if(WINDOWS_PORTABLE_INSTALL)
    set(PDB_INSTALL_DESTINATION ".")
else()
    set(PDB_INSTALL_DESTINATION "bin")
endif()
if(MSVC)
    # CMake fully supports PDB files on MSVC-compatible compilers
    install(FILES $<TARGET_PDB_FILE:86Box>
        CONFIGURATIONS Debug RelWithDebInfo
        DESTINATION "${PDB_INSTALL_DESTINATION}")
elseif(WIN32)
    # Other compilers/linkers (such as Clang in GCC-compatible mode) also
    # emit PDB files when targeting Windows, however, CMake only supports
    # the relevant properties with MSVC and clones. Try to install
    # the PDB file assuming it's in the same path as the EXE.
    install(FILES "$<TARGET_FILE_DIR:86Box>/$<TARGET_FILE_BASE_NAME:86Box>.pdb"
        CONFIGURATIONS Debug RelWithDebInfo
        DESTINATION "${PDB_INSTALL_DESTINATION}"
        OPTIONAL)
endif()


add_subdirectory(cdrom)
add_subdirectory(char)
add_subdirectory(chipset)
add_subdirectory(device)
add_subdirectory(disk)
add_subdirectory(floppy)
add_subdirectory(game)
add_subdirectory(machine)
add_subdirectory(mem)
add_subdirectory(network)
add_subdirectory(printer)
add_subdirectory(sio)
add_subdirectory(scsi)
add_subdirectory(utils)

if (APPLE)
    add_subdirectory(mac)
endif()

add_subdirectory(plat)

if (QT)
    set(board_pack "${CMAKE_CURRENT_BINARY_DIR}/86Box-expansion.rcc")
    set_property(SOURCE 86box.c APPEND PROPERTY COMPILE_DEFINITIONS QT_RECORDING)
    add_subdirectory(qt)
    if(APPLE AND CMAKE_MACOSX_BUNDLE)
        # Source properties must be visible in the directory that created 86Box.
        set_source_files_properties("${board_pack}" PROPERTIES GENERATED TRUE MACOSX_PACKAGE_LOCATION Resources)
        target_sources(86Box PRIVATE "${board_pack}")
    endif()
else()
    add_compile_definitions(USE_SDL_UI)
    add_subdirectory(sdl)
endif()

if(CMAKE_SYSTEM_NAME MATCHES "NetBSD")
    add_custom_command(TARGET 86Box POST_BUILD COMMAND paxctl ARGS +m $<TARGET_FILE:86Box> COMMENT "Disable PaX MPROTECT")
endif()

if(AUTOMATION)
    # Frames sent over the automation connection are zstd-compressed. libchdr
    # (CD images) already needs the system zstd, found by the same module.
    if(NOT TARGET zstd::zstd)
        list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cdrom/libchdr/cmake")
        find_package(zstd MODULE REQUIRED)
    endif()
    target_link_libraries(86Box zstd::zstd)
endif()
