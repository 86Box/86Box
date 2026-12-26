/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Mindset keyboard controller emulation.
 *
 *          The keyboard's U5 is an 8749 that scans an 11 by 9 key matrix,
 *          queues the scan codes it produces into its own RAM and shifts
 *          them out over P2.6 to the system controller's T0 pin, LSB first,
 *          with an even parity bit as the stop bit. The firmware image runs
 *          on the generic MCS-48 core; the board side supplies the matrix,
 *          the ninth column on T1 and the clock ratio between the two
 *          controllers.
 *
 * Authors: WNT50, <wnt2195@gmail.com>
 *
 *          Copyright 2026 WNT50.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#define HAVE_STDARG_H
#include <stdatomic.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/keyboard.h>
#include <86box/gameport.h>
#include <86box/mouse.h>
#include <86box/timer.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/upi42.h>
#include <86box/plat_unused.h>

#define KBD_MINDSET_ROM_FILE "roms/kbd/mindset/kbd_v3.0.bin"
#define KBD_MINDSET_ROM_SIZE 2048

/* The 8749 runs at 6 MHz, or 400000 machine cycles per second;
   the system controller's 7.159091 MHz work out to 477272.7. */
#define KBD_MINDSET_U5_HZ  400000
#define KBD_MINDSET_U17_HZ 477273

/* P1.0-P1.7 and P2.0-P2.2 pull one matrix row low at a time. The first
   eight columns of that row come back over the bus port and the ninth over
   T1. All bits are active low, as the firmware inverts what it reads. */
#define KBD_MINDSET_ROWS 11

/* The released state of a row: no column and no T1 switch pulled low. */
#define KBD_MINDSET_ROW_IDLE 0x1ff

/* External device ports on the keyboard: J1 on the left is selected by
   pulling P2.5 low, J2 on the right by pulling P2.7 low. J1 is modeled as
   a digital joystick and J2 as an Alps quadrature mouse. On both connectors
   Q0..Q3 come back on BUS bits 0..3 and SW1/SW2 on BUS bits 4 and 5, all
   active low. */
#define KBD_MINDSET_JOY_DEADZONE 16384

/* The five keys beyond the XT set, on the matrix rows reserved for them. */
#define KBD_MINDSET_KEY_PAUSE ((1 << 8) | 0x008)
#define KBD_MINDSET_KEY_BREAK ((3 << 8) | 0x080)
#define KBD_MINDSET_KEY_START ((1 << 8) | 0x004)
#define KBD_MINDSET_KEY_PRINT ((9 << 8) | 0x040)
#define KBD_MINDSET_KEY_CONFG ((1 << 8) | 0x010)
#define KBD_MINDSET_KEY_RESET ((1 << 8) | 0x020)
#define KBD_MINDSET_KEY_DEL ((5 << 8) | 0x040)

/* The board's key matrix in XT scan code order: the index is the make code
   the keyboard layer sends, the value the matrix position as row<<8|BUS bit
   (bit 0x100 is the T1 column). The layout follows the board's 84 keys, so keys
   real keyboard does not have (the numpad, F11/F12) map nowhere and are ignored. */
static const uint16_t kbd_mindset_key_matrix[0x54] = {
    [0x01] = (1 << 8)  | 0x040, /* Esc */
    [0x02] = (1 << 8)  | 0x080, /* 1 */
    [0x03] = (0 << 8)  | 0x001, /* 2 */
    [0x04] = (0 << 8)  | 0x002, /* 3 */
    [0x05] = (0 << 8)  | 0x004, /* 4 */
    [0x06] = (0 << 8)  | 0x008, /* 5 */
    [0x07] = (0 << 8)  | 0x010, /* 6 */
    [0x08] = (0 << 8)  | 0x020, /* 7 */
    [0x09] = (0 << 8)  | 0x040, /* 8 */
    [0x0a] = (0 << 8)  | 0x080, /* 9 */
    [0x0b] = (3 << 8)  | 0x001, /* 0 */
    [0x0c] = (3 << 8)  | 0x002, /* - */
    [0x0d] = (3 << 8)  | 0x004, /* = */
    [0x0e] = (5 << 8)  | 0x020, /* Backspace */
    [0x0f] = (4 << 8)  | 0x001, /* Tab */
    [0x10] = (4 << 8)  | 0x002, /* Q */
    [0x11] = (4 << 8)  | 0x004, /* W */
    [0x12] = (4 << 8)  | 0x008, /* E */
    [0x13] = (4 << 8)  | 0x010, /* R */
    [0x14] = (4 << 8)  | 0x020, /* T */
    [0x15] = (4 << 8)  | 0x040, /* Y */
    [0x16] = (4 << 8)  | 0x080, /* U */
    [0x17] = (5 << 8)  | 0x001, /* I */
    [0x18] = (5 << 8)  | 0x002, /* O */
    [0x19] = (5 << 8)  | 0x004, /* P */
    [0x1a] = (5 << 8)  | 0x008, /* [ */
    [0x1b] = (5 << 8)  | 0x010, /* ] */
    [0x1c] = (7 << 8)  | 0x020, /* Return */
    [0x1d] = (6 << 8)  | 0x002, /* Ctrl */
    [0x1e] = (6 << 8)  | 0x004, /* A */
    [0x1f] = (6 << 8)  | 0x008, /* S */
    [0x20] = (6 << 8)  | 0x010, /* D */
    [0x21] = (6 << 8)  | 0x020, /* F */
    [0x22] = (6 << 8)  | 0x040, /* G */
    [0x23] = (6 << 8)  | 0x080, /* H */
    [0x24] = (7 << 8)  | 0x001, /* J */
    [0x25] = (7 << 8)  | 0x002, /* K */
    [0x26] = (7 << 8)  | 0x004, /* L */
    [0x27] = (7 << 8)  | 0x008, /* ; */
    [0x28] = (7 << 8)  | 0x010, /* ' */
    [0x29] = (3 << 8)  | 0x008, /* ` */
    [0x2a] = (8 << 8)  | 0x004, /* Left Shift */
    [0x2b] = (3 << 8)  | 0x010, /* \ */
    [0x2c] = (8 << 8)  | 0x008, /* Z */
    [0x2d] = (8 << 8)  | 0x010, /* X */
    [0x2e] = (8 << 8)  | 0x020, /* C */
    [0x2f] = (8 << 8)  | 0x040, /* V */
    [0x30] = (8 << 8)  | 0x080, /* B */
    [0x31] = (9 << 8)  | 0x001, /* N */
    [0x32] = (9 << 8)  | 0x002, /* M */
    [0x33] = (9 << 8)  | 0x004, /* , */
    [0x34] = (9 << 8)  | 0x008, /* . */
    [0x35] = (9 << 8)  | 0x010, /* / */
    [0x36] = (9 << 8)  | 0x020, /* Right Shift */
    [0x37] = (9 << 8)  | 0x040, /* Prt Scn */
    [0x38] = (8 << 8)  | 0x002, /* Alt */
    [0x39] = (10 << 8) | 0x004, /* Space */
    [0x3a] = (5 << 8)  | 0x100, /* Caps Lock */
    [0x3b] = (2 << 8)  | 0x001, /* F1 */
    [0x3c] = (2 << 8)  | 0x002, /* F2 */
    [0x3d] = (2 << 8)  | 0x004, /* F3 */
    [0x3e] = (2 << 8)  | 0x008, /* F4 */
    [0x3f] = (2 << 8)  | 0x010, /* F5 */
    [0x40] = (2 << 8)  | 0x020, /* F6 */
    [0x41] = (2 << 8)  | 0x040, /* F7 */
    [0x42] = (2 << 8)  | 0x080, /* F8 */
    [0x43] = (1 << 8)  | 0x001, /* F9 */
    [0x44] = (1 << 8)  | 0x002, /* F10 */
    [0x46] = (9 << 8)  | 0x100, /* Scr Lock */
    [0x47] = (7 << 8)  | 0x040, /* Home */
    [0x48] = (7 << 8)  | 0x080, /* Up */
    [0x49] = (3 << 8)  | 0x040, /* Pg Up */
    [0x4b] = (9 << 8)  | 0x080, /* Left */
    [0x4d] = (10 << 8) | 0x002, /* Right */
    [0x4f] = (8 << 8)  | 0x001, /* End */
    [0x50] = (10 << 8) | 0x001, /* Down */
    [0x51] = (5 << 8)  | 0x080, /* Pg Dn */
    [0x52] = (3 << 8)  | 0x020, /* Insert */
    [0x53] = (5 << 8)  | 0x040, /* Del */
};

typedef struct {
    upi42_t *mcu;
    uint8_t *rom;
    uint8_t  p1; /* port output latches, mirrored from the firmware */
    uint8_t  p2;
    uint16_t matrix[KBD_MINDSET_ROWS];
    uint64_t acc;  /* fractional U5 cycles owed by the clock ratio */
    int64_t  owed; /* whole U5 cycles not executed yet */

    /* Mouse quadrature counters on J2: live counters accumulate between
       reads and are latched into lat_x/lat_y and cleared when the port is
       selected, so movement during a scan is kept for the next one. */
    uint8_t mouse_cnt_x;
    uint8_t mouse_cnt_y;
    uint8_t mouse_lat_x;
    uint8_t mouse_lat_y;
    uint8_t mouse_btn; /* SW1 in bit 4, SW2 in bit 5, active low */
    int     mouse_sel;
} kbd_mindset_t;

static kbd_mindset_t *kbd_mindset;

static int kbd_mindset_host_pause_seq;     /* host E1 1D marker held */
static int kbd_mindset_host_pause_45;      /* paired 45 swallowed */
static int kbd_mindset_host_pause_pressed; /* guest Pause held */
static int kbd_mindset_host_break_pressed; /* guest Break held */
static int kbd_mindset_host_start_pressed; /* guest Start held */
static int kbd_mindset_host_print_pressed; /* guest Print Screen held */

/* F11/F12 map to Sys config/Reset, which the BIOS acts on only while Alt is
   held.  Host key events arrive on the GUI thread, so they leave a request
   here and the CPU thread presses the matrix once the emulated clock has
   passed the delay; that gives the Alt make time to reach the BIOS even
   when both keys are pressed together. */
typedef struct {
    uint16_t   key;
    atomic_int req;      /* 0 = up, 1 = down, 2 = down after an Alt rollover */
    uint64_t   deadline; /* tsc when the delayed press is due (CPU thread) */
    int        pressed;  /* matrix key held (CPU thread only) */
    int        armed;    /* delayed press armed (CPU thread only) */
} kbd_mindset_special_key_t;

static kbd_mindset_special_key_t kbd_mindset_confg_key  = { KBD_MINDSET_KEY_CONFG, 0, 0, 0, 0 };
static kbd_mindset_special_key_t kbd_mindset_reset_key  = { KBD_MINDSET_KEY_RESET, 0, 0, 0, 0 };
static kbd_mindset_special_key_t kbd_mindset_delete_key = { KBD_MINDSET_KEY_DEL, 0, 0, 0, 0 };

static uint16_t
kbd_mindset_scan(const kbd_mindset_t *dev)
{
    uint16_t src = ((uint16_t) dev->p2 << 8) | dev->p1;
    uint16_t res = KBD_MINDSET_ROW_IDLE;

    for (int row = 0; row < KBD_MINDSET_ROWS; row++) {
        if (!(src & (1 << row)))
            res &= dev->matrix[row];
    }

    return res;
}

/* Digital joystick on J1 (left, P2.5 low): U5 sees the four direction
   switches on BUS bits 0..3 and the two buttons on bits 4..5 on every
   read of that port. BIOS INT EEh/AH=1Fh returns them in AL bits 0..5. */
static uint8_t
kbd_mindset_joystick_byte(const kbd_mindset_t *dev)
{
    uint8_t sw = 0x3f;

    if ((joystick_type[0] != JS_TYPE_NONE) && JOYSTICK_PRESENT(0, 0)) {
        const int ax = joystick_state[0][0].axis[0];
        const int ay = joystick_state[0][0].axis[1];

        if (ay < -KBD_MINDSET_JOY_DEADZONE)
            sw &= ~0x01; /* Up */
        if (ay > KBD_MINDSET_JOY_DEADZONE)
            sw &= ~0x02; /* Down */
        if (ax < -KBD_MINDSET_JOY_DEADZONE)
            sw &= ~0x04; /* Left */
        if (ax > KBD_MINDSET_JOY_DEADZONE)
            sw &= ~0x08; /* Right */
        if (joystick_state[0][0].button[0])
            sw &= ~0x10; /* Button 1 (SW1) */
        if (joystick_state[0][0].button[1])
            sw &= ~0x20; /* Button 2 (SW2) */
    }

    return (uint8_t) (0xc0 | sw);
}

/* Quadrature mouse on J2 (right, P2.7 low): firmware reads four nibbles at
   the P2.3/P2.4 combinations (1,1), (0,1), (0,0), (1,0) and packs them into
   two signed bytes; BIOS adds those to DX and SI. So P2.4 picks X (1) or Y
   (0), P2.3 picks the low nibble (1) or the high nibble (0), and the
   buttons stay on BUS bits 4..5 for all five reads. */
static uint8_t
kbd_mindset_mouse_byte(const kbd_mindset_t *dev)
{
    uint8_t nib;

    if (dev->p2 & 0x10)
        nib = (dev->p2 & 0x08) ? (dev->mouse_lat_x & 0x0f) : ((dev->mouse_lat_x >> 4) & 0x0f);
    else
        nib = (dev->p2 & 0x08) ? (dev->mouse_lat_y & 0x0f) : ((dev->mouse_lat_y >> 4) & 0x0f);

    return (uint8_t) (0xc0 | (dev->mouse_btn & 0x30) | nib);
}

static uint8_t
kbd_mindset_bus_byte(const kbd_mindset_t *dev)
{
    const int joy_sel   = !(dev->p2 & 0x20) && !!(dev->p2 & 0x80);
    const int mouse_sel = !(dev->p2 & 0x80) && !!(dev->p2 & 0x20);

    if (joy_sel)
        return kbd_mindset_joystick_byte(dev);
    if (mouse_sel)
        return kbd_mindset_mouse_byte(dev);
    return (uint8_t) kbd_mindset_scan(dev);
}

/* The firmware reads the columns through the bus port, so its input has to
   follow the row the current output latch selects. The latch is 0xff after
   reset, which reads every column released. */
static void
kbd_mindset_update_bus(kbd_mindset_t *dev)
{
    const int mouse_sel = !(dev->p2 & 0x80) && !!(dev->p2 & 0x20);

    if (mouse_sel && !dev->mouse_sel) {
        dev->mouse_lat_x = dev->mouse_cnt_x;
        dev->mouse_lat_y = dev->mouse_cnt_y;
        dev->mouse_cnt_x = 0;
        dev->mouse_cnt_y = 0;
    }
    dev->mouse_sel = mouse_sel;

    upi42_port_write(dev->mcu, 0, kbd_mindset_bus_byte(dev));
}

static int
kbd_mindset_t1_in(void *priv)
{
    kbd_mindset_t *dev = (kbd_mindset_t *) priv;

    return (kbd_mindset_scan(dev) & 0x100) != 0;
}

static void
kbd_mindset_port_out(void *priv, int port, uint8_t val)
{
    kbd_mindset_t *dev = (kbd_mindset_t *) priv;

    switch (port) {
        case 1:
            dev->p1 = val;
            break;

        case 2:
            dev->p2 = val;
            break;

        default:
            return;
    }

    kbd_mindset_update_bus(dev);
}

static const upi42_hooks kbd_mindset_hooks = {
    .t0_in    = NULL,
    .t1_in    = kbd_mindset_t1_in,
    .p1_in    = NULL,
    .p2_in    = NULL,
    .port_out = kbd_mindset_port_out,
    .irq_out  = NULL
};

/* P2.6 is the serial line to the system controller's T0 input. */
int
kbd_mindset_t0(void)
{
    if (kbd_mindset == NULL)
        return 0;

    return !!(kbd_mindset->p2 & 0x40);
}

/* Press or release a key on the matrix. Rows and column bits follow the
   board's wiring: rows 0-7 sit on P1.0-P1.7, rows 8-10 on P2.0-P2.2, and the
   column bit is the BUS bit (or 0x100 for the T1 column). Matrix bits idle
   high; a pressed key pulls its column low while its row is selected. */
int
kbd_mind_mcs48_key(int row, uint16_t bit, int pressed)
{
    kbd_mindset_t *dev = kbd_mindset;

    if ((dev == NULL) || (row < 0) || (row >= KBD_MINDSET_ROWS) || !(bit & KBD_MINDSET_ROW_IDLE))
        return 0;

    if (pressed)
        dev->matrix[row] &= (uint16_t) ~bit;
    else
        dev->matrix[row] |= bit;

    kbd_mindset_update_bus(dev);

    return 1;
}

/* Advance the scanner by the time the system controller has just spent: its
   T0 input is sampled on every instruction, so the two cores have to share
   one emulated timeline. The scanner runs only once the whole cycles it is
   owed add up to an instruction, and the cycles an instruction overshoots
   by stay owed, so the wire keeps the same rhythm as on the board instead
   of running one instruction per controller step. */
void
kbd_mindset_advance(uint32_t cycles)
{
    kbd_mindset_t *dev = kbd_mindset;
    uint32_t       count;

    if (dev == NULL)
        return;

    dev->acc += (uint64_t) cycles * KBD_MINDSET_U5_HZ;

    count = (uint32_t) (dev->acc / KBD_MINDSET_U17_HZ);
    dev->acc %= KBD_MINDSET_U17_HZ;

    dev->owed += count;

    while (dev->owed > 0) {
        /* Refresh BUS right before an INS A,BUS (08h) so joystick and button
           changes since the last port write are seen on this read. */
        const uint16_t pc = upi42_get_pc(dev->mcu) & 0x7ff;
        if (dev->rom[pc] == 0x08)
            kbd_mindset_update_bus(dev);

        int cost = upi42_step(dev->mcu);

        /* A suspended core consumes no time. */
        if (cost <= 0) {
            dev->owed = 0;
            break;
        }

        dev->owed -= cost;
    }
}

static void
kbd_mindset_key_matrix_set(uint16_t key, int pressed)
{
    kbd_mind_mcs48_key(key >> 8, key & 0x1ff, pressed);
}

static void
kbd_mindset_special_key_poll_one(kbd_mindset_special_key_t *k)
{
    int req = atomic_load_explicit(&k->req, memory_order_acquire);

    if (req == 0) {
        k->armed = 0;
        if (k->pressed) {
            kbd_mindset_key_matrix_set(k->key, 0);
            k->pressed = 0;
        }
        return;
    }

    if (k->pressed)
        return;

    if (req == 2) {
        if (!k->armed) {
            k->armed    = 1;
            k->deadline = tsc + (uint64_t) (((uint128_t) TIMER_USEC * 20000ULL) >> 32);
        } else if (tsc >= k->deadline) {
            k->armed = 0;
            kbd_mindset_key_matrix_set(k->key, 1);
            k->pressed = 1;
        }
    } else {
        k->armed = 0;
        kbd_mindset_key_matrix_set(k->key, 1);
        k->pressed = 1;
    }
}

void
kbd_mindset_keyboard_poll(void)
{
    kbd_mindset_special_key_poll_one(&kbd_mindset_confg_key);
    kbd_mindset_special_key_poll_one(&kbd_mindset_reset_key);
    kbd_mindset_special_key_poll_one(&kbd_mindset_delete_key);
}

static void
kbd_mindset_special_key_host(kbd_mindset_special_key_t *k, int down, int delay)
{
    if (down) {
        /* Alt's row is scanned after the key's row: delay the press so the
           modifier make code gets to the BIOS first. */
        int req      = delay ? 2 : 1;
        int expected = 0;

        atomic_compare_exchange_strong_explicit(&k->req, &expected, req,
                                                memory_order_acq_rel, memory_order_acquire);
    } else
        atomic_store_explicit(&k->req, 0, memory_order_release);
}

static void
kbd_mindset_keyboard_send(uint16_t val)
{
    /* 0x100/0x101 are the keyboard layer's fake-shift markers: the board has
       no numpad, so no key needs them. */
    if (val >= 0x100)
        return;

    /* The host keyboard presses and releases keys on the matrix and the 8749
       does the rest: scanning, debouncing, repeating and shifting the code to
       the controller. Keys the real keyboard does not have are dead, the way
       the board is. */
    if ((val & 0x7f) < 0x54) {
        uint16_t key = kbd_mindset_key_matrix[val & 0x7f];

        if (key)
            kbd_mindset_key_matrix_set(key, !(val & 0x80));
    }
}

/* Translate the host's Pause/Break key: a plain press is Break, Ctrl+Pause is
   Pause, whose BIOS path expects the host's Ctrl to be held. */
static void
kbd_mindset_host_input(uint16_t scan, int down, void *priv)
{
    const scancode *codes;
    int             i;

    scan &= 0x1ff;

    /* Plain Pause/Break: E1 1D followed by 45. The 45 belongs to the sequence,
       not to NumLock, and the key maps to the Mindset Break key. */
    if (scan == 0x100) {
        if (down) {
            if (!kbd_mindset_host_pause_seq) {
                kbd_mindset_host_pause_seq = 1;
                if (!kbd_mindset_host_break_pressed) {
                    kbd_mindset_key_matrix_set(KBD_MINDSET_KEY_BREAK, 1);
                    kbd_mindset_host_break_pressed = 1;
                }
            }
        } else {
            kbd_mindset_host_pause_seq = 0;
            if (kbd_mindset_host_pause_pressed) {
                /* Ctrl was released before Pause, so the host sent a Pause
                   release for a key that began as Ctrl+Pause. */
                kbd_mindset_key_matrix_set(KBD_MINDSET_KEY_PAUSE, 0);
                kbd_mindset_host_pause_pressed = 0;
            } else if (kbd_mindset_host_break_pressed) {
                kbd_mindset_key_matrix_set(KBD_MINDSET_KEY_BREAK, 0);
                kbd_mindset_host_break_pressed = 0;
            }
        }
        return;
    }

    if ((scan == 0x45) && (kbd_mindset_host_pause_seq || kbd_mindset_host_pause_45)) {
        kbd_mindset_host_pause_45 = down;
        return;
    }

    /* Ctrl+Pause is E0 46 and maps to the Mindset Pause key; the host Ctrl is
       already on the matrix, which is the state its BIOS expects. */
    if (scan == 0x146) {
        if (down) {
            if (!kbd_mindset_host_pause_pressed) {
                kbd_mindset_key_matrix_set(KBD_MINDSET_KEY_PAUSE, 1);
                kbd_mindset_host_pause_pressed = 1;
            }
        } else {
            if (kbd_mindset_host_pause_pressed) {
                kbd_mindset_key_matrix_set(KBD_MINDSET_KEY_PAUSE, 0);
                kbd_mindset_host_pause_pressed = 0;
            }
        }
        return;
    }

    /* Alt+Print Screen arrives as SysRq (0x54) and maps to the Mindset Start
       key; plain Print Screen (0x137) maps to the Mindset Print Screen key. */
    if (scan == 0x54) {
        if (down) {
            if (!kbd_mindset_host_start_pressed) {
                kbd_mindset_key_matrix_set(KBD_MINDSET_KEY_START, 1);
                kbd_mindset_host_start_pressed = 1;
            }
        } else {
            if (kbd_mindset_host_start_pressed) {
                kbd_mindset_key_matrix_set(KBD_MINDSET_KEY_START, 0);
                kbd_mindset_host_start_pressed = 0;
            }
        }
        return;
    }

    if (scan == 0x137) {
        int use_start = (keyboard_get_shift() & 0x44) != 0;

        if (down) {
            if (use_start) {
                if (!kbd_mindset_host_start_pressed) {
                    kbd_mindset_key_matrix_set(KBD_MINDSET_KEY_START, 1);
                    kbd_mindset_host_start_pressed = 1;
                }
            } else if (!kbd_mindset_host_print_pressed) {
                kbd_mindset_key_matrix_set(KBD_MINDSET_KEY_PRINT, 1);
                kbd_mindset_host_print_pressed = 1;
            }
        } else if (kbd_mindset_host_start_pressed) {
            kbd_mindset_key_matrix_set(KBD_MINDSET_KEY_START, 0);
            kbd_mindset_host_start_pressed = 0;
        } else if (kbd_mindset_host_print_pressed) {
            kbd_mindset_key_matrix_set(KBD_MINDSET_KEY_PRINT, 0);
            kbd_mindset_host_print_pressed = 0;
        }
        return;
    }

    /* The BIOS recognizes Ctrl+Alt+Del when it sees the Delete make code
       with Ctrl and Alt already held, but the Delete row is scanned before
       Ctrl's and Alt's rows. Give their make codes time to arrive first. */
    if ((scan == 0x153) || (scan == 0x53)) {
        uint8_t shift = keyboard_get_shift();

        kbd_mindset_special_key_host(&kbd_mindset_delete_key, down,
                              ((shift & 0x11) != 0) && ((shift & 0x44) != 0));
        return;
    }

    /* F11 and F12 map to the Mindset Sys config and Reset keys. */
    if (scan == 0x57) {
        kbd_mindset_special_key_host(&kbd_mindset_confg_key, down, (keyboard_get_shift() & 0x44) != 0);
        return;
    }

    if (scan == 0x58) {
        kbd_mindset_special_key_host(&kbd_mindset_reset_key, down, (keyboard_get_shift() & 0x44) != 0);
        return;
    }

    codes = &scancode_xt[scan];
    if (down) {
        for (i = 0; (i < 4) && codes->mk[i]; i++)
            keyboard_send(codes->mk[i]);
    } else {
        for (i = 0; (i < 4) && codes->brk[i]; i++)
            keyboard_send(codes->brk[i]);
    }
}


/* Reset the host key state and connect the matrix scanner to the generic
   keyboard layer. */
void
kbd_mindset_keyboard_init(void)
{
    kbd_mindset_host_pause_seq      = 0;
    kbd_mindset_host_pause_45       = 0;
    kbd_mindset_host_pause_pressed  = 0;
    kbd_mindset_host_break_pressed  = 0;
    kbd_mindset_host_start_pressed  = 0;
    kbd_mindset_host_print_pressed  = 0;
    atomic_store_explicit(&kbd_mindset_confg_key.req, 0, memory_order_relaxed);
    kbd_mindset_confg_key.pressed = kbd_mindset_confg_key.armed = 0;
    atomic_store_explicit(&kbd_mindset_reset_key.req, 0, memory_order_relaxed);
    kbd_mindset_reset_key.pressed = kbd_mindset_reset_key.armed = 0;
    atomic_store_explicit(&kbd_mindset_delete_key.req, 0, memory_order_relaxed);
    kbd_mindset_delete_key.pressed = kbd_mindset_delete_key.armed = 0;

    keyboard_scan = 1;
    keyboard_set_table(scancode_xt);
    keyboard_send = kbd_mindset_keyboard_send;
    keyboard_set_input_handler(kbd_mindset_host_input, NULL);
}

/* Host mouse callback registered with the generic mouse driver when the
   internal mouse is selected. Updates the keyboard's local counters;
   the CPU thread reads them when refreshing BUS. */
static int
kbd_mindset_mouse_poll(void *priv)
{
    kbd_mindset_t *dev = (kbd_mindset_t *) priv;
    uint8_t        btn = 0x30;
    int            dx, dy, b;

    mouse_subtract_coords(&dx, &dy, NULL, NULL, -32768, 32767, 0, 0);
    dev->mouse_cnt_x = (uint8_t) (dev->mouse_cnt_x + dx);
    dev->mouse_cnt_y = (uint8_t) (dev->mouse_cnt_y + dy);

    b = mouse_get_buttons_ex();
    if (b & 1)
        btn &= ~0x10; /* left button -> SW1 */
    if (b & 2)
        btn &= ~0x20; /* right button -> SW2 */
    dev->mouse_btn = btn;

    return 0;
}

static void *
kbd_mindset_init(UNUSED(const device_t *info))
{
    kbd_mindset_t *dev;
    FILE          *fp;

    dev = (kbd_mindset_t *) calloc(1, sizeof(kbd_mindset_t));
    if (dev == NULL)
        return NULL;

    dev->rom = (uint8_t *) malloc(KBD_MINDSET_ROM_SIZE);
    if (dev->rom == NULL) {
        free(dev);
        return NULL;
    }

    fp = rom_fopen(KBD_MINDSET_ROM_FILE, "rb");
    if (fp == NULL) {
        free(dev->rom);
        free(dev);
        return NULL;
    }

    if (fread(dev->rom, 1, KBD_MINDSET_ROM_SIZE, fp) != KBD_MINDSET_ROM_SIZE) {
        fclose(fp);
        free(dev->rom);
        free(dev);
        return NULL;
    }

    fclose(fp);

    dev->mcu = upi42_create(UPI42_8049, dev->rom);
    if (dev->mcu == NULL) {
        free(dev->rom);
        free(dev);
        return NULL;
    }

    upi42_attach(dev->mcu, &kbd_mindset_hooks, dev);
    upi42_reset(dev->mcu);

    dev->p1 = 0xff;
    dev->p2 = 0xff;
    dev->mouse_btn = 0x30;

    for (int row = 0; row < KBD_MINDSET_ROWS; row++)
        dev->matrix[row] = KBD_MINDSET_ROW_IDLE;

    kbd_mindset_update_bus(dev);

    kbd_mindset = dev;

    if (mouse_type == MOUSE_TYPE_INTERNAL) {
        mouse_reset();
        mouse_set_buttons(2);
        mouse_set_sample_rate(100.0);
        mouse_set_poll(kbd_mindset_mouse_poll, dev);
    }

    return dev;
}

static void
kbd_mindset_close(void *priv)
{
    kbd_mindset_t *dev = (kbd_mindset_t *) priv;

    if (dev == NULL)
        return;

    if (kbd_mindset == dev)
        kbd_mindset = NULL;

    mouse_set_poll(NULL, NULL);
    upi42_close(dev->mcu);
    free(dev->rom);
    free(dev);
}

const device_t keyboard_mindset_device = {
    .name          = "Mindset Keyboard",
    .internal_name = "keyboard_mindset",
    .flags         = 0,
    .local         = 0,
    .init          = kbd_mindset_init,
    .close         = kbd_mindset_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
