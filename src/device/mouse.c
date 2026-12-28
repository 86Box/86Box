/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Common driver module for MOUSE devices.
 *
 * TODO:    Add the Genius bus- and serial mouse.
 *          Remove the '3-button' flag from mouse types.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2016-2018 Miran Grca.
 *          Copyright 2017-2018 Fred N. van Kempen.
 */
#include <math.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/gdbstub.h>
#include <86box/mouse.h>
#include <86box/video.h>
#include <86box/plat.h>
#include <86box/plat_unused.h>

#if defined(__APPLE__)
#define WHEEL_DELTA 1
#else
#define WHEEL_DELTA 120
#endif

typedef struct mouse_t {
    const device_t *device;
} mouse_t;

int mouse_type = 0;
int tablet_type = 0;
int mouse_input_mode;
int mouse_timed = 1;
/* Set by the automation socket: let injected input reach the emulated mouse
   without the host UI capturing the pointer. */
int mouse_automation          = 0;
static _Atomic(monitor_t *) mouse_input_monitor;

monitor_t *
mouse_get_input_monitor(void)
{
    return atomic_load(&mouse_input_monitor);
}

void
mouse_set_input_monitor(monitor_t *monitor)
{
    if (!monitor || (monitor->flags & VIDEO_MONITOR_INPUT))
        atomic_store(&mouse_input_monitor, monitor);
}

void
mouse_clear_input_monitor(monitor_t *monitor)
{
    atomic_compare_exchange_strong(&mouse_input_monitor, &monitor, NULL);
}
int tablet_tool_type          = 1; /* 0 = Puck/Cursor, 1 = Pen */

double mouse_x_abs;
double mouse_y_abs;

double mouse_sensitivity = 1.0;

pc_timer_t mouse_timer; /* mouse event timer */
pc_timer_t tablet_timer; /* tablet event timer */

static const device_t mouse_none_device = {
    .name          = "None",
    .internal_name = "none",
    .flags         = 0,
    .local         = MOUSE_TYPE_NONE,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

/* The machine supplies its own device when this is selected, the way the
   internal mouse does; tablet_reset() has nothing to add. */
static const device_t tablet_internal_device = {
    .name          = "Internal",
    .internal_name = "internal",
    .flags         = 0,
    .local         = TABLET_TYPE_INTERNAL,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

static const device_t mouse_internal_device = {
    .name          = "Internal",
    .internal_name = "internal",
    .flags         = 0,
    .local         = MOUSE_TYPE_INTERNAL,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

static mouse_t mouse_devices[] = {
    // clang-format off
    { &mouse_none_device               },
    { &mouse_internal_device           },
    { &mouse_logibus_device            },
    { &mouse_msinport_device           },
#ifdef USE_GENIBUS
    { &mouse_genibus_device            },
#endif
    { &mouse_mssystems_device          },
    { &mouse_mssystems_bus_device      },
    { &mouse_msserial_device           },
    { &mouse_msserial_ballpoint_device },
    { &mouse_ltserial_device           },
    { &mouse_ps2_device                },
    { &mouse_trackpoint_device         },
    { &mouse_upc_standalone_device     },
    { &mouse_usb_device                },
    { NULL                             }
    // clang-format on
};

static mouse_t tablet_devices[] = {
    { &mouse_none_device                },
    { &tablet_internal_device           },
    { &mouse_mtouch_device              },
    { &mouse_cga_lightpen_device        },
    { &mouse_ega_lightpen_device        },
    { &mouse_elo_device                 },
    { &mouse_ibm7690_touch_device       },
    { &mouse_pxl_380_device             },
    { &mouse_wacom_artpad_tablet_device },
    { &mouse_wacom_tablet_device        },
    { &tablet_usb_device                },
    { NULL                              }
};

static ATOMIC_DOUBLE   mouse_x;
static ATOMIC_DOUBLE   mouse_y;
static ATOMIC_INT      mouse_z;
static ATOMIC_INT      mouse_w;
static ATOMIC_INT      mouse_buttons;
static ATOMIC_INT      tablet_buttons;
static ATOMIC_INT      tablet_pressed; /* buttons pressed since the last tablet_take_pressed() */

static int             mouse_delta_b;
static int             mouse_old_b;

static void           *mouse_priv;
static void           *mouse_ex_priv;
static int             mouse_nbut;
static int             tablet_nbut;
static int             mouse_raw;
static int (*mouse_dev_poll)(void *priv);
static int (*mouse_poll_ex)(void *priv) = NULL;

static double          sample_rate = 200.0;
static double          sample_rate_tablet = 200.0;

int mouse_input_mode_initial = 0;

#ifdef ENABLE_MOUSE_LOG
int mouse_do_log = ENABLE_MOUSE_LOG;

static void
mouse_log(const char *fmt, ...)
{
    va_list ap;

    if (mouse_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define mouse_log(fmt, ...)
#endif

int
mouse_both_enabled(void)
{
    return mouse_type && tablet_type;
}

void
tablet_process(void)
{
    if ((mouse_input_mode >= 1) && mouse_poll_ex)
        mouse_poll_ex(mouse_ex_priv);
}

void
mouse_process(void)
{
    if ((mouse_input_mode >= 1) && mouse_poll_ex && !mouse_both_enabled())
        mouse_poll_ex(mouse_ex_priv);
    else if ((mouse_input_mode == 0) && (mouse_dev_poll != NULL))
        mouse_dev_poll(mouse_priv);
}

void
mouse_clear_x(void)
{
    mouse_x = 0.0;
}

void
mouse_clear_y(void)
{
    mouse_y = 0.0;
}

void
mouse_clear_coords(void)
{
    mouse_clear_x();
    mouse_clear_y();

    mouse_z = 0;
    mouse_w = 0;
}

void
mouse_clear_buttons(void)
{
    mouse_buttons  = 0x00;
    mouse_old_b    = 0x00;

    mouse_delta_b  = 0x00;
}

static double
mouse_scale_coord_x(double x, int mul)
{
    double ratio = 1.0;

    if (!mouse_raw)        
        ratio = ((double) video_primary_monitor->mon_unscaled_size_x) / video_primary_monitor->mon_picture_x;

    if (mul)
        x *= ratio;
    else
        x /= ratio;

    return x;
}

static double
mouse_scale_coord_y(double y, int mul)
{
    double ratio = 1.0;

    if (!mouse_raw)        
        ratio = ((double) video_primary_monitor->mon_efscrnsz_y) / video_primary_monitor->mon_picture_y;

    if (mul)
        y *= ratio;
    else
        y /= ratio;

    return y;
}

void
mouse_subtract_x(int *delta_x, int *o_x, int min, int max, int abs)
{
    double real_x = ATOMIC_LOAD(mouse_x);
    double smax_x;
    double rsmin_x;
    double smin_x;
    int    ds_x;
    int    scaled_x;

    rsmin_x = mouse_scale_coord_x(min, 0);
    if (abs) {
        smax_x = mouse_scale_coord_x(max, 0) + ABS(rsmin_x);
        max += ABSD(min);
        real_x += rsmin_x;
        smin_x = 0;
    } else {
        smax_x = mouse_scale_coord_x(max, 0);
        smin_x = rsmin_x;
    }

    smax_x = floor(smax_x);
    smin_x = ceil(smin_x);

    /* Default the X overflow to 1. */
    if (o_x != NULL)
        *o_x = 1;

    ds_x = mouse_scale_coord_x(real_x, 1);

    if (ds_x >= 0.0)
        scaled_x = (int) floor(mouse_scale_coord_x(real_x, 1));
    else
        scaled_x = (int) ceil(mouse_scale_coord_x(real_x, 1));

    if (real_x > smax_x) {
        if (abs) {
            *delta_x = scaled_x;
            real_x -= mouse_scale_coord_x((double) scaled_x, 0);
        } else {
            *delta_x = max;
            real_x -= smax_x;
       }
    } else if (real_x < smin_x) {
        if (abs) {
            *delta_x = scaled_x;
            real_x -= mouse_scale_coord_x((double) scaled_x, 0);
        } else {
            *delta_x = min;
            real_x += ABSD(smin_x);
        }
    } else {
        *delta_x = scaled_x;
        real_x -= mouse_scale_coord_x((double) scaled_x, 0);
        if (o_x != NULL)
            *o_x = 0;
    }

    if (abs)
        real_x -= rsmin_x;

    ATOMIC_STORE(mouse_x, real_x);
}

/* It appears all host platforms give us y in the Microsoft format
   (positive to the south), so for all non-Microsoft report formsts,
   we have to invert that. */
void
mouse_subtract_y(int *delta_y, int *o_y, int min, int max, int invert, int abs)
{
    double real_y = ATOMIC_LOAD(mouse_y);
    double smax_y;
    double rsmin_y;
    double smin_y;
    int    ds_y;
    int    scaled_y;

    if (invert)
        real_y = -real_y;

    rsmin_y = mouse_scale_coord_y(min, 0);
    if (abs) {
        smax_y = mouse_scale_coord_y(max, 0) + ABS(rsmin_y);
        max += ABSD(min);
        real_y += rsmin_y;
        smin_y = 0;
    } else {
        smax_y = mouse_scale_coord_y(max, 0);
        smin_y = rsmin_y;
    }

    smax_y = floor(smax_y);
    smin_y = ceil(smin_y);

    /* Default Y overflow to 1. */
    if (o_y != NULL)
        *o_y = 1;

    ds_y = mouse_scale_coord_y(real_y, 1);

    if (ds_y >= 0.0)
        scaled_y = (int) floor(mouse_scale_coord_y(real_y, 1));
    else
        scaled_y = (int) ceil(mouse_scale_coord_y(real_y, 1));

    if (real_y > smax_y) {
        if (abs) {
            *delta_y = scaled_y;
            real_y -= mouse_scale_coord_y((double) scaled_y, 0);
        } else {
            *delta_y = max;
            real_y -= smax_y;
       }
    } else if (real_y < smin_y) {
        if (abs) {
            *delta_y = scaled_y;
            real_y -= mouse_scale_coord_y((double) scaled_y, 0);
        } else {
            *delta_y = min;
            real_y += ABSD(smin_y);
        }
    } else {
        *delta_y = scaled_y;
        real_y -= mouse_scale_coord_y((double) scaled_y, 0);
        if (o_y != NULL)
            *o_y = 0;
    }

    if (abs)
        real_y -= rsmin_y;

    if (invert)
        real_y = -real_y;

    ATOMIC_STORE(mouse_y, real_y);
}

/* It appears all host platforms give us y in the Microsoft format
   (positive to the south), so for all non-Microsoft report formsts,
   we have to invenrt that. */
void
mouse_subtract_coords(int *delta_x, int *delta_y, int *o_x, int *o_y,
                      int min, int max, int invert, int abs)
{
    mouse_subtract_x(delta_x, o_x, min, max, abs);
    mouse_subtract_y(delta_y, o_y, min, max, invert, abs);
}

int
mouse_moved(void)
{
    int moved_x = !!((int) floor(ABSD(mouse_scale_coord_x(ATOMIC_LOAD(mouse_x), 1))));
    int moved_y = !!((int) floor(ABSD(mouse_scale_coord_y(ATOMIC_LOAD(mouse_y), 1))));

    /* Convert them to integer so we treat < 1.0 and > -1.0 as 0. */
    int ret = (moved_x || moved_y);

    return ret;
}

int
mouse_state_changed(void)
{
    int b;
    int b_mask    = (1 << mouse_nbut) - 1;
    int wheel     = (mouse_nbut >= 4);
    int hwheel    = (mouse_nbut >= 6);
    int ret;

    b = ATOMIC_LOAD(mouse_buttons);
    mouse_delta_b = (b ^ mouse_old_b);
    mouse_old_b   = b;

    ret = mouse_moved() || ((ATOMIC_LOAD(mouse_z) != 0) && wheel) || ((ATOMIC_LOAD(mouse_w) != 0) && hwheel) ||
          (mouse_delta_b & b_mask);

    return ret;
}

int
mouse_mbut_changed(void)
{
    return !!(mouse_delta_b & 0x04);
}

static void
mouse_timer_poll(UNUSED(void *priv))
{
    /* Poll at the specified sample rate. */
    timer_on_auto(&mouse_timer, 1000000.0 / sample_rate);

#ifdef USE_GDBSTUB /* avoid a KBC FIFO overflow when CPU emulation is stalled */
    if (gdbstub_step == GDBSTUB_EXEC) {
#endif
        if (mouse_timed)
            mouse_process();
#ifdef USE_GDBSTUB /* avoid a KBC FIFO overflow when CPU emulation is stalled */
    }
#endif
}

static void
tablet_timer_poll(UNUSED(void *priv))
{
    /* Poll at the specified sample rate. */
    timer_on_auto(&tablet_timer, 1000000.0 / sample_rate_tablet);

#ifdef USE_GDBSTUB /* avoid a KBC FIFO overflow when CPU emulation is stalled */
    if (gdbstub_step == GDBSTUB_EXEC) {
#endif
        tablet_process();
#ifdef USE_GDBSTUB /* avoid a KBC FIFO overflow when CPU emulation is stalled */
    }
#endif
}

/* A flood of movement piles up faster than the reports can carry it, and the
   guest's pointer then stays in a corner, deaf to later movement, until all of
   it has gone out.  So what waits is limited to MOUSE_COORD_MAX, or to the
   movement itself when that is bigger. */
#define MOUSE_COORD_MAX 4096.0

static void
mouse_add_coord(ATOMIC_DOUBLE *coord, double delta)
{
    double old = ATOMIC_LOAD(*coord);
    double sum = old + delta;
    double max = MOUSE_COORD_MAX;

    if (fabs(delta) > max)
        max = fabs(delta);
    /* A small movement after a big one must not cut the big one short. */
    if (fabs(old) > max)
        max = fabs(old);

    if (sum > max)
        sum = max;
    else if (sum < -max)
        sum = -max;

    ATOMIC_STORE(*coord, sum);
}

void
mouse_scale_fx(double x)
{
    mouse_add_coord(&mouse_x, ((double) x) * mouse_sensitivity);
}

void
mouse_scale_fy(double y)
{
    mouse_add_coord(&mouse_y, ((double) y) * mouse_sensitivity);
}

void
mouse_scale_x(int x)
{
    mouse_add_coord(&mouse_x, ((double) x) * mouse_sensitivity);
}

void
mouse_scale_y(int y)
{
    mouse_add_coord(&mouse_y, ((double) y) * mouse_sensitivity);
}

void
mouse_scalef(double x, double y)
{
    mouse_scale_fx(x);
    mouse_scale_fy(y);
}

void
mouse_scale(int x, int y)
{
    mouse_scale_x(x);
    mouse_scale_y(y);
}

void
mouse_scale_axis(int axis, int val)
{
    if (axis == 1)
        mouse_scale_y(val);
    else if (axis == 0)
        mouse_scale_x(val);
}

void
mouse_set_z(int z)
{
    ATOMIC_ADD(mouse_z, z);
}

void
mouse_clear_z(void)
{
    ATOMIC_STORE(mouse_z, 0);
}

void
mouse_set_w(int w)
{
    ATOMIC_ADD(mouse_w, w);
}

void
mouse_clear_w(void)
{
    ATOMIC_STORE(mouse_w, 0);
}

void
mouse_subtract_z(int *delta_z, int min, int max, int invert)
{
    int z = ATOMIC_LOAD(mouse_z);
    int real_z = invert ? -z : z;
    min *= WHEEL_DELTA;
    max *= WHEEL_DELTA;

#if WHEEL_DELTA > 1
    if ((real_z > -WHEEL_DELTA) && (real_z < WHEEL_DELTA)) {
        *delta_z = 0;
        return;
    } else
#endif
    if (real_z > max) {
        *delta_z = max / WHEEL_DELTA;
        real_z -= max;
    } else if (real_z < min) {
        *delta_z = min / WHEEL_DELTA;
        real_z += ABS(min);
    } else {
        *delta_z = real_z / WHEEL_DELTA;
#if WHEEL_DELTA > 1
        real_z -= ((real_z / WHEEL_DELTA) * WHEEL_DELTA);
#else
        real_z = 0;
#endif
    }

    ATOMIC_STORE(mouse_z, invert ? -real_z : real_z);
}

void
mouse_subtract_w(int *delta_w, int min, int max, int invert)
{
    int w = ATOMIC_LOAD(mouse_w);
    int real_w = invert ? -w : w;
    min *= WHEEL_DELTA;
    max *= WHEEL_DELTA;

#if WHEEL_DELTA > 1
    if ((real_w > -WHEEL_DELTA) && (real_w < WHEEL_DELTA)) {
        *delta_w = 0;
        return;
    } else
#endif
    if (real_w > max) {
        *delta_w = max / WHEEL_DELTA;
        real_w -= max;
    } else if (real_w < min) {
        *delta_w = min / WHEEL_DELTA;
        real_w += ABS(min);
    } else {
        *delta_w = real_w / WHEEL_DELTA;
#if WHEEL_DELTA > 1
        real_w -= ((real_w / WHEEL_DELTA) * WHEEL_DELTA);
#else
        real_w = 0;
#endif
    }

    ATOMIC_STORE(mouse_w, invert ? -real_w : real_w);
}

void
mouse_set_buttons_ex(int b)
{
    if (mouse_input_mode >= 1)
        ATOMIC_STORE(tablet_pressed, ATOMIC_LOAD(tablet_pressed) | (b & ~ATOMIC_LOAD(tablet_buttons)));
    ATOMIC_STORE(*(mouse_input_mode >= 1 ? &tablet_buttons : &mouse_buttons), b);
    ATOMIC_STORE(*(mouse_input_mode >= 1 ? &mouse_buttons : &tablet_buttons), 0);
}

int
mouse_get_buttons_ex(void)
{
    return ATOMIC_LOAD(mouse_buttons);
}

int
tablet_get_buttons_ex(void)
{
    return ATOMIC_LOAD(tablet_buttons);
}

/* The buttons pressed since the last call, even if already released
   -- a quick tap can go down and up between two polls of a touch screen. */
int
tablet_take_pressed(void)
{
    int b = ATOMIC_LOAD(tablet_pressed);

    ATOMIC_STORE(tablet_pressed, 0);
    return b;
}

void
mouse_set_sample_rate(double new_rate)
{
    mouse_timed = !force_constant_mouse && (new_rate > 0.0);

    timer_stop(&mouse_timer);

    sample_rate = new_rate;
    if (mouse_timed)
        timer_on_auto(&mouse_timer, 1000000.0 / sample_rate);
}

void
tablet_set_sample_rate(double new_rate)
{
    timer_stop(&tablet_timer);

    sample_rate_tablet = new_rate;
    timer_on_auto(&tablet_timer, 1000000.0 / sample_rate_tablet);
}

void
mouse_update_sample_rate(void)
{
    mouse_set_sample_rate(sample_rate);
}

/* Callback from the hardware driver. */
void
mouse_set_buttons(int buttons)
{
    // Make this an union of minimum required buttons.
    if (mouse_nbut < buttons)
        mouse_nbut = buttons;
}

/* The same for tablets, touch screens and light pens, which are counted apart
   from the mouse: only one of the two gets the host's buttons at a time. */
void
tablet_set_buttons(int buttons)
{
    if (tablet_nbut < buttons)
        tablet_nbut = buttons;
}

void
mouse_get_abs_coords(double *x_abs, double *y_abs)
{
    *x_abs = mouse_x_abs;
    *y_abs = mouse_y_abs;
}

void
mouse_set_poll_ex(int (*poll_ex)(void*), void *arg)
{
    mouse_poll_ex = poll_ex;
    mouse_ex_priv = arg;
}

void
mouse_set_poll(int (*func)(void *), void *arg)
{
    mouse_dev_poll = func;
    mouse_priv     = arg;
}

const char *
mouse_get_internal_name(int mouse)
{
    return device_get_internal_name(mouse_devices[mouse].device);
}

int
mouse_get_from_internal_name(char *s)
{
    int c = 0;

    while (mouse_devices[c].device != NULL) {
        if (!strcmp((char *) mouse_devices[c].device->internal_name, s))
            return c;
        c++;
    }

    return 0;
}

int
mouse_has_config(int mouse)
{
    if (mouse_devices[mouse].device == NULL)
        return 0;

    return (mouse_devices[mouse].device->config ? 1 : 0);
}

const device_t *
mouse_get_device(int mouse)
{
    return (mouse_devices[mouse].device);
}

const char *
tablet_get_internal_name(int tablet)
{
    return device_get_internal_name(tablet_devices[tablet].device);
}

int
tablet_get_from_internal_name(char *s)
{
    int c = 0;

    while (tablet_devices[c].device != NULL) {
        if (!strcmp((char *) tablet_devices[c].device->internal_name, s))
            return c;
        c++;
    }

    return 0;
}

int
tablet_has_config(int tablet)
{
    if (tablet_devices[tablet].device == NULL)
        return 0;

    return (tablet_devices[tablet].device->config ? 1 : 0);
}

const device_t *
tablet_get_device(int tablet)
{
    return (tablet_devices[tablet].device);
}

int
mouse_get_buttons(void)
{
    return mouse_nbut;
}

/*
   Returns the host mouse buttons that release the mouse capture, as a
   mouse_get_buttons_ex() mask.

   The middle button is used as long as the guest can not see it. Once it can,
   the thumb buttons take over, and once the guest can see those as well, there
   is no button left to spare and only the keyboard shortcut remains.

   Only the device selected by mouse_input_mode counts, as the other one does
   not get any buttons.

   The returned masks are mutually exclusive by construction.
 */
int
mouse_get_release_buttons(void)
{
    int nbut = (mouse_input_mode >= 1) ? tablet_nbut : mouse_nbut;
    int ret  = 0x00;

    if (nbut < 3)
        ret = MOUSE_RELEASE_MIDDLE;
    else if (nbut < 5)
        ret = MOUSE_RELEASE_THUMB;

    return ret;
}

/* Return number of MOUSE types we know about. */
int
mouse_get_ndev(void)
{
    return ((sizeof(mouse_devices) / sizeof(mouse_t)) - 1);
}

int
tablet_get_ndev(void)
{
    return ((sizeof(tablet_devices) / sizeof(mouse_t)) - 1);
}

void
mouse_set_raw(int raw)
{
    mouse_raw = raw;
}

static void
tablet_reset(void)
{
    if (mouse_ex_priv != NULL)
        return; /* Tablet already initialized. */

    mouse_log("TABLET: reset(type=%d, '%s')\n",
              tablet_type, tablet_devices[tablet_type].device->name);

    /* If no mouse configured, we're done. */
    if (tablet_type == 0)
        return;

    timer_add(&tablet_timer, tablet_timer_poll, NULL, 0);

    /* Poll at 100 Hz. */
    tablet_set_sample_rate(100.0);

    if ((tablet_type > 1) && (tablet_devices[tablet_type].device != NULL))
        mouse_ex_priv = device_add(tablet_devices[tablet_type].device);

    if (!mouse_both_enabled()) {
        mouse_dev_poll = mouse_poll_ex;
        mouse_priv = mouse_ex_priv;

        timer_stop(&tablet_timer);

        timer_add(&mouse_timer, mouse_timer_poll, NULL, 0);

        /* Poll at 100 Hz, the default of a PS/2 mouse. */
        mouse_set_sample_rate(100.0);
    }
}

void
mouse_reset(void)
{
    /* Clear local data. */
    mouse_clear_coords();
    mouse_clear_buttons();
    mouse_input_mode = mouse_input_mode_initial;
    tablet_reset();

    if (mouse_priv != NULL)
        return; /* Mouse already initialized. */

    mouse_log("MOUSE: reset(type=%d, '%s')\n",
              mouse_type, mouse_devices[mouse_type].device->name);

    /* If no mouse configured, we're done. */
    if (mouse_type == 0) {
        if (mouse_input_mode == 0 && tablet_type)
            mouse_input_mode = 1;
        return;
    }

    timer_add(&mouse_timer, mouse_timer_poll, NULL, 0);

    /* Poll at 100 Hz, the default of a PS/2 mouse. */
    mouse_set_sample_rate(100.0);

    if ((mouse_type > 1) && (mouse_devices[mouse_type].device != NULL)) {
        void *priv = device_add(mouse_devices[mouse_type].device);

        /* The standalone UPC adds a PS/2 mouse that registers its own poll
           data, which must not be replaced by the UPC's private data. */
        if (mouse_devices[mouse_type].device != &mouse_upc_standalone_device)
            mouse_priv = priv;
    }

    if (!tablet_type) {
        if (mouse_input_mode > 0)
            mouse_input_mode = 0;
    }
}

void
mouse_close(void)
{
    mouse_priv     = NULL;
    mouse_ex_priv  = NULL;
    mouse_nbut     = 0;
    tablet_nbut    = 0;
    mouse_dev_poll = NULL;
    mouse_poll_ex  = NULL;

    if (mouse_type)
        timer_stop(&mouse_timer);
    if (tablet_type)
        timer_stop(&tablet_timer);
}

/* Initialize the mouse module. */
void
mouse_init(void)
{
    /* Initialize local data. */
    mouse_clear_coords();
    mouse_clear_buttons();

    mouse_type     = MOUSE_TYPE_NONE;
    mouse_priv     = NULL;
    mouse_nbut     = 0;
    tablet_nbut    = 0;
    mouse_dev_poll = NULL;
}
