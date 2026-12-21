/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the virtio block device (virtio-blk): one PCI
 *          function per disk image, handed a hard disk slot by the VirtIO
 *          block adapter the same way the IDE and SCSI controllers are
 *          handed theirs.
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
#include <86box/hdd.h>
#include <86box/hdc.h>
#include <86box/pci.h>
#include <86box/plat_unused.h>
#include <86box/virtio.h>

#ifdef ENABLE_VIRTIO_BLK_LOG
int virtio_blk_do_log = ENABLE_VIRTIO_BLK_LOG;

static void
virtio_blk_log(const char *fmt, ...)
{
    va_list ap;

    if (virtio_blk_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define virtio_blk_log(fmt, ...)
#endif

/* Device feature bits (VIRTIO_BLK_F_*). */
#define VIRTIO_BLK_F_BARRIER  0
#define VIRTIO_BLK_F_SIZE_MAX 1
#define VIRTIO_BLK_F_SEG_MAX  2
#define VIRTIO_BLK_F_GEOMETRY 4
#define VIRTIO_BLK_F_RO       5
#define VIRTIO_BLK_F_BLK_SIZE 6
#define VIRTIO_BLK_F_FLUSH    9

/* Request types. */
#define VIRTIO_BLK_T_IN           0
#define VIRTIO_BLK_T_OUT          1
#define VIRTIO_BLK_T_FLUSH        4
#define VIRTIO_BLK_T_GET_ID       8
#define VIRTIO_BLK_T_DISCARD      11
#define VIRTIO_BLK_T_WRITE_ZEROES 13

/* Response codes. */
#define VIRTIO_BLK_S_OK        0
#define VIRTIO_BLK_S_IOERR     1
#define VIRTIO_BLK_S_UNSUPP    2

#define VIRTIO_BLK_QUEUE       0
#define VIRTIO_BLK_QNUM        128

#define VIRTIO_BLK_SECTOR_SIZE 512
#define VIRTIO_BLK_CHUNK       (64 * 1024)
#define VIRTIO_BLK_ID_LEN      20

typedef struct virtio_blk_req_t {
    uint32_t type;
    uint32_t ioprio;
    uint64_t sector;
} virtio_blk_req_t;

typedef struct virtio_blk_t {
    virtio_t vdev;

    int      hdd_num; /* the hard disk slot this function drives */
    uint8_t  media;   /* the image loaded */
    uint8_t  read_only;
    uint64_t capacity; /* in sectors */

    uint8_t *buf;
} virtio_blk_t;

static void
virtio_blk_config_read(void *priv, uint32_t off, int len, uint32_t *val)
{
    virtio_blk_t *blk = (virtio_blk_t *) priv;
    uint8_t       bytes[32];

    memset(bytes, 0x00, sizeof(bytes));

    /* capacity (8), size_max (4), seg_max (4), geometry (4), blk_size (4) */
    memcpy(&bytes[0], &blk->capacity, 8);

    uint32_t size_max = VIRTIO_BLK_CHUNK;
    memcpy(&bytes[8], &size_max, 4);

    uint32_t seg_max = 126;
    memcpy(&bytes[12], &seg_max, 4);

    uint16_t cylinders = (uint16_t) hdd[blk->hdd_num].tracks;
    memcpy(&bytes[16], &cylinders, 2);
    bytes[18] = (uint8_t) hdd[blk->hdd_num].hpc;
    bytes[19] = (uint8_t) hdd[blk->hdd_num].spt;

    uint32_t blk_size = VIRTIO_BLK_SECTOR_SIZE;
    memcpy(&bytes[20], &blk_size, 4);

    *val = 0;
    for (int i = 0; (i < len) && ((off + i) < (uint32_t) sizeof(bytes)); i++)
        *val |= (uint32_t) bytes[off + i] << (i * 8);
}

static uint8_t
virtio_blk_read_sectors(virtio_blk_t *blk, uint64_t sector, uint32_t bytes, virtio_chain_t *chain)
{
    uint32_t done = 0;

    if (!blk->media)
        return VIRTIO_BLK_S_IOERR;

    while (done < bytes) {
        uint32_t chunk = bytes - done;

        if (chunk > VIRTIO_BLK_CHUNK)
            chunk = VIRTIO_BLK_CHUNK;

        if (hdd_image_read((uint8_t) blk->hdd_num,
                           (uint32_t) (sector + (done / VIRTIO_BLK_SECTOR_SIZE)),
                           chunk / VIRTIO_BLK_SECTOR_SIZE, blk->buf)
            < 0)
            return VIRTIO_BLK_S_IOERR;

        if (virtio_chain_write(chain, blk->buf, chunk) != chunk)
            return VIRTIO_BLK_S_IOERR;

        done += chunk;
    }

    return VIRTIO_BLK_S_OK;
}

static uint8_t
virtio_blk_write_sectors(virtio_blk_t *blk, uint64_t sector, uint32_t bytes, virtio_chain_t *chain)
{
    uint32_t done = 0;

    if (!blk->media || blk->read_only)
        return VIRTIO_BLK_S_IOERR;

    while (done < bytes) {
        uint32_t chunk = bytes - done;

        if (chunk > VIRTIO_BLK_CHUNK)
            chunk = VIRTIO_BLK_CHUNK;

        if (virtio_chain_read(chain, blk->buf, chunk) != chunk)
            return VIRTIO_BLK_S_IOERR;

        if (hdd_image_write((uint8_t) blk->hdd_num,
                            (uint32_t) (sector + (done / VIRTIO_BLK_SECTOR_SIZE)),
                            chunk / VIRTIO_BLK_SECTOR_SIZE, blk->buf)
            < 0)
            return VIRTIO_BLK_S_IOERR;

        done += chunk;
    }

    return VIRTIO_BLK_S_OK;
}

static void
virtio_blk_request(virtio_blk_t *blk, virtio_chain_t *chain)
{
    virtio_blk_req_t req;
    uint32_t         avail;
    uint32_t         bytes;
    uint8_t          status = VIRTIO_BLK_S_OK;

    if (virtio_chain_read(chain, &req, sizeof(req)) != sizeof(req)) {
        virtio_blk_log("virtio-blk: short request\n");
        virtio_chain_end(chain);
        return;
    }

    switch (req.type) {
        case VIRTIO_BLK_T_IN:
            /* The last buffer of the chain holds the status byte. */
            avail = virtio_chain_write_avail(chain);
            bytes = (avail > 0) ? (avail - 1) : 0;

            if (bytes % VIRTIO_BLK_SECTOR_SIZE)
                status = VIRTIO_BLK_S_IOERR;
            else if (bytes > 0)
                status = virtio_blk_read_sectors(blk, req.sector, bytes, chain);
            break;

        case VIRTIO_BLK_T_OUT:
            bytes = virtio_chain_read_avail(chain);

            if (bytes % VIRTIO_BLK_SECTOR_SIZE)
                status = VIRTIO_BLK_S_IOERR;
            else if (bytes > 0)
                status = virtio_blk_write_sectors(blk, req.sector, bytes, chain);
            break;

        case VIRTIO_BLK_T_FLUSH:
            if (!blk->media || blk->read_only)
                status = VIRTIO_BLK_S_IOERR;
            else if (hdd_image_flush((uint8_t) blk->hdd_num) < 0)
                status = VIRTIO_BLK_S_IOERR;
            break;

        case VIRTIO_BLK_T_GET_ID:
            {
                char id[VIRTIO_BLK_ID_LEN];

                snprintf(id, sizeof(id), "86BOX-VIRTIO-BLK");

                avail = virtio_chain_write_avail(chain);
                bytes = (avail > 0) ? (avail - 1) : 0;
                if (bytes > sizeof(id))
                    bytes = sizeof(id);

                if (bytes > 0)
                    virtio_chain_write(chain, id, bytes);
            }
            break;

        case VIRTIO_BLK_T_DISCARD:
        case VIRTIO_BLK_T_WRITE_ZEROES:
            /* Nothing to do for an image on the host, and the features for
               them are not offered anyway. */
            status = VIRTIO_BLK_S_OK;
            break;

        default:
            virtio_blk_log("virtio-blk: unknown request type %u\n", req.type);
            status = VIRTIO_BLK_S_UNSUPP;
            break;
    }

    virtio_chain_write(chain, &status, 1);
    virtio_chain_end(chain);
}

static void
virtio_blk_queue(void *priv, int queue)
{
    virtio_blk_t  *blk = (virtio_blk_t *) priv;
    virtio_chain_t chain;

    if (queue != VIRTIO_BLK_QUEUE)
        return;

    while (virtio_chain_begin(&blk->vdev, VIRTIO_BLK_QUEUE, &chain))
        virtio_blk_request(blk, &chain);
}

static void *
virtio_blk_init(const device_t *info)
{
    virtio_blk_t *blk;
    int           hdd_num = (int) info->local - 1;

    if ((hdd_num < 0) || (hdd_num >= HDD_NUM) || (hdd[hdd_num].bus_type != HDD_BUS_VIRTIO)) {
        warning("virtio-blk: no disk is assigned to this function\n");
        return NULL;
    }

    blk = calloc(1, sizeof(virtio_blk_t));

    blk->hdd_num = hdd_num;
    blk->buf     = calloc(1, VIRTIO_BLK_CHUNK);

    if (hdd_image_load(hdd_num)) {
        blk->media    = 1;
        blk->capacity = (uint64_t) hdd_image_get_last_sector((uint8_t) hdd_num) + 1;
    }

    blk->read_only = hdd[hdd_num].wp ? 1 : 0;

    blk->vdev.name           = "VirtIO Block";
    blk->vdev.device_type    = VIRTIO_ID_BLOCK;
    blk->vdev.legacy_id      = VIRTIO_LEGACY_ID_BLOCK;
    blk->vdev.revision       = 1;
    blk->vdev.pci_class      = 0x01;
    blk->vdev.pci_subclass   = 0x00; /* mass storage */
    blk->vdev.legacy_io_size = 0x40;
    blk->vdev.config_size    = 0x1000;
    blk->vdev.host_features  = (1ULL << VIRTIO_BLK_F_SIZE_MAX) | (1ULL << VIRTIO_BLK_F_SEG_MAX) | (1ULL << VIRTIO_BLK_F_GEOMETRY) | (1ULL << VIRTIO_BLK_F_BLK_SIZE) | (1ULL << VIRTIO_BLK_F_FLUSH) | VIRTIO_F_ANY_LAYOUT | VIRTIO_F_VERSION_1;

    if (blk->read_only)
        blk->vdev.host_features |= (1ULL << VIRTIO_BLK_F_RO);

    blk->vdev.num_queues               = 1;
    blk->vdev.vq[VIRTIO_BLK_QUEUE].num = VIRTIO_BLK_QNUM;
    blk->vdev.config_read              = virtio_blk_config_read;
    blk->vdev.queue_notify             = virtio_blk_queue;
    blk->vdev.priv                     = blk;

    virtio_init(&blk->vdev, info, PCI_ADD_NORMAL);

    virtio_blk_log("virtio-blk: disk %i, %llu sectors\n", hdd_num,
                   (unsigned long long) blk->capacity);

    return blk;
}

static void
virtio_blk_close(void *priv)
{
    virtio_blk_t *blk = (virtio_blk_t *) priv;

    virtio_close(&blk->vdev);

    if (blk->media)
        hdd_image_close((uint8_t) blk->hdd_num);

    free(blk->buf);
    free(blk);
}

static void
virtio_blk_reset(void *priv)
{
    virtio_blk_t *blk = (virtio_blk_t *) priv;

    virtio_pci_reset(&blk->vdev);
}

/* The adapter: what a "VirtIO" entry in the disk table is attached to.  It
   has no PCI function of its own, it hands each disk on its bus to a
   virtio-blk function, one per disk. */
static void *
virtio_blk_adapter_init(UNUSED(const device_t *info))
{
    for (int i = 0; i < HDD_NUM; i++) {
        if ((hdd[i].bus_type == HDD_BUS_VIRTIO) && (hdd[i].fn[0] != '\0'))
            device_add_params(&virtio_blk_device, (void *) (uintptr_t) (i + 1));
    }

    /* The adapter has nothing of its own: every disk is a function. */
    return calloc(1, 1);
}

static void
virtio_blk_adapter_close(void *priv)
{
    free(priv);
}

const device_t virtio_blk_device = {
    .name          = "VirtIO Block Device",
    .internal_name = "virtio_blk",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = virtio_blk_init,
    .close         = virtio_blk_close,
    .reset         = virtio_blk_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .alias         = "virtio-blk",
    .config        = NULL
};

const device_t virtio_blk_adapter_device = {
    .name          = "VirtIO Block Adapter",
    .internal_name = "virtio_blk_adapter",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = virtio_blk_adapter_init,
    .close         = virtio_blk_adapter_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .alias         = NULL,
    .config        = NULL
};
