#ifndef EMU_VID_PC98_CORE_H
#define EMU_VID_PC98_CORE_H

#include <86box/vid_pc98.h>

uint16_t pc98_gvram_gdc_read(void *opaque, uint32_t addr);
void     pc98_gvram_gdc_write(void *opaque, uint32_t addr, uint16_t data);
void     pc98_egc_reset(pc98_egc_t *e);
void     pc98_egc_reg_write(pc98_video_t *v, unsigned reg, uint16_t data, uint16_t mem_mask);
void     pc98_grcg_tile_write(pc98_video_t *v, uint8_t data);
void     pc98_pegc_reset(pc98_video_t *v);
uint32_t pc98_cg_offset(const pc98_video_t *v, uint32_t line, uint32_t lr, int *writable);
uint8_t  pc98_cg_read(const pc98_video_t *v, uint32_t off);
void     pc98_cg_write(pc98_video_t *v, uint32_t off, int writable, uint8_t data);

#endif
