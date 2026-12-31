/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of PS/2 series Mouse devices.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2023-2025 Miran Grca.
 */
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/keyboard.h>
#include <86box/mouse.h>
#include <86box/plat.h>
#include <86box/plat_unused.h>

enum {
    MODE_STREAM,
    MODE_REMOTE,
    MODE_ECHO
};

enum {
    NEGOTIATION_IDLE,
    NEGOTIATION_200,
    NEGOTIATION_200_100,
    NEGOTIATION_200_200,
    NEGOTIATION_200_80
};

/* The self-test after a reset command, in device polls of 100 us: 300 ms, the
   short end of what real mice take between the FAh and the AAh. */
#define BAT_POLLS      3000

#define MODE_MASK              1

#define FLAG_3BTN         0x1000  /* Standard three-button mouse */
#define FLAG_HWHL          0x800  /* Report horizontal wheel movements. */
#define FLAG_EXPLORER_HWHL 0x400  /* Has tilt-wheel/horizontal scroll wheel */
#define FLAG_EXPLORER      0x200  /* Has 5 buttons */
#define FLAG_5BTN          0x100  /* using Intellimouse Optical mode */
#define FLAG_INTELLI        0x80  /* device is IntelliMouse */
#define FLAG_INTMODE        0x40  /* using Intellimouse mode */
#define FLAG_ENABLED        0x20  /* dev is enabled for use */
#define FLAG_SCALED         0x10  /* enable delta scaling */
#define FLAG_CTRLDAT        0x08  /* ctrl or data mode */

#define FIFO_SIZE      16

/* IBM TrackPoint extended commands, reached through the E2h prefix. The
   BIOS of the ThinkPad 380D uses E2h 7Fh (power-on reset) [B]; the other
   sub-commands and the RAM map follow the documented TrackPoint protocol as
   implemented by the Linux psmouse driver [I]. */
#define TP_PREFIX          0xe2
#define TP_READ_ID         0xe1
#define TP_SUB_READ_RAM    0x80
#define TP_SUB_WRITE_RAM   0x81
#define TP_SUB_TOGGLE      0x47
#define TP_SUB_RECALIBRATE 0x51
#define TP_SUB_POR         0x7f
#define TP_SUB_SMM_ACK     0x41 /* sent by the 380D's SMM on suspend; it only waits for the ack [B] */
/* Soft transparent mode, set and cancel: bytes pass to the external device
   behind the stick. OS/2 Warp 4.52's MOUSE.SYS sets it when the firmware ID is
   below 0Ah. With that port empty, every byte sent in the mode, E2h B9h
   included, is answered FEh, and commands answer again afterwards [M: 380D]. */
#define TP_SUB_SOFT_TRANS  0x4e
#define TP_SUB_SOFT_CANCEL 0xb9

enum {
    TP_STAGE_IDLE,
    TP_STAGE_SUBCMD,
    TP_STAGE_READ_ADDR,
    TP_STAGE_WRITE_ADDR,
    TP_STAGE_WRITE_DATA,
    TP_STAGE_TOGGLE_ADDR,
    TP_STAGE_TOGGLE_MASK
};

typedef struct tp_t {
    uint8_t stage;
    uint8_t addr;
    uint8_t soft_trans;
    uint8_t trans_prefix; /* E2h was the last byte passed through. */
    uint8_t ram[256];
} tp_t;

static tp_t tp;

/* A machine with a TrackPoint soldered onto the AUX channel (the ThinkPad 380D)
   registers it here. The pointing stick and the external mouse port share the
   one channel [M: private/380d-caps/tpmouse-setup2.txt]. While the machine
   has the stick connected, whichever PS/2 mouse the user selected answers the
   TrackPoint E1h/E2h commands. With it disconnected (the BIOS's saved
   ThinkPad Features setting) the channel is a plain mouse [M: setups 3 and 4]. */
static int tp_hw        = 0;
static int tp_connected = 1;

void
mouse_ps2_trackpoint_wire(int present, int connected)
{
    tp_hw        = present;
    tp_connected = connected;
}

/* Does this device answer the TrackPoint commands right now? */
static int
tp_active(const atkbc_dev_t *dev)
{
    if (tp_hw)
        return tp_connected;

    return !!(dev->type & MOUSE_TYPE_TRACKPOINT);
}

int mouse_scan = 0;

#ifdef ENABLE_MOUSE_PS2_LOG
int mouse_ps2_do_log = ENABLE_MOUSE_PS2_LOG;

static void
mouse_ps2_log(const char *fmt, ...)
{
    va_list ap;

    if (mouse_ps2_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define mouse_ps2_log(fmt, ...)
#endif

static void
mouse_ps2_tp_reset(void)
{
    memset(&tp, 0x00, sizeof(tp));
    /* Power-on defaults of the documented tunables [I]. */
    tp.ram[0x4a] = 0x00; /* sensitivity [M: 380D] */
    tp.ram[0x4d] = 0x00; /* inertia [M: 380D] */
    tp.ram[0x57] = 0x0a; /* press-to-select reach */
    tp.ram[0x58] = 0xff; /* drag hysteresis */
    tp.ram[0x59] = 0x14; /* minimum drag */
    tp.ram[0x5a] = 0xff; /* up threshold */
    tp.ram[0x5c] = 0x08; /* press-to-select threshold */
    tp.ram[0x5d] = 0x05; /* Jenks curvature */
    tp.ram[0x5e] = 0x26; /* press-to-select time */
    tp.ram[0x5f] = 0x05; /* drift time */
    tp.ram[0x60] = 0x61; /* speed */
}

void
mouse_clear_data(void *priv)
{
    atkbc_dev_t *dev = (atkbc_dev_t *) priv;

    dev->flags &= ~FLAG_CTRLDAT;
}

static void
ps2_report_coordinates(atkbc_dev_t *dev, int main)
{
    uint8_t buff[3] = { 0x08, 0x00, 0x00 };
    int delta_x;
    int delta_y;
    int b = mouse_get_buttons_ex();
    int delta_z;
    int delta_w;

    /* The overflow bits (7 and 6 of the first byte) say that the counters lost
       movement. Here nothing is lost: what a report can't carry goes out with
       the next ones, so they stay clear. Windows 2000 drops all of a movement
       bigger than one report when they are set. */
    mouse_subtract_coords(&delta_x, &delta_y, NULL, NULL, -256, 255, 1, 0);

    if (dev->flags & FLAG_5BTN)
        mouse_subtract_z(&delta_z, -32, 31, 1);
    else
        mouse_subtract_z(&delta_z, -8, 7, 1);
    mouse_subtract_w(&delta_w, -1, 1, 0);

    buff[0] |= ((delta_y & 0x0100) >> 3) | ((delta_x & 0x0100) >> 4) |
              (b & ((dev->flags & (FLAG_3BTN | FLAG_INTMODE)) ? 0x07 : 0x03));
    buff[1] = (delta_x & 0x00ff);
    buff[2] = (delta_y & 0x00ff);

    kbc_at_dev_queue_add(dev, buff[0], main);
    kbc_at_dev_queue_add(dev, buff[1], main);
    kbc_at_dev_queue_add(dev, buff[2], main);
    if (dev->flags & FLAG_INTMODE) {
        delta_z &= (dev->flags & FLAG_HWHL) ? 0x3f : 0x0f;

        if (dev->flags & FLAG_5BTN) {
            if ((dev->flags & FLAG_HWHL) && (delta_z || delta_w))
            {
                if (delta_w) {
                    delta_z = delta_w;
                    delta_z &= 0x3f;
                    delta_z |= 0x40;
                } else {
                    delta_z &= 0x3f;
                    delta_z |= 0x80;
                }
            }
            else if (b & 8)
                delta_z |= 0x10;
            if (b & 16)
                delta_z |= 0x20;
        } else {
            /* The wheel coordinate is sign-extended. */
            if (delta_z & 0x08)
                delta_z |= 0xf0;
        }
        kbc_at_dev_queue_add(dev, delta_z, main);
    }
}

static void
ps2_set_defaults(atkbc_dev_t *dev)
{
    dev->mode = MODE_STREAM;
    dev->mouse_negotiation = NEGOTIATION_IDLE;
    dev->rate = 100;
    mouse_set_sample_rate(100.0);
    dev->resolution = 2;
    dev->flags &= (FLAG_3BTN | FLAG_HWHL | FLAG_EXPLORER_HWHL | FLAG_EXPLORER |
                   FLAG_5BTN | FLAG_INTELLI | FLAG_INTMODE | FLAG_CTRLDAT);
    mouse_scan = 0;
}

static void
ps2_bat(void *priv)
{
    atkbc_dev_t *dev = (atkbc_dev_t *) priv;

    ps2_set_defaults(dev);
    dev->flags &= ~(FLAG_INTMODE | FLAG_5BTN | FLAG_HWHL);

    kbc_at_dev_queue_add(dev, 0xaa, 0);
    kbc_at_dev_queue_add(dev, 0x00, 0);
}

static void
ps2_negotiate(atkbc_dev_t *dev, uint8_t rate)
{
    uint8_t state = dev->mouse_negotiation;

    /* A mismatching sample rate terminates the protocol negotiation
       sequence without starting a new one. */
    dev->mouse_negotiation = NEGOTIATION_IDLE;

    switch (state) {
        case NEGOTIATION_IDLE:
            if (rate == 200)
                dev->mouse_negotiation = NEGOTIATION_200;
            break;

        case NEGOTIATION_200:
            if (rate == 100)
                dev->mouse_negotiation = NEGOTIATION_200_100;
            else if ((rate == 200) && (dev->flags & FLAG_EXPLORER) && (dev->flags & FLAG_INTMODE))
                dev->mouse_negotiation = NEGOTIATION_200_200;
            else if ((rate == 80) && (dev->flags & FLAG_EXPLORER_HWHL) && (dev->flags & FLAG_5BTN))
                dev->mouse_negotiation = NEGOTIATION_200_80;
            break;

        case NEGOTIATION_200_100:
            if (rate == 80)
                dev->flags |= FLAG_INTMODE;
            break;

        case NEGOTIATION_200_200:
            if (rate == 80)
                dev->flags |= FLAG_5BTN;
            break;

        case NEGOTIATION_200_80:
            if (rate == 40)
                dev->flags |= FLAG_HWHL;
            break;
    }
}

static void
ps2_write(void *priv)
{
    atkbc_dev_t *dev = (atkbc_dev_t *) priv;
    int b;
    uint8_t  temp;
    uint8_t  val;

    if (dev->port == NULL)
        return;

    val = dev->port->dat;

    dev->port->out_new = -1;
    kbc_at_dev_queue_reset(dev, 1);

    dev->state = DEV_STATE_MAIN_OUT;

    if ((dev->mode & MODE_ECHO) && (val != 0xec) && (val != 0xff)) {
        kbc_at_dev_queue_add(dev, val, 0);
        mouse_clear_coords();
        return;
    }

    /* Reset is not passed through here, so it stays a way out [I]. */
    if (tp.soft_trans && (val != 0xff)) {
        if (tp.trans_prefix && (val == TP_SUB_SOFT_CANCEL))
            tp.soft_trans = 0;
        tp.trans_prefix = (val == TP_PREFIX);
        kbc_at_dev_queue_add(dev, 0xfe, 0);
        return;
    }

    if (dev->flags & FLAG_CTRLDAT) {
        dev->flags &= ~FLAG_CTRLDAT;

        switch (dev->command) {
            case 0xe8: /* set mouse resolution */
                mouse_ps2_log("%s: Set mouse resolution [%02X]\n", dev->name, val);
                if (val > 3) {
                    kbc_at_dev_queue_add(dev, 0xfc, 0);
                    break;
                }
                dev->resolution = val;
                kbc_at_dev_queue_add(dev, 0xfa, 0);
                break;

            case TP_PREFIX: /* TrackPoint extended command, following bytes */
                switch (tp.stage) {
                    case TP_STAGE_SUBCMD:
                        switch (val) {
                            case TP_SUB_POR:
                                mouse_ps2_log("%s: TrackPoint power-on reset\n", dev->name);
                                mouse_ps2_tp_reset();
                                kbc_at_dev_queue_add(dev, 0xfa, 0);
                                kbc_at_dev_queue_add(dev, 0xaa, 0);
                                kbc_at_dev_queue_add(dev, 0x00, 0);
                                break;

                            case TP_SUB_READ_RAM:
                                tp.stage = TP_STAGE_READ_ADDR;
                                dev->flags |= FLAG_CTRLDAT;
                                dev->state = DEV_STATE_MAIN_WANT_IN;
                                kbc_at_dev_queue_add(dev, 0xfa, 0);
                                break;

                            case TP_SUB_WRITE_RAM:
                                tp.stage = TP_STAGE_WRITE_ADDR;
                                dev->flags |= FLAG_CTRLDAT;
                                dev->state = DEV_STATE_MAIN_WANT_IN;
                                kbc_at_dev_queue_add(dev, 0xfa, 0);
                                break;

                            case TP_SUB_TOGGLE:
                                tp.stage = TP_STAGE_TOGGLE_ADDR;
                                dev->flags |= FLAG_CTRLDAT;
                                dev->state = DEV_STATE_MAIN_WANT_IN;
                                kbc_at_dev_queue_add(dev, 0xfa, 0);
                                break;

                            case TP_SUB_SOFT_TRANS:
                            case TP_SUB_SOFT_CANCEL:
                                tp.soft_trans   = (val == TP_SUB_SOFT_TRANS);
                                tp.trans_prefix = 0;
                                kbc_at_dev_queue_add(dev, 0xfa, 0);
                                break;

                            case TP_SUB_SMM_ACK:
                                kbc_at_dev_queue_add(dev, 0xfa, 0);
                                break;

                            case TP_SUB_RECALIBRATE:
                                mouse_ps2_log("%s: TrackPoint recalibrate\n", dev->name);
                                kbc_at_dev_queue_add(dev, 0xfa, 0);
                                break;

                            default:
                                mouse_ps2_log("%s: Unsupported TrackPoint extended command E2 %02X\n",
                                              dev->name, val);
                                kbc_at_dev_queue_add(dev, 0xfe, 0);
                                break;
                        }
                        if (!(dev->flags & FLAG_CTRLDAT))
                            tp.stage = TP_STAGE_IDLE;
                        break;

                    case TP_STAGE_READ_ADDR:
                        mouse_ps2_log("%s: TrackPoint read RAM [%02X] = %02X\n", dev->name, val, tp.ram[val]);
                        kbc_at_dev_queue_add(dev, 0xfa, 0);
                        kbc_at_dev_queue_add(dev, tp.ram[val], 0);
                        tp.stage = TP_STAGE_IDLE;
                        break;

                    case TP_STAGE_WRITE_ADDR:
                        tp.addr  = val;
                        tp.stage = TP_STAGE_WRITE_DATA;
                        dev->flags |= FLAG_CTRLDAT;
                        dev->state = DEV_STATE_MAIN_WANT_IN;
                        kbc_at_dev_queue_add(dev, 0xfa, 0);
                        break;

                    case TP_STAGE_WRITE_DATA:
                        mouse_ps2_log("%s: TrackPoint write RAM [%02X] = %02X\n", dev->name, tp.addr, val);
                        tp.ram[tp.addr] = val;
                        kbc_at_dev_queue_add(dev, 0xfa, 0);
                        tp.stage = TP_STAGE_IDLE;
                        break;

                    case TP_STAGE_TOGGLE_ADDR:
                        tp.addr  = val;
                        tp.stage = TP_STAGE_TOGGLE_MASK;
                        dev->flags |= FLAG_CTRLDAT;
                        dev->state = DEV_STATE_MAIN_WANT_IN;
                        kbc_at_dev_queue_add(dev, 0xfa, 0);
                        break;

                    case TP_STAGE_TOGGLE_MASK:
                        mouse_ps2_log("%s: TrackPoint toggle RAM [%02X] ^= %02X\n", dev->name, tp.addr, val);
                        tp.ram[tp.addr] ^= val;
                        kbc_at_dev_queue_add(dev, 0xfa, 0);
                        tp.stage = TP_STAGE_IDLE;
                        break;

                    default:
                        kbc_at_dev_queue_add(dev, 0xfc, 0);
                        tp.stage = TP_STAGE_IDLE;
                        break;
                }
                break;

            case 0xf3: /* set sample rate */
                mouse_ps2_log("%s: Set sample rate [%02X]\n", dev->name, val);
                if ((val != 10) && (val != 20) && (val != 40) && (val != 60) &&
                    (val != 80) && (val != 100) && (val != 200)) {
                    kbc_at_dev_queue_add(dev, 0xfc, 0);
                    break;
                }
                dev->rate = val;
                mouse_set_sample_rate((double) val);
                if (dev->flags & FLAG_INTELLI)
                    ps2_negotiate(dev, val);
                kbc_at_dev_queue_add(dev, 0xfa, 0); /* Command response */
                break;

            default:
                kbc_at_dev_queue_add(dev, 0xfc, 0);
        }
    } else {
        dev->command = val;

        /* All commands except Set Sample Rate terminate incomplete
           protocol negotiation. */
        if (dev->command != 0xf3)
            dev->mouse_negotiation = NEGOTIATION_IDLE;

        switch (dev->command) {
            case TP_PREFIX: /* TrackPoint extended command prefix */
                if (!tp_active(dev)) {
                    mouse_ps2_log("%s: Bad command: %02X\n", dev->name, val);
                    kbc_at_dev_queue_add(dev, 0xfe, 0);
                    break;
                }
                mouse_ps2_log("%s: TrackPoint extended command\n", dev->name);
                tp.stage = TP_STAGE_SUBCMD;
                dev->flags |= FLAG_CTRLDAT;
                dev->state = DEV_STATE_MAIN_WANT_IN;
                kbc_at_dev_queue_add(dev, 0xfa, 0);
                break;

            case TP_READ_ID: /* TrackPoint read ID: ident byte, firmware ID */
                if (!tp_active(dev)) {
                    mouse_ps2_log("%s: Bad command: %02X\n", dev->name, val);
                    kbc_at_dev_queue_add(dev, 0xfe, 0);
                    break;
                }
                mouse_ps2_log("%s: TrackPoint read ID\n", dev->name);
                kbc_at_dev_queue_add(dev, 0xfa, 0);
                kbc_at_dev_queue_add(dev, 0x01, 0);
                kbc_at_dev_queue_add(dev, 0x06, 0); /* [M: 380D] */
                break;

            case 0xe6: /* set scaling to 1:1 */
                mouse_ps2_log("%s: Set scaling to 1:1\n", dev->name);
                dev->flags &= ~FLAG_SCALED;
                kbc_at_dev_queue_add(dev, 0xfa, 0);
                break;

            case 0xe7: /* set scaling to 2:1 */
                mouse_ps2_log("%s: Set scaling to 2:1\n", dev->name);
                dev->flags |= FLAG_SCALED;
                kbc_at_dev_queue_add(dev, 0xfa, 0);
                break;

            case 0xe8: /* set mouse resolution */
                mouse_ps2_log("%s: Set mouse resolution\n", dev->name);
                dev->flags |= FLAG_CTRLDAT;
                kbc_at_dev_queue_add(dev, 0xfa, 0);
                dev->state = DEV_STATE_MAIN_WANT_IN;
                break;

            case 0xe9: /* status request */
                mouse_ps2_log("%s: Status request\n", dev->name);
                b = mouse_get_buttons_ex();
                kbc_at_dev_queue_add(dev, 0xfa, 0);
                temp = (dev->flags & FLAG_SCALED);
                if ((dev->mode & MODE_MASK) == MODE_REMOTE)
                    temp |= 0x40;
                if (mouse_scan)
                    temp |= FLAG_ENABLED;
                if (b & 1)
                    temp |= 4;
                if (b & 2)
                    temp |= 1;
                if ((b & 4) && (dev->flags & (FLAG_3BTN | FLAG_INTMODE)))
                    temp |= 2;
                kbc_at_dev_queue_add(dev, temp, 0);
                kbc_at_dev_queue_add(dev, dev->resolution, 0);
                kbc_at_dev_queue_add(dev, dev->rate, 0);
                break;

            case 0xea: /* set stream */
                mouse_ps2_log("%s: Set stream\n", dev->name);
                dev->flags &= ~FLAG_CTRLDAT;
                dev->mode = (dev->mode & ~MODE_MASK) | MODE_STREAM;
                kbc_at_dev_queue_add(dev, 0xfa, 0); /* ACK for command byte */
                break;

            case 0xeb: /* Get mouse data */
                mouse_ps2_log("%s: Get mouse data\n", dev->name);
                kbc_at_dev_queue_add(dev, 0xfa, 0);

                ps2_report_coordinates(dev, 0);
                break;

            case 0xec: /* clear echo */
                mouse_ps2_log("%s: Clear echo\n", dev->name);
                dev->mode &= ~MODE_ECHO;
                /* The Microsoft IntelliMouse 1.1A disables data reporting
                   even when this command is issued outside echo mode. */
                mouse_scan = 0;
                kbc_at_dev_queue_add(dev, 0xfa, 0); /* ACK for command byte */
                break;

            case 0xee: /* set echo */
                mouse_ps2_log("%s: Set echo\n", dev->name);
                dev->mode |= MODE_ECHO;
                mouse_scan = 0;
                kbc_at_dev_queue_add(dev, 0xfa, 0); /* ACK for command byte */
                break;

            case 0xf0: /* set remote */
                mouse_ps2_log("%s: Set remote\n", dev->name);
                dev->flags &= ~FLAG_CTRLDAT;
                dev->mode = (dev->mode & ~MODE_MASK) | MODE_REMOTE;
                kbc_at_dev_queue_add(dev, 0xfa, 0); /* ACK for command byte */
                break;

            case 0xf2: /* read ID */
                mouse_ps2_log("%s: Read ID\n", dev->name);
                kbc_at_dev_queue_add(dev, 0xfa, 0);
                if (dev->flags & FLAG_INTMODE)
                    kbc_at_dev_queue_add(dev, (dev->flags & FLAG_5BTN) ? 0x04 : 0x03, 0);
                else
                    kbc_at_dev_queue_add(dev, 0x00, 0);
                break;

            case 0xf3: /* set sample rate */
                mouse_ps2_log("%s: Set sample rate\n", dev->name);
                dev->flags |= FLAG_CTRLDAT;
                kbc_at_dev_queue_add(dev, 0xfa, 0); /* ACK for command byte */
                dev->state = DEV_STATE_MAIN_WANT_IN;
                break;

            case 0xf4: /* enable */
                mouse_ps2_log("%s: Enable\n", dev->name);
                mouse_scan = 1;
                kbc_at_dev_queue_add(dev, 0xfa, 0);
                break;

            case 0xf5: /* disable */
                mouse_ps2_log("%s: Disable\n", dev->name);
                mouse_scan = 0;
                kbc_at_dev_queue_add(dev, 0xfa, 0);
                break;

            case 0xf6: /* set defaults */
                mouse_ps2_log("%s: Set defaults\n", dev->name);
                ps2_set_defaults(dev);
                kbc_at_dev_queue_add(dev, 0xfa, 0);
                break;

            case 0xff: /* reset */
                mouse_ps2_log("%s: Reset\n", dev->name);
                tp.soft_trans = 0;
                kbc_at_dev_reset(dev, 1);
                break;

            default:
                mouse_ps2_log("%s: Bad command: %02X\n", dev->name, val);
                kbc_at_dev_queue_add(dev, 0xfe, 0);
        }
    }

    mouse_clear_coords();
}

static int
ps2_poll(void *priv)
{
    atkbc_dev_t *dev = (atkbc_dev_t *) priv;
    int packet_size = (dev->flags & FLAG_INTMODE) ? 4 : 3;

    int cond = !kbc_at_dev_in_reset(dev) && (mouse_capture || mouse_automation || (video_fullscreen && !fullscreen_ui_visible)) && mouse_scan &&
                ((dev->mode & MODE_MASK) == MODE_STREAM) && mouse_state_changed() &&
                /* A selected TrackPoint that the BIOS has disconnected sends nothing. */
                !((dev->type & MOUSE_TYPE_TRACKPOINT) && tp_hw && !tp_connected) &&
                (kbc_at_dev_queue_pos(dev, 1) < (FIFO_SIZE - packet_size));

    if (cond)
        ps2_report_coordinates(dev, 1);

    return !cond;
}

/*
 * Initialize the device for use by the user.
 *
 * We also get called from the various machines.
 */
void *
mouse_ps2_init(const device_t *info)
{
    atkbc_dev_t *dev = kbc_at_dev_init(DEV_AUX);
    int      i;

    if (info->local & MOUSE_TYPE_QPORT)
        device_context(&mouse_upc_standalone_device);

    dev->name = info->name;
    dev->type = info->local;

    dev->mode = MODE_STREAM;
    if ((info->local & MOUSE_TYPE_TRACKPOINT) || tp_hw)
        mouse_ps2_tp_reset();
    i         = device_get_config_int("buttons");
    if (i == 3)
        dev->flags |= FLAG_3BTN;
    if (i > 3)
        dev->flags |= FLAG_INTELLI;
    if (i > 4)
        dev->flags |= FLAG_EXPLORER;
    if (i > 5)
        dev->flags |= FLAG_EXPLORER_HWHL;

    mouse_ps2_log("%s: buttons=%d\n", dev->name, i);

    /* Tell them how many buttons we have. */
    mouse_set_buttons(i);

    dev->process_cmd = ps2_write;
    dev->execute_bat = ps2_bat;
    dev->bat_polls   = BAT_POLLS;

    dev->scan        = &mouse_scan;
    dev->stream_while_waiting = 1;

    dev->fifo_mask   = FIFO_SIZE - 1;

    if (dev->port != NULL)
        kbc_at_dev_reset(dev, 0);

    mouse_set_poll(ps2_poll, dev);

    if (info->local & MOUSE_TYPE_QPORT)
        device_context_restore();

    /* Return our private data to the I/O layer. */
    return dev;
}

static void
ps2_close(void *priv)
{
    atkbc_dev_t *dev = (atkbc_dev_t *) priv;

    kbc_at_dev_close(dev);
}

static const device_config_t ps2_config[] = {
  // clang-format off
    {
        .name           = "buttons",
        .description    = "Buttons",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Two",             .value = 2 },
            { .description = "Three",           .value = 3 },
            { .description = "Wheel",           .value = 4 },
            { .description = "Five + Wheel",    .value = 5 },
            { .description = "Five + 2 Wheels", .value = 6 },
            { .description = ""                              }
        },
        .bios           = { { 0 } }
    },
    {
        .name = "", .description = "", .type = CONFIG_END
    }
  // clang-format on
};

const device_t mouse_ps2_device = {
    .name          = "PS/2 Mouse",
    .internal_name = "ps2",
    .flags         = DEVICE_PS2_KBC,
    .local         = MOUSE_TYPE_PS2,
    .init          = mouse_ps2_init,
    .close         = ps2_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = ps2_config
};

static const device_config_t trackpoint_config[] = {
    // clang-format off
    {
        .name           = "buttons",
        .description    = "Buttons",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 3,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Two",   .value = 2 },
            { .description = "Three", .value = 3 },
            { .description = ""                    }
        },
        .bios           = { { 0 } }
    },
    {
        .name = "", .description = "", .type = CONFIG_END
    }
    // clang-format on
};

const device_t mouse_trackpoint_device = {
    .name          = "IBM TrackPoint (PS/2)",
    .internal_name = "trackpoint",
    .flags         = DEVICE_PS2_KBC,
    .local         = MOUSE_TYPE_PS2 | MOUSE_TYPE_TRACKPOINT,
    .init          = mouse_ps2_init,
    .close         = ps2_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = trackpoint_config
};
