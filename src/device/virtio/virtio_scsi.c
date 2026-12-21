/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the virtio SCSI host adapter (virtio-scsi): a SCSI
 *          controller that takes one bus of the emulated machine's SCSI
 *          layer, so the disks and CD-ROMs on it are the ones the disk
 *          settings put there, and executes the commands the guest sends
 *          on the request queue against the targets on that bus.
 *
 * Authors: 86Box contributors
 *
 *          Copyright 2026 The 86Box Authors.
 *
 *          Redistribution and use in source and binary forms, with or
 *          without modification, are permitted provided that the
 *          following conditions are met:
 *
 *          1. Redistributions of source code must retain the entire
 *             above notice, this list of conditions and the following
 *             disclaimer.
 *
 *          2. Redistributions in binary form must reproduce the above
 *             copyright notice, this list of conditions and the
 *             following disclaimer in the documentation and/or other
 *             materials provided with the distribution.
 *
 *          3. Neither the name of the copyright holder nor the names
 *             of its contributors may be used to endorse or promote
 *             products derived from this software without specific
 *             prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/pci.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/plat_unused.h>
#include <86box/virtio.h>

#ifdef ENABLE_VIRTIO_SCSI_LOG
int virtio_scsi_do_log = ENABLE_VIRTIO_SCSI_LOG;

static void
virtio_scsi_log(const char *fmt, ...)
{
    va_list ap;

    if (virtio_scsi_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define virtio_scsi_log(fmt, ...)
#endif

/* Device feature bits (VIRTIO_SCSI_F_*). */
#define VIRTIO_SCSI_F_INOUT   0
#define VIRTIO_SCSI_F_HOTPLUG 1
#define VIRTIO_SCSI_F_CHANGE  2
#define VIRTIO_SCSI_F_T10_PI  3

/* Queue layout: the control queue, the event queue, then the request
   queues, which is what every driver expects to find. */
#define VIRTIO_SCSI_VQ_CTRL    0
#define VIRTIO_SCSI_VQ_EVENT   1
#define VIRTIO_SCSI_VQ_REQUEST 2
#define VIRTIO_SCSI_NUM_QUEUES 1 /* request queues we offer */

#define VIRTIO_SCSI_QNUM       128

/* The control queue: a task management function, and the subtype of it. */
#define VIRTIO_SCSI_T_TMF                    0

#define VIRTIO_SCSI_T_TMF_ABORT_TASK         0
#define VIRTIO_SCSI_T_TMF_ABORT_TASK_SET     1
#define VIRTIO_SCSI_T_TMF_CLEAR_ACA          2
#define VIRTIO_SCSI_T_TMF_CLEAR_TASK_SET     3
#define VIRTIO_SCSI_T_TMF_I_T_NEXUS_RESET    4
#define VIRTIO_SCSI_T_TMF_LOGICAL_UNIT_RESET 5
#define VIRTIO_SCSI_T_TMF_QUERY_ASYNC_EVENT  6
#define VIRTIO_SCSI_T_TMF_QUERY_TASK         7
#define VIRTIO_SCSI_T_TMF_QUERY_TASK_SET     8

/* Transport responses (VIRTIO_SCSI_S_*). */
#define VIRTIO_SCSI_S_OK                 0
#define VIRTIO_SCSI_S_OVERRUN            1
#define VIRTIO_SCSI_S_ABORTED            2
#define VIRTIO_SCSI_S_BAD_TARGET         3
#define VIRTIO_SCSI_S_RESET              4
#define VIRTIO_SCSI_S_BUSY               5
#define VIRTIO_SCSI_S_TRANSPORT_FAILURE  6
#define VIRTIO_SCSI_S_TARGET_FAILURE     7
#define VIRTIO_SCSI_S_NEXUS_FAILURE      8
#define VIRTIO_SCSI_S_FAILURE            9
#define VIRTIO_SCSI_S_FUNCTION_SUCCEEDED 10
#define VIRTIO_SCSI_S_FUNCTION_REJECTED  11

#define VIRTIO_SCSI_CDB_SIZE             32
#define VIRTIO_SCSI_SENSE_SIZE           96

/* The request header: eight bytes of LUN, the tag, the attributes and the
   CDB.  It is not a whole number of words, so it is read as bytes. */
#define VIRTIO_SCSI_REQ_HDR 19

/* The task management request: type, subtype, LUN and tag.  Only the first
   three fields are looked at here, but the whole request is read so that the
   response lands in the buffer that follows it. */
#define VIRTIO_SCSI_TMF_REQ_SIZE 24
#define VIRTIO_SCSI_TMF_REQ_HDR  16

typedef struct virtio_scsi_t {
    virtio_t vdev;

    uint8_t bus; /* the SCSI bus of the machine we took */
    uint8_t targets;

    uint32_t num_queues;
    uint32_t seg_max;
    uint32_t max_sectors;
    uint32_t cmd_per_lun;
    uint32_t event_info_size;
    uint32_t sense_size;
    uint32_t cdb_size;
} virtio_scsi_t;

static uint32_t
virtio_scsi_le32(const uint8_t *p)
{
    return (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24);
}

static void
virtio_scsi_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t) (v & 0xff);
    p[1] = (uint8_t) ((v >> 8) & 0xff);
    p[2] = (uint8_t) ((v >> 16) & 0xff);
    p[3] = (uint8_t) ((v >> 24) & 0xff);
}

static void
virtio_scsi_config_read(void *priv, uint32_t off, int len, uint32_t *val)
{
    virtio_scsi_t *scsi = (virtio_scsi_t *) priv;
    uint8_t        bytes[36];
    uint16_t       val16;

    memset(bytes, 0x00, sizeof(bytes));

    virtio_scsi_put32(&bytes[0], scsi->num_queues);
    virtio_scsi_put32(&bytes[4], scsi->seg_max);
    virtio_scsi_put32(&bytes[8], scsi->max_sectors);
    virtio_scsi_put32(&bytes[12], scsi->cmd_per_lun);
    virtio_scsi_put32(&bytes[16], scsi->event_info_size);
    virtio_scsi_put32(&bytes[20], scsi->sense_size);
    virtio_scsi_put32(&bytes[24], scsi->cdb_size);

    val16 = 0;
    memcpy(&bytes[28], &val16, 2);
    val16 = (uint16_t) (scsi->targets - 1);
    memcpy(&bytes[30], &val16, 2);

    virtio_scsi_put32(&bytes[32], 0); /* max_lun: LUN 0 only */

    *val = 0;
    for (int i = 0; (i < len) && ((off + i) < (uint32_t) sizeof(bytes)); i++)
        *val |= (uint32_t) bytes[off + i] << (i * 8);
}

static void
virtio_scsi_config_write(void *priv, uint32_t off, int len, uint32_t val)
{
    virtio_scsi_t *scsi = (virtio_scsi_t *) priv;
    uint8_t        bytes[4];

    /* The driver may change the sense and CDB buffer sizes; it has to be
       able to read back what it wrote. */
    virtio_scsi_put32(bytes, 0);
    for (int i = 0; (i < len) && (i < 4); i++)
        bytes[i] = (uint8_t) (val >> (i * 8));

    if ((off >= 20) && (off < 24))
        scsi->sense_size = (scsi->sense_size & ~0xffu) | bytes[0];
    else if ((off >= 24) && (off < 28))
        scsi->cdb_size = (scsi->cdb_size & ~0xffu) | bytes[0];
}

/* Run one command against a target of our SCSI bus.  The emulated devices
   execute the command inside scsi_device_command_phase0() and put the data
   in their transfer buffer, so all that is left here is moving it in or
   out of the guest and reporting the status. */
static uint8_t
virtio_scsi_cmd(virtio_scsi_t *scsi, virtio_chain_t *chain, uint8_t *req,
                uint32_t req_len, uint8_t *resp)
{
    scsi_device_t *dev;
    uint8_t        cdb[VIRTIO_SCSI_CDB_SIZE];
    unsigned int   target;
    unsigned int   lun;
    int32_t        bytes;
    uint8_t        status      = VIRTIO_SCSI_S_OK;
    uint8_t        scsi_status = 0;
    uint32_t       residual    = 0;
    int            loops;

    target = req[1];
    lun    = ((unsigned int) (req[2] & 0x3f) << 8) | req[3];

    memset(cdb, 0x00, sizeof(cdb));
    if (req_len > VIRTIO_SCSI_REQ_HDR) {
        uint32_t cdb_len = req_len - VIRTIO_SCSI_REQ_HDR;

        /* A driver may leave padding after the CDB; never copy more than the
           CDB itself into the local buffer. */
        if (cdb_len > VIRTIO_SCSI_CDB_SIZE)
            cdb_len = VIRTIO_SCSI_CDB_SIZE;
        memcpy(cdb, &req[VIRTIO_SCSI_REQ_HDR], cdb_len);
    }

    if (target >= scsi->targets) {
        virtio_scsi_log("virtio-scsi: target %u out of range\n", target);
        return VIRTIO_SCSI_S_BAD_TARGET;
    }

    dev = &scsi_devices[scsi->bus][target];

    if (!scsi_device_present(dev) || !scsi_device_valid(dev) || !scsi_device_lun_present(dev, (uint8_t) lun)) {
        virtio_scsi_log("virtio-scsi: no device at %u:%u\n", target, lun);
        return VIRTIO_SCSI_S_BAD_TARGET;
    }

    /* The device computes the transfer length from the CDB: the emulated
       devices take -1 to mean "the whole command". */
    dev->buffer_length = -1;

    scsi_device_identify(dev, (uint8_t) lun);
    scsi_device_command_phase0(dev, cdb);

    bytes = dev->buffer_length;

    if (dev->phase == SCSI_PHASE_DATA_IN) {
        uint32_t avail = virtio_chain_write_avail(chain);

        if (bytes < 0)
            bytes = 0;
        if ((uint32_t) bytes > avail) {
            residual = (uint32_t) bytes - avail;
            bytes    = (int32_t) avail;
        }

        if ((bytes > 0) && (dev->sc->temp_buffer != NULL))
            virtio_chain_write(chain, dev->sc->temp_buffer, (uint32_t) bytes);

        scsi_device_command_phase1(dev);
    } else if (dev->phase == SCSI_PHASE_DATA_OUT) {
        if (bytes < 0)
            bytes = 0;

        if ((bytes > 0) && (dev->sc->temp_buffer != NULL)) {
            uint32_t got = virtio_chain_read(chain, dev->sc->temp_buffer, (uint32_t) bytes);

            if (got < (uint32_t) bytes)
                residual = (uint32_t) bytes - got;
        }

        /* A write is finished in one go by the emulated devices, but ask
           again in case one of them wants the transfer in pieces. */
        for (loops = 0; (dev->phase == SCSI_PHASE_DATA_OUT) && (loops < 16); loops++)
            scsi_device_command_phase1(dev);
    } else {
        scsi_device_command_phase1(dev);
    }

    scsi_status = dev->status;

    if (scsi_status != SCSI_STATUS_OK) {
        /* Deliver the sense data with the status, as the transport lets us:
           the guest is not going to ask for it separately. */
        uint32_t sense_len = scsi->sense_size;

        if (sense_len > VIRTIO_SCSI_SENSE_SIZE)
            sense_len = VIRTIO_SCSI_SENSE_SIZE;

        if (sense_len > 0) {
            scsi_device_request_sense(dev, &resp[12], (uint8_t) sense_len);
            virtio_scsi_put32(&resp[0], sense_len);
        }
    }

    virtio_scsi_put32(&resp[4], residual);
    resp[8]  = 0; /* status qualifier */
    resp[9]  = 0;
    resp[10] = scsi_status;
    resp[11] = status;

    return status;
}

/* The control queue: task management.  A reset of a target or of a LUN is
   the only one with something to do. */
static void
virtio_scsi_ctrl(virtio_scsi_t *scsi, virtio_chain_t *chain)
{
    uint8_t      req[VIRTIO_SCSI_TMF_REQ_SIZE];
    uint8_t      resp = VIRTIO_SCSI_S_FUNCTION_REJECTED;
    uint32_t     type;
    uint32_t     subtype;
    uint16_t     req_desc;
    unsigned int target;
    unsigned int lun;
    uint32_t     got;

    req_desc = chain->cur;
    got      = virtio_chain_read(chain, req, sizeof(req));

    if (got >= VIRTIO_SCSI_TMF_REQ_HDR) {
        /* Anything left in the request buffer is padding: the response goes
           into the buffer after it. */
        if (chain->cur == req_desc)
            virtio_chain_skip(chain);

        type    = virtio_scsi_le32(&req[0]);
        subtype = virtio_scsi_le32(&req[4]);
        target  = req[8 + 1];
        lun     = ((unsigned int) (req[8 + 2] & 0x3f) << 8) | req[8 + 3];

        if ((type == VIRTIO_SCSI_T_TMF) && (target < scsi->targets)) {
            scsi_device_t *dev = &scsi_devices[scsi->bus][target];

            switch (subtype) {
                case VIRTIO_SCSI_T_TMF_LOGICAL_UNIT_RESET:
                    if (scsi_device_lun_present(dev, (uint8_t) lun)) {
                        scsi_device_identify(dev, (uint8_t) lun);
                        scsi_device_reset(dev);
                        resp = VIRTIO_SCSI_S_FUNCTION_SUCCEEDED;
                    }
                    break;

                case VIRTIO_SCSI_T_TMF_I_T_NEXUS_RESET:
                case VIRTIO_SCSI_T_TMF_ABORT_TASK_SET:
                case VIRTIO_SCSI_T_TMF_CLEAR_TASK_SET:
                    resp = VIRTIO_SCSI_S_FUNCTION_SUCCEEDED;
                    break;

                default:
                    resp = VIRTIO_SCSI_S_FUNCTION_SUCCEEDED;
                    break;
            }
        }

        virtio_chain_write(chain, &resp, 1);
    }

    virtio_chain_end(chain);
}

static void
virtio_scsi_request(virtio_scsi_t *scsi, virtio_chain_t *chain)
{
    uint8_t  req[VIRTIO_SCSI_REQ_HDR + VIRTIO_SCSI_CDB_SIZE];
    uint8_t  resp[12 + VIRTIO_SCSI_SENSE_SIZE];
    uint32_t req_len;
    uint32_t avail;
    uint32_t written;
    uint16_t req_desc;
    uint16_t resp_desc;
    uint32_t resp_off;
    uint8_t  status;

    memset(resp, 0x00, sizeof(resp));

    req_desc = chain->cur;
    avail    = virtio_chain_read_avail(chain);
    req_len  = (avail > sizeof(req)) ? (uint32_t) sizeof(req) : avail;

    if (virtio_chain_read(chain, req, req_len) != req_len) {
        virtio_chain_end(chain);
        return;
    }

    /* A driver may leave padding after the request header, in which case the
       payload starts at the next descriptor rather than right after the
       header (QEMU carries a workaround for the same thing). */
    if (chain->cur == req_desc)
        virtio_chain_skip(chain);

    /* The response is the *first* device-writable buffer and the data-in
       follows it: the layout of a virtio-scsi request is request, data-out,
       response, data-in (spec 5.6.6.1), which is also what the Linux driver
       builds and what QEMU expects.  The response area is therefore reserved
       here and written for real once the command has run, so that the data
       the command produces lands after it. */
    resp_desc = chain->cur;
    resp_off  = chain->offset;
    written   = chain->written;
    virtio_chain_write(chain, resp, sizeof(resp));

    if (!chain->valid) {
        virtio_scsi_log("virtio-scsi: response buffer too small\n");
        virtio_chain_end(chain);
        return;
    }

    status = virtio_scsi_cmd(scsi, chain, req, req_len, resp);
    if (status == VIRTIO_SCSI_S_OK)
        resp[11] = VIRTIO_SCSI_S_OK;
    else
        resp[11] = status;

    /* Put the real response where the placeholder went, and report the total
       the device wrote (response plus data) in the used ring. */
    {
        uint32_t data_len = chain->written - written - (uint32_t) sizeof(resp);

        chain->cur     = resp_desc;
        chain->offset  = resp_off;
        chain->written = written + data_len;
        virtio_chain_write(chain, resp, sizeof(resp));
    }

    virtio_chain_end(chain);
}

static void
virtio_scsi_queue(void *priv, int queue)
{
    virtio_scsi_t *scsi = (virtio_scsi_t *) priv;
    virtio_chain_t chain;

    switch (queue) {
        case VIRTIO_SCSI_VQ_CTRL:
            while (virtio_chain_begin(&scsi->vdev, VIRTIO_SCSI_VQ_CTRL, &chain))
                virtio_scsi_ctrl(scsi, &chain);
            break;

        case VIRTIO_SCSI_VQ_EVENT:
            /* The driver posts event buffers and gets them back when there
               is something to say; there never is. */
            break;

        default:
            while (virtio_chain_begin(&scsi->vdev, queue, &chain))
                virtio_scsi_request(scsi, &chain);
            break;
    }
}

/* The buses this card takes: one. */
static uint32_t
virtio_scsi_buses(UNUSED(const device_t *info))
{
    return 1;
}

static void *
virtio_scsi_init(const device_t *info)
{
    virtio_scsi_t *scsi = calloc(1, sizeof(virtio_scsi_t));

    scsi->bus     = scsi_get_bus();
    scsi->targets = SCSI_ID_MAX;

    scsi->num_queues      = VIRTIO_SCSI_NUM_QUEUES;
    scsi->seg_max         = 126;
    scsi->max_sectors     = 2048;
    scsi->cmd_per_lun     = 128;
    scsi->event_info_size = 32;
    scsi->sense_size      = VIRTIO_SCSI_SENSE_SIZE;
    scsi->cdb_size        = VIRTIO_SCSI_CDB_SIZE;

    scsi->vdev.name           = "VirtIO SCSI";
    scsi->vdev.device_type    = VIRTIO_ID_SCSI;
    scsi->vdev.legacy_id      = VIRTIO_LEGACY_ID_SCSI;
    scsi->vdev.revision       = 1;
    scsi->vdev.pci_class      = 0x01;
    scsi->vdev.pci_subclass   = 0x00; /* SCSI storage controller */
    scsi->vdev.legacy_io_size = 0x40;
    scsi->vdev.config_size    = 0x1000;
    scsi->vdev.host_features  = VIRTIO_F_ANY_LAYOUT | VIRTIO_F_VERSION_1;
    scsi->vdev.num_queues     = VIRTIO_SCSI_VQ_REQUEST + scsi->num_queues;
    scsi->vdev.config_read    = virtio_scsi_config_read;
    scsi->vdev.config_write   = virtio_scsi_config_write;
    scsi->vdev.queue_notify   = virtio_scsi_queue;
    scsi->vdev.priv           = scsi;

    for (int i = 0; i < scsi->vdev.num_queues; i++)
        scsi->vdev.vq[i].num = VIRTIO_SCSI_QNUM;

    virtio_init(&scsi->vdev, info, PCI_ADD_NORMAL);

    virtio_scsi_log("virtio-scsi: SCSI bus %i, %i queues\n", scsi->bus, scsi->vdev.num_queues);

    return scsi;
}

static void
virtio_scsi_close(void *priv)
{
    virtio_scsi_t *scsi = (virtio_scsi_t *) priv;

    virtio_close(&scsi->vdev);

    free(scsi);
}

static void
virtio_scsi_reset(void *priv)
{
    virtio_scsi_t *scsi = (virtio_scsi_t *) priv;

    virtio_pci_reset(&scsi->vdev);
}

const device_t virtio_scsi_device = {
    .name          = "VirtIO SCSI Controller",
    .internal_name = "virtio_scsi",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = virtio_scsi_init,
    .close         = virtio_scsi_close,
    .reset         = virtio_scsi_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .alias         = "virtio-scsi",
    .config        = NULL,
    .scsi_buses    = virtio_scsi_buses
};
