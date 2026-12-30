/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the virtio network device (virtio-net): frames
 *          arrive on the receive queue as a header followed by the packet,
 *          frames leave on the transmit queue the same way, and the device
 *          is a network card as far as the rest of the emulator is
 *          concerned, so it can use any of the network providers.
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
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/network.h>
#include <86box/pci.h>
#include <86box/random.h>
#include <86box/plat_unused.h>
#include <86box/virtio.h>

/* Device feature bits (VIRTIO_NET_F_*). */
#define VIRTIO_NET_F_CSUM      0
#define VIRTIO_NET_F_MAC       5
#define VIRTIO_NET_F_STATUS    16
#define VIRTIO_NET_F_MRG_RXBUF 15

#define VIRTIO_NET_S_LINK_UP   0x0001

/* Virtio network header, as far as we go: no checksum offloads and no
   mergeable receive buffers, so it is ten bytes in both interfaces. */
#define VIRTIO_NET_HDR_SIZE 10

#define VIRTIO_NET_RX_QUEUE 0
#define VIRTIO_NET_TX_QUEUE 1
#define VIRTIO_NET_QNUM     256

typedef struct virtio_net_t {
    virtio_t   vdev;
    netcard_t *card;
    uint8_t    mac[6];
    uint8_t    link_up;
    uint8_t    tx_buf[NET_MAX_FRAME];
} virtio_net_t;

static void
virtio_net_config_read(void *priv, uint32_t off, int len, uint32_t *val)
{
    virtio_net_t *net = (virtio_net_t *) priv;
    uint8_t       bytes[8];

    memset(bytes, 0x00, sizeof(bytes));

    if (off < 6)
        memcpy(bytes, net->mac, 6);

    if (off < 8) {
        uint16_t status = net->link_up ? VIRTIO_NET_S_LINK_UP : 0x0000;

        memcpy(&bytes[6], &status, 2);
    }

    *val = 0;
    for (int i = 0; (i < len) && ((off + i) < (uint32_t) sizeof(bytes)); i++)
        *val |= (uint32_t) bytes[off + i] << (i * 8);
}

/* A frame from the network: put it in front of the header in the next
   receive buffer that is large enough for it. */
static int
virtio_net_receive(void *priv, uint8_t *buf, int len)
{
    virtio_net_t  *net = (virtio_net_t *) priv;
    virtio_chain_t chain;
    uint8_t        hdr[VIRTIO_NET_HDR_SIZE] = { 0 };

    if ((len <= 0) || (len > NET_MAX_FRAME))
        return 0;

    while (virtio_chain_begin(&net->vdev, VIRTIO_NET_RX_QUEUE, &chain)) {
        if (virtio_chain_write_avail(&chain) < (VIRTIO_NET_HDR_SIZE + (uint32_t) len)) {
            /* Too small for this frame; hand it back empty. */
            virtio_chain_end(&chain);
            continue;
        }

        virtio_chain_write(&chain, hdr, VIRTIO_NET_HDR_SIZE);
        virtio_chain_write(&chain, buf, len);
        virtio_chain_end(&chain);

        return 1;
    }

    /* No buffer waiting: the network layer keeps the frame for later. */
    return 0;
}

static void
virtio_net_transmit(virtio_net_t *net)
{
    virtio_chain_t chain;
    uint8_t        hdr[VIRTIO_NET_HDR_SIZE];
    uint32_t       got;

    while (virtio_chain_begin(&net->vdev, VIRTIO_NET_TX_QUEUE, &chain)) {
        got = virtio_chain_read(&chain, hdr, sizeof(hdr));

        if (got == sizeof(hdr)) {
            got = virtio_chain_read(&chain, net->tx_buf, sizeof(net->tx_buf));

            if (got > 0)
                network_tx(net->card, net->tx_buf, (int) got);
        }

        virtio_chain_end(&chain);
    }
}

static void
virtio_net_queue(void *priv, int queue)
{
    virtio_net_t *net = (virtio_net_t *) priv;

    switch (queue) {
        case VIRTIO_NET_TX_QUEUE:
            virtio_net_transmit(net);
            break;

        default:
            break;
    }
}

static int
virtio_net_set_link_state(void *priv, uint32_t link_state)
{
    virtio_net_t *net = (virtio_net_t *) priv;
    uint8_t       up  = !(link_state & NET_LINK_DOWN);

    if (up != net->link_up) {
        net->link_up = up;
        virtio_config_changed(&net->vdev);
    }

    return 0;
}

static void
virtio_net_status(void *priv, uint8_t status)
{
    virtio_net_t *net = (virtio_net_t *) priv;

    /* The driver has finished setting up (or is back at the start): the
       link state may have changed while nobody was listening. */
    if ((status & VIRTIO_STATUS_DRIVER_OK) && net->link_up)
        virtio_config_changed(&net->vdev);
}

static void *
virtio_net_init(const device_t *info)
{
    virtio_net_t *net;
    uint32_t      mac;

    net = calloc(1, sizeof(virtio_net_t));

    /* The virtio (QEMU) OUI, with the last three bytes per card. */
    mac = device_get_config_mac("mac", -1);
    if (mac & 0xff000000) {
        net->mac[0] = 0x52;
        net->mac[1] = 0x54;
        net->mac[2] = 0x00;
        net->mac[3] = random_generate();
        net->mac[4] = random_generate();
        net->mac[5] = random_generate();
        mac         = ((uint32_t) net->mac[3] << 16) | ((uint32_t) net->mac[4] << 8) | net->mac[5];
        device_set_config_mac("mac", mac);
    } else {
        net->mac[0] = 0x52;
        net->mac[1] = 0x54;
        net->mac[2] = 0x00;
        net->mac[3] = (mac >> 16) & 0xff;
        net->mac[4] = (mac >> 8) & 0xff;
        net->mac[5] = mac & 0xff;
    }

    net->vdev.name                        = "VirtIO Net";
    net->vdev.device_type                 = VIRTIO_ID_NET;
    net->vdev.legacy_id                   = VIRTIO_LEGACY_ID_NET;
    net->vdev.revision                    = 1;
    net->vdev.pci_class                   = 0x02;
    net->vdev.pci_subclass                = 0x00; /* Ethernet */
    net->vdev.legacy_io_size              = 0x20;
    net->vdev.config_size                 = 0x1000;
    net->vdev.host_features               = (1ULL << VIRTIO_NET_F_MAC) | (1ULL << VIRTIO_NET_F_STATUS) | VIRTIO_F_ANY_LAYOUT | VIRTIO_F_VERSION_1;
    net->vdev.num_queues                  = 2;
    net->vdev.vq[VIRTIO_NET_RX_QUEUE].num = VIRTIO_NET_QNUM;
    net->vdev.vq[VIRTIO_NET_TX_QUEUE].num = VIRTIO_NET_QNUM;
    net->vdev.config_read                 = virtio_net_config_read;
    net->vdev.queue_notify                = virtio_net_queue;
    net->vdev.status_changed              = virtio_net_status;
    net->vdev.priv                        = net;

    net->link_up = 1;

    virtio_init(&net->vdev, info, PCI_ADD_NORMAL);

    net->card = network_attach(net, net->mac, virtio_net_receive, virtio_net_set_link_state);

    return net;
}

static void
virtio_net_close(void *priv)
{
    virtio_net_t *net = (virtio_net_t *) priv;

    if (net->card != NULL)
        netcard_close(net->card);

    virtio_close(&net->vdev);

    free(net);
}

static void
virtio_net_reset(void *priv)
{
    virtio_net_t *net = (virtio_net_t *) priv;

    virtio_pci_reset(&net->vdev);
}

// clang-format off
static const device_config_t virtio_net_config[] = {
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
};
// clang-format on

const device_t virtio_net_device = {
    .name          = "VirtIO Ethernet",
    .internal_name = "virtio_net",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = virtio_net_init,
    .close         = virtio_net_close,
    .reset         = virtio_net_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .alias         = "virtio-net",
    .config        = virtio_net_config
};
