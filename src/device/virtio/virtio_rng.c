/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the virtio entropy device (virtio-rng): the guest
 *          asks for a number of bytes on the request queue and gets them
 *          filled in from the emulator's random number generator.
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
#include <86box/random.h>
#include <86box/plat_unused.h>
#include <86box/virtio.h>

#define VIRTIO_RNG_QUEUE 0
#define VIRTIO_RNG_QNUM  64

typedef struct virtio_rng_t {
    virtio_t vdev;
} virtio_rng_t;

/* The request queue: a four byte little endian count of the bytes wanted,
   followed by the buffer to fill.  There is no device configuration. */
static void
virtio_rng_queue(void *priv, int queue)
{
    virtio_rng_t  *rng = (virtio_rng_t *) priv;
    virtio_chain_t chain;
    uint8_t        buf[256];

    if (queue != VIRTIO_RNG_QUEUE)
        return;

    while (virtio_chain_begin(&rng->vdev, VIRTIO_RNG_QUEUE, &chain)) {
        uint32_t bytes = 0;

        if (virtio_chain_read(&chain, &bytes, 4) == 4) {
            /* Never write more than the driver gave us room for. */
            uint32_t avail = virtio_chain_write_avail(&chain);

            if (bytes > avail)
                bytes = avail;

            while (bytes > 0) {
                uint32_t chunk = (bytes > sizeof(buf)) ? (uint32_t) sizeof(buf) : bytes;

                for (uint32_t i = 0; i < chunk; i++)
                    buf[i] = random_generate();

                if (virtio_chain_write(&chain, buf, chunk) != chunk)
                    break;

                bytes -= chunk;
            }
        }

        virtio_chain_end(&chain);
    }
}

static void *
virtio_rng_init(UNUSED(const device_t *info))
{
    virtio_rng_t *rng = calloc(1, sizeof(virtio_rng_t));

    rng->vdev.name                     = "VirtIO RNG";
    rng->vdev.device_type              = VIRTIO_ID_RNG;
    rng->vdev.legacy_id                = VIRTIO_LEGACY_ID_RNG;
    rng->vdev.revision                 = 1;
    rng->vdev.pci_class                = 0x00;
    rng->vdev.pci_subclass             = 0x00;
    rng->vdev.legacy_io_size           = 0x20;
    rng->vdev.config_size              = 0x1000;
    rng->vdev.host_features            = VIRTIO_F_ANY_LAYOUT | VIRTIO_F_VERSION_1;
    rng->vdev.num_queues               = 1;
    rng->vdev.vq[VIRTIO_RNG_QUEUE].num = VIRTIO_RNG_QNUM;
    rng->vdev.queue_notify             = virtio_rng_queue;
    rng->vdev.priv                     = rng;

    virtio_init(&rng->vdev, info, PCI_ADD_NORMAL);

    return rng;
}

static void
virtio_rng_close(void *priv)
{
    virtio_rng_t *rng = (virtio_rng_t *) priv;

    virtio_close(&rng->vdev);

    free(rng);
}

static void
virtio_rng_reset(void *priv)
{
    virtio_rng_t *rng = (virtio_rng_t *) priv;

    virtio_pci_reset(&rng->vdev);
}

const device_t virtio_rng_device = {
    .name          = "VirtIO Entropy Source",
    .internal_name = "virtio_rng",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = virtio_rng_init,
    .close         = virtio_rng_close,
    .reset         = virtio_rng_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .alias         = "virtio-rng",
    .config        = NULL
};
