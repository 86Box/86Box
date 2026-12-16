/*
 * 86Box experimental NEC PC-9801 series main framework.
 *
 * VERY IMPORTANT FOR CONTRIBUTERS:
 * This is deliberately a PC-98 motherboard, not an AT with ports moved around.
 * The low I/O decoder follows the PC-9801 split-byte bus: 8259 and 8237 share
 * 00h-1fh on opposite byte lanes, the two 8255s and two 8251s are interleaved,
 * and the PIT lives on odd ports while the display/GRCG registers occupy the
 * even ports in the same 70h-7fh window.
 */
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/chipset.h>
#include <86box/timer.h>
#include <86box/thread.h>
#include <86box/dma.h>
#include <86box/fdc.h>
#include <86box/fdc_ext.h>
#include <86box/fdd.h>
#include <86box/hdd.h>
#include <86box/hdc.h>
#include <86box/cdrom.h>
#include <86box/io.h>
#include <86box/keyboard.h>
#include <86box/lpt.h>
#include <86box/m_pc98.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/mouse.h>
#include <86box/nvr.h>
#include <86box/pic.h>
#include <86box/pit.h>
#include <86box/pit_fast.h>
#include <86box/postcard.h>
#include <86box/rom.h>
#include <86box/serial.h>
#include <86box/snd_speaker.h>
#include <86box/sound.h>
#include <86box/video.h>
#include <86box/vid_pc98.h>
#include <86box/ppi.h>
#include <86box/pc98_log.h>
#include <86box/mouse_logibus.h>
#include <86box/plat.h>
#include <86box/plat_unused.h>

#define PC98_PIT_CLOCK_8M  1996800u /* X1 / 16, 8 MHz position */
#define PC98_PIT_CLOCK_10M 2457600u /* X1 / 13, 10 MHz position */
#define PC98_FDC_IRQ   11 /* slave 8259 IR3 */
#define PC98_FDC_DMA   2

/* System 8255 port C (35h), read/write, per the PC-9801 I/O map:
 *
 *   D7 SHUT0  0: continue processing after reset
 *   D6 PSTM   printer PSTB mask
 *   D5 SHUT1  0: abort processing on reset
 *   D4 MCKE   store the memory check result
 *   D3 BUZ    buzzer (0: sounding, 1: stopped)
 *   D2 TXRE / D1 TXEE / D0 RXRE   RS-232C interrupt enables
 *
 * The whole register is driven by bit set/reset commands to 37h (00h..0Fh)
 * and read back at 35h.  The firmware never sends port C a mode word, so the
 * 8255 keeps it configured as an input and the read has to come from the
 * board-level latch modelled here. */
#define PC98_SYS_C_SHUT0 0x80u
#define PC98_SYS_C_PSTM  0x40u
#define PC98_SYS_C_SHUT1 0x20u
#define PC98_SYS_C_MCKE  0x10u
#define PC98_SYS_C_BUZ   0x08u

/* Power-on latch: both shutdown flags inactive, buzzer stopped. */
#define PC98_SYS_C_RESET (PC98_SYS_C_SHUT0 | PC98_SYS_C_SHUT1 | PC98_SYS_C_BUZ)

/* DIP switch SW1, in switch order.  SW1-1 (display resolution) is reported
 * through the system PPI as CRTT; SW1-3 and SW1-8 come back through the
 * printer PPI; SW1-5 and SW1-6 through the mouse PPI. */
#define PC98_SW1_1 0x01u
#define PC98_SW1_3 0x04u
#define PC98_SW1_5 0x10u
#define PC98_SW1_6 0x20u
#define PC98_SW1_8 0x80u

/* Printer 8255 port B (42h), the system-type register. */
#define PC98_PRN_B_FIXED 0x80u /* D7 reads as 1, D6 as 0 */
#define PC98_PRN_B_MOD   0x20u /* system clock family: 1 = 8 MHz */
#define PC98_PRN_B_SW13  0x10u
#define PC98_PRN_B_SW18  0x08u
#define PC98_PRN_B_BSY   0x04u /* printer BUSY input, active low */
#define PC98_PRN_B_ACPU  0x02u /* 1 on V30 machines only */

/* 1MB (2HD) interface control register, written at 94h.  Only two bits exist:
 * everything else reads back from the separate switch register. */
#define PC98_FDC_1MB_RST 0x80u /* uPD765 reset, asserted HIGH */
#define PC98_FDC_1MB_RDY 0x40u /* force READY */

/* 640KB (2DD) interface control register, written at CCh. */
#define PC98_FDC_640_RST  0x80u
#define PC98_FDC_640_FRY  0x40u /* force READY, latched only while AIE is set */
#define PC98_FDC_640_AIE  0x20u /* attention interrupt enable: FRY write enable */
#define PC98_FDC_640_DMAE 0x10u /* 0: DMA inhibited */
#define PC98_FDC_640_MTON 0x08u /* motor control */
#define PC98_FDC_640_TMSK 0x04u /* motor timer interrupt mask */
#define PC98_FDC_640_TTRG 0x01u /* start the motor timer */

/* Switch register read back at 94h / CCh. */
#define PC98_FDC_SW_FIXED 0x40u /* D6 reads as 1 on both interfaces */
#define PC98_FDC_SW_640   0x20u /* D5 reads as 1 on the 640KB interface */
#define PC98_FDC_SW_RDY   0x10u /* 640KB interface only: drive ready */
#define PC98_FDC_SW_TYP1  0x08u /* FDD #3,#4 type: 1 = 1MB/640KB dual */
#define PC98_FDC_SW_TYP0  0x04u /* FDD #1,#2 type: 1 = 1MB/640KB dual */

/* Depth of the buffered sense-interrupt queue: one entry per drive is what the
 * hardware can have outstanding, plus headroom for the post-reset reports. */
#define PC98_FDC_SIS_QUEUE 8

/* Mode register at BEh, both directions. */
#define PC98_FDC_MODE_SW32 0x08u /* read only: DIP SW3-2 */
#define PC98_FDC_MODE_SW31 0x04u /* read only: DIP SW3-1 */
#define PC98_FDC_MODE_FDE  0x02u /* drive switch:    0 = 640KB, 1 = 1MB */
#define PC98_FDC_MODE_PE   0x01u /* I/O port switch: 0 = 640KB, 1 = 1MB */

#define PC98_VX_DSW3_DEFAULT 0x7eu

/* DA software-DIP NVR image: five decoded bytes. */
#define PC98_DA_SDIP_SIZE 5u

/* 86Box CPU core: 80286 software reset that leaves RAM and devices alone. */
extern void softresetx86(void);

/* Start with a small keyboard FIFO and grow it if the guest stops draining
 * the USART. Dropping a queued break byte would leave that guest key held. */
#define PC98_KBD_FIFO_INITIAL 64u
#define PC98_KBD_BAUD         19200u
#define PC98_KBD_FRAME_BITS   11u /* start + 8 data + parity + stop */
#define PC98_KBD_BYTE_US      (PC98_KBD_FRAME_BITS * 1000000.0 / PC98_KBD_BAUD)
#define PC98_KBD_TICKS(ms)    (((ms) * PC98_KBD_BAUD + PC98_KBD_FRAME_BITS * 1000u - 1) / (PC98_KBD_FRAME_BITS * 1000u))
#define PC98_KBD_FIRST_REPEAT PC98_KBD_TICKS(500u)
#define PC98_KBD_REPEAT       PC98_KBD_TICKS(60u)
#define PC98_KBD_REPEAT_SOFT  0x8000u

/* NEC uPD4990A-compatible serial RTC as wired in PC-9801VM/VX-class
 * systems.  Port 20h supplies C0/C1/C2, STB, CLK and DATA IN; DATA OUT
 * appears on system PPI port B bit 0.  CS and OE are tied active. */
typedef struct pc98_rtc_t {
    uint8_t c_unlatched;
    uint8_t command;
    uint8_t stb;
    uint8_t clk;
    uint8_t data_in;
    uint8_t data_out;
    uint8_t  shift[7];
    uint64_t tp_period_ns; /* timing pulse period, 0 = none */
} pc98_rtc_t;

/* Battery-backed clock in the machine's NVR file: the chip's six time bytes,
 * then a signature. The running time lives in the core's internal clock
 * (nvr_time_get()/nvr_time_set()), which follows the time sync setting. */
#define PC98_RTC_NVR_SIZE  16u
#define PC98_RTC_NVR_MAGIC 8u /* offset of the "4990" signature */

enum {
    PC98_RTC_HOLD      = 0,
    PC98_RTC_SHIFT     = 1,
    PC98_RTC_TIME_SET  = 2,
    PC98_RTC_TIME_READ = 3
};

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
static void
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

static unsigned pc98_fdc_logged              = 0;
static unsigned pc98_dma_logged              = 0;
static int      pc98_firmware_memsize_logged = 0;
#endif

static void
pc98_configure_ram_map(pc98_model_t model)
{
    /* The BX4 keeps the RAM under A0000h-FFFFFh for its BIOS shadow (see
     * vid_pc98.c) and reports installed memory less 1 MiB as extended; its
     * ITF sizes the DRAM by address wrap-around (see pc98_simm_*), which a
     * 384 KiB block remapped above the DRAM would break. */
    if (model == PC98_MODEL_BX4)
        return;

    /* 86Box already models the conventional A0000h-FFFFFh hole.  PC-98
     * installed-memory sizes exclude that 384 KiB aperture, so recover the
     * hidden backing at the top of installed RAM.  CPU upgrades with a
     * 32-bit address bus can place this backing above 16 MiB.
     *
     * Real DA (2026-12-10): 861Eh bit5=0 makes POST report 512KB + 1024KB
     * instead of 640KB + 1024KB, and DAMAP sees 80000h-9FFFFh as absent
     * (0/32) while the 640KB setting reads it as RAM (32/32).  The DA branch
     * below installs that 128KB hole. */
    mem_remap_top_extended(384);

#if PC98_LOG_ENABLED
    const unsigned ext_kb = (mem_size > 640) ? (unsigned) (mem_size - 640) : 0u;
    if (ext_kb)
        pc98_log("[PC98] RAM map: configured %dKB total; "
              "%uKB hole remapped at %08X\n",
              mem_size, ram_remapped_mapping.enable ? ram_remapped_mapping.size >> 10 : 0u,
              ram_remapped_mapping.base);
    else
        pc98_log("[PC98] RAM map: 640KB conventional only, no extended RAM "
              "(configured %dKB)\n",
              mem_size);
#endif
}

#define PC98_SIMM_ROWS 10u
#define PC98_SIMM_SIZED_ROWS 6u /* rows the ITF probes for DRAM */
#define PC98_SIMM_EXEC_MAPS 255u

typedef struct pc98_mb_t {
    i8255_t        ppi_sys;
    i8255_t        ppi_prn;
    i8255_t        ppi_mouse;
    uint8_t        ppi_quiet; /* suppress pin callbacks during reset */
    logibus_counter_t mouse;
    uint8_t        mouse_divider; /* BFDBh: INT6 rate 120 Hz >> divider */
    pc_timer_t     mouse_timer;
    lpt_t         *printer;
    void          *usart_kbd; /* keyboard 8251, a device_t instance of the shared core */
    void          *usart_rs; /* RS-232C 8251, a device_t instance of the shared core */

    void         *pit;
    int           pit_fast;
    fdc_t        *fdc;
    void         *video_dev;
    pc98_video_t *video;
    pc98_model_t  model;
    uint8_t       sdip[24];
    uint8_t       sdip_bank;
    uint8_t       display_frequency;
    uint8_t       vx_f0_mode; /* 00F0h readback bits 1 and 2 */
    uint8_t       bx4_clock_ctrl[2]; /* [0] 9894h, [1] 9892h */
    uint8_t       bx4_cpu_mode; /* 0534h, see pc98_bx4_cpu_mode_out() */
    uint8_t       bx4_cpu_mode_reset; /* bit 0 changed: CLI/HLT resets the CPU */
    uint8_t       bx4_063f;     /* 063Fh latch, see pc98_bx4_063x_in() */
    /* BX4-family extended printer interface, see pc98_xprn_in(). */
    uint8_t       xprn_mode;    /* 0149h */
    uint8_t       xprn_ecp[3];  /* 014Bh, 014Dh, 014Eh */
    /* 18F0h index / 18F2h data, see pc98_bx4_cfg_out(). */
    uint8_t       bx4_cfg_index;
    uint16_t      bx4_cfg[256];
    /* BX4 DRAM row controller (0530h index, 0531h data); see pc98_simm_*. */
    uint8_t       simm_index;
    uint8_t       simm_start[PC98_SIMM_ROWS];
    uint8_t       simm_end[PC98_SIMM_ROWS];
    uint32_t      simm_bank_size[PC98_SIMM_ROWS];
    uint32_t      simm_bank_base[PC98_SIMM_ROWS];
    unsigned      simm_banks;
    uint32_t      simm_fixed; /* DRAM below the rows, decoded flat */
    int           simm_decoding;
    int           simm_reset; /* no row written since power-on */
    mem_mapping_t simm_map;
    mem_mapping_t simm_exec[PC98_SIMM_EXEC_MAPS];

    uint8_t dma_access_ctrl;
    uint8_t dma_ext_ctrl;
    uint16_t dma_ext_0e00;
    uint16_t dma_ext_0e02;
    uint8_t hole_15m_ctrl;
    uint8_t fdc_ctrl_1mb;
    uint8_t fdc_ctrl_640;
    uint8_t fry_640; /* 640KB interface FRY latch */
    uint8_t fdc_mode;
    uint8_t motor_1mb;
    uint8_t motor_640;
    uint8_t motor_on;
    /* The generic 86Box uPD765 has one mutable IRQ/DMA route, while a PC-98
     * exposes that one controller through two identities.  Media commands are
     * asynchronous, so once one identity starts such a command its physical
     * route must stay pinned until the result phase is drained.  Otherwise a
     * later BEh/control/probe access through the other identity can move an
     * in-flight CAh transfer from DMA3/IRQ10 to DMA2/IRQ11 (or vice versa). */
    uint8_t  fdc_route_lock;
    uint8_t  fdc_route_lock_bank; /* 0=640KB/CAh, 1=1MB/92h */
    uint8_t  dmae_640;
#if PC98_LOG_ENABLED
    uint8_t  fdc_xfer_ch;
    uint8_t  fdc_xfer_pending;
    uint32_t fdc_xfer_addr;
#endif
    /* The VM/VX exposes one physical uPD765 through two I/O identities, but
     * the two identities terminate on different PIC inputs.  SEEK/RECALIBRATE
     * completions therefore have to remember which bank issued them; a single
     * shared queue/timer lets a later CAh command steal a 92h completion.
     *
     * Index 0 = 640KB (C8h/CAh/CCh, IRQ10)
     * Index 1 = 1MB   (90h/92h/94h, IRQ11) */
    uint8_t sis_q[2][PC98_FDC_SIS_QUEUE][2];
    uint8_t sis_q_n[2];
    uint8_t sis_res[2][2];
    uint8_t sis_res_n[2];
    uint8_t sis_res_i[2];

    pc_timer_t seek_irq_timer[2];

    uint8_t    ready_seen; /* READY per unit at the last poll */
    pc_timer_t ready_poll_timer;

    /* SEEK and RECALIBRATE are completed by the PC-98 board wrapper rather
     * than by the generic 86Box FDC.  The generic core has only one pending
     * seek interrupt slot; real uPD765 hardware can have one seek outstanding
     * per drive.  Keeping the commands out of that single slot also prevents
     * an asynchronous 92h seek completion from being delivered later on IRQ10
     * after firmware has switched to the CAh identity. */
    uint8_t    wrapper_seek_cmd;
    uint8_t    wrapper_seek_need;
    uint8_t    fdc_in_params;
    uint8_t    fdc_cmd;
    uint8_t    trace_cmd[10];
    uint8_t    trace_cmd_n;
#if PC98_LOG_ENABLED
    uint8_t    trace_res[8];
    uint8_t    trace_res_n;
#endif
    uint8_t    fdc_3mode_dev_sel;
    uint8_t    fdc_3mode_144[2];
    uint8_t    dsw3;
    uint8_t    floppy_startup_density;
    mem_mapping_t da_ram_hole;  /* 80000h-9FFFFh when 861Eh bit5=0 */
    uint8_t    nmi_ff;
    uint8_t    rtc_ctrl;
    uint8_t    rtc_ext_mode; /* 0022h: uPD4993 extended-mode switch (bit 4) */
    uint8_t    cal_irq_ctrl; /* 0128h: calendar timer interrupt control */
    pc98_rtc_t rtc;
    pc_timer_t rtc_tp_timer;
    uint64_t   rtc_tp_cur_ns;
    nvr_t      nvr;
    uint8_t    rs_irq_mask;
    uint8_t    rs_irq_pending;
    uint8_t    rs_enabled;         /* COM1 enabled in the Ports settings */
    uint8_t    rs_ext_irq_ctrl;    /* 0034h: signal-change interrupt control */
    uint8_t    rs_ext_ctrl;        /* 0434h: extended RS-232C clock/detach */
    uint8_t    rs_fcr;             /* 0138h: FIFO control register */
    uint8_t    rs_vfast;           /* 013Ah: V-FAST divider */
    uint8_t    rs_iir_toggle;      /* 0136h: bit 6 FIFO ID toggle */
    uint8_t    rs_msr_prev;        /* 0134h: previous modem status */
    uint8_t    rs_msr_delta;       /* 0134h: latched modem delta bits */
    uint8_t    rs_sig_irq_latched; /* 0034h: edge-triggered modem IRQ */
    int        rs_pit_count;       /* last PIT ch2 divider */
    uint8_t    dma_speed_ctrl;     /* 00F4h: DMA clock/speed select */
    uint8_t    wait_5f_ctrl;       /* 045Fh: OUT 5Fh wait length */
    uint8_t    protect_mem_reg;    /* 0567h: protect-memory registration */
    uint8_t    ide_f1_phase;       /* 00F1h/00F0h two-read IDE presence F/F */
    uint8_t    mouse_irq_ctrl;     /* 98D7h: mouse interrupt vector & enable */
    uint8_t    mbcfg_index;        /* 0411h: motherboard configurator index */
    uint8_t    mbcfg_id_seq;       /* 0413h[00h]: 4-step probe sequence */
    uint8_t    mbcfg_regs[256];    /* 0413h: motherboard configurator data */
    serial_t  *ccu2;               /* Xe10: the 2nd CCU (COM4), or NULL */
    uint16_t   b00_index;          /* 0B00h: board config index */
    uint8_t    b00_regs[256];      /* 0B02h: board config data */
    uint8_t    dsw1;
    uint8_t    dsw2;
    /* System PPI port C output latch.  It lives on the board rather than
     * inside the 8255 - the firmware only ever drives it with bit set/reset
     * commands to 37h - so it is tracked from the raw port writes and is
     * unaffected by 8255 mode words and by an 80286 software reset. */
    uint8_t sys_port_c;

    mutex_t   *kbd_lock;
    pc_timer_t kbd_timer;
    pc_timer_t help_hold_timer; /* releases the HELP held by a setup reset */
    uint8_t    help_held;
    uint8_t   *kbd_fifo;
    size_t   kbd_rp;
    size_t   kbd_count;
    size_t   kbd_capacity;
    uint8_t  host_down[512];
    uint8_t  host_code[512];
    uint8_t  soft_down[128];
    uint8_t  soft_code[128];
    uint8_t  kbd_code_users[128];
    uint32_t kbd_generation;
    uint16_t kbd_repeat_scan; /* 0xffff: no key repeats; 0x8000|code: soft key */
    uint16_t kbd_repeat_ticks;
    uint32_t kbd_repeat_wait_us; /* host-time wait while fast forwarding */
    uint32_t kbd_repeat_host_ms;
    uint8_t  host_keyboard_layout;
    uint8_t  kbd_cmd;  /* 486 boards: command awaiting its parameter, or 0 */
    uint8_t  kbd_leds; /* 486 boards: LED byte set by command 9Dh (bits 3-0) */
    uint8_t  kbd_ext_mode; /* 486 boards: mode byte set by command 95h */
    uint16_t kbd_repeat_delay_ms; /* typematic initial delay (ms) */
    uint16_t kbd_repeat_rate_ms;  /* typematic repeat period (ms) */
    double   artic_ratio; /* ARTIC counts per CPU clock */
} pc98_mb_t;

/* Translate the normalized 86Box host scan index (Set-1 position for
 * ordinary keys) to a PC-98 keyboard scan value. */
static uint8_t
pc98_translate_scan(uint16_t scan)
{
    if (scan >= 0x02 && scan <= 0x0c)
        return (uint8_t) (scan - 1); /* 1..- */
    if (scan >= 0x10 && scan <= 0x19)
        return scan; /* Q..P */
    if (scan >= 0x1e && scan <= 0x26)
        return (uint8_t) (scan - 1); /* A..L */
    if (scan >= 0x2c && scan <= 0x35)
        return (uint8_t) (scan - 3); /* Z../ */
    if (scan >= 0x3b && scan <= 0x44)
        return (uint8_t) (0x62 + scan - 0x3b); /* F1..F10 */

    switch (scan) {
        case 0x02a: /* left Shift */
            return 0x70;
        case 0x036: /* right Shift: 70h unless the keyboard sends it apart */
            return 0x7d;
        case 0x01d: /* left Ctrl */
        case 0x11d: /* right Ctrl */
            return 0x74;
        case 0x038: /* left Alt / PC-98 GRPH */
        case 0x138: /* right Alt / PC-98 GRPH */
            return 0x73;
        case 0x03a: /* Caps Lock */
            return 0x71;
        case 0x045: /* PC-98 VF3 */
            return 0x54;
        case 0x046: /* PC-98 VF4 */
            return 0x55;
        case 0x01:
            return 0x00; /* ESC */
        case 0x0d:
            return 0x0c; /* ^ / = position */
        case 0x0e:
            return 0x0e; /* backspace */
        case 0x0f:
            return 0x0f; /* tab */
        case 0x1a:
            return 0x1a; /* [ */
        case 0x1b:
            return 0x1b; /* ] */
        case 0x1c:
            return 0x1c; /* return */
        case 0x27:
            return 0x26; /* ; */
        case 0x28:
            return 0x27; /* : / quote position */
        case 0x29:
            return 0x0d; /* yen/backslash-ish position */
        case 0x2b:
            return 0x28;
        case 0x37:
            return 0x45; /* keypad * */
        case 0x39:
            return 0x34; /* space */
        case 0x47:
            return 0x42; /* keypad 7 */
        case 0x48:
            return 0x43; /* keypad 8 */
        case 0x49:
            return 0x44; /* keypad 9 */
        case 0x4a:
            return 0x40; /* keypad - */
        case 0x4b:
            return 0x46; /* keypad 4 */
        case 0x4c:
            return 0x47; /* keypad 5 */
        case 0x4d:
            return 0x48; /* keypad 6 */
        case 0x4e:
            return 0x49; /* keypad + */
        case 0x4f:
            return 0x4a; /* keypad 1 */
        case 0x50:
            return 0x4b; /* keypad 2 */
        case 0x51:
            return 0x4c; /* keypad 3 */
        case 0x52:
            return 0x4e; /* keypad 0 */
        case 0x53:
            return 0x50; /* keypad . */
        case 0x56:
            return 0x33; /* PC-98 RO key position */
        case 0x59:
            return 0x4d; /* keypad = */
        case 0x70:
            return 0x72; /* JIS Katakana/Hiragana / PC-98 KANA */
        case 0x73:
            return 0x33; /* JIS Ro ("\ _") / PC-98 RO */
        case 0x79:
            return 0x35; /* JIS Henkan / PC-98 XFER */
        case 0x7b:
            return 0x51; /* JIS Muhenkan / PC-98 NFER */
        case 0x7d:
            return 0x0d; /* JIS Yen / PC-98 yen */
        case 0x7e:
            return 0x4f; /* keypad , */
        case 0x57:
            return 0x52; /* F11 / VF1 */
        case 0x58:
            return 0x53; /* F12 / VF2 */
        case 0x5d:
            return 0x56; /* F13 / VF5 */
        case 0x15b:
            return 0x77; /* left Windows (PC-9801-119 mode 3) */
        case 0x15c:
            return 0x78; /* right Windows (PC-9801-119 mode 3) */
        case 0x15d:
            return 0x79; /* Application (PC-9801-119 mode 3) */
        case 0x11c:
            return 0x1c; /* keypad Enter shares main Enter */
        case 0x135:
            return 0x41; /* keypad / */
        case 0x100:
            return 0x60; /* Pause / STOP via E1 1D */
        case 0x137:
            return 0x61; /* Print Screen / COPY */
        case 0x145:
            return 0x60; /* Pause / STOP */
        case 0x147:
            return 0x3e; /* Home / HOME CLR */
        case 0x148:
            return 0x3a; /* Up */
        case 0x149:
            return 0x37; /* Page Up / ROLL DOWN */
        case 0x14b:
            return 0x3b; /* Left */
        case 0x14d:
            return 0x3c; /* Right */
        case 0x14f:
            return 0x3f; /* End / HELP */
        case 0x150:
            return 0x3d; /* Down */
        case 0x151:
            return 0x36; /* Page Down / ROLL UP */
        case 0x152:
            return 0x38; /* Insert */
        case 0x153:
            return 0x39; /* Delete */
        default:
            return 0xff;
    }
}

/* Optional host-side US ANSI symbol adaptation. The guest still receives
 * PC-98 make/break codes, and must use its Japanese alphanumeric keymap.
 * A nonnegative shift value overrides Shift for this make only. Plamo's
 * built-in Linux keymap exchanges the standard PC-98 ` and ~ positions. */
static uint8_t
pc98_translate_us_scan(uint16_t scan, int shifted, int layout, int *shift)
{
    static const struct {
        uint16_t scan;
        uint8_t  code[2];
        uint8_t  shift[2];
    } symbols[] = {
        { 0x03, { 0x02, 0x1a }, { 0, 0 } }, /* 2 @ */
        { 0x07, { 0x06, 0x0c }, { 0, 0 } }, /* 6 ^ */
        { 0x08, { 0x07, 0x06 }, { 0, 1 } }, /* 7 & */
        { 0x09, { 0x08, 0x27 }, { 0, 1 } }, /* 8 * */
        { 0x0a, { 0x09, 0x08 }, { 0, 1 } }, /* 9 ( */
        { 0x0b, { 0x0a, 0x09 }, { 0, 1 } }, /* 0 ) */
        { 0x0c, { 0x0b, 0x33 }, { 0, 1 } }, /* - _ */
        { 0x0d, { 0x0b, 0x26 }, { 1, 1 } }, /* = + */
        { 0x1a, { 0x1b, 0x1b }, { 0, 1 } }, /* [ { */
        { 0x1b, { 0x28, 0x28 }, { 0, 1 } }, /* ] } */
        { 0x27, { 0x26, 0x27 }, { 0, 0 } }, /* ; : */
        { 0x28, { 0x07, 0x02 }, { 1, 1 } }, /* ' " */
        { 0x2b, { 0x0d, 0x0d }, { 0, 1 } }, /* backslash | */
        { 0x39, { 0x34, 0x34 }, { 0, 0 } }  /* space */
    };

    if (scan == 0x29) {
        *shift = 1;
        if (layout == PC98_HOST_KEYS_US_PLAMO)
            return shifted ? 0x0c : 0x1a;
        return shifted ? 0x1a : 0x0c;
    }
    for (size_t i = 0; i < sizeof(symbols) / sizeof(symbols[0]); i++) {
        if (symbols[i].scan == scan) {
            *shift = symbols[i].shift[shifted];
            return symbols[i].code[shifted];
        }
    }
    return pc98_translate_scan(scan);
}

/* Called with kbd_lock held. */
static void
pc98_kbd_queue(pc98_mb_t *d, uint8_t value)
{
    if (d->kbd_count == d->kbd_capacity) {
        size_t   capacity = d->kbd_capacity ? d->kbd_capacity * 2 : PC98_KBD_FIFO_INITIAL;
        uint8_t *fifo;

        if (capacity <= d->kbd_capacity) {
            fatal("PC-98 keyboard FIFO capacity overflow\n");
            return;
        }

        fifo = (uint8_t *) malloc(capacity);
        if (!fifo) {
            fatal("PC-98 keyboard FIFO allocation failed\n");
            return;
        }

        for (size_t i = 0; i < d->kbd_count; i++)
            fifo[i] = d->kbd_fifo[(d->kbd_rp + i) % d->kbd_capacity];
        free(d->kbd_fifo);
        d->kbd_fifo     = fifo;
        d->kbd_capacity = capacity;
        d->kbd_rp       = 0;
    }

    d->kbd_fifo[(d->kbd_rp + d->kbd_count) % d->kbd_capacity] = value;
    d->kbd_count++;
}

/* Set by the UI for the next hard reset only: the machine powers on with HELP
 * held down, as on the real boards, whose setup menu (and with it the
 * software DIP switches) is reached only by holding HELP at power-on.
 * Holding a host key through a hard reset does not work: the reset
 * confirmation and the focus changes release every host key, and the ITF
 * looks for HELP only within a few milliseconds of its keyboard reset. */
static volatile int pc98_help_at_reset;

#define PC98_HELP_CODE    0x3fu
#define PC98_HELP_HOLD_MS 3000u

void
machine_pc98_hard_reset_setup(void)
{
    pc98_help_at_reset = 1;
    pc_reset_hard();
}

/* Called with kbd_lock held. Always restore the physical host Shift state
 * before the next event, including when another ordinary key is held. */
static void
pc98_kbd_make(pc98_mb_t *d, uint8_t code, int shift)
{
    int change_shift = shift >= 0 && shift != !!d->kbd_code_users[0x70];

    if (change_shift)
        pc98_kbd_queue(d, shift ? 0x70 : 0xf0);
    pc98_kbd_queue(d, code);
    if (change_shift)
        pc98_kbd_queue(d, shift ? 0xf0 : 0x70);
}

static void
pc98_help_hold_tick(void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    thread_wait_mutex(d->kbd_lock);
    if (d->help_held) {
        d->help_held = 0;
        if (--d->kbd_code_users[PC98_HELP_CODE] == 0)
            pc98_kbd_queue(d, PC98_HELP_CODE | 0x80u);
    }
    thread_release_mutex(d->kbd_lock);
}

/* Keyboard reset: the keyboard drops its pending bytes, then rescans its
 * matrix and reports every key still down as a fresh make, shift keys first.
 * The ITF depends on that: it resets the keyboard with a BREAK and gives the
 * first byte only a few milliseconds to arrive, so HELP, the clock-select
 * keys and the other power-on keys work only when held through the reset. */
static void
pc98_kbd_clear(pc98_mb_t *d)
{
    thread_wait_mutex(d->kbd_lock);
    /* A make can already be in the 8251 while its break is still queued
     * behind it (IRQ1 masked). Discard that unread byte with the FIFO so
     * the rescan below starts with a clean receiver and IRQ line. */
    if (d->usart_kbd && (i8251_get_status(d->usart_kbd) & I8251_ST_RXRDY))
        (void) i8251_read_ctl(d->usart_kbd, 0);

    d->kbd_rp = d->kbd_count = 0;
    d->kbd_cmd               = 0;
    d->kbd_ext_mode          = 0;
    d->kbd_repeat_delay_ms   = 500;
    d->kbd_repeat_rate_ms    = 60;
    for (uint8_t i = 0; i < 0x80; i++) {
        uint8_t code = (i + 0x70) & 0x7f;

        /* Mode is back to 0: no Windows, Application or separate right Shift. */
        if ((code < 0x75) && d->kbd_code_users[code])
            pc98_kbd_queue(d, code);
    }
    if ((d->kbd_repeat_scan != 0xffff)
        && ((keyboard_repeat_mode == KEYBOARD_REPEAT_EMULATED) || (d->kbd_repeat_scan & PC98_KBD_REPEAT_SOFT))) {
        d->kbd_repeat_ticks   = PC98_KBD_TICKS(d->kbd_repeat_delay_ms);
        d->kbd_repeat_wait_us = (uint32_t) d->kbd_repeat_delay_ms * 1000u;
        keyboard_repeat_host_start(&d->kbd_repeat_host_ms);
    } else
        d->kbd_repeat_ticks = 0;
    thread_release_mutex(d->kbd_lock);
}

/* The PC-9801-119 keyboard sends right Shift (7Dh) apart from left Shift and
 * the Windows and Application keys (77h-79h) only after the host selects
 * mode 3 with command 95h, as NP2kai's keystat.c and MAME's pc98_kbd.cpp do;
 * until then right Shift is sent as Shift (70h) and the others not at all.
 * Only the 486 boards answer 95h, so the earlier models never send them.
 * The host US-layout adaptation tracks Shift as 70h alone, so right Shift
 * stays 70h there. Returns the code to send, or FFh for none. */
static uint8_t
pc98_kbd_model_code_ex(const pc98_mb_t *d, uint8_t code, int allow_rshift)
{
    const int ext = PC98_MODEL_IS_486(d->model) && (d->kbd_ext_mode == 3);

    if (code == 0x7d)
        return (ext && allow_rshift) ? 0x7d : 0x70;
    if ((code >= 0x75) && (code != 0xff) && !ext)
        return 0xff;
    return code;
}

static uint8_t
pc98_kbd_model_code(const pc98_mb_t *d, uint8_t code)
{
    return pc98_kbd_model_code_ex(d, code, d->host_keyboard_layout == PC98_HOST_KEYS_NATIVE);
}

static int
pc98_kbd_can_repeat(uint8_t code)
{
    return code < 0x70 && code != 0x60 && code != 0x61; /* STOP and COPY are actions. */
}

/* A host symbol may change its translated key when Shift changes. Retire the
 * old mapping before making the new one, respecting aliases still held. */
static void
pc98_kbd_repeat(pc98_mb_t *d)
{
    uint16_t scan = d->kbd_repeat_scan;

    if (scan & PC98_KBD_REPEAT_SOFT) {
        uint8_t code = d->soft_code[scan & 0x7fu];

        if ((code != 0xff) && pc98_kbd_can_repeat(code)) {
            pc98_kbd_queue(d, (uint8_t) (code | 0x80u));
            pc98_kbd_queue(d, code);
        } else {
            d->kbd_repeat_ticks = 0;
        }
        return;
    }

    uint8_t code  = d->host_code[scan];
    uint8_t next  = code;
    int     shift = -1;

    if (d->host_keyboard_layout != PC98_HOST_KEYS_NATIVE)
        next = pc98_translate_us_scan(scan, !!d->kbd_code_users[0x70],
                                      d->host_keyboard_layout, &shift);
    if (next != code) {
        if (--d->kbd_code_users[code] == 0)
            pc98_kbd_queue(d, (uint8_t) (code | 0x80));
        d->host_code[scan] = next;
        if (next != 0xff && d->kbd_code_users[next]++ == 0)
            pc98_kbd_make(d, next, shift);
        if (!pc98_kbd_can_repeat(next))
            d->kbd_repeat_ticks = 0;
        return;
    }

    /* NEC's keyboard sends a break and a make for each repeat. The VX BIOS
     * toggles its held-key bit for every byte, so another make alone clears it. */
    pc98_kbd_queue(d, (uint8_t) (code | 0x80));
    pc98_kbd_make(d, code, shift);
}

static void
pc98_kbd_tick(void *priv)
{
    int                can_receive;
    pc98_mb_t         *d  = (pc98_mb_t *) priv;
    serial_endpoint_t *ep = i8251_endpoint(d->usart_kbd);

    /* Only the emulation thread advances the USART and raises IRQ1. The
     * host side only changes key state and queues transitions under the lock. */
    timer_advance_u64(&d->kbd_timer, (uint64_t) (PC98_KBD_BYTE_US * TIMER_USEC));
    thread_wait_mutex(d->kbd_lock);
    can_receive = serial_endpoint_can_receive(ep);
    if (d->kbd_repeat_ticks && --d->kbd_repeat_ticks == 0) {
        if ((keyboard_repeat_mode != KEYBOARD_REPEAT_EMULATED) && !(d->kbd_repeat_scan & PC98_KBD_REPEAT_SOFT)) {
            /* The user switched to the host's repeat while a key was held. */
        } else if (!keyboard_repeat_host_due(&d->kbd_repeat_host_ms, d->kbd_repeat_wait_us)) {
            /* Fast forward: wait for host time too, a byte time at a time. */
            d->kbd_repeat_ticks = 1;
        } else {
            d->kbd_repeat_ticks   = PC98_KBD_TICKS(d->kbd_repeat_rate_ms);
            d->kbd_repeat_wait_us = (uint32_t) d->kbd_repeat_rate_ms * 1000u;
            /* Physical transitions take precedence if the guest falls behind. */
            if (can_receive && !d->kbd_count)
                pc98_kbd_repeat(d);
        }
    }
    if (can_receive && d->kbd_count) {
        serial_endpoint_receive(ep, d->kbd_fifo[d->kbd_rp]);
        d->kbd_rp = (d->kbd_rp + 1) % d->kbd_capacity;
        if (--d->kbd_count == 0)
            d->kbd_rp = 0;
    }
    thread_release_mutex(d->kbd_lock);
}

/* Mirror the LED byte (bit 0 NUM, bit 2 CAPS, bit 3 KANA, as MAME's
 * pc98_kbd.cpp documents it) on the status bar's indicators. */
static void
pc98_kbd_update_leds(const pc98_mb_t *d)
{
    keyboard_update_states(!!(d->kbd_leds & 0x04u), d->kbd_leds & 0x01u, 0, !!(d->kbd_leds & 0x08u));
}

/* On real PC-98 keyboards, CAPS (0x71) and カナ/かな (0x72) are mechanical
 * locking switches whose LEDs follow the switch state directly in hardware
 * (in addition to 9Dh host overrides on 486+ boards). */
static void
pc98_kbd_sync_lock_led(pc98_mb_t *d, uint8_t code, int on)
{
    uint8_t bit = 0;

    if (code == 0x71u)
        bit = 0x04u;
    else if (code == 0x72u)
        bit = 0x08u;
    else
        return;

    const uint8_t next = on ? (uint8_t) (d->kbd_leds | bit) : (uint8_t) (d->kbd_leds & ~bit);
    if (next != d->kbd_leds) {
        d->kbd_leds = next;
        pc98_kbd_update_leds(d);
    }
}

static void
pc98_keyboard_host(uint16_t scan, int down, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    uint8_t    code;
    int        shift = -1;

    if (scan >= 512)
        return;
    down = !!down;
    thread_wait_mutex(d->kbd_lock);
    /* Host auto-repeat is independent of the emulated keyboard clock: it is
       ignored, unless the user chose the host's key repeat. */
    if (down == d->host_down[scan]) {
        if (down && (keyboard_repeat_mode == KEYBOARD_REPEAT_HOST) && (d->kbd_repeat_scan == scan) &&
            (d->host_code[scan] != 0xff) && pc98_kbd_can_repeat(d->host_code[scan]) && !d->kbd_count)
            pc98_kbd_repeat(d);
        thread_release_mutex(d->kbd_lock);
        return;
    }
    d->host_down[scan] = down;
    code = d->host_code[scan];
    if (!down) {
        if (code != 0xff && --d->kbd_code_users[code] == 0) {
            pc98_kbd_queue(d, (uint8_t) (code | 0x80));
            pc98_kbd_sync_lock_led(d, code, 0);
        }
        d->host_code[scan] = 0xff;
        if (d->kbd_repeat_scan == scan) {
            d->kbd_repeat_scan  = 0xffff;
            d->kbd_repeat_ticks = 0;
        }
    } else {
        code = d->host_keyboard_layout == PC98_HOST_KEYS_NATIVE ? pc98_translate_scan(scan) :
               pc98_translate_us_scan(scan, !!d->kbd_code_users[0x70], d->host_keyboard_layout, &shift);
        code               = pc98_kbd_model_code(d, code);
        d->host_code[scan] = code;
        if (code != 0xff && d->kbd_code_users[code]++ == 0) {
            pc98_kbd_make(d, code, shift);
            pc98_kbd_sync_lock_led(d, code, 1);
            if (pc98_kbd_can_repeat(code)) {
                d->kbd_repeat_scan    = scan;
                d->kbd_repeat_ticks   = (keyboard_repeat_mode == KEYBOARD_REPEAT_EMULATED) ? PC98_KBD_TICKS(d->kbd_repeat_delay_ms) : 0;
                d->kbd_repeat_wait_us = (uint32_t) d->kbd_repeat_delay_ms * 1000u;
                keyboard_repeat_host_start(&d->kbd_repeat_host_ms);
            }
        }
    }
    thread_release_mutex(d->kbd_lock);
}

static atomic_flag pc98_soft_lock      = ATOMIC_FLAG_INIT;
static pc98_mb_t  *pc98_active_mb      = NULL;
static uint32_t    pc98_kbd_generation = 0;

static void
pc98_soft_acquire(void)
{
    while (atomic_flag_test_and_set_explicit(&pc98_soft_lock, memory_order_acquire))
        ;
}

static void
pc98_soft_release(void)
{
    atomic_flag_clear_explicit(&pc98_soft_lock, memory_order_release);
}

static void
pc98_kbd_soft_key_board(pc98_mb_t *d, uint8_t code, int down)
{
    if (code >= 128u)
        return;
    down = !!down;
    thread_wait_mutex(d->kbd_lock);
    if (down == d->soft_down[code]) {
        thread_release_mutex(d->kbd_lock);
        return;
    }
    d->soft_down[code] = (uint8_t) down;
    if (!down) {
        uint8_t mapped = d->soft_code[code];

        d->soft_code[code] = 0xff;
        if ((mapped != 0xff) && (--d->kbd_code_users[mapped] == 0)) {
            pc98_kbd_queue(d, (uint8_t) (mapped | 0x80u));
            pc98_kbd_sync_lock_led(d, mapped, 0);
        }
        if (d->kbd_repeat_scan == (uint16_t) (PC98_KBD_REPEAT_SOFT | code)) {
            d->kbd_repeat_scan  = 0xffff;
            d->kbd_repeat_ticks = 0;
        }
    } else {
        uint8_t mapped = pc98_kbd_model_code_ex(d, code, 1);

        d->soft_code[code] = mapped;
        if ((mapped != 0xff) && (d->kbd_code_users[mapped]++ == 0)) {
            pc98_kbd_queue(d, mapped);
            pc98_kbd_sync_lock_led(d, mapped, 1);
            if (pc98_kbd_can_repeat(mapped)) {
                d->kbd_repeat_scan    = (uint16_t) (PC98_KBD_REPEAT_SOFT | code);
                d->kbd_repeat_ticks   = PC98_KBD_TICKS(d->kbd_repeat_delay_ms);
                d->kbd_repeat_wait_us = (uint32_t) d->kbd_repeat_delay_ms * 1000u;
                keyboard_repeat_host_start(&d->kbd_repeat_host_ms);
            }
        }
    }
    thread_release_mutex(d->kbd_lock);
}

static void
pc98_kbd_soft_release_all_board(pc98_mb_t *d)
{
    thread_wait_mutex(d->kbd_lock);
    for (uint8_t code = 0; code < 128u; code++) {
        if (!d->soft_down[code])
            continue;
        uint8_t mapped     = d->soft_code[code];
        d->soft_down[code] = 0;
        d->soft_code[code] = 0xff;
        if ((mapped != 0xff) && (--d->kbd_code_users[mapped] == 0)) {
            pc98_kbd_queue(d, (uint8_t) (mapped | 0x80u));
            pc98_kbd_sync_lock_led(d, mapped, 0);
        }
        if (d->kbd_repeat_scan == (uint16_t) (PC98_KBD_REPEAT_SOFT | code)) {
            d->kbd_repeat_scan  = 0xffff;
            d->kbd_repeat_ticks = 0;
        }
    }
    thread_release_mutex(d->kbd_lock);
}

static void
pc98_kbd_get_state_board(pc98_mb_t *d, pc98_kbd_state_t *out)
{
    uint8_t soft_users[128] = { 0 };

    memset(out, 0, sizeof(*out));
    thread_wait_mutex(d->kbd_lock);
    out->active     = 1;
    out->is_486     = PC98_MODEL_IS_486(d->model) ? 1u : 0u;
    out->is_119     = (d->model == PC98_MODEL_BX4) ? 1u : 0u;
    out->leds       = d->kbd_leds;
    out->ext_mode   = d->kbd_ext_mode;
    out->generation = d->kbd_generation;
    for (unsigned i = 0; i < 128u; i++) {
        if (d->soft_down[i] && (d->soft_code[i] < 128u))
            soft_users[d->soft_code[i]]++;
    }
    for (unsigned i = 0; i < 128u; i++) {
        out->down[i]      = d->kbd_code_users[i] ? 1u : 0u;
        out->host_down[i] = (d->kbd_code_users[i] > soft_users[i]) ? 1u : 0u;
    }
    thread_release_mutex(d->kbd_lock);
}

void
pc98_kbd_soft_key(uint8_t code, int down)
{
    pc98_soft_acquire();
    if (pc98_active_mb != NULL)
        pc98_kbd_soft_key_board(pc98_active_mb, code, down);
    pc98_soft_release();
}

void
pc98_kbd_soft_release_all(void)
{
    pc98_soft_acquire();
    if (pc98_active_mb != NULL)
        pc98_kbd_soft_release_all_board(pc98_active_mb);
    pc98_soft_release();
}

int
pc98_kbd_get_state(pc98_kbd_state_t *out)
{
    if (out == NULL)
        return 0;
    pc98_soft_acquire();
    if (pc98_active_mb != NULL) {
        pc98_kbd_get_state_board(pc98_active_mb, out);
        pc98_soft_release();
        return 1;
    }
    pc98_soft_release();
    memset(out, 0, sizeof(*out));
    return 0;
}

/* The keyboards of the 486 boards take host commands, each answered with
 * ACK (FAh) or NAK (FCh) through the same FIFO as the key codes, as NP2kai's
 * keystat.c and MAME's pc98_kbd.cpp model them:
 *
 *   95h  extended key mode (PC-9801-98/119); ACK, then parameter byte, ACK;
 *        03h enables 7Dh and 77h-79h (see pc98_kbd_model_code)
 *   96h  mode identification (PC-9801-98); ACK, A0h, 85h (normal mode)
 *   9Ch  typematic setting; ACK, then parameter byte, ACK (delay + rate)
 *   9Dh  LEDs; ACK, then 60h (read: ACK, 70h | LEDs) or 7xh (set: ACK)
 *   9Fh  keyboard ID: ACK, A0h, 80h
 *   other 9xh and anything else: NAK */
static void
pc98_kbd_command(pc98_mb_t *d, uint8_t data)
{
    thread_wait_mutex(d->kbd_lock);
    if (d->kbd_cmd) {
        const uint8_t cmd = d->kbd_cmd;

        d->kbd_cmd = 0;
        if (cmd == 0x9c) {
            static const uint16_t delays[4] = { 250, 500, 500, 1000 };
            const uint8_t         rate_code = data & 0x1fu;

            d->kbd_repeat_delay_ms = delays[(data >> 5) & 3u];
            d->kbd_repeat_rate_ms  = (uint16_t) ((rate_code ? rate_code : 1u) * 20u);
            pc98_kbd_queue(d, 0xfa);
        } else if (cmd == 0x95) {
            d->kbd_ext_mode = data;
            pc98_kbd_queue(d, 0xfa);
        } else if (data == 0x60) {
            pc98_kbd_queue(d, 0xfa);
            pc98_kbd_queue(d, (uint8_t) (0x70u | d->kbd_leds));
        } else if ((data & 0xf0u) == 0x70u) {
            d->kbd_leds = data & 0x0fu;
            pc98_kbd_update_leds(d);
            pc98_kbd_queue(d, 0xfa);
        }
    } else {
        switch (data) {
            case 0x95:
            case 0x9c:
            case 0x9d:
                d->kbd_cmd = data;
                pc98_kbd_queue(d, 0xfa);
                break;
            case 0x96:
                pc98_kbd_queue(d, 0xfa);
                pc98_kbd_queue(d, 0xa0);
                pc98_kbd_queue(d, 0x85);
                break;
            case 0x9f:
                pc98_kbd_queue(d, 0xfa);
                pc98_kbd_queue(d, 0xa0);
                pc98_kbd_queue(d, 0x80);
                break;
            default:
                pc98_kbd_queue(d, 0xfc);
                break;
        }
    }
    thread_release_mutex(d->kbd_lock);
}

static void
pc98_kbd_dev_write(struct serial_s *serial, void *priv, uint8_t data)
{
    (void) serial;
    pc98_mb_t *d = (pc98_mb_t *) priv;
    /* The standard pre-119 keyboard meaningfully requires reset only; later
     * 9xh command families are keyboard-model specific. */
    if (data == 0xff) {
        pc98_kbd_clear(d);
        return;
    }
    if (PC98_MODEL_IS_486(d->model))
        pc98_kbd_command(d, data);
}

/* A UART BREAK from the guest resets the keyboard. */
static void
pc98_kbd_control(void *priv, uint32_t flags)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    if (flags & CHAR_COM_BREAK)
        pc98_kbd_clear(d);
}

static void
pc98_kbd_rxrdy(void *opaque, int level)
{
    (void) opaque;
    if (level)
        picint(1u << 1);
    else
        picintc(1u << 1);
}

static uint8_t
pc98_rs_modem_bits_active(const pc98_mb_t *d)
{
    uint8_t bits = 0;

    if (!d->rs_enabled || (d->usart_rs == NULL))
        return 0;

    const uint32_t lines = i8251_get_modem_status(d->usart_rs);
    if (lines & CHAR_COM_DCD)
        bits |= 0x80u;
    if (lines & CHAR_COM_RI)
        bits |= 0x40u;
    if (lines & CHAR_COM_DSR)
        bits |= 0x20u;
    if (lines & CHAR_COM_CTS)
        bits |= 0x10u;
    return bits;
}

static void
pc98_rs_poll_modem(pc98_mb_t *d)
{
    const uint8_t cur     = pc98_rs_modem_bits_active(d);
    const uint8_t changed = (uint8_t) (cur ^ d->rs_msr_prev);

    if (changed) {
        d->rs_msr_prev = cur;
        d->rs_msr_delta |= (uint8_t) (changed >> 4);
        if (d->rs_ext_irq_ctrl & 0x80u) {
            if (((changed & 0x80u) && (d->rs_ext_irq_ctrl & 0x20u)) ||
                ((changed & 0x20u) && (d->rs_ext_irq_ctrl & 0x10u)) ||
                ((changed & 0x10u) && (d->rs_ext_irq_ctrl & 0x08u)))
                d->rs_sig_irq_latched = 1;
        }
    }
}

static int
pc98_rs_active(const pc98_mb_t *d)
{
    if (!d->rs_enabled || (d->usart_rs == NULL))
        return 0;
    if ((d->model == PC98_MODEL_BX4) && (!(d->mbcfg_regs[0x81] & 1u) || (d->rs_ext_ctrl & 1u)))
        return 0;
    return 1;
}

static void
pc98_rs_recalc_irq(pc98_mb_t *d)
{
    uint8_t pending = 0;

    if (!pc98_rs_active(d)) {
        d->rs_irq_pending = 0;
        picintc(1u << 4);
        return;
    }
    pc98_rs_poll_modem(d);

    if (d->rs_ext_irq_ctrl & 0x80u) {
        pending = d->rs_sig_irq_latched;
    } else {
        const uint8_t status = i8251_get_status(d->usart_rs);
        if ((d->rs_irq_mask & 1) && (status & I8251_ST_RXRDY))
            pending = 1;
        if ((d->rs_irq_mask & 2) && (status & I8251_ST_TXRDY))
            pending = 1;
        if ((d->rs_irq_mask & 4) && (status & I8251_ST_TXEMPTY))
            pending = 1;
    }
    d->rs_irq_pending = pending;
    if (pending)
        picint(1u << 4);
    else
        picintc(1u << 4);
}

static void
pc98_rs_line(void *opaque, int level)
{
    (void) level;
    pc98_rs_recalc_irq((pc98_mb_t *) opaque);
}

/* The RS-232C baud generator is PIT channel 2: its load count sets the
 * TxC/RxC rate, which the 8251 divides further by its mode-word factor.
 * The PIT load hook carries no priv, so the machine instance is parked here
 * (cleared on close) - the same file-local context pattern as ppi_ctx_*. */
static pc98_mb_t *pc98_baud_mb;

/* MOD (port 42h bit 5) and BDA 0501h bit 7 select the system clock family.
 * The 8 MHz position clocks the 8253 at X1/16 = 1.9968 MHz and the 10 MHz
 * position at X1/13 = 2.4576 MHz.  Only the 286/V30 stock speeds select
 * a family; anything else keeps the 8 MHz default. */
static uint32_t
pc98_pit_clock(void)
{
    uint32_t rspeed = (cpu_s && (cpu_s->cpu_type <= CPU_286)) ? cpu_s->rspeed : 0u;

    switch (rspeed) {
        case 10000000:
            return PC98_PIT_CLOCK_10M;
        case 8000000:
        default:
            return PC98_PIT_CLOCK_8M;
    }
}

static uint32_t pc98_pit_timer_clock(const pc98_mb_t *d);

static void
pc98_rs_update_clock(pc98_mb_t *d)
{
    if (!d || !d->usart_rs)
        return;

    if ((d->rs_vfast & 0x80u) && (d->rs_vfast & 0x0fu)) {
        i8251_set_clock(d->usart_rs, (115200.0 / (double) (d->rs_vfast & 0x0fu)) * 16.0);
        return;
    }

    if (d->rs_pit_count > 0) {
        double hz = (double) pc98_pit_timer_clock(d) / (double) d->rs_pit_count;
        if (d->rs_ext_ctrl & 0x40u)
            hz *= 4.0;
        i8251_set_clock(d->usart_rs, hz);
    }
}

static void
pc98_rs_baud_load(uint8_t new_m, int new_count)
{
    (void) new_m;
    if (pc98_baud_mb != NULL) {
        pc98_baud_mb->rs_pit_count = new_count;
        pc98_rs_update_clock(pc98_baud_mb);
    }
}

/* The uPD4990A counts the day of the week on its own; derive it from the
 * date, as the guest would have set it. */
static int
pc98_rtc_weekday(int year, int mon, int mday)
{
    static const int t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };

    if (mon < 3)
        year--;
    return (year + year / 4 - year / 100 + year / 400 + t[mon - 1] + mday) % 7;
}

/* uPD4990A time bytes: seconds, minutes, hours, day (BCD), month in the high
 * nibble with the day of the week (0-6) in the low one, two-digit year. */
static void
pc98_rtc_encode(uint8_t *bytes, const struct tm *tm)
{
    const int year = tm->tm_year + 1900;

    bytes[0] = RTC_BCD(tm->tm_sec);
    bytes[1] = RTC_BCD(tm->tm_min);
    bytes[2] = RTC_BCD(tm->tm_hour);
    bytes[3] = RTC_BCD(tm->tm_mday);
    bytes[4] = (uint8_t) (((tm->tm_mon + 1) << 4) | pc98_rtc_weekday(year, tm->tm_mon + 1, tm->tm_mday));
    bytes[5] = RTC_BCD(year % 100);
}

static int
pc98_rtc_decode(const uint8_t *bytes, struct tm *tm)
{
    const int yy   = RTC_DCB(bytes[5]);
    const int mon  = (bytes[4] >> 4) & 0x0f;
    const int mday = RTC_DCB(bytes[3]);
    const int hour = RTC_DCB(bytes[2]);
    const int min  = RTC_DCB(bytes[1]);
    const int sec  = RTC_DCB(bytes[0]);

    if ((mon < 1) || (mon > 12) || (mday < 1) || (mday > 31) || (hour > 23) || (min > 59) || (sec > 59))
        return 0;

    memset(tm, 0, sizeof(*tm));
    tm->tm_year = ((yy < 70) ? 2000 : 1900) + yy - 1900;
    tm->tm_mon  = mon - 1;
    tm->tm_mday = mday;
    tm->tm_hour = hour;
    tm->tm_min  = min;
    tm->tm_sec  = sec;
    tm->tm_wday = pc98_rtc_weekday(tm->tm_year + 1900, mon, mday);
    return 1;
}

static int
pc98_rtc_nvr_valid(const nvr_t *nvr)
{
    return !memcmp(&nvr->regs[PC98_RTC_NVR_MAGIC], "4990", 4);
}

/* Keep the saved copy current, so the file holds the time at exit. */
static void
pc98_rtc_nvr_store(nvr_t *nvr)
{
    struct tm tm;

    nvr_time_get(&tm);
    pc98_rtc_encode(nvr->regs, &tm);
    memcpy(&nvr->regs[PC98_RTC_NVR_MAGIC], "4990", 4);
}

static void
pc98_rtc_nvr_reset(nvr_t *nvr)
{
    memset(nvr->regs, 0x00, nvr->size);
}

static void
pc98_rtc_nvr_start(nvr_t *nvr)
{
    struct tm tm;
    const int valid = pc98_rtc_nvr_valid(nvr) && pc98_rtc_decode(nvr->regs, &tm);

    if (time_sync & TIME_SYNC_ENABLED) {
        /* The core has already set its clock from the host. */
        if (time_keep_date && valid)
            nvr_time_set_date(&tm);
    } else if (valid)
        nvr_time_set(&tm);
    pc98_rtc_nvr_store(nvr);
}

static void
pc98_rtc_capture_time(pc98_rtc_t *r)
{
    struct tm tm;

    nvr_time_get(&tm);
    pc98_rtc_encode(r->shift, &tm);
}

static void
pc98_rtc_commit_time(pc98_rtc_t *r, nvr_t *nvr)
{
    struct tm tm;

    if (!pc98_rtc_decode(r->shift, &tm))
        return;

    nvr_time_set(&tm);
    pc98_rtc_nvr_store(nvr);
    nvr_dosave = 1;
}

static void
pc98_rtc_reset(pc98_rtc_t *r)
{
    /* Reset the serial interface, not the battery-backed clock. */
    memset(r, 0, sizeof(*r));
}

static int
pc98_rtc_serial_mode(const pc98_rtc_t *r)
{
    /* On the uPD4990A, C2:C0 == 111 selects serial-command mode. */
    return r->c_unlatched == 7;
}

static void
pc98_rtc_strobe(pc98_rtc_t *r, nvr_t *nvr)
{
    r->command = pc98_rtc_serial_mode(r) ? (r->shift[6] & 0x0f) : r->c_unlatched;

    switch (r->command) {
        case PC98_RTC_SHIFT:
            r->data_out = r->shift[0] & 1;
            break;
        case PC98_RTC_TIME_SET:
            pc98_rtc_commit_time(r, nvr);
            r->data_out = r->shift[0] & 1;
            break;
        case PC98_RTC_TIME_READ:
            pc98_rtc_capture_time(r);
            break;
        case 4: /* TP = 64 Hz */
            r->tp_period_ns = 15625000u;
            break;
        case 5: /* 256 Hz */
            r->tp_period_ns = 3906250u;
            break;
        case 6: /* 2048 Hz */
            r->tp_period_ns = 488281u;
            break;
        case 7: /* 4096 Hz */
            r->tp_period_ns = 244141u;
            break;
        case 8: /* 1 s */
            r->tp_period_ns = 1000000000u;
            break;
        case 9: /* 10 s */
            r->tp_period_ns = 10000000000ULL;
            break;
        case 10: /* 30 s */
            r->tp_period_ns = 30000000000ULL;
            break;
        case 11: /* 60 s */
            r->tp_period_ns = 60000000000ULL;
            break;
        default:
            break;
    }
}

static void
pc98_rtc_clock(pc98_rtc_t *r)
{
    int in = r->data_in;

    /* The 4990A has a 4-bit serial command register when C2:C0 == 111. */
    if (pc98_rtc_serial_mode(r)) {
        in = r->shift[6] & 1;
        r->shift[6] >>= 1;
        r->shift[6] |= (uint8_t) ((r->data_in & 1) << 3);
    }

    if (r->command == PC98_RTC_SHIFT) {
        for (unsigned i = 0; i < 6; i++) {
            r->shift[i] >>= 1;
            if (i == 5)
                r->shift[i] |= (uint8_t) ((in & 1) << 7);
            else
                r->shift[i] |= (uint8_t) ((r->shift[i + 1] & 1) << 7);
        }
        r->data_out = r->shift[0] & 1;
    }
}

static void
pc98_rtc_write(pc98_rtc_t *r, nvr_t *nvr, uint8_t v)
{
    uint8_t new_stb = (v >> 3) & 1;
    uint8_t new_clk = (v >> 4) & 1;

    r->c_unlatched = v & 7;

    /* Match the PC-98 wiring order used by the real board/MAME: command lines,
     * STB, CLK, then DATA IN.  Software normally establishes DATA IN before
     * raising CLK, so this preserves the hardware edge semantics. */
    if (!r->stb && new_stb)
        pc98_rtc_strobe(r, nvr);
    r->stb = new_stb;

    if (!r->clk && new_clk)
        pc98_rtc_clock(r);
    r->clk     = new_clk;
    r->data_in = (v >> 5) & 1;
}

static uint8_t
pc98_rtc_data_out(const pc98_rtc_t *r)
{
    /* HOLD and TIME READ expose the 1 Hz data pulse on uPD4990A.  Model the
     * square wave in emulated CPU time so turbo speed does not affect POST. */
    if ((r->command == PC98_RTC_HOLD || r->command == PC98_RTC_TIME_READ) && cpuclock > 0.0) {
        uint64_t half_seconds = (uint64_t) ((double) tsc * 2.0 / cpuclock);
        return (uint8_t) (half_seconds & 1u);
    }
    return r->data_out & 1u;
}

/* PPI callbacks are bound to a tiny context so one callback implementation can
 * describe system, printer and mouse PPIs without globals. */
typedef struct pc98_ppi_ctx_t {
    pc98_mb_t *mb;
    uint8_t    which;
} pc98_ppi_ctx_t;

static pc98_ppi_ctx_t ppi_ctx_sys, ppi_ctx_prn, ppi_ctx_mouse;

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
                return (uint8_t) (0x80u |
                                  ((pc98_pit_timer_clock(d) == PC98_PIT_CLOCK_8M) ? PC98_PRN_B_MOD : 0u) |
                                  ((cpu_s && (cpu_s->cpu_type < CPU_286)) ? PC98_PRN_B_ACPU : 0u) |
                                  (d->printer ? ((lpt_read_status(d->printer) & 0x80u) >> 5) : 0x04u) |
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
pc98_ppi_setup(i8255_t *ppi, pc98_ppi_ctx_t *ctx)
{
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
static void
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
static int pc98_mouse_poll(void *priv);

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

static int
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
    if (!PC98_MODEL_IS_486(d->model))
        return 13u;
    const unsigned vec = (d->mouse_irq_ctrl >> 1) & 0x0fu;

    return (vec < 7u) ? vec_to_irq[vec] : 13u;
}

static uint8_t
pc98_mouse_irq_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_mb_t *) priv)->mouse_irq_ctrl;
}

static void
pc98_mouse_irq_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    picintc(1u << pc98_mouse_irq_num(d));
    d->mouse_irq_ctrl = val & 0xdfu;
}

static void
pc98_mouse_tick(void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    pc98_mouse_poll(d);
    /* INT6 belongs to slave IR5. It is a periodic hardware clock, including
     * when no motion occurs: some games also use it for animation timing. */
    timer_advance_u64(&d->mouse_timer, pc98_mouse_period(d));
    if (!(d->mouse.control & 0x10) && (!PC98_MODEL_IS_486(d->model) || (d->mouse_irq_ctrl & 1u)))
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

static uint8_t
usart_rs_in(uint16_t port, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    if (!pc98_rs_active(d))
        return 0xff;
    return i8251_read_ctl(d->usart_rs, (port >> 1) & 1);
}
static void
usart_rs_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    if (!pc98_rs_active(d))
        return;
    i8251_write_ctl(d->usart_rs, (port >> 1) & 1, val);
    pc98_rs_recalc_irq(d);
}

static uint8_t
pc98_rs_ext_irq_in(uint16_t port, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    if (!pc98_rs_active(d))
        return 0xff;
    pc98_rs_poll_modem(d);
    const uint8_t cur = pc98_rs_modem_bits_active(d);
    return (uint8_t) ((d->rs_ext_irq_ctrl & 0xb8u) |
                      ((cur & 0x80u) ? 0x04u : 0u) |
                      ((cur & 0x20u) ? 0x02u : 0u) |
                      ((cur & 0x10u) ? 0x01u : 0u));
}

static void
pc98_rs_ext_irq_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    if (!pc98_rs_active(d))
        return;
    d->rs_ext_irq_ctrl    = val & 0xb8u;
    d->rs_sig_irq_latched = 0;
    pc98_rs_recalc_irq(d);
}

static uint8_t
pc98_rs_ext_ctrl_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_mb_t *) priv)->rs_ext_ctrl;
}

static void
pc98_rs_ext_ctrl_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    d->rs_ext_ctrl = val & 0x41u;
    pc98_rs_update_clock(d);
    pc98_rs_recalc_irq(d);
}

static uint8_t
pc98_rs_fifo_in(uint16_t port, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    if (!pc98_rs_active(d))
        return 0xff;

    switch (port) {
        case 0x0130:
            if (!(d->rs_fcr & 1u))
                return 0xff;
            {
                const uint8_t data = i8251_read_ctl(d->usart_rs, 0);
                pc98_rs_recalc_irq(d);
                return data;
            }
        case 0x0132:
            {
                const uint8_t st = i8251_get_status(d->usart_rs);
                return (uint8_t) (((st & I8251_ST_PE) ? 0x20u : 0u) |
                                  ((st & I8251_ST_OE) ? 0x10u : 0u) |
                                  ((st & I8251_ST_RXRDY) ? 0x04u : 0u) |
                                  ((st & I8251_ST_TXRDY) ? 0x02u : 0u) |
                                  ((st & I8251_ST_TXEMPTY) ? 0x01u : 0u));
            }
        case 0x0134:
            {
                pc98_rs_poll_modem(d);
                const uint8_t val = (uint8_t) (pc98_rs_modem_bits_active(d) | (d->rs_msr_delta & 0x0fu));
                d->rs_msr_delta   = 0;
                return val;
            }
        case 0x0136:
            {
                const uint8_t st = i8251_get_status(d->usart_rs);
                uint8_t       id = 0x01u;

                pc98_rs_poll_modem(d);
                d->rs_iir_toggle ^= 1u;
                if ((d->rs_irq_mask & 1u) && (st & I8251_ST_RXRDY))
                    id = 0x04u;
                else if ((d->rs_irq_mask & 2u) && (st & I8251_ST_TXRDY))
                    id = 0x02u;
                else if (d->rs_msr_delta & 0x0fu)
                    id = 0x00u;
                return (uint8_t) ((d->rs_iir_toggle ? 0x40u : 0x00u) | id);
            }
        case 0x0138:
            return d->rs_fcr;
        case 0x013a:
            return d->rs_vfast;
        default:
            return 0xff;
    }
}

static void
pc98_rs_fifo_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    if (!pc98_rs_active(d))
        return;

    switch (port) {
        case 0x0130:
            if (d->rs_fcr & 1u) {
                i8251_write_ctl(d->usart_rs, 0, val);
                pc98_rs_recalc_irq(d);
            }
            break;
        case 0x0138:
            d->rs_fcr = val & 0x01u;
            break;
        case 0x013a:
            d->rs_vfast = val & 0x8fu;
            pc98_rs_update_clock(d);
            break;
        default:
            break;
    }
}
static uint8_t
usart_kbd_in(uint16_t port, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    return i8251_read_ctl(d->usart_kbd, (port >> 1) & 1);
}
static void
usart_kbd_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    i8251_write_ctl(d->usart_kbd, (port >> 1) & 1, val);
}

static unsigned
pc98_pit_reg(uint16_t port)
{
    if (port >= 0x3fd9u && port <= 0x3fdfu)
        return (port - 0x3fd9u) >> 1;

    return (port - 0x71u) >> 1;
}
static uint8_t
pit_in(uint16_t port, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    return pit_devs[0].read((uint16_t) pc98_pit_reg(port), d->pit);
}
static void
pit_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    pit_devs[0].write((uint16_t) pc98_pit_reg(port), val, d->pit);
}
static void
pc98_pit_irq(int new_out, int old_out, void *priv)
{
    (void) priv;
    /* Reprogramming the PIT can report OUT high while it is already high.
     * Only a rising edge should request another IRQ0. */
    if (new_out && !old_out)
        picint(1u << 0);
    else if (!new_out)
        picintc(1u << 0);
}

static void
pc98_pit_speaker(int new_out, int old_out, void *priv)
{
    pit_t     *pit = (pit_t *) priv;
    pc98_mb_t *d   = (pc98_mb_t *) pit->dev_priv;
    (void) old_out;
    speaker_set_pc98_state(!(d->sys_port_c & PC98_SYS_C_BUZ), new_out);
}

static void
pc98_pitf_speaker(int new_out, int old_out, void *priv)
{
    pitf_t    *pit = (pitf_t *) priv;
    pc98_mb_t *d   = (pc98_mb_t *) pit->dev_priv;
    (void) old_out;
    speaker_set_pc98_state(!(d->sys_port_c & PC98_SYS_C_BUZ), new_out);
}

/* The PC-9821Ap2 and PC-9801BX4 clock the 8253 at 2.4576 MHz; the older
 * boards follow the 8/10 MHz system clock position. */
static uint32_t
pc98_pit_timer_clock(const pc98_mb_t *d)
{
    if ((d->model == PC98_MODEL_AP2) || (d->model == PC98_MODEL_BX4))
        return PC98_PIT_CLOCK_10M;

    return pc98_pit_clock();
}

/* PC-9801VX drives all three 8253 CLK inputs from the same source, with
 * the GATE inputs tied active: X1/16 = 1.9968 MHz in the 8 MHz position and
 * X1/13 = 2.4576 MHz in the 10 MHz one.  86Box's pit_set_clock() changes the
 * *global machine/CPU timing basis* and must not be used here.  Instead give
 * this PIT instance the CPU-cycles-per-PIT-half-clock constant. */
static void
pc98_pit_reclock(pc98_mb_t *d)
{
    if (!d || !d->pit)
        return;

    const uint32_t pit_clock = pc98_pit_timer_clock(d);
    const uint64_t pit_const = (uint64_t) ((cpuclock / (double) pit_clock) * (double) (1ULL << 32));

    pit_devs[0].set_pit_const(d->pit, pit_const);
    if (!d->pit_fast)
        timer_set_delay_u64(&((pit_t *) d->pit)->callback_timer, pit_const >> 1);
}

static void
pc98_pit_reset(pc98_mb_t *d)
{
    if (!d || !d->pit)
        return;

    if (d->pit_fast)
        pitf_device_reset((pitf_t *) d->pit);
    else
        pit_device_reset((pit_t *) d->pit);

    for (int i = 0; i < 3; i++) {
        pit_devs[0].set_using_timer(d->pit, i, 1);
        pit_devs[0].set_gate(d->pit, i, 1);
    }
    pit_devs[0].set_out_func(d->pit, 0, pc98_pit_irq);
    pit_devs[0].set_out_func(d->pit, 1, d->pit_fast ? pc98_pitf_speaker : pc98_pit_speaker);
    pit_devs[0].set_load_func(d->pit, 2, pc98_rs_baud_load);
    pc98_pit_reclock(d);
    pc98_speaker_update(d);
}

static uint32_t
pc98_dma_effective_page(const pc98_mb_t *d, unsigned ch)
{
    uint32_t page_addr = (uint32_t) dma[ch].page_l << 16;

    /* 0439h bit 2 gates DMA A23-A20 (and A31-A24) to 20-bit compatibility mode. */
    if (d->dma_access_ctrl & 0x04u)
        return page_addr & 0x000f0000u;

    /* The 0E05h-0E0Bh high bank applies as soon as it is written, as in
     * NP2kai's dmac_oe05.  0E0Fh does not gate it: the Ap2 BIOS leaves 0E0Fh
     * at 00h and Windows NT 4.0 never writes it, yet NT's disk drivers use
     * 0E05h for buffers above 16 MiB. */
    if (PC98_MODEL_IS_486(d->model))
        page_addr |= (uint32_t) dma[ch].page_h << 24;

    return page_addr;
}

static void
pc98_dma_reapply_page(pc98_mb_t *d, unsigned ch)
{
    const uint32_t page_addr = pc98_dma_effective_page(d, ch);

    /* 86Box folds the external page latch into AB/AC.  Rebuild both combined
     * addresses whenever 0439h, 0E05h-0E0Bh, or 0E0Fh changes so enabling the
     * upper address lines can restore bits that compatibility masks discarded. */
    dma_set_page_address((int) ch, page_addr);
}

static void
dma_page_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d   = (pc98_mb_t *) priv;
    unsigned   off = (port - 0x21u) >> 1;
    if (off < 4) {
        unsigned ch    = (off + 1) & 3;
        dma[ch].page_h = 0;
        dma[ch].page = dma[ch].page_l = val;
        const uint32_t page_addr      = pc98_dma_effective_page(d, ch);

        /* Preserve the full latch for changes to 0439h. Apply the board mask
         * before loading the combined address so it covers the first byte. */
#if PC98_LOG_ENABLED
        if (pc98_dma_logged < 200u)
            pc98_log("[PC98] DMA page write: channel %u <- %02X (effective=%02X, %s)\n",
                  ch, val, (unsigned) ((page_addr >> 16) & 0xffu),
                  (d->dma_access_ctrl & 0x04u) ? "20-bit" : "24/32-bit");
#endif
        dma_set_page_address((int) ch, page_addr);
    } else if (off == 4) {
        pc98_log("[PC98] DMA port 29h write: %02X (ch %u mode %u)\n", val, val & 3u, (val >> 2) & 3u);
        dma_set_pc98_autoinc((uint8_t) (val & 3u), (uint8_t) ((val >> 2) & 3u));
    }
}

/* PC-9821 15-16 MB memory hole control, port 043Bh.
 * Bit 2 (0x04) = 1 maps RAM at 00F00000h-00FFFFFFh; 0 opens the hole to
 * external devices (PEGC linear VRAM and high IPL). */
static void
pc98_apply_15m_hole(const pc98_mb_t *d)
{
    const uint32_t ram_top = ((uint32_t) mem_size << 10) +
                             (ram_remapped_mapping.enable ? ram_remapped_mapping.size : 0u);

    if (d->hole_15m_ctrl & 0x04u) {
        if (ram_top > 0x00f00000u) {
            const uint32_t ram_end = (ram_top < 0x01000000u) ? ram_top : 0x01000000u;
            mem_set_mem_state(0x00f00000u, ram_end - 0x00f00000u,
                              MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
            if (ram_end < 0x01000000u)
                mem_set_mem_state(ram_end, 0x01000000u - ram_end,
                                  MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
        } else {
            mem_set_mem_state(0x00f00000u, 0x00100000u,
                              MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
        }
    } else {
        mem_set_mem_state(0x00f00000u, 0x00100000u,
                          MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
    }
    flushmmucache();
}

static uint8_t
pc98_hole_15m_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_mb_t *) priv)->hole_15m_ctrl & 0x04u;
}

static void
pc98_hole_15m_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    d->hole_15m_ctrl = val & 0x04u;
    pc98_apply_15m_hole(d);
}

/* 286-class PC-98 DMA access control, port 439h.  Bit 2 selects the
 * 20-bit compatibility mask; clear permits the full 8-bit page register. */
static uint8_t
dma_access_ctrl_in(uint16_t port, void *priv)
{
    (void) port;
    return ((pc98_mb_t *) priv)->dma_access_ctrl;
}

static void
dma_access_ctrl_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    d->dma_access_ctrl = val;
    dma_set_mask((val & 0x04u) ? 0x000fffffu
                               : (PC98_MODEL_IS_486(d->model) ? 0xffffffffu : 0x00ffffffu));

    /* dma_set_mask() can only AND the combined addresses, so a 20->24/32-bit
     * transition cannot recover the high bits by itself.  The real board's
     * page latch never lost them.  Reconstitute AB/AC from page_l/page_h. */
    for (unsigned ch = 0; ch < 4; ch++)
        pc98_dma_reapply_page(d, ch);

#if PC98_LOG_ENABLED
    if (pc98_dma_logged < 200u)
        pc98_log("[PC98] DMA access 439h <- %02X (A23-A20 %s)\n", val,
              (val & 0x04u) ? "masked" : "enabled");
#endif
}

/* PC-9821 >= 16 MB extended DMA high bank registers (0E05h/0E07h/0E09h/0E0Bh,
 * channels 0..3) and extended DMA channel enable (0E0Fh, bits 2..5 = 4<<ch). */
static uint8_t
dma_page_high_in(uint16_t port, void *priv)
{
    (void) priv;
    const unsigned ch = (unsigned) ((port - 0x0e05u) >> 1);
    return (ch < 4u) ? dma[ch].page_h : 0xffu;
}

static void
dma_page_high_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t     *d  = (pc98_mb_t *) priv;
    const unsigned ch = (unsigned) ((port - 0x0e05u) >> 1);
    if (ch < 4u) {
        dma[ch].page_h = val;
        pc98_dma_reapply_page(d, ch);
    }
}

static uint8_t
dma_ext_ctrl_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_mb_t *) priv)->dma_ext_ctrl;
}

static void
dma_ext_ctrl_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    /* Kept as a read/write latch; see pc98_dma_effective_page(). */
    d->dma_ext_ctrl = val;
}

static uint8_t
dma_ext_misc_inb(uint16_t port, void *priv)
{
    const pc98_mb_t *d   = (const pc98_mb_t *) priv;
    const uint16_t   reg = (port & 0x02u) ? d->dma_ext_0e02 : d->dma_ext_0e00;
    return (uint8_t) ((port & 1u) ? (reg >> 8) : (reg & 0xffu));
}

static uint16_t
dma_ext_misc_inw(uint16_t port, void *priv)
{
    const pc98_mb_t *d = (const pc98_mb_t *) priv;
    return (port & 0x02u) ? d->dma_ext_0e02 : d->dma_ext_0e00;
}

static void
dma_ext_misc_outb(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d   = (pc98_mb_t *) priv;
    uint16_t  *reg = (port & 0x02u) ? &d->dma_ext_0e02 : &d->dma_ext_0e00;
    if (port & 1u)
        *reg = (uint16_t) ((*reg & 0x00ffu) | ((uint16_t) val << 8));
    else
        *reg = (uint16_t) ((*reg & 0xff00u) | val);
}

static void
dma_ext_misc_outw(uint16_t port, uint16_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    if (port & 0x02u)
        d->dma_ext_0e02 = val;
    else
        d->dma_ext_0e00 = val;
}

extern void fdc_update_rates(fdc_t *fdc);

static void
pc98_fdc_density_for_drive(pc98_mb_t *d, int is_2hd, unsigned drive)
{
    int densel_polarity = 1;

    if (!d || !d->fdc)
        return;

    /* The VX BIOS does not have to touch the later 04BEh 3-mode selector in
     * order to use an ordinary PC-98 1 MB/1.23 MB disk.  V11 derived DENSEL
     * only from fdc_3mode_dev_sel; that latch resets to "external/no drive",
     * so a configured 3.5-inch PC-98 drive inherited the 5.25-inch polarity.
     * At 500 kbit/s that leaves a 35_2hd_nec mechanism at 300 rpm instead of
     * the required 360 rpm.  READ ID then times out with ST1.MA and the result
     * CHRN bytes are the misleading 00/00/00/00 seen in the BIOS trace.
     *
     * Drive type and transfer mode are independent on PC-98.  Select DENSEL
     * from the physical drive actually addressed by the uPD765.  04BEh's
     * per-drive latch is still honoured when 1.44 MB access is explicitly
     * requested, but normal 1 MB access works even if firmware never probes
     * the 3-mode extension port. */
    if (drive < 2u && fdd_get_flags(d->fdc->fdd[drive]) && !fdd_is_525(d->fdc->fdd[drive]))
        densel_polarity = !!d->fdc_3mode_144[drive];

    d->fdc->rate     = is_2hd ? 0 : 2; /* 500 kbit/s : 250 kbit/s */
    d->fdc->bit_rate = is_2hd ? 500 : 250;
    fdc_update_densel_polarity(d->fdc, densel_polarity);
}

static void
pc98_fdc_density(pc98_mb_t *d, int is_2hd)
{
    unsigned drive;

    if (!d || !d->fdc)
        return;

    /* 04BEh explicitly selects an internal drive while programming 1.44 MB
     * mode.  Otherwise use the drive currently selected by the shared 765,
     * which is what old VX firmware does for normal 1 MB operation. */
    drive = (d->fdc_3mode_dev_sel < 2u && fdd_get_flags(d->fdc->fdd[d->fdc_3mode_dev_sel]))
        ? d->fdc_3mode_dev_sel
        : (unsigned) (d->fdc->drive & 3u);
    pc98_fdc_density_for_drive(d, is_2hd, drive);
}

static int
pc98_fdc_cmd_has_drivesel(uint8_t cmd)
{
    switch (cmd & 0x1fu) {
        case 0x02u: /* READ TRACK */
        case 0x04u: /* SENSE DRIVE STATUS */
        case 0x05u: /* WRITE DATA */
        case 0x06u: /* READ DATA */
        case 0x07u: /* RECALIBRATE */
        case 0x09u: /* WRITE DELETED DATA */
        case 0x0au: /* READ ID */
        case 0x0cu: /* READ DELETED DATA */
        case 0x0du: /* FORMAT TRACK */
        case 0x0fu: /* SEEK */
        case 0x11u: /* SCAN EQUAL */
        case 0x19u: /* SCAN LOW OR EQUAL */
        case 0x1du: /* SCAN HIGH OR EQUAL */
            return 1;
        default:
            return 0;
    }
}

/* NEC PC-9800 Hardware Technical Databook §8.3. In fixed mode, SW3-2
 * selects the address range. In automatic mode, BEh PORT EXC selects it. */
static unsigned
pc98_fdc_selected_bank(const pc98_mb_t *d)
{
    const unsigned dip = (d->dsw3 & 3u) << 2;

    if (dip & PC98_FDC_MODE_SW31)
        return !!(dip & PC98_FDC_MODE_SW32);

    return !!(d->fdc_mode & PC98_FDC_MODE_PE);
}

static int
pc98_fdc_prefers_1mb(const fdc_t *fdc)
{
    int has_drive = 0;

    for (unsigned unit = 0; unit < 2; unit++) {
        if (fdd_is_hd(fdc->fdd[unit]))
            return 1;
        has_drive |= !!fdd_get_type(fdc->fdd[unit]);
    }

    return !has_drive;
}

/* PC-9801VM/VX normal-mode floppy routing, from NEC/ASCII PC-9800
 * hardware documentation: the 1 MB interface uses slave IR3 (IRQ 11 in
 * 86Box's flattened numbering) and DMA channel 2; the 640 KB interface uses
 * slave IR2 (IRQ 10) and DMA channel 3.  High-resolution machines use a
 * different routing and are not emulated by this VX motherboard.
 *
 * There is one shared uPD765, but there are two documented DMA request
 * routes.  Route strictly from the active normal-mode I/O identity.  Do not
 * infer the channel from whichever 8237 channel happens to contain a nonzero
 * address: the IPL legitimately programs/probes both interfaces during POST. */
static unsigned
pc98_fdc_core_bank(const pc98_mb_t *d)
{
    return d->fdc_route_lock ? d->fdc_route_lock_bank : pc98_fdc_selected_bank(d);
}

static void
pc98_fdc_apply_core_route(pc98_mb_t *d)
{
    const unsigned bank = pc98_fdc_core_bank(d);

    if (!d->fdc)
        return;
    fdc_set_irq(d->fdc, bank ? 11 : 10);
    fdc_set_dma_ch(d->fdc, bank ? 2 : 3);
}

/* Switch register read back at 94h (1MB) or CCh (640KB).  TYP0/TYP1 describe
 * the installed drive pairs; the VX's internal pair is 1MB/640KB dual-mode and
 * there is no external pair. NEC documents reading CCh READY after selecting
 * the unit with SENSE DRIVE STATUS (Hardware Technical Databook, §§8.2–8.3). */
static uint8_t
pc98_fdc_switch_value(pc98_mb_t *d, int port_640)
{
    uint8_t v = PC98_FDC_SW_FIXED | PC98_FDC_SW_TYP0;

    if (port_640) {
        v |= PC98_FDC_SW_640;
        if (d->fdc) {
            const int drive = real_drive(d->fdc, d->fdc->drive);
            if (drive < 2 && fdd_is_ready(d->fdc->fdd[drive]))
                v |= PC98_FDC_SW_RDY;
        }
    }
    return v;
}

static void pc98_fdc_forget_results(pc98_mb_t *d);

/* Motor state.
 *
 * The 1MB control register has no motor bit - the drive spins under uPD765
 * control - while the 640KB register drives it explicitly through MTON.  One
 * pair of physical drives is shared between the two banks here, so the motor
 * follows whichever bank is asking for it; otherwise a CCh write with MTON
 * clear would stop a drive the 1MB path is in the middle of using.
 *
 * Nothing enables the motor during machine initialisation.  86Box rebuilds the
 * per-drive media poll timers in fdd_reset(), which runs *after* machine_init()
 * and clears the timer objects, so a motor asserted during init would be left
 * marked on with no poll scheduled - and a READ DATA would then wait forever
 * for media polling that never happens.  The motor is therefore raised lazily,
 * from the first control-register write or command the firmware issues, both
 * of which happen long after fdd_reset(). */
/* DMA enable belongs to the interface, not to the chip.
 *
 * The 640KB control register at CCh has a DMAE bit; the 1MB register at 94h
 * has no such bit, because that interface always transfers through the 8237.
 * Both registers drive one shared uPD765 here, so applying CCh's DMAE to the
 * core unconditionally lets a 640KB-side write disable DMA for a transfer that
 * is about to run on the 1MB side.  The firmware does exactly that - it leaves
 * DMAE clear in CCh while the booted code reads through 92h - and every read
 * then came back with ST1 bit 4 set, overrun, having moved no bytes at all.
 *
 * The gate therefore follows the physical route which owns the active command.
 * When no asynchronous command is in flight this is just the currently
 * selected identity. */
static void
pc98_fdc_apply_dma_gate(pc98_mb_t *d)
{
    if (d->fdc) {
        const unsigned bank = pc98_fdc_core_bank(d);
        /* The interface gate permits DMA; it cannot undo ND=1 programmed
         * by the uPD765 SPECIFY command. */
        d->fdc->dma = (bank || d->dmae_640) && !(d->fdc->specify[1] & 1u);
    }
}

static void
pc98_fdc_lock_route(pc98_mb_t *d, unsigned bank)
{
    d->fdc_route_lock      = 1u;
    d->fdc_route_lock_bank = (uint8_t) !!bank;
    pc98_fdc_apply_core_route(d);
    pc98_fdc_apply_dma_gate(d);

#if PC98_LOG_ENABLED
    if (pc98_fdc_logged < 200u)
        pc98_log("[PC98] FDC route lock: %s -> IRQ%d/DMA%d\n",
              bank ? "1MB/92h" : "640KB/CAh",
              bank ? 11 : 10, bank ? 2 : 3);
#endif
}

static void
pc98_fdc_unlock_route(pc98_mb_t *d)
{
    if (!d->fdc_route_lock)
        return;

    d->fdc_route_lock = 0u;
    pc98_fdc_apply_core_route(d);
    pc98_fdc_apply_dma_gate(d);

#if PC98_LOG_ENABLED
    const unsigned bank = pc98_fdc_core_bank(d);
    if (pc98_fdc_logged < 200u)
        pc98_log("[PC98] FDC route unlock: selected=%s -> IRQ%d/DMA%d\n",
              bank ? "1MB/92h" : "640KB/CAh", bank ? 11 : 10, bank ? 2 : 3);
#endif
}

static void
pc98_fdc_motor_update(pc98_mb_t *d)
{
    const int on = d->motor_1mb || d->motor_640;

    /* fdd_reset() rebuilds the drive timers independently of this latch.
     * Reconcile the physical drives even if the requested level is unchanged;
     * fdd_set_motor_enable() itself only schedules on an actual transition. */
    d->motor_on = (uint8_t) on;
    for (unsigned drive = 0; drive < 2u; drive++)
        fdd_set_motor_enable(d->fdc->fdd[drive],
                             on && fdd_get_flags(d->fdc->fdd[drive]));
}

/* Both interfaces reset the uPD765 through bit 7 of their control register,
 * asserted HIGH.  The controller leaves reset on the falling edge and raises
 * its post-reset interrupt there, which is what the disk BIOS waits for, so
 * the transition has to be driven through the core's own DOR path (bit 2,
 * /RESET, asserted low) rather than by poking fdc->dor.
 *
 * The 1MB control register has no motor bit at all - the drive spins under
 * uPD765 control - so its motors are simply held enabled.  The 640KB register
 * drives the motor explicitly through MTON and can inhibit DMA through DMAE. */
static void
pc98_fdc_apply_ctrl(pc98_mb_t *d, uint8_t val,
                    int port_640)
{
    const int in_reset = !!(val & PC98_FDC_1MB_RST);
    /* Both address identities drive one physical RESET input. Firmware may
     * assert it through one address, exchange the interface, then release it
     * through the other. Per-port write history is not the old pin level. */
    const int was_in_reset = !(d->fdc->dor & 0x04u);

    if (port_640) {
        d->motor_640 = !!(val & PC98_FDC_640_MTON);
        /* DMAE is a level-controlled permission bit, not part of the reset
         * edge: the firmware enables and disables DMA with plain CCh writes
         * between commands. */
        d->dmae_640 = !!(val & PC98_FDC_640_DMAE);
    } else {
        d->motor_1mb = 1; /* no motor bit: the drive spins under 765 control */
    }

    pc98_fdc_motor_update(d);

    uint8_t dor = 0x08u; /* DMA and interrupt requests enabled */
    if (d->motor_on)
        dor |= 0x30u;

    /* Cancel the physical command on its OLD IRQ/DMA route before dropping
     * the route pin.  Retargeting first leaves the old channel's DRQ asserted. */
    if (!was_in_reset && in_reset) {
        fdc_write(2, dor, d->fdc);
        pc98_fdc_forget_results(d);
        picintc((1u << 10) | (1u << 11));
    }

    /* Apply the selected route before touching /RESET: releasing it can schedule the
     * post-reset interrupt straight away, so routing afterwards is too late. */
    pc98_fdc_apply_core_route(d);
    pc98_fdc_apply_dma_gate(d);

    if (was_in_reset == in_reset)
        return;

    if (!in_reset) {
        /* Route is now established before the post-reset IRQ is scheduled. */
        fdc_write(2, dor | 0x04u, d->fdc);
        pc98_fdc_density(d, !!(d->fdc_mode & PC98_FDC_MODE_FDE));
        pc98_fdc_apply_dma_gate(d);
    }
}

/* Concurrent seeks and the dual PC-98 FDC identities.
 *
 * A real uPD765 can have a seek/recalibrate outstanding for more than one
 * drive. Firmware can issue several commands before draining completions.
 *
 * The generic 86Box FDC has one pending seek status (`fintr` + ST0), and this
 * motherboard also used to have one *shared* delayed IRQ timer.  A following
 * CAh/640KB recalibrate therefore replaced the pending 92h/1MB timer and, when
 * it fired, used the now-current bank to raise IRQ10 instead of IRQ11.
 *
 * SEEK/RECALIBRATE are consequently owned by this board wrapper.  We apply the
 * mechanical position change synchronously and queue the two-byte SIS result
 * against the identity that issued the command.  Other uPD765 commands still
 * go through the generic core unchanged.
 */
static int
pc98_fdc_cmd_owns_interrupt(uint8_t cmd)
{
    switch (cmd) {
        case 0x02u: /* READ TRACK       */
        case 0x05u: /* WRITE DATA       */
        case 0x06u: /* READ DATA        */
        case 0x09u: /* WRITE DELETED    */
        case 0x0au: /* READ ID          */
        case 0x0cu: /* READ DELETED     */
        case 0x0du: /* FORMAT TRACK     */
        case 0x11u: /* SCAN EQUAL       */
        case 0x19u: /* SCAN LOW OR EQ   */
        case 0x1du: /* SCAN HIGH OR EQ  */
            return 1;
        default:
            return 0;
    }
}

static void
pc98_fdc_queue_sis(pc98_mb_t *d, unsigned bank,
                   uint8_t st0, uint8_t pcn)
{
    if (bank > 1u)
        return;

    if (d->sis_q_n[bank] < PC98_FDC_SIS_QUEUE) {
        const unsigned n     = d->sis_q_n[bank]++;
        d->sis_q[bank][n][0] = st0;
        d->sis_q[bank][n][1] = pcn;
    }

    /* One level interrupt is sufficient: the NEC ROM handler drains SENSE
     * INTERRUPT STATUS until no completion remains.  Each identity gets an
     * independent timer so CAh activity cannot cancel/retarget a 92h IRQ. */
    timer_set_delay_u64(&d->seek_irq_timer[bank], 500ULL * TIMER_USEC);
}

static int
pc98_fdc_serve_sis(pc98_mb_t *d, unsigned bank)
{
    if (bank > 1u || !d->sis_q_n[bank])
        return 0;

    d->sis_res[bank][0] = d->sis_q[bank][0][0];
    d->sis_res[bank][1] = d->sis_q[bank][0][1];
    memmove(d->sis_q[bank], d->sis_q[bank] + 1,
            (size_t) (d->sis_q_n[bank] - 1u) * sizeof(d->sis_q[bank][0]));
    d->sis_q_n[bank]--;
    d->sis_res_n[bank] = 2;
    d->sis_res_i[bank] = 0;

    /* Some firmware drains every completion in one ISR; other code senses
     * only one per interrupt.  Keep level-triggered progress for both. */
    if (d->sis_q_n[bank])
        timer_set_delay_u64(&d->seek_irq_timer[bank], 500ULL * TIMER_USEC);
    return 1;
}

/* MSR D3-D0 (DnB): a drive is busy in seek mode from the start of its SEEK or
 * RECALIBRATE until SENSE INTERRUPT STATUS has taken the seek end.  Here the
 * seek completes at once, so that is the time its result sits in a queue.  It
 * is one 765 behind both identities, so both queues count.  NEC's Windows 95
 * floppy driver (HSFLOP.PDR) reads the MSR in its interrupt handler and takes
 * a seek end as its own only with one of these bits set; otherwise it files
 * the status as a ready change and waits for the seek until its timeout,
 * forever retrying the recalibrate before its first READ ID.
 *
 * Only seek ends (ST0 SE set) count. A READY change (ST0 C0h + unit, queued by
 * pc98_fdc_ready_poll) leaves DnB clear, and HSFLOP relies on that: with DnB
 * set it takes the interrupt for a seek end, finds SE clear and drops it, so a
 * disk swap never reached its media-change flag and Windows 95 went on using
 * the previous disk's cached sectors. */
static uint8_t
pc98_fdc_seek_busy(const pc98_mb_t *d)
{
    uint8_t busy = 0u;

    for (unsigned bank = 0; bank < 2u; bank++) {
        for (unsigned n = 0; n < d->sis_q_n[bank]; n++) {
            if (d->sis_q[bank][n][0] & 0x20u)
                busy |= (uint8_t) (1u << (d->sis_q[bank][n][0] & 3u));
        }
    }
    return busy;
}

static void
pc98_seek_irq_640_tick(void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    /* A transfer command can supersede an undrained synthetic seek queue.
     * Do not let its old timer turn into a ghost IRQ after the queue has been
     * discarded. */
    if (d && d->sis_q_n[0])
        picint(1u << 10);
}

static void
pc98_seek_irq_1mb_tick(void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    if (d && d->sis_q_n[1])
        picint(1u << 11);
}

/* The uPD765 interrupts with ST0 IC=11 when a drive's READY changes (data
 * sheet, Table 5). PC-98 has no disk change line, so this is how the disk
 * BIOS sees a swap. FRY forces RDY, hiding changes. On the 640KB interface
 * FRY is a latch that CCh loads only when AIE is also set (Technical Data
 * Book, Hardware, pp. 208 and 218). */
static uint8_t
pc98_fdc_ready_lines(const pc98_mb_t *d)
{
    uint8_t ready = 0u;

    for (unsigned unit = 0; unit < 4u; unit++) {
        if (fdd_is_ready(d->fdc->fdd[unit]))
            ready |= (uint8_t) (1u << unit);
    }
    return ready;
}

static void
pc98_fdc_ready_poll(void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    timer_advance_u64(&d->ready_poll_timer, 1000ULL * TIMER_USEC);

    if (!d->fdc)
        return;

    const uint8_t ready = pc98_fdc_ready_lines(d);

    const unsigned bank    = pc98_fdc_selected_bank(d);
    const int      enabled = bank ? !(d->fdc_ctrl_1mb & PC98_FDC_1MB_RDY) : !d->fry_640;

    if (!(d->fdc->dor & 0x04u) || !enabled) {
        d->ready_seen         = ready;
        d->fdc->ready_dropped = 0u;
        return;
    }

    /* Changes during a command are reported once the controller is idle. */
    if (d->fdc_in_params || d->wrapper_seek_need || d->fdc_route_lock || (d->fdc->stat & 0x10u))
        return;

    /* A host swap ejects and inserts while paused, so READY may look
     * unchanged; the removal hook records the drop as a fall the poll did
     * not see. ST0 NR carries the new READY level, so software can tell a
     * removal from an insertion. */
    const uint8_t fell = d->fdc->ready_dropped & d->ready_seen;
    const uint8_t seen = d->ready_seen & ~fell;
    for (unsigned unit = 0; unit < 4u; unit++) {
        const uint8_t bit = (uint8_t) (1u << unit);
        const uint8_t pcn = (uint8_t) d->fdc->pcn[unit];

        if (fell & bit)
            pc98_fdc_queue_sis(d, bank, (uint8_t) (0xc8u | unit), pcn);
        if ((ready ^ seen) & bit)
            pc98_fdc_queue_sis(d, bank, (uint8_t) (0xc0u | unit | ((ready & bit) ? 0u : 0x08u)), pcn);
    }
    d->ready_seen         = ready;
    d->fdc->ready_dropped = 0u;
}

static void
pc98_fdc_complete_seek(pc98_mb_t *d, unsigned bank)
{
    const uint8_t  cmd     = d->wrapper_seek_cmd;
    const uint8_t  drvsel  = d->trace_cmd[1];
    const unsigned drive   = drvsel & 3u;
    const uint8_t  head    = (drvsel >> 2) & 1u;
    const uint8_t  old_pcn = d->fdc->pcn[drive];
    const uint8_t  pcn     = (cmd == 0x07u) ? 0u : d->trace_cmd[2];
    /* RESET clears PCN but cannot move a mechanism's head. RECALIBRATE
     * steps to physical TRACK0, whereas SEEK uses the controller's PCN. */
    const int delta = (cmd == 0x07u) ? -fdd_current_track(d->fdc->fdd[drive]) : (int) pcn - (int) old_pcn;
    uint8_t   st0;

    /* Match the generic 86Box uPD765's failure semantics for a drive which
     * is not physically configured.  The old wrapper always returned SEEK
     * END / normal termination (20h|drive), so the NEC BIOS kept treating
     * nonexistent drives as candidates and then retried READ ID on them.
     * A real absent mechanism cannot step and reports equipment-check style
     * failure; 86Box's own recalibrate path uses 70h|drive for this case.
     * An installed but merely empty drive is different: it can recalibrate
     * normally because TRACK0 does not require a diskette. */
    /* ST0 after SEEK/RECALIBRATE carries no head address, even when the
     * command named head 1.  NEC's Windows 98 floppy driver (HSFLOP.PDR)
     * tests (ST0 & 3Ch) == 20h after its probe seek to cylinder 40 on head 1
     * and drops 1.25 MB media as unreadable otherwise. */
    if (!fdd_get_flags(d->fdc->fdd[drive])) {
        st0 = (uint8_t) (0x70u | drive);
    } else {
        st0 = (uint8_t) (0x20u | drive);
        fdd_forced_seek(d->fdc->fdd[drive], delta);
    }

    d->fdc->rw_drive   = (uint8_t) drive;
    d->fdc->head       = head;
    d->fdc->pcn[drive] = pcn;

    pc98_fdc_queue_sis(d, bank, st0, pcn);

    pc98_log("[PC98] %s completion queued on %s bank: "
          "ST0=%02X PCN=%u -> IRQ%d\n",
          (cmd == 0x07u) ? "RECALIBRATE" : "SEEK",
          bank ? "1MB/92h" : "640KB/CAh",
          st0, pcn, bank ? 11 : 10);
}

static void
pc98_fdc_forget_results(pc98_mb_t *d)
{
    timer_disable(&d->seek_irq_timer[0]);
    timer_disable(&d->seek_irq_timer[1]);
    memset(d->sis_q, 0, sizeof(d->sis_q));
    memset(d->sis_q_n, 0, sizeof(d->sis_q_n));
    memset(d->sis_res, 0, sizeof(d->sis_res));
    memset(d->sis_res_n, 0, sizeof(d->sis_res_n));
    memset(d->sis_res_i, 0, sizeof(d->sis_res_i));
    d->wrapper_seek_cmd    = 0;
    d->wrapper_seek_need   = 0;
    d->fdc_in_params       = 0;
    d->fdc_cmd             = 0;
    d->fdc_route_lock      = 0;
    d->fdc_route_lock_bank = 0;
#if PC98_LOG_ENABLED
    d->fdc_xfer_ch         = 0;
    d->fdc_xfer_pending    = 0;
    d->fdc_xfer_addr       = 0;
    d->trace_res_n         = 0;
#endif
    d->trace_cmd_n         = 0;
}

/* Boot diagnostics.  The disk BIOS issues a command by polling the main status
 * register at 90h for CB=0 then RQM=1/DIO=0, writing the bytes to 92h, waiting
 * for its interrupt handler to set a flag in the BIOS work area, and reading
 * the result bytes back from 92h.  Tracing only the data register and the
 * control ports - never the status polls, which spin - shows exactly how far
 * that sequence gets: no command at all, a command with no result phase (the
 * interrupt never arrived), or a full exchange (in which case the problem is
 * DMA or the disk image, not the controller). */

/* Decoded command/result tracing.
 *
 * Byte-at-a-time tracing is unreadable: a uPD765 command is a command byte
 * plus up to eight parameters and up to seven result bytes, all through the
 * same port, and mistaking a parameter for a command byte - or reading ST0
 * bit 2, the head address, as a fault - sends you chasing the wrong thing.
 * Collect a whole phase and print it decoded. */
#if PC98_LOG_ENABLED
static const char *
pc98_fdc_cmd_name(uint8_t cmd)
{
    switch (cmd & 0x1fu) {
        case 0x02:
            return "READ TRACK";
        case 0x03:
            return "SPECIFY";
        case 0x04:
            return "SENSE DRIVE";
        case 0x05:
            return "WRITE DATA";
        case 0x06:
            return "READ DATA";
        case 0x07:
            return "RECALIBRATE";
        case 0x08:
            return "SENSE INT";
        case 0x09:
            return "WRITE DELETED";
        case 0x0a:
            return "READ ID";
        case 0x0c:
            return "READ DELETED";
        case 0x0d:
            return "FORMAT TRACK";
        case 0x0f:
            return "SEEK";
        default:
            return "?";
    }
}

static void
pc98_fdc_log_cmd(pc98_mb_t *d, uint16_t port)
{
    const uint8_t  cmd = d->trace_cmd[0];
    const unsigned n   = d->trace_cmd_n;

    if (pc98_fdc_logged >= 600u)
        return;
    pc98_fdc_logged++;

    if ((cmd & 0x1fu) == 0x06u || (cmd & 0x1fu) == 0x05u || (cmd & 0x1fu) == 0x09u || (cmd & 0x1fu) == 0x0cu) {
        if (n >= 9u) {
            pc98_log("[PC98] %03X %-13s drive %u head %u  C=%u H=%u R=%u "
                  "N=%u (%u bytes) EOT=%u%s\n",
                  port, pc98_fdc_cmd_name(cmd),
                  d->trace_cmd[1] & 3u, (d->trace_cmd[1] >> 2) & 1u,
                  d->trace_cmd[2], d->trace_cmd[3], d->trace_cmd[4],
                  d->trace_cmd[5], 128u << (d->trace_cmd[5] & 7u),
                  d->trace_cmd[6], (cmd & 0x80u) ? " MT" : "");
            return;
        }
    } else if ((cmd & 0x1fu) == 0x0fu && n >= 3u) {
        pc98_log("[PC98] %03X %-13s drive %u -> cylinder %u\n",
              port, pc98_fdc_cmd_name(cmd), d->trace_cmd[1] & 3u,
              d->trace_cmd[2]);
        return;
    } else if (((cmd & 0x1fu) == 0x07u || (cmd & 0x1fu) == 0x04u || (cmd & 0x1fu) == 0x0au) && n >= 2u) {
        pc98_log("[PC98] %03X %-13s drive %u head %u\n",
              port, pc98_fdc_cmd_name(cmd), d->trace_cmd[1] & 3u,
              (d->trace_cmd[1] >> 2) & 1u);
        return;
    }

    pc98_log("[PC98] %03X %-13s (%u bytes)\n", port, pc98_fdc_cmd_name(cmd), n);
}

/* ST0 bit 2 is the head address, not an error.  Only bits 7:6 say whether the
 * command terminated normally. */
static void
pc98_fdc_log_result(pc98_mb_t *d, uint16_t port)
{
    static const char *const ic[4] = { "ok", "ABNORMAL", "INVALID", "NOT READY" };
    const unsigned           n     = d->trace_res_n;

    if (pc98_fdc_logged >= 600u)
        return;
    pc98_fdc_logged++;

    if (n >= 7u) {
        const uint8_t st0 = d->trace_res[0];
        const uint8_t st1 = d->trace_res[1];
        const uint8_t st2 = d->trace_res[2];

        pc98_log("[PC98] %03X   -> %s  ST0=%02X ST1=%02X ST2=%02X  "
              "C=%u H=%u R=%u N=%u%s%s%s%s%s\n",
              port, ic[(st0 >> 6) & 3u], st0, st1, st2,
              d->trace_res[3], d->trace_res[4], d->trace_res[5],
              d->trace_res[6],
              (st1 & 0x01u) ? " MA" : "",  /* missing address mark   */
              (st1 & 0x04u) ? " ND" : "",  /* no data / not found    */
              (st1 & 0x10u) ? " OR" : "",  /* overrun - DMA starved  */
              (st1 & 0x20u) ? " DE" : "",  /* CRC error              */
              (st1 & 0x80u) ? " EN" : ""); /* end of cylinder        */
        return;
    }
    if (n == 2u) {
        pc98_log("[PC98] %03X   -> ST0=%02X PCN=%u%s\n", port,
              d->trace_res[0], d->trace_res[1],
              (d->trace_res[0] & 0x20u) ? " seek end" : "");
        return;
    }
    if (n == 1u) {
        pc98_log("[PC98] %03X   -> %02X%s\n", port, d->trace_res[0],
              (d->trace_res[0] == 0x80u) ? " (no interrupt pending)" : "");
        return;
    }
    pc98_log("[PC98] %03X   -> (%u result bytes)\n", port, n);
}

#else
#    define pc98_fdc_log_cmd(...) ((void) 0)
#endif

static void
pc98_fdc_trace_flush(pc98_mb_t *d, uint16_t port)
{
    (void) port;
#if PC98_LOG_ENABLED
    if (d->trace_res_n) {
        pc98_fdc_log_result(d, port);
        d->trace_res_n = 0;
    }
#endif
    if (d->trace_cmd_n) {
        pc98_fdc_log_cmd(d, port);
        d->trace_cmd_n = 0;
    }
}

/* Record where a transfer is aimed, and dump what the previous one delivered.
 * A boot sector that reads back as all zeroes, or that lands nowhere near the
 * address the firmware programmed, says the data path is wrong even though the
 * controller reported success. */
static void pc98_fdc_report_transfer(pc98_mb_t *d);

static void
pc98_fdc_trace(const char *what, uint16_t port, uint8_t val)
{
#if PC98_LOG_ENABLED
    if (pc98_fdc_logged >= 600u)
        return;
    pc98_fdc_logged++;
    pc98_log("[PC98] FDC %s %02X: %02X\n", what, port, val);
#else
    (void) what;
    (void) port;
    (void) val;
#endif
}

static void
pc98_fdc_report_transfer(pc98_mb_t *d)
{
#if PC98_LOG_ENABLED
    const int ch = pc98_fdc_core_bank(d) ? 2 : 3;

    /* By the time the IPL starts its first floppy transfer it has returned
     * from the protected-mode sizing pass and committed the result to the
     * BIOS work area.  Logging here avoids interpreting the temporary GDT
     * while the CPU-reset transition is still in progress. */
    if (!pc98_firmware_memsize_logged && ram != NULL) {
        const unsigned units = ram[0x401u];
        pc98_log("[PC98] firmware extended memory: byte 0401=%02X (%uKB)\n",
              units, units * 128u);
        pc98_firmware_memsize_logged = 1;
    }

    if (d->fdc_xfer_pending && pc98_dma_logged < 200u) {
        const uint32_t end = dma[d->fdc_xfer_ch].ac;

        /* The firmware reprograms the channel before the next command, so a
         * backwards "end" just means we are looking after that happened. */
        if (end >= d->fdc_xfer_addr)
            pc98_log("[PC98] DMA ch%u: %06X -> %06X (%u bytes)\n",
                  d->fdc_xfer_ch, d->fdc_xfer_addr, end,
                  (unsigned) (end - d->fdc_xfer_addr));
        else
            pc98_log("[PC98] DMA ch%u: transfer started at %06X\n",
                  d->fdc_xfer_ch, d->fdc_xfer_addr);
        if (d->fdc_xfer_addr < 0x000a0000u)
            pc98_hexdump("data", d->fdc_xfer_addr, 16u);
        pc98_dma_logged++;
    }

    d->fdc_xfer_ch      = (uint8_t) ch;
    d->fdc_xfer_addr    = dma[ch].ac;
    d->fdc_xfer_pending = 1;

    if (pc98_dma_logged < 200u)
        pc98_log("[PC98] DMA setup: ch2 addr %06X, ch3 addr %06X, using ch%d "
              "mode=%02X count=%04X masked=%u enabled=%u fdc_dma=%u "
              "writable=%u\n",
              (unsigned) dma[2].ac, (unsigned) dma[3].ac, ch,
              dma_mode(ch), (unsigned) dma[ch].cc,
              (unsigned) !!(dma_m & (1u << ch)),
              (unsigned) !!(dma_e & (1u << ch)),
              (unsigned) d->fdc->dma,
              (unsigned) dma_channel_writable(ch));
#else
    (void) d;
#endif
}

static int
pc98_fdc_port_selected(const pc98_mb_t *d, uint16_t port)
{
    switch (port) {
        case 0x90:
        case 0x92:
        case 0x94:
            return pc98_fdc_selected_bank(d);
        case 0xc8:
        case 0xca:
        case 0xcc:
            return !pc98_fdc_selected_bank(d);
        default:
            return 1;
    }
}

static uint8_t
fdc_in(uint16_t port, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    if ((d->model == PC98_MODEL_BX4) && !(d->mbcfg_regs[0x21] & 1u))
        return 0xff;
    if (!pc98_fdc_port_selected(d, port))
        return 0xff;

    switch (port) {
        case 0x90:
        case 0xc8:
            {
                const unsigned bank = (port == 0x90u) ? 1u : 0u;
                /* While this identity owns a buffered SIS result, report a result
                 * phase independently of the other identity. */
                if (d->sis_res_n[bank])
                    return 0xd0u | pc98_fdc_seek_busy(d);
                /* A wrapper-owned seek is parameter-driven even though the generic
                 * core is idle.  Expose CB while its parameters are being accepted. */
                if (d->wrapper_seek_need)
                    return 0x90u | pc98_fdc_seek_busy(d);
                return fdc_read(4, d->fdc) | pc98_fdc_seek_busy(d);
            }
        case 0x92:
        case 0xca:
            {
                const unsigned bank = (port == 0x92u) ? 1u : 0u;
                uint8_t        v;
                int            core_result_completed = 0;

                if (d->sis_res_n[bank]) {
                    v = d->sis_res[bank][d->sis_res_i[bank]++];
                    if (d->sis_res_i[bank] >= d->sis_res_n[bank]) {
                        d->sis_res_n[bank] = d->sis_res_i[bank] = 0;
#if PC98_LOG_ENABLED
                        if (d->trace_res_n < sizeof(d->trace_res))
                            d->trace_res[d->trace_res_n++] = v;
                        pc98_fdc_log_result(d, port);
                        d->trace_res_n = 0;
#endif
                        return v;
                    }
                } else {
                    const int      in_result_phase = (fdc_read(4, d->fdc) & 0xf0u) == 0xd0u;
                    const unsigned results_before  = d->fdc->paramstogo;
                    v                              = fdc_read(5, d->fdc);
                    core_result_completed          = in_result_phase && results_before && !d->fdc->paramstogo;
                }
#if PC98_LOG_ENABLED
                if (d->trace_res_n < sizeof(d->trace_res))
                    d->trace_res[d->trace_res_n++] = v;

                /* The phase is over once the controller leaves it. */
                if ((fdc_read(4, d->fdc) & 0xc0u) != 0xc0u && !d->sis_res_n[bank]) {
                    pc98_fdc_log_result(d, port);
                    d->trace_res_n = 0;
                }
#endif
                /* A programmed-I/O data byte also leaves RQM/DIO clear while the
                 * decoder supplies the next byte. Only draining the final actual
                 * 765 result byte completes the asynchronous command and releases
                 * its route; FIFO probes or private results from the other identity
                 * must not retarget the command's IRQ/DMA lines. */
                if (core_result_completed)
                    pc98_fdc_unlock_route(d);
                return v;
            }
        case 0x94:
            return pc98_fdc_switch_value(d, 0);
        case 0xcc:
            return pc98_fdc_switch_value(d, 1);
        case 0xbe:
            /* D7..D4 undefined, D3 = SW3-2, D2 = SW3-1, D1 = FDE, D0 = PE. */
            return (uint8_t) (0xf0u | ((d->dsw3 & 3u) << 2) | /* D3 = SW3-2, D2 = SW3-1 */
                              (d->fdc_mode & (PC98_FDC_MODE_FDE | PC98_FDC_MODE_PE)));
        case 0x04be:
            /* NEC 3-mode ID: only the two internal 3.5-inch drives respond.
             * D4 identifies the 1MB/1.44MB-capable drive and D0 reports the
             * currently selected 1.44MB access mode. */
            if (d->fdc_3mode_dev_sel >= 2 || !fdd_get_flags(d->fdc->fdd[d->fdc_3mode_dev_sel]) || fdd_is_525(d->fdc->fdd[d->fdc_3mode_dev_sel]))
                return 0x00;
            return (uint8_t) (0xeeu | (!!(d->fdc_mode & PC98_FDC_MODE_FDE) << 4) | !!d->fdc_3mode_144[d->fdc_3mode_dev_sel]);
        default:
            return 0xff;
    }
}

static void
pc98_fdc_ctrl_write(pc98_mb_t *d, uint16_t port, uint8_t val)
{
    const int port_640 = (port == 0xccu);
    uint8_t  *slot     = port_640 ? &d->fdc_ctrl_640 : &d->fdc_ctrl_1mb;
    *slot              = val;
    if (port_640 && (val & PC98_FDC_640_AIE))
        d->fry_640 = !!(val & PC98_FDC_640_FRY);
    pc98_fdc_apply_ctrl(d, val, port_640);
}

static void
fdc_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    if ((d->model == PC98_MODEL_BX4) && !(d->mbcfg_regs[0x21] & 1u))
        return;
    if (!pc98_fdc_port_selected(d, port))
        return;

    switch (port) {
        case 0x92:
        case 0xca:
            {
                const unsigned bank = (port == 0x92u) ? 1u : 0u;

                /* RQM/NDM/CB with DIO clear is a programmed-I/O execution byte,
                 * not a new command. Sector data may have the same value as SEEK,
                 * READ ID or any other opcode; bypass wrapper command framing. */
                if ((fdc_read(4, d->fdc) & 0xf0u) == 0xb0u) {
                    fdc_write(5, val, d->fdc);
                    return;
                }
                /* A busy or reset 765 does not accept a new command. Apply that
                 * hardware rule before changing wrapper queues, command framing or
                 * routes; the generic core's own rejection happens too late for
                 * wrapper-owned SEEK/READ ID and their side effects. */
                if (!d->fdc_in_params && (fdc_read(4, d->fdc) & 0xf0u) != 0x80u)
                    return;

                if (!d->fdc_in_params)
                    pc98_fdc_trace_flush(d, port);
                if (d->trace_cmd_n < sizeof(d->trace_cmd))
                    d->trace_cmd[d->trace_cmd_n++] = val;

                if (!d->fdc_in_params) {
                    /* Start of a command.  Abandon only this identity's private
                     * wrapper result phase; the other identity may still be waiting
                     * for its own interrupt handler to drain it. */
                    d->sis_res_n[bank] = d->sis_res_i[bank] = 0;

                    if (pc98_fdc_cmd_owns_interrupt(val & 0x1fu)) {
                        /* Transfer/result commands own their completion.  If an old
                         * probe left synthetic seek completions undrained, discard
                         * both the queue and the delayed IRQ which advertises it. */
                        d->sis_q_n[bank] = 0;
                        timer_disable(&d->seek_irq_timer[bank]);
                        picintc(1u << (bank ? 11 : 10));
                    }

                    pc98_fdc_apply_dma_gate(d);
                    if (bank)
                        d->motor_1mb = 1;
                    pc98_fdc_motor_update(d);

                    d->fdc_cmd = val & 0x1fu;

                    /* Generic media commands finish asynchronously.  Pin the shared
                     * 765's physical IRQ/DMA route to the identity which issued the
                     * command until its result phase is completely drained.  Without
                     * this, a BEh switch or an opposite-bank control access can
                     * retarget a CAh command from DMA3/IRQ10 to DMA2/IRQ11 while
                     * the floppy image layer is still working. */
                    if (pc98_fdc_cmd_owns_interrupt(d->fdc_cmd))
                        pc98_fdc_lock_route(d, bank);

                    /* READ DATA / WRITE DATA / READ DELETED / WRITE DELETED all move
                     * bytes through the 8237.  The DMA channel is fixed by the active
                     * PC-98 FDD interface identity (1 MB -> DMA2, 640 KB -> DMA3);
                     * never infer it from whichever 8237 address register happens to
                     * look programmed. */
                    if (d->fdc_cmd == 0x06u || d->fdc_cmd == 0x05u || d->fdc_cmd == 0x0cu || d->fdc_cmd == 0x09u)
                        pc98_fdc_report_transfer(d);

                    if (d->fdc_cmd == 0x08u) {
                        const int irq = bank ? 11 : 10;
                        picintc(1u << irq);
                        timer_disable(&d->seek_irq_timer[bank]);
                    }

                    if (d->fdc_cmd == 0x08u && pc98_fdc_serve_sis(d, bank)) {
                        pc98_fdc_log_cmd(d, port);
                        d->trace_cmd_n = 0;
                        return; /* generic core remains idle */
                    }

                    /* The wrapper owns SEEK and RECALIBRATE.  Do not feed their
                     * command byte into the generic FDC, otherwise the asynchronous
                     * FDD completion later uses whatever IRQ route happens to be
                     * selected at that future instant. */
                    if (d->fdc_cmd == 0x07u || d->fdc_cmd == 0x0fu) {
                        d->wrapper_seek_cmd  = d->fdc_cmd;
                        d->wrapper_seek_need = (d->fdc_cmd == 0x07u) ? 1u : 2u;
                        d->fdc_in_params     = 1;
                        return;
                    }

                    d->wrapper_seek_cmd  = 0;
                    d->wrapper_seek_need = 0;
                } else if (d->wrapper_seek_need) {
                    /* Parameter byte for a wrapper-owned seek command.  The first
                     * parameter carries drive/head, so make the physical spindle mode
                     * follow that drive before any later media command uses it. */
                    if (d->trace_cmd_n == 2u) {
                        d->fdc->drive = val & 3u;
                        pc98_fdc_density_for_drive(
                            d, !!(d->fdc_mode & PC98_FDC_MODE_FDE), d->fdc->drive);
                    }
                    d->wrapper_seek_need--;
                    if (!d->wrapper_seek_need) {
                        d->fdc_in_params = 0;
                        pc98_fdc_complete_seek(d, bank);
                        pc98_fdc_log_cmd(d, port);
                        d->trace_cmd_n      = 0;
                        d->wrapper_seek_cmd = 0;
                    }
                    return;
                }

                /* All media commands carry drive/head in their first parameter.
                 * Refresh DENSEL at that point, not merely when BEh/04BEh changes, so
                 * a mixed 5.25/3.5 pair and old BIOSes that never use 04BEh get the
                 * correct spindle speed on every command. */
                if (d->trace_cmd_n == 2u && pc98_fdc_cmd_has_drivesel(d->fdc_cmd))
                    pc98_fdc_density_for_drive(
                        d, !!(d->fdc_mode & PC98_FDC_MODE_FDE), val & 3u);

                fdc_write(5, val, d->fdc);

                /* RQM/CB set with DIO/NDM clear means more command parameters.
                 * NDM distinguishes programmed-I/O execution bytes from parameters. */
                d->fdc_in_params = ((fdc_read(4, d->fdc) & 0xf0u) == 0x90u);
                if (!d->fdc_in_params) {
                    /* SPECIFY can update the controller's ND bit as its last
                     * parameter is accepted. Reconcile it with the interface gate. */
                    pc98_fdc_apply_dma_gate(d);
                    pc98_fdc_log_cmd(d, port);
                    d->trace_cmd_n = 0;
                }
                return;
            }
        case 0x94:
        case 0xcc:
            pc98_fdc_trace("ctrl  ", port, val);
            pc98_fdc_ctrl_write(d, port, val);
            return;
        case 0xbe:
            {
                pc98_fdc_trace("mode  ", port, val);
                /* D3:D2 are the SW3-2/SW3-1 DIP inputs and are read-only; only FDE
                 * and PE are writable.  Accepting D2 as well used to invent a
                 * "force motors on" mode out of a switch position. */
                const uint8_t new_mode = val & (PC98_FDC_MODE_FDE | PC98_FDC_MODE_PE);
                const int     old_1mb  = !!(d->fdc_mode & PC98_FDC_MODE_FDE);
                const int     new_1mb  = !!(new_mode & PC98_FDC_MODE_FDE);

                d->fdc_mode = new_mode;
                if (old_1mb != new_1mb)
                    pc98_fdc_density(d, new_1mb);
                pc98_fdc_apply_core_route(d);
                pc98_fdc_apply_dma_gate(d);
                return;
            }
        case 0x04be:
            d->fdc_3mode_dev_sel = (uint8_t) ((val & 0x60) >> 5);
            if ((val & 0x10) && d->fdc_3mode_dev_sel < 2 && fdd_get_flags(d->fdc->fdd[d->fdc_3mode_dev_sel]) && !fdd_is_525(d->fdc->fdd[d->fdc_3mode_dev_sel]))
                d->fdc_3mode_144[d->fdc_3mode_dev_sel] = val & 1;
            /* DENSEL means opposite spindle speeds to 5.25-inch and 3.5-inch
             * dual-RPM mechanisms.  Refresh it even for a select-only write so
             * mixed-form-factor drive pairs cannot inherit each other's RPM. */
            pc98_fdc_density(d, !!(d->fdc_mode & PC98_FDC_MODE_FDE));
            return;
        default:
            return;
    }
}

/* ARTIC at 5Ch-5Fh: 24-bit counter at 307.2 kHz (PC-9800 Technical Data
 * Book, Hardware 1993, p.89).  Word 5Ch = bits 15:0, 5Eh = bits 23:8;
 * 5Fh reads bits 23:16 (UNDOCUMENTED 9801/9821, io_tstmp.txt). */
#define PC98_ARTIC_HZ 307200.0

static void
pc98_artic_reclock(pc98_mb_t *d)
{
    d->artic_ratio = PC98_ARTIC_HZ / cpuclock;
}

static uint32_t
pc98_artic_count(const pc98_mb_t *d)
{
    return (uint32_t) (tsc * d->artic_ratio) & 0x00ffffffu;
}

static uint8_t
pc98_artic_inb(uint16_t port, void *priv)
{
    static const uint8_t sh[4] = { 0u, 8u, 8u, 16u };
    return (uint8_t) (pc98_artic_count((const pc98_mb_t *) priv) >> sh[(port - 0x5cu) & 3u]);
}

static uint16_t
pc98_artic_inw(uint16_t port, void *priv)
{
    const unsigned off = (unsigned) ((port - 0x5cu) >> 1);
    return (uint16_t) (pc98_artic_count((const pc98_mb_t *) priv) >> (off * 8u));
}

static void
pc98_artic_wait(uint16_t port, uint8_t val, void *priv)
{
    const pc98_mb_t *d = (const pc98_mb_t *) priv;
    (void) port;
    (void) val;
    /* cpu_pc98_io_wait() supplies the baseline ~1.2 us C-BUS I/O wait on 486
     * boards; add extra clocks if the guest programs a longer 045Fh wait. */
    if (d && PC98_MODEL_IS_486(d->model) && (d->wait_5f_ctrl & 1u)) {
        const unsigned clocks = (unsigned) (d->wait_5f_ctrl >> 1);
        if (clocks > 20u)
            cpu_bus_stall((int) (clocks - 20u));
    }
}

static uint8_t
pc98_wait_5f_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_mb_t *) priv)->wait_5f_ctrl;
}

static void
pc98_wait_5f_out(uint16_t port, uint8_t val, void *priv)
{
    (void) port;
    ((pc98_mb_t *) priv)->wait_5f_ctrl = val;
}

static uint8_t
pc98_dma_speed_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_mb_t *) priv)->dma_speed_ctrl;
}

static void
pc98_dma_speed_out(uint16_t port, uint8_t val, void *priv)
{
    (void) port;
    ((pc98_mb_t *) priv)->dma_speed_ctrl = val;
}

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
pc98_rtc_tp_tick(void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    if (d->rtc_tp_cur_ns == 0)
        return;
    timer_advance_u64(&d->rtc_tp_timer, (uint64_t) ((double) d->rtc_tp_cur_ns * (double) TIMER_USEC / 1000.0));
    if (d->cal_irq_ctrl & 1u)
        picint(1u << 15);
}

/* Reprogram the timing pulse generator after a command strobe. */
static void
pc98_rtc_tp_update(pc98_mb_t *d)
{
    if (d->rtc.tp_period_ns == d->rtc_tp_cur_ns)
        return;
    d->rtc_tp_cur_ns = d->rtc.tp_period_ns;
    if (d->rtc_tp_cur_ns == 0)
        timer_disable(&d->rtc_tp_timer);
    else
        timer_on_auto(&d->rtc_tp_timer, (double) d->rtc_tp_cur_ns / 1000.0);
}

static void
rtc_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    d->rtc_ctrl = val;
    pc98_rtc_write(&d->rtc, &d->nvr, val);
    pc98_rtc_tp_update(d);
}

static uint8_t
rtc_ext_mode_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_mb_t *) priv)->rtc_ext_mode;
}

static void
rtc_ext_mode_out(uint16_t port, uint8_t val, void *priv)
{
    (void) port;
    ((pc98_mb_t *) priv)->rtc_ext_mode = val & 0x10u;
}

static uint8_t
cal_irq_in(uint16_t port, void *priv)
{
    const pc98_mb_t *d = (const pc98_mb_t *) priv;
    (void) port;
    if ((d->model == PC98_MODEL_BX4) && !(d->mbcfg_regs[0xb1] & 1u))
        return 0xff;
    picintc(1u << 15);
    return d->cal_irq_ctrl;
}

static void
cal_irq_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    if ((d->model == PC98_MODEL_BX4) && !(d->mbcfg_regs[0xb1] & 1u))
        return;
    d->cal_irq_ctrl = val;
    if (!(val & 1u))
        picintc(1u << 15);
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

static char *
pc98_sdip_filename(pc98_model_t model)
{
    switch (model) {
        case PC98_MODEL_BX4: return (pc98_board_variant == PC98_VARIANT_XE10) ? "pc9821xe10.sdip" : "pc9801bx4.sdip";
        case PC98_MODEL_DA:  return "pc9801da.sdip";
        case PC98_MODEL_AP2: return "pc9821ap2.sdip";
        default:            return "pc9801vx.sdip";
    }
}

/* DA 861Eh bit5=0 removes the 128KB at 80000h-9FFFFh: the real machine
 * reads/writes it as absent (DAMAP LOW 0/32), while bit5=1 maps it as the
 * top 128KB of the 640KB base (32/32).  Reads return open-bus FFh and writes
 * are discarded, which is how the 86Box memory core exposes an absent range. */
static uint8_t
pc98_da_ram_hole_read_b(uint32_t addr, void *priv)
{
    (void) addr;
    (void) priv;
    return 0xffu;
}

static uint16_t
pc98_da_ram_hole_read_w(uint32_t addr, void *priv)
{
    (void) addr;
    (void) priv;
    return 0xffffu;
}

static uint32_t
pc98_da_ram_hole_read_l(uint32_t addr, void *priv)
{
    (void) addr;
    (void) priv;
    return 0xffffffffu;
}

static void
pc98_da_ram_hole_write_b(uint32_t addr, uint8_t val, void *priv)
{
    (void) addr;
    (void) val;
    (void) priv;
}

static void
pc98_da_ram_hole_write_w(uint32_t addr, uint16_t val, void *priv)
{
    (void) addr;
    (void) val;
    (void) priv;
}

static void
pc98_da_ram_hole_write_l(uint32_t addr, uint32_t val, void *priv)
{
    (void) addr;
    (void) val;
    (void) priv;
}

static void
pc98_da_ram_hole_update(pc98_mb_t *d)
{
    if (d->model != PC98_MODEL_DA || d->da_ram_hole.size == 0)
        return;
    if (d->sdip[2] & 0x20u)
        mem_mapping_disable(&d->da_ram_hole);
    else
        mem_mapping_enable(&d->da_ram_hole);
}

/* DA software DIP and strap bytes.
 *
 * 841Eh bit 0, 851Eh bit 4 and 861Eh bit 7 are odd-parity bits.  The
 * DA boot ROM at 0xE0155 checks 861Eh; if its parity is even it writes
 * 841Eh=7Fh, 851Eh=E3h and 861Eh=7Fh, resetting the whole set.  Setup
 * writes the parity bit itself, so keep the bytes exactly as the guest
 * wrote them and do not synthesize parity on read: a raw write with bad
 * parity must survive until the next boot, just as on the real machine.
 *
 * 861Eh bit 5 selects the internal RAM size: 1 = 640KB base, 0 = 512KB
 * base (real-machine POST, 2026-12-09).  The boot ROM reads 7FDBh bit 6
 * before choosing its memory table; the emulated DA mirrors the switch by
 * leaving 80000h-9FFFFh unmapped when bit 5 is clear.
 *
 * 881Eh is a read-only strap on the DA: the real machine returns FFh
 * and ignores writes, so the 26K IRQ stays fixed at INT5/IRQ12.  The
 * YM2203 status bit 7 seen in SNDIRQ is its BUSY flag, not an IRQ flag.
 * 8B1Eh is likewise not touched by the IPL or the 26K sound ROM; do not
 * attach behavior that firmware cannot see.
 */
static void
pc98_sdip_translate(pc98_mb_t *d)
{
    const unsigned old_bank = pc98_fdc_selected_bank(d);

    if (d->model == PC98_MODEL_DA) {
        /* The DA decodes 841Eh/851Eh/861Eh as its three software-DIP
         * bytes and stores 881Eh/8B1Eh as two more.  It has no bank latch.
         * dsw1 bit 0 is the physical display-type switch and reads as the
         * DA high-resolution default; 841Eh bit 0 is parity, not SW1-1.
         * 861Eh bit 0/1 have the opposite polarity to 86Box's dsw3 FDD
         * mode bits.  861Eh bit 5 is the internal-RAM-space switch; it
         * drives dsw3 bit 5 inverted so 7FDBh bit 6 reads 0 for 640KB
         * (real DADIP 02h) and 1 for 512KB.  Bit 7 is parity, not SW3-8. */
        d->dsw1 = (uint8_t) ((d->sdip[0] & 0xfeu) | 1u);
        d->dsw2 = (uint8_t) (d->sdip[1] & 0xefu);
        d->dsw3 = (uint8_t) (((~d->sdip[2]) & 0x23u) | (d->sdip[2] & 0x1cu));
        pc98_da_ram_hole_update(d);
    } else {
        d->dsw1 = d->sdip[0] | 1u;
        d->dsw2 = (uint8_t) (d->sdip[1] & 0xefu);
        /* 871Eh bit 5 is the AP2 board's sound-presence strap.  Do not
         * derive PPI 31h bit 4 from it: the AP2 firmware treats that
         * input as "onboard sound present" and re-enables the sound
         * function in A3FEAh on every cold boot, so Setup's
         * "use no sound" choice cannot survive a reboot.  Keep 871Eh
         * itself untouched; only the derived strap is held low. */
        if (d->model != PC98_MODEL_AP2)
            d->dsw2 |= (uint8_t) ((d->sdip[3] & 0x20u) >> 1);
        d->dsw3 = ((d->sdip[2] & 3u) ^ 1u) | (d->sdip[2] & 0x7cu);
    }
    if (pc98_fdc_selected_bank(d) != old_bank) {
        pc98_fdc_apply_core_route(d);
        pc98_fdc_apply_dma_gate(d);
    }
    if (d->video) {
        /* The DA setup table is explicit: SW2-8 ON = GDC 5 MHz, and the
         * factory byte 851Eh=8Ah has bit 7 set while the setup screen shows
         * 5 MHz.  BX4 keeps the inverted convention of its own image. */
        if (d->model == PC98_MODEL_DA)
            d->video->graph_clock_fast = (d->dsw2 & 0x80u) != 0;
        else
            d->video->graph_clock_fast = !(d->dsw2 & 0x80u);
        /* Front-bank SDIP 8E1Eh bit 2 maps the CG backup RAM over 56xx/57xx. */
        if (d->model == PC98_MODEL_AP2)
            pc9801_video_set_cg_backup(d->video_dev, (d->sdip[10] & 0x04u) != 0);
    }
}

static void
pc98_sdip_save(const pc98_mb_t *d);

static int
pc98_sdip_load(pc98_mb_t *d)
{
    uint8_t image[sizeof(d->sdip)];
    const size_t size = (d->model == PC98_MODEL_DA) ? PC98_DA_SDIP_SIZE
                                                    : sizeof(d->sdip);
    char *path = pc98_sdip_filename(d->model);

    memset(d->sdip, 0xff, sizeof(d->sdip));
    FILE *f = nvr_fopen(path, "rb");
    if (!f)
        return 0;

    const size_t got = fread(image, 1, size, f);
    const int valid = (got == size) && (fgetc(f) == EOF);
    fclose(f);
    if (!valid) {
        pclog("[PC98] %s: invalid software-DIP image, using defaults\n", path);
        (void) remove(nvr_path(path));
        return 0;
    }
    memcpy(d->sdip, image, size);
    pc98_sdip_translate(d);
    return 1;
}

static void
pc98_sdip_save(const pc98_mb_t *d)
{
    FILE *f = nvr_fopen(pc98_sdip_filename(d->model), "wb");
    if (!f)
        return;
    /* A DA image is the five raw bytes, not the BX4 24-byte bank image. */
    const size_t size = (d->model == PC98_MODEL_DA) ? PC98_DA_SDIP_SIZE
                                                   : sizeof(d->sdip);
    (void) fwrite(d->sdip, 1, size, f);
    fclose(f);
}

static int
pc98_sdip_da_offset(uint16_t port)
{
    switch (port) {
        case 0x841e: return 0; /* software DIP 1 */
        case 0x851e: return 1; /* software DIP 2 */
        case 0x861e: return 2; /* software DIP 3 */
        case 0x881e: return 3; /* stored, no parity bit */
        case 0x8b1e: return 4; /* stored, no parity bit */
        default:     return -1;
    }
}

static uint8_t
pc98_sdip_in(uint16_t port, void *priv)
{
    pc98_mb_t *d = priv;
    if (d->model == PC98_MODEL_DA) {
        const int offset = pc98_sdip_da_offset(port);

        if (offset < 0)
            return 0xffu;
        switch (offset) {
            case 0:
                /* 841Eh bit 1 is the sound-BIOS disable latch, but the DA
                 * does not read that latch back: real-machine DADIP sees
                 * bit 1 set whether Setup has the ROM enabled or cut off
                 * (2026-12-09).  Keep the stored bit for the 26K mapping
                 * and force the readback high.  Keep the stored parity
                 * bit: the DA does not synthesize it on read, and the boot
                 * ROM resets all three SDIP bytes when 861Eh carries bad
                 * parity.  Masking bit 0 here made a valid 841Eh=7Fh read
                 * back as 7Eh (even parity) and triggered that reset. */
                return (uint8_t) (d->sdip[offset] | 0x02u);
            case 1:
            case 2:
                return d->sdip[offset];
            case 3:
                /* 881Eh is a read-only strap on the DA: the real machine
                 * always returns FFh and DA881E writes have no effect. */
                return 0xffu;
            case 4:
                /* The DA hard-wires 8B1Eh to F2h (bit 6 = ROM BASIC
                 * present) and ignores writes; keep the readback stable
                 * even if an older five-byte image stored something else. */
                return 0xf2u;
            default:
                return d->sdip[offset];
        }
    }
    return d->sdip[d->sdip_bank * 12u + ((port >> 8) - 0x84u)];
}

static void
pc98_sdip_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = priv;
    if (d->model == PC98_MODEL_DA) {
        const int offset = pc98_sdip_da_offset(port);
        if (offset < 0)
            return;
        /* 881Eh and 8B1Eh are read-only straps on the DA.  881Eh
         * always reads FFh (DA881E has no effect); 8B1Eh is likewise
         * not writable.  Do not let the guest change the stored byte. */
        if (offset == 3 || offset == 4)
            return;
        /* Store the byte exactly as written, including its odd-parity bit.
         * The real DA does not synthesize parity on read: a guest that
         * writes bad parity persists it, and the boot ROM resets all three
         * SDIP bytes when 861Eh fails its check.  BIOS Setup supplies the
         * correct parity itself. */
        if (d->sdip[offset] == val)
            return;
        d->sdip[offset] = val;
        if (offset == 0)
            pc98_26k_set_internal_bios(!(val & 0x02u));
        pc98_sdip_translate(d);
        pc98_sdip_save(d);
        return;
    }
    if (port == 0x8f1f) {
        if (val == 0x80u || val == 0xc0u)
            d->sdip_bank = (val >> 6) & 1u;
    } else {
        const unsigned offset = d->sdip_bank * 12u + ((port >> 8) - 0x84u);
        if (d->sdip[offset] == val)
            return;
        d->sdip[offset] = val;
        pc98_sdip_translate(d);
        /* Persist guest writes, including setup followed by an immediate
         * reset. No firmware bytes or synthesized parity are supplied. */
        pc98_sdip_save(d);
    }
}

static uint8_t
pc98_display_frequency_in(uint16_t port, void *priv)
{
    (void) port;
    return ((pc98_mb_t *) priv)->display_frequency;
}

static void
pc98_display_frequency_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    /* Later PC-98 monitor-frequency selector. Bits 0..1 are writable;
     * bit 7 stays low. */
    d->display_frequency = val & 3u;
    pc9801_video_set_display_freq(d->video_dev, d->display_frequency);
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
static int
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

/*
 * BX4 DRAM row controller, 0530h (index) / 0531h (data).  No NEC
 * documentation; this follows the ITF's own use of it:
 *
 *   index n (0..9)     first MiB decoded by row n
 *   index 80h | n      last MiB decoded by row n
 *
 * The DRAM at the bottom of memory is not decoded by the rows.  At power-on
 * it is decoded flat and every address above it wraps back into it: the
 * ITF's first pass (F800:0B1B) writes zeros at 2, 4, 8 and 16 MiB and a
 * signature at 0, and takes the size from where the signature reappears.
 * F800:1211 then empties every row (start 7Eh, end 00h) and sizes the rows
 * one at a time above that memory: it sets row n's start just above what is
 * already found and its end to FEh (F800:0C12), repeats the alias test from
 * the row's start, and writes the end that matches (F800:0D60, ends +01h,
 * +03h, +07h, +0Fh for 2, 4, 8 and 16 MiB, table F800:0A0D).  A row that
 * finds no DRAM is left empty.  So a row wraps inside its DRAM bank, and
 * space no row decodes reads FFh.  The ITF later saves the registers in CG
 * backup RAM (F800:0DBA) and restores them on a warm boot (F800:0A69).
 * Without the wrap, the zeros the ITF expects past the end of RAM read FFh
 * and POST printed MEMORY ERROR at the first probe above RAM.
 *
 * The real bank sizes depend on the fitted SIMMs, which the machine
 * configuration does not describe, so the installed RAM is laid out as the
 * largest power-of-two bank up to 16 MiB at the bottom, then further
 * power-of-two banks up to 16 MiB, largest first, each in 86Box's RAM array
 * right after the previous one.  While the rows map those banks back to back
 * (the normal state after POST) the ordinary flat RAM mapping stays in
 * place; otherwise a decoding mapping replaces it from 1 MiB to 256 MiB.
 * It reaches past the 64 MiB maximum because the ITF probes a row up to its
 * start + 16 MiB while the row's end is still FEh: with 64 MiB the last row
 * starts at 48 MiB and is probed at 64 MiB, and a mapping that stopped there
 * read FFh and POST printed MEMORY ERROR 0004000000.
 */
#define PC98_SIMM_MAX_BANK 0x01000000u
#define PC98_SIMM_TOP      ((PC98_SIMM_EXEC_MAPS + 1u) << 20)

static uint32_t
pc98_simm_pow2_floor(uint32_t v)
{
    uint32_t p = PC98_SIMM_MAX_BANK;

    while (p > v)
        p >>= 1;
    return p;
}

static void
pc98_simm_layout(pc98_mb_t *d)
{
    const uint32_t total = (uint32_t) mem_size << 10;
    uint32_t       base;
    uint32_t       left;

    d->simm_fixed = pc98_simm_pow2_floor(total);
    base          = d->simm_fixed;
    left          = total - d->simm_fixed;
    d->simm_banks = 0;
    while ((left >= 0x00100000u) && (d->simm_banks < PC98_SIMM_ROWS)) {
        const uint32_t size = pc98_simm_pow2_floor(left);

        d->simm_bank_base[d->simm_banks] = base;
        d->simm_bank_size[d->simm_banks] = size;
        d->simm_banks++;
        base += size;
        left -= size;
    }
}

/* The rows the RAM layout implies: each bank decoded once, back to back. */
static void
pc98_simm_set_flat(pc98_mb_t *d)
{
    for (unsigned n = 0; n < PC98_SIMM_ROWS; n++) {
        if (n < d->simm_banks) {
            d->simm_start[n] = (uint8_t) (d->simm_bank_base[n] >> 20);
            d->simm_end[n]   = (uint8_t) (((d->simm_bank_base[n] + d->simm_bank_size[n]) >> 20) - 1u);
        } else {
            d->simm_start[n] = 0x7eu;
            d->simm_end[n]   = 0x00u;
        }
    }
}

static int
pc98_simm_is_flat(const pc98_mb_t *d)
{
    /* Unpopulated rows do not decode RAM, regardless of their register values. */
    for (unsigned n = 0; n < d->simm_banks; n++) {
        const uint8_t base_mib = (uint8_t) (d->simm_bank_base[n] >> 20);
        const uint8_t last_mib = (uint8_t) (((d->simm_bank_base[n] + d->simm_bank_size[n]) >> 20) - 1u);

        if (d->simm_start[n] != base_mib)
            return 0;
        /* The ITF writes inclusive last_mib during sizing, then saves and
         * restores last_mib + 1 via CG backup RAM on subsequent boots. */
        if ((d->simm_end[n] != last_mib) && (d->simm_end[n] != (uint8_t) (last_mib + 1u)))
            return 0;
    }
    return 1;
}

/* Byte of the 57xxh CG backup RAM cell that the ITF reaches with code
 * 57h:lo at port A1h/A3h and line/LR value a5 at port A5h. */
static uint32_t
pc98_simm_cg57_index(uint8_t lo, uint8_t a5)
{
    return 0x1000u + ((uint32_t) lo << 5) + ((uint32_t) (a5 & 0x0fu) << 1) + (((a5 >> 5) & 1u) ^ 1u);
}

static int pc98_onboard_ide_present(unsigned bank);

/* Backup RAM index of byte off of the ESCD, for its first 1792 bytes: CG
 * 5610h-567Fh lines 20h-2Fh (bank 0 offset 03EBh). */
#define PC98_ESCD_LOW_SIZE 0x0700u
#define PC98_ESCD_INDEX(off) (0x0200u + (((off) >> 4) << 5) + (((off) & 0x0fu) << 1))

/* Have the ITF build the ESCD again: it does so when the length is 0. */
static void
pc98_escd_empty(pc98_mb_t *d)
{
    d->video->backup_ram[PC98_ESCD_INDEX(0u)] = 0x00u;
    d->video->backup_ram[PC98_ESCD_INDEX(1u)] = 0x00u;
    d->video->backup_ram_dirty                = true;
}

/*
 * On every reset the ITF (F800:0A3B) restores the row registers from the CG
 * backup RAM, unless CG 5772h line 27h is 00h, in which case it sizes the
 * DRAM again (F800:0B1B).  It takes the memory size from the backup RAM too
 * (CG 5771h lines 2Dh-2Fh, F800:0EBD), without testing it.  The saved rows
 * are only valid for the SIMMs that were fitted when they were written, so
 * a backup RAM image from another memory size made POST report that size:
 * with 64 MiB saved and 32 MiB configured it reported 64 MiB, two rows of
 * which decode no DRAM.  Ask for a new sizing pass when the saved rows do
 * not describe the current layout.
 *
 * The rows are saved as start/end pairs from 5772h line 28h: two rows in
 * 5772h, then four each in 5773h and 5774h from line 20h (F800:0A8C).  The
 * saved end is exclusive.  The ITF sizes the first six rows only (F800:0C04),
 * and a row that finds no DRAM is left empty, starting where the DRAM found
 * so far ends.  With 2, 4, 8 or 16 MiB every row is empty and that start
 * address is the only record of the size the rows were made for.
 */
static void
pc98_simm_check_saved(pc98_mb_t *d)
{
    uint8_t *bram = d->video ? d->video->backup_ram : NULL;
    uint8_t  lo   = 0x72u;
    uint8_t  a5   = 0x28u;
    int      ok   = 1;

    if (!bram)
        return;
    if (!bram[pc98_simm_cg57_index(0x72u, 0x27u)])
        return; /* sizing already requested */

    for (unsigned n = 0; n < PC98_SIMM_ROWS; n++) {
        const uint8_t start = bram[pc98_simm_cg57_index(lo, a5)];
        const uint8_t end   = bram[pc98_simm_cg57_index(lo, (uint8_t) (a5 + 2u))];

        if (n < d->simm_banks) {
            const uint8_t base_mib = (uint8_t) (d->simm_bank_base[n] >> 20);
            const uint8_t last_mib = (uint8_t) (((d->simm_bank_base[n] + d->simm_bank_size[n]) >> 20) - 1u);

            if ((start != base_mib) || ((end != last_mib) && (end != (uint8_t) (last_mib + 1u))))
                ok = 0;
        } else if ((n == d->simm_banks) && (n < PC98_SIMM_SIZED_ROWS)) {
            if ((start != (uint8_t) (mem_size >> 10)) || (end > start))
                ok = 0;
        } else if ((start != 0x7eu) && (end > start))
            ok = 0;

        a5 += 4u;
        if ((n == 1u) || (n == 5u)) {
            lo++;
            a5 = 0x20u;
        }
    }

    if (!ok) {
        pc98_log("[PC98] saved DRAM rows do not match %d KB, requesting sizing\n", mem_size);
        bram[pc98_simm_cg57_index(0x72u, 0x27u)] = 0x00u;
        pc98_escd_empty(d); /* it lists the memory ranges too */
    }
}

/*
 * The ITF lists the system board's own resources for plug and play in slot 0
 * of the ESCD (F800:1D67-2192), which the backup RAM keeps.  It reuses the
 * saved one on every boot, unless it is empty or the setup program was
 * entered (F800:1D34).  On the real board only the setup program and the
 * drives change those resources; here the configuration does too, and a
 * saved ESCD went on reserving what was removed, or left out what was added:
 *   - the 2nd CCU: 238h-23Fh (F800:1F5D) and IRQ 5 (F800:1E85), listed if the
 *     setup program's item (bit 3 of CG 5620h line 0Ch) is set.  The ITF does
 *     not look at the 063Dh strap here, and the menu hides the item when the
 *     strap is clear, so first set the item to not used if COM4 is disabled;
 *   - the built-in sound: its IRQ and DMA channel, 0F40h-0F49h and others
 *     (F800:1E4E, 1F3B), listed if its codec answers and the setup program
 *     has it enabled (bit 1 of CG 5620h line 04h clear);
 *   - IRQ 9 (F800:1E43), listed if an onboard IDE bank has a device.
 * Empty the ESCD if it does not match.  pc98_simm_check_saved() does so for
 * the memory ranges.
 */
#define PC98_CG5620_LINE_04 0x0409u
#define PC98_CG5620_LINE_0C 0x0419u

static void
pc98_escd_check_saved(pc98_mb_t *d)
{
    uint8_t *bram    = d->video ? d->video->backup_ram : NULL;
    int      has_ccu = 0;
    int      has_snd = 0;
    int      has_ide = 0;

    if (bram == NULL)
        return;

    if ((pc98_board_variant == PC98_VARIANT_XE10) && !pc98_has_ccu2() &&
        (bram[PC98_CG5620_LINE_0C] != 0xffu) && (bram[PC98_CG5620_LINE_0C] & 0x08u)) {
        bram[PC98_CG5620_LINE_0C] &= (uint8_t) ~0x08u;
        d->video->backup_ram_dirty = true;
    }

#define ESCD_B(off) bram[PC98_ESCD_INDEX(off)]
#define ESCD_W(off) ((unsigned) ESCD_B(off) | ((unsigned) ESCD_B((off) + 1u) << 8))
    if ((ESCD_W(0u) == 0u) || (ESCD_B(2u) != 'A') || (ESCD_B(3u) != 'C') ||
        (ESCD_B(4u) != 'F') || (ESCD_B(5u) != 'G'))
        return; /* empty or never written: the ITF builds it */

    /* Slot 0: its length, 10 more header bytes, then functions, each a word
     * with the length of the rest, two bytes, the flags of the lists that
     * follow (bit 1 memory, 2 IRQ, 3 DMA, 4 I/O ports) and those lists.  Bit
     * 7 of an entry's first byte says that another entry follows. */
    const unsigned slot_end = 12u + ESCD_W(12u);
    unsigned       func     = 24u;

    while ((slot_end <= PC98_ESCD_LOW_SIZE) && ((func + 5u) <= slot_end) && (ESCD_W(func) != 0u)) {
        static const uint8_t entry_size[4] = { 7, 2, 2, 3 };
        const unsigned       func_end      = func + 2u + ESCD_W(func);
        const uint8_t        flags         = ESCD_B(func + 4u);
        unsigned             pos           = func + 5u;

        if (func_end > slot_end)
            break;
        for (unsigned list = 0; list < 4u; list++) {
            int more = (flags >> (list + 1u)) & 1;

            while (more && ((pos + entry_size[list]) <= func_end)) {
                const uint8_t first = ESCD_B(pos);

                if ((list == 1u) && ((first & 0x0fu) == 9u))
                    has_ide = 1;
                else if ((list == 3u) && (ESCD_W(pos + 1u) == 0x0238u))
                    has_ccu = 1;
                else if ((list == 3u) && (ESCD_W(pos + 1u) == 0x0f40u))
                    has_snd = 1;
                more = first & 0x80u;
                pos += entry_size[list];
            }
        }
        func = func_end;
    }
#undef ESCD_W
#undef ESCD_B

    const int want_ccu = !!(bram[PC98_CG5620_LINE_0C] & 0x08u);
    const int want_snd = (sound_card_current[0] == SOUND_INTERNAL) && !(bram[PC98_CG5620_LINE_04] & 0x02u);
    const int want_ide = pc98_onboard_ide_present(0) || pc98_onboard_ide_present(1);

    if ((has_ccu != want_ccu) || (has_snd != want_snd) || (has_ide != want_ide)) {
        pc98_log("[PC98] saved ESCD does not match the board (CCU %d/%d, sound %d/%d, IDE %d/%d), emptying it\n",
                 has_ccu, want_ccu, has_snd, want_snd, has_ide, want_ide);
        pc98_escd_empty(d);
    }
}

static uint8_t *pc98_simm_ptr(const pc98_mb_t *d, uint32_t addr);

static void
pc98_simm_update(pc98_mb_t *d)
{
    /* At power-on only the fixed DRAM answers, wrapping above itself. */
    const int decode = d->simm_reset || !pc98_simm_is_flat(d);

    if (decode != d->simm_decoding) {
        d->simm_decoding = decode;
        if (decode) {
            if (d->simm_fixed > 0x00100000u)
                mem_mapping_set_addr(&ram_high_mapping, 0x00100000u, d->simm_fixed - 0x00100000u);
            else
                mem_mapping_disable(&ram_high_mapping);
            mem_mapping_enable(&d->simm_map);
        } else {
            const uint32_t total = (uint32_t) mem_size << 10;
            mem_mapping_disable(&d->simm_map);
            if (total > 0x00100000u)
                mem_mapping_set_addr(&ram_high_mapping, 0x00100000u, total - 0x00100000u);
            else
                mem_mapping_disable(&ram_high_mapping);
        }
    }
    /* Row boundaries and bank wraps are MiB-aligned. Keep direct pointers
       for each decoded MiB so instruction fetches and page-table walks use
       the same RAM as the handlers, including during non-flat decoding. */
    for (unsigned n = 0; n < PC98_SIMM_EXEC_MAPS; n++) {
        mem_mapping_t *map = &d->simm_exec[n];
        uint8_t *p = (decode && d->simm_fixed) ? pc98_simm_ptr(d, (n + 1u) << 20) : NULL;

        if (p) {
            if (map->exec != p)
                mem_mapping_set_exec(map, p);
            if (!map->enable)
                mem_mapping_enable(map);
        } else if (map->enable)
            mem_mapping_disable(map);
    }
    flushmmucache();
}

static uint8_t *
pc98_simm_ptr(const pc98_mb_t *d, uint32_t addr)
{
    const uint32_t mib = addr >> 20;

    if (addr < d->simm_fixed)
        return &ram[addr];
    if (d->simm_reset)
        return &ram[addr & (d->simm_fixed - 1u)];
    for (unsigned n = 0; n < d->simm_banks; n++) {
        if ((mib >= d->simm_start[n]) && (mib <= d->simm_end[n])) {
            const uint32_t off = (addr - ((uint32_t) d->simm_start[n] << 20)) % d->simm_bank_size[n];
            return &ram[d->simm_bank_base[n] + off];
        }
    }
    return NULL;
}

static uint8_t
pc98_simm_rb(uint32_t addr, void *priv)
{
    const uint8_t *p = pc98_simm_ptr((const pc98_mb_t *) priv, addr);
    return p ? *p : 0xffu;
}

static uint16_t
pc98_simm_rw(uint32_t addr, void *priv)
{
    return (uint16_t) (pc98_simm_rb(addr, priv) | ((uint16_t) pc98_simm_rb(addr + 1u, priv) << 8));
}

static uint32_t
pc98_simm_rl(uint32_t addr, void *priv)
{
    return (uint32_t) pc98_simm_rw(addr, priv) | ((uint32_t) pc98_simm_rw(addr + 2u, priv) << 16);
}

static void
pc98_simm_wb(uint32_t addr, uint8_t val, void *priv)
{
    uint8_t *p = pc98_simm_ptr((const pc98_mb_t *) priv, addr);
    if (p)
        *p = val;
}

static void
pc98_simm_ww(uint32_t addr, uint16_t val, void *priv)
{
    pc98_simm_wb(addr, (uint8_t) val, priv);
    pc98_simm_wb(addr + 1u, (uint8_t) (val >> 8), priv);
}

static void
pc98_simm_wl(uint32_t addr, uint32_t val, void *priv)
{
    pc98_simm_ww(addr, (uint16_t) val, priv);
    pc98_simm_ww(addr + 2u, (uint16_t) (val >> 16), priv);
}

static uint8_t
pc98_simm_in(uint16_t port, void *priv)
{
    const pc98_mb_t *d   = (const pc98_mb_t *) priv;
    const unsigned   row = d->simm_index & 0x7fu;

    if (port == 0x0530)
        return d->simm_index;
    if (row >= PC98_SIMM_ROWS)
        return 0xffu;
    return (d->simm_index & 0x80u) ? d->simm_end[row] : d->simm_start[row];
}

static void
pc98_simm_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t     *d   = (pc98_mb_t *) priv;
    const unsigned row = d->simm_index & 0x7fu;

    if (port == 0x0530) {
        d->simm_index = val;
        return;
    }
    if (row >= PC98_SIMM_ROWS)
        return;
    if (d->simm_index & 0x80u)
        d->simm_end[row] = val;
    else
        d->simm_start[row] = val;
    d->simm_reset = 0;
    pc98_simm_update(d);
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

    pc9801_video_memsw_commit(d->video_dev);
    d->bx4_cpu_mode_reset = 0;

    pc98_log("[PC98] CPU reset via F0h (SHUT0=%u SHUT1=%u)\n",
          !!(d->sys_port_c & PC98_SYS_C_SHUT0),
          !!(d->sys_port_c & PC98_SYS_C_SHUT1));

    /* With SHUT0 set the reset is a restart rather than a return from
     * protected mode, and the firmware boots from scratch.  The onboard IDE
     * BIOS then expects its drives in their power-on state (see
     * pc9821ap_ide_restart()); the protected-mode returns all clear SHUT0
     * first, and they must leave the drives alone. */
    if (d->sys_port_c & PC98_SYS_C_SHUT0)
        pc9821ap_ide_restart();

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
    pc98_fdc_logged              = 0;
    pc98_dma_logged              = 0;
    pc98_firmware_memsize_logged = 0;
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
static int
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

    return 0x40;
}

static void
pc98_install_io(pc98_mb_t *d)
{
    /* System PPI: odd byte lane */
    for (uint16_t p = 0x31; p <= 0x37; p += 2)
        io_sethandler(p, 1, ppi_sys_in, NULL, NULL, ppi_sys_out, NULL, NULL, d);

    /* RS-232 8251: even byte lane.  Disabling COM1 in the Ports settings
     * removes the interface, so 30h/32h float like an empty bus. */
    if (d->rs_enabled) {
        io_sethandler(0x30, 1, usart_rs_in, NULL, NULL, usart_rs_out, NULL, NULL, d);
        io_sethandler(0x32, 1, usart_rs_in, NULL, NULL, usart_rs_out, NULL, NULL, d);
        if (d->model == PC98_MODEL_BX4) {
            io_sethandler(0x34, 1, pc98_rs_ext_irq_in, NULL, NULL, pc98_rs_ext_irq_out, NULL, NULL, d);
            for (uint16_t p = 0x0130; p <= 0x013a; p += 2)
                io_sethandler(p, 1, pc98_rs_fifo_in, NULL, NULL, pc98_rs_fifo_out, NULL, NULL, d);
        }
    }

    /* Printer PPI even, keyboard USART odd. */
    for (uint16_t p = 0x40; p <= 0x46; p += 2)
        io_sethandler(p, 1, ppi_prn_in, NULL, NULL, ppi_prn_out, NULL, NULL, d);
    io_sethandler(0x41, 1, usart_kbd_in, NULL, NULL, usart_kbd_out, NULL, NULL, d);
    io_sethandler(0x43, 1, usart_kbd_in, NULL, NULL, usart_kbd_out, NULL, NULL, d);

    io_sethandler(0x20, 1, NULL, NULL, NULL, rtc_out, NULL, NULL, d);
    if (PC98_MODEL_IS_486(d->model)) {
        io_sethandler(0x22, 1, rtc_ext_mode_in, NULL, NULL, rtc_ext_mode_out, NULL, NULL, d);
        io_sethandler(0x0128, 1, cal_irq_in, NULL, NULL, cal_irq_out, NULL, NULL, d);
    }
    for (uint16_t p = 0x21; p <= 0x29; p += 2)
        io_sethandler(p, 1, NULL, NULL, NULL, dma_page_out, NULL, NULL, d);
    for (uint16_t p = 0x50; p <= 0x56; p += 2)
        io_sethandler(p, 1, NULL, NULL, NULL, nmi_ff_out, NULL, NULL, d);

    pc98_artic_reclock(d);
    io_sethandler(0x5c, 4, pc98_artic_inb, pc98_artic_inw, NULL, NULL, NULL, NULL, d);
    io_sethandler(0x5f, 1, pc98_artic_inb, NULL, NULL, pc98_artic_wait, NULL, NULL, d);
    io_sethandler(0x64, 1, NULL, NULL, NULL, vrtc_clear_out, NULL, NULL, d);

    /* PIT shares 70h-7fh with display/GRCG on the opposite byte lane. */
    for (uint16_t p = 0x71; p <= 0x77; p += 2)
        io_sethandler(p, 1, pit_in, NULL, NULL, pit_out, NULL, NULL, d);
    for (uint16_t p = 0x3fd9; p <= 0x3fdf; p += 2)
        io_sethandler(p, 1, pit_in, NULL, NULL, pit_out, NULL, NULL, d);

    io_sethandler(0x90, 1, fdc_in, NULL, NULL, NULL, NULL, NULL, d);
    io_sethandler(0x92, 1, fdc_in, NULL, NULL, fdc_out, NULL, NULL, d);
    io_sethandler(0x94, 1, fdc_in, NULL, NULL, fdc_out, NULL, NULL, d);
    io_sethandler(0xbe, 1, fdc_in, NULL, NULL, fdc_out, NULL, NULL, d);
    io_sethandler(0xc8, 1, fdc_in, NULL, NULL, NULL, NULL, NULL, d);
    io_sethandler(0xca, 1, fdc_in, NULL, NULL, fdc_out, NULL, NULL, d);
    io_sethandler(0xcc, 1, fdc_in, NULL, NULL, fdc_out, NULL, NULL, d);
    io_sethandler(0x04be, 1, fdc_in, NULL, NULL, fdc_out, NULL, NULL, d);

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
    if (d->model == PC98_MODEL_DA) {
        /* Three software-DIP bytes plus the stored 881Eh/8B1Eh; the DA
         * has no bank latch (bauxite wiki, Undoc2 io_sdip.txt). */
        io_sethandler(0x841e, 1, pc98_sdip_in, NULL, NULL, pc98_sdip_out, NULL, NULL, d);
        io_sethandler(0x851e, 1, pc98_sdip_in, NULL, NULL, pc98_sdip_out, NULL, NULL, d);
        io_sethandler(0x861e, 1, pc98_sdip_in, NULL, NULL, pc98_sdip_out, NULL, NULL, d);
        io_sethandler(0x881e, 1, pc98_sdip_in, NULL, NULL, pc98_sdip_out, NULL, NULL, d);
        io_sethandler(0x8b1e, 1, pc98_sdip_in, NULL, NULL, pc98_sdip_out, NULL, NULL, d);
    } else if (PC98_MODEL_IS_486(d->model)) {
        for (uint16_t p = 0x841e; p <= 0x8f1e; p += 0x100)
            io_sethandler(p, 1, pc98_sdip_in, NULL, NULL, pc98_sdip_out, NULL, NULL, d);

        io_sethandler(0x8f1f, 1, NULL, NULL, NULL, pc98_sdip_out, NULL, NULL, d);
        io_sethandler(0x09a8, 1, pc98_display_frequency_in, NULL, NULL,
                      pc98_display_frequency_out, NULL, NULL, d);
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
    }
    io_sethandler(0x0439, 1, dma_access_ctrl_in, NULL, NULL,
                  dma_access_ctrl_out, NULL, NULL, d);
    if (PC98_MODEL_IS_486(d->model)) {
        io_sethandler(0x043b, 1, pc98_hole_15m_in, NULL, NULL,
                      pc98_hole_15m_out, NULL, NULL, d);
        io_sethandler(0x045f, 1, pc98_wait_5f_in, NULL, NULL,
                      pc98_wait_5f_out, NULL, NULL, d);
        io_sethandler(0x98d7, 1, pc98_mouse_irq_in, NULL, NULL,
                      pc98_mouse_irq_out, NULL, NULL, d);
        io_sethandler(0x0e00, 2, dma_ext_misc_inb, dma_ext_misc_inw, NULL,
                      dma_ext_misc_outb, dma_ext_misc_outw, NULL, d);
        io_sethandler(0x0e02, 2, dma_ext_misc_inb, dma_ext_misc_inw, NULL,
                      dma_ext_misc_outb, dma_ext_misc_outw, NULL, d);
        for (uint16_t p = 0x0e05; p <= 0x0e0b; p += 2)
            io_sethandler(p, 1, dma_page_high_in, NULL, NULL,
                          dma_page_high_out, NULL, NULL, d);
        io_sethandler(0x0e0f, 1, dma_ext_ctrl_in, NULL, NULL,
                      dma_ext_ctrl_out, NULL, NULL, d);
    }

    for (uint16_t p = 0x7fd9; p <= 0x7fdf; p += 2)
        io_sethandler(p, 1, ppi_mouse_in, NULL, NULL, ppi_mouse_out, NULL, NULL, d);

    io_sethandler(0xbfdb, 1, NULL, NULL, NULL, pc98_mouse_rate_out, NULL, NULL, d);
}

uint8_t
pc98_mb_sdip(const void *priv, unsigned index)
{
    const pc98_mb_t *d = (const pc98_mb_t *) priv;

    if ((d == NULL) || (index >= sizeof(d->sdip)))
        return 0xffu;
    return d->sdip[index];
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
    if (d->model == PC98_MODEL_BX4) {
        /* Power-on: only the fixed DRAM answers, wrapping above itself,
         * until the ITF writes the first row register. */
        d->simm_index = 0;
        d->simm_reset = 1;
        pc98_simm_set_flat(d);
        pc98_simm_update(d);
    }
    pc9801_video_set_display_freq(d->video_dev, 0);

    /* Abort on the old physical route before the wrapper loses its route pin.
     * Motors remain off until firmware starts them after fdd_reset(). */
    if (d->fdc)
        fdc_write(2, 0x08u, d->fdc);

    /* RESET is deasserted and the BEh mode latch starts at 00h
     * (NEC PC-9800 Hardware Technical Databook, p. 217). */
    d->fdc_ctrl_1mb = d->fdc_ctrl_640 = 0;
    /* The 640KB interface starts with attention interrupts off (Technical
     * Data Book, BIOS, p. 274), so the FRY latch starts set. */
    d->fry_640 = 1;
    /* Motors stay down until the firmware asks: see pc98_fdc_motor_update(). */
    d->motor_1mb = d->motor_640 = d->motor_on = 0;
    d->dmae_640                               = 1;
    pc98_fdc_forget_results(d);
    /* SW3-2 selects the fixed bank or the firmware's startup density.
     * The automatic preference follows the configured internal drives. */
    if (d->model == PC98_MODEL_VX && d->fdc) {
        const int density = d->floppy_startup_density;
        const int one_mb  = density == PC98_FLOPPY_DENSITY_HD ||
                            (density != PC98_FLOPPY_DENSITY_DD && pc98_fdc_prefers_1mb(d->fdc));
        d->dsw3 = (d->dsw3 & ~2u) | (one_mb << 1);
    }
    d->fdc_mode          = 0;
    d->fdc_3mode_dev_sel = 2;
    d->fdc_3mode_144[0]  = 0;
    d->fdc_3mode_144[1]  = 0;
    d->nmi_ff            = 0;
    picintc((1u << 0) | (1u << 1) | (1u << 2) | (1u << 4) | (1u << 10) | (1u << 11));
    /* Power-on state: both shutdown flags inactive, so the reset entry point
     * takes the cold-boot path instead of trying to resume through a stack
     * that does not exist yet. */
    d->sys_port_c = PC98_SYS_C_RESET;
    d->rtc_ctrl     = 0;
    d->rtc_ext_mode = 0;
    d->cal_irq_ctrl = 0;
    picintc(1u << 15);
    pc98_rtc_reset(&d->rtc);
    d->rtc_tp_cur_ns = 0;
    timer_disable(&d->rtc_tp_timer);
    d->rs_irq_mask = d->rs_irq_pending = 0;
    d->rs_ext_irq_ctrl = d->rs_ext_ctrl = d->rs_fcr = d->rs_vfast = 0;
    d->rs_iir_toggle = d->rs_msr_delta = d->rs_sig_irq_latched = 0;
    d->rs_msr_prev = pc98_rs_modem_bits_active(d);
    pc98_rs_update_clock(d);
    d->kbd_leds = 0;
    pc98_kbd_update_leds(d);
    if (pc98_help_at_reset) {
        /* Down before the keyboard reset below, which reports it as held. */
        pc98_help_at_reset = 0;
        thread_wait_mutex(d->kbd_lock);
        if (!d->help_held) {
            d->help_held = 1;
            d->kbd_code_users[PC98_HELP_CODE]++;
        }
        thread_release_mutex(d->kbd_lock);
        timer_set_delay_u64(&d->help_hold_timer, (uint64_t) PC98_HELP_HOLD_MS * 1000ULL * TIMER_USEC);
    }
    pc98_kbd_clear(d);
    for (uint8_t ch = 0; ch < 4; ch++) {
        dma[ch].page_h = 0;
        dma_set_pc98_autoinc(ch, 0);
        /* 486 boards carry 64 KiB wraps into the 0E05h-0E0Bh high bank. */
        dma_set_pc98_ext_ctrl(ch, PC98_MODEL_IS_486(d->model));
    }
    d->dma_ext_ctrl = 0;
    d->dma_ext_0e00 = 0;
    d->dma_ext_0e02 = 0;
    /* NEC's normal DMA mode masks A23-A20 (0439h MSK=1).  Legacy disk
     * ROMs form the page byte with ROL segment,4 and can leave unrelated
     * segment bits in its upper nibble; those bits must not reach memory.
     * Software can clear MSK explicitly when it needs DMA above 1 MiB.
     *
     * The BX4 powers up with 0439h at 00h: its ITF reads 0439h at every
     * reset (bank 4 offset 40D6h) and treats 00h as a cold start, which
     * it then marks by writing B4h (MSK set).  Any other value sends it
     * down the warm-start path, which trusts the CG backup RAM for the
     * display-mode flag (CG 5770h, line 0) and, with that erased, takes the
     * machine for a hi-res one: the power-on key flags then go to E4000h
     * instead of the CG RAM, so HELP never reaches the setup menu, and the
     * memory switches are read from the hi-res text RAM.  The ITF has set
     * MSK again before the first DMA transfer. */
    d->dma_access_ctrl = (d->model == PC98_MODEL_BX4) ? 0x00 : 0x04;
    dma_set_mask(d->dma_access_ctrl ? 0x000fffffu : 0xffffffffu);
    if (PC98_MODEL_IS_486(d->model)) {
        d->hole_15m_ctrl = 0x00;
        pc98_apply_15m_hole(d);
    }
    pc98_pit_reset(d);

    if (d->fdc) {
        /* PC-98 has no IBM DOR at 3F2h: the DOR exists only as the core's
         * internal view of /RESET, the DMA/interrupt gate and the motors, all
         * of which the board drives from 94h/CCh.  Come up with reset released
         * and the motors off so the first command starts media polling even if
         * the firmware never pulses RESET. */
        pc98_fdc_apply_core_route(d);
        pc98_fdc_apply_dma_gate(d);
        pc98_fdc_density(d, 0);
        fdc_write(2, 0x0cu, d->fdc);
    }
    d->ppi_quiet = 1;
    i8255_reset(&d->ppi_sys);
    i8255_reset(&d->ppi_prn);
    i8255_reset(&d->ppi_mouse);
    d->ppi_quiet = 0;
    pc98_printer_control(d);
    d->ppi_mouse.output[0] = d->ppi_mouse.output[1] = 0;
    d->ppi_mouse.output[2] = 0x10; /* INT# inhibited until the driver clears it */
    logibus_counter_reset(&d->mouse, LOGIBUS_IRQ_OFF); /* INT# inhibited until firmware configures the PPI */
    d->mouse_divider = 0;
    picintc(1u << 13);
    timer_set_delay_u64(&d->mouse_timer, pc98_mouse_period(d));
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
    keyboard_set_input_handler(NULL, NULL);
    timer_disable(&d->seek_irq_timer[0]);
    timer_disable(&d->seek_irq_timer[1]);
    timer_disable(&d->ready_poll_timer);
    timer_disable(&d->mouse_timer);
    timer_disable(&d->kbd_timer);
    timer_disable(&d->help_hold_timer);
    timer_disable(&d->rtc_tp_timer);
    if (mouse_type == MOUSE_TYPE_INTERNAL)
        mouse_set_poll(NULL, NULL);
    pc98_soft_acquire();
    if (pc98_active_mb == d)
        pc98_active_mb = NULL;
    pc98_soft_release();
    free(d->kbd_fifo);
    thread_close_mutex(d->kbd_lock);
    pc98_baud_mb = NULL;
    free(d);
}

void *
pc98_mb_init(const device_t *info)
{
    pc98_mb_t *d = (pc98_mb_t *) calloc(1, sizeof(*d));
    if (!d)
        return NULL;
    d->kbd_lock = thread_create_mutex();
    /* No host key is down at power-on; resets keep this state. */
    memset(d->host_code, 0xff, sizeof(d->host_code));
    memset(d->soft_code, 0xff, sizeof(d->soft_code));
    d->kbd_repeat_scan     = 0xffff;
    d->kbd_repeat_delay_ms = 500;
    d->kbd_repeat_rate_ms  = 60;

    /* The clock's battery-backed time goes in the machine's NVR file; the
     * core's one-second timer runs the internal clock it reads. */
    d->nvr.size  = PC98_RTC_NVR_SIZE;
    d->nvr.irq   = -1;
    d->nvr.data  = d;
    d->nvr.reset = pc98_rtc_nvr_reset;
    d->nvr.start = pc98_rtc_nvr_start;
    d->nvr.tick  = pc98_rtc_nvr_store;
    nvr_init(&d->nvr);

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

    timer_add(&d->seek_irq_timer[0], pc98_seek_irq_640_tick, d, 0);
    timer_add(&d->seek_irq_timer[1], pc98_seek_irq_1mb_tick, d, 0);
    timer_add(&d->ready_poll_timer, pc98_fdc_ready_poll, d, 0);
    timer_set_delay_u64(&d->ready_poll_timer, 1000ULL * TIMER_USEC);
    timer_add(&d->mouse_timer, pc98_mouse_tick, d, 0);
    timer_add(&d->kbd_timer, pc98_kbd_tick, d, 0);
    timer_add(&d->help_hold_timer, pc98_help_hold_tick, d, 0);
    timer_add(&d->rtc_tp_timer, pc98_rtc_tp_tick, d, 0);
    timer_set_delay_u64(&d->kbd_timer, (uint64_t) (PC98_KBD_BYTE_US * TIMER_USEC));
    if (mouse_type == MOUSE_TYPE_INTERNAL) {
        mouse_set_buttons(2);
        mouse_set_poll(pc98_mouse_poll, d);
    }

    /* Diagnostic limits are per machine instance.  Keeping the static count
     * from a previous reset/recreate hid the useful READ/READ-ID trace exactly
     * when a boot fell through to the next device. */
#if PC98_LOG_ENABLED
    pc98_fdc_logged              = 0;
    pc98_dma_logged              = 0;
    pc98_firmware_memsize_logged = 0;
#endif
    d->video_dev = (void *) info->local;
    d->video     = pc9801_video_get_core(d->video_dev);
    d->model     = pc9801_video_get_model(d->video_dev);
    pc98_soft_acquire();
    d->kbd_generation = ++pc98_kbd_generation;
    pc98_active_mb    = d;
    pc98_soft_release();
    pc98_configure_ram_map(d->model);
    if (d->model == PC98_MODEL_BX4) {
        pc98_simm_layout(d);
        pc98_simm_set_flat(d);
        pc98_simm_check_saved(d);
        pc98_escd_check_saved(d);
        d->simm_decoding = -1;
        mem_mapping_add(&d->simm_map, d->simm_fixed, PC98_SIMM_TOP - d->simm_fixed,
                        pc98_simm_rb, pc98_simm_rw, pc98_simm_rl,
                        pc98_simm_wb, pc98_simm_ww, pc98_simm_wl,
                        NULL, 0, d);
        mem_mapping_disable(&d->simm_map);
        for (unsigned n = 0; n < PC98_SIMM_EXEC_MAPS; n++) {
            mem_mapping_add(&d->simm_exec[n], (n + 1u) << 20, 0x00100000u,
                            NULL, NULL, NULL, NULL, NULL, NULL,
                            NULL, 0, d);
            mem_mapping_disable(&d->simm_exec[n]);
        }
    }
    d->host_keyboard_layout = machine_get_config_int("host_keyboard_layout");
    /* VX factory DIP defaults.  In particular SW2 bit 1 must be 1: a zero
     * selects Terminal Mode and the firmware intentionally avoids the normal
     * local display path.  SW1 bit 0 selects the normal PC-98 24 kHz display.
     * SW1-3 reads high for a CRT, rather than a plasma display. */
    d->dsw1 = PC98_SW1_1 | PC98_SW1_3;
    d->dsw2 = 0xe3;
    if ((d->model == PC98_MODEL_VX) && machine_get_config_int("gdc_clock_fast"))
        d->dsw2 &= ~0x80u;
    if (d->video) {
        d->video->graph_clock_fast   = !(d->dsw2 & 0x80u);
        d->video->ex_video_ff[0x41]  = d->video->ex_video_ff[0x42] = d->video->graph_clock_fast ? 1u : 0u;
    }
    /* The VX ships with SW3-1 and SW3-2 OFF. BEh D2 reads 0 for automatic
     * switching and D3 reads 1 for the 1MB startup preference. */
    d->dsw3 = PC98_VX_DSW3_DEFAULT;
    if (d->model == PC98_MODEL_VX) {
        if (machine_get_config_int("floppy_fixed_ports"))
            d->dsw3 |= 1u;
        d->floppy_startup_density = machine_get_config_int("floppy_startup_density");
    } else if (PC98_MODEL_IS_486(d->model)) {
        if (!pc98_sdip_load(d))
            pc98_sdip_translate(d);
    } else if (d->model == PC98_MODEL_DA) {
        /* The DA setup menu stores five software-DIP bytes (841Eh/851Eh/861Eh
         * plus the extended 881Eh/8B1Eh storage) in battery-backed memory.
         * With no saved image, use the factory-menu values from the DA
         * guidebook screenshots: 841Eh=34h, 851Eh=8Ah, 861Eh=A1h (parity bits
         * are generated on read).  This keeps the ports and the normalized dsw
         * bytes consistent instead of exposing all-ones. */
        if (machine_get_config_int("initialize_memory_switch")) {
            (void) remove(nvr_path("pc9801da.sdip"));
            pc98_log("[PC98] DA: memory switch initialized (front DIP SW3)\n");
        }
        if (!pc98_sdip_load(d)) {
            memset(d->sdip, 0xff, sizeof(d->sdip));
            d->sdip[0] = 0x34u;
            d->sdip[1] = 0x8au;
            d->sdip[2] = 0xa1u;
            d->sdip[3] = 0xffu;
            d->sdip[4] = 0xf2u; /* real DA hard-wires 8B1Eh; see pc98_sdip_in */
            pc98_sdip_translate(d);
        }
        mem_mapping_add(&d->da_ram_hole, 0x80000u, 0x20000u,
                        pc98_da_ram_hole_read_b, pc98_da_ram_hole_read_w, pc98_da_ram_hole_read_l,
                        pc98_da_ram_hole_write_b, pc98_da_ram_hole_write_w, pc98_da_ram_hole_write_l,
                        NULL, MEM_MAPPING_INTERNAL, d);
        pc98_da_ram_hole_update(d);

    }

    ppi_ctx_sys.mb      = d;
    ppi_ctx_sys.which   = 0;
    ppi_ctx_prn.mb      = d;
    ppi_ctx_prn.which   = 1;
    ppi_ctx_mouse.mb    = d;
    ppi_ctx_mouse.which = 2;
    pc98_ppi_setup(&d->ppi_sys, &ppi_ctx_sys);
    pc98_ppi_setup(&d->ppi_prn, &ppi_ctx_prn);
    pc98_ppi_setup(&d->ppi_mouse, &ppi_ctx_mouse);
    d->ppi_quiet = 1;
    i8255_reset(&d->ppi_sys);
    i8255_reset(&d->ppi_prn);
    i8255_reset(&d->ppi_mouse);
    d->ppi_quiet = 0;
    d->ppi_mouse.output[2] = 0x10;

    /* The keyboard 8251 is board-owned (no COM port); the keyboard device on
     * its endpoint digests the guest's commands. */
    d->usart_kbd = device_add_params(&i8251_device, (void *) 0xff);
    i8251_set_status_callbacks(d->usart_kbd, d, pc98_kbd_rxrdy, NULL, NULL);

    const serial_device_t kbd_sd = {
        .control_callback = pc98_kbd_control,
        .dev_write        = pc98_kbd_dev_write,
        .priv             = d
    };
    serial_endpoint_attach_device(i8251_endpoint(d->usart_kbd), &kbd_sd);
    /* RS-232C runs the shared 8251 core on the COM1 slot: the port table hands
     * the endpoint its chardev and PIT channel 2 sets the baud clock.  The
     * chip is kept when COM1 is disabled so the board code needs no special
     * cases, but it gets no ports, no COM1 backend and no interrupt. */
    d->rs_enabled = !!com_ports[0].enabled;
    d->usart_rs   = device_add_params(&i8251_device, (void *) 0);
    i8251_set_status_callbacks(d->usart_rs, d, pc98_rs_line, pc98_rs_line, pc98_rs_line);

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
    if ((d->model == PC98_MODEL_BX4) && pc98_has_ccu2()) {
        serial_set_next_inst(3); /* the COM4 slot, not the 8251's COM1 */
        d->ccu2 = device_add_inst(&ns16550_device, 4); /* pc98_mb_reset() maps it */
    }

    /* Genuine PC-98 interrupt/DMA decoders.  These functions are supplied by
     * the small core patches installed by apply_to_upd7220_code.py. */
    pic_init_pc98();
    dma_init_pc98();

    const uint8_t cpu_requires_fast_pit = (is486 || (!is286 && is8086 && cpu_s && (cpu_s->rspeed >= 8000000))) && !cpu_16bitbus;
    d->pit_fast                         = ((pit_mode == -1) && cpu_requires_fast_pit) || (pit_mode == 1);
    if (d->pit_fast) {
        d->pit                        = device_add(&i8253_ext_io_fast_device);
        ((pitf_t *) d->pit)->dev_priv = d;
        pit_devs[0]                   = pit_fast_intf;
    } else {
        d->pit                       = device_add(&i8253_ext_io_device);
        ((pit_t *) d->pit)->dev_priv = d;
        pit_devs[0]                  = pit_classic_intf;
    }
    pc98_baud_mb     = d;
    pit_devs[0].data = d->pit;

    d->fdc = (fdc_t *) device_add(&fdc_pc98_device);
    fdc_set_irq(d->fdc, PC98_FDC_IRQ);
    fdc_set_dma_ch(d->fdc, PC98_FDC_DMA);
    /* pc98_mb_reset() below establishes the DOR through the core's own path. */

    pc98_install_io(d);
    keyboard_scan = 1;
    keyboard_set_input_handler(pc98_keyboard_host, d);
    pc98_mb_reset(d);
    return d;
}
