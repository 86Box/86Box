/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Register stubs of the I2C TV chips of TV-in/TV-out boards.
 *
 *          Copyright 2026 Xeon3D.
 */
#ifndef EMU_VID_TV_I2C_H
#define EMU_VID_TV_I2C_H

#include <stdbool.h>
#include <stdint.h>

struct video_input_field_t;
struct philips_tuner_t;

#define SAA7114_I2C_ADDR 0x21 /* 42h/43h, pin RTCO low (default) */
#define BT868_I2C_ADDR   0x44 /* 88h/89h, pin ALTADDR low */

#define BT868_ID_BT868   0
#define BT868_ID_BT869   1

extern void *saa7114_init(void *i2c, uint8_t addr);
extern void  saa7114_close(void *priv);
extern void saa7114_set_source(void *priv, const struct video_input_field_t *src,
                               const struct philips_tuner_t *tuner);
extern bool saa7114_input_enabled(const void *priv);
extern void saa7114_output_size(void *priv, int *w, int *h);
extern void saa7114_output_line(void *priv, int line, int w, int h, uint8_t *dst);

extern void *bt868_init(void *i2c, uint8_t addr, uint8_t id);
extern void  bt868_close(void *priv);

#endif /*EMU_VID_TV_I2C_H*/
