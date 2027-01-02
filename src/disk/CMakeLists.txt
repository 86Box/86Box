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
#

add_library(hdd OBJECT
    fat_image.c
    hdd.c
    hdd_file_io.c
    hdd_image.c
    hdd_table.c
    qcow2.c
    qcow2_bitmap.c
    qcow2_meta.c
    qcow2_open.c
    hdc.c
    hdc_st506_xt.c
    hdc_st506_at.c
    hdc_st506_mca.c
    hdc_st506_wd10.c
    hdc_xta.c
    hdc_xta_ps1.c
    hdc_esdi_at.c
    hdc_esdi_mca.c
    hdc_xtide.c
    hdc_ide.c
    hdc_ide_ali5213.c
    hdc_ide_opti611.c
    hdc_ide_qd6500.c
    hdc_ide_cmd640.c
    hdc_ide_cmd646.c
    hdc_ide_pdc202xx.c
    hdc_ide_hpt366.c
    hdc_ide_pc87410.c
    hdc_ide_rz1000.c
    hdc_ide_sff8038i.c
    hdc_ide_um8673f.c
    hdc_ide_w83769f.c
    hdd_audio.c
    hdc_ide_pc98.c
    # SASI target shared by the Mindset and PC-9801-27
    pc98_sasi.c
    # Mindset hard disk module
    hdc_mindset_sasi.c
)

if(DEV_BRANCH)
    target_sources(hdd PRIVATE hdc_pc98_sasi.c pc98_hdi_import.c)
endif()

# QCOW2 compressed clusters use deflate or zstd. Both libraries are already
# required by the CD-ROM image code (libchdr).
find_package(ZLIB REQUIRED)
target_link_libraries(hdd ZLIB::ZLIB)
if(NOT TARGET zstd::zstd)
    list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cdrom/libchdr/cmake")
    find_package(zstd MODULE QUIET)
endif()
if(TARGET zstd::zstd)
    target_compile_definitions(hdd PRIVATE QCOW2_HAVE_ZSTD)
    target_link_libraries(hdd zstd::zstd)
endif()

add_library(rdisk OBJECT rdisk.c)

add_library(mo OBJECT mo.c)
add_library(md OBJECT md.c)

add_subdirectory(minivhd)
target_link_libraries(86Box minivhd)

if(PHYSICAL_STORAGE)
    set_property(SOURCE hdd.c hdd_image.c hdd_audio.c hdc_ide.c hdc_st506_at.c hdc_st506_xt.c
        hdc_st506_wd10.c hdc_st506_mca.c hdc_esdi_at.c hdc_xta.c hdc_xta_ps1.c APPEND PROPERTY COMPILE_DEFINITIONS PHYSICAL_STORAGE)
endif()
