#ifndef EMU_PC98_BOARD_H
#define EMU_PC98_BOARD_H

#include <stdint.h>
#include <stdio.h>
#include <time.h>

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/fdc.h>
#include <86box/lpt.h>
#include <86box/m_pc98.h>
#include <86box/mem.h>
#include <86box/nec_pc98.h>
#include <86box/nvr.h>
#include <86box/serial.h>
#include <86box/vid_pc98.h>
#include <86box/ppi.h>
#include <86box/pc98_log.h>
#include <86box/mouse_logibus.h>

#define PC98_PIT_CLOCK_8M  1996800u /* X1 / 16, 8 MHz position */
#define PC98_PIT_CLOCK_10M 2457600u /* X1 / 13, 10 MHz position */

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

/* Depth of the buffered sense-interrupt queue: one entry per drive is what the
 * hardware can have outstanding, plus headroom for the post-reset reports. */
#define PC98_FDC_SIS_QUEUE 8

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

#define PC98_SIMM_ROWS 10u
#define PC98_SIMM_SIZED_ROWS 6u /* rows the ITF probes for DRAM */
#define PC98_SIMM_EXEC_MAPS 255u

typedef struct pc98_ppi_ctx_t {
    struct pc98_mb_t *mb;
    uint8_t           which;
} pc98_ppi_ctx_t;

typedef struct pc98_mb_t {
    pc98_ppi_ctx_t ppi_ctx_sys;
    pc98_ppi_ctx_t ppi_ctx_prn;
    pc98_ppi_ctx_t ppi_ctx_mouse;
    i8255_t        ppi_sys;
    i8255_t        ppi_prn;
    i8255_t        ppi_mouse;
    uint8_t        ppi_quiet; /* suppress pin callbacks during reset */
    logibus_counter_t mouse;
    uint8_t        mouse_divider; /* BFDBh: INT6 rate 120 Hz >> divider */
    pc_timer_t     mouse_timer;
    lpt_t         *printer;
    pc98_kbd_t    *kbd;
    void          *usart_rs; /* RS-232C 8251, a device_t instance of the shared core */

    void         *pit;
    int           pit_fast;
    fdc_t        *fdc;
    nec_pc98_t   *chipset;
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
    unsigned      simm_rows;       /* row registers: BX4 10, An 4 */
    unsigned      simm_sized_rows; /* rows the ITF probes for DRAM */
    uint32_t      simm_max_bank;   /* largest DRAM bank a row holds */
    uint8_t       simm_flag_lo;    /* CG 57xxh cell and line of the byte */
    uint8_t       simm_flag_a5;    /* that is 0 when the ITF should size */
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
    unsigned fdc_logged;
    unsigned dma_logged;
    int      firmware_memsize_logged;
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

    double   artic_ratio; /* ARTIC counts per CPU clock */
} pc98_mb_t;

#if PC98_LOG_ENABLED
void pc98_hexdump(const char *tag, uint32_t addr, unsigned count);
#endif

/* pc98_board.c */
int      pc98_has_ccu2(void);
int      pc98_onboard_ide_present(unsigned bank);
void     pc98_install_io(pc98_mb_t *d);

/* pc98_dma.c */
uint8_t  pc98_dma_speed_in(uint16_t port, void *priv);
void     pc98_dma_speed_out(uint16_t port, uint8_t val, void *priv);
void     pc98_dma_install_io(pc98_mb_t *d);
void     pc98_dma_reset(pc98_mb_t *d);
void     pc98_dma_install_access_io(pc98_mb_t *d);
void     pc98_dma_install_ext_io(pc98_mb_t *d);

/* pc98_fdc.c */
unsigned pc98_fdc_selected_bank(const pc98_mb_t *d);
void     pc98_fdc_apply_core_route(pc98_mb_t *d);
void     pc98_fdc_apply_dma_gate(pc98_mb_t *d);
void     pc98_fdc_install_io(pc98_mb_t *d);
void     pc98_fdc_reset_route(pc98_mb_t *d);
void     pc98_fdc_reset_controller(pc98_mb_t *d);
void     pc98_fdc_init_timers(pc98_mb_t *d);
void     pc98_fdc_init(pc98_mb_t *d);

/* pc98_memory.c */
uint8_t  pc98_simm_in(uint16_t port, void *priv);
void     pc98_simm_out(uint16_t port, uint8_t val, void *priv);
void     pc98_simm_reset(pc98_mb_t *d);
void     pc98_memory_init(pc98_mb_t *d);

/* pc98_ppi.c */
void     pc98_speaker_update(pc98_mb_t *d);
int      pc98_mouse_poll(void *priv);
uint8_t  pc98_mouse_irq_in(uint16_t port, void *priv);
void     pc98_mouse_irq_out(uint16_t port, uint8_t val, void *priv);
void     pc98_mouse_tick(void *priv);
void     pc98_system_ppi_install_io(pc98_mb_t *d);
void     pc98_printer_install_io(pc98_mb_t *d);
void     pc98_mouse_install_io(pc98_mb_t *d);
void     pc98_ppi_reset(pc98_mb_t *d);
void     pc98_ppi_init(pc98_mb_t *d);

/* pc98_rtc.c */
uint8_t  pc98_rtc_data_out(const pc98_rtc_t *r);
void     pc98_rtc_tp_tick(void *priv);
void     pc98_rtc_install_io(pc98_mb_t *d);
void     pc98_rtc_reset_board(pc98_mb_t *d);
void     pc98_rtc_init(pc98_mb_t *d);

/* pc98_sdip.c */
void     pc98_sdip_save(const pc98_mb_t *d);
void     pc98_sdip_install_io(pc98_mb_t *d);
void     pc98_switches_init(pc98_mb_t *d);

/* pc98_serial.c */
void     pc98_rs_recalc_irq(pc98_mb_t *d);
void     pc98_rs_update_clock(pc98_mb_t *d);
uint8_t  pc98_rs_ext_ctrl_in(uint16_t port, void *priv);
void     pc98_rs_ext_ctrl_out(uint16_t port, uint8_t val, void *priv);
void     pc98_serial_install_io(pc98_mb_t *d);
void     pc98_serial_reset(pc98_mb_t *d);
void     pc98_serial_init(pc98_mb_t *d);

/* pc98_timer.c */
uint32_t pc98_pit_timer_clock(const pc98_mb_t *d);
void     pc98_pit_reclock(pc98_mb_t *d);
void     pc98_pit_reset(pc98_mb_t *d);
void     pc98_artic_reclock(pc98_mb_t *d);
uint8_t  pc98_wait_5f_in(uint16_t port, void *priv);
void     pc98_wait_5f_out(uint16_t port, uint8_t val, void *priv);
void     pc98_artic_install_io(pc98_mb_t *d);
void     pc98_pit_install_io(pc98_mb_t *d);
void     pc98_pit_init(pc98_mb_t *d);
void     pc98_pit_close(void);

#endif
