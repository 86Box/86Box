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
# Authors: Cacodemon345
#          David Hrdlička, <hrdlickadavid@outlook.com>
#          Jasmine Iwanek, <jriwanek@gmail.com>
#
#          Copyright 2021      Cacodemon345.
#          Copyright 2021      David Hrdlička.
#          Copyright 2021      Andreas J. Reichel.
#          Copyright 2021-2024 Jasmine Iwanek.
#

add_library(plat OBJECT
    sdl_main.c
    sdl_plat.c
)

# Native dynamic loading; the Qt frontend uses QLibrary instead.
if(WIN32)
    target_sources(plat PRIVATE sdl_plat_win.c dynld_win.c)
else()
    target_sources(plat PRIVATE sdl_plat_unix.c dynld_posix.c)
endif()

if(NOT CPPTHREADS AND WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(86Box Threads::Threads)
endif()

if(SDL2)
    find_package(SDL2 REQUIRED)
    # Selects SDL2 in sdl_compat.h; directory-scoped, so only this frontend's targets get it
    add_compile_definitions(USE_SDL2_LIB)
    include_directories(${SDL2_INCLUDE_DIRS})
    if(STATIC_BUILD AND TARGET SDL2::SDL2-static)
        target_link_libraries(86Box SDL2::SDL2-static)
    elseif(TARGET SDL2::SDL2)
        target_link_libraries(86Box SDL2::SDL2)
    else()
        target_link_libraries(86Box ${SDL2_LIBRARIES})
    endif()
else()
    find_package(SDL3 REQUIRED)
    target_link_libraries(86Box SDL3::Headers)
    if(STATIC_BUILD AND TARGET SDL3::SDL3-static)
        target_link_libraries(86Box SDL3::SDL3-static)
    elseif(TARGET SDL3::SDL3)
        target_link_libraries(86Box SDL3::SDL3)
    else()
        target_link_libraries(86Box ${SDL3_LIBRARIES})
    endif()
endif()

option(USE_SDL_SHADER "Build SDL GLES2 shader pipeline" OFF)

add_library(ui OBJECT
    sdl_render.c
    sdl_cmd.c
    sdl_monitor.c
    sdl_ui_glue.c
)

# The ImGui UI layer (status bar and message boxes, later menus). Not to be
# confused with USE_SDL_UI, which marks any build of the SDL frontend.
if(SDL_UI)
    add_compile_definitions(USE_SDL_IMGUI_UI)
    target_sources(ui PRIVATE sdl_ui.cpp sdl_ui_menu.cpp sdl_ui_media.cpp sdl_ui_modal.cpp sdl_ui_sbar.cpp
        sdl_hotkey.c sdl_icons.cpp sdl_sbar.c)

    # The status bar's icons, shared with the Qt frontend.
    set(SDL_UI_ICONS
        active write_active write_protected record run pause
        cartridge cassette floppy_525 floppy_35
        cdrom cdr cdrw dvdrom dvdram pd hd_dvdrom bdrom
        rdisk zip jaz syquest mo tape md hard_disk network
        num_lock_on num_lock_off caps_lock_on caps_lock_off
        scroll_lock_on scroll_lock_off kana_lock_on kana_lock_off
    )
    list(TRANSFORM SDL_UI_ICONS REPLACE "(.+)" "${PROJECT_SOURCE_DIR}/src/qt/icons/\\1.ico")

    include(EmbedFile)
    add_library(sdl_icons OBJECT)
    embed_files(sdl_icons HEADER sdl_icons_embedded.h PREFIX sdl_icon_ LIST SDL_ICONS_LIST FILES ${SDL_UI_ICONS})
    target_link_libraries(ui sdl_icons)
    target_link_libraries(86Box sdl_icons)
endif()

if(USE_SDL_SHADER)
    target_compile_definitions(ui PRIVATE USE_SDL_SHADER_PIPELINE)

    find_library(GLESV2_LIBRARY GLESv2)
    find_path(GLESV2_INCLUDE_DIR GLES2/gl2.h)

    if(NOT GLESV2_LIBRARY OR NOT GLESV2_INCLUDE_DIR)
        message(FATAL_ERROR "USE_SDL_SHADER=ON requires GLESv2 and GLES2/gl2.h; use -DUSE_SDL_SHADER=OFF to build without the shader pipeline")
    endif()

    target_sources(ui PRIVATE sdl_shader.c)

    target_link_libraries(86Box ${GLESV2_LIBRARY})
    target_include_directories(ui PRIVATE ${GLESV2_INCLUDE_DIR})
endif()

target_sources(ui PRIVATE sdl_imgui.cpp sdl_osd.cpp)

# Build the SDL ImGui backend separately so AUTOMOC skips it.
set(OSD_DIR ${CMAKE_SOURCE_DIR}/src/osd)
if(SDL2)
    add_library(osd_backend OBJECT
        ${OSD_DIR}/imgui/imgui_impl_sdl2.cpp
    )
else()
    add_library(osd_backend OBJECT
        ${OSD_DIR}/imgui/imgui_impl_sdl3.cpp
    )
endif()

if(USE_SDL_SHADER)
    target_sources(osd_backend PRIVATE ${OSD_DIR}/imgui/imgui_impl_opengl3.cpp)
    target_compile_definitions(osd_backend PRIVATE IMGUI_IMPL_OPENGL_ES2)
else()
    if(SDL2)
        target_sources(osd_backend PRIVATE ${OSD_DIR}/imgui/imgui_impl_sdlrenderer2.cpp)
    else()
        target_sources(osd_backend PRIVATE ${OSD_DIR}/imgui/imgui_impl_sdlrenderer3.cpp)
    endif()
endif()

target_include_directories(osd_backend PRIVATE ${OSD_DIR}/imgui)
if(USE_SDL_SHADER)
    target_include_directories(osd_backend PRIVATE ${GLESV2_INCLUDE_DIR})
endif()
if(NOT SDL2)
    target_link_libraries(plat SDL3::Headers)
    target_link_libraries(ui SDL3::Headers)
    target_link_libraries(osd_backend SDL3::Headers)
endif()
target_link_libraries(86Box osd_backend)

target_include_directories(ui PRIVATE ${OSD_DIR} ${OSD_DIR}/imgui)

target_compile_definitions(plat PUBLIC _FILE_OFFSET_BITS=64)
target_link_libraries(plat ${CMAKE_DL_LIBS})

if(APPLE)
    target_sources(plat PRIVATE macOSXGlue.m)
endif()

if(WIN32)
    enable_language(RC)
    target_sources(86Box PUBLIC ../qt/86Box-qt.rc)

    # CMake 3.22 messed this up for clang/clang++
    # See https://gitlab.kitware.com/cmake/cmake/-/issues/22611
    if(MSVC OR (NOT MINGW AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.22))
        # MSVC linker adds its own manifest to the executable, which fails if
        # we include ours in 86Box.rc. We therefore need to pass the manifest
        # directly as as a source file, so the linker can use that instead.
        set_property(SOURCE ../qt/86Box-qt.rc DIRECTORY .. PROPERTY COMPILE_DEFINITIONS NO_INCLUDE_MANIFEST)
        target_sources(86Box PRIVATE ../qt/86Box.manifest)
    endif()

    if (MINGW)
        add_compile_definitions(NTDDI_VERSION=0x06010000)
    endif()
endif()
