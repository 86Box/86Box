/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          X11 Xinput2 mouse input module.
 *
 * Authors: Cacodemon345
 *          RichardG <richardg867@gmail.com>
 *
 *          Copyright 2022 Cacodemon345.
 *          Copyright 2023 RichardG.
 */
#include <QDebug>
#include <QThread>
#include <QProcess>
#include <QApplication>
#include <QAbstractNativeEventFilter>
#include <QCursor>
#include <QWidget>
#include <QWindow>
#include <QPointer>

#include "qt_mainwindow.hpp"
extern MainWindow *main_window;

#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>

#include <atomic>

extern "C" {
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <X11/extensions/XInput2.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <errno.h>

#include <86box/86box.h>
#include <86box/mouse.h>
#include <86box/plat.h>
}

static Display            *disp       = nullptr;
static QThread            *procThread = nullptr;
static QWidget            *grab_widget = nullptr;
/* The widget holding the pointer grab: the main window's renderer, or a
   secondary monitor window that accepts input. */
static QPointer<QWidget>   capture_widget;
/* The native window the pointer is kept in while captured. Written
   by the GUI thread, read by the input thread, which never touches Qt. */
static std::atomic<Window> capture_xwindow { None };
/* Wakes the input thread out of its wait for X events, for exit. */
static int                 wake_pipe[2] = { -1, -1 };
static std::atomic<double> xi2_mouse_abs_x = 0, xi2_mouse_abs_y = 0;
static int                 xi2opcode      = 0;
static double              prev_coords[2] = { 0.0 };
static Time                prev_time      = 0;

static XErrorHandler prev_error_handler = nullptr;

/* The capturing window can be destroyed (a secondary monitor window closing)
   between reading its ID and using it. Xlib's default handler would end the
   process over the resulting BadWindow, so swallow errors on our connection. */
static int
xinput2_error_handler(Display *d, XErrorEvent *e)
{
    if (d == disp)
        return 0;
    return prev_error_handler ? prev_error_handler(d, e) : 0;
}

/* Based on SDL2. */
static void
parse_valuators(const double        *input_values,
                const unsigned char *mask, int mask_len,
                double *output_values, int output_values_len)
{
    int i   = 0;
    int z   = 0;
    int top = mask_len * 8;
    if (top > 16)
        top = 16;

    memset(output_values, 0, output_values_len * sizeof(output_values[0]));
    for (; i < top && z < output_values_len; i++) {
        if (XIMaskIsSet(mask, i)) {
            output_values[z] = *input_values;
            input_values++;
        }
        z++;
    }
}

static std::atomic<bool> exitthread { false };

static int
xinput2_get_xtest_pointer(const XIDeviceInfo *info, int devs)
{
    /* The XTEST pointer events injected by VNC servers to move the cursor always report
       absolute coordinates, despite XTEST declaring relative axes (related: SDL issue 1836).
       This looks for the XTEST pointer so that we can assume it's absolute as a workaround.

       TigerVNC publishes both the XTEST pointer and a TigerVNC pointer, but actual
       RawMotion events are published using the TigerVNC pointer */
    const XIDeviceInfo *dev;
    for (int i = 0; i < devs; i++) {
        dev = &info[i];
        if ((dev->use == XISlavePointer) && !strcmp(dev->name, "TigerVNC pointer"))
            return dev->deviceid;
    }
    /* Steam Input on SteamOS uses XTEST the intended way for trackpad movement.
       Hope nobody is remoting into their Steam Deck with a non-TigerVNC server. */
    for (int i = 0; i < devs; i++) {
        dev = &info[i];
        if ((dev->use == XISlavePointer) && !strncmp(dev->name, "Valve Software Steam Deck", 25))
            return -1;
    }
    for (int i = 0; i < devs; i++) {
        dev = &info[i];
        if ((dev->use == XISlavePointer) && !strcmp(dev->name, "Virtual core XTEST pointer"))
            return dev->deviceid;
    }
    return -1;
}

static const XIDeviceInfo *
xinput2_find_device(const XIDeviceInfo *info, int count, int deviceid)
{
    for (int i = 0; i < count; i++) {
        if (info[i].deviceid == deviceid)
            return &info[i];
    }
    return nullptr;
}

void
xinput2_proc()
{
    Window win;
    win = DefaultRootWindow(disp);

    XIDeviceInfo *devices = nullptr;
    int           num_devices = 0;
    int           xtest_pointer = -1;
    Window        cached_window = None;
    Window        cached_root = None;
    Time          cached_time = 0;
    int           cached_center_x = 0;
    int           cached_center_y = 0;

    unsigned char motion_mask[XIMaskLen(XI_LASTEVENT)] {};
    unsigned char change_mask[XIMaskLen(XI_LASTEVENT)] {};
    XISetMask(motion_mask, XI_RawMotion);
    XISetMask(motion_mask, XI_Motion);
    XISetMask(change_mask, XI_DeviceChanged);
    XISetMask(change_mask, XI_HierarchyChanged);
    XIEventMask masks[] = {
        { XIAllMasterDevices, sizeof(motion_mask), motion_mask },
        { XIAllDevices, sizeof(change_mask), change_mask }
    };
    XISelectEvents(disp, win, masks, 2);

    XSync(disp, False);
    const int xfd = ConnectionNumber(disp);
    while (!exitthread) {
        /* Wait for X events or an exit request rather than block in
           XNextEvent(), which would hold up exit until the mouse moves. */
        if (!XPending(disp)) {
            pollfd fds[2] = {
                { xfd, POLLIN, 0 },
                { wake_pipe[0], POLLIN, 0 }
            };
            const int nfds = (wake_pipe[0] >= 0) ? 2 : 1;
            if ((poll(fds, nfds, -1) < 0) && (errno != EINTR))
                break;
            if (exitthread)
                break;
            if (!XPending(disp))
                continue;
        }

        XEvent               ev;
        XGenericEventCookie *cookie = (XGenericEventCookie *) &ev.xcookie;
        XNextEvent(disp, (XEvent *) &ev);

        if (XGetEventData(disp, cookie) && (cookie->type == GenericEvent) && (cookie->extension == xi2opcode)) {
            const XIRawEvent *rawev     = (const XIRawEvent *) cookie->data;
            double            coords[2] = { 0.0 };

            switch (cookie->evtype) {
                case XI_Motion:
                    {
                        if (!mouse_capture)
                            break;
                        const XIDeviceEvent *devev = (const XIDeviceEvent *) cookie->data;
                        parse_valuators(devev->valuators.values, devev->valuators.mask, devev->valuators.mask_len, coords, 2);

                        /* XIDeviceEvent and XIRawEvent share the XIEvent base struct, which
                           doesn't contain deviceid, but that's at the same offset on both. */
                        goto common_motion;
                    }

                case XI_RawMotion:
                    {
                        if (!mouse_capture)
                            break;
                        parse_valuators(rawev->raw_values, rawev->valuators.mask, rawev->valuators.mask_len, coords, 2);
common_motion:
                        /* Ignore duplicated events. */
                        if ((rawev->time == prev_time) && (coords[0] == prev_coords[0]) && (coords[1] == prev_coords[1]))
                            break;

                        const XIDeviceInfo *xidevinfo = xinput2_find_device(devices, num_devices, rawev->deviceid);
                        if (!xidevinfo) {
                            if (devices)
                                XIFreeDeviceInfo(devices);
                            num_devices = 0;
                            /* Query all devices: a queued event may refer to a removed device. */
                            devices = XIQueryDevice(disp, XIAllDevices, &num_devices);
                            if (!devices)
                                num_devices = 0;
                            xtest_pointer = xinput2_get_xtest_pointer(devices, num_devices);
                            xidevinfo = xinput2_find_device(devices, num_devices, rawev->deviceid);
                        }
                        if (xidevinfo) {
                            /* Process the device's axes. */
                            int axis = 0;
                            for (int i = 0; i < xidevinfo->num_classes; i++) {
                                const XIValuatorClassInfo *v = (const XIValuatorClassInfo *) xidevinfo->classes[i];
                                if (v->type == XIValuatorClass) {
                                    /* Is this an absolute or relative axis? */
                                    if ((v->mode == XIModeRelative) && (rawev->sourceid != xtest_pointer)) {
                                        /* Set relative coordinates. */
                                        if (axis == 0)
                                            mouse_scale_fx(coords[axis]);
                                        else
                                            mouse_scale_fy(coords[axis]);
                                    } else {
                                        /* Convert absolute value range to pixel granularity, then to relative coordinates. */
                                        int    disp_screen = XDefaultScreen(disp);
                                        double abs_div;
                                        if (axis == 0) {
                                            if (v->mode == XIModeRelative) {
                                                /* XTEST axes have dummy min/max values because they're nominally relative,
                                                   but in practice, the injected absolute coordinates are already in pixels. */
                                                abs_div = coords[axis];
                                            } else {
                                                abs_div = (v->max - v->min) / (double) XDisplayWidth(disp, disp_screen);
                                                if (abs_div <= 0)
                                                    abs_div = 1;
                                                abs_div = (coords[axis] - v->min) / abs_div;
                                            }

                                            if (xi2_mouse_abs_x != 0)
                                                mouse_scale_fx(abs_div - xi2_mouse_abs_x);
                                            xi2_mouse_abs_x = abs_div;
                                        } else {
                                            if (v->mode == XIModeRelative) {
                                                /* Same as above. */
                                                abs_div = coords[axis];
                                            } else {
                                                abs_div = (v->max - v->min) / (double) XDisplayHeight(disp, disp_screen);
                                                if (abs_div <= 0)
                                                    abs_div = 1;
                                                abs_div = (coords[axis] - v->min) / abs_div;
                                            }

                                            if (xi2_mouse_abs_y != 0)
                                                mouse_scale_fy(abs_div - xi2_mouse_abs_y);
                                            xi2_mouse_abs_y = abs_div;
                                        }
                                    }
                                    prev_coords[axis] = coords[axis];
                                    if (++axis >= 2) /* stop after X and Y processed */
                                        break;
                                }
                            }
                        }

                        prev_time = rawev->time;
                        /* Keep the pointer in the middle of the capturing window. Work in
                           native coordinates: the window may be on another monitor, and
                           Qt's global coordinates differ from X11's when screens are scaled. */
                        const Window window = capture_xwindow.load();
                        if (window == None)
                            break;
                        const bool stale = (rawev->time - cached_time) > 250;
                        if ((window != cached_window) || (cached_root == None) || stale) {
                            XWindowAttributes winattrib {};
                            Window            child = None;
                            cached_window = window;
                            cached_time   = rawev->time;
                            cached_root   = None;
                            if (XGetWindowAttributes(disp, window, &winattrib) &&
                                XTranslateCoordinates(disp, window, winattrib.root, winattrib.width / 2, winattrib.height / 2,
                                                      &cached_center_x, &cached_center_y, &child))
                                cached_root = winattrib.root;
                        }
                        if (cached_root != None) {
                            XWarpPointer(disp, None, cached_root, 0, 0, 0, 0, cached_center_x, cached_center_y);
                            XFlush(disp);
                        }

                        break;
                    }

                case XI_DeviceChanged:
                case XI_HierarchyChanged:
                    /* Invalidate even when uncaptured; refresh on the next motion. */
                    if (devices)
                        XIFreeDeviceInfo(devices);
                    devices = nullptr;
                    num_devices = 0;
                    xtest_pointer = -1;
                    break;
            }
        }

        XFreeEventData(disp, cookie);
    }
    if (devices)
        XIFreeDeviceInfo(devices);
    XCloseDisplay(disp);
}

void
xinput2_exit()
{
    /* This also runs from atexit(), after the application object is gone. */
    if (QCoreApplication::instance()) {
        if (capture_widget)
            capture_widget->releaseMouse();
        capture_widget = nullptr;
    }
    capture_xwindow = None;

    if (exitthread.exchange(true))
        return;
    if (!procThread)
        return;

    if (wake_pipe[1] >= 0) {
        const char c = 0;
        while ((write(wake_pipe[1], &c, 1) < 0) && (errno == EINTR))
            ;
    }
    if (!procThread->wait(5000)) {
        qWarning() << "XInput2 thread did not exit in time";
        procThread->terminate();
        procThread->wait();
    }
    delete procThread;
    procThread = nullptr;
    for (auto &fd : wake_pipe) {
        if (fd >= 0)
            close(fd);
        fd = -1;
    }
}

void
xinput2_set_grab_widget(QWidget *widget)
{
    grab_widget = widget;
}

/* The widget to grab the pointer for, given the window to capture into. */
static QWidget *
xinput2_widget_for(QWindow *window)
{
    QWindow *toplevel = window;
    while (toplevel && toplevel->parent())
        toplevel = toplevel->parent();
    if (!toplevel || (main_window && (toplevel == main_window->windowHandle())))
        return grab_widget;

    for (auto *widget : QApplication::topLevelWidgets()) {
        if (widget->windowHandle() == toplevel)
            return widget;
    }
    return grab_widget;
}

void
xinput2_mouse_capture(QWindow *window)
{
    if (capture_widget)
        capture_widget->releaseMouse();

    capture_widget = xinput2_widget_for(window);
    if (!capture_widget)
        return;

    capture_widget->grabMouse(QCursor(Qt::BlankCursor));
    /* Centre on the grabbing widget itself (the main window's renderer is a
       native child window), the same point RendererStack re-centres Qt's
       cursor on, so the two do not pull the pointer back and forth. */
    capture_xwindow = (Window) capture_widget->winId();
}

void
xinput2_mouse_uncapture()
{
    capture_xwindow = None;
    if (capture_widget)
        capture_widget->releaseMouse();
    capture_widget = nullptr;
}

void
xinput2_init()
{
    disp = XOpenDisplay(nullptr);
    if (!disp) {
        qWarning() << "Cannot open current X11 display";
        return;
    }
    auto event = 0;
    auto err   = 0;
    auto minor = 1;
    auto major = 2;
    if (XQueryExtension(disp, "XInputExtension", &xi2opcode, &event, &err)) {
        if (XIQueryVersion(disp, &major, &minor) == Success) {
            if (pipe(wake_pipe) == 0) {
                fcntl(wake_pipe[0], F_SETFD, FD_CLOEXEC);
                fcntl(wake_pipe[1], F_SETFD, FD_CLOEXEC);
            } else
                wake_pipe[0] = wake_pipe[1] = -1;
            prev_error_handler = XSetErrorHandler(xinput2_error_handler);
            procThread = QThread::create(xinput2_proc);
            procThread->start();
            /* Stop the thread while Qt is still up, whichever way we exit. */
            QObject::connect(qApp, &QCoreApplication::aboutToQuit, xinput2_exit);
            atexit(xinput2_exit);
            return;
        }
    }
}
