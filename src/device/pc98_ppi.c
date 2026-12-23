/* NEC PC-98 system PPI. */

#include <string.h>

#include "pc98_board.h"
#include "cpu.h"
#include <86box/io.h>
#include <86box/pic.h>
#include <86box/pit.h>
#include <86box/postcard.h>
#include <86box/snd_speaker.h>
#include <86box/plat_unused.h>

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
ppi_sys_port_a_in(void *priv)
{
    return ((const pc98_mb_t *) priv)->dsw2;
}

static uint8_t
ppi_sys_port_b_in(void *priv)
{
    const pc98_mb_t *d = (const pc98_mb_t *) priv;

    return (uint8_t) (pc98_rs_modem_bits(d) | ((d->dsw1 & 1) << 3) | pc98_rtc_data_out(d->rtc));
}

static uint8_t
ppi_sys_port_c_in(void *priv)
{
    /* Port C pin state: the board-level latch, which is what a read of
     * 35h returns on real hardware. */
    return ((const pc98_mb_t *) priv)->sys_port_c;
}

static void
ppi_sys_port_c_out(UNUSED(uint8_t pins), void *priv)
{
    pc98_mb_t    *d     = (pc98_mb_t *) priv;
    const uint8_t value = d->ppi_sys.output[2];

    if (d->ppi_quiet)
        return;
    /* Low three bits are the RS-232 interrupt mask on the common PC-98
     * system-PPI wiring.  Take them from the output latch: the firmware
     * leaves port C an input, so the pins passed here float high. */
    d->rs_irq_mask = value & 7;
    pc98_rs_recalc_irq(d);

    /* PC-98 has no AT-style byte POST-code latch.  The system 8255
     * port C is the documented diagnostic/control register, so feed its
     * output latch to the POST reporter without installing a competing
     * I/O handler on the real 35h port. */
    postcard_pc98_diag_write(value);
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
     * into a cold reboot.  ppi_sys_port_c_in() supplies the real pin state. */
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
    pc98_lpt_set_strobe_mask(d->lpt, d->sys_port_c & PC98_SYS_C_PSTM);
    pc98_speaker_update(d);
}

void
pc98_system_ppi_install_io(pc98_mb_t *d)
{
    /* System PPI: odd byte lane */
    for (uint16_t p = 0x31; p <= 0x37; p += 2)
        io_sethandler(p, 1, ppi_sys_in, NULL, NULL, ppi_sys_out, NULL, NULL, d);
}

void
pc98_ppi_reset(pc98_mb_t *d)
{
    d->ppi_quiet = 1;
    i8255_reset(&d->ppi_sys);
    d->ppi_quiet = 0;
}

void
pc98_ppi_init(pc98_mb_t *d)
{
    i8255_set_priv(&d->ppi_sys, d);
    i8255_set_in(&d->ppi_sys, I8255_PORT_A, ppi_sys_port_a_in);
    i8255_set_in(&d->ppi_sys, I8255_PORT_B, ppi_sys_port_b_in);
    i8255_set_in(&d->ppi_sys, I8255_PORT_C, ppi_sys_port_c_in);
    i8255_set_out(&d->ppi_sys, I8255_PORT_C, ppi_sys_port_c_out);
    pc98_ppi_reset(d);
}
