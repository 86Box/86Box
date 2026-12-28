/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the mouse driver.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2016-2019 Miran Grca.
 *          Copyright 2017-2019 Fred N. van Kempen.
 */
#ifndef EMU_MOUSE_H
#define EMU_MOUSE_H

#ifndef __cplusplus
/* Yes, a big no-no, but I'm saving myself time here. */
#include <stdatomic.h>
#endif

#define MOUSE_TYPE_NONE     0 /* no mouse configured */
#define MOUSE_TYPE_INTERNAL 1 /* machine has internal mouse */
#define TABLET_TYPE_INTERNAL 1 /* machine has an internal touch screen */
#define MOUSE_TYPE_LOGIBUS  2 /* Logitech/ATI Bus Mouse */
#define MOUSE_TYPE_INPORT   3 /* Microsoft InPort Mouse */
#if 0
#    define MOUSE_TYPE_GENIBUS 4 /* Genius Bus Mouse */
#endif
#define MOUSE_TYPE_MSYSTEMS  5  /* Mouse Systems mouse */
#define MOUSE_TYPE_MICROSOFT 6  /* Microsoft 2-button Serial Mouse */
#define MOUSE_TYPE_MS3BUTTON 7  /* Microsoft 3-button Serial Mouse */
#define MOUSE_TYPE_MSWHEEL   8  /* Microsoft Serial Wheel Mouse */
#define MOUSE_TYPE_LOGITECH  9  /* Logitech 2-button Serial Mouse */
#define MOUSE_TYPE_LT3BUTTON 10 /* Logitech 3-button Serial Mouse */
#define MOUSE_TYPE_PS2       11 /* PS/2 series Bus Mouse */
#define MOUSE_TYPE_WACOM     12 /* WACOM tablet */
#define MOUSE_TYPE_WACOMARTP 13 /* WACOM tablet (ArtPad) */
#define MOUSE_TYPE_MSYSTEMSB 14 /* Mouse Systems bus mouse */
#define MOUSE_TYPE_MSBPOINT  15 /* Microsoft Serial BallPoint mouse */
#define MOUSE_TYPE_PS2_QPORT 27 /* PS/2 QuickPort series Bus Mouse */

#define MOUSE_TYPE_TRACKPOINT 0x20 /* PS/2 mouse is an IBM TrackPoint (E2h extended commands) */
#define MOUSE_TYPE_QPORT     0x40 /* Mouse is an on-board version of one of the above. */
#define MOUSE_TYPE_ONBOARD   0x80 /* Mouse is an on-board version of one of the above. */

/* Masks returned by mouse_get_release_buttons(). */
#define MOUSE_RELEASE_MIDDLE 0x04 /* Middle button */
#define MOUSE_RELEASE_THUMB  0x18 /* Thumb buttons (buttons 4 and 5) */

struct serial_backend_s;

#ifdef __cplusplus
extern "C" {
#endif

struct monitor_t;

extern int    mouse_type;
extern int    tablet_type;
extern int    mouse_input_mode_initial;
extern int    mouse_input_mode; /* 2 = Absolute (Visible Crosshair), 1 = Absolute, 0 = Relative */
extern int    mouse_timed; /* 1 = Timed, 0 = Constant */
extern int    mouse_automation; /* input injected by the automation socket */
extern struct monitor_t *mouse_get_input_monitor(void);
extern void mouse_set_input_monitor(struct monitor_t *monitor);
extern void mouse_clear_input_monitor(struct monitor_t *monitor);
#define mouse_tablet_in_proximity (mouse_get_input_monitor() != NULL)
extern double mouse_x_abs;
extern double mouse_y_abs;
extern int    tablet_tool_type;
extern double mouse_sensitivity;

extern void mouse_ps2_trackpoint_wire(int present, int connected);

#ifdef EMU_DEVICE_H
extern void           *mouse_ps2_init(const device_t *);

extern const device_t mouse_logibus_device;
extern const device_t mouse_logibus_onboard_device;
extern const device_t mouse_msinport_device;
#    ifdef USE_GENIBUS
extern const device_t mouse_genibus_device;
#    endif
extern const device_t mouse_mssystems_device;
extern const device_t mouse_mssystems_bus_device;
extern const device_t mouse_msserial_device;
extern const device_t mouse_msserial_ballpoint_device;
extern const device_t mouse_ltserial_device;
extern const device_t mouse_ps2_device;
extern const device_t mouse_trackpoint_device;
extern const device_t mouse_usb_device;
extern const device_t tablet_usb_device;
extern const device_t mouse_upc_device;
extern const device_t mouse_upc_standalone_device;
extern const device_t mouse_pxl_380_device;
extern const device_t mouse_wacom_tablet_device;
extern const device_t mouse_wacom_artpad_tablet_device;
extern const device_t mouse_mtouch_device;
extern const device_t mouse_elo_device;
/* The IBM 7690 optical touch panel at interface-adapter ports F300h-F303h. */
extern const device_t mouse_ibm7690_touch_device;
extern const device_t mouse_cga_lightpen_device;
extern const device_t mouse_ega_lightpen_device;
/* DEC VAXmate three-button Digital mouse on the SCN2661 USART. */
extern const device_t vaxmate_mouse_device;
#endif

extern int             mouse_both_enabled(void);
extern void            mouse_clear_x(void);
extern void            mouse_clear_y(void);
extern void            mouse_clear_coords(void);
extern void            mouse_clear_buttons(void);
extern void            mouse_subtract_x(int *delta_x, int *o_x, int min, int max, int abs);
extern void            mouse_subtract_y(int *delta_y, int *o_y, int min, int max, int invert, int abs);
extern void            mouse_subtract_coords(int *delta_x, int *delta_y, int *o_x, int *o_y,
                                             int min, int max, int invert, int abs);
extern  int            mouse_moved(void);
extern  int            mouse_state_changed(void);
extern  int            mouse_mbut_changed(void);
extern void            mouse_scale_fx(double x);
extern void            mouse_scale_fy(double y);
extern void            mouse_scale_x(int x);
extern void            mouse_scale_y(int y);
extern void            mouse_scalef(double x, double y);
extern void            mouse_scale(int x, int y);
extern void            mouse_scale_axis(int axis, int val);
extern void            mouse_set_z(int z);
extern void            mouse_clear_z(void);
extern void            mouse_subtract_z(int *delta_z, int min, int max, int invert);
extern void            mouse_set_w(int w);
extern void            mouse_clear_w(void);
extern void            mouse_subtract_w(int *delta_w, int min, int max, int invert);
extern void            mouse_set_buttons_ex(int b);
extern int             mouse_get_buttons_ex(void);
extern int             tablet_get_buttons_ex(void);
extern int             tablet_take_pressed(void);
extern void            mouse_set_sample_rate(double new_rate);
extern void            mouse_update_sample_rate(void);
extern void            mouse_set_buttons(int buttons);
extern void            tablet_set_buttons(int buttons);
extern void            mouse_get_abs_coords(double *x_abs, double *y_abs);
extern void            mouse_process(void);
extern void            mouse_set_poll_ex(int (*poll_ex)(void*), void *arg);
extern void            mouse_set_poll(int (*f)(void *), void *);
extern const char *    mouse_get_internal_name(int mouse);
extern int             mouse_get_from_internal_name(char *s);
extern int             mouse_has_config(int mouse);
extern const char *    tablet_get_internal_name(int mouse);
extern int             tablet_get_from_internal_name(char *s);
extern int             tablet_has_config(int mouse);
#ifdef EMU_DEVICE_H
extern const device_t *mouse_get_device(int mouse);
extern const device_t *tablet_get_device(int mouse);
#endif
extern int             mouse_get_buttons(void);
extern int             mouse_get_release_buttons(void);
extern int             mouse_get_ndev(void);
extern int             tablet_get_ndev(void);
extern void            mouse_set_raw(int raw);
extern void            mouse_reset(void);
extern void            mouse_close(void);
extern void            mouse_init(void);

extern void            mouse_bus_set_irq(void *priv, int irq);

extern void            mouse_upc_set_irq(int num, uint16_t irq, void *priv);
extern void            mouse_upc_port_handler(int num, int set, uint16_t port, void *priv);
extern void            mouse_upc_handler(int set, uint16_t port, void *priv);

/* The USART the VAXmate mouse hangs on takes it as its backend. */
extern const struct serial_backend_s *vaxmate_mouse_backend(void);

#ifdef __cplusplus
}
#endif

#endif /*EMU_MOUSE_H*/
