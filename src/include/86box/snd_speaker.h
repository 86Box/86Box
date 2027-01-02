/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Header of the emulation of the PC speaker.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2016-2019 Miran Grca.
 */
#ifndef SOUND_SPEAKER_H
#define SOUND_SPEAKER_H

extern int speaker_mute;

enum {
    SPEAKER_DEFAULT,
    SPEAKER_FRONT_PIEZO,
    SPEAKER_FRONT_CONE,
    SPEAKER_BOTTOM_CONE,
    SPEAKER_ONBOARD_PIEZO,
    SPEAKER_PROFILE_COUNT
};
extern int         speaker_profile;
extern const char *speaker_profile_name(int profile);

/* Timer gate and speaker data bits, as last set by speaker_set_input(). */
extern int speaker_gated;
extern int speaker_enable;

/* PIT load function of the speaker counter. */
extern void speaker_set_count(uint8_t new_m, int new_count);
/* Speaker counter output, called on every edge. */
extern void speaker_set_out(int out);
/* Timer gate and speaker data bits (port 61h bits 0 and 1 on a PC). */
extern void speaker_set_input(int gated, int enable);
/* PC-98: /BUZ and PIT OUT1. */
extern void speaker_set_pc98_state(int enabled, int output);
/* Mindset: fixed-tone beeper enable. */
extern void speaker_set_mindset_state(int on);

/* Mix the speaker into another sound source (Tandy 1000 76496 AUDIO IN):
   the speaker follows that source's clock, and its buffer callback calls
   speaker_render_routed(). NULL ends the routing. */
extern void speaker_set_route(void *source);
extern void speaker_render_routed(int32_t *buffer, uint16_t len, int mute);
extern int speaker_mount_case(void *source);
extern void speaker_render_case(void *source, int32_t *buffer, uint16_t len);

#endif /*SOUND_SPEAKER_H*/
