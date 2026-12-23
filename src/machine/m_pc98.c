/* NEC PC-98 machine initialization. */

#include <stdlib.h>

#include "../device/pc98_board.h"
#include <86box/dma.h>
#include <86box/keyboard.h>
#include <86box/machine.h>
#include <86box/mouse.h>
#include <86box/pic.h>
#include <86box/plat_unused.h>

void *
pc98_mb_init(const device_t *info)
{
    pc98_mb_t *d = (pc98_mb_t *) calloc(1, sizeof(*d));
    if (!d)
        return NULL;

    d->chipset   = (nec_pc98_t *) info->local;
    d->video_dev = nec_pc98_get_video(d->chipset);
    d->video     = pc9801_video_get_core(d->video_dev);
    d->model     = nec_pc98_get_model(d->chipset);

    /* The devices added here reset after the board, in this order. */
    d->rtc = (pc98_rtc_t *) device_add_params(&pc98_rtc_device, (void *) (uintptr_t) d->model);

    /* Claim the host LPT slots without installing IBM 378h/278h/3BCh ports.
     * LPT1 is the native printer; further backends have no guest decoder. */
    for (int i = 0; i < PARALLEL_MAX; i++) {
        lpt_t *backend = device_add_inst(&lpt_port_native_device, i + 1);
        if (i == 0)
            d->printer = backend;
    }
    lpt_set_next_inst(PARALLEL_MAX);
    /* RS-232C belongs to the native 8251 at 30h/32h (COM1) and the PC-9861K
     * board's 8251s (COM2/COM3).  Don't create unrelated 8250 ports in the
     * later generic serial setup pass: they would install AT decoders. */
    serial_set_next_inst(SERIAL_MAX);

    pc98_fdc_init_timers(d);
    timer_add(&d->mouse_timer, pc98_mouse_tick, d, 0);
    if (mouse_type == MOUSE_TYPE_INTERNAL) {
        mouse_set_buttons(2);
        mouse_set_poll(pc98_mouse_poll, d);
    }

    pc98_switches_init(d);
    pc98_ppi_init(d);

    const uintptr_t kbd_params =
        (pc98_has(d->model, PC98_FEAT_EXT_IO) ? PC98_KBD_CFG_486 : 0u) |
        (pc98_has(d->model, PC98_FEAT_KBD_119) ? PC98_KBD_CFG_119 : 0u);
    device_add_params(&keyboard_pc98_device, (void *) kbd_params);
    pc98_serial_init(d);

    /* COM2 and COM3 are the two channels of the PC-9861K board selected
     * with the Serial Board option. A fitted board decodes both channels,
     * as the real one does: Windows 95's detection (SYSDETMG DetectCOM2COM3)
     * finds the board through channel 2 and then registers channel 3 as
     * well, with the IRQ read from its jumper bits at 0B2h. With channel 3
     * undecoded, 0B2h read FFh, which put it on INT6 (IRQ 13) over the bus
     * mouse. A disabled slot leaves its channel with nothing attached. */
    const device_t *serial_board = (serial_board_type > 0 && serial_board_type < serial_board_get_ndev())
                                       ? serial_board_get_device(serial_board_type) : NULL;
    if ((serial_board == &pc9861k_device) && device_is_valid(serial_board, machine))
        device_add(&pc9861k_device);

    /* The PC-9821Xe10's 2nd CCU, on the COM4 slot: a 16550 at 238h-23Fh on
     * INT1 (IRQ 5).  Its ITF programs that UART (F800:42BB: LCR 80h, divisor
     * 0060h, LCR, MCR, IER), and SETUP refuses the 2nd CCU while the built-in
     * sound uses INT1 (MiSTer PC-9821 core, docs/bios-setup.md, BANK3@206Fh).
     * The BX4's strap hides it, so the BX4 has none, and so does the Xe10's
     * when COM4 is disabled (pc98_bx4_strap_in()). */
    if (pc98_has(d->model, PC98_FEAT_MBCFG) && pc98_has_ccu2(d->model)) {
        serial_set_next_inst(3); /* the COM4 slot, not the 8251's COM1 */
        d->ccu2 = device_add_inst(&ns16550_device, 4); /* pc98_mb_reset() maps it */
    }

    /* PC-98 interrupt/DMA decoders. The Xe10 reads FFh at 04h, 06h, 0Ch
     * and 0Eh (MiSTer_PC9821 docs/probes/PORTS.TXT). Assume the same
     * read behavior on the BX4. */
    pic_init_pc98(!pc98_has(d->model, PC98_FEAT_BX4_XE10_BOARD));
    dma_init_pc98();
    d->dma = (pc98_dma_t *) device_add_params(&pc98_dma_device, (void *) (uintptr_t) d->model);
    device_add_params(&pc98_artic_device, (void *) (uintptr_t) d->model);

    pc98_pit_init(d);
    pc98_fdc_init(d);

    pc98_install_io(d);
    pc98_mb_reset(d);
    return d;
}
