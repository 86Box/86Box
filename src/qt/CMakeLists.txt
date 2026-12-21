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
#          Jasmine Iwanek, <jriwanek@gmail.com>
#
#          Copyright 2020-2021 David Hrdlička.
#          Copyright 2024      Jasmine Iwanek.

option(EXPANSION_BLOCK_DIAGRAM "Use a functional diagram instead of physical footprints in Expansion settings" OFF)
option(EXPANSION_CALLOUTS "Label the physical expansion board with component callouts" ON)
if(EXPANSION_BLOCK_DIAGRAM)
    set_property(SOURCE qt_settingsexpansion.cpp APPEND PROPERTY COMPILE_DEFINITIONS EXPANSION_BLOCK_DIAGRAM)
elseif(EXPANSION_CALLOUTS)
    set_property(SOURCE qt_settingsexpansion.cpp qt_preferencesgeneral.cpp APPEND PROPERTY COMPILE_DEFINITIONS EXPANSION_CALLOUTS)
endif()

# Find includes in corresponding build directories
set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (USE_QT6)
    set(QT_MAJOR 6)
else()
    set(QT_MAJOR 5)
endif()

if (QT6_FORCE_DYNAMIC)
    set(QT_STATIC OFF)
else()
    set(QT_STATIC ${STATIC_BUILD})
endif()

if(QT_STATIC AND MINGW)
    set(CMAKE_PREFIX_PATH "$ENV{MSYSTEM_PREFIX}/qt${QT_MAJOR}-static")
endif()

if(VCPKG_TOOLCHAIN AND VCPKG_USE_HOST_TOOLS)
    set(QT_HOST_PATH "${VCPKG_INSTALLED_DIR}/${VCPKG_HOST_TRIPLET}/tools/Qt${QT_MAJOR}")
    set(QT_HOST_PATH_CMAKE_DIR ${VCPKG_INSTALLED_DIR}/${VCPKG_HOST_TRIPLET})
    set(Qt${QT_MAJOR}LinguistTools_ROOT ${QT_HOST_PATH_CMAKE_DIR})
endif()

# CMake is a bitch and calls the Harfbuzz config twice on MinGW + Qt6
# if config mode is preferred :)
set(CMAKE_FIND_PACKAGE_PREFER_CONFIG OFF)

find_package(Threads REQUIRED)
find_package(Qt${QT_MAJOR} COMPONENTS Core Widgets Network OpenGL Gui REQUIRED)
find_package(Qt${QT_MAJOR}LinguistTools REQUIRED NO_CMAKE_FIND_ROOT_PATH)

# Keep resource paths stable for saved layouts. Build the pack with the
# host rcc so this also works when cross-compiling.
if(USE_QT6)
    qt6_add_binary_resources(expansion_art expansion.qrc DESTINATION "${board_pack}")
else()
    qt5_add_binary_resources(expansion_art expansion.qrc DESTINATION "${board_pack}")
endif()
add_dependencies(86Box expansion_art)
if(APPLE AND CMAKE_MACOSX_BUNDLE)
    add_custom_target(copy_expansion_layouts
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:86Box>/Resources/assets/expansion"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/expansion" "$<TARGET_BUNDLE_CONTENT_DIR:86Box>/Resources/assets/expansion"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/artwork/cards.json" "$<TARGET_BUNDLE_CONTENT_DIR:86Box>/Resources/assets/cards.json"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/artwork/drives.json" "$<TARGET_BUNDLE_CONTENT_DIR:86Box>/Resources/assets/drives.json"
        VERBATIM)
    add_dependencies(86Box copy_expansion_layouts)
else()
    if(CMAKE_CONFIGURATION_TYPES)
        add_custom_target(copy_expansion_art
            COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/../$<CONFIG>"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${board_pack}" "${CMAKE_CURRENT_BINARY_DIR}/../$<CONFIG>/86Box-expansion.rcc"
            DEPENDS expansion_art VERBATIM)
        add_dependencies(86Box copy_expansion_art)
    endif()
    add_custom_target(copy_expansion_layouts
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/../assets/expansion"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/expansion" "${CMAKE_CURRENT_BINARY_DIR}/../assets/expansion"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/artwork/cards.json" "${CMAKE_CURRENT_BINARY_DIR}/../assets/cards.json"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/artwork/drives.json" "${CMAKE_CURRENT_BINARY_DIR}/../assets/drives.json"
        VERBATIM)
    if(CMAKE_CONFIGURATION_TYPES)
        add_custom_command(TARGET copy_expansion_layouts POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/../$<CONFIG>/assets/expansion"
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/expansion" "${CMAKE_CURRENT_BINARY_DIR}/../$<CONFIG>/assets/expansion"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/artwork/cards.json" "${CMAKE_CURRENT_BINARY_DIR}/../$<CONFIG>/assets/cards.json"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/artwork/drives.json" "${CMAKE_CURRENT_BINARY_DIR}/../$<CONFIG>/assets/drives.json"
            VERBATIM)
    endif()
    add_dependencies(86Box copy_expansion_layouts)
    if(WIN32)
        install(FILES "${board_pack}" DESTINATION ".")
        install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/expansion" DESTINATION "assets")
        install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/artwork/cards.json" DESTINATION "assets")
        install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/artwork/drives.json" DESTINATION "assets")
    else()
        include(GNUInstallDirs)
        install(FILES "${board_pack}" DESTINATION "${CMAKE_INSTALL_BINDIR}")
        install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/expansion" DESTINATION "${CMAKE_INSTALL_DATADIR}/${CMAKE_PROJECT_NAME}/assets")
        install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/artwork/cards.json" DESTINATION "${CMAKE_INSTALL_DATADIR}/${CMAKE_PROJECT_NAME}/assets")
        install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/artwork/drives.json" DESTINATION "${CMAKE_INSTALL_DATADIR}/${CMAKE_PROJECT_NAME}/assets")
    endif()
endif()

if(APPLE AND MOLTENVK)
    include(CheckCXXSourceCompiles)
    set(CMAKE_REQUIRED_LIBRARIES Qt${QT_MAJOR}::Gui)
    unset(QT_HAS_VULKAN CACHE)
    check_cxx_source_compiles("#include <QtGui/qtguiglobal.h>
#if !QT_CONFIG(vulkan)
#error Qt was built without Vulkan support
#endif
int main() { return 0; }
" QT_HAS_VULKAN)
    unset(CMAKE_REQUIRED_LIBRARIES)

    if(NOT QT_HAS_VULKAN)
        message(FATAL_ERROR "MOLTENVK requires Qt to be built with Vulkan support (QT_CONFIG(vulkan)). Rebuild Qt with Vulkan enabled or configure with -DMOLTENVK=OFF.")
    endif()
endif()

if(USE_QT6)
    set(QT_NO_PRIVATE_MODULE_WARNING ON)
    if(USE_QT6_BELOW10)
        find_package(Qt6 COMPONENTS Gui)
    else()
        find_package(Qt6 COMPONENTS GuiPrivate)
    endif()
else()
    include_directories(${Qt5Gui_PRIVATE_INCLUDE_DIRS})
endif()

# The MSYS2 static Qt 6 finds its third-party libraries through CMake
# modules that don't know about their static dependencies, so append
# those to the imported targets to keep them after the library itself
# on the link line.
if(QT_STATIC AND MINGW AND USE_QT6)
    find_package(PkgConfig REQUIRED)
    if(TARGET TIFF::TIFF)
        pkg_check_modules(LIBTIFF libtiff-4)
        set_property(TARGET TIFF::TIFF APPEND PROPERTY INTERFACE_LINK_LIBRARIES ${LIBTIFF_STATIC_LIBRARIES})
    endif()
    if(TARGET OpenSSL::Crypto)
        pkg_check_modules(LIBCRYPTO libcrypto)
        set_property(TARGET OpenSSL::Crypto APPEND PROPERTY INTERFACE_LINK_LIBRARIES ${LIBCRYPTO_STATIC_LIBRARIES})
    endif()
endif()

# TODO: Is this the correct way to do this, and is it required on any
# other platforms or with Qt 5?
if(APPLE AND USE_QT6 AND VCPKG_TOOLCHAIN)
    find_package(Qt6Gui/Qt6QCocoaIntegrationPlugin REQUIRED)
    find_package(Qt6Widgets/Qt6QMacStylePlugin REQUIRED)
    find_package(Qt6Gui/Qt6QICOPlugin REQUIRED)
    find_package(Qt6Gui/Qt6QICNSPlugin REQUIRED)
endif()

if (UNIX)
    find_path(HAS_VDE "libvdeplug.h" PATHS ${VDE_INCLUDE_DIR} "/usr/include /usr/local/include" "/opt/homebrew/include" )
    if(HAS_VDE)
        find_library(VDE_LIB vdeplug)
        if (NOT VDE_LIB)
            message(WARNING "Could not find VDE. The library will not be bundled and any related features will be disabled.")
        else()
            add_compile_definitions(HAS_VDE)
        endif()
    endif()
endif()
if (UNIX AND NOT APPLE) # Support for TAP on Linux and BSD, supposedly.
    find_path(HAS_TAP "linux/if_tun.h" PATHS ${TAP_INCLUDE_DIR} "/usr/include /usr/local/include" "/opt/homebrew/include" )
    if(HAS_TAP)
        add_compile_definitions(HAS_TAP)
    else()
        message(WARNING "TAP support not available. Are you on some BSD?")
    endif()
endif()

add_library(plat STATIC
    qt.c
    qt_main.cpp
    qt_platform.cpp
)

add_library(ui STATIC
    qt_ui.cpp

    qt_mainwindow.cpp
    qt_mainwindow.hpp
    qt_mainwindow.ui
    qt_machinestatus.cpp
    qt_machinestatus.hpp
    qt_mediamenu.cpp
    qt_mediamenu.hpp
    qt_rendererstack.cpp
    qt_rendererstack.hpp
    qt_rendererstack.ui
    qt_renderercommon.cpp
    qt_renderercommon.hpp
    qt_softwarerenderer.cpp
    qt_softwarerenderer.hpp
    qt_openglrenderer.cpp
    qt_openglrenderer.hpp
    qt_glsl_parser.cpp
    qt_about.cpp
    qt_about.hpp

    qt_pageddialog.cpp
    qt_pageddialog.hpp
    qt_pageddialog.ui

    qt_preferences.cpp
    qt_preferences.hpp

    qt_preferencesgeneral.cpp
    qt_preferencesgeneral.hpp
    qt_preferencesgeneral.ui
    qt_preferencesemulator.cpp
    qt_preferencesemulator.hpp
    qt_preferencesemulator.ui
    qt_preferencesvideoinput.cpp
    qt_preferencesvideoinput.hpp
    qt_preferencessound.cpp
    qt_preferencessound.hpp
    qt_preferencessound.ui
    qt_preferencesinput.cpp
    qt_preferencesinput.hpp
    qt_preferencesinput.ui
    qt_preferenceskeybindings.cpp
    qt_preferenceskeybindings.hpp
    qt_preferenceskeybindings.ui
    qt_preferencesmanager.cpp
    qt_preferencesmanager.hpp
    qt_preferencesmanager.ui

    qt_settings.cpp
    qt_settings.hpp
    qt_settingsexpansion.cpp
    qt_settingsexpansion.hpp
    qt_expansion_layout.cpp
    qt_expansion_layout.hpp

    qt_machine_selector.cpp
    qt_machine_selector.hpp
    qt_settingsmachine.cpp
    qt_settingsmachine.hpp
    qt_settingsmachine.ui
    qt_settingsdisplay.cpp
    qt_inputgraph.cpp
    qt_settingsinputrouting.cpp
    qt_settingsinputrouting.hpp
    qt_recording.hpp
    qt_recording.cpp
    qt_recording_options.cpp
    qt_video_output.hpp
    qt_video_output.cpp
    qt_settingsdisplay.hpp
    qt_settingsdisplay.ui
    qt_settingsinput.cpp
    qt_settingsinput.hpp
    qt_settingsinput.ui
    qt_settingssound.cpp
    qt_settingssound.hpp
    qt_settingssound.ui
    qt_settingsnetwork.cpp
    qt_settingsnetwork.hpp
    qt_settingsnetwork.ui

    qt_slirpforwardingdialog.cpp
    qt_slirpforwardingdialog.hpp
    qt_settingsports.cpp
    qt_settingsports.hpp
    qt_settingsports.ui
    qt_settingsstoragecontrollers.cpp
    qt_settingsstoragecontrollers.hpp
    qt_settingsstoragecontrollers.ui
    qt_settingsharddisks.cpp
    qt_settingsharddisks.hpp
    qt_settingsharddisks.ui
    qt_settingsfloppycdrom.cpp
    qt_settingsfloppycdrom.hpp
    qt_settingsfloppycdrom.ui
    qt_settingsotherremovable.cpp
    qt_settingsotherremovable.hpp
    qt_settingsotherremovable.ui
    qt_settingsotherperipherals.cpp
    qt_settingsotherperipherals.hpp
    qt_settingsotherperipherals.ui
    qt_settingspcmcia.cpp
    qt_settingspcmcia.hpp
    qt_pccard_menu.cpp
    qt_pccard_menu.hpp
    qt_settings_bus_tracking.cpp
    qt_settings_bus_tracking.hpp
    qt_settings_completer.cpp
    qt_settings_completer.hpp

    qt_deviceconfig.cpp
    qt_deviceconfig.hpp
    qt_deviceconfig.ui
    qt_deviceconfig_pc98_118.cpp
    qt_deviceconfig_pc98_118.hpp
    qt_joystickconfiguration.cpp
    qt_joystickconfiguration.hpp
    qt_joystickconfiguration.ui
    qt_keybind.cpp
    qt_keybind.hpp
    qt_keybind.ui
    qt_singlekeyseqedit.cpp
    qt_singlekeyseqedit.hpp

    qt_elidingcombobox.cpp
    qt_elidingcombobox.hpp

    qt_filefield.cpp
    qt_filefield.hpp
    qt_filefield.ui
    qt_newfloppydialog.cpp
    qt_newfloppydialog.hpp
    qt_newfloppydialog.ui

    qt_newflashdialog.cpp
    qt_newflashdialog.hpp
    qt_harddiskdialog.cpp
    qt_harddiskdialog.hpp
    qt_harddiskdialog.ui

    qt_drive_list.cpp
    qt_drivetreeview.cpp
    qt_drivetreeview.hpp
    qt_expansion_tree.cpp
    qt_expansion_tree.hpp
    qt_expansion_treebinding.cpp
    qt_expansion_treebinding.hpp
    qt_drive_list.hpp
    qt_harddrive_common.cpp
    qt_harddrive_common.hpp
    qt_models_common.cpp
    qt_models_common.hpp

    qt_specifydimensions.h
    qt_specifydimensions.cpp
    qt_specifydimensions.ui
    qt_soundgain.hpp
    qt_soundgain.cpp
    qt_soundgain.ui

    qt_fmradiodialog.hpp
    qt_fmradiodialog.cpp

    qt_tvstationsdialog.hpp
    qt_tvstationsdialog.cpp

    qt_midilcd.hpp
    qt_midilcd.cpp
    qt_softkeyboard.hpp
    qt_softkeyboard_layouts.cpp
    qt_softkeyboard.cpp

    qt_styleoverride.cpp
    qt_styleoverride.hpp
    qt_util.hpp
    qt_util.cpp
    qt_video_input.hpp
    qt_video_input.cpp
    qt_video_input_graph.cpp

    qt_unixmanagerfilter.cpp
    qt_unixmanagerfilter.hpp

    qt_vulkanwindowrenderer.hpp
    qt_vulkanwindowrenderer.cpp

    qt_busdevicelist.hpp
    qt_busdevicelist.cpp
    qt_busdevicelist.ui

    qt_memoryviewer.hpp
    qt_memoryviewer.cpp
    qt_disasm.hpp
    qt_disasm.cpp

    qt_mediahistorymanager.cpp
    qt_mediahistorymanager.hpp

    qt_downloader.cpp
    qt_downloader.hpp

    qt_vmmanager_clientsocket.cpp
    qt_vmmanager_clientsocket.hpp
    qt_vmmanager_serversocket.cpp
    qt_vmmanager_serversocket.hpp
    qt_vmmanager_protocol.cpp
    qt_vmmanager_protocol.hpp
    qt_vmmanager_details.hpp
    qt_vmmanager_details.cpp
    qt_vmmanager_details.ui
    qt_vmmanager_addmachine.cpp
    qt_vmmanager_import.cpp
    qt_vmmanager_hardware.cpp
    qt_vmmanager_addmachine.hpp
    qt_vmmanager_detailsection.cpp
    qt_vmmanager_detailsection.hpp
    qt_vmmanager_detailsection.ui
    qt_vmmanager_listviewdelegate.hpp
    qt_vmmanager_listviewdelegate.cpp
    qt_vmmanager_main.hpp
    qt_vmmanager_main.cpp
    qt_vmmanager_library.cpp
    qt_vmmanager_main.ui
    qt_vmmanager_model.cpp
    qt_vmmanager_model.hpp
    qt_vmmanager_system.cpp
    qt_vmmanager_system.hpp
    qt_vmmanager_config.cpp
    qt_vmmanager_config.hpp
    qt_vmmanager_mainwindow.cpp
    qt_vmmanager_mainwindow.hpp
    qt_vmmanager_mainwindow.ui

    ../qt_resources.qrc

    qt_openglshadermanagerdialog.hpp
    qt_openglshadermanagerdialog.cpp
    qt_openglshadermanagerdialog.ui

    qt_openglshaderconfig.hpp
    qt_openglshaderconfig.cpp
    qt_openglshaderconfig.ui

    qt_vulkanshadermanagerdialog.hpp
    qt_vulkanshadermanagerdialog.cpp
    qt_vulkanshadermanagerdialog.ui

    qt_vulkanshaderconfig.hpp
    qt_vulkanshaderconfig.cpp
    qt_vulkanshaderconfig.ui

    qt_slangp.hpp

    qt_iconindicators.hpp
    qt_iconindicators.cpp
    qt_cgasettingsdialog.hpp
    qt_cgasettingsdialog.cpp
    qt_cgasettingsdialog.ui
)

# Build the Qt ImGui backend separately so AUTOMOC skips it.
set(OSD_DIR ${CMAKE_SOURCE_DIR}/src/osd)

find_path(Vulkan_INCLUDE_DIRS NAMES vulkan/vulkan.h)
if(NOT Vulkan_INCLUDE_DIRS)
    message(FATAL_ERROR "Vulkan headers (vulkan/vulkan.h) not found")
endif()

if(RDV2X_DEBUG_MENU AND RDV2X_FOUNDATION AND RDV2X_REGISTER_RESEARCH_CARDS)
    target_compile_definitions(ui PRIVATE RDV2X_DEBUG_MENU)
endif()

add_library(osd_backend OBJECT ${OSD_DIR}/imgui/imgui_impl_opengl3.cpp ${OSD_DIR}/imgui/imgui_impl_vulkan.cpp)
set_target_properties(osd_backend PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_include_directories(osd_backend PRIVATE ${OSD_DIR}/imgui ${Vulkan_INCLUDE_DIRS})
target_link_libraries(86Box osd_backend)

# The memory viewer's disassembler, Zydis, from its copy in zydis/.
if(DISASM)
    add_subdirectory(zydis)
    target_compile_definitions(ui PRIVATE USE_DISASM)
    target_link_libraries(ui PRIVATE zydis)
endif()

target_sources(ui PRIVATE qt_osd.cpp qt_osd.hpp qt_osd_raster.cpp qt_osd_raster.hpp)
target_include_directories(ui PRIVATE ${OSD_DIR} ${OSD_DIR}/imgui)

if(EMU_BUILD_NUM)
    add_compile_definitions(UPDATE_CHECK)
    target_sources(ui PRIVATE
        qt_updatecheck.cpp
        qt_updatecheck.hpp
        qt_updatecheckdialog.cpp
        qt_updatecheckdialog.hpp
        qt_updatecheckdialog.ui
        qt_updatedetails.cpp
        qt_updatedetails.hpp
        qt_updatedetails.ui
    )
endif()

if(DISCORD)
    target_sources(ui PRIVATE
        qt_vmmanager_discord.cpp
        qt_vmmanager_discord.hpp
        qt_vmmanager_discordclient.cpp
        qt_vmmanager_discordclient.hpp
    )
endif()

if(RTMIDI)
    target_compile_definitions(ui PRIVATE USE_RTMIDI)
endif()

if(WIN32)
    enable_language(RC)
    target_sources(86Box PUBLIC 86Box-qt.rc)
    # winmm: qt_main.cpp sets the timer resolution with timeBeginPeriod; RtMidi used to bring it in.
    target_link_libraries(86Box dwmapi SetupAPI winmm)

    # CMake 3.22 messed this up for clang/clang++
    # See https://gitlab.kitware.com/cmake/cmake/-/issues/22611
    if(MSVC OR (NOT MINGW AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.22))
        # MSVC linker adds its own manifest to the executable, which fails if
        # we include ours in 86Box.rc. We therefore need to pass the manifest
        # directly as as a source file, so the linker can use that instead.
        set_property(SOURCE 86Box-qt.rc DIRECTORY .. PROPERTY COMPILE_DEFINITIONS NO_INCLUDE_MANIFEST)
        target_sources(86Box PRIVATE 86Box.manifest)
    endif()

    if (MINGW)
        add_compile_definitions(NTDDI_VERSION=0x06010000)
    endif()
endif()

if (APPLE)
    target_sources(ui PRIVATE macos_event_filter.mm)
    if(MOLTENVK)
        find_path(MOLTENVK_INCLUDE "vulkan/vulkan.h" PATHS "/opt/homebrew/opt/molten-vk/libexec/include" "/usr/local/opt/molten-vk/libexec/include" ${MOLTENVK_INCLUDE_DIR})
        if (NOT MOLTENVK_INCLUDE)
            message(FATAL_ERROR "Could not find vulkan/vulkan.h. If the headers are installed please use -DMOLTENVK_INCLUDE_DIR=/path/to/headers")
        endif()
        target_include_directories(ui PRIVATE ${MOLTENVK_INCLUDE})
        find_library(MOLTENVK_LIB MoltenVK)
        if (NOT MOLTENVK_LIB)
            message(FATAL_ERROR "Could not find MoltenVK library")
        endif()
    endif()
endif()

if (WIN32)
    target_sources(ui PRIVATE
        qt_winrawinputfilter.hpp
        qt_winrawinputfilter.cpp
        qt_winmanagerfilter.hpp
        qt_winmanagerfilter.cpp
    )
endif()

target_link_libraries(plat PRIVATE
    Qt${QT_MAJOR}::Widgets
    Qt${QT_MAJOR}::Gui
    Qt${QT_MAJOR}::Network
    Threads::Threads
)

target_link_libraries(ui PRIVATE
    Qt${QT_MAJOR}::Widgets
    Qt${QT_MAJOR}::Gui
    Qt${QT_MAJOR}::OpenGL
    Qt${QT_MAJOR}::Network
    Threads::Threads
)

if (LIBRASHADER)
    target_compile_definitions(plat PRIVATE LIBRA_RUNTIME_VULKAN)
    target_compile_definitions(ui PRIVATE LIBRA_RUNTIME_VULKAN)
    if (LIBRASHADER_STATIC)
        if (LIBRASHADER_STATIC_FIND_LIB)
            find_library(LIBRASHADER_STATIC_LIB liblibrashader_capi.a REQUIRED)
            target_link_libraries(ui PRIVATE "${LIBRASHADER_STATIC_LIB}" ntdll userenv synchronization)
        else()
            target_link_libraries(ui PRIVATE librashader_capi)
        endif()
        target_compile_definitions(plat PRIVATE LIBRASHADER_STATIC)
        target_compile_definitions(ui PRIVATE LIBRASHADER_STATIC)
    endif()
endif()

if(WIN32)
    if(STATIC_BUILD)
        # needed for static builds
        if(TARGET Qt${QT_MAJOR}::QModernWindowsStylePlugin)
            # Qt 6.7 renamed the windowsvista style plugin
            set(QT_WINDOWS_STYLE_PLUGIN Qt${QT_MAJOR}::QModernWindowsStylePlugin)
        else()
            set(QT_WINDOWS_STYLE_PLUGIN Qt${QT_MAJOR}::QWindowsVistaStylePlugin)
        endif()
        set(QT_IMAGE_PLUGINS Qt${QT_MAJOR}::QICOPlugin)
        if(TARGET Qt${QT_MAJOR}::QGifPlugin)
            list(APPEND QT_IMAGE_PLUGINS Qt${QT_MAJOR}::QGifPlugin)
            target_compile_definitions(ui PRIVATE HAVE_QT_GIF_PLUGIN)
        endif()
        if(TARGET Qt${QT_MAJOR}::QJpegPlugin)
            list(APPEND QT_IMAGE_PLUGINS Qt${QT_MAJOR}::QJpegPlugin)
            target_compile_definitions(ui PRIVATE HAVE_QT_JPEG_PLUGIN)
        endif()
        qt_import_plugins(plat INCLUDE Qt${QT_MAJOR}::QWindowsIntegrationPlugin ${QT_IMAGE_PLUGINS} ${QT_WINDOWS_STYLE_PLUGIN})
        if(AUTOMATION)
            # Headless automation selects QT_QPA_PLATFORM=offscreen. Static
            # Windows builds must import it explicitly, like the native QPA.
            target_link_libraries(plat PRIVATE Qt${QT_MAJOR}::QOffscreenIntegrationPlugin)
        endif()
    else()
        if(USE_QT6)
            install(CODE "
                get_filename_component(CMAKE_INSTALL_PREFIX_ABSOLUTE \${CMAKE_INSTALL_PREFIX} ABSOLUTE)
                execute_process(
                    COMMAND $<TARGET_FILE:Qt${QT_MAJOR}::windeployqt>
                    \"\${CMAKE_INSTALL_PREFIX_ABSOLUTE}/$<TARGET_FILE_NAME:86Box>\")
            ")
        else()
            find_program(WINDEPLOYQT_EXECUTABLE windeployqt)
            if(WINDEPLOYQT_EXECUTABLE)
                install(CODE "
                    get_filename_component(CMAKE_INSTALL_PREFIX_ABSOLUTE \${CMAKE_INSTALL_PREFIX} ABSOLUTE)
                    execute_process(
                        COMMAND ${WINDEPLOYQT_EXECUTABLE}
                        \"\${CMAKE_INSTALL_PREFIX_ABSOLUTE}/$<TARGET_FILE_NAME:86Box>\")
                ")
            endif()
        endif()

        # The Qt plugins live in the vcpkg tree rather than next to the
        # binary, so point Qt at them to make the build tree runnable
        # without going through `cmake --install` first.
        if(VCPKG_TOOLCHAIN)
            file(GENERATE
                OUTPUT "$<TARGET_FILE_DIR:86Box>/qt.conf"
                CONTENT "[Paths]\nPlugins = ${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}$<$<CONFIG:Debug>:/debug>/Qt${QT_MAJOR}/plugins\n")
        endif()
    endif()
endif()

# loads a macro to install Qt5 plugins on macOS
# based on https://stackoverflow.com/questions/35612687/cmake-macos-x-bundle-with-bundleutiliies-for-qt-application
macro(install_qt5_plugin _qt_plugin_name _runtime_plugins_var _prefix)
    get_target_property(_qt_plugin_path "${_qt_plugin_name}" LOCATION)
    get_filename_component(_qt_plugin_path "${_qt_plugin_path}" REALPATH) #adds a check to resolve any dylib symlinks so that the plugin is correctly copied to the bundle
    if(EXISTS "${_qt_plugin_path}")
        get_filename_component(_qt_plugin_file "${_qt_plugin_path}" NAME)
        get_filename_component(_qt_plugin_type "${_qt_plugin_path}" PATH)
        get_filename_component(_qt_plugin_type "${_qt_plugin_type}" NAME)
        set(_qt_plugin_dest "${_prefix}/PlugIns/${_qt_plugin_type}")
        install(FILES "${_qt_plugin_path}" DESTINATION "${_qt_plugin_dest}")
        list(APPEND ${_runtime_plugins_var} "\${CMAKE_INSTALL_PREFIX_ABSOLUTE}/${_qt_plugin_dest}/${_qt_plugin_file}")
    else()
        message(FATAL_ERROR "QT plugin ${_qt_plugin_name} not found")
    endif()
endmacro()

macro(install_bundle_library _library_path _installed_name _runtime_plugins_var _prefix)
    if(EXISTS "${_library_path}")
        file(REAL_PATH "${_library_path}" _lib_resolved)
        if(EXISTS "${_lib_resolved}")
            install(FILES "${_lib_resolved}" DESTINATION "${_prefix}" RENAME "${_installed_name}")
            list(APPEND ${_runtime_plugins_var} "\${CMAKE_INSTALL_PREFIX_ABSOLUTE}/${_prefix}/${_installed_name}")
        else()
            message(WARNING "Library ${_installed_name} will not be bundled: The library was found but could not be resolved.")
        endif()
    else()
        message(STATUS "Library ${_installed_name} was not found - skipping")
    endif()
endmacro()

if (APPLE AND CMAKE_MACOSX_BUNDLE)
    set(prefix "86Box.app/Contents")
    set(INSTALL_RUNTIME_DIR "${prefix}/MacOS")
    set(INSTALL_CMAKE_DIR "${prefix}/Resources")
    set(INSTALL_LIB_DIR "${prefix}/Frameworks")

    # using the install_qt5_plugin to add Qt plugins into the macOS app bundle
    install_qt5_plugin("Qt${QT_MAJOR}::QCocoaIntegrationPlugin" RUNTIME_PLUGINS ${prefix})
    install_qt5_plugin("Qt${QT_MAJOR}::QMacStylePlugin" RUNTIME_PLUGINS ${prefix})
    install_qt5_plugin("Qt${QT_MAJOR}::QICOPlugin" RUNTIME_PLUGINS ${prefix})
    install_qt5_plugin("Qt${QT_MAJOR}::QICNSPlugin" RUNTIME_PLUGINS ${prefix})

    # Install libraries that are loaded at runtime and not linked
    install_bundle_library("${GHOSTSCRIPT_LIB}" "libgs.dylib" RUNTIME_PLUGINS ${INSTALL_LIB_DIR})
    install_bundle_library("${VDE_LIB}" "libvdeplug.dylib" RUNTIME_PLUGINS ${INSTALL_LIB_DIR})
    install_bundle_library("${MOLTENVK_LIB}" "libVulkan.dylib" RUNTIME_PLUGINS ${INSTALL_LIB_DIR})

    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/qt.conf"
        "[Paths]\nPlugins = PlugIns\n")
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/qt.conf"
        DESTINATION "${INSTALL_CMAKE_DIR}")

    # Path used for searching by FIND_XXX(), with appropriate suffixes added
    if(CMAKE_PREFIX_PATH)
        foreach(dir ${CMAKE_PREFIX_PATH})
            list(APPEND DIRS "${dir}/bin" "${dir}/lib")
        endforeach()
    endif()

    # Append Qt's lib folder which is two levels above Qt*Widgets_DIR
    list(APPEND DIRS "${Qt${QT_MAJOR}Widgets_DIR}/../..")

    include(InstallRequiredSystemLibraries)

    install(CODE "
        include(BundleUtilities)
        get_filename_component(CMAKE_INSTALL_PREFIX_ABSOLUTE \$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX} ABSOLUTE)
        fixup_bundle(\"\${CMAKE_INSTALL_PREFIX_ABSOLUTE}/86Box.app\" \"${RUNTIME_PLUGINS}\" \"${DIRS}\")
        execute_process(
            COMMAND ${CMAKE_INSTALL_NAME_TOOL} -add_rpath \"@executable_path/../Frameworks/\"
            \"\${CMAKE_INSTALL_PREFIX_ABSOLUTE}/${INSTALL_RUNTIME_DIR}/86Box\")
        ")
endif()

if (UNIX AND NOT APPLE AND NOT HAIKU)
    target_sources(ui PRIVATE x11_util.c)
    target_link_libraries(plat PRIVATE ${CMAKE_DL_LIBS})

    find_package(X11 REQUIRED)
    target_link_libraries(ui PRIVATE X11::X11 X11::Xi)
    target_sources(ui PRIVATE evdev_keyboard.cpp xinput2_mouse.cpp)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LIBEVDEV IMPORTED_TARGET libevdev)
    if (LIBEVDEV_FOUND AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_compile_definitions(ui PRIVATE EVDEV_INPUT)
        target_link_libraries(ui PUBLIC PkgConfig::LIBEVDEV)
        target_sources(ui PRIVATE evdev_mouse.cpp)
    endif()
    pkg_check_modules(XKBCOMMON IMPORTED_TARGET xkbcommon)
    if (XKBCOMMON_FOUND)
        target_compile_definitions(ui PRIVATE XKBCOMMON)
        target_link_libraries(ui PUBLIC PkgConfig::XKBCOMMON)
        target_sources(ui PRIVATE xkbcommon_keyboard.cpp)

        if (X11_xcb_FOUND)
            pkg_check_modules(XKBCOMMON_X11 IMPORTED_TARGET xkbcommon-x11)
            if (XKBCOMMON_X11_FOUND)
                target_compile_definitions(ui PRIVATE XKBCOMMON_X11)
                target_link_libraries(ui PRIVATE X11::xcb PUBLIC PkgConfig::XKBCOMMON_X11)
                target_sources(ui PRIVATE xkbcommon_x11_keyboard.cpp)
                set(QT_PRIVATE_HEADERS ON)
            endif()
        endif()
    endif()

    # Wayland client protocols. wayland-scanner and the wayland-client
    # pkg-config file both ship with wayland itself.
    pkg_check_modules(WAYLAND_CLIENT IMPORTED_TARGET wayland-client)
    find_program(WAYLAND_SCANNER_EXECUTABLE NAMES wayland-scanner)
    if (WAYLAND_CLIENT_FOUND AND WAYLAND_SCANNER_EXECUTABLE)
        set(WL_SOURCE_VAR)
        foreach(_wl_proto relative-pointer-unstable-v1
                          pointer-constraints-unstable-v1
                          keyboard-shortcuts-inhibit-unstable-v1)
            set(_wl_xml ${CMAKE_SOURCE_DIR}/wl_protocols/${_wl_proto}.xml)
            set(_wl_hdr ${CMAKE_CURRENT_BINARY_DIR}/wayland-${_wl_proto}-client-protocol.h)
            set(_wl_src ${CMAKE_CURRENT_BINARY_DIR}/wayland-${_wl_proto}-protocol.c)
            add_custom_command(OUTPUT ${_wl_hdr}
                COMMAND ${WAYLAND_SCANNER_EXECUTABLE} client-header ${_wl_xml} ${_wl_hdr}
                DEPENDS ${_wl_xml} VERBATIM)
            add_custom_command(OUTPUT ${_wl_src}
                COMMAND ${WAYLAND_SCANNER_EXECUTABLE} public-code ${_wl_xml} ${_wl_src}
                DEPENDS ${_wl_xml} ${_wl_hdr} VERBATIM)
            set_property(SOURCE ${_wl_hdr} ${_wl_src} PROPERTY SKIP_AUTOMOC ON)
            list(APPEND WL_SOURCE_VAR ${_wl_hdr} ${_wl_src})
        endforeach()
        target_link_libraries(ui PRIVATE PkgConfig::WAYLAND_CLIENT)
        target_include_directories(ui PRIVATE ${CMAKE_CURRENT_BINARY_DIR} ${Qt${QT_MAJOR}Gui_PRIVATE_INCLUDE_DIRS})
        target_sources(ui PRIVATE ${WL_SOURCE_VAR} wl_mouse.cpp)
        if (XKBCOMMON_FOUND)
            target_sources(ui PRIVATE xkbcommon_wl_keyboard.cpp)
        endif()
        target_compile_definitions(ui PRIVATE WAYLAND)
        set(QT_PRIVATE_HEADERS ON)
    else()
        message(WARNING "Wayland client development files not found; Wayland mouse capture will be disabled.")
    endif()

    # Add private headers for Qt5 if required.
    if (DEFINED QT_PRIVATE_HEADERS)
        find_package(Qt${QT_MAJOR}Gui)
        if (Qt${QT_MAJOR}Gui_FOUND)
            include_directories(${Qt${QT_MAJOR}Gui_PRIVATE_INCLUDE_DIRS})
        endif()
    endif()
endif()

option(EMBED_QTBASE_TRANSLATIONS "Embed the base Qt translations into the executable" ON)

if (EMBED_QTBASE_TRANSLATIONS)
    # Get the Qt translations directory
    get_target_property(QT_QMAKE_EXECUTABLE Qt${QT_MAJOR}::qmake IMPORTED_LOCATION)
    execute_process(COMMAND ${QT_QMAKE_EXECUTABLE} -query QT_INSTALL_TRANSLATIONS OUTPUT_VARIABLE QT_TRANSLATIONS_DIR OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(QT_STATIC AND MINGW AND USE_QT6)
        # Workaround for incorrect translations path of MSYS2's static Qt 6
        string(REGEX REPLACE "-static/translations$" "-static/share/qt${QT_MAJOR}/translations" QT_TRANSLATIONS_DIR_REAL ${QT_TRANSLATIONS_DIR})
        set(QT_TRANSLATIONS_DIR "${QT_TRANSLATIONS_DIR_REAL}")
        unset(QT_TRANSLATIONS_DIR_REAL)
    endif()
endif()

set(QM_FILES)
file(GLOB po_files "${CMAKE_CURRENT_SOURCE_DIR}/languages/*.po")
foreach(po_file ${po_files})
    get_filename_component(PO_FILE_NAME ${po_file} NAME_WE)

    if (EMBED_QTBASE_TRANSLATIONS)
        # Get the language and country
        string(REGEX MATCH "^[a-z]+" PO_LANGUAGE ${PO_FILE_NAME})
        string(REGEX MATCH "[A-Z]+$" PO_COUNTRY ${PO_FILE_NAME})

        # Find the base Qt translation for the language and country
        if (EXISTS "${QT_TRANSLATIONS_DIR}/qtbase_${PO_LANGUAGE}_${PO_COUNTRY}.qm")
            set(qt_translation_file "qtbase_${PO_LANGUAGE}_${PO_COUNTRY}.qm")
        # Fall back to just the language if country isn't found
        elseif (EXISTS "${QT_TRANSLATIONS_DIR}/qtbase_${PO_LANGUAGE}.qm")
            set(qt_translation_file "qtbase_${PO_LANGUAGE}.qm")
        # If the translation is still not found, try the legacy Qt one
        elseif (EXISTS "${QT_TRANSLATIONS_DIR}/qt_${PO_LANGUAGE}_${PO_COUNTRY}.qm")
            set(qt_translation_file "qt_${PO_LANGUAGE}_${PO_COUNTRY}.qm")
        # Fall back to just the language again
        elseif (EXISTS "${QT_TRANSLATIONS_DIR}/qt_${PO_LANGUAGE}.qm")
            set(qt_translation_file "qt_${PO_LANGUAGE}.qm")
        else()
            unset(qt_translation_file)
        endif()

        # Copy the translation file to the build directory
        if (qt_translation_file)
            file(COPY "${QT_TRANSLATIONS_DIR}/${qt_translation_file}" DESTINATION ${CMAKE_CURRENT_BINARY_DIR})
            # Add the file to the translations list
            string(APPEND QT_TRANSLATIONS_LIST "        <file>${qt_translation_file}</file>\n")
            list(APPEND QM_FILES "${CMAKE_CURRENT_BINARY_DIR}/${qt_translation_file}")
        endif()
    endif()

    add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/86box_${PO_FILE_NAME}.qm"
                       COMMAND "$<TARGET_FILE:Qt${QT_MAJOR}::lconvert>" -i ${po_file} -o ${CMAKE_CURRENT_BINARY_DIR}/86box_${PO_FILE_NAME}.qm
                       WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                       DEPENDS "${po_file}")
    list(APPEND QM_FILES "${CMAKE_CURRENT_BINARY_DIR}/86box_${PO_FILE_NAME}.qm")
    list(APPEND QM_FILES "${po_file}")
endforeach()

configure_file(qt_translations.qrc.in ${CMAKE_CURRENT_BINARY_DIR}/qt_translations.qrc)
target_sources(ui PRIVATE ${QM_FILES} ${CMAKE_CURRENT_BINARY_DIR}/qt_translations.qrc)

if(BUILD_TESTING)
    add_executable(expansion_layout_tests
        ../../tests/qt/qt_expansion_layout_test.cpp
        qt_expansion_layout.cpp
    )
    target_include_directories(expansion_layout_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(expansion_layout_tests PRIVATE Qt${QT_MAJOR}::Gui)
    add_dependencies(expansion_layout_tests expansion_art)
    add_test(NAME ExpansionLayout COMMAND expansion_layout_tests
        "${CMAKE_CURRENT_SOURCE_DIR}/expansion" "${board_pack}")

    add_executable(expansion_tree_tests
        ../../tests/qt/qt_expansion_tree_test.cpp
        qt_expansion_tree.cpp
    )
    target_include_directories(expansion_tree_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(expansion_tree_tests PRIVATE Qt${QT_MAJOR}::Widgets)
    if(QT_STATIC)
        if(USE_QT6)
            qt_import_plugins(expansion_tree_tests INCLUDE Qt6::QOffscreenIntegrationPlugin)
        else()
            qt5_import_plugins(expansion_tree_tests INCLUDE Qt5::QOffscreenIntegrationPlugin)
        endif()
    endif()
    add_test(NAME ExpansionTree COMMAND expansion_tree_tests)

    add_executable(recording_tests
        ../../tests/video/qt_recording_test.cpp
        qt_recording.cpp qt_recording_options.cpp
    )
    target_include_directories(recording_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(recording_tests PRIVATE Qt${QT_MAJOR}::Widgets)
    if(QT_STATIC)
        if(USE_QT6)
            qt_import_plugins(recording_tests INCLUDE Qt6::QOffscreenIntegrationPlugin)
        else()
            qt5_import_plugins(recording_tests INCLUDE Qt5::QOffscreenIntegrationPlugin)
        endif()
    endif()
    add_test(NAME Recording COMMAND recording_tests)

    add_executable(debugger_commands_tests
        ../../tests/cpu/debugger_commands_test.cpp
        qt_memoryviewer.cpp qt_memoryviewer.hpp
    )
    target_include_directories(debugger_commands_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(debugger_commands_tests PRIVATE Qt${QT_MAJOR}::Widgets GTest::gtest)
    if(QT_STATIC)
        if(USE_QT6)
            qt_import_plugins(debugger_commands_tests INCLUDE Qt6::QOffscreenIntegrationPlugin)
        else()
            qt5_import_plugins(debugger_commands_tests INCLUDE Qt5::QOffscreenIntegrationPlugin)
        endif()
    endif()
    add_test(NAME DebuggerCommands COMMAND debugger_commands_tests)

    add_executable(pc98_118_deviceconfig_tests
        ../../tests/qt/pc98_118_deviceconfig_test.cpp
        qt_deviceconfig_pc98_118.cpp qt_deviceconfig_pc98_118.hpp
    )
    target_include_directories(pc98_118_deviceconfig_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
    )
    target_link_libraries(pc98_118_deviceconfig_tests PRIVATE Qt${QT_MAJOR}::Widgets)
    if(QT_STATIC)
        if(USE_QT6)
            qt_import_plugins(pc98_118_deviceconfig_tests INCLUDE Qt6::QOffscreenIntegrationPlugin)
        else()
            qt5_import_plugins(pc98_118_deviceconfig_tests INCLUDE Qt5::QOffscreenIntegrationPlugin)
        endif()
    endif()
    add_test(NAME PC98_118_DeviceConfig COMMAND pc98_118_deviceconfig_tests)
endif()

if(PHYSICAL_STORAGE)
    target_sources(ui PRIVATE qt_casecooling.cpp qt_casecooling.hpp)
    set_property(SOURCE qt_mainwindow.cpp qt_platform.cpp qt_settingsexpansion.cpp qt_casecooling.cpp qt_mediamenu.cpp qt_settingsfloppycdrom.cpp qt_settingsharddisks.cpp qt_settingssound.cpp qt_settingsinputrouting.cpp APPEND PROPERTY COMPILE_DEFINITIONS PHYSICAL_STORAGE)
endif()
