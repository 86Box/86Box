/*
 * NEC PC-98 motherboard control ports and device lifecycle.
 *
 * The low I/O decoder follows the PC-9801 split-byte bus: 8259 and 8237 share
 * 00h-1fh on opposite byte lanes, the two 8255s and two 8251s are interleaved,
 * and the PIT lives on odd ports while the display/GRCG registers occupy the
 * even ports in the same 70h-7fh window.
 */

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "pc98_board.h"
#include "cpu.h"
#include <86box/chipset.h>
#include <86box/thread.h>
#include <86box/hdd.h>
#include <86box/hdc.h>
#include <86box/cdrom.h>
#include <86box/io.h>
#include <86box/keyboard.h>
#include <86box/machine.h>
#include <86box/mouse.h>
#include <86box/pic.h>
#include <86box/snd_speaker.h>
#include <86box/sound.h>
#include <86box/plat.h>
#include <86box/plat_unused.h>

/* 86Box CPU core: 80286 software reset that leaves RAM and devices alone. */
extern void softresetx86(void);

/* Boot diagnostics for the extended-memory sizing loop.
 *
 * The VX ITF measures memory above 1 MiB from protected mode by walking two
 * 64 KiB descriptors upward in 128 KiB steps: for each step it fills both
 * windows with a pattern (rep stosw) and verifies them (repz scasw), and the
 * first step that does not read back ends the walk.  It then resets the CPU
 * through F0h, and back in real mode computes
 *
 *     [0000:0401] = (final descriptor base >> 16 - 10h) / 2
 *
 * i.e. the extended-memory size in 128 KiB units.  If nothing answers at
 * 100000h the very first pass fails and the machine reports no extended
 * memory at all - which is also exactly what a 640 KB configuration looks
 * like, since there is then genuinely nothing mapped up there.
 *
 * Logging only new high-water marks turns the walk into one line per step, so
 * the log shows how far the probe got and where the mapping stopped. */
/* Dump bytes in a single pclog call.
 *
 * 86Box's log collapses consecutive identical entries, so emitting one pclog
 * per byte turns every dump into "00 *** 15 repeats ***" and has to be
 * reassembled by hand.  Format the whole line first. */
#if PC98_LOG_ENABLED
void
pc98_hexdump(const char *tag, uint32_t addr, unsigned count)
{
    char line[3 * 16 + 1];

    if (!ram)
        return;
    while (count) {
        const unsigned n   = (count > 16u) ? 16u : count;
        unsigned       pos = 0;

        for (unsigned i = 0; i < n; i++)
            pos += (unsigned) snprintf(line + pos, sizeof(line) - pos, "%02X ",
                                       ram[addr + i]);
        pc98_log("[PC98] %s %06X: %s\n", tag, addr, line);
        addr += n;
        count -= n;
    }
}

/* Find the descriptor pair the ITF's memory walk drives.
 *
 * It builds two data descriptors with limit FFFFh, base low word zero and
 * access 93h, at consecutive 8-byte slots, whose base bits 23:16 differ by
 * one.  Searching for that shape locates the GDT wherever it actually is,
 * without needing to guess at the CPU's GDTR. */
static void
pc98_find_walk_descriptors(void)
{
    unsigned found = 0;

    if (!ram)
        return;

    for (uint32_t a = 0; a + 16u <= 0x000a0000u && found < 4u; a += 4u) {
        if (ram[a] != 0xffu || ram[a + 1] != 0xffu || ram[a + 2] != 0x00u || ram[a + 3] != 0x00u || ram[a + 5] != 0x93u)
            continue;
        if (ram[a + 8] != 0xffu || ram[a + 9] != 0xffu || ram[a + 10] != 0x00u || ram[a + 11] != 0x00u || ram[a + 13] != 0x93u)
            continue;
        if (ram[a + 12] != (uint8_t) (ram[a + 4] + 1u))
            continue;

        found++;
        pc98_log("[PC98] walk descriptor pair at %06X: bases %02X0000 and "
              "%02X0000 (GDT base would be %06X)\n",
              a, ram[a + 4], ram[a + 12], a - 0x40u);
    }

    if (!found)
        pc98_log("[PC98] no walk descriptor pair found in conventional RAM\n");
}
#endif

static uint8_t
pc98_protect_mem_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_mb_t *) priv)->protect_mem_reg;
}

static void
pc98_protect_mem_out(uint16_t port, uint8_t val, void *priv)
{
    (void) port;
    ((pc98_mb_t *) priv)->protect_mem_reg = val;
}

static void
vrtc_clear_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    (void) val;
    pc9801_video_vrtc_reset(d->video_dev);

#if PC98_LOG_ENABLED
    static int vrtc_count = 0;
    if (++vrtc_count >= 60) {
        vrtc_count = 0;
        pc98_log("[PC98-CPU] %04X:%04X AX=%04X BX=%04X CX=%04X DX=%04X SP=%04X BP=%04X SI=%04X DI=%04X DS=%04X ES=%04X SS=%04X\n",
              CS, (uint16_t) cpu_state.pc, AX, BX, CX, DX, SP, BP, SI, DI, DS, ES, SS);
    }
#endif
}

static void
nmi_ff_out(uint16_t port, uint8_t val, void *priv)
{
    (void) val;
    ((pc98_mb_t *) priv)->nmi_ff = (uint8_t) ((port - 0x50u) >> 1);
}

static int
pc98_a20_enabled(void)
{
    /* rammask is the authoritative address-line state.  In particular, the
     * generic 286 reset path can transiently leave mem_a20_state at zero
     * while the physical mask is still open. */
    return (rammask & 0x00100000u) != 0;
}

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

static void pc98_cpu_reset_out(uint16_t port, uint8_t val, void *priv);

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
pc98_has_ccu2(void)
{
    return (pc98_board_variant == PC98_VARIANT_XE10) && com_ports[3].enabled;
}

static uint8_t
pc98_bx4_strap_in(uint16_t port, void *priv)
{
    (void) port;
    (void) priv;
    if (pc98_board_variant != PC98_VARIANT_XE10)
        return PC98_BX4_STRAP;
    return pc98_has_ccu2() ? PC98_XE10_STRAP : (PC98_XE10_STRAP & (uint8_t) ~PC98_STRAP_CCU2);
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

static int
a20_has_f6(const pc98_model_t model)
{
    return PC98_MODEL_IS_486(model) || (model == PC98_MODEL_DA);
}

static uint8_t
a20_in(uint16_t port, void *priv)
{
    pc98_mb_t    *d      = (pc98_mb_t *) priv;
    const uint8_t masked = pc98_a20_enabled() ? 0u : 1u;

    /* PC-98 A20 status is active-low: bit 0 == 1 means A20 is masked.
     * F2h has the remaining bits pulled high. Later 32-bit boards also
     * expose the NMI FF in F6h bit 1. VX leaves F6h undecoded. */
    if (port == 0xf2)
        return (uint8_t) (0xfeu | masked);
    if ((port == 0xf6) && a20_has_f6(d->model))
        return masked | (d->nmi_ff << 1);
    return 0xff;
}

static void
a20_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = priv;

    /* F2h opens A20 on all models. On the DA and 486 boards, F6h additionally
     * accepts 02h (open) / 03h (mask). The DA-37 decodes 04h/44h separately. */
    if (port == 0xf2) {
        mem_a20_alt = 2;
        mem_a20_recalc();
    } else if ((port == 0xf6) && a20_has_f6(d->model) && ((val == 2u) || (val == 3u))) {
        mem_a20_key = mem_a20_chipset = 0;
        mem_a20_alt                   = val == 2u ? 2 : 0;
        mem_a20_recalc();
    }
}

static uint8_t
pc98_i486_cpu_mode_in(uint16_t port, void *priv)
{
    (void) priv;
    (void) port;

    return 0x00;
}

/* PC-98 CPU reset port F0h.
 *
 * An 80286 cannot leave protected mode by itself, so the VX firmware returns
 * to real mode the documented way: it parks its resume address on the stack,
 * saves SS:SP at 0000:0404, clears SHUT0/SHUT1 through the system 8255, then
 *
 *     mov al,0
 *     out 0F0h,al
 *     jmp $
 *
 * and waits to be reset out of that spin loop.  Without this handler the OUT
 * is swallowed and the machine hangs on the EB FE forever, which is exactly
 * where the IPL stops just as it starts exercising memory above 1 MiB.
 *
 * This is a CPU-only reset.  Conventional RAM, the 8255 SHUT latch and the
 * 043Dh IPL bank must all survive it: the firmware's shutdown handler reads
 * 0000:0404 for its stack, 35h for the shutdown reason, and (on the ITF path)
 * builds a bank-switch trampoline at 0000:04F8 and jumps to it.  Running the
 * motherboard or machine reset here would destroy all three. */
static void
pc98_cpu_reset_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;

    /* VX ITFs write 00h for the 286 and 07h for the V30. Undocumented
     * 9801/9821 (io_cpu.txt) maps write bit 0 to read bit 1 and suggests
     * bit 2 selects the refresh mode. Latch the request across CPU reset
     * without switching the running CPU core or changing DRAM timing. */
    if (d->model == PC98_MODEL_VX)
        d->vx_f0_mode = (uint8_t) (((val & 1u) << 1) | (val & 4u));

    if (pc9801_video_memsw_commit(d->video_dev))
        nec_pc98_update_sound_switch(d->chipset);
    d->bx4_cpu_mode_reset = 0;

    pc98_log("[PC98] CPU reset via F0h (SHUT0=%u SHUT1=%u)\n",
          !!(d->sys_port_c & PC98_SYS_C_SHUT0),
          !!(d->sys_port_c & PC98_SYS_C_SHUT1));

    /* With SHUT0 set the reset is a restart rather than a return from
     * protected mode, and the firmware boots from scratch.  The onboard IDE
     * BIOS then expects its drives in their power-on state (see
     * pc98_ide_restart()); the protected-mode returns all clear SHUT0
     * first, and they must leave the drives alone. */
    if (d->sys_port_c & PC98_SYS_C_SHUT0)
        pc98_ide_restart();

#if PC98_LOG_ENABLED
    /* The ITF sizes extended memory by walking a protected-mode descriptor
     * upward in 128 KiB steps, then resets the CPU through this port and, back
     * in real mode, converts the descriptor's final base into the answer:
     *
     *     mov al, ds:8044h     ; base bits 23:16 the walk stopped at
     *     sub al, 10h          ; minus 1 MiB
     *     shr al, 1            ; -> 128 KiB units
     *     mov ds:0401h, al     ; extended memory size
     *
     * Reporting it here says whether the walk found the memory at all, which
     * is a different question from whether the firmware then displays it. */
    if (ram != NULL) {
        const unsigned base_high = ram[0x8044u];
        const unsigned kb        = (base_high >= 0x10u)
            ? ((base_high - 0x10u) / 2u) * 128u
            : 0u;

        /* These are PHYSICAL addresses, not offsets in the host `ram`
         * allocation.  With the generic mem_remap_top() layout a perfectly
         * valid guest address at/above 1 MiB can be backed by ram+A0000h, and
         * with a 640 KiB configuration ram[100000h] is outright out of
         * bounds.  The old diagnostic memcpy()s therefore caused a host
         * access violation exactly when the IPL issued its first F0h reset
         * while probing high memory.  Read through the memory bus instead. */
        const uint16_t first_begin  = mem_readw_phys(0x100000u);
        const uint16_t first_end    = mem_readw_phys(0x10fffeu);
        const uint16_t second_begin = mem_readw_phys(0x110000u);
        const uint16_t second_end   = mem_readw_phys(0x11fffeu);
        const uint16_t low_begin    = mem_readw_phys(0x000000u);
        const uint16_t low_second   = mem_readw_phys(0x010000u);

        if (base_high == 0x11u) {
            pc98_log("[PC98] CPU reset 1 (A20 wrap test)\n");
        } else {
            pc98_log("[PC98] memory walk stopped at descriptor base %02Xh "
                  "-> %u KB extended\n",
                  base_high, kb);
        }
        pc98_log("[PC98] memory probe windows: 100000=%04X 10FFFE=%04X "
              "110000=%04X 11FFFE=%04X; aliases 000000=%04X 010000=%04X; "
              "rammask=%08X\n",
              first_begin, first_end, second_begin, second_end,
              low_begin, low_second, rammask);

        /* The walk drives two descriptors, at GDT offsets 40h and 48h, whose
         * base bits 23:16 live at 8044h and 804Ch.  It starts them at 10h and
         * 11h and adds two to each per 128 KiB pass, so 8044h should only ever
         * hold an even value.  Dumping both, with the rest of the pair, shows
         * whether the loop ran at all and whether the GDT really is where the
         * firmware's real-mode read assumes it is. */
        pc98_hexdump("GDT?", 0x8000u, 128u);
        pc98_find_walk_descriptors();
    }

#endif

    /* F0h resets only the CPU (including protected-mode return through RESET).
     * Preserve both the physical FDC command and its wrapper/route until the
     * guest resets the controller at 94h/CCh. Dropping just the wrapper here
     * orphaned a live DMA request and its media callback on a CPU-only reset. */

#if PC98_LOG_ENABLED
    /* F0h starts a new firmware pass without rebuilding the motherboard.
     * Reset the bounded trace counters so a warm boot still captures the
     * command and result phases which follow the reset. */
    d->fdc_logged              = 0;
    d->dma_logged              = 0;
    d->firmware_memsize_logged = 0;
#endif

    /* F0h resets the CPU and returns the PC-98 address bus to its reset
     * compatibility state.  Reassert the board state here as well as in the
     * common 286 reset path, because softresetx86() may be suppressed by the
     * generic soft-reset guard.  F2h later unmasks addresses at/above 1 MiB. */
    softresetx86();

    mem_a20_key     = 0;
    mem_a20_alt     = 0;
    mem_a20_chipset = 0;
    mem_a20_recalc();
    rammask = 0x000fffffU;

    /* The 286 reset-vector fetch still has to reach FFFFF0h with the external
     * address bus masked.  This one-shot bypass affects only that fetch; the
     * 20-bit compatibility mask remains active for firmware execution. */
    mem_a20_reset_vector_bypass_once();
    flushmmucache();
}

/* Whether bank 0 or 1 of the onboard IDE interface (IDE board 0 or 1: 86Box
 * channels 0-1 or 2-3, a bank's master and slave) has a device. */
int
pc98_onboard_ide_present(unsigned bank)
{
    for (int i = 0; i < HDD_NUM; i++) {
        if ((hdd[i].bus_type == HDD_BUS_IDE) && ((hdd[i].ide_channel >> 1) == bank))
            return 1;
    }
    for (int i = 0; i < CDROM_NUM; i++) {
        if ((cdrom[i].bus_type == CDROM_BUS_ATAPI) && ((cdrom[i].ide_channel >> 1) == bank))
            return 1;
    }
    return 0;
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
    if (d->mbcfg_index == 0x81u)
        pc98_rs_recalc_irq(d);
    else if (d->mbcfg_index == 0x91u)
        pc98_ccu2_update(d);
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

static uint8_t
pc98_cpu_itf_in(uint16_t port, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;

    /* APC ITF F800:128A tests bit 0 after a RAM write. Assume standard
     * onboard RAM (bits 3 and 0) and leave the unverified high bits clear. */
    if (d->model == PC98_MODEL_VX)
        return 0x09 | d->vx_f0_mode;

    /* A DA with the DA-35 interface but no drive reads C9h in DOS.
     * The DA ITF (F800:185B) tests active-low internal SASI (bit 5)
     * and SCSI (bit 6) presence. The optional DA-37 pulls bit 6 low
     * through its own port handler. C-Bus cards do not change these signals. */
    if (d->model == PC98_MODEL_DA)
        return 0xe9;

    /* BX4: bits 5 and 6 are active-low drive presence for the two IDE banks
     * (0432h).  ITF F800:19DF turns them into the IDE BIOS's drive bitmap
     * (bit 5 -> bit 0, bank 0's master; bit 6 -> bit 2, bank 1's master) and
     * F800:0207 skips the IDE BIOS shadow copy when both are set.  After a
     * write to 00F1h, the first two reads of 00F0h return primary then
     * secondary IDE presence in bit 5.  The MiSTer PC-9821 core measured the
     * PC-9821Xe10's byte as 89h with both banks fitted, A9h, C9h and E9h
     * without the first, the second or either. */
    if (d->model == PC98_MODEL_BX4) {
        uint8_t val = (pc98_board_variant == PC98_VARIANT_XE10) ? 0x89 : 0x00;
        if (!pc98_onboard_ide_present(0))
            val |= 0x20;
        if (!pc98_onboard_ide_present(1))
            val |= 0x40;
        if (d->ide_f1_phase == 1u) {
            d->ide_f1_phase = 2u;
        } else if (d->ide_f1_phase == 2u) {
            d->ide_f1_phase = 0u;
            val             = (uint8_t) ((val & ~0x20u) | (!pc98_onboard_ide_present(1) ? 0x20u : 0u));
        }
        return val;
    }

    /* The An ITF (F800:1D6B, 332A) tests bit 5 before copying and
     * enabling the IDE BIOS. It only probes the primary bank. */
    if ((d->model == PC98_MODEL_AP2) && (pc98_board_variant == PC98_VARIANT_AN) &&
        !pc98_onboard_ide_present(0))
        return 0x60;

    return 0x40;
}

void
pc98_install_io(pc98_mb_t *d)
{
    pc98_system_ppi_install_io(d);
    pc98_serial_install_io(d);
    pc98_printer_install_io(d);
    pc98_rtc_install_io(d);
    pc98_dma_install_io(d);
    for (uint16_t p = 0x50; p <= 0x56; p += 2)
        io_sethandler(p, 1, NULL, NULL, NULL, nmi_ff_out, NULL, NULL, d);

    pc98_artic_install_io(d);
    io_sethandler(0x64, 1, NULL, NULL, NULL, vrtc_clear_out, NULL, NULL, d);

    pc98_pit_install_io(d);
    pc98_fdc_install_io(d);

    io_sethandler(0xf0, 1, pc98_cpu_itf_in, NULL, NULL, pc98_cpu_reset_out, NULL, NULL, d);
    if (d->model == PC98_MODEL_BX4)
        io_sethandler(0xf1, 1, NULL, NULL, NULL, pc98_ide_f1_out, NULL, NULL, d);

    io_sethandler(0xf2, 1, a20_in, NULL, NULL, a20_out, NULL, NULL, d);
    if (d->model != PC98_MODEL_VX)
        io_sethandler(0xf4, 1, pc98_dma_speed_in, NULL, NULL, pc98_dma_speed_out, NULL, NULL, d);
    if (a20_has_f6(d->model))
        io_sethandler(0xf6, 1, a20_in, NULL, NULL, a20_out, NULL, NULL, d);
    io_sethandler(0x0567, 1, pc98_protect_mem_in, NULL, NULL, pc98_protect_mem_out, NULL, NULL, d);
    /* The BX4 decodes 0534h as a latch of its own (pc98_bx4_cpu_mode_out());
     * a second handler would AND its 00h into every read. */
    if (d->model == PC98_MODEL_AP2) {
        io_sethandler(0x0534, 1, pc98_i486_cpu_mode_in, NULL, NULL, NULL, NULL, NULL, d);
    }
    pc98_sdip_install_io(d);
    if (d->model == PC98_MODEL_BX4) {
        io_sethandler(0x0411, 1, pc98_mbcfg_in, NULL, NULL, pc98_mbcfg_out, NULL, NULL, d);
        io_sethandler(0x0413, 1, pc98_mbcfg_in, NULL, NULL, pc98_mbcfg_out, NULL, NULL, d);
        io_sethandler(0x0434, 1, pc98_rs_ext_ctrl_in, NULL, NULL, pc98_rs_ext_ctrl_out, NULL, NULL, d);
        io_sethandler(0x0b00, 2, pc98_b00_inb, pc98_b00_inw, NULL, pc98_b00_outb, pc98_b00_outw, NULL, d);
        io_sethandler(0x0b02, 1, pc98_b00_inb, NULL, NULL, pc98_b00_outb, NULL, NULL, d);
        io_sethandler(0x0530, 2, pc98_simm_in, NULL, NULL,
                      pc98_simm_out, NULL, NULL, d);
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
        io_sethandler(0x0140, 15, pc98_xprn_in, NULL, NULL, pc98_xprn_out, NULL, NULL, d);
        io_sethandler(0x18f0, 4, pc98_bx4_cfg_in, pc98_bx4_cfg_inw, NULL,
                      pc98_bx4_cfg_out, pc98_bx4_cfg_outw, NULL, d);
    }
    if ((d->model == PC98_MODEL_AP2) && (pc98_board_variant == PC98_VARIANT_AN)) {
        io_sethandler(0x0530, 2, pc98_simm_in, NULL, NULL, pc98_simm_out, NULL, NULL, d);
    }
    pc98_dma_install_access_io(d);
    if (PC98_MODEL_IS_486(d->model)) {
        io_sethandler(0x045f, 1, pc98_wait_5f_in, NULL, NULL,
                      pc98_wait_5f_out, NULL, NULL, d);
        io_sethandler(0x98d7, 1, pc98_mouse_irq_in, NULL, NULL,
                      pc98_mouse_irq_out, NULL, NULL, d);
        pc98_dma_install_ext_io(d);
    }

    pc98_mouse_install_io(d);
}

void
pc98_mb_reset(void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    pc9801_video_memsw_commit(d->video_dev);
    d->sdip_bank = d->display_frequency = 0;
    if (d->model == PC98_MODEL_VX)
        d->vx_f0_mode = (cpu_s && (cpu_s->cpu_type < CPU_286)) ? 0x06 : 0x00;
    d->bx4_clock_ctrl[0] = d->bx4_clock_ctrl[1] = 0;
    d->bx4_cpu_mode       = 0;
    d->bx4_cpu_mode_reset = 0;
    d->bx4_063f     = 0x6c;
    d->xprn_mode   = 0x00;
    d->xprn_ecp[0] = 0xff;
    d->xprn_ecp[1] = 0x00;
    d->xprn_ecp[2] = 0x01;
    d->bx4_cfg_index = 0;
    memset(d->bx4_cfg, 0, sizeof(d->bx4_cfg));
    d->ide_f1_phase    = 0;
    d->dma_speed_ctrl  = 0x04;
    d->wait_5f_ctrl    = 0x29;
    d->protect_mem_reg = 0x00;
    d->mouse_irq_ctrl  = 0x0d; /* INT6 (IRQ 13), enabled */
    d->mbcfg_index     = 0;
    d->mbcfg_id_seq    = 0;
    memset(d->mbcfg_regs, 0, sizeof(d->mbcfg_regs));
    d->mbcfg_regs[0x21] = 0x01;
    d->mbcfg_regs[0x31] = 0x01;
    d->mbcfg_regs[0x81] = 0x01;
    d->mbcfg_regs[0x82] = 0x01;
    d->mbcfg_regs[0x91] = (pc98_board_variant == PC98_VARIANT_XE10) ? 0x01u : 0x00u;
    d->mbcfg_regs[0x92] = 0x02;
    d->mbcfg_regs[0xa1] = 0x01;
    d->mbcfg_regs[0xa2] = 0x01;
    d->mbcfg_regs[0xb1] = 0x01;
    d->mbcfg_regs[0xb2] = 0x01;
    pc98_ccu2_update(d);
    d->b00_index        = 0;
    memset(d->b00_regs, 0, sizeof(d->b00_regs));
    d->b00_regs[0x69] = (sound_card_current[0] == SOUND_INTERNAL) ? 0x30u : 0x38u;
    if (d->model == PC98_MODEL_BX4)
        pc98_bx4_cfg_apply(d);
    pc98_simm_reset(d);
    pc9801_video_set_display_freq(d->video_dev, 0);

    pc98_fdc_reset_route(d);
    d->nmi_ff            = 0;
    picintc((1u << 0) | (1u << 1) | (1u << 2) | (1u << 4) | (1u << 10) | (1u << 11));
    /* Power-on state: both shutdown flags inactive, so the reset entry point
     * takes the cold-boot path instead of trying to resume through a stack
     * that does not exist yet. */
    d->sys_port_c = PC98_SYS_C_RESET;
    pc98_rtc_reset_board(d);
    pc98_serial_reset(d);
    pc98_kbd_reset(d->kbd);
    pc98_dma_reset(d);
    pc98_pit_reset(d);

    pc98_fdc_reset_controller(d);
    pc98_ppi_reset(d);
    /* Both USARTs are device_t instances and reset through the framework,
     * coming up with CTS asserted. */
}

void
pc98_mb_speed_changed(void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    pc98_pit_reclock(d);

    pc98_artic_reclock(d);
}

void
pc98_mb_close(void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    if (hlt_hook_priv == d) {
        hlt_hook      = NULL;
        hlt_hook_priv = NULL;
    }
    speaker_set_pc98_state(0, 0);
    if (PC98_MODEL_IS_486(d->model) || (d->model == PC98_MODEL_DA))
        pc98_sdip_save(d);
    pc98_log("[PC98-SHUTDOWN-CPU] CS:IP=%04X:%04X AX=%04X BX=%04X CX=%04X DX=%04X SP=%04X BP=%04X SI=%04X DI=%04X DS=%04X ES=%04X SS=%04X\n",
          CS, (uint16_t) cpu_state.pc, AX, BX, CX, DX, SP, BP, SI, DI, DS, ES, SS);
#if PC98_LOG_ENABLED
    uint32_t phys_ip = (CS << 4) + (uint16_t) cpu_state.pc;
    if (ram != NULL && phys_ip < (uint32_t) mem_size * 1024u)
        pc98_hexdump("CS:IP bytes", phys_ip, 16u);
#endif
    timer_disable(&d->seek_irq_timer[0]);
    timer_disable(&d->seek_irq_timer[1]);
    timer_disable(&d->ready_poll_timer);
    timer_disable(&d->mouse_timer);
    timer_disable(&d->rtc_tp_timer);
    if (mouse_type == MOUSE_TYPE_INTERNAL)
        mouse_set_poll(NULL, NULL);
    pc98_pit_close();
    free(d);
}

void
machine_pc98_hard_reset_setup(void)
{
    pc98_kbd_set_help_at_reset();
    pc_reset_hard();
}
