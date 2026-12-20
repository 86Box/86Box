#
# 86Box    A hypervisor and IBM PC system emulator that specializes in
#          running old operating systems and software designed for IBM
#          PC systems and compatibles from 1981 through fairly recent
#          system designs based on the PCI bus.
#
#          This file is part of the 86Box distribution.
#
#          CMake build script for the platform modules shared by the
#          Qt and SDL frontends.
#
# Authors: David Hrdlička, <hrdlickadavid@outlook.com>
#
#          Copyright 2026 David Hrdlička.
#

add_library(plat_common OBJECT)

target_compile_definitions(plat_common PRIVATE _FILE_OFFSET_BITS=64)

# Modules with one Win32 and one POSIX backend are named <module>_${PLAT}.c;
# the ones with OS-specific or optional backends are picked explicitly below.
if(WIN32)
    set(PLAT win)
else()
    set(PLAT posix)
endif()

target_sources(plat_common PRIVATE netsocket_${PLAT}.c plat_dir.c)

if(NOT CPPTHREADS)
    target_sources(plat_common PRIVATE thread_${PLAT}.c)
endif()

if(WIN32)
    if(MINGW)
        target_compile_definitions(plat_common PRIVATE NTDDI_VERSION=0x06010000)
    else()
        target_sources(plat_common PRIVATE opendir_win.c)
    endif()
    target_link_libraries(86Box ws2_32)
else()
    if(NOT CPPTHREADS)
        set(THREADS_PREFER_PTHREAD_FLAG TRUE)
        find_package(Threads REQUIRED)
        target_link_libraries(86Box Threads::Threads)
    endif()
endif()

# CD-ROM and floppy passthrough
if(WIN32)
    target_sources(plat_common PRIVATE cdrom_ioctl_win.c floppy_ioctl_dummy.c)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(plat_common PRIVATE cdrom_ioctl_linux.c floppy_ioctl_dummy.c)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    target_sources(plat_common PRIVATE cdrom_ioctl_mac.c cdrom_ioctl_scsi.c cdrom_ioctl_toc.c floppy_ioctl_bsd.c)
    target_link_libraries(86Box "-framework CoreFoundation" "-framework DiskArbitration" "-framework IOKit")
elseif(CMAKE_SYSTEM_NAME STREQUAL "FreeBSD")
    target_sources(plat_common PRIVATE cdrom_ioctl_dummy.c floppy_ioctl_bsd.c)
else()
    target_sources(plat_common PRIVATE cdrom_ioctl_dummy.c floppy_ioctl_dummy.c)
endif()

# Joystick: the Qt frontend on Windows uses raw input unless told otherwise,
# everything else goes through SDL.
if(WIN32 AND QT)
    option(SDL_JOYSTICK "Use SDL3 joystick backend instead of raw input" OFF)
endif()

if(WIN32 AND QT AND NOT SDL_JOYSTICK)
    target_sources(plat_common PRIVATE joystick_win.c)
    target_link_libraries(86Box hid)
else()
    if(SDL2)
        find_package(SDL2 REQUIRED)
        target_include_directories(plat_common PRIVATE ${SDL2_INCLUDE_DIRS})
        target_compile_definitions(plat_common PRIVATE USE_SDL2_LIB)
        if(STATIC_BUILD AND TARGET SDL2::SDL2-static)
            target_link_libraries(86Box SDL2::SDL2-static)
        elseif(TARGET SDL2::SDL2)
            target_link_libraries(86Box SDL2::SDL2)
        else()
            target_link_libraries(86Box ${SDL2_LIBRARIES})
        endif()
    else()
        find_package(SDL3 REQUIRED)
        target_include_directories(plat_common PRIVATE ${SDL3_INCLUDE_DIRS})
        target_link_libraries(plat_common PRIVATE SDL3::Headers)
        if(STATIC_BUILD AND TARGET SDL3::SDL3-static)
            target_link_libraries(86Box SDL3::SDL3-static)
        elseif(TARGET SDL3::SDL3)
            target_link_libraries(86Box SDL3::SDL3)
        else()
            target_link_libraries(86Box ${SDL3_LIBRARIES})
        endif()
    endif()
    target_sources(plat_common PRIVATE joystick_sdl.c)
endif()
