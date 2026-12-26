/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          General keyboard driver interface.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2015-2019 Miran Grca.
 *          Copyright 2017-2019 Fred N. van Kempen.
 */
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/keyboard.h>
#include <86box/plat.h>
#include <86box/runctl.h>
#include <86box/thread.h>
#include <86box/timer.h>

#include "cpu.h"

uint16_t     scancode_map[768]        = { 0 };
uint16_t     scancode_config_map[768] = { 0 };

int          keyboard_scan;

typedef struct keyboard_t {
    const device_t *device;
} keyboard_t;

int          keyboard_type    = 0;

static int   override_capture = 0;

static const device_t keyboard_internal_device = {
    .name          = "Internal",
    .internal_name = "internal",
    .flags         = 0,
    .local         = KEYBOARD_TYPE_INTERNAL,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

static keyboard_t keyboard_devices[] = {
    // clang-format off
    { &keyboard_internal_device        },
    { &keyboard_pc_xt_device           },
    { &keyboard_at_device              },
    { &keyboard_ax_device              },
    { &keyboard_ps2_device             },
    { &keyboard_ps55_device            },
    { &keyboard_usb_device             },
    { NULL                             }
    // clang-format on
};

#ifdef ENABLE_KBC_AT_LOG
extern int kbc_at_do_log;

static void
kbc_at_log(const char* fmt, ...)
{
    va_list ap;

    if (kbc_at_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define kbc_at_log(fmt, ...)
#endif

void (*keyboard_send)(uint16_t val);
static void (*keyboard_input_handler)(uint16_t scan, int down, void *priv);
static void *keyboard_input_priv;
/* Host keys arrive on the GUI thread, while a hard reset on the emulation
   thread can close the keyboard and unregister its input handler. The lock
   makes the unregister wait for a call already in progress. */
static mutex_t *keyboard_input_lock;
static void kbd_ledblink_timer_tick(void *priv);

static int recv_key[768]    = { 0 }; /* keyboard input buffer */
enum { FN_PENDING = 1, FN_USED, FN_SENT };
typedef struct {
    uint8_t  win[2];
    uint16_t swallowed;
} fn_state_t;

static fn_state_t fn_state[2]; /* Host and on-screen keyboard. */

static int recv_key_ui[768] = { 0 }; /* keyboard input buffer */
static int soft_key[512]    = { 0 }; /* software keyboard held state */
static int oldkey[768];
static int      soft_layout     = KBD_SOFT_XT_83;
static uint32_t soft_generation = 0;
static uint8_t  soft_prtsc_mode = 0;
static uint8_t  soft_pause_mode = 0;
#if 0
static int keydelay[768];
#endif
static scancode *scan_table; /* scancode table for keyboard */

static volatile uint8_t caps_lock    = 0;
static volatile uint8_t num_lock     = 0;
static volatile uint8_t scroll_lock  = 0;
static volatile uint8_t kana_lock    = 0;
static volatile uint8_t kbd_in_reset = 0;
static uint8_t shift                 = 0;

static int key5576mode = 0;
static int lockledblinked = 0;
static pc_timer_t kbd_ledblink_timer;

int keyboard_repeat_mode = KEYBOARD_REPEAT_EMULATED;

/* Typematic for keyboards fed through keyboard_send. The thread that
   presses keys (UI, automation) only publishes the key to repeat, under
   keyboard_input_lock; the CPU thread starts and stops the timer in
   keyboard_repeat_poll(), so the repeat runs on emulated time. A request is
   RPT_VALID | generation << 16 | scan, or 0 for none. */
#define RPT_VALID 0x8000u
#define RPT_SOFT  0x4000u
static atomic_uint rpt_req;
static uint32_t    rpt_gen;
static uint32_t    rpt_seen;
static uint16_t    rpt_scan;
static uint32_t    rpt_delay_us;
static uint32_t    rpt_period_us;
static uint32_t    rpt_wait_us;
static uint32_t    rpt_host_ms;
static pc_timer_t  rpt_timer;

typedef struct {
    const uint16_t sc;
    const uint8_t mk[4];
    const uint8_t brk[4];
} scconvtbl;

static scconvtbl scconv55_8a[18 + 1] =
{
    // clang-format off
      {.sc = 0x02 , .mk = {    0x48 }, .brk = {       0 } }, /* '1' -> 'Clear/ /SysRq' */
      {.sc = 0x03 , .mk = {    0x49 }, .brk = {       0 } }, /* '2' -> '終了 (Exit)' */
      {.sc = 0x04 , .mk = {    0x46 }, .brk = {       0 } }, /* '3' -> 'メッセージ (Message)/ /応答 (Respond)' */
      {.sc = 0x05 , .mk = {    0x44 }, .brk = {       0 } }, /* '4' -> 'サイズ変換 (Change Size)/ /横倍角 (2x Width)' */
      {.sc = 0x06 , .mk = {    0x42 }, .brk = {       0 } }, /* '5' -> '単語登録 (Register Word)/ /再交換 (Re-change)' */
      {.sc = 0x07 , .mk = {    0x43 }, .brk = {       0 } }, /* '6' -> '漢字 (Kanji)/ /番号 (Number)' */
      {.sc = 0x08 , .mk = {    0x40 }, .brk = {       0 } }, /* '7' -> '取消 (Cancel)' */
      {.sc = 0x09 , .mk = {    0x51 }, .brk = {       0 } }, /* '8' -> 'コピー (Copy)/ /移動 (Move)' */
      {.sc = 0x3d , .mk = {    0x76 }, .brk = {       0 } }, /* 'F3' -> 'Cr Bnk/領域呼出 (Call Range)/All Cr/登録 (Register)' */
      {.sc = 0x3e , .mk = {    0x77 }, .brk = {       0 } }, /* 'F4' -> '割込み (Interrupt)' */
      {.sc = 0x3f , .mk = {    0x78 }, .brk = {       0 } }, /* 'F5' -> 'UF1' */
      {.sc = 0x40 , .mk = {    0x79 }, .brk = {       0 } }, /* 'F6' -> 'UF2' */
      {.sc = 0x41 , .mk = {    0x7a }, .brk = {       0 } }, /* 'F7' -> 'UF3' */
      {.sc = 0x42 , .mk = {    0x7b }, .brk = {       0 } }, /* 'F8' -> 'UF4' */
      {.sc = 0x43 , .mk = {    0x7c }, .brk = {       0 } }, /* 'F9' -> 'EOF/Erase/ErInp' */
      {.sc = 0x44 , .mk = {    0x7d }, .brk = {       0 } }, /* 'F10' -> 'Attn/ /CrSel' */
      {.sc = 0x57 , .mk = {    0x7e }, .brk = {       0 } }, /* 'F11' -> 'PA1/ /DvCncl' */
      {.sc = 0x58 , .mk = {    0x7f }, .brk = {       0 } }, /* 'F12' -> 'PA2/ /PA3' */
      {.sc = 0 , .mk = { 0 }, .brk = { 0 } } /* end */
    // clang-format on
};

static void
kbd_repeat_tick(UNUSED(void *priv))
{
    const scancode *codes = scan_table;
    uint32_t        req   = atomic_load_explicit(&rpt_req, memory_order_acquire);

    if (req != rpt_seen) {
        keyboard_repeat_poll();
        return;
    }
    if (!(req & RPT_VALID)
        || ((keyboard_repeat_mode != KEYBOARD_REPEAT_EMULATED) && !(req & RPT_SOFT))
        || !rpt_period_us)
        return;

    /* Keys are pressed and released under the lock, so a release can't slip
       in between the check below and the repeat. The UI thread only waits
       for the CPU thread with the lock held in a keyboard input handler, and
       with a handler installed no key is published to repeat. */
    thread_wait_mutex(keyboard_input_lock);
    if (atomic_load_explicit(&rpt_req, memory_order_relaxed) != rpt_seen) {
        thread_release_mutex(keyboard_input_lock);
        keyboard_repeat_poll();
        return;
    }
    /* While fast forward is on, also wait for host time, so a held key
       doesn't repeat many times faster than the person at the host expects. */
    if (!keyboard_repeat_host_due(&rpt_host_ms, rpt_wait_us)) {
        thread_release_mutex(keyboard_input_lock);
        timer_advance_u64(&rpt_timer, 1000ULL * TIMER_USEC);
        return;
    }
    /* A repeat is the make codes alone, without the fake shifts. */
    if (keyboard_scan && codes && keyboard_send && !keyboard_input_handler) {
        for (int c = 0; codes[rpt_scan].mk[c] != 0; c++)
            keyboard_send(codes[rpt_scan].mk[c]);
    }
    thread_release_mutex(keyboard_input_lock);

    rpt_wait_us = rpt_period_us;
    timer_advance_u64(&rpt_timer, (uint64_t) rpt_period_us * TIMER_USEC);
}

void
keyboard_repeat_poll(void)
{
    uint32_t req = atomic_load_explicit(&rpt_req, memory_order_acquire);

    if (req == rpt_seen)
        return;
    rpt_seen = req;
    timer_disable(&rpt_timer);
    if (!(req & RPT_VALID) || !rpt_delay_us)
        return;

    rpt_scan    = req & 0x1ff;
    rpt_wait_us = rpt_delay_us;
    keyboard_repeat_host_start(&rpt_host_ms);
    timer_set_delay_u64(&rpt_timer, (uint64_t) rpt_delay_us * TIMER_USEC);
}

void
keyboard_set_repeat(uint32_t delay_us, uint32_t period_us)
{
    rpt_delay_us  = delay_us;
    rpt_period_us = period_us;
}

void
keyboard_set_typematic(uint8_t rate)
{
    /* Delay: 250 ms times 1 + bits 5-6. Period: (8 + bits 0-2) times
       2 ^ bits 3-4 times 1/240 s, from 30 to 2 characters per second. */
    keyboard_set_repeat((((rate >> 5) & 3) + 1) * 250000,
                        (uint32_t) ((((uint64_t) (8 + (rate & 7))) << ((rate >> 3) & 3)) * 1000000ULL / 240));
}

void
keyboard_repeat_host_start(uint32_t *last_ms)
{
    *last_ms = plat_get_ticks();
}

int
keyboard_repeat_host_due(uint32_t *last_ms, uint32_t interval_us)
{
    uint32_t now = plat_get_ticks();

    if (runctl_fast_forwarding() && (((uint64_t) (uint32_t) (now - *last_ms) * 1000ULL) < interval_us))
        return 0;

    *last_ms = now;
    return 1;
}

void
keyboard_toggle_override(void)
{
    override_capture ^= 1;
}

void
keyboard_init(void)
{
    /* Created only once: a hard reset runs this function again while the
       GUI thread may hold the lock. */
    if (keyboard_input_lock == NULL)
        keyboard_input_lock = thread_create_mutex();

    num_lock     = 0;
    caps_lock    = 0;
    scroll_lock  = 0;
    kana_lock    = 0;
    shift        = 0;
    kbd_in_reset = 0;

    memset(recv_key, 0x00, sizeof(recv_key));
    memset(fn_state, 0, sizeof(fn_state));
    memset(recv_key_ui, 0x00, sizeof(recv_key));
    memset(soft_key, 0x00, sizeof(soft_key));
    memset(oldkey, 0x00, sizeof(recv_key));
    soft_prtsc_mode = 0;
    soft_pause_mode = 0;
    soft_layout     = KBD_SOFT_XT_83;
    soft_generation++;
#if 0
    memset(key_delay, 0x00, sizeof(recv_key));
#endif

    keyboard_scan = 1;
    scan_table    = NULL;
    keyboard_set_input_handler(NULL, NULL);

    timer_add(&kbd_ledblink_timer, kbd_ledblink_timer_tick, NULL, 0);

    /* Keyboards without a typematic setting of their own: half a second,
       then ten a second, as the IBM PC and XT keyboards. */
    keyboard_set_repeat(500000, 100000);
    atomic_store_explicit(&rpt_req, 0, memory_order_relaxed);
    rpt_seen = 0;
    timer_add(&rpt_timer, kbd_repeat_tick, NULL, 0);

    memset(keyboard_set3_flags, 0x00, sizeof(keyboard_set3_flags));
    keyboard_set3_all_repeat = 0;
    keyboard_set3_all_break  = 0;
}

void
keyboard_set_table(const scancode *ptr)
{
    scan_table = (scancode *) ptr;
}

void
keyboard_set_input_handler(void (*handler)(uint16_t scan, int down, void *priv), void *priv)
{
    if (keyboard_input_lock != NULL)
        thread_wait_mutex(keyboard_input_lock);
    keyboard_input_handler = handler;
    keyboard_input_priv    = handler ? priv : NULL;
    if (keyboard_input_lock != NULL)
        thread_release_mutex(keyboard_input_lock);
}

static uint8_t
fake_shift_needed(uint16_t scan)
{
    switch (scan) {
        case 0x137:    /* Yes, Print Screen requires the fake shifts. */
        case 0x147:
        case 0x148:
        case 0x149:
        case 0x14a:
        case 0x14b:
        case 0x14d:
        case 0x14f:
        case 0x150:
        case 0x151:
        case 0x152:
        case 0x153:
            return 1;
        default:
            return 0;
    }
}

/* Whether a key repeats while held: every key that has a break code (the
   Pause key is make only), and in scan code set 3 those the guest set to
   typematic. */
static int
key_repeats(const scancode *codes, uint16_t scan)
{
    if ((codes[scan].mk[0] == 0) || (codes[scan].brk[0] == 0))
        return 0;

    /* TODO: The keyboard controller needs to report the AT flag to us here. */
    if (is286 && ((keyboard_mode & 3) == 3))
        return keyboard_set3_all_repeat || (keyboard_set3_flags[codes[scan].mk[0]] & 1);

    return 1;
}

static int
key_soft_can_repeat(uint16_t scan)
{
    switch (scan & 0x1ff) {
        case 0x01d: /* Left Ctrl */
        case 0x11d: /* Right Ctrl */
        case 0x02a: /* Left Shift */
        case 0x036: /* Right Shift */
        case 0x038: /* Left Alt */
        case 0x138: /* Right Alt */
        case 0x15b: /* Left Meta */
        case 0x15c: /* Right Meta */
        case 0x03a: /* Caps Lock */
        case 0x045: /* Num Lock */
        case 0x046: /* Scroll Lock */
            return 0;
        default:
            return 1;
    }
}

/* Under keyboard_input_lock. A key pressed stops the repeat of the previous
   one, as on a real keyboard, whether or not it repeats itself. */
static void
repeat_press(uint16_t scan, int repeats, int is_soft)
{
    uint32_t req = 0;

    if (repeats) {
        rpt_gen = (rpt_gen + 1) & 0x7fff;
        req     = RPT_VALID | (is_soft ? RPT_SOFT : 0u) | (rpt_gen << 16) | scan;
    }
    atomic_store_explicit(&rpt_req, req, memory_order_release);
}

/* Under keyboard_input_lock. */
static void
repeat_release(uint16_t scan)
{
    uint32_t req = atomic_load_explicit(&rpt_req, memory_order_relaxed);

    if ((req & RPT_VALID) && ((req & 0x1ff) == scan))
        atomic_store_explicit(&rpt_req, 0, memory_order_release);
}

static void
key_process_locked(uint16_t scan, int down, int is_soft)
{
    const scancode *codes = scan_table;
    int             c;
    int             was_down;

    if (keyboard_input_handler != NULL) {
        oldkey[scan] = down;
        keyboard_input_handler(scan, down, keyboard_input_priv);
        return;
    }

    if (!codes || !keyboard_send)
        return;

    was_down     = oldkey[scan];
    oldkey[scan] = down;

    /* A press of a key that is already down is the host's key repeat. The
       emulated keyboard repeats keys itself unless the user chose the host's,
       and a keyboard set to have no typematic never repeats. */
    if (down && was_down && ((keyboard_repeat_mode != KEYBOARD_REPEAT_HOST) || !rpt_delay_us))
        return;

    if (!down)
        repeat_release(scan);
    else if (!was_down)
        repeat_press(scan, ((keyboard_repeat_mode == KEYBOARD_REPEAT_EMULATED) || is_soft) && rpt_delay_us &&
                           !key5576mode && key_repeats(codes, scan) && (!is_soft || key_soft_can_repeat(scan)), is_soft);

    kbc_at_log("Key %04X,%d in process\n", scan, down);

    c = 0;
    /* According to Japanese DOS K3.3 manual (N:SC18-2194-1),
      IBM 5576-002, -003 keyboards have the one-time key conversion mode
      that emulates 18 out of 131 keys on IBM 5576-001 keyboard.
      It is triggered by pressing L-Shift (⇧) + L-Ctrl + R-Alt (前面キー)
      when the scancode set is 82h or 8ah.
    */
    if (key5576mode) {
        int i = 0;
        if (down) {
            while (scconv55_8a[i].sc != 0) {
                if (scconv55_8a[i].sc == scan) {
                    while (scconv55_8a[i].mk[c] != 0)
                        keyboard_send(scconv55_8a[i].mk[c++]);
                }
                i++;
            }
        }
        /* Do and exit the 5576-001 emulation when a key is pressed other than trigger keys. */
        if (scan != 0x1d && scan != 0x2a && scan != 0x138) {
            if (!down) {
                key5576mode = 0;
                timer_disable(&kbd_ledblink_timer);
                keyboard_update_states(0, 0, 0, 0);
                kbc_at_log("5576-001 key emulation disabled.\n");
            }
            /* If the key is found in the table, the scancode has been sent.
               Or else, do nothing. */
            return;
        }
    }

    if (down && (codes[scan].mk[0] == 0))
        return;

    if (!down && (codes[scan].brk[0] == 0))
        return;

    /* TODO: The keyboard controller needs to report the AT flag to us here. */
    if (is286 && ((keyboard_mode & 3) == 3)) {
        if (!keyboard_set3_all_break && !down && !(keyboard_set3_flags[codes[scan].mk[0]] & 2))
            return;
    }

    c = 0;
    if (down) {
        /* Send the special code indicating an opening fake shift might be needed. */
        if (fake_shift_needed(scan))
            keyboard_send(0x100);
        while (codes[scan].mk[c] != 0)
            keyboard_send(codes[scan].mk[c++]);
    } else {
        while (codes[scan].brk[c] != 0)
            keyboard_send(codes[scan].brk[c++]);
        /* Send the special code indicating a closing fake shift might be needed. */
        if (fake_shift_needed(scan))
            keyboard_send(0x101);
    }

    /* Enter the 5576-001 emulation mode. */
    if (keyboard_mode == 0x8a && !key5576mode && down && ((keyboard_get_shift() & 0x43) == 0x43))
    {
        key5576mode = 1;
        timer_set_delay_u64(&kbd_ledblink_timer, 500000ULL * TIMER_USEC);
        kbc_at_log("5576-001 key emulation enabled.\n");
    }
}

void
key_process(uint16_t scan, int down)
{
    if (!keyboard_scan)
        return;

    scan = scancode_config_map[scan];

    if (keyboard_input_lock != NULL)
        thread_wait_mutex(keyboard_input_lock);
    key_process_locked(scan, down, 0);
    if (keyboard_input_lock != NULL)
        thread_release_mutex(keyboard_input_lock);
}

static void
key_process_soft(uint16_t scan, int down)
{
    if (!keyboard_scan)
        return;

    if (keyboard_input_lock != NULL)
        thread_wait_mutex(keyboard_input_lock);
    key_process_locked(scan & 0x1ff, down, 1);
    if (keyboard_input_lock != NULL)
        thread_release_mutex(keyboard_input_lock);
}

static void
keyboard_update_shift_bit(uint16_t idx, int active)
{
    uint8_t bit = 0;

    switch (idx) {
        case 0x01d: /* Left Ctrl */
            bit = 0x01;
            break;
        case 0x11d: /* Right Ctrl */
            bit = 0x10;
            break;
        case 0x02a: /* Left Shift */
            bit = 0x02;
            break;
        case 0x036: /* Right Shift */
            bit = 0x20;
            break;
        case 0x038: /* Left Alt */
            bit = 0x04;
            break;
        case 0x138: /* Right Alt */
            bit = 0x40;
            break;
        case 0x15b: /* Left Meta */
            bit = 0x08;
            break;
        case 0x15c: /* Right Meta */
            bit = 0x80;
            break;
        default:
            return;
    }

    if (active)
        shift |= bit;
    else
        shift &= ~bit;
}

/* The machine receives 0 for Win, 1-12 for an Fn combination and -1 for
   an ordinary key. It can consume a Win press to wake from suspend.
   A laptop can use either Win key as Fn. Defer its make until we know
   whether the guest should see a Win shortcut, a tap, or neither. */
int (*keyboard_fn_handler)(int key) = NULL;

static void
keyboard_send_win(uint16_t scan, int soft)
{
    int *keys = soft ? soft_key : recv_key;

    keys[scan] = 1;
    keyboard_update_shift_bit(scan, 1);
    if (soft)
        key_process_soft(scan, 1);
    else
        key_process(scan, 1);
}

static int
keyboard_fn_filter(int down, uint16_t scan, int soft)
{
    fn_state_t *state = &fn_state[soft];
    int        *keys  = soft ? soft_key : recv_key;

    if (scan == 0x15b || scan == 0x15c) {
        uint8_t *win = &state->win[scan - 0x15b];

        if (down) {
            if (!*win)
                *win = keyboard_fn_handler(0) ? FN_USED : FN_PENDING;
            return 1;
        }
        if (*win == FN_PENDING)
            keyboard_send_win(scan, soft);
        *win = 0;
        return !keys[scan];
    }

    const int fkey = (scan >= 0x3b && scan <= 0x44) ? scan - 0x3a :
                     (scan == 0x57 || scan == 0x58) ? scan - 0x4c : 0;
    if (fkey && (state->swallowed & (1u << fkey))) {
        if (!down)
            state->swallowed &= ~(1u << fkey);
        return 1;
    }
    if (!down || keys[scan])
        return 0;

    if (fkey && (state->win[0] || state->win[1])) {
        for (int i = 0; i < 2; i++)
            if (state->win[i] == FN_PENDING)
                state->win[i] = FN_USED;
        state->swallowed |= 1u << fkey;
        keyboard_fn_handler(fkey);
        return 1;
    }

    if (!state->win[0] && !state->win[1])
        return keyboard_fn_handler(-1);
    for (int i = 0; i < 2; i++) {
        if (state->win[i] == FN_PENDING) {
            state->win[i] = FN_SENT;
            keyboard_send_win(0x15b + i, soft);
        }
    }
    return 0;
}

static void
keyboard_input_common(int down, uint16_t scan, int force)
{
    if (kbd_in_reset)
        return;

    /* Special case for E1 1D, translate it to 0100 - special case. */
    if ((scan >> 8) == 0xe1) {
        if ((scan & 0xff) == 0x1d)
            scan = 0x0100;
    /* Translate E0 xx scan codes to 01xx because we use 512-byte arrays for states
       and scan code sets. */
    } else if ((scan >> 8) == 0xe0) {
        scan &= 0x00ff;
        scan |= 0x0100; /* extended key code */
    } else if ((scan >> 8) != 0x01)
        scan &= 0x00ff; /* we can receive a scan code whose upper byte is 0x01,
                           this means we're the Win32 version running on windows
                           that already sends us preprocessed scan codes, which
                           means we then use the scan code as is, and need to
                           make sure we do not accidentally strip that upper byte */

    const int deliver = force || override_capture || mouse_capture || !kbd_req_capture || (video_fullscreen && !fullscreen_ui_visible);

    recv_key_ui[scan & 0x1ff] = down;
    if (keyboard_fn_handler && (!deliver || keyboard_fn_filter(down, scan & 0x1ff, 0)))
        return;

    if (recv_key[scan & 0x1ff] ^ down) {
        if (down) {
            switch (scan & 0x1ff) {
                case 0x01d: /* Left Ctrl */
                    shift |= 0x01;
                    break;
                case 0x11d: /* Right Ctrl */
                    shift |= 0x10;
                    break;
                case 0x02a: /* Left Shift */
                    shift |= 0x02;
                    break;
                case 0x036: /* Right Shift */
                    shift |= 0x20;
                    break;
                case 0x038: /* Left Alt */
                    shift |= 0x04;
                    break;
                case 0x138: /* Right Alt */
                    shift |= 0x40;
                    break;
                case 0x15b: /* Left Windows */
                    shift |= 0x08;
                    break;
                case 0x15c: /* Right Windows */
                    shift |= 0x80;
                    break;

                default:
                    break;
            }
        } else {
            switch (scan & 0x1ff) {
                case 0x01d: /* Left Ctrl */
                    shift &= ~0x01;
                    break;
                case 0x11d: /* Right Ctrl */
                    shift &= ~0x10;
                    break;
                case 0x02a: /* Left Shift */
                    shift &= ~0x02;
                    break;
                case 0x036: /* Right Shift */
                    shift &= ~0x20;
                    break;
                case 0x038: /* Left Alt */
                    shift &= ~0x04;
                    break;
                case 0x138: /* Right Alt */
                    shift &= ~0x40;
                    break;
                case 0x15b: /* Left Windows */
                    shift &= ~0x08;
                    break;
                case 0x15c: /* Right Windows */
                    shift &= ~0x80;
                    break;
                case 0x03a: /* Caps Lock */
                    if (!(machine_has_bus(machine, MACHINE_AT) > 0) && keyboard_mode != 0x8a)
                        caps_lock ^= 1;
                    break;
                case 0x045:
                    if (!(machine_has_bus(machine, MACHINE_AT) > 0) && keyboard_mode != 0x8a)
                        num_lock ^= 1;
                    break;
                case 0x046:
                    if (!(machine_has_bus(machine, MACHINE_AT) > 0) && keyboard_mode != 0x8a)
                        scroll_lock ^= 1;
                    break;

                default:
                    break;
            }
        }
    }

    /* kbc_at_log("Received scan code: %03X (%s)\n", scan & 0x1ff, down ? "down" : "up"); */
    if (deliver) {
        const uint16_t idx        = scan & 0x1ff;
        const int      was_active = recv_key[idx] || soft_key[idx];
        recv_key[idx]             = down;
        const int now_active      = recv_key[idx] || soft_key[idx];
        keyboard_update_shift_bit(idx, now_active);
        if ((was_active != now_active) || (down && recv_key[idx]))
            key_process(idx, now_active);
    }
}

/* Handle a keystroke event from the UI layer. */
void
keyboard_input(int down, uint16_t scan)
{
    keyboard_input_common(down, scan, 0);
}

/* Handle a keystroke injected by the automation socket: like keyboard_input(),
   but delivered whether or not the UI has captured the keyboard, as the mouse
   does with mouse_automation. */
void
keyboard_input_automation(int down, uint16_t scan)
{
    keyboard_input_common(down, scan, 1);
}

void
keyboard_all_up(void)
{
    memset(&fn_state[0], 0, sizeof(fn_state[0]));
    for (unsigned short i = 0; i < 0x200; i++) {
        if (recv_key_ui[i])
            recv_key_ui[i] = 0;

        if (recv_key[i]) {
            recv_key[i] = 0;
            if (!soft_key[i]) {
                if (kbd_in_reset && !keyboard_input_handler)
                    oldkey[i] = 0;
                else
                    key_process(i, 0);
            }
            keyboard_update_shift_bit(i, soft_key[i]);
        }
    }
}

void
keyboard_set_soft_layout(int layout)
{
    if ((layout > KBD_SOFT_AUTO) && (layout < KBD_SOFT_LAYOUT_COUNT))
        soft_layout = layout;
}

static int
keyboard_uses_host_leds(void)
{
    return (machine_has_bus(machine, MACHINE_BUS_PS2_PORTS | MACHINE_BUS_AT_KBD) > 0) ||
           (keyboard_type == KEYBOARD_TYPE_USB) || (keyboard_mode == 0x8a);
}

static void
keyboard_soft_raw(uint16_t idx, int down, int allow_lock_toggle)
{
    idx  &= 0x1ff;
    down  = !!down;
    if (keyboard_fn_handler && keyboard_fn_filter(down, idx, 1))
        return;
    if (soft_key[idx] == down)
        return;

    const int was_active = recv_key[idx] || soft_key[idx];
    soft_key[idx]        = down;
    const int now_active = recv_key[idx] || soft_key[idx];
    keyboard_update_shift_bit(idx, now_active);

    if (!down && allow_lock_toggle && !keyboard_uses_host_leds()) {
        if (idx == 0x03a)
            caps_lock ^= 1;
        else if (idx == 0x045)
            num_lock ^= 1;
        else if (idx == 0x046)
            scroll_lock ^= 1;
    }

    if (was_active != now_active)
        key_process_soft(idx, now_active);
}

void
keyboard_soft_key(uint16_t scan, int down)
{
    if (kbd_in_reset)
        return;
    down = !!down;

    if (scan == 0x137) {
        /* Print Screen (Alt+PrtSc -> SysRq 0x54; otherwise E0 2A + E0 37). */
        if (down) {
            if (shift & 0x44) {
                soft_prtsc_mode = 2;
                keyboard_soft_raw(0x054, 1, 1);
            } else {
                soft_prtsc_mode = 1;
                keyboard_soft_raw(0x12a, 1, 1);
                keyboard_soft_raw(0x137, 1, 1);
            }
        } else {
            if (soft_prtsc_mode == 2) {
                keyboard_soft_raw(0x054, 0, 1);
            } else if (soft_prtsc_mode == 1) {
                keyboard_soft_raw(0x137, 0, 1);
                keyboard_soft_raw(0x12a, 0, 1);
            }
            soft_prtsc_mode = 0;
        }
        return;
    }

    if (scan == 0x145) {
        /* Pause / Break (Ctrl+Pause -> E0 46; otherwise E1 1D + 45). */
        if (down) {
            if (shift & 0x11) {
                soft_pause_mode = 2;
                keyboard_soft_raw(0x146, 1, 0);
            } else {
                soft_pause_mode = 1;
                keyboard_soft_raw(0x100, 1, 0);
                keyboard_soft_raw(0x045, 1, 0);
            }
        } else {
            if (soft_pause_mode == 2) {
                keyboard_soft_raw(0x146, 0, 0);
            } else if (soft_pause_mode == 1) {
                keyboard_soft_raw(0x100, 0, 0);
                keyboard_soft_raw(0x045, 0, 0);
            }
            soft_pause_mode = 0;
        }
        return;
    }

    keyboard_soft_raw(scan, down, 1);
}

void
keyboard_soft_release_all(void)
{
    memset(&fn_state[1], 0, sizeof(fn_state[1]));
    soft_prtsc_mode = 0;
    soft_pause_mode = 0;
    for (uint16_t i = 0; i < 0x200; i++) {
        if (soft_key[i])
            keyboard_soft_raw(i, 0, 0);
    }
}

void
keyboard_soft_get_state(keyboard_soft_state_t *out)
{
    if (out == NULL)
        return;
    memset(out, 0, sizeof(*out));
    out->layout      = (uint8_t) soft_layout;
    out->caps_lock   = caps_lock;
    out->num_lock    = num_lock;
    out->scroll_lock = scroll_lock;
    out->kana_lock   = kana_lock;
    out->generation  = soft_generation;
    for (unsigned i = 0; i < 512u; i++) {
        out->down[i]      = (recv_key[i] || soft_key[i]) ? 1u : 0u;
        out->host_down[i] = recv_key[i] ? 1u : 0u;
    }
}

void
keyboard_set_in_reset(uint8_t in_reset)
{
    kbd_in_reset = in_reset;
}

uint8_t
keyboard_get_in_reset(void)
{
    return kbd_in_reset;
}

static uint8_t
keyboard_do_break(uint16_t scan)
{
    const scancode *codes = scan_table;

    /* TODO: The keyboard controller needs to report the AT flag to us here. */
    if (is286 && ((keyboard_mode & 3) == 3)) {
        if (!keyboard_set3_all_break && !recv_key[scan] && !(keyboard_set3_flags[codes[scan].mk[0]] & 2))
            return 0;
        else
            return 1;
    } else
        return 1;
}

/* Also called by the emulated keyboard controller to update the states of
   Caps Lock, Num Lock, and Scroll Lock when receving the "Set keyboard LEDs"
   command. */
void
keyboard_update_states(uint8_t cl, uint8_t nl, uint8_t sl, uint8_t kl)
{
    caps_lock   = cl;
    num_lock    = nl;
    scroll_lock = sl;
    kana_lock   = kl;
}

uint8_t
keyboard_get_shift(void)
{
    return shift;
}

void
keyboard_get_states(uint8_t *cl, uint8_t *nl, uint8_t *sl, uint8_t *kl)
{
    if (cl)
        *cl = caps_lock;
    if (nl)
        *nl = num_lock;
    if (sl)
        *sl = scroll_lock;
    if (kl)
        *kl = kana_lock;
}

/* Called by the UI to update the states of Caps Lock, Num Lock, and Scroll Lock. */
void
keyboard_set_states(uint8_t cl, uint8_t nl, uint8_t sl)
{
    const scancode *codes = scan_table;

    int i;

    if (caps_lock != cl) {
        i = 0;
        while (codes[0x03a].mk[i] != 0)
            keyboard_send(codes[0x03a].mk[i++]);
        if (keyboard_do_break(0x03a)) {
            i = 0;
            while (codes[0x03a].brk[i] != 0)
                keyboard_send(codes[0x03a].brk[i++]);
        }
    }

    if (num_lock != nl) {
        i = 0;
        while (codes[0x045].mk[i] != 0)
            keyboard_send(codes[0x045].mk[i++]);
        if (keyboard_do_break(0x045)) {
            i = 0;
            while (codes[0x045].brk[i] != 0)
                keyboard_send(codes[0x045].brk[i++]);
        }
    }

    if (scroll_lock != sl) {
        i = 0;
        while (codes[0x046].mk[i] != 0)
            keyboard_send(codes[0x046].mk[i++]);
        if (keyboard_do_break(0x046)) {
            i = 0;
            while (codes[0x046].brk[i] != 0)
                keyboard_send(codes[0x046].brk[i++]);
        }
    }

    keyboard_update_states(cl, nl, sl, kana_lock);
}

/* Blink all LEDs when the 5576-001 emulation is enabled. (PS/55 keyboard only) */
static void
kbd_ledblink_timer_tick(void *priv)
{
    timer_advance_u64(&kbd_ledblink_timer, 500000ULL * TIMER_USEC);
    lockledblinked ^= 1;
    if(lockledblinked == 1)
        keyboard_update_states(1, 1, 1, 1);
    else
        keyboard_update_states(0, 0, 0, 0);
}

int
keyboard_recv(uint16_t key)
{
    return recv_key[key];
}

int
keyboard_recv_ui(uint16_t key)
{
    return recv_key_ui[key];
}

/* Do we have Control-Alt-PgDn in the keyboard buffer? */
int
keyboard_isfsenter(void)
{
    return ((recv_key_ui[0x01d] || recv_key_ui[0x11d]) && (recv_key_ui[0x038] || recv_key_ui[0x138]) && (recv_key_ui[0x049] || recv_key_ui[0x149]));
}

int
keyboard_isfsenter_up(void)
{
    return (!recv_key_ui[0x01d] && !recv_key_ui[0x11d] && !recv_key_ui[0x038] && !recv_key_ui[0x138] && !recv_key_ui[0x049] && !recv_key_ui[0x149]);
}

/* Do we have Control-Alt-PgDn in the keyboard buffer? */
int
keyboard_isfsexit(void)
{
    return ((recv_key_ui[0x01d] || recv_key_ui[0x11d]) && (recv_key_ui[0x038] || recv_key_ui[0x138]) && (recv_key_ui[0x051] || recv_key_ui[0x151]));
}

int
keyboard_isfsexit_up(void)
{
    return (!recv_key_ui[0x01d] && !recv_key_ui[0x11d] && !recv_key_ui[0x038] && !recv_key_ui[0x138] && !recv_key_ui[0x051] && !recv_key_ui[0x151]);
}

/* This is so we can disambiguate scan codes that would otherwise conflict and get
   passed on incorrectly. */
uint16_t
convert_scan_code(uint16_t scan_code)
{
    if ((scan_code & 0xff00) == 0xe000)
        scan_code = (scan_code & 0xff) | 0x0100;

    if (scan_code == 0xE11D)
        scan_code = 0x0100;
    /* E0 00 is sent by some USB keyboards for their special keys, as it is an
       invalid scan code (it has no untranslated set 2 equivalent), we mark it
       appropriately so it does not get passed through. */
    else if ((scan_code > 0x01FF) || (scan_code == 0x0100))
        scan_code = 0xFFFF;

    return scan_code;
}

const char *
keyboard_get_name(int keyboard)
{
    return (keyboard_get_device(keyboard)->name);
}

const char *
keyboard_get_internal_name(int keyboard)
{
    return device_get_internal_name(keyboard_devices[keyboard].device);
}

int
keyboard_get_from_internal_name(char *s)
{
    int c = 0;

    while (keyboard_devices[c].device != NULL) {
        if (!strcmp((char *) keyboard_devices[c].device->internal_name, s))
            return c;
        c++;
    }

    return 0;
}

int
keyboard_has_config(int keyboard)
{
    const device_t *dev = keyboard_get_device(keyboard);

    if (dev == NULL)
        return 0;

    return (dev->config ? 1 : 0);
}

const device_t *
keyboard_get_device(int keyboard)
{
    if (keyboard == KEYBOARD_TYPE_INTERNAL) {
        const device_t *kbd = machine_get_kbd_device(machine);

        if (kbd != NULL)
            return kbd;
    }

    return (keyboard_devices[keyboard].device);
}

/* Return number of MOUSE types we know about. */
int
keyboard_get_ndev(void)
{
    return ((sizeof(keyboard_devices) / sizeof(keyboard_t)) - 1);
}

/* The keyboard on the 8042's keyboard port. A USB keyboard leaves the port
   empty; pc_reset_hard_init() adds it after the USB controller exists. */
void
keyboard_add_device(void)
{
    const device_t *kbd = machine_get_kbd_device(machine);

    if (keyboard_type == KEYBOARD_TYPE_USB)
        return;

    /* A machine that comes with a keyboard of its own always gets that one,
       even when the configuration selects a different keyboard. */
    if (kbd != NULL)
        device_add(kbd);
    else
        device_add(keyboard_devices[keyboard_type].device);
}
