/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the Dayna DaynaPORT SCSI/Link, an Ethernet
 *          adapter that sits on the SCSI bus as a processor device.
 *
 *          The commands follow the DaynaPORT emulation of the BlueSCSI v2
 *          firmware, lib/SCSI2SD/src/firmware/network.c in
 *          https://github.com/BlueSCSI/BlueSCSI-v2
 *
 * Authors: Inboard Project
 *
 *          Copyright 2026 Inboard Project.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/random.h>
#include <86box/hdc_ide.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/thread.h>
#include <86box/network.h>
#include <86box/plat_unused.h>

#define DP_QUEUE      20      /* one slot is kept free: 19 frames */
#define DP_SLOT       1520    /* frame + FCS */
#define DP_BUF        65536
#define DP_MAX_RECORD 1530    /* 6-byte header + the largest frame + slack */

typedef struct dayna_t {
    scsi_common_t  sc;        /* first: the SCSI layer casts us to scsi_common_t */
    scsi_device_t *sd;
    netcard_t     *card;
    uint8_t        mac[6];
    uint8_t        enabled;
    uint8_t        bus;
    uint8_t        id;
    uint8_t        out_cmd;   /* opcode whose DATA OUT is pending */
    uint8_t        out_flags;
    int            rd;
    int            wr;
    uint16_t       len[DP_QUEUE];
    uint8_t        q[DP_QUEUE][DP_SLOT];
} dayna_t;

static uint32_t
dayna_crc32(const uint8_t *p, int n)
{
    uint32_t crc = 0xffffffff;

    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xedb88320 & -(crc & 1));
    }
    return ~crc;
}

/* Frames from the host network. A full queue drops the new frame. Returning 1
   tells the network layer that the frame is taken. */
static int
dayna_rx(void *priv, uint8_t *buf, int len)
{
    dayna_t *dev  = (dayna_t *) priv;
    int      next = (dev->wr + 1) % DP_QUEUE;
    uint8_t *slot;
    uint32_t crc;

    if (!dev->enabled || (next == dev->rd) || (len <= 0) || (len > (DP_SLOT - 4)))
        return 1;

    slot = dev->q[dev->wr];
    memcpy(slot, buf, len);
    if (len < 60) {
        memset(slot + len, 0, 60 - len);
        len = 60;
    }
    crc         = dayna_crc32(slot, len);
    slot[len]   = crc & 0xff;
    slot[len + 1] = (crc >> 8) & 0xff;
    slot[len + 2] = (crc >> 16) & 0xff;
    slot[len + 3] = (crc >> 24) & 0xff;
    dev->len[dev->wr] = len + 4;
    dev->wr           = next;
    return 1;
}

static void
dayna_set_phase(dayna_t *dev, uint8_t phase, int32_t length)
{
    dev->sd->phase         = phase;
    dev->sd->buffer_length = length;
    dev->sc.callback       = 0.0;
}

static void
dayna_good(dayna_t *dev)
{
    dev->sc.tf->status = READY_STAT;
    dev->sc.tf->error  = 0;
}

static void
dayna_check(dayna_t *dev, uint8_t key, uint8_t asc)
{
    memset(dev->sc.sense, 0, 18);
    dev->sc.sense[0]   = 0x70;
    dev->sc.sense[2]   = key;
    dev->sc.sense[7]   = 10;
    dev->sc.sense[12]  = asc;
    dev->sc.tf->status = READY_STAT | ERR_STAT;
    dev->sc.tf->error  = (key << 4);
    dayna_set_phase(dev, SCSI_PHASE_STATUS, 0);
}

/* READ(6): a 6-byte header (length including the FCS, three zeros, 0x10 if
   another record follows in this transfer), then the frame. An empty queue
   gives a header of zeros. Bit 6 of CDB[5] allows several records. */
static int32_t
dayna_read(dayna_t *dev, const uint8_t *cdb)
{
    uint8_t *b     = dev->sc.temp_buffer;
    uint32_t size  = (cdb[3] << 8) | cdb[4];
    uint32_t total = 0;
    uint8_t *last  = NULL;

    if (dev->rd == dev->wr) {
        memset(b, 0, 6);
        return 6;
    }

    while (dev->rd != dev->wr) {
        uint16_t len = dev->len[dev->rd];

        if (total && (((total + DP_MAX_RECORD) > size) || (total >= (2 * DP_MAX_RECORD))))
            break;

        if (last)
            last[5] = 0x10;
        last    = b + total;
        last[0] = len >> 8;
        last[1] = len & 0xff;
        last[2] = last[3] = last[4] = last[5] = 0;
        memcpy(last + 6, dev->q[dev->rd], len);
        total += 6 + len;
        dev->rd = (dev->rd + 1) % DP_QUEUE;

        if (!(cdb[5] & 0x40))
            break;
    }
    return total;
}

/* WRITE(6): CDB[5] 0 is one raw frame of the CDB length; otherwise records of
   LL LL 00 00 <frame>, ended by a zero length or the end of the data. */
static void
dayna_write(dayna_t *dev, int32_t n)
{
    uint8_t *b = dev->sc.temp_buffer;

    if (!dev->out_flags) {
        if (n > 0)
            network_tx(dev->card, b, (n > 1514) ? 1514 : n);
        return;
    }
    for (int32_t pos = 0; pos + 4 <= n;) {
        int len = (b[pos] << 8) | b[pos + 1];
        if (!len)
            break;
        if (len > 1520)
            len = 1520;
        pos += 4;
        if (pos + len > n)
            len = n - pos;
        if (len > 0)
            network_tx(dev->card, b + pos, (len > 1514) ? 1514 : len);
        pos += len;
    }
}

static void
dayna_command(scsi_common_t *sc, const uint8_t *cdb)
{
    dayna_t *dev = (dayna_t *) sc;
    uint8_t *b   = sc->temp_buffer;
    uint8_t  lun = (sc->cur_lun == SCSI_LUN_USE_CDB) ? (cdb[1] >> 5) : sc->cur_lun;
    int32_t  n;

    memcpy(sc->current_cdb, cdb, 12);
    dayna_good(dev);

    if (lun && (cdb[0] != 0x12) && (cdb[0] != 0x03)) {
        dayna_check(dev, SENSE_ILLEGAL_REQUEST, ASC_INV_LUN);
        return;
    }

    switch (cdb[0]) {
        case 0x03: /* REQUEST SENSE */
            n = cdb[4] ? cdb[4] : 4;
            if (n > 18)
                n = 18;
            if (!sc->sense[0])
                sc->sense[0] = 0x70, sc->sense[7] = 10;
            memcpy(b, sc->sense, n);
            memset(sc->sense, 0, 18);
            dayna_set_phase(dev, SCSI_PHASE_DATA_IN, n);
            return;

        case 0x12: /* INQUIRY */
            if ((cdb[1] & 1) || cdb[2]) {
                dayna_check(dev, SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET);
                return;
            }
            memset(b, 0, 36);
            b[0] = lun ? 0x7f : 0x03;
            b[2] = 0x01;
            b[3] = 0x02;
            b[4] = 0x1f;
            b[7] = 0x18;
            memcpy(b + 8, "Dayna   SCSI/Link       2.0f", 28);
            n = cdb[4] ? cdb[4] : 36;
            if (n > 36)
                n = 36;
            dayna_set_phase(dev, SCSI_PHASE_DATA_IN, n);
            return;

        case 0x08: /* READ(6) */
            if (((cdb[3] << 8) | cdb[4]) == 1) {
                dayna_check(dev, SENSE_ILLEGAL_REQUEST, 0);
                return;
            }
            n = dayna_read(dev, cdb);
            dayna_set_phase(dev, SCSI_PHASE_DATA_IN, n);
            return;

        case 0x09: /* MAC and three zero counters */
            memset(b, 0, 18);
            memcpy(b, dev->mac, 6);
            dayna_set_phase(dev, SCSI_PHASE_DATA_IN, 18);
            return;

        case 0x0a: /* WRITE(6) */
            n = (cdb[3] << 8) | cdb[4];
            if (n > DP_BUF)
                n = DP_BUF;
            dev->out_cmd   = 0x0a;
            dev->out_flags = cdb[5];
            dayna_set_phase(dev, n ? SCSI_PHASE_DATA_OUT : SCSI_PHASE_STATUS, n);
            return;

        case 0x0d: /* add multicast address: every frame is passed on anyway */
            dev->out_cmd = 0x0d;
            dayna_set_phase(dev, cdb[4] ? SCSI_PHASE_DATA_OUT : SCSI_PHASE_STATUS, cdb[4]);
            return;

        case 0x0e: /* enable (bit 7) empties the queue; clear disables */
            dev->enabled = (cdb[5] & 0x80) != 0;
            if (dev->enabled)
                dev->rd = dev->wr = 0;
            break;

        case 0x40: /* set MAC: six bytes taken and ignored */
            dev->out_cmd = 0x40;
            dayna_set_phase(dev, SCSI_PHASE_DATA_OUT, 6);
            return;

        default: /* the adapter answers GOOD to every other opcode */
            break;
    }
    dayna_set_phase(dev, SCSI_PHASE_STATUS, 0);
}

static uint8_t
dayna_phase_data_out(scsi_common_t *sc)
{
    dayna_t *dev = (dayna_t *) sc;

    if (dev->out_cmd == 0x0a)
        dayna_write(dev, dev->sd->buffer_length);
    dev->out_cmd = 0;
    dayna_good(dev);
    dayna_set_phase(dev, SCSI_PHASE_STATUS, 0);
    return 1;
}

static void
dayna_command_stop(scsi_common_t *sc)
{
    dayna_t *dev = (dayna_t *) sc;

    dev->out_cmd = 0;
    dayna_set_phase(dev, SCSI_PHASE_STATUS, 0);
}

static void
dayna_request_sense(scsi_common_t *sc, uint8_t *buffer, uint8_t alloc_length)
{
    int n = alloc_length ? alloc_length : 4;

    if (n > 18)
        n = 18;
    if (!sc->sense[0])
        sc->sense[0] = 0x70, sc->sense[7] = 10;
    memcpy(buffer, sc->sense, n);
    memset(sc->sense, 0, 18);
}

static void
dayna_reset(scsi_common_t *sc)
{
    dayna_t *dev = (dayna_t *) sc;

    dev->out_cmd = 0;
    memset(sc->sense, 0, sizeof(sc->sense));
    dayna_good(dev);
}

static void *
dayna_init(UNUSED(const device_t *info))
{
    dayna_t *dev = calloc(1, sizeof(dayna_t));
    int      mac;

    dev->sc.tf          = calloc(1, sizeof(ide_tf_t));
    dev->sc.temp_buffer = calloc(1, DP_BUF);
    dev->sc.temp_buffer_sz = DP_BUF;
    dev->bus            = device_get_config_int("bus");
    dev->id             = device_get_config_int("id");

    /* Dayna's OUI */
    dev->mac[0] = 0x00;
    dev->mac[1] = 0x80;
    dev->mac[2] = 0x19;
    mac         = device_get_config_mac("mac", -1);
    if (mac & 0xff000000) {
        dev->mac[3] = random_generate();
        dev->mac[4] = random_generate();
        dev->mac[5] = random_generate();
        mac = (dev->mac[3] << 16) | (dev->mac[4] << 8) | dev->mac[5];
        device_set_config_mac("mac", mac);
    } else {
        dev->mac[3] = (mac >> 16) & 0xff;
        dev->mac[4] = (mac >> 8) & 0xff;
        dev->mac[5] = mac & 0xff;
    }

    dev->sd                 = &scsi_devices[dev->bus][dev->id];
    dev->sd->sc             = &dev->sc;
    dev->sd->command        = dayna_command;
    dev->sd->request_sense  = dayna_request_sense;
    dev->sd->reset          = dayna_reset;
    dev->sd->phase_data_out = dayna_phase_data_out;
    dev->sd->command_stop   = dayna_command_stop;
    dev->sd->type           = SCSI_FIXED_DISK; /* INQUIRY reports the real type, 0x03 */
    dayna_good(dev);

    dev->card = network_attach(dev, dev->mac, dayna_rx, NULL);

    return dev;
}

static void
dayna_close(void *priv)
{
    dayna_t *dev = (dayna_t *) priv;

    if (dev->sd && (dev->sd->sc == &dev->sc)) {
        memset(dev->sd, 0, sizeof(scsi_device_t));
        dev->sd->type = SCSI_NONE;
    }
    netcard_close(dev->card);
    free(dev->sc.temp_buffer);
    free(dev->sc.tf);
    free(dev);
}

static const device_config_t dayna_config[] = {
    // clang-format off
    {
        .name           = "bus",
        .description    = "SCSI bus",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "0", .value = 0 },
            { .description = "1", .value = 1 },
            { .description = "2", .value = 2 },
            { .description = "3", .value = 3 },
            { .description = "4", .value = 4 },
            { .description = "5", .value = 5 },
            { .description = "6", .value = 6 },
            { .description = "7", .value = 7 },
            { .description = "8", .value = 8 },
            { .description = ""             }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "id",
        .description    = "SCSI ID (not one used by a drive)",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 5,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "0", .value = 0 },
            { .description = "1", .value = 1 },
            { .description = "2", .value = 2 },
            { .description = "3", .value = 3 },
            { .description = "4", .value = 4 },
            { .description = "5", .value = 5 },
            { .description = "6", .value = 6 },
            { .description = ""             }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "mac",
        .description    = "MAC Address",
        .type           = CONFIG_MAC,
        .default_string = NULL,
        .default_int    = -1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t daynaport_device = {
    .name          = "Dayna DaynaPORT SCSI/Link",
    .internal_name = "daynaport",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = dayna_init,
    .close         = dayna_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = dayna_config
};
