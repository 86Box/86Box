/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the virtio memory balloon: the guest hands pages
 *          back on the inflate queue and takes them back on the deflate
 *          queue.  The emulated machine has no use for returned pages, so
 *          the device only keeps count of them, which is what a guest
 *          driver sees of a balloon nobody has inflated.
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
#include <86box/plat_unused.h>
#include <86box/virtio.h>

#define VIRTIO_BALLOON_INFLATE   0
#define VIRTIO_BALLOON_DEFLATE   1
#define VIRTIO_BALLOON_QNUM      64

#define VIRTIO_BALLOON_PFN_SHIFT 12

typedef struct virtio_balloon_t {
    virtio_t vdev;
    uint32_t num_pages; /* pages the device asks back: never any */
    uint32_t actual;    /* pages the guest has given back */
} virtio_balloon_t;

static void
virtio_balloon_config_read(void *priv, uint32_t off, int len, uint32_t *val)
{
    virtio_balloon_t *balloon = (virtio_balloon_t *) priv;
    uint8_t           bytes[8];
    uint32_t          value;

    memset(bytes, 0x00, sizeof(bytes));

    if (off < 4) {
        value = balloon->num_pages;
        memcpy(bytes, &value, 4);
    } else if (off < 8) {
        value = balloon->actual;
        memcpy(&bytes[4], &value, 4);
    }

    *val = 0;
    for (int i = 0; (i < len) && ((off + i) < (uint32_t) sizeof(bytes)); i++)
        *val |= (uint32_t) bytes[off + i] << (i * 8);
}

/* Both queues hold page frame numbers the guest is giving back (inflate)
   or taking again (deflate); the device acknowledges them all. */
static void
virtio_balloon_drain(virtio_balloon_t *balloon, int queue, int inflate)
{
    virtio_chain_t chain;
    uint8_t        buf[256];

    while (virtio_chain_begin(&balloon->vdev, queue, &chain)) {
        uint32_t got;

        while ((got = virtio_chain_read(&chain, buf, sizeof(buf))) > 0) {
            uint32_t pages = got >> 2;

            if (inflate) {
                balloon->actual += pages;
            } else {
                if (pages > balloon->actual)
                    balloon->actual = 0;
                else
                    balloon->actual -= pages;
            }
        }

        virtio_chain_end(&chain);
    }
}

static void
virtio_balloon_queue(void *priv, int queue)
{
    virtio_balloon_t *balloon = (virtio_balloon_t *) priv;

    switch (queue) {
        case VIRTIO_BALLOON_INFLATE:
            virtio_balloon_drain(balloon, queue, 1);
            break;

        case VIRTIO_BALLOON_DEFLATE:
            virtio_balloon_drain(balloon, queue, 0);
            break;

        default:
            break;
    }
}

static void *
virtio_balloon_init(UNUSED(const device_t *info))
{
    virtio_balloon_t *balloon = calloc(1, sizeof(virtio_balloon_t));

    balloon->vdev.name           = "VirtIO Balloon";
    balloon->vdev.device_type    = VIRTIO_ID_BALLOON;
    balloon->vdev.legacy_id      = VIRTIO_LEGACY_ID_BALLOON;
    balloon->vdev.revision       = 1;
    balloon->vdev.pci_class      = 0x00;
    balloon->vdev.pci_subclass   = 0x00;
    balloon->vdev.legacy_io_size = 0x20;
    balloon->vdev.config_size    = 0x1000;
    balloon->vdev.host_features  = VIRTIO_F_ANY_LAYOUT | VIRTIO_F_VERSION_1;
    balloon->vdev.num_queues     = 2;
    balloon->vdev.config_read    = virtio_balloon_config_read;
    balloon->vdev.queue_notify   = virtio_balloon_queue;
    balloon->vdev.priv           = balloon;

    for (int i = 0; i < balloon->vdev.num_queues; i++)
        balloon->vdev.vq[i].num = VIRTIO_BALLOON_QNUM;

    virtio_init(&balloon->vdev, info, PCI_ADD_NORMAL);

    return balloon;
}

static void
virtio_balloon_close(void *priv)
{
    virtio_balloon_t *balloon = (virtio_balloon_t *) priv;

    virtio_close(&balloon->vdev);

    free(balloon);
}

static void
virtio_balloon_reset(void *priv)
{
    virtio_balloon_t *balloon = (virtio_balloon_t *) priv;

    balloon->num_pages = 0;
    balloon->actual    = 0;

    virtio_pci_reset(&balloon->vdev);
}

const device_t virtio_balloon_device = {
    .name          = "VirtIO Memory Balloon",
    .internal_name = "virtio_balloon",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = virtio_balloon_init,
    .close         = virtio_balloon_close,
    .reset         = virtio_balloon_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .alias         = "virtio-balloon",
    .config        = NULL
};
