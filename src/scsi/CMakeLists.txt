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

if(PHYSICAL_STORAGE)
    set_property(SOURCE scsi_disk.c APPEND PROPERTY COMPILE_DEFINITIONS PHYSICAL_STORAGE)
endif()

add_library(scsi OBJECT
    scsi.c
    ac520.c
    ac520_data.c
    scsi_device.c
    scsi_cdrom.c
    scsi_pd.c
    scsi_disk.c
    scsi_tape.c
    scsi_x54x.c
    scsi_aha154x.c
    scsi_aha1740.c
    scsi_aic6360.c
    scsi_aic7xxx.c
    scsi_buslogic.c
    scsi_maynard.c
    scsi_ncr5380.c
    scsi_ncr53c400.c
    scsi_ncr53c8xx.c
    scsi_wd33c93.c
    scsi_wd33c93b.c
    scsi_pcscsi.c
    scsi_pc9801_55.c
    scsi_pc9801_92.c
    scsi_iodata_sc98.c
    scsi_ql1xxx.c
    scsi_spock.c
    scsi_t128.c
)

if(PHYSICAL_STORAGE)
    set_property(SOURCE scsi_cdrom.c APPEND PROPERTY COMPILE_DEFINITIONS PHYSICAL_STORAGE)
endif()
