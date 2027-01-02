/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          S3 Scenic/MX2 MPEG-1 decoder on an S3 card's Scenic Highway
 *          (the Local Peripheral Bus), with an S3 Sonic/AD audio DAC.
 */
#ifndef VIDEO_S3_SCENIC_MX2_H
#define VIDEO_S3_SCENIC_MX2_H

typedef struct scenic_mx2_t scenic_mx2_t;

#define SCENIC_MX2_MAX_WIDTH 1024

/* Produces line `line` of a frame the MX2 sends: width pixels as
   4:2:2 bytes, in the order the MX2's output sequence selects. */
typedef void (*scenic_mx2_line_fn)(void *src, int line, uint8_t *buf);

typedef struct scenic_mx2_host_t {
    void *priv;
    /* INTA, when R0020 routes the interrupt to PCI */
    void (*set_pci_irq)(void *priv, int level);
    /* a frame of decoded video over the Scenic Highway: a VSYNC, then
       height lines of width * 2 bytes */
    void (*frame)(void *priv, int width, int height, scenic_mx2_line_fn get_line, void *src);
    /* the S3 chip's I2C bus (its LPB serial port), for a digitizer on the
       board */
    void *i2c_bus;
    /* a field from the digitizer straight onto the LPB, for its Video 8 In
       and Video 16 modes: lines of line_bytes bytes, Y0-Cb-Y1-Cr */
    void (*video_in)(void *priv, int lines, int line_bytes, scenic_mx2_line_fn get_line, void *src);
    /* Diamond's capture driver uses the accelerator's LPB serial port. */
    int saa7110_on_lpb;
} scenic_mx2_host_t;

/* Persisted scenic_mx2_vpx values. With no MX2 digitizer, ViRGE defaults to
   direct LPB input. Selecting Disabled also turns off that input. VPX_TUNER
   is the VPX with the Diamond TV kit's tuner on VIN3 (Composite 2). */
enum {
    SCENIC_MX2_DIGITIZER_NONE      = 0,
    SCENIC_MX2_DIGITIZER_VPX       = 1,
    SCENIC_MX2_DIGITIZER_SAA7110   = 2,
    S3_VIDEO_INPUT_DISABLED        = 3,
    SCENIC_MX2_DIGITIZER_VPX_TUNER     = 4,
    S3_VIDEO_INPUT_SAA7110_TUNER       = 5
};

extern scenic_mx2_t *scenic_mx2_init(const scenic_mx2_host_t *host, int isa_irq, int digitizer);
extern void          scenic_mx2_close(scenic_mx2_t *dev);
extern void          scenic_mx2_reset(scenic_mx2_t *dev);
extern void          scenic_mx2_set_isa_irq(scenic_mx2_t *dev, int isa_irq);

/* The LPB Direct Read/Write address (MMFF14 bits 23:0) with its data:
   bits 23:21 000 write, 001 read; bit 20 register (else memory). */
extern uint32_t scenic_mx2_direct_read(scenic_mx2_t *dev, uint32_t addr);
extern void     scenic_mx2_direct_write(scenic_mx2_t *dev, uint32_t addr, uint32_t val);
/* a doubleword of a compressed data burst (the LPB output FIFO) */
extern void     scenic_mx2_burst_write(scenic_mx2_t *dev, uint32_t val);

#endif /*VIDEO_S3_SCENIC_MX2_H*/
