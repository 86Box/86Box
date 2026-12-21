/* PC-98 Window Accelerator Boards. */
#ifndef VIDEO_PC98_WAB_H
#define VIDEO_PC98_WAB_H

enum {
    PC98_WAB_B3,
    PC98_WAB_B,
    PC98_WAB_A2,
    PC98_WAB_MELCO_WAB_S,
    PC98_WAB_MELCO_WSN_A2F,
    PC98_WAB_MELCO_WSN_A4F,
    PC98_WAB_IODATA_GA98NB1,
    PC98_WAB_IODATA_GA98NB2,
    PC98_WAB_IODATA_GA98NB4,
    PC98_WAB_MELCO_WSN_V2,
    PC98_WAB_MELCO_WSN_V4,
    PC98_WAB_IODATA_GA1280A
};

/* 98 graphics modes that use memory a C-bus window accelerator may also
   decode: in 16-colour mode E0000h-E7FFFh is the fourth graphics plane, and
   256-colour mode (PEGC) takes the F00000h area. The PC-98 video reports
   its mode; a board that decodes those areas listens for changes. */
#define PC98_GFX_16COLOR  0x01
#define PC98_GFX_256COLOR 0x02

extern int  pc98_gfx_mode(void);
extern void pc98_gfx_mode_set(int mode);
extern void pc98_gfx_mode_listen(void (*changed)(void *priv), void *priv);

extern int pc98_wab_supports_a2(int machine_id);

extern const device_t pc9821a_e11_device;
extern const device_t pc98_wab_device;
extern const device_t pc98_wab_b_device;
extern const device_t pc98_wab_b3_device;
extern const device_t pc98_melco_wab_s_device;
extern const device_t pc98_melco_wsn_a2f_device;
extern const device_t pc98_melco_wsn_a4f_device;
extern const device_t pc98_iodata_ga98nb1_device;
extern const device_t pc98_iodata_ga98nb2_device;
extern const device_t pc98_iodata_ga98nb4_device;
extern const device_t pc98_iodata_ga1280a_device;
extern const device_t pc98_melco_wsn_v2_device;
extern const device_t pc98_melco_wsn_v4_device;

#endif
