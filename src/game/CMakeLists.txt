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
#          Copyright 2024-2026 Jasmine Iwanek.
#

add_library(game OBJECT
    gameport.c
    joystick_standard.c
    joystick_ch_flightstick_pro.c
    joystick_cobra.c
    joystick_gravis_grip.c
    joystick_sw_pad.c
    joystick_logitech_adi.c
    joystick_tm_fcs.c
    joystick_usb.c
)
