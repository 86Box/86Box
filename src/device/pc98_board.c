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

#include "pc98_board.h"
#include "cpu.h"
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

static int
a20_has_f6(const pc98_model_t model)
{
    return pc98_has(model, PC98_FEAT_EXT_IO) || (model == PC98_MODEL_DA);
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
void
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
    if (pc98_has(d->model, PC98_FEAT_BX4_XE10_BOARD)) {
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

    io_sethandler(0xf2, 1, a20_in, NULL, NULL, a20_out, NULL, NULL, d);
    if (d->model != PC98_MODEL_VX)
        io_sethandler(0xf4, 1, pc98_dma_speed_in, NULL, NULL, pc98_dma_speed_out, NULL, NULL, d);
    if (a20_has_f6(d->model))
        io_sethandler(0xf6, 1, a20_in, NULL, NULL, a20_out, NULL, NULL, d);
    /* The BX4 decodes 0534h as a latch of its own (pc98_bx4_cpu_mode_out());
     * a second handler would AND its 00h into every read. */
    if (pc98_has(d->model, PC98_FEAT_EXT_IO) && !pc98_has(d->model, PC98_FEAT_BX4_XE10_BOARD))
        io_sethandler(0x0534, 1, pc98_i486_cpu_mode_in, NULL, NULL, NULL, NULL, NULL, d);
    pc98_sdip_install_io(d);
    if (pc98_has(d->model, PC98_FEAT_BX4_XE10_BOARD))
        pc98_bx4_install_io(d);
    pc98_dma_install_access_io(d);
    if (pc98_has(d->model, PC98_FEAT_EXT_IO)) {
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
    d->dma_speed_ctrl = 0x04;
    d->wait_5f_ctrl   = 0x29;
    d->mouse_irq_ctrl = 0x0d; /* INT6 (IRQ 13), enabled */
    pc98_bx4_reset(d);
    nec_pc98_reset_board(d->chipset);
    pc9801_video_set_display_freq(d->video_dev, 0);

    pc98_fdc_reset_route(d);
    d->nmi_ff = 0;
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
    pc98_bx4_close(d);
    speaker_set_pc98_state(0, 0);
    if (pc98_has(d->model, PC98_FEAT_EXT_IO) || (d->model == PC98_MODEL_DA))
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
