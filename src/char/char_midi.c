/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Serial MIDI character device: a Roland/Yamaha sound module in
 *          its computer-interface mode ("RS-MIDI"), cabled straight to a
 *          COM port. The bytes the guest transmits go to the configured
 *          MIDI output device.
 *
 *          The modules' host switch selects the serial bit rate:
 *          PC-1 is 31250 bps (NEC PC-9800 series, 1.9968 MHz / 4 / 16),
 *          PC-2 is 38400 bps (IBM PC/AT UARTs, 115200 / 3). The UART
 *          paces the bytes at the rate the guest programs; a strict mode
 *          drops what a module on the other switch setting could not
 *          decode.
 *
 * Authors: Cacodemon345
 *
 *          Copyright 2026 Cacodemon345.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/char.h>
#include <86box/log.h>
#include <86box/midi.h>

enum {
    MIDI_SERIAL_RATE_ANY = 0,
    MIDI_SERIAL_RATE_PC1 = 31250,
    MIDI_SERIAL_RATE_PC2 = 38400
};

#ifdef ENABLE_CHAR_MIDI_LOG
int char_midi_do_log = ENABLE_CHAR_MIDI_LOG;

static void
char_midi_log(void *priv, const char *fmt, ...)
{
    va_list ap;

    if (char_midi_do_log) {
        va_start(ap, fmt);
        log_out(priv, fmt, ap);
        va_end(ap);
    }
}
#else
#    define char_midi_log(priv, fmt, ...)
#endif

typedef struct char_midi_t {
    midi_t       stream;
    void        *log;
    char_port_t *port;
    int          rate;    /* required bit rate, 0 = take any */
    uint8_t      in_sync; /* the port's format matches the module's */
    uint8_t      sent;    /* anything reached the MIDI output */
} char_midi_t;

/* A UART receiver tolerates a few percent of bit rate error; the PC-98's
   1.9968 MHz / 64 = 31200 bps is well inside that, 38400 against 31250 is
   not. */
static void
char_midi_port_config(void *priv)
{
    char_midi_t *dev = (char_midi_t *) priv;
    uint32_t     baud;
    int          ok = 1;

    if (dev->rate != MIDI_SERIAL_RATE_ANY) {
        baud = dev->port->com.baud;
        if ((baud < ((uint32_t) dev->rate * 97 / 100)) || (baud > ((uint32_t) dev->rate * 103 / 100)))
            ok = 0;
        else if ((dev->port->com.data_bits != 8) || (dev->port->com.parity & 1))
            ok = 0;
    }

    if (ok != dev->in_sync)
        char_midi_log(dev->log, "%s at %u bps, %u data bits, parity %u\n",
                      ok ? "In sync" : "Out of sync", dev->port->com.baud,
                      dev->port->com.data_bits, dev->port->com.parity);

    dev->in_sync = ok;
}

static size_t
char_midi_write(uint8_t *buf, size_t len, void *priv)
{
    char_midi_t *dev = (char_midi_t *) priv;

    /* A module set to another bit rate sees only framing errors. */
    if (!dev->in_sync)
        return len;

    /* The serial port has already clocked these bytes at its selected rate. */
    for (size_t i = 0; i < len; i++) {
        char_midi_log(dev->log, "%02X\n", buf[i]);
        midi_stream_write(&dev->stream, buf[i]);
    }
    dev->sent = 1;

    return len;
}

static uint32_t
char_midi_status(void *priv)
{
    (void) priv;

    /* The module's interface is always ready to take data. */
    return CHAR_COM_CTS | CHAR_COM_DSR | CHAR_COM_DCD;
}

static void
char_midi_close(void *priv)
{
    char_midi_t *dev = (char_midi_t *) priv;

    /* Unplugging the cable must not leave notes hanging. */
    if (dev->sent) {
        for (uint8_t ch = 0; ch < 16; ch++) {
            midi_stream_write(&dev->stream, 0xb0 | ch);
            midi_stream_write(&dev->stream, 0x7b);
            midi_stream_write(&dev->stream, 0x00);
        }
    }

    char_midi_log(dev->log, "close()\n");
    log_close(dev->log);

    free(dev);
}

static void *
char_midi_init(const device_t *info)
{
    char_midi_t *dev = (char_midi_t *) calloc(1, sizeof(char_midi_t));

    dev->rate    = device_get_config_int("host_mode");
    dev->in_sync = (dev->rate == MIDI_SERIAL_RATE_ANY);

    dev->port = char_attach(0, NULL, char_midi_write, char_midi_status, NULL, char_midi_port_config, dev);
    dev->log  = char_log_open(dev->port, "Serial MIDI");
    char_midi_log(dev->log, "init(%d)\n", dev->rate);

    /* The chip pushes its format when it attaches; take what is there now. */
    if (dev->port->com.baud != 0)
        char_midi_port_config(dev);

    return dev;
}

// clang-format off
static const device_config_t char_midi_config[] = {
    {
        .name           = "host_mode",
        .description    = "Computer interface",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = MIDI_SERIAL_RATE_ANY,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Any bit rate",                     .value = MIDI_SERIAL_RATE_ANY },
            { .description = "PC-1 (31250 bps, NEC PC-9800)",    .value = MIDI_SERIAL_RATE_PC1 },
            { .description = "PC-2 (38400 bps, IBM PC/AT)",      .value = MIDI_SERIAL_RATE_PC2 },
            { NULL                                                                             }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t char_midi_com_device = {
    .name          = "RS-MIDI Sound Module (COM)",
    .internal_name = "rs_midi",
    .flags         = DEVICE_COM | DEVICE_HOTPLUG,
    .local         = 0,
    .init          = char_midi_init,
    .close         = char_midi_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = char_midi_config
};
