/* PC-98 Window Accelerator Boards. */
#ifndef VIDEO_PC98_WAB_H
#define VIDEO_PC98_WAB_H

enum {
    PC98_WAB_B3,
    PC98_WAB_B,
    PC98_WAB_A2
};

extern int pc98_wab_supports_a2(int machine_id);

extern const device_t pc9821a_e11_device;
extern const device_t pc98_wab_device;
extern const device_t pc98_wab_b_device;
extern const device_t pc98_wab_b3_device;

#endif
