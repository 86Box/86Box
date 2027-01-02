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
#          Toni Riikonen, <riikonen.toni@gmail.com>
#
#          Copyright 2020-2021 David Hrdlička.
#          Copyright 2024      Jasmine Iwanek.
#          Copyright 2025      Toni Riikonen.
#          All rights reserved.
#

add_library(fdd OBJECT
    fdc_common_upd765.c
    fdc_common_ctrl.c
    fdc_compaticard.c
    fdc_ec1834.c
    fdc_magitronic.c
    fdc_monster.c
    fdc_pc98.c
    fdc_qd6500.c
    fdc_pii15xb.c
    fdd.c
    fdi2raw.c
    fdd_common.c
    fdd_86f.c
    fdd_fdi.c
    fdd_imd.c
    # Japanese D88/D77 sector image container
    fdd_d88.c
    # T98-Next NFD sector image container
    fdd_nfd.c
    fdd_img.c
    fdd_kryoflux.c
    fdd_pcjs.c
    fdd_pce_common.c
    fdd_pfi.c
    fdd_pri.c
    fdd_psi.c
    fdd_scp.c
    fdd_mfm.c
    fdd_td0.c
    fdd_tape.c
    fdd_audio.c
)

add_subdirectory(lzw)
target_link_libraries(86Box lzw)

if(PHYSICAL_STORAGE)
    set_property(SOURCE fdd.c fdd_audio.c fdd_86f.c fdd_pfi.c APPEND PROPERTY COMPILE_DEFINITIONS PHYSICAL_STORAGE)
endif()
