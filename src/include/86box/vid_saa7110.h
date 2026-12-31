/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Philips SAA7110/SAA7110A One-Chip Front-End video decoder.
 */
#ifndef EMU_VID_SAA7110_H
#define EMU_VID_SAA7110_H

#include <stdbool.h>
#include <stdint.h>

#include <86box/vid_video_input.h>

/* Philips SAA7110/SAA7110A product specification, sections 15-16. */
#define SAA7110_I2C_ADDR 0x4fu /* SA strapped high: 9eh/9fh */
#define SAA7110_REGS     0x35u

#define SAA7110_ADC      0x06u
#define SAA7110_HUE      0x07u
#define SAA7110_CHROMA   0x0cu
#define SAA7110_MODE     0x0du
#define SAA7110_IO       0x0eu
#define SAA7110_FIELD    0x0fu
#define SAA7110_SAT      0x12u
#define SAA7110_CONTRAST 0x13u
#define SAA7110_BRIGHT   0x19u

#define SAA7110_ADC_BYPS 0x80u /* S-Video mode (Y/C bypass) */
#define SAA7110_SECS     0x01u
#define SAA7110_SSTB     0x02u
#define SAA7110_COLO     0x80u
#define SAA7110_IO_GPSW  0x01u /* General purpose switch (RF/CVBS mux on S3 Live) */
#define SAA7110_OEYC     0x08u
#define SAA7110_OEHV     0x10u
#define SAA7110_HPLL     0x80u
#define SAA7110_FSEL     0x40u
#define SAA7110_AUFD     0x80u

#ifdef __cplusplus
extern "C" {
#endif

typedef struct saa7110_t {
    uint8_t  regs[SAA7110_REGS];
    unsigned subaddr;
    uint32_t snow_rng;
    uint16_t snow_bar_y;
    bool     address_pending;
    bool     signal;
    bool     snow;
} saa7110_t;

void saa7110_init(saa7110_t *dev);
void saa7110_reset(saa7110_t *dev);

void saa7110_i2c_attach(void *i2c_bus, uint8_t addr7, saa7110_t *dev);
void saa7110_i2c_detach(void *i2c_bus, uint8_t addr7, saa7110_t *dev);

bool saa7110_locked(const saa7110_t *dev);
/* S3 Live (RFMK2V.DLL): VIDEO1 (Composite 1) sets R0E bit 0 = 1 and R06 = 00h;
   VIDEO2 (TV Tuner) clears R0E bit 0 and sets R06 = 00h; S-Video sets R06 bit 7. */
bool saa7110_rf_selected(const saa7110_t *dev);

/* Updates signal/lock state for one field. Returns true when locked and output
   field rate matches is_50hz; sets *width to 768 (50 Hz) or 640 (60 Hz) when
   OEYC is also enabled, otherwise sets *width to 0. */
bool saa7110_field(saa7110_t *dev, bool signal, bool is_50hz, int *width);
/* Starts one free-running RF snow field while leaving lock status unlocked
   (HLCK = 1). Returns true when output is enabled and field rate matches. */
bool saa7110_snow_field(saa7110_t *dev, bool is_50hz, int *width);

void saa7110_render_line(const saa7110_t *dev, const video_input_field_t *input,
                         int line, unsigned width, bool yfirst, uint8_t *buf);

#ifdef __cplusplus
}
#endif

#endif /* EMU_VID_SAA7110_H */
