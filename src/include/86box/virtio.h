/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the virtio paravirtualized I/O devices: the
 *          shared split virtqueue implementation and the transitional
 *          virtio-pci transport (both the legacy 0.9.5 and the modern
 *          1.0 interface).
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
#ifndef EMU_VIRTIO_H
#define EMU_VIRTIO_H

#include <stdbool.h>
#include <stdint.h>
#include <86box/device.h>
#include <86box/mem.h>

/* The vendor of the (virtual) PCI function. */
#define VIRTIO_PCI_VENDOR_ID 0x1AF4
/* A transitional device has 0x1000 plus its legacy 0.9.5 device number as
   the PCI device ID and the virtio 1.0 device type as its subsystem device
   ID, which is how the driver tells what it is.  Modern-only devices use
   the 0x1040 range for the PCI device ID instead. */
#define VIRTIO_PCI_LEGACY_ID 0x1000
#define VIRTIO_PCI_MODERN_ID 0x1040

/* Virtio device types (the "device ID" of the spec). */
#define VIRTIO_ID_NET     1
#define VIRTIO_ID_BLOCK   2
#define VIRTIO_ID_RNG     4
#define VIRTIO_ID_BALLOON 5
#define VIRTIO_ID_SCSI    8

/* The legacy 0.9.5 device numbers, which are what a transitional device
   puts into its PCI device ID (a BIOS or a legacy-only driver keys off
   those).  They are not the 1.0 types: legacy block is 1 and rng is 5,
   while the 1.0 types are 2 and 4. */
#define VIRTIO_LEGACY_ID_NET     0
#define VIRTIO_LEGACY_ID_BLOCK   1
#define VIRTIO_LEGACY_ID_BALLOON 2
#define VIRTIO_LEGACY_ID_CONSOLE 3
#define VIRTIO_LEGACY_ID_SCSI    4
#define VIRTIO_LEGACY_ID_RNG     5

/* Device status bits (VIRTIO_CONFIG_S_*). */
#define VIRTIO_STATUS_ACKNOWLEDGE 0x01
#define VIRTIO_STATUS_DRIVER      0x02
#define VIRTIO_STATUS_DRIVER_OK   0x04
#define VIRTIO_STATUS_FEATURES_OK 0x08
#define VIRTIO_STATUS_NEEDS_RESET 0x40
#define VIRTIO_STATUS_FAILED      0x80

/* Device feature bits (VIRTIO_F_*).  The device specific ones start at 0. */
#define VIRTIO_F_NOTIFY_ON_EMPTY    (1ULL << 24)
#define VIRTIO_F_ANY_LAYOUT         (1ULL << 27)
#define VIRTIO_F_RING_INDIRECT_DESC (1ULL << 28)
#define VIRTIO_F_RING_EVENT_IDX     (1ULL << 29)
#define VIRTIO_F_VERSION_1          (1ULL << 32)

/* Split virtqueue descriptor flags. */
#define VRING_DESC_F_NEXT     0x01
#define VRING_DESC_F_WRITE    0x02
#define VRING_DESC_F_INDIRECT 0x04

/* Available ring flags. */
#define VRING_AVAIL_F_NO_INTERRUPT 0x0001

/* Used ring flags. */
#define VRING_USED_F_NO_NOTIFY 0x0001

/* ISR (interrupt status) bits. */
#define VIRTIO_ISR_QUEUE  0x01
#define VIRTIO_ISR_CONFIG 0x02

/* PCI capability structure types (the cfg_type of a vendor capability). */
#define VIRTIO_PCI_CAP_COMMON_CFG 1
#define VIRTIO_PCI_CAP_NOTIFY_CFG 2
#define VIRTIO_PCI_CAP_ISR_CFG    3
#define VIRTIO_PCI_CAP_DEVICE_CFG 4
#define VIRTIO_PCI_CAP_PCI_CFG    5

/* The queues a device can have: virtio-scsi uses a control queue, an
   event queue and its request queues. */
#define VIRTIO_MAX_QUEUES 4

/* A split virtqueue. */
typedef struct virtio_queue_t {
    uint16_t num;     /* ring size, a power of two */
    uint16_t max_num; /* the largest ring the device offers */
    uint8_t  enabled;

    /* Where the driver put the three rings.  The legacy interface hands
       them over as a page frame number, the modern one as addresses. */
    uint32_t desc_addr;
    uint32_t avail_addr;
    uint32_t used_addr;

    uint16_t last_avail; /* next available ring entry to look at */
    uint16_t last_used;  /* next used ring entry to write */

    uint16_t avail_flags;
    uint16_t used_flags;

    uint16_t notify_off; /* modern interface: our notify slot */
} virtio_queue_t;

typedef struct virtio_t virtio_t;

/* A chain of descriptors the device is working on.  The cursor walks the
   chain in order, so the front end reads or writes it the way the request
   is laid out (header out, data, status in, and so on). */
typedef struct virtio_chain_t {
    virtio_t *vdev;
    int       queue;

    uint16_t head;    /* first descriptor of the chain */
    uint16_t cur;     /* descriptor the cursor is on */
    uint32_t offset;  /* bytes already moved in the current descriptor */
    uint32_t written; /* bytes the device wrote into the chain */
    uint8_t  valid;
    uint8_t  finished;
} virtio_chain_t;

struct virtio_t {
    /* What the device is, as the guest sees it.  Filled in by the front
       end before virtio_init(). */
    const char *name;
    uint8_t     device_type; /* VIRTIO_ID_* */
    uint8_t     legacy_id;   /* VIRTIO_LEGACY_ID_* */
    uint8_t     revision;
    uint8_t     pci_class; /* 0x00 for most, 0x01 storage, 0x02 network */
    uint8_t     pci_subclass;
    uint16_t    legacy_io_size; /* size of the legacy BAR0 window */
    uint32_t    config_size;    /* size of the device configuration space */
    uint64_t    host_features;  /* the feature bits we offer */
    int         num_queues;

    virtio_queue_t vq[VIRTIO_MAX_QUEUES];

    /* The device specific configuration space.  Both callbacks get the
       offset relative to the start of the device configuration. */
    void (*config_read)(void *priv, uint32_t off, int len, uint32_t *val);
    void (*config_write)(void *priv, uint32_t off, int len, uint32_t val);
    /* A queue was kicked. */
    void (*queue_notify)(void *priv, int queue);
    /* The guest wrote the device status (a reset comes in as 0). */
    void (*status_changed)(void *priv, uint8_t status);
    void *priv;

    /* Transport state. */
    uint8_t       pci_conf[256];
    uint8_t       slot;
    uint8_t       irq_state;
    uint8_t       irq_asserted;
    uint32_t      bar_io;
    uint32_t      bar_mem;
    uint32_t      io_registered;
    mem_mapping_t mmio;

    uint8_t status;
    uint8_t isr;
    uint8_t config_gen;
    uint8_t legacy; /* the driver drives the legacy interface */

    uint16_t queue_select;
    uint8_t  device_feature_select;
    uint8_t  driver_feature_select;
    uint64_t driver_features;
};

/* The transport. */
extern void virtio_init(virtio_t *vdev, const device_t *info, int pci_type);
extern void virtio_close(virtio_t *vdev);
/* Reset the device and the PCI function, as RST# does. */
extern void virtio_pci_reset(virtio_t *vdev);
/* Reset the device itself (the guest wrote zero to the status byte). */
extern void virtio_reset(virtio_t *vdev);
/* Tell the driver the device configuration changed. */
extern void virtio_config_changed(virtio_t *vdev);

/* Queues. */
extern int      virtio_queue_avail(virtio_t *vdev, int queue);
extern uint16_t virtio_queue_size(virtio_t *vdev, int queue);
extern int      virtio_chain_begin(virtio_t *vdev, int queue, virtio_chain_t *chain);
extern uint32_t virtio_chain_read(virtio_chain_t *chain, void *buf, uint32_t len);
extern uint32_t virtio_chain_write(virtio_chain_t *chain, const void *buf, uint32_t len);
extern void     virtio_chain_skip(virtio_chain_t *chain);
extern uint32_t virtio_chain_read_avail(virtio_chain_t *chain);
extern uint32_t virtio_chain_write_avail(virtio_chain_t *chain);
extern void     virtio_chain_end(virtio_chain_t *chain);

extern const device_t virtio_net_device;
extern const device_t virtio_blk_device;
extern const device_t virtio_blk_adapter_device;
extern const device_t virtio_scsi_device;
extern const device_t virtio_rng_device;
extern const device_t virtio_balloon_device;

#endif /*EMU_VIRTIO_H*/
