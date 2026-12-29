/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Header files for the Mindset Personal Computer subsystem.
 *
 * Authors: WNT50, <wnt2195@gmail.com>
 *
 *          Copyright 2026 WNT50.
 */
#ifndef EMU_M_MINDSET_H
#define EMU_M_MINDSET_H

#include <stdint.h>

typedef struct kbc_mindset kbc_mindset_t;
typedef struct {
    int  (*kbd_t0)(void);
    void (*kbd_advance)(uint32_t count);
    void (*kbd_poll)(void);
    int  (*fdc_done)(void);
    void (*fdc_ack)(void);
    int  (*gcp_irq)(void);
    void (*irq_out)(int level);
    void (*display_bw)(int bw);
    void (*display_device)(int tv);
    void (*module_window_id)(int on);
    void (*front_leds)(int red, int yellow, int green);
    void (*beeper)(int on);
} kbc_mindset_hooks_t;

extern int  kbd_mindset_t0(void);
extern void kbd_mindset_keyboard_init(void);
extern void kbd_mindset_keyboard_poll(void);
extern void kbd_mindset_advance(uint32_t count);
extern void kbc_mindset_sys_set_hooks(kbc_mindset_t *dev, const kbc_mindset_hooks_t *hooks);
extern void mindset_video_set_irq(void (*cb)(void *priv, int line, int level), void *priv);
extern void mindset_video_set_display_device(int tv);
extern void mindset_video_set_bw(int bw);
extern void mindset_module_irq(int level);
extern void mindset_sound_window_id_mode(int on);
extern void mindset_sasi_window_id_mode(int on);

#ifdef EMU_DEVICE_H
extern const device_t mindset_sasi_device;
#endif

#endif /* EMU_M_MINDSET_H */
