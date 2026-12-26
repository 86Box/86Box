/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USB HID mouse, keyboard and tablet, written from the Device
 *          Class Definition for Human Interface Devices (HID) Version
 *          1.11 (2001), the HID Usage Tables Version 1.12 (October 28,
 *          2004), the Universal Serial Bus Specification Revision 1.1
 *          (September 23, 1998) and Microsoft's USB HID to PS/2 Scan
 *          Code Translation Table (revised April 2, 2004): a low-speed
 *          boot-interface mouse with three buttons and a wheel, a
 *          low-speed boot-interface keyboard with a second interface
 *          for its Consumer and System Control keys, and a full-speed
 *          absolute pointer with three buttons and a wheel that follows
 *          the host pointer, and USB Joysticks and Gamepads.
 *
 * Authors: skiretic, <skiretic@proton.me>
 *          Jasmine Iwanek, <jriwanek@gmail.com>
 *
 *          Copyright 2026 skiretic.
 *          Copyright 2026 Jasmine Iwanek.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/mouse.h>
#include <86box/keyboard.h>
#include <86box/thread.h>
#include <86box/video.h>
#include <86box/usb_dev.h>
#include <86box/gameport.h>
#include <86box/plat_unused.h>

#define HID_GET_REPORT   0x01
#define HID_GET_IDLE     0x02
#define HID_GET_PROTOCOL 0x03
#define HID_SET_REPORT   0x09
#define HID_SET_IDLE     0x0a
#define HID_SET_PROTOCOL 0x0b

/* Idle rate state for SET_IDLE and GET_IDLE (HID 1.11 s7.2.4, p. 53 / PDF 63). */
typedef struct hid_idle_t {
    uint8_t  rate;    /* in 4 ms units; 0 = report only on a change */
    uint8_t  next;    /* a rate that takes effect after the current period's report */
    uint8_t  pending; /* next is waiting */
    uint64_t last_us; /* time of the last report on the interrupt pipe */
} hid_idle_t;

/* Emulated time in microseconds. TIMER_USEC is the number of tsc ticks per
   microsecond, scaled by 2^32. */
static uint64_t
hid_now_us(void)
{
    return (uint64_t) ((double) tsc * 4294967296.0 / (double) TIMER_USEC);
}

/* A new idle rate acts as if it had been set right after the last report,
   unless it arrives within 4 ms of the end of the running period; then it
   waits until that period's report has gone out (HID 1.11 s7.2.4, Latency,
   p. 53 / PDF 63). With rate 0 no period is running. If the time already
   past the last report exceeds a new, shorter rate, hid_idle_due() is true
   at the next poll, which gives the immediate report the spec asks for. */
static void
hid_idle_set(hid_idle_t *idle, uint8_t rate)
{
    if ((idle->rate != 0) && ((hid_now_us() + 4000ULL) > (idle->last_us + (uint64_t) idle->rate * 4000ULL))) {
        idle->next    = rate;
        idle->pending = 1;
    } else {
        idle->rate    = rate;
        idle->pending = 0;
    }
}

static void
hid_idle_reported(hid_idle_t *idle)
{
    idle->last_us = hid_now_us();
    if (idle->pending) {
        idle->rate    = idle->next;
        idle->pending = 0;
    }
}

/* True when a full idle period has passed since the last report: the device
   sends its current report again even though nothing changed (HID 1.11
   s7.2.4, p. 53 / PDF 63). */
static int
hid_idle_due(const hid_idle_t *idle)
{
    return (idle->rate != 0) && ((hid_now_us() - idle->last_us) >= ((uint64_t) idle->rate * 4000ULL));
}

#define HID_MOUSE_RDESC_MAX 96

/* The boot mouse report descriptor (HID 1.11 Appendix B.2, p. 61 / PDF 71),
   built for the chosen number of buttons. The first three bytes keep the
   boot layout, which is all a BIOS reads (HID 1.11 Appendix B, p. 59 /
   PDF 69): buttons 1-3, X, Y. After them come the wheel (4 or more
   buttons), the horizontal wheel as AC Pan (6 buttons) and buttons 4 and 5
   (5 or more buttons). */
static int
hid_mouse_build_desc(uint8_t *d, int nbut)
{
    const int nb3 = (nbut < 3) ? nbut : 3;
    int       n   = 0;

#define PUT(...)                                         \
    do {                                                 \
        const uint8_t item[] = { __VA_ARGS__ };          \
        memcpy(&d[n], item, sizeof(item));               \
        n += sizeof(item);                               \
    } while (0)

    PUT(0x05, 0x01);       /* Usage Page (Generic Desktop) */
    PUT(0x09, 0x02);       /* Usage (Mouse) */
    PUT(0xa1, 0x01);       /* Collection (Application) */
    PUT(0x09, 0x01);       /*   Usage (Pointer) */
    PUT(0xa1, 0x00);       /*   Collection (Physical) */
    PUT(0x05, 0x09);       /*     Usage Page (Button) */
    PUT(0x19, 0x01);       /*     Usage Minimum (1) */
    PUT(0x29, nb3);        /*     Usage Maximum (buttons 1-3) */
    PUT(0x15, 0x00);       /*     Logical Minimum (0) */
    PUT(0x25, 0x01);       /*     Logical Maximum (1) */
    PUT(0x75, 0x01);       /*     Report Size (1) */
    PUT(0x95, nb3);        /*     Report Count */
    PUT(0x81, 0x02);       /*     Input (Data, Variable, Absolute) */
    if (nb3 < 8) {
        PUT(0x95, 0x01);   /*     Report Count (1) */
        PUT(0x75, 8 - nb3);/*     Report Size (padding) */
        PUT(0x81, 0x01);   /*     Input (Constant) */
    }
    PUT(0x05, 0x01);       /*     Usage Page (Generic Desktop) */
    PUT(0x09, 0x30);       /*     Usage (X) */
    PUT(0x09, 0x31);       /*     Usage (Y) */
    if (nbut >= 4)
        PUT(0x09, 0x38);   /*     Usage (Wheel) */
    PUT(0x15, 0x81);       /*     Logical Minimum (-127) */
    PUT(0x25, 0x7f);       /*     Logical Maximum (127) */
    PUT(0x75, 0x08);       /*     Report Size (8) */
    PUT(0x95, (nbut >= 4) ? 0x03 : 0x02); /* Report Count */
    PUT(0x81, 0x06);       /*     Input (Data, Variable, Relative) */
    if (nbut >= 6) {
        PUT(0x05, 0x0c);   /*     Usage Page (Consumer) */
        PUT(0x0a, 0x38, 0x02); /* Usage (AC Pan) */
        PUT(0x95, 0x01);   /*     Report Count (1) */
        PUT(0x81, 0x06);   /*     Input (Data, Variable, Relative) */
    }
    if (nbut >= 5) {
        PUT(0x05, 0x09);   /*     Usage Page (Button) */
        PUT(0x19, 0x04);   /*     Usage Minimum (4) */
        PUT(0x29, 0x05);   /*     Usage Maximum (5) */
        PUT(0x15, 0x00);   /*     Logical Minimum (0) */
        PUT(0x25, 0x01);   /*     Logical Maximum (1) */
        PUT(0x75, 0x01);   /*     Report Size (1) */
        PUT(0x95, 0x02);   /*     Report Count (2) */
        PUT(0x81, 0x02);   /*     Input (Data, Variable, Absolute) */
        PUT(0x95, 0x01);   /*     Report Count (1) */
        PUT(0x75, 0x06);   /*     Report Size (6) */
        PUT(0x81, 0x01);   /*     Input (Constant) */
    }
    PUT(0xc0);             /*   End Collection */
    PUT(0xc0);             /* End Collection */
#undef PUT

    return n;
}

static const uint8_t hid_mouse_dev_desc[18] = {
    18, 0x01,   /* bLength, DEVICE */
    0x10, 0x01, /* bcdUSB 1.10 */
    0x00, 0x00, 0x00,
    8,          /* bMaxPacketSize0: the only size allowed at low speed (USB 1.1 s5.5.3, p. 37 / PDF 53) */
    0x09, 0x12, /* idVendor: 1209h (pid.codes) */
    0xb1, 0x86, /* idProduct: 86B1h */
    0x00, 0x01, /* bcdDevice */
    1, 2, 0,    /* iManufacturer, iProduct, iSerialNumber */
    1           /* bNumConfigurations */
};

#define HID_MOUSE_CFG_LEN (9 + 9 + 9 + 7)

static const uint8_t hid_mouse_cfg_desc[HID_MOUSE_CFG_LEN] = {
    /* Configuration */
    9, 0x02, HID_MOUSE_CFG_LEN, 0x00, 1, 1, 0,
    0x80, /* bus powered, no remote wakeup */
    50,   /* 100 mA, in 2 mA units */
    /* Interface 0: HID, boot subclass, mouse protocol (HID 1.11 s4.2-4.3, p. 8-9 / PDF 18-19) */
    9, 0x04, 0, 0, 1, 0x03, 0x01, 0x02, 0,
    /* HID descriptor, between interface and endpoint (HID 1.11 s7.1, p. 48 / PDF 58) */
    9, 0x21, 0x11, 0x01, 0, 1, 0x22, 0x00, 0x00, /* wDescriptorLength is set at init */
    /* Endpoint 1 IN, interrupt, 8 bytes, 10 ms: the shortest period a
       low-speed endpoint may ask for (USB 1.1 s5.7.4, p. 45 / PDF 61) */
    7, 0x05, 0x81, 0x03, 8, 0x00, 10
};

static const char *const hid_mouse_strings[] = {
    "86Box",
    "USB Mouse"
};

typedef struct hid_mouse_t {
    usb_dev_t  usb;
    uint8_t    cfg[HID_MOUSE_CFG_LEN]; /* the configuration descriptor, with the chosen bcdHID */
    uint8_t    protocol; /* 0 boot, 1 report */
    hid_idle_t idle;
    uint8_t    buttons;  /* the buttons in the last report */
    int        nbut;     /* 2 to 6, as for the PS/2 mouse */
    uint8_t    mask;     /* the button bits in use */
    uint8_t    rdesc[HID_MOUSE_RDESC_MAX];
    int        rdesc_len;
} hid_mouse_t;

static int
hid_mouse_report(hid_mouse_t *dev, uint8_t *buf)
{
    int dx;
    int dy;
    int dz = 0;
    int dw = 0;
    int ox;
    int oy;
    int n;

    /* HID Y grows as the mouse moves toward the user, which is down the
       screen, as the host's Y does. Wheel values grow as the wheel rolls away
       from the user (HID Usage Tables 1.12 s4.2-4.3, p. 29 / PDF 29), as
       86Box's wheel count does. In tablet mode the host wheel goes to the
       tablet, so the mouse reports 0. */
    mouse_subtract_coords(&dx, &dy, &ox, &oy, -127, 127, 0, 0);
    if (mouse_input_mode == 0) {
        if (dev->nbut >= 4)
            mouse_subtract_z(&dz, -127, 127, 0);
        if (dev->nbut >= 6)
            mouse_subtract_w(&dw, -127, 127, 0);
    }
    dev->buttons = mouse_get_buttons_ex() & dev->mask;

    buf[0] = dev->buttons & 0x07;
    buf[1] = (uint8_t) dx;
    buf[2] = (uint8_t) dy;
    n      = 3;
    if (dev->nbut >= 4)
        buf[n++] = (uint8_t) dz;
    if (dev->nbut >= 6)
        buf[n++] = (uint8_t) dw;
    if (dev->nbut >= 5)
        buf[n++] = (dev->buttons >> 3) & 0x03;

    hid_idle_reported(&dev->idle);

    /* Boot protocol sends only the three bytes of the boot layout (HID 1.11
       Appendix B, p. 59 / PDF 69); report protocol adds the rest. */
    return dev->protocol ? n : 3;
}

static int
hid_mouse_control(usb_dev_t *usb, const uint8_t *setup, uint8_t *data)
{
    hid_mouse_t *dev    = (hid_mouse_t *) usb->priv;
    uint16_t     wvalue = setup[2] | (setup[3] << 8);
    uint16_t     windex = setup[4] | (setup[5] << 8);

    /* The AN430TX BIOS sends SET_PROTOCOL as a class request to endpoint 1
       (bmRequestType 0x22, wIndex 1) instead of to the interface. In HID 1.0
       mode it is taken as SET_PROTOCOL, as a real keyboard of that era did. */
    if ((setup[0] == 0x22) && (setup[1] == HID_SET_PROTOCOL) && (dev->cfg[21] == 0x01) && (dev->cfg[20] == 0x00)) {
        if (wvalue > 1)
            return USB_DATA_STALL;
        dev->protocol = wvalue;
        return 0;
    }

    /* Every request here is addressed to interface 0, the only one. */
    if (windex != 0)
        return USB_DATA_STALL;

    /* GET_DESCRIPTOR for a HID class descriptor, addressed to the interface
       (HID 1.11 s7.1.1, p. 49 / PDF 59). There is one HID and one Report
       descriptor, so any index but 0 STALLs. The HID descriptor is the copy
       inside the configuration descriptor, at offset 18. */
    if ((setup[0] == 0x81) && (setup[1] == 0x06)) {
        if ((wvalue & 0xff) != 0)
            return USB_DATA_STALL;
        switch (wvalue >> 8) {
            case 0x21:
                memcpy(data, &dev->cfg[18], 9);
                return 9;
            case 0x22:
                memcpy(data, dev->rdesc, dev->rdesc_len);
                return dev->rdesc_len;
            default:
                return USB_DATA_STALL;
        }
    }

    if (setup[0] == 0xa1) {
        switch (setup[1]) {
            case HID_GET_REPORT:
                /* wValue is report type (high) and report ID (low). The
                   only report is Input with no report ID: type 1, ID 0
                   (HID 1.11 s7.2.1, p. 51 / PDF 61). */
                if (wvalue != 0x0100)
                    return USB_DATA_STALL;
                return hid_mouse_report(dev, data);
            case HID_GET_IDLE:
                /* The device uses no report IDs, so a nonzero ID names no
                   report (HID 1.11 s7.2.3, p. 52 / PDF 62). */
                if ((wvalue & 0xff) != 0)
                    return USB_DATA_STALL;
                data[0] = dev->idle.rate;
                return 1;
            case HID_GET_PROTOCOL:
                data[0] = dev->protocol;
                return 1;
            default:
                return USB_DATA_STALL;
        }
    }

    if (setup[0] == 0x21) {
        switch (setup[1]) {
            case HID_SET_IDLE:
                /* No report IDs, so a nonzero ID names no report; the high
                   byte is the duration (HID 1.11 s7.2.4, p. 52-53 / PDF 62-63). */
                if ((wvalue & 0xff) != 0)
                    return USB_DATA_STALL;
                hid_idle_set(&dev->idle, wvalue >> 8);
                return 0;
            case HID_SET_PROTOCOL:
                if (wvalue > 1)
                    return USB_DATA_STALL;
                dev->protocol = wvalue;
                return 0;
            default:
                /* SET_REPORT included: the mouse has no Output or Feature report. */
                return USB_DATA_STALL;
        }
    }

    return USB_DATA_STALL;
}

/* Interrupt IN: a report when motion, wheel or buttons changed or when the
   idle period has run out, otherwise NAK (HID 1.11 s7.2.4, p. 53 / PDF 63). */
static int
hid_mouse_data_in(usb_dev_t *usb, UNUSED(int ep), uint8_t *buf, UNUSED(int maxlen))
{
    hid_mouse_t *dev = (hid_mouse_t *) usb->priv;

    if (mouse_state_changed() || ((mouse_get_buttons_ex() & dev->mask) != dev->buttons))
        return hid_mouse_report(dev, buf);

    if (hid_idle_due(&dev->idle))
        return hid_mouse_report(dev, buf);

    return USB_DATA_NAK;
}

static void
hid_mouse_reset(usb_dev_t *usb)
{
    hid_mouse_t *dev = (hid_mouse_t *) usb->priv;

    /* Devices start in report protocol (HID 1.11 s7.2.6, p. 54 / PDF 64).
       The recommended default idle rate for mice is infinite, rate 0
       (s7.2.4, p. 53 / PDF 63). */
    /* HID 1.0 hosts such as the AN430TX BIOS never send SET_PROTOCOL and
       expect the boot protocol. */
    dev->protocol     = (dev->cfg[21] == 0x01 && dev->cfg[20] == 0x00) ? 0 : 1;
    dev->idle.rate    = 0;
    dev->idle.pending = 0;

    /* Host motion keeps adding up while nothing reads it, as when the
       mouse is unplugged. A mouse that was not on the bus saw none of it,
       so it is dropped rather than sent after the next enumeration. */
    mouse_clear_coords();
}

static const usb_dev_ops_t hid_mouse_ops = {
    .control    = hid_mouse_control,
    .data_in    = hid_mouse_data_in,
    .data_out   = NULL,
    .reset      = hid_mouse_reset,
    .configured = NULL
};

static const device_config_t hid_mouse_config[] = {
    {
        .name           = "buttons",
        .description    = "Buttons",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Two",             .value = 2 },
            { .description = "Three",           .value = 3 },
            { .description = "Wheel",           .value = 4 },
            { .description = "Five + Wheel",    .value = 5 },
            { .description = "Five + 2 Wheels", .value = 6 },
            { .description = ""                            }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "hid_version",
        .description    = "HID version",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0x0111,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1.11", .value = 0x0111 },
            { .description = "1.0",  .value = 0x0100 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static void *
hid_mouse_init(const device_t *info)
{
    hid_mouse_t *dev = (hid_mouse_t *) calloc(1, sizeof(hid_mouse_t));

    dev->usb.name      = "USB Mouse";
    dev->usb.low_speed = 1;
    dev->usb.dev_desc  = hid_mouse_dev_desc;
    memcpy(dev->cfg, hid_mouse_cfg_desc, sizeof(dev->cfg));
    {
        /* bcdHID of the HID descriptor, which starts at offset 18 */
        const int bcd = device_get_config_int("hid_version");

        dev->cfg[20] = bcd & 0xff;
        dev->cfg[21] = bcd >> 8;
    }
    dev->nbut = device_get_config_int("buttons");
    if ((dev->nbut < 2) || (dev->nbut > 6))
        dev->nbut = 4;
    dev->mask      = (dev->nbut >= 5) ? 0x1f : ((dev->nbut == 2) ? 0x03 : 0x07);
    dev->rdesc_len = hid_mouse_build_desc(dev->rdesc, dev->nbut);
    dev->cfg[25]   = dev->rdesc_len;
    dev->usb.cfg_desc  = dev->cfg;
    dev->usb.cfg_len   = HID_MOUSE_CFG_LEN;
    dev->usb.strings   = hid_mouse_strings;
    dev->usb.n_strings = 2;
    dev->usb.ops       = &hid_mouse_ops;
    dev->usb.priv      = dev;
    usb_dev_init(&dev->usb);
    hid_mouse_reset(&dev->usb);

    /* mouse_state_changed() counts wheel motion only when 4 or more buttons
       are declared. */
    mouse_set_buttons(dev->nbut);

    usb_dev_add(&dev->usb, info);

    return dev;
}

static void
hid_mouse_close(void *priv)
{
    hid_mouse_t *dev = (hid_mouse_t *) priv;

    usb_dev_remove(&dev->usb);
    free(dev);
}

const device_t mouse_usb_device = {
    .name          = "USB Mouse",
    .internal_name = "usb_mouse",
    .flags         = DEVICE_USB,
    .local         = 0,
    .init          = hid_mouse_init,
    .close         = hid_mouse_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = hid_mouse_config
};

/* The boot keyboard report descriptor (HID 1.11 Appendix B.1, p. 59-60 /
   PDF 69-70). Item data is two's complement by its size, as in the
   one-byte Logical Minimum 81h = -127 of the spec's own mouse example
   (Appendix E.10, p. 71 / PDF 81), so a one-byte Logical Maximum FFh would
   mean -1; the array's 255 is written in two bytes. */
static const uint8_t hid_kbd_report_desc[] = {
    0x05, 0x01,       /* Usage Page (Generic Desktop) */
    0x09, 0x06,       /* Usage (Keyboard) */
    0xa1, 0x01,       /* Collection (Application) */
    0x75, 0x01,       /*   Report Size (1) */
    0x95, 0x08,       /*   Report Count (8) */
    0x05, 0x07,       /*   Usage Page (Key Codes) */
    0x19, 0xe0,       /*   Usage Minimum (224) */
    0x29, 0xe7,       /*   Usage Maximum (231) */
    0x15, 0x00,       /*   Logical Minimum (0) */
    0x25, 0x01,       /*   Logical Maximum (1) */
    0x81, 0x02,       /*   Input (Data, Variable, Absolute): modifier byte */
    0x95, 0x01,       /*   Report Count (1) */
    0x75, 0x08,       /*   Report Size (8) */
    0x81, 0x01,       /*   Input (Constant): reserved byte */
    0x95, 0x05,       /*   Report Count (5) */
    0x75, 0x01,       /*   Report Size (1) */
    0x05, 0x08,       /*   Usage Page (LEDs) */
    0x19, 0x01,       /*   Usage Minimum (1) */
    0x29, 0x05,       /*   Usage Maximum (5) */
    0x91, 0x02,       /*   Output (Data, Variable, Absolute): LED report */
    0x95, 0x01,       /*   Report Count (1) */
    0x75, 0x03,       /*   Report Size (3) */
    0x91, 0x01,       /*   Output (Constant): padding */
    0x95, 0x06,       /*   Report Count (6) */
    0x75, 0x08,       /*   Report Size (8) */
    0x15, 0x00,       /*   Logical Minimum (0) */
    0x26, 0xff, 0x00, /*   Logical Maximum (255) */
    0x05, 0x07,       /*   Usage Page (Key Codes) */
    0x19, 0x00,       /*   Usage Minimum (0) */
    0x2a, 0xff, 0x00, /*   Usage Maximum (255) */
    0x81, 0x00,       /*   Input (Data, Array) */
    0xc0              /* End Collection */
};

/* Report IDs of interface 1 (HID 1.11 s6.2.2.7, p. 36 / PDF 46). */
#define HID_KBD_REP_CONSUMER  1
#define HID_KBD_REP_SYSTEM    2
/* Consumer keys reported at once */
#define HID_KBD_CONSUMER_KEYS 3
/* Report lengths, with the report ID */
#define HID_KBD_CONSUMER_LEN  (1 + (HID_KBD_CONSUMER_KEYS * 2))
#define HID_KBD_SYSTEM_LEN    2

/* Interface 1 carries the keys that have no Keyboard/Keypad page usage: a
   Consumer Control collection (HID Usage Tables 1.12 s15.1, p. 75 / PDF
   75) with an array of three 16-bit Consumer usages, and a System Control
   collection (s4.5, p. 27 / PDF 27) with System Power Down, System Sleep
   and System Wake Up as bits. Usage and Logical Minimum 1 make 0 the
   value of an empty array slot (HID 1.11 s6.2.2.5, p. 32 / PDF 42). */
static const uint8_t hid_kbd_ext_report_desc[] = {
    0x05, 0x0c,       /* Usage Page (Consumer) */
    0x09, 0x01,       /* Usage (Consumer Control) */
    0xa1, 0x01,       /* Collection (Application) */
    0x85, 0x01,       /*   Report ID (HID_KBD_REP_CONSUMER) */
    0x95, 0x03,       /*   Report Count (HID_KBD_CONSUMER_KEYS) */
    0x75, 0x10,       /*   Report Size (16) */
    0x15, 0x01,       /*   Logical Minimum (1) */
    0x26, 0x8c, 0x02, /*   Logical Maximum (28Ch) */
    0x19, 0x01,       /*   Usage Minimum (1) */
    0x2a, 0x8c, 0x02, /*   Usage Maximum (28Ch, AC Send) */
    0x81, 0x00,       /*   Input (Data, Array) */
    0xc0,             /* End Collection */
    0x05, 0x01,       /* Usage Page (Generic Desktop) */
    0x09, 0x80,       /* Usage (System Control) */
    0xa1, 0x01,       /* Collection (Application) */
    0x85, 0x02,       /*   Report ID (HID_KBD_REP_SYSTEM) */
    0x95, 0x03,       /*   Report Count (3) */
    0x75, 0x01,       /*   Report Size (1) */
    0x15, 0x00,       /*   Logical Minimum (0) */
    0x25, 0x01,       /*   Logical Maximum (1) */
    0x19, 0x81,       /*   Usage Minimum (System Power Down) */
    0x29, 0x83,       /*   Usage Maximum (System Wake Up) */
    0x81, 0x02,       /*   Input (Data, Variable, Absolute) */
    0x95, 0x05,       /*   Report Count (5) */
    0x81, 0x01,       /*   Input (Constant): padding */
    0xc0              /* End Collection */
};

static const uint8_t hid_kbd_dev_desc[18] = {
    18, 0x01,   /* bLength, DEVICE */
    0x10, 0x01, /* bcdUSB 1.10 */
    0x00, 0x00, 0x00,
    8,          /* bMaxPacketSize0: the only size allowed at low speed (USB 1.1 s5.5.3, p. 37 / PDF 53) */
    0x09, 0x12, /* idVendor: 1209h (pid.codes) */
    0xb0, 0x86, /* idProduct: 86B0h */
    0x00, 0x01, /* bcdDevice */
    1, 2, 0,    /* iManufacturer, iProduct, iSerialNumber */
    1           /* bNumConfigurations */
};

#define HID_KBD_CFG_LEN (9 + 9 + 9 + 7 + 9 + 9 + 7)
/* Offsets of the HID descriptors of interfaces 0 and 1 */
#define HID_KBD_HID0    18
#define HID_KBD_HID1    (HID_KBD_HID0 + 9 + 7 + 9)

static const uint8_t hid_kbd_cfg_desc[HID_KBD_CFG_LEN] = {
    /* Configuration */
    9, 0x02, HID_KBD_CFG_LEN, 0x00, 2, 1, 0,
    0x80, /* bus powered, no remote wakeup */
    50,   /* 100 mA, in 2 mA units */
    /* Interface 0: HID, boot subclass, keyboard protocol (HID 1.11 s4.2-4.3, p. 8-9 / PDF 18-19) */
    9, 0x04, 0, 0, 1, 0x03, 0x01, 0x01, 0,
    /* HID descriptor, between interface and endpoint (HID 1.11 s7.1, p. 48 / PDF 58) */
    9, 0x21, 0x11, 0x01, 0, 1, 0x22, sizeof(hid_kbd_report_desc), 0x00,
    /* Endpoint 1 IN, interrupt, 8 bytes, 10 ms: the shortest period a
       low-speed endpoint may ask for (USB 1.1 s5.7.4, p. 45 / PDF 61) */
    7, 0x05, 0x81, 0x03, 8, 0x00, 10,
    /* Interface 1: HID, no subclass or protocol, for the Consumer and
       System Control keys */
    9, 0x04, 1, 0, 1, 0x03, 0x00, 0x00, 0,
    9, 0x21, 0x11, 0x01, 0, 1, 0x22, sizeof(hid_kbd_ext_report_desc), 0x00,
    /* Endpoint 2 IN, interrupt, 8 bytes, 10 ms */
    7, 0x05, 0x82, 0x03, 8, 0x00, 10
};

static const char *const hid_kbd_strings[] = {
    "86Box",
    "USB Keyboard"
};

/* 86Box key codes (scan code set 1 make codes, E0 xx as 1xxh, the E1 1D
   that starts Pause as 100h) to Keyboard/Keypad page usages (HID Usage Tables 1.12 s10, p. 53 /
   PDF 53), taken from Microsoft's USB HID to PS/2 Scan Code Translation
   Table (2004). Codes that table leaves out follow the keys the Qt evdev
   and xkbcommon input modules send them for. 0 = no Keyboard/Keypad page
   usage. Two host keys can share a usage: SysRq and Print Screen, Pause
   and Break. */
static const uint8_t hid_kbd_usage[0x200] = {
    [0x001] = 0x29, /* Escape */
    [0x002] = 0x1e, /* 1 */
    [0x003] = 0x1f, /* 2 */
    [0x004] = 0x20, /* 3 */
    [0x005] = 0x21, /* 4 */
    [0x006] = 0x22, /* 5 */
    [0x007] = 0x23, /* 6 */
    [0x008] = 0x24, /* 7 */
    [0x009] = 0x25, /* 8 */
    [0x00a] = 0x26, /* 9 */
    [0x00b] = 0x27, /* 0 */
    [0x00c] = 0x2d, /* - */
    [0x00d] = 0x2e, /* = */
    [0x00e] = 0x2a, /* Backspace */
    [0x00f] = 0x2b, /* Tab */
    [0x010] = 0x14, /* Q */
    [0x011] = 0x1a, /* W */
    [0x012] = 0x08, /* E */
    [0x013] = 0x15, /* R */
    [0x014] = 0x17, /* T */
    [0x015] = 0x1c, /* Y */
    [0x016] = 0x18, /* U */
    [0x017] = 0x0c, /* I */
    [0x018] = 0x12, /* O */
    [0x019] = 0x13, /* P */
    [0x01a] = 0x2f, /* [ */
    [0x01b] = 0x30, /* ] */
    [0x01c] = 0x28, /* Return */
    [0x01d] = 0xe0, /* Left Control */
    [0x01e] = 0x04, /* A */
    [0x01f] = 0x16, /* S */
    [0x020] = 0x07, /* D */
    [0x021] = 0x09, /* F */
    [0x022] = 0x0a, /* G */
    [0x023] = 0x0b, /* H */
    [0x024] = 0x0d, /* J */
    [0x025] = 0x0e, /* K */
    [0x026] = 0x0f, /* L */
    [0x027] = 0x33, /* ; */
    [0x028] = 0x34, /* ' */
    [0x029] = 0x35, /* ` */
    [0x02a] = 0xe1, /* Left Shift */
    [0x02b] = 0x31, /* \ (also Europe 1, usage 32h) */
    [0x02c] = 0x1d, /* Z */
    [0x02d] = 0x1b, /* X */
    [0x02e] = 0x06, /* C */
    [0x02f] = 0x19, /* V */
    [0x030] = 0x05, /* B */
    [0x031] = 0x11, /* N */
    [0x032] = 0x10, /* M */
    [0x033] = 0x36, /* , */
    [0x034] = 0x37, /* . */
    [0x035] = 0x38, /* / */
    [0x036] = 0xe5, /* Right Shift */
    [0x037] = 0x55, /* Keypad * */
    [0x038] = 0xe2, /* Left Alt */
    [0x039] = 0x2c, /* Space */
    [0x03a] = 0x39, /* Caps Lock */
    [0x03b] = 0x3a, /* F1 */
    [0x03c] = 0x3b, /* F2 */
    [0x03d] = 0x3c, /* F3 */
    [0x03e] = 0x3d, /* F4 */
    [0x03f] = 0x3e, /* F5 */
    [0x040] = 0x3f, /* F6 */
    [0x041] = 0x40, /* F7 */
    [0x042] = 0x41, /* F8 */
    [0x043] = 0x42, /* F9 */
    [0x044] = 0x43, /* F10 */
    [0x045] = 0x53, /* Num Lock */
    [0x046] = 0x47, /* Scroll Lock */
    [0x047] = 0x5f, /* Keypad 7 */
    [0x048] = 0x60, /* Keypad 8 */
    [0x049] = 0x61, /* Keypad 9 */
    [0x04a] = 0x56, /* Keypad - */
    [0x04b] = 0x5c, /* Keypad 4 */
    [0x04c] = 0x5d, /* Keypad 5 */
    [0x04d] = 0x5e, /* Keypad 6 */
    [0x04e] = 0x57, /* Keypad + */
    [0x04f] = 0x59, /* Keypad 1 */
    [0x050] = 0x5a, /* Keypad 2 */
    [0x051] = 0x5b, /* Keypad 3 */
    [0x052] = 0x62, /* Keypad 0 */
    [0x053] = 0x63, /* Keypad . */
    [0x054] = 0x46, /* SysRq: Alt + Print Screen */
    [0x056] = 0x64, /* Europe 2 */
    [0x057] = 0x44, /* F11 */
    [0x058] = 0x45, /* F12 */
    [0x059] = 0x67, /* Keypad = */
    [0x05c] = 0x8c, /* International 6 */
    [0x05d] = 0x68, /* F13 (host F16, after F13-F15 became SysRq, Scroll Lock and Pause) */
    [0x05e] = 0x69, /* F14 (host F17) */
    [0x05f] = 0x6a, /* F15 (host F18) */
    [0x064] = 0x68, /* F13 */
    [0x065] = 0x69, /* F14 */
    [0x066] = 0x6a, /* F15 */
    [0x067] = 0x6b, /* F16 */
    [0x068] = 0x6c, /* F17 */
    [0x069] = 0x6d, /* F18 */
    [0x06a] = 0x6e, /* F19 */
    [0x06b] = 0x6f, /* F20 */
    [0x06c] = 0x70, /* F21 */
    [0x06d] = 0x71, /* F22 */
    [0x06e] = 0x72, /* F23 */
    [0x070] = 0x88, /* International 2 (Katakana/Hiragana) */
    [0x073] = 0x87, /* International 1 (Ro) */
    [0x076] = 0x73, /* F24 (also LANG5, usage 94h) */
    [0x077] = 0x93, /* LANG4 (Hiragana) */
    [0x078] = 0x92, /* LANG3 (Katakana) */
    [0x079] = 0x8a, /* International 4 (Henkan) */
    [0x07b] = 0x8b, /* International 5 (Muhenkan) */
    [0x07d] = 0x89, /* International 3 (Yen) */
    [0x07e] = 0x85, /* Keypad , (Brazil) */
    [0x0f1] = 0x91, /* LANG2 (Hanja) */
    [0x0f2] = 0x90, /* LANG1 (Hangul/English) */
    [0x100] = 0x48, /* Pause (E1 1D 45) */
    [0x101] = 0x77, /* Select (Logitech Task Select) */
    [0x11c] = 0x58, /* Keypad Enter */
    [0x11d] = 0xe4, /* Right Control */
    [0x135] = 0x54, /* Keypad / */
    [0x137] = 0x46, /* Print Screen */
    [0x138] = 0xe6, /* Right Alt */
    [0x146] = 0x48, /* Break: Ctrl + Pause */
    [0x147] = 0x4a, /* Home */
    [0x148] = 0x52, /* Up */
    [0x149] = 0x4b, /* Page Up */
    [0x14b] = 0x50, /* Left */
    [0x14c] = 0xb6, /* Keypad ( */
    [0x14d] = 0x4f, /* Right */
    [0x14e] = 0xd7, /* Keypad +/- */
    [0x14f] = 0x4d, /* End */
    [0x150] = 0x51, /* Down */
    [0x151] = 0x4e, /* Page Down */
    [0x152] = 0x49, /* Insert */
    [0x153] = 0x4c, /* Delete */
    [0x15b] = 0xe3, /* Left GUI */
    [0x15c] = 0xe7, /* Right GUI */
    [0x15d] = 0x65, /* Application */
    [0x15e] = 0x66  /* Power */
};

/* 86Box key codes to the usages of interface 1, as 32-bit extended usages:
   Usage Page in the high 16 bits, Usage ID in the low 16 (HID 1.11
   s6.2.2.8, p. 41 / PDF 51). The Consumer page ones (0Ch, HID Usage Tables
   1.12 s15, p. 75-84 / PDF 75-84) and the System Control ones (Generic
   Desktop page 01h, s4, p. 27 / PDF 27) are those of Microsoft's table
   where it has the key; the rest follow the keys the Qt evdev and
   xkbcommon input modules send these codes for. 0 = none. */
static const uint32_t hid_kbd_ext_usage[0x200] = {
    [0x105] = 0x0c01bc, /* AL Instant Messaging (Messenger/Files) */
    [0x107] = 0x0c0279, /* AC Redo/Repeat */
    [0x108] = 0x0c021a, /* AC Undo */
    [0x10a] = 0x0c021d, /* AC Paste */
    [0x110] = 0x0c00b6, /* Scan Previous Track */
    [0x112] = 0x0c021f, /* AC Find */
    [0x113] = 0x0c0184, /* AL Word Processor */
    [0x114] = 0x0c0186, /* AL Spreadsheet */
    [0x115] = 0x0c018e, /* AL Calendar/Schedule */
    [0x116] = 0x0c019c, /* AL Logoff */
    [0x117] = 0x0c021c, /* AC Cut */
    [0x118] = 0x0c021b, /* AC Copy */
    [0x119] = 0x0c00b5, /* Scan Next Track */
    [0x120] = 0x0c00e2, /* Mute */
    [0x121] = 0x0c0192, /* AL Calculator */
    [0x122] = 0x0c00cd, /* Play/Pause */
    [0x123] = 0x0c01ab, /* AL Spell Check */
    [0x124] = 0x0c00b7, /* Stop */
    [0x126] = 0x0c0040, /* Menu */
    [0x12e] = 0x0c00ea, /* Volume Decrement */
    [0x12f] = 0x0c00b8, /* Eject */
    [0x130] = 0x0c00e9, /* Volume Increment */
    [0x132] = 0x0c0223, /* AC Home */
    [0x13b] = 0x0c0095, /* Help */
    [0x13c] = 0x0c01b7, /* AL Audio Browser (My Music) */
    [0x13e] = 0x0c0201, /* AC New */
    [0x13f] = 0x0c0202, /* AC Open */
    [0x140] = 0x0c0203, /* AC Close */
    [0x141] = 0x0c0289, /* AC Reply */
    [0x142] = 0x0c028b, /* AC Forward Msg */
    [0x143] = 0x0c028c, /* AC Send */
    [0x144] = 0x0c01a0, /* AL Command Line Processor/Run (MS-DOS) */
    [0x155] = 0x0c01a7, /* AL Documents */
    [0x157] = 0x0c0207, /* AC Save */
    [0x158] = 0x0c0208, /* AC Print */
    [0x15f] = 0x010082, /* System Sleep */
    [0x163] = 0x010083, /* System Wake Up */
    [0x164] = 0x0c01b6, /* AL Image Browser (My Pictures) */
    [0x165] = 0x0c0221, /* AC Search */
    [0x166] = 0x0c022a, /* AC Bookmarks */
    [0x167] = 0x0c0227, /* AC Refresh */
    [0x168] = 0x0c0226, /* AC Stop */
    [0x169] = 0x0c0225, /* AC Forward */
    [0x16a] = 0x0c0224, /* AC Back */
    [0x16b] = 0x0c0194, /* AL Local Machine Browser (My Computer) */
    [0x16c] = 0x0c018a, /* AL Email Reader */
    [0x16d] = 0x0c0183, /* AL Consumer Control Configuration (Media Select) */
    [0x178] = 0x0c00b2, /* Record */
    [0x17a] = 0x0c019e  /* AL Terminal Lock/Screensaver */
};

#define HID_KBD_QUEUE 32

typedef struct hid_kbd_t {
    usb_dev_t  usb;
    uint8_t    cfg[HID_KBD_CFG_LEN]; /* the configuration descriptor, with the chosen bcdHID */
    uint8_t    protocol; /* 0 boot, 1 report; both send the Appendix B.1 report */
    hid_idle_t idle;
    uint8_t    leds;       /* the last LED Output report */
    uint8_t    held[256];  /* per usage, the number of host keys down that map to it */
    uint8_t    order[256]; /* non-modifier usages held, in press order */
    int        n_order;
    uint8_t    sent[8];    /* the last report on the interrupt pipe */
    uint8_t    queue[HID_KBD_QUEUE][8]; /* reports not yet sent, oldest at q_head */
    int        q_head;
    int        q_len;
    int        configured;
    uint8_t    down[0x200]; /* host keys down, so a host typematic repeat is no change */
    uint8_t    pause_tail;  /* the held 045h is the end of Pause, not Num Lock */
    int        type;        /* KBD_*, as for the PS/2 keyboard */
    /* Interface 1 */
    uint16_t   ext_order[64];  /* host keys held that have a usage there, in press order */
    int        n_ext;
    uint8_t    ext_last[2][8]; /* per report ID, the newest report queued (or sent) */
    uint8_t    ext_queue[HID_KBD_QUEUE][8]; /* reports not yet sent, report ID first */
    int        ext_head;
    int        ext_len;
    /* Host keys arrive on the GUI thread, polls on the emulation thread. */
    mutex_t   *lock;
} hid_kbd_t;

/* The 8-byte boot report: modifier byte, reserved byte, six array slots
   (HID 1.11 Appendix B.1, p. 60 / PDF 70). More than six non-modifier keys
   is the phantom state: ErrorRollOver (usage 01h) in every slot, with the
   modifiers still reported (HID 1.11 Appendix C, p. 62-63 / PDF 72-73). */
static void
hid_kbd_state(const hid_kbd_t *dev, uint8_t *rep)
{
    memset(rep, 0x00, 8);
    for (int i = 0; i < 8; i++) {
        if (dev->held[0xe0 + i])
            rep[0] |= (1 << i);
    }

    if (dev->n_order > 6)
        memset(rep + 2, 0x01, 6);
    else
        memcpy(rep + 2, dev->order, dev->n_order);
}

/* Every change queues a report, so a press and a release between two polls
   both reach the host. A state equal to the newest queued report (or, with
   an empty queue, the last one sent) queues nothing. A full queue
   overwrites its newest entry. */
static void
hid_kbd_changed(hid_kbd_t *dev)
{
    uint8_t  rep[8];
    uint8_t *last = (dev->q_len > 0) ? dev->queue[(dev->q_head + dev->q_len - 1) % HID_KBD_QUEUE] : dev->sent;

    hid_kbd_state(dev, rep);
    if (!memcmp(rep, last, 8))
        return;

    if (dev->q_len == HID_KBD_QUEUE)
        memcpy(last, rep, 8);
    else {
        memcpy(dev->queue[(dev->q_head + dev->q_len) % HID_KBD_QUEUE], rep, 8);
        dev->q_len++;
    }
}

static void
hid_kbd_press(hid_kbd_t *dev, uint8_t usage, int down)
{
    /* Usages E0h-E7h are the modifiers, sent as bits in byte 0 of the boot
       report; only the others go in the key array (HID 1.11 Appendix B.1,
       p. 60 / PDF 70). */
    const int in_array = usage < 0xe0;

    if (down) {
        if ((dev->held[usage]++ == 0) && in_array)
            dev->order[dev->n_order++] = usage;
    } else if ((dev->held[usage] != 0) && (--dev->held[usage] == 0) && in_array) {
        for (int i = 0; i < dev->n_order; i++) {
            if (dev->order[i] == usage) {
                memmove(&dev->order[i], &dev->order[i + 1], dev->n_order - i - 1);
                dev->n_order--;
                break;
            }
        }
    }

    hid_kbd_changed(dev);
}

/* An interface 1 report: the report ID, then the first three Consumer keys
   held (in press order) or the System Control bits. Returns its length. */
static int
hid_kbd_ext_state(const hid_kbd_t *dev, uint8_t id, uint8_t *rep)
{
    int n = 0;

    memset(rep, 0x00, 8);
    rep[0] = id;
    for (int i = 0; i < dev->n_ext; i++) {
        uint32_t usage = hid_kbd_ext_usage[dev->ext_order[i]];

        if ((id == HID_KBD_REP_CONSUMER) && ((usage >> 16) == 0x0c) && (n < HID_KBD_CONSUMER_KEYS)) {
            rep[1 + (n * 2)] = usage & 0xff;
            rep[2 + (n * 2)] = (usage >> 8) & 0xff;
            n++;
        } else if ((id == HID_KBD_REP_SYSTEM) && ((usage >> 16) == 0x01))
            rep[1] |= 1 << ((usage & 0xffff) - 0x81);
    }

    return (id == HID_KBD_REP_CONSUMER) ? HID_KBD_CONSUMER_LEN : HID_KBD_SYSTEM_LEN;
}

/* As hid_kbd_changed(), for each report of interface 1. A full queue
   overwrites its newest report with the same ID; with none there, it drops
   its oldest report, of the other ID, which a newer one follows. */
static void
hid_kbd_ext_changed(hid_kbd_t *dev)
{
    uint8_t  rep[8];
    uint8_t *q;
    int      i;

    for (uint8_t id = HID_KBD_REP_CONSUMER; id <= HID_KBD_REP_SYSTEM; id++) {
        hid_kbd_ext_state(dev, id, rep);
        if (!memcmp(rep, dev->ext_last[id - 1], 8))
            continue;
        memcpy(dev->ext_last[id - 1], rep, 8);

        if (dev->ext_len == HID_KBD_QUEUE) {
            for (i = dev->ext_len - 1; i >= 0; i--) {
                q = dev->ext_queue[(dev->ext_head + i) % HID_KBD_QUEUE];
                if (q[0] == id)
                    break;
            }
            if (i >= 0) {
                memcpy(q, rep, 8);
                continue;
            }
            dev->ext_head = (dev->ext_head + 1) % HID_KBD_QUEUE;
            dev->ext_len--;
        }
        memcpy(dev->ext_queue[(dev->ext_head + dev->ext_len) % HID_KBD_QUEUE], rep, 8);
        dev->ext_len++;
    }
}

static void
hid_kbd_ext_press(hid_kbd_t *dev, uint16_t scan, int down)
{
    if (down) {
        if (dev->n_ext < (int) (sizeof(dev->ext_order) / sizeof(dev->ext_order[0])))
            dev->ext_order[dev->n_ext++] = scan;
    } else {
        for (int i = 0; i < dev->n_ext; i++) {
            if (dev->ext_order[i] == scan) {
                memmove(&dev->ext_order[i], &dev->ext_order[i + 1], (dev->n_ext - i - 1) * sizeof(dev->ext_order[0]));
                dev->n_ext--;
                break;
            }
        }
    }

    hid_kbd_ext_changed(dev);
}

/* The usage of a host key on the chosen keyboard type. As in scan code sets
   1 and 2 of the PS/2 keyboard, the other keys of every type are passed
   as they are; only the 84-key type has fewer keys. */
static uint8_t
hid_kbd_map(int type, uint16_t scan)
{
    /* The 84-key keyboard stops at SysRq: no F11, F12 or dedicated
       navigation, Windows or right-hand modifier keys. */
    if ((type == KBD_84_KEY) && (scan >= 0x057))
        return 0;

    return hid_kbd_usage[scan];
}

/* The same for the usages of interface 1, none of which the 84-key
   keyboard has. */
static uint32_t
hid_kbd_ext_map(int type, uint16_t scan)
{
    if ((type == KBD_84_KEY) && (scan >= 0x057))
        return 0;

    return hid_kbd_ext_usage[scan];
}

/* Input handler: while installed, key_process() in keyboard.c passes every
   host key here instead of to the keyboard controller. */
static void
hid_kbd_key(uint16_t scan, int down, void *priv)
{
    hid_kbd_t *dev   = (hid_kbd_t *) priv;
    uint8_t    usage;
    uint32_t   ext;

    scan &= 0x1ff;
    usage = hid_kbd_map(dev->type, scan);
    ext   = hid_kbd_ext_map(dev->type, scan);
    down  = !!down;

    thread_wait_mutex(dev->lock);
    /* The host sends Pause as two keys, 100h and then 045h, because its
       set 1 make code is E1 1D 45 and 45 on its own is Num Lock. A USB
       keyboard reports Pause as the single usage 48h, so a 045h that
       arrives while 100h is down is the rest of Pause: it and its release
       are dropped, and the guest sees no Num Lock. */
    if (scan == 0x045) {
        if (down && dev->down[0x100])
            dev->pause_tail = 1;
        if (dev->pause_tail) {
            if (!down)
                dev->pause_tail = 0;
            usage = 0;
        }
    }
    if (((usage != 0) || (ext != 0)) && (dev->down[scan] != down)) {
        dev->down[scan] = down;
        if (usage != 0)
            hid_kbd_press(dev, usage, down);
        if (ext != 0)
            hid_kbd_ext_press(dev, scan, down);
    }
    thread_release_mutex(dev->lock);
}

/* Requests to interface 1. It is no boot device and has no idle rate:
   Get_Report is the only class request it must support (HID 1.11
   Appendix G, p. 78 / PDF 88), and it reports only changes. */
static int
hid_kbd_ext_control_locked(hid_kbd_t *dev, const uint8_t *setup, uint8_t *data)
{
    uint16_t wvalue = setup[2] | (setup[3] << 8);

    if ((setup[0] == 0x81) && (setup[1] == 0x06)) {
        if ((wvalue & 0xff) != 0)
            return USB_DATA_STALL;
        switch (wvalue >> 8) {
            case 0x21:
                memcpy(data, &dev->cfg[HID_KBD_HID1], 9);
                return 9;
            case 0x22:
                memcpy(data, hid_kbd_ext_report_desc, sizeof(hid_kbd_ext_report_desc));
                return sizeof(hid_kbd_ext_report_desc);
            default:
                return USB_DATA_STALL;
        }
    }

    /* Get_Report (Input) of either report ID */
    if ((setup[0] == 0xa1) && (setup[1] == HID_GET_REPORT) && ((wvalue >> 8) == 0x01) &&
        ((wvalue & 0xff) >= HID_KBD_REP_CONSUMER) && ((wvalue & 0xff) <= HID_KBD_REP_SYSTEM))
        return hid_kbd_ext_state(dev, wvalue & 0xff, data);

    return USB_DATA_STALL;
}

static int
hid_kbd_control_locked(hid_kbd_t *dev, const uint8_t *setup, uint8_t *data)
{
    uint16_t   wvalue  = setup[2] | (setup[3] << 8);
    uint16_t   windex  = setup[4] | (setup[5] << 8);
    uint16_t   wlength = setup[6] | (setup[7] << 8);

    /* The AN430TX BIOS sends SET_PROTOCOL as a class request to endpoint 1
       (bmRequestType 0x22, wIndex 1) instead of to the interface. In HID 1.0
       mode it is taken as SET_PROTOCOL, as a real keyboard of that era did. */
    if ((setup[0] == 0x22) && (setup[1] == HID_SET_PROTOCOL) && (dev->cfg[21] == 0x01) && (dev->cfg[20] == 0x00)) {
        if (wvalue > 1)
            return USB_DATA_STALL;
        dev->protocol = wvalue;
        return 0;
    }

    if (windex == 1)
        return hid_kbd_ext_control_locked(dev, setup, data);

    /* Every other request here is addressed to interface 0. */
    if (windex != 0)
        return USB_DATA_STALL;

    /* GET_DESCRIPTOR for a HID class descriptor, addressed to the interface
       (HID 1.11 s7.1.1, p. 49 / PDF 59). There is one HID and one Report
       descriptor, so any index but 0 STALLs. The HID descriptor is the copy
       inside the configuration descriptor. */
    if ((setup[0] == 0x81) && (setup[1] == 0x06)) {
        if ((wvalue & 0xff) != 0)
            return USB_DATA_STALL;
        switch (wvalue >> 8) {
            case 0x21:
                memcpy(data, &dev->cfg[HID_KBD_HID0], 9);
                return 9;
            case 0x22:
                memcpy(data, hid_kbd_report_desc, sizeof(hid_kbd_report_desc));
                return sizeof(hid_kbd_report_desc);
            default:
                return USB_DATA_STALL;
        }
    }

    if (setup[0] == 0xa1) {
        switch (setup[1]) {
            case HID_GET_REPORT:
                /* No report IDs. Input (type 1) is the current key state,
                   Output (type 2) the LED byte last set (HID 1.11 s7.2.1,
                   p. 51 / PDF 61). */
                if ((wvalue & 0xff) != 0)
                    return USB_DATA_STALL;
                switch (wvalue >> 8) {
                    case 0x01:
                        hid_kbd_state(dev, data);
                        return 8;
                    case 0x02:
                        data[0] = dev->leds;
                        return 1;
                    default:
                        return USB_DATA_STALL;
                }
            case HID_GET_IDLE:
                /* The device uses no report IDs, so a nonzero ID names no
                   report (HID 1.11 s7.2.3, p. 52 / PDF 62). */
                if ((wvalue & 0xff) != 0)
                    return USB_DATA_STALL;
                data[0] = dev->idle.rate;
                return 1;
            case HID_GET_PROTOCOL:
                data[0] = dev->protocol;
                return 1;
            default:
                return USB_DATA_STALL;
        }
    }

    if (setup[0] == 0x21) {
        switch (setup[1]) {
            case HID_SET_REPORT:
                /* The LED Output report, bits 0-4: Num Lock, Caps Lock,
                   Scroll Lock, Compose, Kana (HID 1.11 Appendix B.1, p. 60
                   / PDF 70). The guest owns the lock state (Appendix C,
                   p. 62 / PDF 72); 86Box's lock flags copy it, as they do
                   for the LED command of an AT keyboard. */
                if ((wvalue != 0x0200) || (wlength < 1))
                    return USB_DATA_STALL;
                dev->leds = data[0] & 0x1f;
                keyboard_update_states(!!(dev->leds & 0x02), !!(dev->leds & 0x01), !!(dev->leds & 0x04), !!(dev->leds & 0x10));
                return 0;
            case HID_SET_IDLE:
                /* No report IDs, so a nonzero ID names no report; the high
                   byte is the duration (HID 1.11 s7.2.4, p. 52-53 / PDF 62-63). */
                if ((wvalue & 0xff) != 0)
                    return USB_DATA_STALL;
                hid_idle_set(&dev->idle, wvalue >> 8);
                return 0;
            case HID_SET_PROTOCOL:
                if (wvalue > 1)
                    return USB_DATA_STALL;
                dev->protocol = wvalue;
                return 0;
            default:
                return USB_DATA_STALL;
        }
    }

    return USB_DATA_STALL;
}

static int
hid_kbd_control(usb_dev_t *usb, const uint8_t *setup, uint8_t *data)
{
    hid_kbd_t *dev = (hid_kbd_t *) usb->priv;
    int        ret;

    thread_wait_mutex(dev->lock);
    ret = hid_kbd_control_locked(dev, setup, data);
    thread_release_mutex(dev->lock);

    return ret;
}

/* Interrupt IN: the oldest queued report; with none queued, the last report
   again once the idle period has run out (HID 1.11 s7.2.4, p. 53 / PDF 63,
   and Appendix C, p. 62 / PDF 72); otherwise NAK. */
static int
hid_kbd_data_in_locked(hid_kbd_t *dev, uint8_t *buf)
{
    if (dev->q_len > 0) {
        memcpy(dev->sent, dev->queue[dev->q_head], 8);
        dev->q_head = (dev->q_head + 1) % HID_KBD_QUEUE;
        dev->q_len--;
    } else if (!hid_idle_due(&dev->idle))
        return USB_DATA_NAK;

    memcpy(buf, dev->sent, 8);
    hid_idle_reported(&dev->idle);
    return 8;
}

/* Interrupt IN of interface 1: the oldest queued report, else NAK. */
static int
hid_kbd_ext_data_in_locked(hid_kbd_t *dev, uint8_t *buf)
{
    uint8_t *q = dev->ext_queue[dev->ext_head];
    int      len;

    if (dev->ext_len == 0)
        return USB_DATA_NAK;

    len = (q[0] == HID_KBD_REP_CONSUMER) ? HID_KBD_CONSUMER_LEN : HID_KBD_SYSTEM_LEN;
    memcpy(buf, q, len);
    dev->ext_head = (dev->ext_head + 1) % HID_KBD_QUEUE;
    dev->ext_len--;
    return len;
}

static int
hid_kbd_data_in(usb_dev_t *usb, int ep, uint8_t *buf, UNUSED(int maxlen))
{
    hid_kbd_t *dev = (hid_kbd_t *) usb->priv;
    int        ret;

    thread_wait_mutex(dev->lock);
    if (ep == 2)
        ret = hid_kbd_ext_data_in_locked(dev, buf);
    else
        ret = hid_kbd_data_in_locked(dev, buf);
    thread_release_mutex(dev->lock);

    return ret;
}

static void
hid_kbd_configured(usb_dev_t *usb, int config)
{
    hid_kbd_t *dev = (hid_kbd_t *) usb->priv;

    /* Reports queued under the old configuration are dropped. Keys still
       held show in the first report of the new one, which is compared
       against an all-zero report. */
    thread_wait_mutex(dev->lock);
    dev->configured = (config != 0);
    dev->q_head     = 0;
    dev->q_len      = 0;
    dev->ext_head   = 0;
    dev->ext_len    = 0;
    memset(dev->sent, 0x00, sizeof(dev->sent));
    memset(dev->ext_last, 0x00, sizeof(dev->ext_last));
    hid_kbd_changed(dev);
    hid_kbd_ext_changed(dev);
    thread_release_mutex(dev->lock);
}

static void
hid_kbd_reset(usb_dev_t *usb)
{
    hid_kbd_t *dev = (hid_kbd_t *) usb->priv;

    thread_wait_mutex(dev->lock);

    /* Devices start in report protocol (HID 1.11 s7.2.6, p. 54 / PDF 64).
       The recommended default idle rate for keyboards is 500 ms, 125 in
       4 ms units (s7.2.4, p. 53 / PDF 63). */
    /* HID 1.0 hosts such as the AN430TX BIOS never send SET_PROTOCOL and
       expect the boot protocol. */
    dev->protocol     = (dev->cfg[21] == 0x01 && dev->cfg[20] == 0x00) ? 0 : 1;
    dev->idle.rate    = 125;
    dev->idle.pending = 0;
    dev->idle.last_us = hid_now_us();
    dev->leds         = 0x00;
    dev->configured   = 0;
    dev->q_head       = 0;
    dev->q_len        = 0;
    dev->ext_head     = 0;
    dev->ext_len      = 0;
    memset(dev->sent, 0x00, sizeof(dev->sent));
    memset(dev->ext_last, 0x00, sizeof(dev->ext_last));

    thread_release_mutex(dev->lock);
}

static const usb_dev_ops_t hid_kbd_ops = {
    .control    = hid_kbd_control,
    .data_in    = hid_kbd_data_in,
    .data_out   = NULL,
    .reset      = hid_kbd_reset,
    .configured = hid_kbd_configured
};

static const device_config_t hid_kbd_config[] = {
    {
        .name           = "keys",
        .description    = "Keyboard type",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = KBD_101_KEY,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "84 (Model F)", .value = KBD_84_KEY  },
            { .description = "101 (ANSI)",   .value = KBD_101_KEY },
            { .description = "102 (ISO)",    .value = KBD_102_KEY },
            { .description = "106 (JIS)",    .value = KBD_JIS     },
            { .description = "103 (KSC)",    .value = KBD_KSC     },
            { .description = "104 (ABNT2)",  .value = KBD_ABNT2   },
            { .description = ""                                   }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "hid_version",
        .description    = "HID version",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0x0111,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1.11", .value = 0x0111 },
            { .description = "1.0",  .value = 0x0100 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static void *
hid_kbd_init(const device_t *info)
{
    hid_kbd_t *dev = (hid_kbd_t *) calloc(1, sizeof(hid_kbd_t));

    dev->type          = device_get_config_int("keys");
    dev->usb.name      = "USB Keyboard";
    dev->usb.low_speed = 1;
    dev->usb.dev_desc  = hid_kbd_dev_desc;
    memcpy(dev->cfg, hid_kbd_cfg_desc, sizeof(dev->cfg));
    {
        /* bcdHID of the HID descriptors */
        const int bcd = device_get_config_int("hid_version");

        dev->cfg[HID_KBD_HID0 + 2] = dev->cfg[HID_KBD_HID1 + 2] = bcd & 0xff;
        dev->cfg[HID_KBD_HID0 + 3] = dev->cfg[HID_KBD_HID1 + 3] = bcd >> 8;
    }
    dev->usb.cfg_desc  = dev->cfg;
    dev->usb.cfg_len   = HID_KBD_CFG_LEN;
    dev->usb.strings   = hid_kbd_strings;
    dev->usb.n_strings = 2;
    dev->usb.ops       = &hid_kbd_ops;
    dev->usb.priv      = dev;
    dev->lock          = thread_create_mutex();
    usb_dev_init(&dev->usb);
    hid_kbd_reset(&dev->usb);

    usb_dev_add(&dev->usb, info);

    /* This is the machine's keyboard: every host key comes here and none
       goes to the 8042. key_process() drops all keys while keyboard_scan
       is 0. */
    keyboard_scan = 1;
    keyboard_set_input_handler(hid_kbd_key, dev);
    switch (dev->type) {
        case KBD_84_KEY:
            keyboard_set_soft_layout(KBD_SOFT_AT_84);
            break;
        case KBD_102_KEY:
            keyboard_set_soft_layout(KBD_SOFT_ISO_105);
            break;
        case KBD_JIS:
            keyboard_set_soft_layout(KBD_SOFT_JIS_109);
            break;
        case KBD_KSC:
            keyboard_set_soft_layout(KBD_SOFT_KSC_106);
            break;
        case KBD_ABNT2:
            keyboard_set_soft_layout(KBD_SOFT_ABNT2_107);
            break;
        case KBD_101_KEY:
        default:
            keyboard_set_soft_layout(KBD_SOFT_ANSI_104);
            break;
    }

    return dev;
}

static void
hid_kbd_close(void *priv)
{
    hid_kbd_t *dev = (hid_kbd_t *) priv;

    keyboard_set_input_handler(NULL, NULL);
    usb_dev_remove(&dev->usb);
    thread_close_mutex(dev->lock);
    free(dev);
}

const device_t keyboard_usb_device = {
    .name          = "USB Keyboard",
    .internal_name = "usb_keyboard",
    .flags         = DEVICE_USB,
    .local         = 0,
    .init          = hid_kbd_init,
    .close         = hid_kbd_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = hid_kbd_config
};

/* Absolute pointer: a Generic Desktop Mouse collection with absolute X and Y
   (HID Usage Tables 1.12 s4, p. 26 / PDF 26) and Buttons 1-3 (s12, p. 67 /
   PDF 69). The Windows mouse drivers scale X and Y by the Physical extent,
   not the Logical one: Win98 mouhid.vxd posts (v - PhysMin) << 16 /
   (PhysMax - PhysMin), Windows 2000/XP mouhid.sys v * 0FFFFh / PhysMax.
   HID reads Physical 0/0 as equal to Logical (HID 1.11 s6.2.2.7, p. 37-38 /
   PDF 47-48), but with 0/0 Win98 posts v unscaled and 2000/XP divide by
   (1 << Report Size) - 1, so 0..32767 would cover half the screen.
   Physical is therefore declared equal to Logical. Values stay under 2^15
   because the Windows parsers sign-extend a field by its size whatever the
   Logical Minimum. */
#define HID_TABLET_MAX 32767

static const uint8_t hid_tablet_report_desc[] = {
    0x05, 0x01,       /* Usage Page (Generic Desktop) */
    0x09, 0x02,       /* Usage (Mouse) */
    0xa1, 0x01,       /* Collection (Application) */
    0x09, 0x01,       /*   Usage (Pointer) */
    0xa1, 0x00,       /*   Collection (Physical) */
    0x05, 0x09,       /*     Usage Page (Button) */
    0x19, 0x01,       /*     Usage Minimum (1) */
    0x29, 0x03,       /*     Usage Maximum (3) */
    0x15, 0x00,       /*     Logical Minimum (0) */
    0x25, 0x01,       /*     Logical Maximum (1) */
    0x95, 0x03,       /*     Report Count (3) */
    0x75, 0x01,       /*     Report Size (1) */
    0x81, 0x02,       /*     Input (Data, Variable, Absolute) */
    0x95, 0x01,       /*     Report Count (1) */
    0x75, 0x05,       /*     Report Size (5) */
    0x81, 0x01,       /*     Input (Constant) */
    0x05, 0x01,       /*     Usage Page (Generic Desktop) */
    0x09, 0x30,       /*     Usage (X) */
    0x09, 0x31,       /*     Usage (Y) */
    0x15, 0x00,       /*     Logical Minimum (0) */
    0x26, 0xff, 0x7f, /*     Logical Maximum (32767) */
    0x35, 0x00,       /*     Physical Minimum (0) */
    0x46, 0xff, 0x7f, /*     Physical Maximum (32767) */
    0x75, 0x10,       /*     Report Size (16) */
    0x95, 0x02,       /*     Report Count (2) */
    0x81, 0x02,       /*     Input (Data, Variable, Absolute) */
    /* A relative wheel, as on the mouse (HID Usage Tables 1.12 s4.3, p. 29
       / PDF 29). Physical Minimum and Maximum are global items and would
       carry X and Y's 0..32767 over to it; 0/0 restores "same as Logical"
       (HID 1.11 s6.2.2.7, p. 38 / PDF 48). */
    0x09, 0x38,       /*     Usage (Wheel) */
    0x15, 0x81,       /*     Logical Minimum (-127) */
    0x25, 0x7f,       /*     Logical Maximum (127) */
    0x35, 0x00,       /*     Physical Minimum (0) */
    0x45, 0x00,       /*     Physical Maximum (0) */
    0x75, 0x08,       /*     Report Size (8) */
    0x95, 0x01,       /*     Report Count (1) */
    0x81, 0x06,       /*     Input (Data, Variable, Relative) */
    0xc0,             /*   End Collection */
    0xc0              /* End Collection */
};

#define HID_TABLET_REPORT 6

static const uint8_t hid_tablet_dev_desc[18] = {
    18, 0x01,   /* bLength, DEVICE */
    0x10, 0x01, /* bcdUSB 1.10 */
    0x00, 0x00, 0x00,
    64,         /* bMaxPacketSize0 */
    0x09, 0x12, /* idVendor: 1209h (pid.codes) */
    0xb2, 0x86, /* idProduct: 86B2h */
    0x00, 0x01, /* bcdDevice */
    1, 2, 0,    /* iManufacturer, iProduct, iSerialNumber */
    1           /* bNumConfigurations */
};

#define HID_TABLET_CFG_LEN (9 + 9 + 9 + 7)

static const uint8_t hid_tablet_cfg_desc[HID_TABLET_CFG_LEN] = {
    /* Configuration */
    9, 0x02, HID_TABLET_CFG_LEN, 0x00, 1, 1, 0,
    0x80, /* bus powered, no remote wakeup */
    50,   /* 100 mA, in 2 mA units */
    /* Interface 0: HID, no boot interface, so subclass and protocol 0
       (HID 1.11 s4.2-4.3, p. 8-9 / PDF 18-19) */
    9, 0x04, 0, 0, 1, 0x03, 0x00, 0x00, 0,
    /* HID descriptor, between interface and endpoint (HID 1.11 s7.1, p. 48 / PDF 58) */
    9, 0x21, 0x11, 0x01, 0, 1, 0x22, sizeof(hid_tablet_report_desc), 0x00,
    /* Endpoint 1 IN, interrupt, 8 bytes, bInterval 10 ms (USB 1.1 s9.6.4, p. 204 / PDF 220) */
    7, 0x05, 0x81, 0x03, 8, 0x00, 10
};

static const char *const hid_tablet_strings[] = {
    "86Box",
    "USB Tablet"
};

typedef struct hid_tablet_t {
    usb_dev_t  usb;
    hid_idle_t idle;
    uint8_t    cur[HID_TABLET_REPORT];  /* the latest state */
    uint8_t    sent[HID_TABLET_REPORT]; /* the last report on the interrupt pipe */
    double     host_x;                  /* the host position cur was made from */
    double     host_y;
    int        host_valid;              /* 0 = no host position taken yet */
} hid_tablet_t;

/* Converts a host position (0..1 across the guest screen) to a logical
   value at the center of the guest pixel under it. size is the screen's
   width or height in pixels; 0 means unknown and skips the snap. A value on
   a pixel edge can round into the pixel before it in a driver that scales
   to 0..65535. The center also keeps the last pixel below 32767: Win98
   scales 32767 to 65536, and its 16-bit path wraps that to the left or top
   edge. */
static uint16_t
hid_tablet_axis(double a, int size)
{
    if (!(a > 0.0))
        a = 0.0;
    if (a > 1.0)
        a = 1.0;
    if (size > 0) {
        /* The host position is a whole pixel divided by the width, and
           (q / w) * w can come out slightly below q; the 1e-6 keeps it in
           pixel q. */
        int p = (int) (a * size + 1e-6);

        if (p >= size)
            p = size - 1;
        a = (p + 0.5) / size;
    }
    if (a >= 1.0)
        return HID_TABLET_MAX;
    return (uint16_t) (a * (HID_TABLET_MAX + 1));
}

/* Samples the host pointer into cur. Host input counts only in tablet mode;
   in mouse mode cur keeps its last value. With take set, a button pressed
   and released since the last take still shows as pressed, and the wheel
   motion is consumed. The position is only converted when the host pointer
   has moved: the conversion depends on the screen size, so a mode change
   alone would otherwise look like movement. */
static void
hid_tablet_sample(hid_tablet_t *dev, int take)
{
    const monitor_t *m;
    double           x;
    double           y;
    uint16_t         vx;
    uint16_t         vy;
    int              b;
    int              dz;

    if (mouse_input_mode < 1)
        return;

    mouse_get_abs_coords(&x, &y);

    if (!dev->host_valid || (x != dev->host_x) || (y != dev->host_y)) {
        dev->host_x     = x;
        dev->host_y     = y;
        dev->host_valid = 1;

        /* The monitor the host pointer is over; the Qt UI stores its index + 1,
           and 0 when the pointer is over none. Fall back to the first. */
        m = mouse_get_input_monitor();
        if (!m)
            m = video_primary_monitor;

        /* With overscan shown, the image adds a border of half the overscan on
           each side of the active display: the guest's screen is the inner
           xsize by ysize. */
        if (enable_overscan && (m->mon_xsize > 0) && (m->mon_ysize > 0)) {
            x = (x * (m->mon_xsize + m->mon_overscan_x) - (m->mon_overscan_x / 2.0)) / m->mon_xsize;
            y = (y * (m->mon_ysize + m->mon_overscan_y) - (m->mon_overscan_y / 2.0)) / m->mon_ysize;
        }

        vx = hid_tablet_axis(x, m->mon_xsize);
        vy = hid_tablet_axis(y, m->mon_ysize);

        dev->cur[1] = vx & 0xff;
        dev->cur[2] = vx >> 8;
        dev->cur[3] = vy & 0xff;
        dev->cur[4] = vy >> 8;
    }

    b  = tablet_get_buttons_ex();
    dz = 0;
    if (take) {
        b |= tablet_take_pressed();
        /* Positive is away from the user, as on the mouse. */
        mouse_subtract_z(&dz, -127, 127, 0);
    }

    /* Host bits 0-2 are left, right, middle: Buttons 1-3, primary,
       secondary, tertiary (HID Usage Tables 1.12 s12, p. 67 / PDF 69). */
    dev->cur[0] = b & 0x07;
    dev->cur[5] = (uint8_t) dz;
}

static int
hid_tablet_control(usb_dev_t *usb, const uint8_t *setup, uint8_t *data)
{
    hid_tablet_t *dev    = (hid_tablet_t *) usb->priv;
    uint16_t      wvalue = setup[2] | (setup[3] << 8);
    uint16_t      windex = setup[4] | (setup[5] << 8);

    /* Every request here is addressed to interface 0, the only one. */
    if (windex != 0)
        return USB_DATA_STALL;

    /* GET_DESCRIPTOR for a HID class descriptor, addressed to the interface
       (HID 1.11 s7.1.1, p. 49 / PDF 59). There is one HID and one Report
       descriptor, so any index but 0 STALLs. The HID descriptor is the copy
       inside the configuration descriptor, at offset 18. */
    if ((setup[0] == 0x81) && (setup[1] == 0x06)) {
        if ((wvalue & 0xff) != 0)
            return USB_DATA_STALL;
        switch (wvalue >> 8) {
            case 0x21:
                memcpy(data, &hid_tablet_cfg_desc[18], 9);
                return 9;
            case 0x22:
                memcpy(data, hid_tablet_report_desc, sizeof(hid_tablet_report_desc));
                return sizeof(hid_tablet_report_desc);
            default:
                return USB_DATA_STALL;
        }
    }

    /* GET_PROTOCOL and SET_PROTOCOL are for boot-subclass devices only (HID
       1.11 s7.2.5-7.2.6, p. 54 / PDF 64), so they STALL here. */
    if (setup[0] == 0xa1) {
        switch (setup[1]) {
            case HID_GET_REPORT:
                /* wValue is report type (high) and report ID (low). The
                   only report is Input with no report ID: type 1, ID 0
                   (HID 1.11 s7.2.1, p. 51 / PDF 61). */
                if (wvalue != 0x0100)
                    return USB_DATA_STALL;
                hid_tablet_sample(dev, 0);
                memcpy(data, dev->cur, HID_TABLET_REPORT);
                return HID_TABLET_REPORT;
            case HID_GET_IDLE:
                /* The device uses no report IDs, so a nonzero ID names no
                   report (HID 1.11 s7.2.3, p. 52 / PDF 62). */
                if ((wvalue & 0xff) != 0)
                    return USB_DATA_STALL;
                data[0] = dev->idle.rate;
                return 1;
            default:
                return USB_DATA_STALL;
        }
    }

    if (setup[0] == 0x21) {
        switch (setup[1]) {
            case HID_SET_IDLE:
                /* No report IDs, so a nonzero ID names no report; the high
                   byte is the duration (HID 1.11 s7.2.4, p. 52-53 / PDF 62-63). */
                if ((wvalue & 0xff) != 0)
                    return USB_DATA_STALL;
                hid_idle_set(&dev->idle, wvalue >> 8);
                return 0;
            default:
                /* SET_REPORT included: the tablet has no Output or Feature report. */
                return USB_DATA_STALL;
        }
    }

    return USB_DATA_STALL;
}

/* Interrupt IN. In tablet mode: a report when the state changed. In either
   mode: the current state again once the idle period has run out (HID 1.11
   s7.2.4, p. 53 / PDF 63). Otherwise NAK. */
static int
hid_tablet_data_in(usb_dev_t *usb, UNUSED(int ep), uint8_t *buf, UNUSED(int maxlen))
{
    hid_tablet_t *dev = (hid_tablet_t *) usb->priv;

    hid_tablet_sample(dev, 1);

    if (((mouse_input_mode >= 1) && memcmp(dev->cur, dev->sent, HID_TABLET_REPORT)) || hid_idle_due(&dev->idle)) {
        memcpy(dev->sent, dev->cur, HID_TABLET_REPORT);
        memcpy(buf, dev->cur, HID_TABLET_REPORT);
        /* The wheel is relative: a delta goes out once and an idle repeat
           carries 0. Clearing it in sent too makes any later nonzero delta
           count as a change. */
        dev->cur[5]  = 0;
        dev->sent[5] = 0;
        hid_idle_reported(&dev->idle);
        return HID_TABLET_REPORT;
    }

    return USB_DATA_NAK;
}

/* The state at this point counts as sent, so that the first report waits for
   the user. The VMOUSE driver of Windows 98 scales each position by the width
   of the display, which is 0 until the display driver is up, and a report
   before that ends in a divide error. */
static void
hid_tablet_configured(usb_dev_t *usb, UNUSED(int config))
{
    hid_tablet_t *dev = (hid_tablet_t *) usb->priv;

    hid_tablet_sample(dev, 1); /* drops clicks and wheel motion from before */
    hid_tablet_sample(dev, 0);
    memcpy(dev->sent, dev->cur, HID_TABLET_REPORT);
}

static void
hid_tablet_reset(usb_dev_t *usb)
{
    hid_tablet_t *dev = (hid_tablet_t *) usb->priv;

    /* The recommended default idle rate for mice is infinite, rate 0 (HID
       1.11 s7.2.4, p. 53 / PDF 63). */
    dev->idle.rate    = 0;
    dev->idle.pending = 0;
}

static const usb_dev_ops_t hid_tablet_ops = {
    .control    = hid_tablet_control,
    .data_in    = hid_tablet_data_in,
    .data_out   = NULL,
    .reset      = hid_tablet_reset,
    .configured = hid_tablet_configured
};

static void *
hid_tablet_init(const device_t *info)
{
    hid_tablet_t *dev = (hid_tablet_t *) calloc(1, sizeof(hid_tablet_t));

    dev->usb.name      = "USB Tablet";
    dev->usb.low_speed = 0;
    dev->usb.dev_desc  = hid_tablet_dev_desc;
    dev->usb.cfg_desc  = hid_tablet_cfg_desc;
    dev->usb.cfg_len   = HID_TABLET_CFG_LEN;
    dev->usb.strings   = hid_tablet_strings;
    dev->usb.n_strings = 2;
    dev->usb.ops       = &hid_tablet_ops;
    dev->usb.priv      = dev;
    usb_dev_init(&dev->usb);
    hid_tablet_reset(&dev->usb);

    tablet_set_buttons(3);

    usb_dev_add(&dev->usb, info);

    return dev;
}

static void
hid_tablet_close(void *priv)
{
    hid_tablet_t *dev = (hid_tablet_t *) priv;

    usb_dev_remove(&dev->usb);
    free(dev);
}

const device_t tablet_usb_device = {
    .name          = "USB Tablet",
    .internal_name = "usb_tablet",
    .flags         = DEVICE_USB,
    .local         = 0,
    .init          = hid_tablet_init,
    .close         = hid_tablet_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

/* USB game pads. Each model is a plain HID device, built at init from one row
   of the table below, so its descriptors and reports always agree. A report
   holds the fields in table order, whatever their kind, so a hat or an axis
   can sit between or after the buttons, then padding to a byte.

   The Cobra 2 and the Windows 98 SE entries use their real names and IDs, from
   Creative's and Microsoft's INFs, but no real device was available to dump,
   so the bit order of a report and the speed are this driver's choice. The
   SideWinder collections, usages, report ID and field widths come from
   Windows XP's gckernel.sys and DirectInput maps, and the Game Pad, which they
   leave out, follows its successor. The later Logitech models take their
   controls from those maps and Linux's adi driver, and their field widths are
   estimates, except the WingMan Extreme Digital 3D, Formula (Yellow),
   Gamepad Extreme and Gamepad: their reports are laid out as Logitech's own
   WingMan drivers take the real units' reports apart (see their rows). So
   are the ThrustMaster Rage 3D and Top Gun reports and the NEC PK-GP201 and
   PK-GP301 ones, from ThrustMaster's own USB driver, which also serves those
   NEC units. The others are estimates from reviews, or from similar products
   where nothing could be found.

   The 86Box pads copy no product. Most are the usual low-speed class devices
   of their time, named for their axes and buttons. The 6-axis pad has the
   controls of a twin-stick pad like the Xbox 360 controller. That controller is
   a vendor-class device with its own driver, and this is a HID class pad. Its
   report does not fit in a low-speed packet, so it is full speed. */
#define HID_USAGE_POINTER  0x01
#define HID_USAGE_JOYSTICK 0x04
#define HID_USAGE_GAME_PAD 0x05
#define HID_USAGE_X        0x30
#define HID_USAGE_Y        0x31
#define HID_USAGE_Z        0x32
#define HID_USAGE_RX       0x33
#define HID_USAGE_RY       0x34
#define HID_USAGE_RZ       0x35
#define HID_USAGE_SLIDER   0x36
#define HID_USAGE_HAT      0x39

#define HID_PAD_MAX_FIELDS 8
#define HID_PAD_REPORT_MAX 16
#define HID_PAD_CFG_LEN    (9 + 9 + 9 + 7)

/* The report descriptor is built at init, so its buffer is sized for the
   worst case any row could produce: 16 bytes that every descriptor may carry
   (Usage Page, Usage and Collection, the Report ID, closing the Physical
   collection, the padding item and End Collection), plus 27 bytes a field,
   which is opening the Physical collection (4) and a hat, the longest field
   (23). The HID descriptor gives the report descriptor's length in two bytes,
   but this file fills in only the low one, so the descriptor must stay under
   256 bytes. */
#define HID_PAD_DESC_MAX   (16 + (HID_PAD_MAX_FIELDS * 27))
_Static_assert(HID_PAD_DESC_MAX < 256, "a pad report descriptor must fit wDescriptorLength's low byte");

enum {
    HID_FIELD_ANALOG,         /* unsigned */
    HID_FIELD_SIGNED,
    HID_FIELD_DIGITAL,        /* unsigned, three positions */
    HID_FIELD_DIGITAL_SIGNED, /* signed, three positions */
    HID_FIELD_HAT,            /* bits holds the directions, 4 or 8 */
    HID_FIELD_HAT_FROM_1,     /* the same, counted from 1, 0 when released */
    HID_FIELD_BUTTONS,        /* bits holds the number of buttons */
    HID_FIELD_CONSTANT,       /* unused bits inside the report; usage holds their value */
    HID_FIELD_HALF_LOW,       /* the previous axis's travel below its center, 0 at rest */
    HID_FIELD_HALF_HIGH       /* the same above its center */
};

typedef struct hid_pad_field_t {
    uint8_t kind;
    uint8_t usage;
    uint8_t bits;
    uint8_t pointer; /* in the Physical collection */
    uint8_t range;   /* axes: bits the value spans, when fewer than the field; else 0 */
} hid_pad_field_t;

/* A low-speed model's report, with its ID, must fit in 8 bytes: that is the
   largest interrupt payload a low-speed endpoint may have (USB 1.1 s5.7.3,
   p. 43 / PDF 59). hid_pad_build_descs() checks this. */
typedef struct hid_pad_model_t {
    uint16_t        vid;
    uint16_t        pid;
    const char     *manufacturer;
    const char     *product;
    uint8_t         usage;
    uint8_t         low_speed;
    uint8_t         interval;
    uint8_t         report_id; /* 0 for none */
    uint8_t         physical;  /* axes state Physical extents, see hid_pad_desc_axis() */
    uint8_t         num_fields;
    hid_pad_field_t fields[HID_PAD_MAX_FIELDS];
    /* A report descriptor written out byte for byte, used instead of the one
       built from the fields, for a model whose vendor driver patches the
       descriptor at fixed offsets. It must describe the fields' report. */
    const uint8_t  *report_desc;
    uint8_t         report_desc_len;
} hid_pad_model_t;

enum {
    HID_PAD_COBRA2,
    HID_PAD_GAMEPAD,
    HID_PAD_6AXIS,
    HID_PAD_SIDEWINDER_PAD,
    HID_PAD_SIDEWINDER_PRECISION_PRO,
    HID_PAD_SIDEWINDER_FREESTYLE_PRO,
    HID_PAD_TM_RAGE3D,
    HID_PAD_TM_TOP_GUN,
    HID_PAD_TM_TOP_GUN_REV2,
    HID_PAD_NEC_PK_GP201,
    HID_PAD_NEC_PK_GP301,
    HID_PAD_LOGITECH_WINGMAN_EXTREME,
    HID_PAD_LOGITECH_WINGMAN_EXTREME_THROTTLE,
    HID_PAD_GENIUS_JOYSTICK,
    HID_PAD_GENIUS_GAMEPAD,
    HID_PAD_GUILLEMOT_JET_LEADER,
    HID_PAD_LOGITECH_WINGMAN_FORMULA_YELLOW,
    HID_PAD_LOGITECH_WINGMAN_EXTREME_DIGITAL_3D,
    HID_PAD_LOGITECH_WINGMAN_GAMEPAD_EXTREME,
    HID_PAD_LOGITECH_WINGMAN_GAMEPAD,
    HID_PAD_USB_2AXIS_8BUTTON,
    HID_PAD_USB_3AXIS_8BUTTON,
    HID_PAD_USB_4AXIS_8BUTTON,
    HID_PAD_USB_JOYSTICK_2AXIS_8BUTTON,
    HID_PAD_USB_JOYSTICK_3AXIS_8BUTTON,
    HID_PAD_USB_JOYSTICK_4AXIS_8BUTTON,
};

/* The WingMan Formula (Yellow) report descriptor. Logitech's lower filter
   driver for this pad edits it on the way to the host: it sets the HID
   descriptor's wDescriptorLength to 65, and when the report descriptor
   comes back at 65 bytes or more it drops the last byte and writes Usage
   Z, Input, Usage Rz, Input and End Collection over bytes 38h-40h, which
   turns the two pedal bytes into axes. So the descriptor is 66 bytes, the
   host gets the 65 it was told, and bytes 38h-40h hold, for a host
   without that driver, the same two bytes as vendor-defined data, with
   Report Size 8, Report Count 1 and Logical 0..255 still in effect from
   the Y axis for the driver's items to use. The layout is modeled from
   the driver's edits, not copied from a real unit. */
static const uint8_t hid_pad_formula_yellow_desc[] = {
    0x05, 0x01,       /* Usage Page (Generic Desktop) */
    0x09, 0x04,       /* Usage (Joystick) */
    0xa1, 0x01,       /* Collection (Application) */
    0x09, 0x01,       /*   Usage (Pointer) */
    0xa1, 0x00,       /*   Collection (Physical) */
    0x09, 0x30,       /*     Usage (X) */
    0x16, 0x00, 0x00, /*     Logical Minimum (0) */
    0x26, 0xff, 0x03, /*     Logical Maximum (1023) */
    0x75, 0x0a,       /*     Report Size (10) */
    0x95, 0x01,       /*     Report Count (1) */
    0x81, 0x02,       /*     Input (Data, Variable, Absolute) */
    0xc0,             /*   End Collection */
    0x05, 0x09,       /*   Usage Page (Button) */
    0x19, 0x01,       /*   Usage Minimum (1) */
    0x29, 0x06,       /*   Usage Maximum (6) */
    0x15, 0x00,       /*   Logical Minimum (0) */
    0x25, 0x01,       /*   Logical Maximum (1) */
    0x75, 0x01,       /*   Report Size (1) */
    0x95, 0x06,       /*   Report Count (6) */
    0x81, 0x02,       /*   Input (Data, Variable, Absolute) */
    0x05, 0x01,       /*   Usage Page (Generic Desktop) */
    0x09, 0x31,       /*   Usage (Y) */
    0x15, 0x00,       /*   Logical Minimum (0) */
    0x26, 0xff, 0x00, /*   Logical Maximum (255) */
    0x75, 0x08,       /*   Report Size (8) */
    0x95, 0x01,       /*   Report Count (1) */
    0x81, 0x02,       /*   Input (Data, Variable, Absolute) */
    /* 38h: the bytes the driver rewrites */
    0x06, 0x00, 0xff, /*   Usage Page (vendor-defined FF00h) */
    0x09, 0x01,       /*   Usage (1) */
    0x95, 0x02,       /*   Report Count (2) */
    0x81, 0x02,       /*   Input (Data, Variable, Absolute) */
    0xc0              /* End Collection */
};
_Static_assert(sizeof(hid_pad_formula_yellow_desc) == 0x42, "the WingMan driver patches this descriptor at fixed offsets");

/* The named models carry their real vendor and product IDs. The eight
   generic 86Box models share one product ID, 1209h:86B3h from pid.codes,
   and differ only in their report descriptors. A host reads the axes,
   hat and buttons from the report descriptor, which it asks for each time
   the pad is plugged in (HID 1.11 s7.1, p. 48-49 / PDF 58-59), so
   switching between generic models gives the guest the new layout.
   Windows does keep a game controller's display name and flags per vendor
   and product ID, with no revision in the key, so after a switch the
   Game Controllers list may still name the previous model; a different
   bcdDevice would not change that. */
static const hid_pad_model_t hid_pad_models[] = {
    [HID_PAD_COBRA2] = {
        .vid          = 0x041e,
        .pid          = 0x1003,
        .manufacturer = "Creative Labs",
        .product      = "Creative USB Game Pad II",
        .usage        = HID_USAGE_GAME_PAD,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 4,
        .fields       = {
            { HID_FIELD_DIGITAL, HID_USAGE_X, 8, 1 },
            { HID_FIELD_DIGITAL, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_SLIDER, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 12, 0 }
        }
    },
    [HID_PAD_GAMEPAD] = {
        .vid          = 0x1209,
        .pid          = 0x86b3,
        .manufacturer = "86Box",
        .product      = "USB Gamepad",
        .usage        = HID_USAGE_GAME_PAD,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 3,
        .fields       = {
            { HID_FIELD_DIGITAL, HID_USAGE_X, 8, 1 },
            { HID_FIELD_DIGITAL, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_BUTTONS, 0, 10, 0 }
        }
    },
    [HID_PAD_6AXIS] = {
        .vid          = 0x1209,
        .pid          = 0x86b3,
        .manufacturer = "86Box",
        .product      = "USB Gamepad (6-axis)",
        .usage        = HID_USAGE_GAME_PAD,
        .low_speed    = 0,
        .interval     = 4,
        .report_id    = 0,
        .num_fields   = 8,
        .fields       = {
            /* Unsigned, 0..65535 with the stick centered at 32768.
               Windows 98's HID joystick driver sets up its default
               calibration from 0 to Logical Maximum, so a stick with a
               negative Logical Minimum reads as fully left/up at rest and
               never reaches the left/up half; Windows 2000 reads both
               forms. */
            { HID_FIELD_ANALOG, HID_USAGE_X, 16, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 16, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_RX, 16, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_RY, 16, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Z, 8, 0 },
            { HID_FIELD_ANALOG, HID_USAGE_RZ, 8, 0 },
            { HID_FIELD_HAT, 0, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 11, 0 }
        }
    },
    [HID_PAD_SIDEWINDER_PAD] = {
        .vid          = 0x045e,
        .pid          = 0x0007,
        .manufacturer = "Microsoft",
        .product      = "SideWinder Game Pad USB version 1.0",
        .usage        = HID_USAGE_GAME_PAD,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 1,
        /* Microsoft's SideWinder software sets up each axis's range from
           its Physical extents, and divides by Physical Maximum, so the
           SideWinder rows state them (see hid_pad_desc_axis()). */
        .physical     = 1,
        .num_fields   = 3,
        .fields       = {
            /* Modeled unsigned, since no descriptor from a real unit is
               at hand. Each value sits in a field
               one bit wider than it needs. A field whose Logical Minimum
               is 0 holds an unsigned value (HID 1.11 s5.8, p. 19 /
               PDF 29), but the scaled-value read of the Windows 98 HID
               parser, which the SideWinder software reads every axis
               through, takes every value field as signed at its Report
               Size and drops a value whose top bit is set: an 8-bit
               0..255 axis would read 0 from the center on. Only that read
               does this: the parser's plain value read returns the bits
               unchanged, and an unsigned field read that way keeps its
               full range. With the top bit always clear both readings
               agree. */
            { HID_FIELD_DIGITAL, HID_USAGE_X, 9, 1, 8 },
            { HID_FIELD_DIGITAL, HID_USAGE_Y, 9, 1, 8 },
            { HID_FIELD_BUTTONS, 0, 10, 0 }
        }
    },
    [HID_PAD_SIDEWINDER_PRECISION_PRO] = {
        .vid          = 0x045e,
        .pid          = 0x0008,
        .manufacturer = "Microsoft",
        .product      = "Microsoft SideWinder Precision Pro (USB)",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 1,
        .physical     = 1,
        .num_fields   = 7,
        .fields       = {
            /* Modeled unsigned with a clear top bit, as for the Game Pad
               above; the report is then 8 bytes with its ID, the most a
               low-speed packet holds. */
            { HID_FIELD_ANALOG, HID_USAGE_X, 11, 1, 10 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 11, 1, 10 },
            { HID_FIELD_ANALOG, HID_USAGE_RZ, 7, 1, 6 },
            { HID_FIELD_HAT, 0, 8, 1 },
            { HID_FIELD_BUTTONS, 0, 4, 1 },
            { HID_FIELD_BUTTONS, 0, 5, 0 },
            { HID_FIELD_ANALOG, HID_USAGE_SLIDER, 8, 0, 7 }
        }
    },
    [HID_PAD_SIDEWINDER_FREESTYLE_PRO] = {
        .vid          = 0x045e,
        .pid          = 0x000e,
        .manufacturer = "Microsoft",
        .product      = "Microsoft SideWinder Freestyle Pro (USB)",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 1,
        /* Here the SideWinder software scales the tilt by the X and Y
           Physical Maximum from the first poll on; without Physical
           extents Windows 98 stops with a divide error at boot. */
        .physical     = 1,
        .num_fields   = 6,
        .fields       = {
            /* Modeled unsigned with a clear top bit, as for the Game Pad
               above. */
            { HID_FIELD_ANALOG, HID_USAGE_X, 11, 1, 10 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 11, 1, 10 },
            { HID_FIELD_HAT, 0, 8, 1 },
            { HID_FIELD_BUTTONS, 0, 4, 1 },
            { HID_FIELD_BUTTONS, 0, 6, 0 },
            { HID_FIELD_ANALOG, HID_USAGE_SLIDER, 7, 0, 6 }
        }
    },
    [HID_PAD_TM_RAGE3D] = {
        .vid          = 0x044f,
        .pid          = 0xa003,
        .manufacturer = "ThrustMaster",
        .product      = "ThrustMaster Rage 3D USB Game Pad",
        .usage        = HID_USAGE_GAME_PAD,
        .physical     = 1,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 3,
        .fields       = {
            /* ThrustMaster's USB driver for its pads does not parse the
               report descriptor. It reads a fixed number of bytes from
               the interrupt pipe for each product ID, 4 for this pad,
               and refuses a shorter packet, then takes the bytes apart
               at fixed places: X and Y as signed bytes centered on 0,
               and eleven buttons from bit 0 of byte 2. So the report is
               laid out that way, padded to 4 bytes, and the descriptor
               says the same to a host that does read it, with the
               Physical extents hid_pad_desc_axis() explains. Modeled from
               that driver, as no descriptor from a real unit is at
               hand. */
            { HID_FIELD_SIGNED, HID_USAGE_X, 8, 1 },
            { HID_FIELD_SIGNED, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_BUTTONS, 0, 11, 0 }
        }
    },
    [HID_PAD_TM_TOP_GUN] = {
        .vid          = 0x044f,
        .pid          = 0xa0a0,
        .manufacturer = "ThrustMaster",
        .product      = "ThrustMaster Top Gun USB Joystick",
        .usage        = HID_USAGE_JOYSTICK,
        .physical     = 1,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 5,
        .fields       = {
            /* The ThrustMaster driver reads 4 bytes from this stick: X
               and Y as signed bytes centered on 0, the hat in the low
               nibble of byte 2 and four buttons in its high nibble. It
               does not look at byte 3, which is sent as 0. Modeled from
               that driver, as no descriptor from a real unit is at
               hand. */
            { HID_FIELD_SIGNED, HID_USAGE_X, 8, 1 },
            { HID_FIELD_SIGNED, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_HAT_FROM_1, 0, 4, 0 },
            { HID_FIELD_BUTTONS, 0, 4, 0 },
            { HID_FIELD_CONSTANT, 0, 8, 0 }
        }
    },
    [HID_PAD_TM_TOP_GUN_REV2] = {
        .vid          = 0x044f,
        .pid          = 0xa0a1,
        .manufacturer = "ThrustMaster",
        .product      = "ThrustMaster Top Gun USB Joystick (rev2)",
        .usage        = HID_USAGE_JOYSTICK,
        .physical     = 1,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 7,
        .fields       = {
            /* The same bytes as the first Top Gun, but the ThrustMaster
               driver reads 8 bytes from this revision. It does not look
               past byte 2, so bytes 3-7 are sent as 0. */
            { HID_FIELD_SIGNED, HID_USAGE_X, 8, 1 },
            { HID_FIELD_SIGNED, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_HAT_FROM_1, 0, 4, 0 },
            { HID_FIELD_BUTTONS, 0, 4, 0 },
            { HID_FIELD_CONSTANT, 0, 16, 0 },
            { HID_FIELD_CONSTANT, 0, 16, 0 },
            { HID_FIELD_CONSTANT, 0, 8, 0 }
        }
    },
    [HID_PAD_NEC_PK_GP201] = {
        .vid          = 0x044f,
        .pid          = 0xa201,
        .manufacturer = "NEC",
        .product      = "NEC PK-GP201 PlayStick",
        .usage        = HID_USAGE_JOYSTICK,
        .physical     = 1,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 7,
        .fields       = {
            /* This pad's driver is ThrustMaster's, which reads it the
               same way as the second Top Gun: 8 bytes, X and Y as signed
               bytes centered on 0, the hat in the low nibble of byte 2,
               four buttons in its high nibble, and nothing past byte 2,
               so bytes 3-7 are sent as 0. X and Y carry Physical extents
               for Windows 98's HID driver, see hid_pad_desc_axis().
               Modeled from that driver, as no descriptor from a real unit
               is at hand. */
            { HID_FIELD_SIGNED, HID_USAGE_X, 8, 1 },
            { HID_FIELD_SIGNED, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_HAT_FROM_1, 0, 4, 0 },
            { HID_FIELD_BUTTONS, 0, 4, 0 },
            { HID_FIELD_CONSTANT, 0, 16, 0 },
            { HID_FIELD_CONSTANT, 0, 16, 0 },
            { HID_FIELD_CONSTANT, 0, 8, 0 }
        }
    },
    [HID_PAD_NEC_PK_GP301] = {
        .vid          = 0x044f,
        .pid          = 0xa01b,
        .manufacturer = "NEC",
        .product      = "NEC PK-GP301 Driving Wheel",
        .usage        = HID_USAGE_JOYSTICK,
        .physical     = 1,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 3,
        .fields       = {
            /* This wheel's driver is ThrustMaster's, which reads 3 bytes
               from it: the wheel as X and the pedals as Y, both signed
               bytes centered on 0, and four buttons from bit 0 of byte 2.
               X and Y carry Physical extents for Windows 98's HID driver,
               see hid_pad_desc_axis(). Modeled from that driver, as no
               descriptor from a real unit is at hand. */
            { HID_FIELD_SIGNED, HID_USAGE_X, 8, 1 },
            { HID_FIELD_SIGNED, HID_USAGE_Y, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 4, 0 }
        }
    },
    [HID_PAD_LOGITECH_WINGMAN_EXTREME] = {
        .vid          = 0x046d,
        .pid          = 0x0200,
        .manufacturer = "Logitech",
        .product      = "Logitech USB WingMan Extreme Joystick",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 4,
        .fields       = {
            { HID_FIELD_ANALOG, HID_USAGE_X, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_HAT, 0, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 6, 0 }
        }
    },
    [HID_PAD_LOGITECH_WINGMAN_EXTREME_THROTTLE] = {
        .vid          = 0x046d,
        .pid          = 0xc201,
        .manufacturer = "Logitech",
        .product      = "Logitech USB WingMan Extreme Joystick with Throttle",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 6,
        .fields       = {
            { HID_FIELD_ANALOG, HID_USAGE_X, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_RZ, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_SLIDER, 8, 1 },
            { HID_FIELD_HAT, 0, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 7, 0 }
        }
    },
    [HID_PAD_GENIUS_JOYSTICK] = {
        .vid          = 0x0458,
        .pid          = 0x1001,
        .manufacturer = "Genius",
        .product      = "Genius USB Joystick",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 5,
        .fields       = {
            { HID_FIELD_ANALOG, HID_USAGE_X, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_SLIDER, 8, 0 },
            { HID_FIELD_HAT, 0, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 6, 0 }
        }
    },
    [HID_PAD_GENIUS_GAMEPAD] = {
        .vid          = 0x0458,
        .pid          = 0x1002,
        .manufacturer = "Genius",
        .product      = "Genius USB Game Pad",
        .usage        = HID_USAGE_GAME_PAD,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 3,
        .fields       = {
            { HID_FIELD_DIGITAL, HID_USAGE_X, 8, 1 },
            { HID_FIELD_DIGITAL, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_BUTTONS, 0, 8, 0 }
        }
    },
    [HID_PAD_GUILLEMOT_JET_LEADER] = {
        .vid          = 0x06f8,
        .pid          = 0x0002,
        .manufacturer = "Guillemot",
        .product      = "Guillemot Jet Leader USB Joystick",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 6,
        .fields       = {
            { HID_FIELD_ANALOG, HID_USAGE_X, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_RZ, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_SLIDER, 8, 1 },
            { HID_FIELD_HAT, 0, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 6, 0 }
        }
    },
    [HID_PAD_LOGITECH_WINGMAN_FORMULA_YELLOW] = {
        .vid          = 0x046d,
        .pid          = 0xc202,
        .manufacturer = "Logitech",
        .product      = "Logitech WingMan Formula (Yellow)(USB)",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 5,
        .fields       = {
            /* The 5-byte report Logitech's WingMan driver takes apart at
               fixed bit positions: the wheel in 10 bits, six buttons, the
               two pedals combined on one axis, then each pedal on its own
               (the gas below the combined axis's center, the brake
               above it, 0 when released). Modeled from that driver, as no
               descriptor from a real unit is at hand. */
            { HID_FIELD_ANALOG, HID_USAGE_X, 10, 1 },
            { HID_FIELD_BUTTONS, 0, 6, 0 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 8, 0 },
            { HID_FIELD_HALF_LOW, HID_USAGE_Z, 8, 0 },
            { HID_FIELD_HALF_HIGH, HID_USAGE_RZ, 8, 0 }
        },
        .report_desc     = hid_pad_formula_yellow_desc,
        .report_desc_len = sizeof(hid_pad_formula_yellow_desc)
    },
    [HID_PAD_LOGITECH_WINGMAN_EXTREME_DIGITAL_3D] = {
        .vid          = 0x046d,
        .pid          = 0xc207,
        .manufacturer = "Logitech",
        .product      = "Logitech WingMan Extreme Digital 3D (USB)",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 7,
        .fields       = {
            /* The 6-byte report of the real stick, as Logitech's own
               WingMan drivers take it apart at fixed bit positions
               without reading the report descriptor: X and Y 10 bits
               each, the hat in the high nibble of byte 2, the twist in
               byte 3, seven buttons and an unused bit in byte 4, the
               throttle in byte 5. Any other order makes those drivers
               read one control as another. The twist and throttle sit
               outside the Pointer collection on purpose, as they follow
               the hat in the report; a collection groups usages for the
               host and does not move a field (HID 1.11 s6.2.2.6,
               p. 33 / PDF 43). */
            { HID_FIELD_ANALOG, HID_USAGE_X, 10, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 10, 1 },
            { HID_FIELD_HAT, 0, 8, 0 },
            { HID_FIELD_ANALOG, HID_USAGE_RZ, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 7, 0 },
            { HID_FIELD_CONSTANT, 0, 1, 0 },
            { HID_FIELD_ANALOG, HID_USAGE_SLIDER, 8, 0 }
        }
    },
    [HID_PAD_LOGITECH_WINGMAN_GAMEPAD_EXTREME] = {
        .vid          = 0x046d,
        .pid          = 0xc208,
        .manufacturer = "Logitech",
        .product      = "Logitech WingMan Gamepad Extreme (USB)",
        .usage        = HID_USAGE_GAME_PAD,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 7,
        .fields       = {
            /* The 5-byte report Logitech's WingMan drivers take apart at
               fixed bit positions: the D-pad in the low nibble of byte 0
               and the first four buttons above it, X and Y in 10 bits
               each, four unused bits, then up to eight more buttons in
               byte 4. Modeled from that driver, as no descriptor from a
               real unit is at hand. */
            { HID_FIELD_HAT, 0, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 4, 0 },
            { HID_FIELD_ANALOG, HID_USAGE_X, 10, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 10, 1 },
            { HID_FIELD_CONSTANT, 0, 4, 0 },
            { HID_FIELD_BUTTONS, 0, 7, 0 },
            { HID_FIELD_CONSTANT, 0, 1, 0 }
        }
    },
    [HID_PAD_LOGITECH_WINGMAN_GAMEPAD] = {
        .vid          = 0x046d,
        .pid          = 0xc209,
        .manufacturer = "Logitech",
        .product      = "Logitech WingMan Gamepad (USB)",
        .usage        = HID_USAGE_GAME_PAD,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 7,
        .fields       = {
            /* Logitech's WingMan drivers read this pad's report at the
               same fixed bit positions as the Gamepad Extreme's above.
               This pad has no hat, its D-pad being the X and Y axes, so
               the hat nibble holds 8, the value those drivers read as
               centered, and the host skips it as a constant field. */
            { HID_FIELD_CONSTANT, 8, 4, 0 },
            { HID_FIELD_BUTTONS, 0, 4, 0 },
            { HID_FIELD_DIGITAL, HID_USAGE_X, 10, 1 },
            { HID_FIELD_DIGITAL, HID_USAGE_Y, 10, 1 },
            { HID_FIELD_CONSTANT, 0, 4, 0 },
            { HID_FIELD_BUTTONS, 0, 7, 0 },
            { HID_FIELD_CONSTANT, 0, 1, 0 }
        }
    },
    [HID_PAD_USB_2AXIS_8BUTTON] = {
        .vid          = 0x1209,
        .pid          = 0x86b3,
        .manufacturer = "86Box",
        .product      = "USB gamepad (2-axis, 8-button)",
        .usage        = HID_USAGE_GAME_PAD,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 3,
        .fields       = {
            { HID_FIELD_DIGITAL, HID_USAGE_X, 8, 1 },
            { HID_FIELD_DIGITAL, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_BUTTONS, 0, 8, 0 }
        }
    },
    [HID_PAD_USB_3AXIS_8BUTTON] = {
        .vid          = 0x1209,
        .pid          = 0x86b3,
        .manufacturer = "86Box",
        .product      = "USB gamepad (3-axis, 8-button)",
        .usage        = HID_USAGE_GAME_PAD,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 4,
        .fields       = {
            { HID_FIELD_DIGITAL, HID_USAGE_X, 8, 1 },
            { HID_FIELD_DIGITAL, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_SLIDER, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 8, 0 }
        }
    },
    [HID_PAD_USB_4AXIS_8BUTTON] = {
        .vid          = 0x1209,
        .pid          = 0x86b3,
        .manufacturer = "86Box",
        .product      = "USB gamepad (4-axis, 8-button)",
        .usage        = HID_USAGE_GAME_PAD,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 5,
        .fields       = {
            { HID_FIELD_ANALOG, HID_USAGE_X, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Z, 8, 0 },
            { HID_FIELD_ANALOG, HID_USAGE_RZ, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 8, 0 }
        }
    },
    [HID_PAD_USB_JOYSTICK_2AXIS_8BUTTON] = {
        .vid          = 0x1209,
        .pid          = 0x86b3,
        .manufacturer = "86Box",
        .product      = "USB joystick (2-axis, 8-button)",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 3,
        .fields       = {
            { HID_FIELD_ANALOG, HID_USAGE_X, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_BUTTONS, 0, 8, 0 }
        }
    },
    [HID_PAD_USB_JOYSTICK_3AXIS_8BUTTON] = {
        .vid          = 0x1209,
        .pid          = 0x86b3,
        .manufacturer = "86Box",
        .product      = "USB joystick (3-axis, 8-button)",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 4,
        .fields       = {
            { HID_FIELD_ANALOG, HID_USAGE_X, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_SLIDER, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 8, 0 }
        }
    },
    [HID_PAD_USB_JOYSTICK_4AXIS_8BUTTON] = {
        .vid          = 0x1209,
        .pid          = 0x86b3,
        .manufacturer = "86Box",
        .product      = "USB joystick (4-axis, 8-button)",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 5,
        .fields       = {
            { HID_FIELD_ANALOG, HID_USAGE_X, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_RZ, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_SLIDER, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 8, 0 }
        }
    }
};

/* device_t.local: the model in the high byte, the pad in the low byte. */
#define HID_PAD_LOCAL(model, pad) (((model) << 8) | (pad))

typedef struct hid_pad_t {
    usb_dev_t              usb;
    const hid_pad_model_t *model;
    int                    slot; /* which pad in joystick_state */
    int                    report_len;
    int                    report_desc_len;
    const char            *strings[2];
    uint8_t                dev_desc[18];
    uint8_t                cfg_desc[HID_PAD_CFG_LEN];
    uint8_t                report_desc[HID_PAD_DESC_MAX];
    hid_idle_t             idle;
    uint8_t                sent[HID_PAD_REPORT_MAX];
    uint8_t                sent_valid;
} hid_pad_t;

static int
hid_pad_field_bits(const hid_pad_field_t *field)
{
    return ((field->kind == HID_FIELD_HAT) || (field->kind == HID_FIELD_HAT_FROM_1)) ? 4 : field->bits;
}

/* An axis value spans the whole field unless the row says otherwise. */
static int
hid_pad_value_bits(const hid_pad_field_t *field)
{
    return field->range ? field->range : field->bits;
}

static int
hid_pad_report_bits(const hid_pad_model_t *model)
{
    int bits = 0;

    for (int i = 0; i < model->num_fields; i++)
        bits += hid_pad_field_bits(&model->fields[i]);

    return bits;
}

/* Logical range, Report Size, Report Count 1, and an Input item. */
static int
hid_pad_desc_axis(uint8_t *d, const hid_pad_field_t *field, int physical)
{
    int len    = 0;
    int is_sgn = (field->kind == HID_FIELD_SIGNED) || (field->kind == HID_FIELD_DIGITAL_SIGNED);
    int vbits  = hid_pad_value_bits(field);
    int min    = is_sgn ? -(1 << (vbits - 1)) : 0;
    int max    = is_sgn ? ((1 << (vbits - 1)) - 1) : ((1 << vbits) - 1);

    d[len++] = 0x16; /* Logical Minimum */
    d[len++] = min & 0xff;
    d[len++] = (min >> 8) & 0xff;
    /* The extents are themselves signed numbers (HID 1.11 s6.2.2.7,
       p. 38 / PDF 48), so a maximum past 7FFFh, such as 65535 for an
       unsigned 16-bit axis, would read as negative in two bytes and goes
       in the 4-byte form. */
    if (max > 0x7fff) {
        d[len++] = 0x27; /* Logical Maximum, 4 bytes */
        d[len++] = max & 0xff;
        d[len++] = (max >> 8) & 0xff;
        d[len++] = (max >> 16) & 0xff;
        d[len++] = (max >> 24) & 0xff;
    } else {
        d[len++] = 0x26; /* Logical Maximum */
        d[len++] = max & 0xff;
        d[len++] = (max >> 8) & 0xff;
    }
    /* Physical extents are a linear mapping of the Logical ones (HID 1.11
       s6.2.2.7, p. 38 / PDF 48); with none, a host takes the Logical
       extents. The models that set .physical state them for one of two
       reasons:
       - Some vendor drivers read Physical Maximum straight from the parsed
         value caps and divide by it, and Windows 98 hands them 0 when the
         descriptor gives no Physical extents.
       - Windows 98's own HID joystick driver reads each axis scaled to its
         Physical extents when it has them, and gives the joystick layer
         the Physical range, else the Logical one. A signed axis with no
         Physical extents thus arrives as -128..127 (8 bits), and the
         joystick layer's calibration loses the negative half. Physical
         extents 0..255 over Logical -128..127 are the same travel counted
         from 0, so the scaled value runs 0..255 with the center in the
         middle, as from an unsigned axis. The bytes on the wire stay
         signed, for vendor drivers that read them raw.
       So the Physical Minimum is 0 and the Physical Maximum is the width of
       the Logical range, which for an unsigned axis is its Logical Maximum.
       hid_pad_build_descs() allows this only on axes of up to 15 bits, so
       the maximum fits the 2-byte form. */
    if (physical) {
        int pmax = max - min;

        d[len++] = 0x35; /* Physical Minimum (0) */
        d[len++] = 0x00;
        d[len++] = 0x46; /* Physical Maximum */
        d[len++] = pmax & 0xff;
        d[len++] = (pmax >> 8) & 0xff;
    }
    d[len++] = 0x75; /* Report Size */
    d[len++] = field->bits;
    d[len++] = 0x95; /* Report Count (1) */
    d[len++] = 0x01;
    d[len++] = 0x81; /* Input (Data, Variable, Absolute) */
    d[len++] = 0x02;
    /* Physical extents are global items and would carry on into the
       fields after this one; Maximum 0 with Minimum 0 sends the parser
       back to the Logical extents. */
    if (physical) {
        d[len++] = 0x45; /* Physical Maximum (0) */
        d[len++] = 0x00;
    }

    return len;
}

static int
hid_pad_desc_hat(uint8_t *d, const hid_pad_field_t *field)
{
    /* A hat counted from 1 counts in eighths of a turn even when it has
       only four directions, see hid_pad_hat_from_1(). */
    int len     = 0;
    int from_1  = (field->kind == HID_FIELD_HAT_FROM_1);
    int steps   = from_1 ? 8 : field->bits;
    int degrees = 360 - (360 / steps);

    d[len++] = 0x09; /* Usage (Hat Switch) */
    d[len++] = HID_USAGE_HAT;
    d[len++] = 0x15; /* Logical Minimum */
    d[len++] = from_1;
    d[len++] = 0x25; /* Logical Maximum */
    d[len++] = from_1 ? steps : (steps - 1);
    d[len++] = 0x35; /* Physical Minimum (0) */
    d[len++] = 0x00;
    d[len++] = 0x46; /* Physical Maximum */
    d[len++] = degrees & 0xff;
    d[len++] = degrees >> 8;
    d[len++] = 0x65; /* Unit (Degrees) */
    d[len++] = 0x14;
    d[len++] = 0x75; /* Report Size (4) */
    d[len++] = 0x04;
    d[len++] = 0x95; /* Report Count (1) */
    d[len++] = 0x01;
    d[len++] = 0x81; /* Input (Data, Variable, Absolute, Null State) */
    d[len++] = 0x42;
    /* Physical extents and Unit are global items, so they would carry on
       into every field after the hat. With Physical Minimum and Maximum
       both 0 the parser goes back to using the Logical extents (HID 1.11
       s6.2.2.7, p. 38 / PDF 48), and Unit None drops the degrees. */
    d[len++] = 0x45; /* Physical Maximum (0) */
    d[len++] = 0x00;
    d[len++] = 0x65; /* Unit (None) */
    d[len++] = 0x00;

    return len;
}

/* The buttons of a model number on from each other across their fields. */
static int
hid_pad_desc_buttons(uint8_t *d, const hid_pad_field_t *field, int first)
{
    int len = 0;

    d[len++] = 0x05; /* Usage Page (Button) */
    d[len++] = 0x09;
    d[len++] = 0x19; /* Usage Minimum */
    d[len++] = first;
    d[len++] = 0x29; /* Usage Maximum */
    d[len++] = first + field->bits - 1;
    d[len++] = 0x15; /* Logical Minimum (0) */
    d[len++] = 0x00;
    d[len++] = 0x25; /* Logical Maximum (1) */
    d[len++] = 0x01;
    d[len++] = 0x75; /* Report Size (1) */
    d[len++] = 0x01;
    d[len++] = 0x95; /* Report Count */
    d[len++] = field->bits;
    d[len++] = 0x81; /* Input (Data, Variable, Absolute) */
    d[len++] = 0x02;
    d[len++] = 0x05; /* Usage Page (Generic Desktop) */
    d[len++] = 0x01;

    return len;
}

static int
hid_pad_build_report_desc(const hid_pad_model_t *model, uint8_t *d)
{
    int len     = 0;
    int padding = -hid_pad_report_bits(model) & 7;
    int button  = 1;
    int pointer = 0;

    d[len++] = 0x05; /* Usage Page (Generic Desktop) */
    d[len++] = 0x01;
    d[len++] = 0x09; /* Usage */
    d[len++] = model->usage;
    d[len++] = 0xa1; /* Collection (Application) */
    d[len++] = 0x01;

    if (model->report_id) {
        d[len++] = 0x85; /* Report ID */
        d[len++] = model->report_id;
    }

    for (int i = 0; i < model->num_fields; i++) {
        const hid_pad_field_t *field = &model->fields[i];

        if (field->pointer != pointer) {
            if (field->pointer) {
                d[len++] = 0x09; /* Usage (Pointer) */
                d[len++] = HID_USAGE_POINTER;
                d[len++] = 0xa1; /* Collection (Physical) */
                d[len++] = 0x00;
            } else
                d[len++] = 0xc0; /* End Collection */

            pointer = field->pointer;
        }

        switch (field->kind) {
            case HID_FIELD_HAT:
            case HID_FIELD_HAT_FROM_1:
                len += hid_pad_desc_hat(&d[len], field);
                break;
            case HID_FIELD_BUTTONS:
                len += hid_pad_desc_buttons(&d[len], field, button);
                button += field->bits;
                break;
            case HID_FIELD_CONSTANT:
                /* An Input item with the Constant bit set declares bits
                   the host skips (HID 1.11 s6.2.2.5, p. 30 / PDF 40), so
                   a later field can sit at the byte the real device puts
                   it in. */
                d[len++] = 0x75; /* Report Size */
                d[len++] = field->bits;
                d[len++] = 0x95; /* Report Count (1) */
                d[len++] = 0x01;
                d[len++] = 0x81; /* Input (Constant) */
                d[len++] = 0x01;
                break;
            default:
                d[len++] = 0x09; /* Usage */
                d[len++] = field->usage;
                len += hid_pad_desc_axis(&d[len], field, model->physical);
                break;
        }
    }

    if (pointer)
        d[len++] = 0xc0; /* End Collection */

    if (padding) {
        d[len++] = 0x75; /* Report Size */
        d[len++] = padding;
        d[len++] = 0x95; /* Report Count (1) */
        d[len++] = 0x01;
        d[len++] = 0x81; /* Input (Constant) */
        d[len++] = 0x01;
    }

    d[len++] = 0xc0; /* End Collection */

    return len;
}

/* The number of Input bits a written-out report descriptor declares, or -1
   if it is not made of whole short items. Each short item is a prefix byte
   whose low two bits give 0, 1, 2 or 4 data bytes (HID 1.11 s6.2.2.2, p. 26
   / PDF 36); an Input item adds Report Size times Report Count, the global
   values in effect at that point (HID 1.11 s6.2.2.7, p. 35-36 / PDF 45-46).
   Long items and Push/Pop are not handled: no fixed descriptor uses them. */
static int
hid_pad_desc_input_bits(const uint8_t *d, int len)
{
    int bits  = 0;
    int size  = 0;
    int count = 0;
    int pos   = 0;

    while (pos < len) {
        int      prefix = d[pos++];
        int      dlen   = ((prefix & 3) == 3) ? 4 : (prefix & 3);
        uint32_t data   = 0;

        if ((prefix == 0xfe) || ((pos + dlen) > len))
            return -1;
        for (int i = 0; i < dlen; i++)
            data |= (uint32_t) d[pos++] << (i * 8);

        switch (prefix & 0xfc) {
            case 0x74: /* Report Size */
                size = data;
                break;
            case 0x94: /* Report Count */
                count = data;
                break;
            case 0x80: /* Input */
                bits += size * count;
                break;
            default:
                break;
        }
    }

    return bits;
}

static void
hid_pad_build_descs(hid_pad_t *dev)
{
    const hid_pad_model_t *model = dev->model;

    static const uint8_t dev_template[18] = {
        18, 0x01,   /* bLength, DEVICE */
        0x10, 0x01, /* bcdUSB 1.10 */
        0x00, 0x00, 0x00,
        0,          /* bMaxPacketSize0 */
        0x00, 0x00, /* idVendor */
        0x00, 0x00, /* idProduct */
        0x00, 0x01, /* bcdDevice */
        1, 2, 0,    /* iManufacturer, iProduct, iSerialNumber */
        1           /* bNumConfigurations */
    };
    static const uint8_t cfg_template[HID_PAD_CFG_LEN] = {
        /* Configuration */
        9, 0x02, HID_PAD_CFG_LEN, 0x00, 1, 1, 0,
        0x80, /* bus powered, no remote wakeup */
        50,   /* 100 mA, in 2 mA units */
        /* Interface 0: HID, no subclass, no protocol (HID 1.11 s4.2-4.3, p. 8-9 / PDF 18-19) */
        9, 0x04, 0, 0, 1, 0x03, 0x00, 0x00, 0,
        /* HID descriptor, between interface and endpoint (HID 1.11 s7.1, p. 48 / PDF 58) */
        9, 0x21, 0x11, 0x01, 0, 1, 0x22, 0x00, 0x00,
        /* Endpoint 1 IN, interrupt. 10 ms is the shortest period a low-speed
           endpoint may ask for (USB 1.1 s5.7.4, p. 45 / PDF 61). */
        7, 0x05, 0x81, 0x03, 0x00, 0x00, 0
    };

    dev->report_len = ((hid_pad_report_bits(model) + 7) / 8) + !!model->report_id;
    /* A row too large for the report buffer, or for a low-speed packet, is a
       bug in the table, so stop here rather than overrun or send it. */
    if (dev->report_len > HID_PAD_REPORT_MAX)
        fatal("USB pad %s: %d-byte report is over %d bytes\n", model->product, dev->report_len, HID_PAD_REPORT_MAX);
    if (model->low_speed && (dev->report_len > 8))
        fatal("USB pad %s: %d-byte report does not fit a low-speed packet\n", model->product, dev->report_len);
    for (int i = 0, axes = 0; i < model->num_fields; i++) {
        const hid_pad_field_t *field = &model->fields[i];

        switch (field->kind) {
            case HID_FIELD_ANALOG:
            case HID_FIELD_SIGNED:
            case HID_FIELD_DIGITAL:
            case HID_FIELD_DIGITAL_SIGNED:
                axes++;
                break;
            case HID_FIELD_HALF_LOW:
            case HID_FIELD_HALF_HIGH:
                /* It reads the axis before it, so there must be one. */
                if (!axes)
                    fatal("USB pad %s: a half-axis field comes before any axis\n", model->product);
                break;
            case HID_FIELD_CONSTANT:
                if ((field->bits < 8) && (field->usage >= (1 << field->bits)))
                    fatal("USB pad %s: a constant value is wider than its field\n", model->product);
                break;
            default:
                break;
        }
        if (field->range > field->bits)
            fatal("USB pad %s: an axis value is wider than its field\n", model->product);
        if (!model->physical)
            continue;
        if (((field->kind == HID_FIELD_ANALOG) || (field->kind == HID_FIELD_DIGITAL) || (field->kind == HID_FIELD_SIGNED) || (field->kind == HID_FIELD_DIGITAL_SIGNED))
            && (hid_pad_value_bits(field) > 15))
            fatal("USB pad %s: Physical extents need an axis of 15 bits or fewer\n", model->product);
    }
    if (model->report_desc) {
        /* The host lays the report out from the descriptor, so a written-out
           one must declare exactly the bits the fields fill (any padding is
           a Constant field), and must fit the buffer. */
        if (model->report_desc_len > HID_PAD_DESC_MAX)
            fatal("USB pad %s: %d-byte report descriptor is over %d bytes\n", model->product, model->report_desc_len, HID_PAD_DESC_MAX);
        if (hid_pad_desc_input_bits(model->report_desc, model->report_desc_len) != hid_pad_report_bits(model))
            fatal("USB pad %s: report descriptor does not match the fields\n", model->product);
        memcpy(dev->report_desc, model->report_desc, model->report_desc_len);
        dev->report_desc_len = model->report_desc_len;
    } else
        dev->report_desc_len = hid_pad_build_report_desc(model, dev->report_desc);

    memcpy(dev->dev_desc, dev_template, sizeof(dev_template));
    /* 8 is the only size allowed at low speed (USB 1.1 s5.5.3, p. 37 / PDF 53). */
    dev->dev_desc[7]  = model->low_speed ? 8 : 64;
    dev->dev_desc[8]  = model->vid & 0xff;
    dev->dev_desc[9]  = model->vid >> 8;
    dev->dev_desc[10] = model->pid & 0xff;
    dev->dev_desc[11] = model->pid >> 8;

    memcpy(dev->cfg_desc, cfg_template, sizeof(cfg_template));
    dev->cfg_desc[25] = dev->report_desc_len;
    dev->cfg_desc[31] = dev->report_len;
    dev->cfg_desc[33] = model->interval;

    dev->strings[0] = model->manufacturer;
    dev->strings[1] = model->product;
}

/* An axis as an unsigned field of the given width. */
static int
hid_pad_axis_unsigned(int value, int bits)
{
    int ret = (value + 32768) >> (16 - bits);
    int max = (1 << bits) - 1;

    return (ret < 0) ? 0 : ((ret > max) ? max : ret);
}

/* Host axes are not always in range, so this keeps a stick in its field. */
static int
hid_pad_axis_signed(int value, int bits)
{
    int ret = value >> (16 - bits);
    int max = (1 << (bits - 1)) - 1;

    return (ret < (-max - 1)) ? (-max - 1) : ((ret > max) ? max : ret);
}

/* The travel of an axis to one side of its center, 0 at the center and the
   field's maximum at that end. */
static int
hid_pad_axis_half(int value, int bits)
{
    int ret = value >> (15 - bits);
    int max = (1 << bits) - 1;

    return (ret < 0) ? 0 : ((ret > max) ? max : ret);
}

/* A digital axis has only its ends and a centre. */
static int
hid_pad_axis_digital(int value, int low, int centre, int high)
{
    if (value < -16384)
        return low;

    return (value > 16384) ? high : centre;
}

/* The hat counts in steps from up. Released sends 8, outside the Logical
   range: the hat is a Null State field, which reports a value outside its
   Logical Minimum and Maximum when it has nothing to say (HID 1.11 s6.2.2.5,
   p. 31 / PDF 41). */
static int
hid_pad_hat(int angle, int directions)
{
    int step = 360 / directions;

    if (angle < 0)
        return 8;

    return ((angle + (step / 2)) % 360) / step;
}

/* The ThrustMaster pads' hat, modeled from how ThrustMaster's USB driver
   decodes it: a count of eighths of a turn from up, plus one, so 1, 3, 5
   and 7 are up, right, down and left. The driver reads 0, and any other
   value, as centered, so a four-way hat sends only those four codes. The
   0 sent when the hat is released is below the descriptor's Logical
   Minimum of 1, so a HID host reads it as the Null State (HID 1.11
   s6.2.2.5, p. 31 / PDF 41). */
static int
hid_pad_hat_from_1(int angle, int directions)
{
    if (angle < 0)
        return 0;

    return 1 + (hid_pad_hat(angle, directions) * (8 / directions));
}

static void
hid_pad_put_bits(uint8_t *rep, int *pos, int value, int bits)
{
    for (int i = 0; i < bits; i++, (*pos)++)
        if (value & (1 << i))
            rep[*pos >> 3] |= 1 << (*pos & 7);
}

static int
hid_pad_report(const hid_pad_t *dev, uint8_t *rep)
{
    const hid_pad_model_t  *model  = dev->model;
    const joystick_state_t *state  = &joystick_state[0][dev->slot];
    int                     pos    = 0;
    int                     axis   = 0;
    int                     button = 0;

    memset(rep, 0x00, dev->report_len);

    if (model->report_id)
        hid_pad_put_bits(rep, &pos, model->report_id, 8);

    for (int i = 0; i < model->num_fields; i++) {
        const hid_pad_field_t *field = &model->fields[i];
        int                    bits  = field->bits;
        int                    vbits = hid_pad_value_bits(field);
        int                    half  = 1 << (vbits - 1);

        switch (field->kind) {
            case HID_FIELD_HAT:
                hid_pad_put_bits(rep, &pos, hid_pad_hat(state->pov[0], field->bits), 4);
                break;
            case HID_FIELD_HAT_FROM_1:
                hid_pad_put_bits(rep, &pos, hid_pad_hat_from_1(state->pov[0], field->bits), 4);
                break;
            case HID_FIELD_BUTTONS:
                for (int j = 0; j < field->bits; j++)
                    hid_pad_put_bits(rep, &pos, !!state->button[button++], 1);
                break;
            case HID_FIELD_CONSTANT:
                hid_pad_put_bits(rep, &pos, field->usage, bits);
                break;
            case HID_FIELD_HALF_LOW:
                hid_pad_put_bits(rep, &pos, hid_pad_axis_half(-state->axis[axis - 1], vbits), bits);
                break;
            case HID_FIELD_HALF_HIGH:
                hid_pad_put_bits(rep, &pos, hid_pad_axis_half(state->axis[axis - 1], vbits), bits);
                break;
            case HID_FIELD_SIGNED:
                hid_pad_put_bits(rep, &pos, hid_pad_axis_signed(state->axis[axis++], vbits), bits);
                break;
            case HID_FIELD_DIGITAL:
                hid_pad_put_bits(rep, &pos, hid_pad_axis_digital(state->axis[axis++], 0, half, (half * 2) - 1), bits);
                break;
            case HID_FIELD_DIGITAL_SIGNED:
                hid_pad_put_bits(rep, &pos, hid_pad_axis_digital(state->axis[axis++], -half, 0, half - 1), bits);
                break;
            default:
                hid_pad_put_bits(rep, &pos, hid_pad_axis_unsigned(state->axis[axis++], vbits), bits);
                break;
        }
    }

    return dev->report_len;
}

static int
hid_pad_control(usb_dev_t *usb, const uint8_t *setup, uint8_t *data)
{
    hid_pad_t *dev    = (hid_pad_t *) usb->priv;
    uint16_t   wvalue = setup[2] | (setup[3] << 8);
    uint16_t   windex = setup[4] | (setup[5] << 8);

    /* Every request here is addressed to interface 0, the only one. */
    if (windex != 0)
        return USB_DATA_STALL;

    /* GET_DESCRIPTOR for a HID class descriptor, addressed to the interface
       (HID 1.11 s7.1.1, p. 49 / PDF 59). There is one HID and one Report
       descriptor, so any index but 0 STALLs. The HID descriptor is the copy
       inside the configuration descriptor, at offset 18. */
    if ((setup[0] == 0x81) && (setup[1] == 0x06)) {
        if ((wvalue & 0xff) != 0)
            return USB_DATA_STALL;
        switch (wvalue >> 8) {
            case 0x21:
                memcpy(data, &dev->cfg_desc[18], 9);
                return 9;
            case 0x22:
                memcpy(data, dev->report_desc, dev->report_desc_len);
                return dev->report_desc_len;
            default:
                return USB_DATA_STALL;
        }
    }

    /* GET_PROTOCOL and SET_PROTOCOL are for boot-subclass devices only (HID
       1.11 s7.2.5-7.2.6, p. 54 / PDF 64), so they STALL here. */
    if (setup[0] == 0xa1) {
        switch (setup[1]) {
            case HID_GET_REPORT:
                /* wValue is report type (high) and report ID (low), and the
                   only report is Input, type 1 (HID 1.11 s7.2.1, p. 51 / PDF 61). */
                if (wvalue != (0x0100 | dev->model->report_id))
                    return USB_DATA_STALL;
                return hid_pad_report(dev, data);
            case HID_GET_IDLE:
                /* ID 0 is every report, and there is only the one
                   (HID 1.11 s7.2.3, p. 52 / PDF 62). */
                if (((wvalue & 0xff) != 0) && ((wvalue & 0xff) != dev->model->report_id))
                    return USB_DATA_STALL;
                data[0] = dev->idle.rate;
                return 1;
            default:
                return USB_DATA_STALL;
        }
    }

    if (setup[0] == 0x21) {
        switch (setup[1]) {
            case HID_SET_IDLE:
                /* As for GET_IDLE; the high byte is the duration
                   (HID 1.11 s7.2.4, p. 52-53 / PDF 62-63). */
                if (((wvalue & 0xff) != 0) && ((wvalue & 0xff) != dev->model->report_id))
                    return USB_DATA_STALL;
                hid_idle_set(&dev->idle, wvalue >> 8);
                return 0;
            default:
                /* SET_REPORT included: the pad has no Output or Feature report. */
                return USB_DATA_STALL;
        }
    }

    return USB_DATA_STALL;
}

/* Interrupt IN: a report when the state changed, when none was sent yet in
   this configuration, or when the idle period has run out, otherwise NAK
   (HID 1.11 s7.2.4, p. 53 / PDF 63). */
static int
hid_pad_data_in(usb_dev_t *usb, UNUSED(int ep), uint8_t *buf, UNUSED(int maxlen))
{
    hid_pad_t *dev = (hid_pad_t *) usb->priv;
    uint8_t    rep[HID_PAD_REPORT_MAX];
    int        len = hid_pad_report(dev, rep);

    if (!dev->sent_valid || memcmp(rep, dev->sent, len) || hid_idle_due(&dev->idle)) {
        memcpy(dev->sent, rep, len);
        dev->sent_valid = 1;
        memcpy(buf, rep, len);
        hid_idle_reported(&dev->idle);
        return len;
    }

    return USB_DATA_NAK;
}

static void
hid_pad_configured(usb_dev_t *usb, UNUSED(int config))
{
    hid_pad_t *dev = (hid_pad_t *) usb->priv;

    dev->sent_valid = 0;
}

static void
hid_pad_reset(usb_dev_t *usb)
{
    hid_pad_t *dev = (hid_pad_t *) usb->priv;

    /* The recommended default idle rate for joysticks is infinite, rate 0
       (HID 1.11 s7.2.4, p. 53 / PDF 63). */
    dev->idle.rate    = 0;
    dev->idle.pending = 0;
    dev->sent_valid   = 0;
}

static const usb_dev_ops_t hid_pad_ops = {
    .control    = hid_pad_control,
    .data_in    = hid_pad_data_in,
    .data_out   = NULL,
    .reset      = hid_pad_reset,
    .configured = hid_pad_configured
};

static void *
hid_pad_init(const device_t *info)
{
    hid_pad_t *dev = (hid_pad_t *) calloc(1, sizeof(hid_pad_t));

    dev->model = &hid_pad_models[info->local >> 8];
    dev->slot  = info->local & 0xff;
    hid_pad_build_descs(dev);

    dev->usb.name      = info->name;
    dev->usb.low_speed = dev->model->low_speed;
    dev->usb.dev_desc  = dev->dev_desc;
    dev->usb.cfg_desc  = dev->cfg_desc;
    dev->usb.cfg_len   = HID_PAD_CFG_LEN;
    dev->usb.strings   = dev->strings;
    dev->usb.n_strings = 2;
    dev->usb.ops       = &hid_pad_ops;
    dev->usb.priv      = dev;
    usb_dev_init(&dev->usb);
    hid_pad_reset(&dev->usb);

    usb_dev_add(&dev->usb, info);

    return dev;
}

static void
hid_pad_close(void *priv)
{
    hid_pad_t *dev = (hid_pad_t *) priv;

    usb_dev_remove(&dev->usb);
    free(dev);
}

/* Each model has four devices, one each for the first, second,
   third, and fourth pads, so that additional pads get their own hot-plug slots.
   Only one joystick type is in use at a time, so all models share the four slots. */
#define HID_PAD_DEVICES(var, model, pad_name)                  \
    const device_t var##_device = {                            \
        .name          = pad_name,                             \
        .internal_name = "usb_gamepad",                        \
        .flags         = DEVICE_USB,                           \
        .local         = HID_PAD_LOCAL(model, 0),              \
        .init          = hid_pad_init,                         \
        .close         = hid_pad_close,                        \
        .reset         = NULL,                                 \
        .available     = NULL,                                 \
        .speed_changed = NULL,                                 \
        .force_redraw  = NULL,                                 \
        .config        = NULL                                  \
    };                                                         \
    const device_t var##_2_device = {                          \
        .name          = pad_name " (second pad)",             \
        .internal_name = "usb_gamepad_2",                      \
        .flags         = DEVICE_USB,                           \
        .local         = HID_PAD_LOCAL(model, 1),              \
        .init          = hid_pad_init,                         \
        .close         = hid_pad_close,                        \
        .reset         = NULL,                                 \
        .available     = NULL,                                 \
        .speed_changed = NULL,                                 \
        .force_redraw  = NULL,                                 \
        .config        = NULL                                  \
    };                                                         \
    const device_t var##_3_device = {                          \
        .name          = pad_name " (third pad)",              \
        .internal_name = "usb_gamepad_3",                      \
        .flags         = DEVICE_USB,                           \
        .local         = HID_PAD_LOCAL(model, 2),              \
        .init          = hid_pad_init,                         \
        .close         = hid_pad_close,                        \
        .reset         = NULL,                                 \
        .available     = NULL,                                 \
        .speed_changed = NULL,                                 \
        .force_redraw  = NULL,                                 \
        .config        = NULL                                  \
    };                                                         \
    const device_t var##_4_device = {                          \
        .name          = pad_name " (fourth pad)",             \
        .internal_name = "usb_gamepad_4",                      \
        .flags         = DEVICE_USB,                           \
        .local         = HID_PAD_LOCAL(model, 3),              \
        .init          = hid_pad_init,                         \
        .close         = hid_pad_close,                        \
        .reset         = NULL,                                 \
        .available     = NULL,                                 \
        .speed_changed = NULL,                                 \
        .force_redraw  = NULL,                                 \
        .config        = NULL                                  \
    };

HID_PAD_DEVICES(gamepad_cobra2_usb, HID_PAD_COBRA2, "Creative USB Game Pad II");
HID_PAD_DEVICES(gamepad_usb, HID_PAD_GAMEPAD, "USB Gamepad");
HID_PAD_DEVICES(gamepad_usb_6axis, HID_PAD_6AXIS, "USB Gamepad (6-axis)");
HID_PAD_DEVICES(gamepad_sidewinder_pad, HID_PAD_SIDEWINDER_PAD, "SideWinder Game Pad USB version 1.0");
HID_PAD_DEVICES(gamepad_sidewinder_precision_pro, HID_PAD_SIDEWINDER_PRECISION_PRO, "Microsoft SideWinder Precision Pro (USB)");
HID_PAD_DEVICES(gamepad_sidewinder_freestyle_pro, HID_PAD_SIDEWINDER_FREESTYLE_PRO, "Microsoft SideWinder Freestyle Pro (USB)");
HID_PAD_DEVICES(gamepad_tm_rage3d, HID_PAD_TM_RAGE3D, "ThrustMaster Rage 3D USB Game Pad");
HID_PAD_DEVICES(gamepad_tm_top_gun, HID_PAD_TM_TOP_GUN, "ThrustMaster Top Gun USB Joystick");
HID_PAD_DEVICES(gamepad_tm_top_gun_rev2, HID_PAD_TM_TOP_GUN_REV2, "ThrustMaster Top Gun USB Joystick (rev2)");
HID_PAD_DEVICES(gamepad_nec_pk_gp201, HID_PAD_NEC_PK_GP201, "NEC PK-GP201 PlayStick");
HID_PAD_DEVICES(gamepad_nec_pk_gp301, HID_PAD_NEC_PK_GP301, "NEC PK-GP301 Driving Wheel");
HID_PAD_DEVICES(gamepad_logitech_wingman_extreme, HID_PAD_LOGITECH_WINGMAN_EXTREME, "Logitech USB WingMan Extreme Joystick");
HID_PAD_DEVICES(gamepad_logitech_wingman_extreme_throttle, HID_PAD_LOGITECH_WINGMAN_EXTREME_THROTTLE, "Logitech USB WingMan Extreme Joystick with Throttle");
HID_PAD_DEVICES(gamepad_genius_joystick, HID_PAD_GENIUS_JOYSTICK, "Genius USB Joystick");
HID_PAD_DEVICES(gamepad_genius_gamepad, HID_PAD_GENIUS_GAMEPAD, "Genius USB Game Pad");
HID_PAD_DEVICES(gamepad_guillemot_jet_leader, HID_PAD_GUILLEMOT_JET_LEADER, "Guillemot Jet Leader USB Joystick");
HID_PAD_DEVICES(gamepad_logitech_wingman_formula_yellow, HID_PAD_LOGITECH_WINGMAN_FORMULA_YELLOW, "Logitech WingMan Formula (Yellow)(USB)");
HID_PAD_DEVICES(gamepad_logitech_wingman_extreme_digital_3d, HID_PAD_LOGITECH_WINGMAN_EXTREME_DIGITAL_3D, "Logitech WingMan Extreme Digital 3D (USB)");
HID_PAD_DEVICES(gamepad_logitech_wingman_gamepad_extreme, HID_PAD_LOGITECH_WINGMAN_GAMEPAD_EXTREME, "Logitech WingMan Gamepad Extreme (USB)");
HID_PAD_DEVICES(gamepad_logitech_wingman_gamepad, HID_PAD_LOGITECH_WINGMAN_GAMEPAD, "Logitech WingMan Gamepad (USB)");
HID_PAD_DEVICES(gamepad_usb_2axis_8button, HID_PAD_USB_2AXIS_8BUTTON, "USB gamepad (2-axis, 8-button)");
HID_PAD_DEVICES(gamepad_usb_3axis_8button, HID_PAD_USB_3AXIS_8BUTTON, "USB gamepad (3-axis, 8-button)");
HID_PAD_DEVICES(gamepad_usb_4axis_8button, HID_PAD_USB_4AXIS_8BUTTON, "USB gamepad (4-axis, 8-button)");
HID_PAD_DEVICES(gamepad_usb_joystick_2axis_8button, HID_PAD_USB_JOYSTICK_2AXIS_8BUTTON, "USB joystick (2-axis, 8-button)");
HID_PAD_DEVICES(gamepad_usb_joystick_3axis_8button, HID_PAD_USB_JOYSTICK_3AXIS_8BUTTON, "USB joystick (3-axis, 8-button)");
HID_PAD_DEVICES(gamepad_usb_joystick_4axis_8button, HID_PAD_USB_JOYSTICK_4AXIS_8BUTTON, "USB joystick (4-axis, 8-button)");
