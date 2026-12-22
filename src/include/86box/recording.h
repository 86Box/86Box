/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef EMU_RECORDING_H
#define EMU_RECORDING_H

/* Called before host routing. Frame counts refer to stereo pairs. */
void recording_audio(const void *source, int slot, const char *key, const void *samples,
                     int frames, int rate, int gain, int wide, int audible);
int  recording_cd_active(void);
void recording_cd_audio(int drive, const void *samples, int frames, int rate, int gain);
void recording_midi(const void *port, unsigned char byte);
void recording_tick(int milliseconds);

#endif
