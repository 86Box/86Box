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
#          Copyright 2021      Andreas J. Reichel.
#          Copyright 2021-2026 Jasmine Iwanek.
#

add_library(dev OBJECT
    access_bus.c
    acerv10_ctl.c
    ast_nvr.c
    ast_readout.c
    board_led.c
    bugger.c
    cart_pcjr.c
    cart_mindset.c
    cart_media.c
    cassette.c
    clock_ics9xxx.c
    courier_isa.c
    dell_jumper.c
    diskonchip.c
    diskonchip_socket.c
    flash_nand.c
    gal16v8.c
    hasp.c
    hwm.c
    hwm_gl518sm.c
    hwm_lm75.c
    hwm_lm78.c
    hwm_vt82c686.c
    i2c.c
    i2c_gpio.c
    ibm_5161.c
    ibm_pc700_power.c
    ibm_pc700_readout.c
    inboard386.c
    ibm_xma.c
    ibm_xma_isa.c
    mcamem.c
    isamem.c
    isamem_iab.c
    isamem_ec1834.c
    isamem_everex.c
    isamem_sixpak286.c
    isarom.c
    isartc.c
    isapnp.c
    kbc_3270pc.c
    kbc_at_dev.c
    kbc_at_ctrl.c
    kbc_at_upi42.c
    kbc_mind_upi42.c
    kbc_ps2_m25.c
    kbc_tvis.c
    kbc_xt.c
    kbc_ec1834.c
    keyboard.c
    keyboard_dev_at.c
    keyboard_dev_xt.c
    keyboard_mindset.c
    keyboard_pc98x1.c
    lpt.c
    lpt_bpck.c
    lpt_bpck_link.c
    lpt_pc98.c
    lpt_bpfdd.c
    lpt_on26.c
    lpt_epia.c
    lpt_freecom.c
    lpt_bpmcd.c
    lpt_ditto.c
    lpt_epat.c
    lpt_zip.c
    mouse.c
    mouse_bus.c
    mouse_ibm7690_tablet.c
    mouse_microtouch_touchscreen.c
    mouse_pc98.c
    mouse_elo_touchscreen.c
    mouse_ps2.c
    mouse_upc.c
    nec_mate_unk.c
    # Generic Intel 8255 core used by PC-98
    mouse_logibus.c
    mouse_serial.c
    mouse_vaxmate.c
    novell_cardkey.c
    nec_mate_unk.c
    pc98_board.c
    pc98_bx4_xe10.c
    pc98_dma.c
    pc98_mbcfg.c
    pc98_ppi.c
    pc98_ppi8255.c
    pc98_rtc.c
    pc98_sdip.c
    pc98_timer.c
    pcf8573.c
    pci_bridge.c
    postcard.c
    phoenix_486_jumper.c
    radisys_config.c
    serial_backend.c
    serial_board_ask.c
    serial_board_common.c
    serial_board_generic.c
    serial_board_ibm.c
    serial_board_mca.c
    serial_board_pc98.c
    serial_device_pc98.c
    serial_host.c
    serial_i8251.c
    serial_ns8250.c
    serial_scn26x1.c
    serial_z80sio.c
    softpower_ibm5140.c
    smbus_ali7101.c
    smbus_piix4.c
    smbus_sis5595.c
    tandy_clkmouse.c
    tulip_jumper.c
    unittester.c
    zenith_scratchpad.c
    lightpen_pxl380.c
    virtio/virtio.c
    virtio/virtio_balloon.c
    virtio/virtio_blk.c
    virtio/virtio_net.c
    virtio/virtio_rng.c
    virtio/virtio_scsi.c
    ../pcmcia/pcmcia.c
    ../pcmcia/pcic_exca.c
    ../pcmcia/pcic_pd6722.c
    ../pcmcia/pcic_pd6729.c
    ../pcmcia/pcic_pci1131.c
    ../pcmcia/pcic_vg469.c
    ../pcmcia/net_te100pc16.c
    ../pcmcia/pccard_cis.c
    ../pcmcia/pccard_mfc.c
    ../pcmcia/scsi_apa1460.c
    ../pcmcia/pccard_cf.c
    ../pcmcia/pccard_megahertz.c
)

add_subdirectory(modem)

if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC AND NOT WIN32)
    # Not every GCC ships libatomic (NetBSD's has the atomics built in).
    include(CheckCSourceCompiles)
    set(CMAKE_REQUIRED_LIBRARIES atomic)
    check_c_source_compiles("int main(void) { return 0; }" HAVE_LIBATOMIC)
    unset(CMAKE_REQUIRED_LIBRARIES)
    if(HAVE_LIBATOMIC)
        target_link_libraries(86Box atomic)
    endif()
endif()

if(CMAKE_SYSTEM_NAME MATCHES "Linux" AND VFIO AND VFIO_AVAILABLE)
    add_compile_definitions(USE_VFIO)
    target_sources(dev PRIVATE vfio.c)

    # Embed the device preparation script.
    include(EmbedFile)
    embed_files(dev HEADER vfio_setup_sh.h FILES vfio-setup.sh)

    # An installed copy is preferred, as it comes with a polkit policy.
    include(GNUInstallDirs)
    target_compile_definitions(dev PRIVATE "VFIO_SETUP_HELPER=\"${CMAKE_INSTALL_FULL_LIBEXECDIR}/86box/vfio-setup\"")
endif()

if(LASERXT)
    target_compile_definitions(dev PRIVATE USE_LASERXT)
endif()

if(PCL)
    target_compile_definitions(dev PRIVATE USE_PCL)
endif()

target_sources(dev PRIVATE mouse_wacom_tablet.c)
