/* PC-98 Window Accelerator Boards. */
#ifndef VIDEO_PC98_WAB_H
#define VIDEO_PC98_WAB_H

enum {
    PC98_WAB_B3,
    PC98_WAB_B
};

extern const device_t pc98_wab_device;
extern const device_t pc98_wab_b_device;
extern const device_t pc98_wab_b3_device;
/* GD5430 built into the PC-9801BX4 motherboard. */
extern const device_t pc98_gd5430_onboard_device;

#endif
