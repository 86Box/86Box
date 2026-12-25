/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          NEC PC-98 keyboard subsystem: host key mapping, key state,
 *          typematic, the keyboard side of the board 8251 USART, and the
 *          keyboard command/reset protocol.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/keyboard.h>
#include <86box/m_pc98.h>
#include <86box/io.h>
#include <86box/pic.h>
#include <86box/timer.h>
#include <86box/thread.h>
#include <86box/serial.h>

/* Start with a small keyboard FIFO and grow it if the guest stops draining
 * the USART. Dropping a queued break byte would leave that guest key held. */
#define PC98_KBD_FIFO_INITIAL 64u
#define PC98_KBD_BAUD         19200u
#define PC98_KBD_FRAME_BITS   11u /* start + 8 data + parity + stop */
#define PC98_KBD_BYTE_US      (PC98_KBD_FRAME_BITS * 1000000.0 / PC98_KBD_BAUD)
#define PC98_KBD_TICKS(ms)    (((ms) * PC98_KBD_BAUD + PC98_KBD_FRAME_BITS * 1000u - 1) / (PC98_KBD_FRAME_BITS * 1000u))
#define PC98_KBD_REPEAT_SOFT  0x8000u

#define PC98_HELP_CODE    0x3fu
#define PC98_HELP_HOLD_MS 3000u

struct pc98_kbd_t {
    void      *usart_kbd;
    mutex_t   *kbd_lock;
    pc_timer_t kbd_timer;
    pc_timer_t help_hold_timer; /* releases the HELP held by a setup reset */
    uint8_t    help_held;
    uint8_t   *kbd_fifo;
    size_t     kbd_rp;
    size_t     kbd_count;
    size_t     kbd_capacity;
    uint8_t    host_down[512];
    uint8_t    host_code[512];
    uint8_t    soft_down[128];
    uint8_t    soft_code[128];
    uint8_t    kbd_code_users[128];
    uint32_t   kbd_generation;
    uint16_t   kbd_repeat_scan; /* 0xffff: no key repeats; 0x8000|code: soft key */
    uint16_t   kbd_repeat_ticks;
    uint32_t   kbd_repeat_wait_us; /* host-time wait while fast forwarding */
    uint32_t   kbd_repeat_host_ms;
    uint8_t    host_keyboard_layout;
    uint8_t    kbd_cmd;  /* 486 boards: command awaiting its parameter, or 0 */
    uint8_t    kbd_leds; /* 486 boards: LED byte set by command 9Dh (bits 3-0) */
    uint8_t    kbd_ext_mode; /* 486 boards: mode byte set by command 95h */
    uint16_t   kbd_repeat_delay_ms; /* typematic initial delay (ms) */
    uint16_t   kbd_repeat_rate_ms;  /* typematic repeat period (ms) */
    uint8_t    is_486;
    uint8_t    is_119;
};

/* Set by the UI for the next hard reset only: the machine powers on with HELP
 * held down, as on the real boards, whose setup menu (and with it the
 * software DIP switches) is reached only by holding HELP at power-on.
 * Holding a host key through a hard reset does not work: the reset
 * confirmation and the focus changes release every host key, and the ITF
 * looks for HELP only within a few milliseconds of its keyboard reset. */
static volatile int pc98_help_at_reset;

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
pc98_kbd_queue(pc98_kbd_t *d, uint8_t value)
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

/* Called with kbd_lock held. Always restore the physical host Shift state
 * before the next event, including when another ordinary key is held. */
static void
pc98_kbd_make(pc98_kbd_t *d, uint8_t code, int shift)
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
    pc98_kbd_t *d = (pc98_kbd_t *) priv;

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
pc98_kbd_clear(pc98_kbd_t *d)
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
pc98_kbd_model_code_ex(const pc98_kbd_t *d, uint8_t code, int allow_rshift)
{
    const int ext = d->is_486 && (d->kbd_ext_mode == 3);

    if (code == 0x7d)
        return (ext && allow_rshift) ? 0x7d : 0x70;
    if ((code >= 0x75) && (code != 0xff) && !ext)
        return 0xff;
    return code;
}

static uint8_t
pc98_kbd_model_code(const pc98_kbd_t *d, uint8_t code)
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
pc98_kbd_repeat(pc98_kbd_t *d)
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
       toggles its held-key bit for every byte, so another make alone clears it. */
    pc98_kbd_queue(d, (uint8_t) (code | 0x80));
    pc98_kbd_make(d, code, shift);
}

static void
pc98_kbd_tick(void *priv)
{
    int                can_receive;
    pc98_kbd_t        *d  = (pc98_kbd_t *) priv;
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
pc98_kbd_update_leds(const pc98_kbd_t *d)
{
    keyboard_update_states(!!(d->kbd_leds & 0x04u), d->kbd_leds & 0x01u, 0, !!(d->kbd_leds & 0x08u));
}

/* On real PC-98 keyboards, CAPS (0x71) and カナ/かな (0x72) are mechanical
 * locking switches whose LEDs follow the switch state directly in hardware
 * (in addition to 9Dh host overrides on 486+ boards). */
static void
pc98_kbd_sync_lock_led(pc98_kbd_t *d, uint8_t code, int on)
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
    pc98_kbd_t *d = (pc98_kbd_t *) priv;
    uint8_t     code;
    int         shift = -1;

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
static pc98_kbd_t *pc98_active_mb      = NULL;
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
pc98_kbd_soft_key_board(pc98_kbd_t *d, uint8_t code, int down)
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
pc98_kbd_soft_release_all_board(pc98_kbd_t *d)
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
pc98_kbd_get_state_board(pc98_kbd_t *d, pc98_kbd_state_t *out)
{
    uint8_t soft_users[128] = { 0 };

    memset(out, 0, sizeof(*out));
    thread_wait_mutex(d->kbd_lock);
    out->active     = 1;
    out->is_486     = d->is_486 ? 1u : 0u;
    out->is_119     = d->is_119 ? 1u : 0u;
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
pc98_kbd_command(pc98_kbd_t *d, uint8_t data)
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
    pc98_kbd_t *d = (pc98_kbd_t *) priv;
    /* The standard pre-119 keyboard meaningfully requires reset only; later
     * 9xh command families are keyboard-model specific. */
    if (data == 0xff) {
        pc98_kbd_clear(d);
        return;
    }
    if (d->is_486)
        pc98_kbd_command(d, data);
}

/* A UART BREAK from the guest resets the keyboard. */
static void
pc98_kbd_control(void *priv, uint32_t flags)
{
    pc98_kbd_t *d = (pc98_kbd_t *) priv;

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
pc98_kbd_in(uint16_t port, void *priv)
{
    pc98_kbd_t *d = (pc98_kbd_t *) priv;

    return i8251_read_ctl(d->usart_kbd, (port >> 1) & 1);
}

static void
pc98_kbd_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_kbd_t *d = (pc98_kbd_t *) priv;

    i8251_write_ctl(d->usart_kbd, (port >> 1) & 1, val);
}

static void
pc98_kbd_reset(void *priv)
{
    pc98_kbd_t *d = (pc98_kbd_t *) priv;

    picintc(1u << 1);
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
}

static void *
pc98_kbd_dev_init(const device_t *info)
{
    pc98_kbd_t *d = (pc98_kbd_t *) calloc(1, sizeof(*d));

    if (!d)
        return NULL;
    d->kbd_lock             = thread_create_mutex();
    d->is_486               = !!(info->local & PC98_KBD_CFG_486);
    d->is_119               = !!(info->local & PC98_KBD_CFG_119);
    d->host_keyboard_layout = (uint8_t) device_get_config_int("host_keyboard_layout");
    /* No host key is down at power-on; resets keep this state. */
    memset(d->host_code, 0xff, sizeof(d->host_code));
    memset(d->soft_code, 0xff, sizeof(d->soft_code));
    d->kbd_repeat_scan     = 0xffff;
    d->kbd_repeat_delay_ms = 500;
    d->kbd_repeat_rate_ms  = 60;

    timer_add(&d->kbd_timer, pc98_kbd_tick, d, 0);
    timer_add(&d->help_hold_timer, pc98_help_hold_tick, d, 0);
    timer_set_delay_u64(&d->kbd_timer, (uint64_t) (PC98_KBD_BYTE_US * TIMER_USEC));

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

    io_sethandler(0x41, 1, pc98_kbd_in, NULL, NULL, pc98_kbd_out, NULL, NULL, d);
    io_sethandler(0x43, 1, pc98_kbd_in, NULL, NULL, pc98_kbd_out, NULL, NULL, d);

    pc98_soft_acquire();
    d->kbd_generation = ++pc98_kbd_generation;
    pc98_active_mb    = d;
    pc98_soft_release();

    keyboard_scan = 1;
    keyboard_set_input_handler(pc98_keyboard_host, d);

    pc98_kbd_reset(d);
    return d;
}

static void
pc98_kbd_dev_close(void *priv)
{
    pc98_kbd_t *d = (pc98_kbd_t *) priv;

    if (d == NULL)
        return;
    keyboard_set_input_handler(NULL, NULL);
    io_removehandler(0x41, 1, pc98_kbd_in, NULL, NULL, pc98_kbd_out, NULL, NULL, d);
    io_removehandler(0x43, 1, pc98_kbd_in, NULL, NULL, pc98_kbd_out, NULL, NULL, d);
    timer_disable(&d->kbd_timer);
    timer_disable(&d->help_hold_timer);
    pc98_soft_acquire();
    if (pc98_active_mb == d)
        pc98_active_mb = NULL;
    pc98_soft_release();
    free(d->kbd_fifo);
    thread_close_mutex(d->kbd_lock);
    free(d);
}

void
pc98_kbd_set_help_at_reset(void)
{
    pc98_help_at_reset = 1;
}

static const device_config_t keyboard_pc98_config[] = {
  // clang-format off
    {
        .name        = "host_keyboard_layout",
        .description = "Host keyboard mapping",
        .type        = CONFIG_SELECTION,
        .default_int = PC98_HOST_KEYS_NATIVE,
        .selection   = {
            { .description = "PC-98 key positions",            .value = PC98_HOST_KEYS_NATIVE   },
            { .description = "US ANSI symbols (PC-98 keymap)", .value = PC98_HOST_KEYS_US_PC98  },
            { .description = "US ANSI symbols (Plamo Linux)",  .value = PC98_HOST_KEYS_US_PLAMO },
            { .description = ""                                                                 }
        }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

const device_t keyboard_pc98_device = {
    .name          = "PC-98 Keyboard",
    .internal_name = "keyboard_pc98",
    .flags         = 0,
    .local         = 0,
    .init          = pc98_kbd_dev_init,
    .close         = pc98_kbd_dev_close,
    .reset         = pc98_kbd_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = keyboard_pc98_config
};
