# SPDX-License-Identifier: GPL-2.0-or-later
# The MSYS2 static Qt 6 finds its third-party libraries through CMake
# modules that don't know about their static dependencies, so append
# those to the imported targets to keep them after the library itself
# on the link line.
if(MINGW AND USE_QT6 AND STATIC_BUILD AND NOT QT6_FORCE_DYNAMIC)
    find_package(PkgConfig REQUIRED)
    if(TARGET Freetype::Freetype)
        pkg_check_modules(QT_FREETYPE freetype2)
        set_property(TARGET Freetype::Freetype APPEND PROPERTY INTERFACE_LINK_LIBRARIES ${QT_FREETYPE_STATIC_LIBRARIES})
    endif()
    if(TARGET TIFF::TIFF)
        pkg_check_modules(LIBTIFF libtiff-4)
        set_property(TARGET TIFF::TIFF APPEND PROPERTY INTERFACE_LINK_LIBRARIES ${LIBTIFF_STATIC_LIBRARIES})
    endif()
    if(TARGET OpenSSL::Crypto)
        pkg_check_modules(LIBCRYPTO libcrypto)
        set_property(TARGET OpenSSL::Crypto APPEND PROPERTY INTERFACE_LINK_LIBRARIES ${LIBCRYPTO_STATIC_LIBRARIES})
    endif()
endif()
