/* NEC PC-98 system, printer and mouse PPIs. */

#include <string.h>

#include "pc98_board.h"
#include "cpu.h"
#include <86box/io.h>
#include <86box/mouse.h>
#include <86box/pic.h>
#include <86box/pit.h>
#include <86box/postcard.h>
#include <86box/snd_speaker.h>
#include <86box/plat.h>
#include <86box/plat_unused.h>

/* Printer 8255 port B (42h), the system-type register. */
#define PC98_PRN_B_FIXED 0x80u /* D7 reads as 1, D6 as 0 */
#define PC98_PRN_B_MOD   0x20u /* system clock family: 1 = 8 MHz */
#define PC98_PRN_B_SW13  0x10u
#define PC98_PRN_B_SW18  0x08u
#define PC98_PRN_B_BSY   0x04u /* printer BUSY input, active low */
#define PC98_PRN_B_ACPU  0x02u /* 1 on V30 machines only */

/* System PPI port B bits 7-5 are the RS-232C CI, CS and CD receivers, all
 * active low.  With the port disabled nothing drives them and they read
 * inactive. */
#define PC98_SYS_B_CI 0x80u
#define PC98_SYS_B_CS 0x40u
#define PC98_SYS_B_CD 0x20u

static uint8_t
pc98_rs_modem_bits(const pc98_mb_t *d)
{
    uint32_t lines;
    uint8_t  ret = PC98_SYS_B_CI | PC98_SYS_B_CS | PC98_SYS_B_CD;

    if (!d->rs_enabled || (d->usart_rs == NULL))
        return ret;

    lines = i8251_get_modem_status(d->usart_rs);
    if (lines & CHAR_COM_RI)
        ret &= ~PC98_SYS_B_CI;
    if (lines & CHAR_COM_CTS)
        ret &= ~PC98_SYS_B_CS;
    if (lines & CHAR_COM_DCD)
        ret &= ~PC98_SYS_B_CD;

    return ret;
}

static uint8_t
pc98_ppi_read_cb(void *opaque, unsigned port)
{
    pc98_ppi_ctx_t *c = (pc98_ppi_ctx_t *) opaque;
    pc98_mb_t      *d = c->mb;

    switch (c->which) {
        case 0: /* system */
            if (port == 0)
                return d->dsw2;
            if (port == 1)
                return (uint8_t) (pc98_rs_modem_bits(d) | ((d->dsw1 & 1) << 3) | pc98_rtc_data_out(&d->rtc));
            /* Port C pin state: the board-level latch, which is what a read of
             * 35h returns on real hardware. */
            if (port == 2)
                return d->sys_port_c;
            break;
        case 1: /* printer */
            /* Port B (42h) is the system-type register:
             *   D7 = 1, D6 = 0, D5 = MOD, D4 = SW13, D3 = SW18,
             *   D2 = BSY, D1 = ACPU, D0 = 0
             * MOD is the system clock family (0: 10 MHz, 1: 8 MHz) and
             * selects the PIT input clock: the 8 MHz position clocks it at
             * X1/16 (1.9968 MHz), the 10 MHz position at X1/13 (2.4576 MHz).
             * Both follow the selected CPU clock, so the firmware's timing
             * constants match the PIT it is actually counting.  BSY is the
             * printer BUSY input and is active low, so no printer reads as
             * not busy.  ACPU reflects the CPU the board is switched to,
             * so an 8086-class selection reports itself as such. */
            if (port == 1)
                return (uint8_t) (PC98_PRN_B_FIXED |
                                  ((pc98_pit_timer_clock(d) == PC98_PIT_CLOCK_8M) ? PC98_PRN_B_MOD : 0u) |
                                  ((cpu_s && (cpu_s->cpu_type < CPU_286)) ? PC98_PRN_B_ACPU : 0u) |
                                  ((!d->printer || (lpt_read_status(d->printer) & 0x80u)) ? PC98_PRN_B_BSY : 0u) |
                                  ((d->dsw1 & PC98_SW1_3) ? PC98_PRN_B_SW13 : 0u) |
                                  ((d->dsw1 & PC98_SW1_8) ? PC98_PRN_B_SW18 : 0u));
            return 0xff;
        case 2: /* mouse PPI (7FD9h-7FDFh) */
            if (port == 0)
                return logibus_counter_data(&d->mouse);
            if (port == 1) {
                /* Port B (7FDBh):
                 * Bit 1: SPDSW (80286 clock switch) is only driven on the
                 *        RX2/RX21/EX/LX/DX; unused on this model.
                 * Bit 6: DIP SW3-6 (internal RAM: 0 = 640KB, 1 = 512KB).
                 * The DIP byte stores SW3-6 inverted in bit 5, relocated to PB6.
                 */
                return (uint8_t) ((d->dsw3 & 0x20u) << 1);
            }
            if (port == 2) {
                /* Port C (7FDDh):
                 * Bit 0: DIP SW1-5 (RS-232C)
                 * Bit 1: DIP SW1-6 (RS-232C)
                 * Bit 2: DIP SW3-8 (CPU mode: 0 = 80x86, 1 = 70116/V30).
                 *        Follows the selected CPU so the firmware's CPU-specific
                 *        initialization matches the core that is running. Must
                 *        be 0 for 80286 (PC-9801VX) so firmware runs
                 *        protected-mode RAM sizing!
                 * Bit 3: Machine mode (1 = normal mode)
                 * Bits 4..7: 0
                 */
                uint8_t val = 0x08u; /* normal mode */
                if (d->dsw1 & PC98_SW1_5)
                    val |= 0x01u;
                if (d->dsw1 & PC98_SW1_6)
                    val |= 0x02u;
                if ((d->dsw3 & 0x80u) || (cpu_s && (cpu_s->cpu_type < CPU_286)))
                    val |= 0x04u; /* SW3-8: 0 for 80286 */
                return val;
            }
            return 0xff;
    }
    return 0xff;
}

static void
pc98_printer_control(pc98_mb_t *d)
{
    if (!d->printer)
        return;
    /* PC7 is the raw active-low PSTB pin; system PC6 forces it inactive.
     * The common host backend uses IBM's inverted STROBE control bit. */
    int     inhibited = (d->ppi_prn.control & 0x08u) || (d->sys_port_c & PC98_SYS_C_PSTM);
    uint8_t control   = (inhibited || (d->ppi_prn.output[2] & 0x80u)) ? 0x0c : 0x0d;
    lpt_write(2, control, d->printer);
}

/* BX4-family extended printer interface, 0140h-014Eh.  The same printer
 * connector as the 8255 port at 40h-46h, with IEEE 1284 registers: 140h data,
 * 141h status and 142h control as on an IBM parallel port, and 14Bh-14Eh
 * ECP-style registers.  149h bit 4 selects the extended mode ("Undocumented
 * PC-9801", as NP2kai's io/printif.c cites it).  The BIOS uses it only once
 * it has switched to it (0:0458h bit 2): 149h <- 10h, 14Eh <- 00h,
 * 142h <- 04h (bank 6 offsets 5D07h-5D19h), then data to 140h, STROBE through
 * 142h (05h, 04h) and BUSY from 141h (offsets 5C5Bh, bank 7 offset 5F1Ah);
 * the ITF announces the interface with 0:0458h bit 1 (F800:1AF8).  On a real
 * PC-9821Xe10 at the DOS prompt the MiSTer PC-9821 core read 149h = 00h and
 * 140h-14Bh = FFh (docs/probes/PORTS.TXT): until bit 4 is set the other
 * registers do not answer.  The ECP registers are kept, with 14Eh bits 1-0
 * reading 01b (FIFO empty) as NP2kai has them; the ECP FIFO is not modelled. */
static uint8_t
pc98_xprn_in(uint16_t port, void *priv)
{
    const pc98_mb_t *d = (const pc98_mb_t *) priv;

    if (port == 0x0149)
        return d->xprn_mode;
    if (!(d->xprn_mode & 0x10u))
        return 0xff;
    switch (port) {
        case 0x0140:
        case 0x0141:
        case 0x0142:
            return d->printer ? lpt_read(port - 0x0140, d->printer) : 0xff;
        case 0x014b:
            return d->xprn_ecp[0];
        case 0x014d:
            return d->xprn_ecp[1];
        case 0x014e:
            return (uint8_t) ((d->xprn_ecp[2] & 0xfcu) | 0x01u);
        default:
            return 0xff;
    }
}

static void
pc98_xprn_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    if (port == 0x0149) {
        d->xprn_mode = val;
        return;
    }
    if (!(d->xprn_mode & 0x10u))
        return;
    switch (port) {
        case 0x0140:
        case 0x0142:
            if (d->printer)
                lpt_write(port - 0x0140, val, d->printer);
            break;
        case 0x014b:
            d->xprn_ecp[0] = val;
            break;
        case 0x014d:
            d->xprn_ecp[1] = val;
            break;
        case 0x014e:
            d->xprn_ecp[2] = val;
            break;
        default:
            break;
    }
}

static uint64_t
pc98_mouse_period(const pc98_mb_t *d)
{
    return (uint64_t) ((1000000.0 / (120u >> d->mouse_divider)) * TIMER_USEC);
}

static void
pc98_mouse_set_control(pc98_mb_t *d, uint8_t control)
{
    (void) logibus_counter_control(&d->mouse, control);
}

static void
pc98_ppi_write_cb(void *opaque, unsigned port, uint8_t value)
{
    pc98_ppi_ctx_t *c = (pc98_ppi_ctx_t *) opaque;
    pc98_mb_t      *d = c->mb;
    if (d->ppi_quiet)
        return;
    if (c->which == 1) {
        if (port == 0 && !(d->ppi_prn.control & 0x10u) && d->printer)
            lpt_write(0, value, d->printer);
        if (port == 2)
            pc98_printer_control(d);
    }
    if (c->which == 2 && port == 2) {
        /* An input nibble floats high, so INT# is inhibited after a reset. */
        pc98_mouse_set_control(d, value);
    }
    if (c->which == 0 && port == 2) {
        /* Low three bits are the RS-232 interrupt mask on the common PC-98
         * system-PPI wiring. */
        value          = d->ppi_sys.output[2];
        d->rs_irq_mask = value & 7;
        pc98_rs_recalc_irq(d);

        /* PC-98 has no AT-style byte POST-code latch.  The system 8255
         * port C is the documented diagnostic/control register, so feed its
         * output latch to the POST reporter without installing a competing
         * I/O handler on the real 35h port. */
        postcard_pc98_diag_write(value);
    }
}

static uint8_t ppi_in_a(void *p) { return pc98_ppi_read_cb(p, 0); }
static uint8_t ppi_in_b(void *p) { return pc98_ppi_read_cb(p, 1); }
static uint8_t ppi_in_c(void *p) { return pc98_ppi_read_cb(p, 2); }
static void    ppi_out_a(uint8_t v, void *p) { pc98_ppi_write_cb(p, 0, v); }
static void    ppi_out_b(uint8_t v, void *p) { pc98_ppi_write_cb(p, 1, v); }
static void    ppi_out_c(uint8_t v, void *p) { pc98_ppi_write_cb(p, 2, v); }

static void
pc98_ppi_setup(i8255_t *ppi, pc98_ppi_ctx_t *ctx, pc98_mb_t *d, uint8_t which)
{
    ctx->mb    = d;
    ctx->which = which;
    i8255_set_priv(ppi, ctx);
    i8255_set_in(ppi, I8255_PORT_A, ppi_in_a);
    i8255_set_in(ppi, I8255_PORT_B, ppi_in_b);
    i8255_set_in(ppi, I8255_PORT_C, ppi_in_c);
    i8255_set_out(ppi, I8255_PORT_A, ppi_out_a);
    i8255_set_out(ppi, I8255_PORT_B, ppi_out_b);
    i8255_set_out(ppi, I8255_PORT_C, ppi_out_c);
}

/* Apply an 8255 bit set/reset command to a board-level latch that is wired to
 * port C pins but lives outside the chip (SHUT0/SHUT1 on PC-9801 286 machines).
 * `mask` selects the pins latched externally. */
static uint8_t
pc98_bsr_latch(uint8_t latch, uint8_t bsr, uint8_t mask)
{
    uint8_t bit;

    if (bsr & 0x80u) /* mode-set command, not a BSR command */
        return latch;

    bit = (uint8_t) (1u << ((bsr >> 1) & 7u));
    if (!(bit & mask))
        return latch;

    return (uint8_t) ((bsr & 1u) ? (latch | bit) : (latch & (uint8_t) ~bit));
}

static uint8_t
ppi_sys_in(uint16_t port, void *priv)
{
    pc98_mb_t *d   = (pc98_mb_t *) priv;
    unsigned   reg = (port - 0x31u) >> 1;

    /* PC-9801VX system PPI port C is not eight ordinary GPIO outputs: PC7 and
     * PC5 are the SHUT0/SHUT1 shutdown-reason flip-flops.  They must read
     * back what the firmware last wrote, because that readback is how both
     * reset entry points decide what to do:
     *
     *   FD80:0000 (BIOS bank)   in al,35h / test al,80h / jz resume
     *   F800:005A (ITF  bank)   in al,35h / test al,80h / jz resume
     *
     * with "resume" restoring SS:SP from 0000:0404 and doing a far RET back
     * into the routine that asked for the reset.  Forcing these bits high
     * makes that path unreachable and turns every return-from-protected-mode
     * into a cold reboot.  pc98_ppi_read_cb() supplies the real pin state. */
    return i8255_read(&d->ppi_sys, reg);
}
void
pc98_speaker_update(pc98_mb_t *d)
{
    speaker_set_pc98_state(!(d->sys_port_c & PC98_SYS_C_BUZ),
                           d->pit ? pit_devs[0].get_outlevel(d->pit, 1) : 0);
}

static void
ppi_sys_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t     *d   = (pc98_mb_t *) priv;
    const unsigned reg = (port - 0x31u) >> 1;

    /* Snoop BSR writes to 37h for the two board-level shutdown flip-flops.
     * Doing this here rather than from the 8255 output callback keeps them
     * independent of port C's direction and of mode-set commands, which is
     * how the real wiring behaves.  The VX firmware never sends port C a
     * mode word at all - every write to 37h in the IPL is a BSR write. */
    if (reg == 3u)
        d->sys_port_c = pc98_bsr_latch(d->sys_port_c, val, 0xffu);
    else if (reg == 2u)
        d->sys_port_c = (d->sys_port_c & ~PC98_SYS_C_BUZ) | (val & PC98_SYS_C_BUZ);

    i8255_write(&d->ppi_sys, reg, val);
    pc98_printer_control(d);
    pc98_speaker_update(d);
}
static uint8_t
ppi_prn_in(uint16_t port, void *priv)
{
    return i8255_read(&((pc98_mb_t *) priv)->ppi_prn, (port - 0x40u) >> 1);
}
static void
ppi_prn_out(uint16_t port, uint8_t val, void *priv)
{
    i8255_write(&((pc98_mb_t *) priv)->ppi_prn, (port - 0x40u) >> 1, val);
}
static uint8_t
ppi_mouse_in(uint16_t port, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    const unsigned reg = (port - 0x7fd9u) >> 1;
    uint8_t v;

    pc98_mouse_poll(d);
    v = i8255_read(&d->ppi_mouse, reg);
    return v;
}
static void
ppi_mouse_out(uint16_t port, uint8_t val, void *priv)
{
    /* Account for host motion up to the latch edge, including when a driver
     * polls without mouse interrupts or selects a slower interrupt divisor. */
    pc98_mb_t *d   = (pc98_mb_t *) priv;
    unsigned   reg = (port - 0x7fd9u) >> 1;

    pc98_mouse_poll(priv);
    i8255_write(&d->ppi_mouse, reg, val);
}

int
pc98_mouse_poll(void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    int        dx, dy;

    if (mouse_type != MOUSE_TYPE_INTERNAL || mouse_input_mode != 0 || (!mouse_capture && !mouse_automation && !(video_fullscreen && !fullscreen_ui_visible)))
        return 1;

    /* The physical quadrature counters are eight bits and wrap at 256. */
    mouse_subtract_coords(&dx, &dy, NULL, NULL, -32768, 32767, 0, 0);
    logibus_counter_motion(&d->mouse, dx, dy);
    logibus_counter_set_buttons(&d->mouse, mouse_get_buttons_ex() & 3); /* two buttons */
    return 0;
}

static uint8_t
pc98_mouse_irq_num(const pc98_mb_t *d)
{
    static const uint8_t vec_to_irq[7] = { 3, 5, 6, 9, 10, 12, 13 };
    if (!pc98_has(d->model, PC98_FEAT_EXT_IO))
        return 13u;
    const unsigned vec = (d->mouse_irq_ctrl >> 1) & 0x0fu;

    return (vec < 7u) ? vec_to_irq[vec] : 13u;
}

uint8_t
pc98_mouse_irq_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_mb_t *) priv)->mouse_irq_ctrl;
}

void
pc98_mouse_irq_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    picintc(1u << pc98_mouse_irq_num(d));
    d->mouse_irq_ctrl = val & 0xdfu;
}

void
pc98_mouse_tick(void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    pc98_mouse_poll(d);
    /* INT6 belongs to slave IR5. It is a periodic hardware clock, including
     * when no motion occurs: some games also use it for animation timing. */
    timer_advance_u64(&d->mouse_timer, pc98_mouse_period(d));
    if (!(d->mouse.control & 0x10) && (!pc98_has(d->model, PC98_FEAT_EXT_IO) || (d->mouse_irq_ctrl & 1u)))
        picint(1u << pc98_mouse_irq_num(d));
}

static void
pc98_mouse_rate_out(uint16_t port, uint8_t value, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    d->mouse_divider = value & 3u;
    timer_set_delay_u64(&d->mouse_timer, pc98_mouse_period(d));
}

void
pc98_system_ppi_install_io(pc98_mb_t *d)
{
    /* System PPI: odd byte lane */
    for (uint16_t p = 0x31; p <= 0x37; p += 2)
        io_sethandler(p, 1, ppi_sys_in, NULL, NULL, ppi_sys_out, NULL, NULL, d);
}

void
pc98_printer_install_io(pc98_mb_t *d)
{
    /* Printer PPI even. */
    for (uint16_t p = 0x40; p <= 0x46; p += 2)
        io_sethandler(p, 1, ppi_prn_in, NULL, NULL, ppi_prn_out, NULL, NULL, d);
    if (pc98_has(d->model, PC98_FEAT_MBCFG))
        io_sethandler(0x0140, 15, pc98_xprn_in, NULL, NULL, pc98_xprn_out, NULL, NULL, d);
}

void
pc98_mouse_install_io(pc98_mb_t *d)
{
    for (uint16_t p = 0x7fd9; p <= 0x7fdf; p += 2)
        io_sethandler(p, 1, ppi_mouse_in, NULL, NULL, ppi_mouse_out, NULL, NULL, d);

    io_sethandler(0xbfdb, 1, NULL, NULL, NULL, pc98_mouse_rate_out, NULL, NULL, d);
}

static void
pc98_ppi_reset_chips(pc98_mb_t *d)
{
    d->ppi_quiet = 1;
    i8255_reset(&d->ppi_sys);
    i8255_reset(&d->ppi_prn);
    i8255_reset(&d->ppi_mouse);
    d->ppi_quiet = 0;
}

void
pc98_ppi_reset(pc98_mb_t *d)
{
    pc98_ppi_reset_chips(d);
    pc98_printer_control(d);
    d->xprn_mode   = 0x00;
    d->xprn_ecp[0] = 0xff;
    d->xprn_ecp[1] = 0x00;
    d->xprn_ecp[2] = 0x01;
    d->ppi_mouse.output[0] = d->ppi_mouse.output[1] = 0;
    d->ppi_mouse.output[2] = 0x10; /* INT# inhibited until the driver clears it */
    logibus_counter_reset(&d->mouse, LOGIBUS_IRQ_OFF); /* INT# inhibited until firmware configures the PPI */
    d->mouse_divider = 0;
    picintc(1u << 13);
    timer_set_delay_u64(&d->mouse_timer, pc98_mouse_period(d));
}

void
pc98_ppi_init(pc98_mb_t *d)
{
    pc98_ppi_setup(&d->ppi_sys, &d->ppi_ctx_sys, d, 0);
    pc98_ppi_setup(&d->ppi_prn, &d->ppi_ctx_prn, d, 1);
    pc98_ppi_setup(&d->ppi_mouse, &d->ppi_ctx_mouse, d, 2);
    pc98_ppi_reset_chips(d);
    d->ppi_mouse.output[2] = 0x10;
}
