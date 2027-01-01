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
#ifndef EMU_M_PC98_H
#define EMU_M_PC98_H

#include <stdint.h>
#include <86box/device.h>
#include <86box/pc98_log.h>
#include <86box/pc98_rom.h>

enum {
    PC98_FLOPPY_DENSITY_AUTO = 0,
    PC98_FLOPPY_DENSITY_HD,
    PC98_FLOPPY_DENSITY_DD
};

/* Key mapping enum */
enum {
    PC98_HOST_KEYS_NATIVE,
    PC98_HOST_KEYS_US_PC98,
    PC98_HOST_KEYS_US_PLAMO
};

#ifdef __cplusplus
extern "C" {
#endif

typedef struct pc98_kbd_state_t {
    uint8_t  active;         /* 1 when a PC-98 motherboard is active */
    uint8_t  is_486;         /* 1 on 486+ boards (Ap2/BX4/Xe10: 95h/9Dh capable) */
    uint8_t  is_119;         /* 1 on Win95-era boards with PC-9801-119 (かな) keyboard */
    uint8_t  leds;           /* keyboard LED byte (bit 0 NUM, bit 2 CAPS, bit 3 KANA) */
    uint8_t  ext_mode;       /* 95h mode byte (3 = Win95 keys + separate RShift) */
    uint32_t generation;     /* increments on each pc98_mb_init() */
    uint8_t  down[128];      /* non-zero if scancode is currently held (host or soft) */
    uint8_t  host_down[128]; /* non-zero if scancode is held by host / non-soft source */
} pc98_kbd_state_t;

typedef struct pc98_dma_t    pc98_dma_t;
typedef struct pc98_fdc_t    pc98_fdc_t;
typedef struct pc98_kbd_t    pc98_kbd_t;
typedef struct pc98_lpt_t    pc98_lpt_t;
typedef struct pc98_mbcfg_t  pc98_mbcfg_t;
typedef struct pc98_mouse_t  pc98_mouse_t;
typedef struct pc98_pit_t    pc98_pit_t;
typedef struct pc98_rtc_t    pc98_rtc_t;
typedef struct pc98_serial_t pc98_serial_t;

/* DIP switch SW1, in switch order.  SW1-1 (display resolution) is reported
 * through the system PPI as CRTT; SW1-3 and SW1-8 come back through the
 * printer PPI; SW1-5 and SW1-6 through the mouse PPI. */
#define PC98_SW1_1 0x01u
#define PC98_SW1_3 0x04u
#define PC98_SW1_5 0x10u
#define PC98_SW1_6 0x20u
#define PC98_SW1_8 0x80u

#define PC98_PIT_CLOCK_8M  1996800u /* X1 / 16, 8 MHz position */
#define PC98_PIT_CLOCK_10M 2457600u /* X1 / 13, 10 MHz position */

/* The DA's cpu_clock setting identifies the switch position. V is
 * labelled for V30 compatibility, not an 8 MHz clock on the 386. */
enum {
    PC98_DA_MODE_20 = 20,
    PC98_DA_MODE_16 = 16,
    PC98_DA_MODE_V  = 8
};

static inline int
pc98_da_uses_low_clock(int mode)
{
    return mode == PC98_DA_MODE_16 || mode == PC98_DA_MODE_V;
}

/* The 386 CLK2 input matches the 39.3216/31.9488 MHz oscillator
 * markings. The base CPU clock is CLK2 divided by two. */
static inline uint32_t
pc98_da_board_hz(int mode)
{
    return pc98_da_uses_low_clock(mode) ? 15974400u : 19660800u;
}

#define PC98_KBD_CFG_486 0x01u
#define PC98_KBD_CFG_119 0x02u

/* The parameters of a motherboard device are its chipset, a nec_pc98_t with the
 * video device already attached. */
void   *pc98_mb_init(const device_t *info);
/* Whether the machine is an Xe10 whose configuration fits the 2nd CCU, and a drive on bank 0 or
 * 1 of the onboard IDE. */
int     pc98_has_ccu2(pc98_model_t model);
int     pc98_onboard_ide_present(unsigned bank);
void    pc98_mb_close(void *priv);
void    pc98_mb_reset(void *priv);
uint8_t pc98_mb_sdip(const void *priv, unsigned index);

/* The onboard devices take their pc98_model_t as the device parameter. */
extern const device_t lpt_pc98_device;
extern const device_t mouse_pc98_device;
extern const device_t pc98_artic_device;
extern const device_t pc98_dma_device;
extern const device_t pc98_fdc_interface_device;
extern const device_t pc98_mbcfg_device;
extern const device_t pc98_pit_device;
extern const device_t pc98_rtc_device;
extern const device_t serial_pc98_device;

/* The system PPI's printer strobe mask (PSTM), off at reset, and the board's
 * DIP switch SW1, read back through the printer PPI. */
void pc98_lpt_set_strobe_mask(pc98_lpt_t *lpt, int masked);
void pc98_lpt_set_switches(pc98_lpt_t *lpt, uint8_t dsw1);
void pc98_lpt_set_acpu(pc98_lpt_t *lpt, int active);

/* The board's DIP switches SW1 and SW3, read back through the mouse PPI. */
void pc98_mouse_set_switches(pc98_mouse_t *mouse, uint8_t dsw1, uint8_t dsw3);

/* The input clock of the PIT, which the printer PPI and RS-232C also depend on,
 * the system PPI's buzzer switch, off at reset, and the port channel 2 clocks. */
uint32_t pc98_pit_clock(pc98_model_t model);
void     pc98_pit_set_buzzer(pc98_pit_t *pit, int on);
void     pc98_pit_set_serial(pc98_pit_t *pit, pc98_serial_t *serial);

/* DATA OUT, as the system PPI reads it, and the motherboard configurator's
 * calendar interrupt enable (B1h bit 0), on at reset. */
uint8_t pc98_rtc_data_out(const pc98_rtc_t *rtc);
void    pc98_rtc_set_cal_enabled(pc98_rtc_t *rtc, int enabled);

/* The devices the motherboard configurator switches on and off, besides the 2nd
 * CCU, which it adds itself. */
void pc98_mbcfg_attach(pc98_mbcfg_t *mbcfg, pc98_fdc_t *fdc, pc98_serial_t *serial, pc98_rtc_t *rtc);

/* SW3-1 and SW3-2 (bits 0 and 1 of dsw3), and the motherboard configurator's
 * enable (21h bit 0), on at reset. */
void pc98_fdc_set_switches(pc98_fdc_t *fdc, uint8_t dsw3);
void pc98_fdc_set_connected(pc98_fdc_t *fdc, int connected);

#if PC98_LOG_ENABLED
void pc98_dma_restart_trace(pc98_dma_t *dma);
void pc98_fdc_restart_trace(pc98_fdc_t *fdc);
#endif

/* The RS-232C receivers as the system PPI's port B reads them (active low), the
 * interrupt mask from its port C, the count of PIT channel 2, which clocks the
 * 8251, and the motherboard configurator's enable (81h bit 0), on at reset. */
uint8_t pc98_serial_modem_in(const pc98_serial_t *serial);
void    pc98_serial_set_irq_mask(pc98_serial_t *serial, uint8_t mask);
void    pc98_serial_set_pit_count(pc98_serial_t *serial, int count);
void    pc98_serial_set_connected(pc98_serial_t *serial, int connected);

void pc98_kbd_set_help_at_reset(void);

void pc98_kbd_soft_key(uint8_t code, int down);
void pc98_kbd_soft_release_all(void);
int  pc98_kbd_get_state(pc98_kbd_state_t *out);

#ifdef __cplusplus
}
#endif

#endif /*EMU_M_PC98_H*/
