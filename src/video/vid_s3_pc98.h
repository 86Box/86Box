/* NEC PC-9821Ap2 G8PHH S3 daughterboard, shared between the display relay and GPU. */
#ifndef VIDEO_S3_PC98_H
#define VIDEO_S3_PC98_H

extern const device_t s3_pc9821ap2_device;
void s3_pc98_init_window(void *gpu, mem_mapping_t *map);
void s3_pc98_set_window(void *gpu, bool enabled, uint32_t prefix);
void s3_pc98_select_output(void *gpu, bool selected);

#endif
