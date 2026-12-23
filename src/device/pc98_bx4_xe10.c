/* NEC PC-9801BX4 and PC-9821Xe10 board configuration registers. */

#include <string.h>

#include "pc98_board.h"
#include "cpu.h"
#include <86box/io.h>
#include <86box/machine.h>
#include <86box/sound.h>

/* BX4 CPU clock control at 9892h/9894h.  There is no NEC documentation;
 * this is what the firmware relies on:
 *   - ITF F800:1C88 programs a speed change: 9894h=0, 9892h=low nibble of a
 *     table byte, then 9894h=08h|high nibble, and resets the CPU.
 *   - ITF F800:4AED reads 9894h after power-on.  With bit 3 set it clears
 *     9894h/9892h and resets the CPU again, so the pending change applies
 *     across that reset; with bit 3 clear, POST continues.
 *   - BIOS FD80:5867 (bank 7) copies 9894h bit 3 into the F0h reset value.
 * Both are plain read/write latches that power on as zero and survive an
 * F0h CPU reset.  Undecoded, 9894h read FFh and the ITF reset at F800:4B11
 * forever.  The clock change itself is not emulated. */
static uint8_t
pc98_bx4_clock_ctrl_in(uint16_t port, void *priv)
{
    return ((pc98_mb_t *) priv)->bx4_clock_ctrl[(port >> 1) & 1u];
}

static void
pc98_bx4_clock_ctrl_out(uint16_t port, uint8_t val, void *priv)
{
    ((pc98_mb_t *) priv)->bx4_clock_ctrl[(port >> 1) & 1u] = val;
}

/* BX4 port 0534h.  There is no NEC documentation; the firmware uses bit 0
 * as a mode latch that takes effect through a CPU reset:
 *   - ITF F800:430E-433E writes it from the CPU-mode setting it keeps in CG
 *     backup RAM (5601h, line 0, byte 17h bit 2), alongside SDIP 8E1Eh
 *     bit 0, and reads it back at F800:1C68 and F800:289F.
 *   - The setup program returns to ITF F800:255C, which sets SHUT0/SHUT1,
 *     writes the inverse of bit 0 back to 0534h and halts with interrupts
 *     off (F800:2574-257E), waiting to be reset.
 *   - The reset entry (bank 7 FD80:001B-0025), seeing SHUT0/SHUT1 set,
 *     flips bit 0 back and goes on into the ITF without halting; it must
 *     not be reset there.  The ITF then rewrites bit 0 from the setting.
 * So this is a read/write latch that powers on as zero and survives a CPU
 * reset; a write that changes bit 0 arms a CPU reset (as F0h's) which the
 * next HLT with interrupts off takes, and the next 0534h write or CPU reset
 * disarms it.  Resetting on the write itself made the reset entry reset the
 * CPU again on every pass, so every SHUT0/SHUT1 reboot (a program's
 * F0h restart, MS-DOS's) hung at the reset vector.
 * Undecoded, it read FFh, so POST took the bit-0 branches, and leaving the
 * setup menu hung on a blank screen.  Whatever bit 0 switches on the board
 * (presumably the CPU clock mode) is not emulated. */
static uint8_t
pc98_bx4_cpu_mode_in(uint16_t port, void *priv)
{
    (void) port;
    return ((pc98_mb_t *) priv)->bx4_cpu_mode;
}

static void
pc98_bx4_cpu_mode_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t    *d       = (pc98_mb_t *) priv;
    const uint8_t changed = (uint8_t) (d->bx4_cpu_mode ^ val);

    d->bx4_cpu_mode       = val;
    d->bx4_cpu_mode_reset = !!(changed & 0x01u);
}

static void
pc98_bx4_hlt(void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    if (d->bx4_cpu_mode_reset && !(cpu_state.flags & I_FLAG))
        pc98_cpu_reset_out(0x0534, 0x00, priv);
}

/* BX4-family 063Eh/063Fh.  Their function is not known.  The ITF writes
 * 063Eh 01h or 02h (F800:5013-5020) and read-modify-writes 063Fh (F800:161B,
 * 16B3, 18A9, 2376, 239D); SETUP's CPU mode Low clears 063Fh bit 7.  The
 * MiSTer PC-9821 core read 063Eh = FEh and 063Fh = 6Ch on a real Xe10 at the
 * DOS prompt (docs/probes/PORTS.TXT) and found 063Fh to be a plain latch
 * (docs/bios-setup.md, CPU mode).  So 063Fh is a latch from 6Ch and 063Eh
 * reads FEh whatever was written. */
static uint8_t
pc98_bx4_063x_in(uint16_t port, void *priv)
{
    return (port == 0x063f) ? ((const pc98_mb_t *) priv)->bx4_063f : 0xfe;
}

static void
pc98_bx4_063x_out(uint16_t port, uint8_t val, void *priv)
{
    if (port == 0x063f)
        ((pc98_mb_t *) priv)->bx4_063f = val;
}

/* BX4-family 063Dh, a read-only board strap.  The firmware reads two bits:
 *   - Bit 1 places the IDE BIOS's work at E600h or E800h, and is read only
 *     in hi-res mode (bank 3 offset 0B4Eh); the BX4 is a normal-mode
 *     machine, so it reads 0.
 *   - Bit 6 marks a board variant.  With it set, the ITF records a CPU whose
 *     reset signature is 043xh (DX2) as 0480h (DX4) (patch at F800:6A20),
 *     programs the controller at 0411h/0413h and a 16550 at 238h-23Fh
 *     (F800:6A40, 42BB, 6A80), and the setup program offers the 2nd CCU
 *     (bank 3 offset 7BF1h selects its menu table 0370h over 4B52h).  It
 *     also reports that CCU to software: the ITF sets bit 3 of F800:0E91h
 *     in shadow RAM from this bit alone (F800:2E94), and Windows 95's
 *     detection registers the port from that flag without probing it.  The
 *     stock BX4 is an i486DX2-66 board, which would then name its own CPU a
 *     DX4 at 100 MHz, so on the BX4 it reads 0; the ITF still recognizes a
 *     DX4 (0480h) or a DX4 OverDrive (1480h, F800:41A9) without it.
 * The PC-9821Xe10 runs the same firmware with the bit set: the MiSTer
 * PC-9821 core measured 063Dh = ECh on one (docs/probes/PORTS.TXT), and its
 * CPU, an Am486DX4, resets with signature 0432h and has no CPUID
 * (docs/z486-local-patch.md), which is why the ITF needs the strap to call
 * it a DX4.  With COM4 disabled the board has no 2nd CCU, so the Xe10 clears
 * the bit and the firmware neither sets up, offers nor reports one; a CPU
 * with signature 043xh then keeps it, as on the BX4.  Undecoded, 063Dh read
 * FFh.  On the BX4 the bits the firmware does not read stay 1. */
#define PC98_BX4_STRAP  0xbdu
#define PC98_XE10_STRAP 0xecu
#define PC98_STRAP_CCU2 0x40u

/* The PC-9821Xe10's 2nd CCU is the COM4 slot. */
int
pc98_has_ccu2(pc98_model_t model)
{
    return (model == PC98_MODEL_XE10) && com_ports[3].enabled;
}

static uint8_t
pc98_bx4_strap_in(uint16_t port, void *priv)
{
    const pc98_mb_t *d = (const pc98_mb_t *) priv;

    (void) port;
    if (d->model != PC98_MODEL_XE10)
        return PC98_BX4_STRAP;
    return pc98_has_ccu2(d->model) ? PC98_XE10_STRAP : (PC98_XE10_STRAP & (uint8_t) ~PC98_STRAP_CCU2);
}

/* BX4 18F0h (index) / 18F2h (data), 16-bit registers.  There is no NEC
 * documentation (NP2kai stores the pair but leaves it unattached); this is
 * what the firmware does with it:
 *   - Index 17h bit 0 maps the battery-backed CG backup RAM over the
 *     56xxh/57xxh character cells, as SDIP 8E1Eh bit 2 does on the Ap2.  The
 *     ITF clears it at reset (F800:006D), sets it once it starts (F800:0106,
 *     40C8), keeps its settings, boot-key flags and memory configuration in
 *     those cells, and clears it again just before it hands over to the
 *     BIOS (F800:23AA, 2489), which then wipes the gaiji.  The PCI BIOS sets
 *     it around its ESCD reads and writes (bank 0 offsets 0517h/052Ah, CG
 *     5610h-567Fh and 5710h-57xxh).
 *   - Index 16h is set to 0 and back to 1 around the display
 *     resynchronization (F800:5284-53A6, bank 6 offset 62C1h); it is kept.
 *   - Index 15h takes four words and gives back results the ITF stores in
 *     CG 562Ah/562Bh (F800:546F-551A).  What it computes is not known, so it
 *     reads FFFFh, as it did undecoded.
 * Other indices are plain storage. */
static void
pc98_bx4_cfg_apply(pc98_mb_t *d)
{
    pc9801_video_set_cg_backup(d->video_dev, (d->bx4_cfg[0x17] & 0x0001u) != 0);
}

static uint16_t
pc98_bx4_cfg_inw(uint16_t port, void *priv)
{
    const pc98_mb_t *d = (const pc98_mb_t *) priv;

    if (port == 0x18f0)
        return d->bx4_cfg_index;
    if (d->bx4_cfg_index == 0x15)
        return 0xffffu;
    return d->bx4_cfg[d->bx4_cfg_index];
}

static uint8_t
pc98_bx4_cfg_in(uint16_t port, void *priv)
{
    const uint16_t val = pc98_bx4_cfg_inw(port & ~1u, priv);
    return (uint8_t) ((port & 1u) ? (val >> 8) : val);
}

static void
pc98_bx4_cfg_outw(uint16_t port, uint16_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    if (port == 0x18f0) {
        d->bx4_cfg_index = (uint8_t) val;
        return;
    }
    d->bx4_cfg[d->bx4_cfg_index] = val;
    if (d->bx4_cfg_index == 0x17)
        pc98_bx4_cfg_apply(d);
}

static void
pc98_bx4_cfg_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t     *d    = (pc98_mb_t *) priv;
    const uint16_t base = port & ~1u;
    uint16_t       cur  = (base == 0x18f0) ? d->bx4_cfg_index : d->bx4_cfg[d->bx4_cfg_index];

    if (port & 1u)
        cur = (uint16_t) ((cur & 0x00ffu) | ((uint16_t) val << 8));
    else
        cur = (uint16_t) ((cur & 0xff00u) | val);
    pc98_bx4_cfg_outw(base, cur, priv);
}

/* Register 91h bit 0 enables the PC-9821Xe10's 2nd CCU, as bit 0 of 81h does
 * the RS-232C.  The ITF clears it (F800:4A00) when the setup program's "2nd
 * CCU" item is set to not use it (CG 5620h line 0Ch bit 3); the UART then
 * answers no port and drives no interrupt.  F800:0E91h still reports the CCU
 * as fitted: the ITF takes that from the 063Dh strap alone. */
static void
pc98_ccu2_update(pc98_mb_t *d)
{
    if (d->ccu2 == NULL)
        return;
    if (d->mbcfg_regs[0x91] & 1u)
        serial_setup(d->ccu2, 0x0238, 5);
    else
        serial_setup(d->ccu2, 0x0000, 0xff);
}

static uint8_t
pc98_mbcfg_in(uint16_t port, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    if (port == 0x0411)
        return d->mbcfg_index;
    if (d->mbcfg_index == 0x00u)
        return (uint8_t) (0x10u | ((d->mbcfg_id_seq++ & 3u) << 6));
    return d->mbcfg_regs[d->mbcfg_index];
}

static void
pc98_mbcfg_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    if (port == 0x0411) {
        d->mbcfg_index = val;
        if (val == 0x00u)
            d->mbcfg_id_seq = 0;
        return;
    }
    if (d->mbcfg_index == 0x91u)
        val &= (uint8_t) ~0x08u; /* bit 3: self-clearing 2nd CCU reset */
    d->mbcfg_regs[d->mbcfg_index] = val;
    if (d->mbcfg_index == 0x21u)
        pc98_fdc_set_connected(d->fdc, val & 1u);
    else if (d->mbcfg_index == 0x81u)
        pc98_serial_set_connected(d->serial, val & 1u);
    else if (d->mbcfg_index == 0x91u)
        pc98_ccu2_update(d);
    else if (d->mbcfg_index == 0xb1u)
        pc98_rtc_set_cal_enabled(d->rtc, val & 1u);
}

static uint8_t
pc98_b00_inb(uint16_t port, void *priv)
{
    const pc98_mb_t *d = (const pc98_mb_t *) priv;

    if (port == 0x0b00)
        return (uint8_t) d->b00_index;
    if (port == 0x0b01)
        return (uint8_t) (d->b00_index >> 8);
    return (d->b00_index < sizeof(d->b00_regs)) ? d->b00_regs[d->b00_index] : 0xffu;
}

static uint16_t
pc98_b00_inw(uint16_t port, void *priv)
{
    const pc98_mb_t *d = (const pc98_mb_t *) priv;

    if (port == 0x0b00)
        return d->b00_index;
    return (uint16_t) pc98_b00_inb(port, priv) | 0xff00u;
}

static void
pc98_b00_outb(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    if (port == 0x0b00)
        d->b00_index = (uint16_t) ((d->b00_index & 0xff00u) | val);
    else if (port == 0x0b01)
        d->b00_index = (uint16_t) ((d->b00_index & 0x00ffu) | ((uint16_t) val << 8));
    else if (d->b00_index < sizeof(d->b00_regs))
        d->b00_regs[d->b00_index] = val;
}

static void
pc98_b00_outw(uint16_t port, uint16_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    if (port == 0x0b00)
        d->b00_index = val;
    else
        pc98_b00_outb(port, (uint8_t) val, priv);
}

static void
pc98_ide_f1_out(uint16_t port, uint8_t val, void *priv)
{
    (void) port;
    (void) val;
    ((pc98_mb_t *) priv)->ide_f1_phase = 1;
}

void
pc98_bx4_install_io(pc98_mb_t *d)
{
    io_sethandler(0x00f1, 1, NULL, NULL, NULL, pc98_ide_f1_out, NULL, NULL, d);
    io_sethandler(0x0411, 1, pc98_mbcfg_in, NULL, NULL, pc98_mbcfg_out, NULL, NULL, d);
    io_sethandler(0x0413, 1, pc98_mbcfg_in, NULL, NULL, pc98_mbcfg_out, NULL, NULL, d);
    io_sethandler(0x0b00, 2, pc98_b00_inb, pc98_b00_inw, NULL, pc98_b00_outb, pc98_b00_outw, NULL, d);
    io_sethandler(0x0b02, 1, pc98_b00_inb, NULL, NULL, pc98_b00_outb, NULL, NULL, d);
    io_sethandler(0x9892, 1, pc98_bx4_clock_ctrl_in, NULL, NULL,
                  pc98_bx4_clock_ctrl_out, NULL, NULL, d);
    io_sethandler(0x9894, 1, pc98_bx4_clock_ctrl_in, NULL, NULL,
                  pc98_bx4_clock_ctrl_out, NULL, NULL, d);
    io_sethandler(0x0534, 1, pc98_bx4_cpu_mode_in, NULL, NULL,
                  pc98_bx4_cpu_mode_out, NULL, NULL, d);
    hlt_hook      = pc98_bx4_hlt;
    hlt_hook_priv = d;
    io_sethandler(0x063d, 1, pc98_bx4_strap_in, NULL, NULL, NULL, NULL, NULL, d);
    io_sethandler(0x063e, 2, pc98_bx4_063x_in, NULL, NULL, pc98_bx4_063x_out, NULL, NULL, d);
    io_sethandler(0x18f0, 4, pc98_bx4_cfg_in, pc98_bx4_cfg_inw, NULL,
                  pc98_bx4_cfg_out, pc98_bx4_cfg_outw, NULL, d);
}

void
pc98_bx4_reset(pc98_mb_t *d)
{
    d->bx4_clock_ctrl[0] = d->bx4_clock_ctrl[1] = 0;
    d->bx4_cpu_mode       = 0;
    d->bx4_cpu_mode_reset = 0;
    d->bx4_063f           = 0x6c;
    d->bx4_cfg_index      = 0;
    memset(d->bx4_cfg, 0, sizeof(d->bx4_cfg));
    d->ide_f1_phase = 0;
    d->mbcfg_index  = 0;
    d->mbcfg_id_seq = 0;
    memset(d->mbcfg_regs, 0, sizeof(d->mbcfg_regs));
    d->mbcfg_regs[0x21] = 0x01;
    d->mbcfg_regs[0x31] = 0x01;
    d->mbcfg_regs[0x81] = 0x01;
    d->mbcfg_regs[0x82] = 0x01;
    d->mbcfg_regs[0x91] = (d->model == PC98_MODEL_XE10) ? 0x01u : 0x00u;
    d->mbcfg_regs[0x92] = 0x02;
    d->mbcfg_regs[0xa1] = 0x01;
    d->mbcfg_regs[0xa2] = 0x01;
    d->mbcfg_regs[0xb1] = 0x01;
    d->mbcfg_regs[0xb2] = 0x01;
    pc98_ccu2_update(d);
    d->b00_index = 0;
    memset(d->b00_regs, 0, sizeof(d->b00_regs));
    d->b00_regs[0x69] = (sound_card_current[0] == SOUND_INTERNAL) ? 0x30u : 0x38u;
    if (pc98_has(d->model, PC98_FEAT_BX4_XE10_BOARD))
        pc98_bx4_cfg_apply(d);
}

void
pc98_bx4_close(const pc98_mb_t *d)
{
    if (hlt_hook_priv == d) {
        hlt_hook      = NULL;
        hlt_hook_priv = NULL;
    }
}
