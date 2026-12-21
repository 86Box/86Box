/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The virtio split virtqueue implementation and the transitional
 *          virtio-pci transport: the legacy (0.9.5) I/O window in BAR0 and
 *          the modern (1.0) configuration structures in BAR4, with the PCI
 *          vendor capability list that points at them.
 *
 *          The device front ends (virtio-net, -blk, -scsi, -rng and
 *          -balloon) only implement the queue engines and their
 *          configuration space; everything about how the guest finds and
 *          drives them is here.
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
#include <86box/dma.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/plat_unused.h>
#include <86box/virtio.h>

#ifdef ENABLE_VIRTIO_LOG
int virtio_do_log = ENABLE_VIRTIO_LOG;

static void
virtio_log(const char *fmt, ...)
{
    va_list ap;

    if (virtio_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define virtio_log(fmt, ...)
#endif

/* Offsets inside the modern BAR4 window.  Each structure sits on a 4 KB
   boundary, as the capabilities below point the driver at them. */
#define VIRTIO_MODERN_COMMON 0x0000
#define VIRTIO_MODERN_ISR    0x1000
#define VIRTIO_MODERN_DEVICE 0x2000
#define VIRTIO_MODERN_NOTIFY 0x3000
#define VIRTIO_MODERN_SIZE   0x4000

/* The notify multiplier: one 4-byte slot per queue. */
#define VIRTIO_NOTIFY_MULT 4

/* The capability list starts here in the PCI configuration space. */
#define VIRTIO_CAP_BASE 0x40

/* Where a legacy driver finds the device configuration space in BAR0. */
#define VIRTIO_LEGACY_CONFIG 0x14

static void virtio_pci_update(virtio_t *vdev);

/* Split virtqueue descriptor. */
typedef struct virtio_desc_t {
    uint32_t addr_lo;
    uint32_t addr_hi;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
} virtio_desc_t;

static void
virtio_phys_read(uint32_t addr, void *buf, uint32_t len)
{
    /* The emulated machines have a 32-bit physical address space, so the
       upper halves of the descriptor addresses are ignored. */
    dma_bm_read(addr, (uint8_t *) buf, len, 4);
}

static void
virtio_phys_write(uint32_t addr, const void *buf, uint32_t len)
{
    dma_bm_write(addr, (const uint8_t *) buf, len, 4);
}

static uint16_t
virtio_readw(uint32_t addr)
{
    uint16_t val = 0;

    virtio_phys_read(addr, &val, 2);

    return val;
}

static void
virtio_writew(uint32_t addr, uint16_t val)
{
    virtio_phys_write(addr, &val, 2);
}

static void
virtio_writel(uint32_t addr, uint32_t val)
{
    virtio_phys_write(addr, &val, 4);
}

/* The interrupt: edge-triggered on the PCI INTx the card is wired to. */
static void
virtio_update_irq(virtio_t *vdev)
{
    uint8_t level;

    /* A driver that has not finished setting the device up gets no
       interrupts, and a reset drops the line. */
    level = !!(vdev->isr && (vdev->status & VIRTIO_STATUS_DRIVER_OK));

    if (level == vdev->irq_asserted)
        return;

    vdev->irq_asserted = level;
    virtio_log("%s: IRQ %s\n", vdev->name, level ? "asserted" : "released");
    pci_irq(vdev->slot, PCI_INTA, 0, level, &vdev->irq_state);
}

static void
virtio_raise(virtio_t *vdev)
{
    if (!(vdev->status & VIRTIO_STATUS_DRIVER_OK))
        return;

    vdev->isr |= VIRTIO_ISR_QUEUE;
    virtio_update_irq(vdev);
}

void
virtio_config_changed(virtio_t *vdev)
{
    vdev->config_gen++;

    if (!(vdev->status & VIRTIO_STATUS_DRIVER_OK))
        return;

    vdev->isr |= VIRTIO_ISR_CONFIG;
    virtio_update_irq(vdev);
}

/* The legacy interface hands the rings over as a page frame number: the
   descriptor table starts there, the available ring follows it and the
   used ring starts on the next page, as 0.9.5 has it. */
static void
virtio_legacy_set_pfn(virtio_t *vdev, int queue, uint32_t pfn)
{
    virtio_queue_t *vq = &vdev->vq[queue];
    uint32_t        base;

    if (pfn == 0) {
        vq->enabled = 0;
        return;
    }

    base = pfn << 12;

    vq->desc_addr  = base;
    vq->avail_addr = vq->desc_addr + (uint32_t) vq->num * (uint32_t) sizeof(virtio_desc_t);
    vq->used_addr  = (vq->avail_addr + 6 + (uint32_t) vq->num * 2 + 0xfff) & ~0xfff;
    vq->last_avail = 0;
    vq->last_used  = 0;
    vq->enabled    = 1;

    virtio_log("%s: legacy queue %i: %i entries at %08X, avail %08X, used %08X\n",
               vdev->name, queue, vq->num, vq->desc_addr, vq->avail_addr, vq->used_addr);
}

int
virtio_queue_avail(virtio_t *vdev, int queue)
{
    virtio_queue_t *vq;
    uint16_t        avail_idx;

    if ((queue < 0) || (queue >= vdev->num_queues))
        return 0;

    vq = &vdev->vq[queue];
    if (!vq->enabled)
        return 0;

    avail_idx = virtio_readw(vq->avail_addr + 2);

    return (uint16_t) (avail_idx - vq->last_avail);
}

uint16_t
virtio_queue_size(virtio_t *vdev, int queue)
{
    if ((queue < 0) || (queue >= vdev->num_queues))
        return 0;

    return vdev->vq[queue].num;
}

static void
virtio_desc_get(virtio_t *vdev, virtio_queue_t *vq, uint16_t index, virtio_desc_t *desc)
{
    virtio_phys_read(vq->desc_addr + (uint32_t) index * (uint32_t) sizeof(virtio_desc_t),
                     desc, sizeof(virtio_desc_t));
}

/* Add an entry to the used ring and let the driver know. */
static void
virtio_queue_used(virtio_t *vdev, virtio_queue_t *vq, uint16_t head, uint32_t len)
{
    uint32_t slot = vq->used_addr + 4 + (uint32_t) (vq->last_used & (vq->num - 1)) * 8;

    /* The used ring element is a 32-bit id and a 32-bit length; writing only
       the low halves would report a truncated length for any transfer of
       64K or more and would leave the upper halves to whatever the driver
       happened to leave in the ring. */
    virtio_writel(slot, head);
    virtio_writel(slot + 4, len);

    vq->last_used++;
    virtio_writew(vq->used_addr + 2, vq->last_used);

    /* The driver may say it does not want to be told about this queue for
       a while; the flag is in the available ring. */
    vq->avail_flags = virtio_readw(vq->avail_addr);

    if (!(vq->avail_flags & VRING_AVAIL_F_NO_INTERRUPT))
        virtio_raise(vdev);
}

int
virtio_chain_begin(virtio_t *vdev, int queue, virtio_chain_t *chain)
{
    virtio_queue_t *vq;
    uint16_t        avail_idx;
    uint16_t        head;

    memset(chain, 0, sizeof(virtio_chain_t));

    if ((queue < 0) || (queue >= vdev->num_queues))
        return 0;

    vq = &vdev->vq[queue];
    if (!vq->enabled)
        return 0;

    avail_idx = virtio_readw(vq->avail_addr + 2);
    if (avail_idx == vq->last_avail)
        return 0;

    head = virtio_readw(vq->avail_addr + 4 + (uint32_t) (vq->last_avail & (vq->num - 1)) * 2);
    vq->last_avail++;

    if (head >= vq->num) {
        virtio_log("%s: queue %i: available head %i out of range\n", vdev->name, queue, head);
        return 0;
    }

    chain->vdev    = vdev;
    chain->queue   = queue;
    chain->head    = head;
    chain->cur     = head;
    chain->offset  = 0;
    chain->written = 0;
    chain->valid   = 1;

    return 1;
}

uint32_t
virtio_chain_read(virtio_chain_t *chain, void *buf, uint32_t len)
{
    virtio_t       *vdev = chain->vdev;
    virtio_queue_t *vq   = &vdev->vq[chain->queue];
    virtio_desc_t   desc;
    uint8_t        *p    = (uint8_t *) buf;
    uint32_t        done = 0;
    uint32_t        chunk;
    int             guard;

    if (!chain->valid)
        return 0;

    /* A chain can hold no more descriptors than the ring has. */
    for (guard = 0; (done < len) && (guard <= vq->num); guard++) {
        virtio_desc_get(vdev, vq, chain->cur, &desc);

        /* A buffer the device may write is not one to read a request
           from; the chain is laid out wrong, so stop here. */
        if (desc.flags & VRING_DESC_F_WRITE) {
            chain->valid = 0;
            break;
        }

        if (chain->offset < desc.len) {
            chunk = desc.len - chain->offset;
            if (chunk > (len - done))
                chunk = len - done;

            virtio_phys_read(desc.addr_lo + chain->offset, p + done, chunk);
            chain->offset += chunk;
            done += chunk;
        }

        if (chain->offset >= desc.len) {
            if (!(desc.flags & VRING_DESC_F_NEXT)) {
                /* The chain ends here.  That is only a broken chain if more
                   was asked for than it holds; a request that ends exactly
                   on the last descriptor is perfectly normal. */
                if (done < len)
                    chain->valid = 0;
                break;
            }

            chain->cur    = desc.next;
            chain->offset = 0;
        }
    }

    return done;
}

/* Move the cursor to the next descriptor, dropping whatever is left in the
   one it is on.  A driver may leave padding after a request header (QEMU
   carries a workaround for the same thing); the payload of such a request
   starts at the next descriptor, not right after the header. */
void
virtio_chain_skip(virtio_chain_t *chain)
{
    virtio_t       *vdev = chain->vdev;
    virtio_queue_t *vq   = &vdev->vq[chain->queue];
    virtio_desc_t   desc;

    if (!chain->valid)
        return;

    virtio_desc_get(vdev, vq, chain->cur, &desc);

    if (!(desc.flags & VRING_DESC_F_NEXT)) {
        chain->offset = desc.len;
        return;
    }

    chain->cur    = desc.next;
    chain->offset = 0;
}

/* How much room the rest of the chain gives the device to write into. */
static uint32_t
virtio_chain_avail(virtio_chain_t *chain, int writable)
{
    virtio_t       *vdev = chain->vdev;
    virtio_queue_t *vq   = &vdev->vq[chain->queue];
    virtio_desc_t   desc;
    uint16_t        cur   = chain->cur;
    uint32_t        off   = chain->offset;
    uint32_t        total = 0;
    int             guard;

    if (!chain->valid)
        return 0;

    for (guard = 0; guard <= vq->num; guard++) {
        virtio_desc_get(vdev, vq, cur, &desc);

        if (!!(desc.flags & VRING_DESC_F_WRITE) == writable) {
            if (off < desc.len)
                total += desc.len - off;
        }

        if (!(desc.flags & VRING_DESC_F_NEXT))
            break;

        cur = desc.next;
        off = 0;
    }

    return total;
}

/* How many bytes of request the rest of the chain still holds. */
uint32_t
virtio_chain_read_avail(virtio_chain_t *chain)
{
    return virtio_chain_avail(chain, 0);
}

/* How much room the rest of the chain gives the device to write into. */
uint32_t
virtio_chain_write_avail(virtio_chain_t *chain)
{
    return virtio_chain_avail(chain, 1);
}

uint32_t
virtio_chain_write(virtio_chain_t *chain, const void *buf, uint32_t len)
{
    virtio_t       *vdev = chain->vdev;
    virtio_queue_t *vq   = &vdev->vq[chain->queue];
    virtio_desc_t   desc;
    const uint8_t  *p    = (const uint8_t *) buf;
    uint32_t        done = 0;
    uint32_t        chunk;
    int             guard;

    if (!chain->valid)
        return 0;

    for (guard = 0; (done < len) && (guard <= vq->num); guard++) {
        virtio_desc_get(vdev, vq, chain->cur, &desc);

        /* Writing into a buffer the driver meant us to read is a chain
           laid out wrong; stop rather than corrupt the request. */
        if (!(desc.flags & VRING_DESC_F_WRITE)) {
            chain->valid = 0;
            break;
        }

        if (chain->offset < desc.len) {
            chunk = desc.len - chain->offset;
            if (chunk > (len - done))
                chunk = len - done;

            virtio_phys_write(desc.addr_lo + chain->offset, p + done, chunk);
            chain->offset += chunk;
            chain->written += chunk;
            done += chunk;
        }

        if (chain->offset >= desc.len) {
            if (!(desc.flags & VRING_DESC_F_NEXT)) {
                /* As in virtio_chain_read: running out of chain is only an
                   error when the caller wanted more than it holds. */
                if (done < len)
                    chain->valid = 0;
                break;
            }

            chain->cur    = desc.next;
            chain->offset = 0;
        }
    }

    return done;
}

void
virtio_chain_end(virtio_chain_t *chain)
{
    virtio_t       *vdev = chain->vdev;
    virtio_queue_t *vq   = &vdev->vq[chain->queue];

    if (chain->finished)
        return;

    chain->finished = 1;
    virtio_queue_used(vdev, vq, chain->head, chain->written);
}

/*--- The legacy (0.9.5) interface in BAR0 ------------------------------*/

static uint32_t
virtio_legacy_read(virtio_t *vdev, uint32_t off, int len)
{
    uint32_t val = 0;

    switch (off) {
        case 0x00 ... 0x03: /* device features */
            val = (uint32_t) (vdev->host_features >> (off * 8));
            break;

        case 0x04 ... 0x07: /* guest features */
            val = (uint32_t) (vdev->driver_features >> (off * 8));
            break;

        case 0x08 ... 0x0b: /* queue address (page frame number) */
            {
                uint32_t pfn = 0;

                if (vdev->queue_select < vdev->num_queues) {
                    const virtio_queue_t *vq = &vdev->vq[vdev->queue_select];

                    if (vq->enabled)
                        pfn = vq->desc_addr >> 12;
                }
                val = (uint32_t) (pfn >> (off * 8));
            }
            break;

        case 0x0c: /* queue size */
        case 0x0d:
            if (vdev->queue_select < vdev->num_queues) {
                uint16_t num = vdev->vq[vdev->queue_select].num;

                val = (uint32_t) (num >> ((off - 0x0c) * 8));
            }
            break;

        case 0x0e: /* queue select */
        case 0x0f:
            val = (uint32_t) (vdev->queue_select >> ((off - 0x0e) * 8));
            break;

        case 0x10: /* queue notify */
        case 0x11:
            val = 0;
            break;

        case 0x12: /* device status */
            val = vdev->status;
            break;

        case 0x13: /* ISR, reading clears it */
            val       = vdev->isr;
            vdev->isr = 0;
            virtio_update_irq(vdev);
            break;

        default:
            if ((off >= VIRTIO_LEGACY_CONFIG) && vdev->config_read && (off < (VIRTIO_LEGACY_CONFIG + vdev->config_size))) {
                uint32_t cfg = 0;

                vdev->config_read(vdev->priv, off - VIRTIO_LEGACY_CONFIG, len, &cfg);
                val = cfg;
            }
            break;
    }

    return val;
}

static void
virtio_legacy_write(virtio_t *vdev, uint32_t off, int len, uint32_t val)
{
    switch (off) {
        case 0x04: /* guest features, 32 bits */
        case 0x05:
        case 0x06:
        case 0x07:
            {
                uint32_t shift = (off - 0x04) * 8;
                uint64_t mask  = (uint64_t) 0xff << shift;

                vdev->driver_features = (vdev->driver_features & ~mask) | (((uint64_t) (val & 0xff)) << shift);
            }
            break;

        case 0x08: /* queue address (page frame number), 32 bits */
        case 0x09:
        case 0x0a:
        case 0x0b:
            {
                virtio_queue_t *vq;
                uint32_t        pfn;

                if (vdev->queue_select >= vdev->num_queues)
                    break;

                vq  = &vdev->vq[vdev->queue_select];
                pfn = vq->enabled ? (vq->desc_addr >> 12) : 0;

                pfn &= ~(0xffu << ((off - 0x08) * 8));
                pfn |= ((val & 0xff) << ((off - 0x08) * 8));

                /* The driver writes the frame number in one 32-bit go, but
                   a byte-wise one ends with the same value. */
                virtio_legacy_set_pfn(vdev, vdev->queue_select, pfn);
            }
            break;

        case 0x0e: /* queue select */
        case 0x0f:
            vdev->queue_select &= (uint16_t) ~(0xff << ((off - 0x0e) * 8));
            vdev->queue_select |= (uint16_t) ((val & 0xff) << ((off - 0x0e) * 8));
            break;

        case 0x10: /* queue notify */
            vdev->legacy = 1;

            /* The value written is the queue that was kicked, in the low
               byte.  A 16-bit write arrives here as two byte writes (0x10
               and 0x11), and the high byte is *not* a queue number of its
               own: acting on it would kick queue 0 - the control queue of a
               virtio-scsi device - on every notification.  QEMU ignores
               writes to 0x11 the same way. */
            if (val < (uint32_t) vdev->num_queues)
                vdev->queue_notify(vdev->priv, (int) (val & 0xff));
            break;

        case 0x11: /* high byte of the notify register: nothing to do */
            break;

        case 0x12: /* device status */
            vdev->status = val & 0xff;

            if (!vdev->status)
                virtio_reset(vdev);
            else if (vdev->status_changed)
                vdev->status_changed(vdev->priv, vdev->status);

            virtio_update_irq(vdev);
            break;

        default:
            if ((off >= VIRTIO_LEGACY_CONFIG) && vdev->config_write && (off < (VIRTIO_LEGACY_CONFIG + vdev->config_size)))
                vdev->config_write(vdev->priv, off - VIRTIO_LEGACY_CONFIG, len, val);
            break;
    }
}

static uint8_t
virtio_io_inb(uint16_t port, void *priv)
{
    virtio_t *vdev = (virtio_t *) priv;

    return (uint8_t) virtio_legacy_read(vdev, port - vdev->bar_io, 1);
}

static uint16_t
virtio_io_inw(uint16_t port, void *priv)
{
    uint16_t val;

    val = (uint16_t) virtio_io_inb(port, priv);
    val |= (uint16_t) ((uint16_t) virtio_io_inb(port + 1, priv) << 8);

    return val;
}

static uint32_t
virtio_io_inl(uint16_t port, void *priv)
{
    uint32_t val;

    val = (uint32_t) virtio_io_inw(port, priv);
    val |= (uint32_t) ((uint32_t) virtio_io_inw(port + 2, priv) << 16);

    return val;
}

/* The legacy registers are bytes: split the wider accesses so that each
   byte register is written on its own, the way the guest wrote it. */
static void
virtio_io_outb(uint16_t port, uint8_t val, void *priv)
{
    virtio_t *vdev = (virtio_t *) priv;

    virtio_legacy_write(vdev, port - vdev->bar_io, 1, val);
}

static void
virtio_io_outw(uint16_t port, uint16_t val, void *priv)
{
    virtio_io_outb(port, val & 0xff, priv);
    virtio_io_outb(port + 1, (val >> 8) & 0xff, priv);
}

static void
virtio_io_outl(uint16_t port, uint32_t val, void *priv)
{
    virtio_io_outw(port, val & 0xffff, priv);
    virtio_io_outw(port + 2, (val >> 16) & 0xffff, priv);
}

/*--- The modern (1.0) interface in BAR4 --------------------------------*/

/* The modern configuration structures are byte addresses into 32, 16 and
   64-bit registers, so a read or a write of any width is a byte at a time. */
static uint32_t
virtio_common_read(virtio_t *vdev, uint32_t off)
{
    const virtio_queue_t *vq = NULL;

    if (vdev->queue_select < vdev->num_queues)
        vq = &vdev->vq[vdev->queue_select];

    if (off < 0x10) {
        uint32_t reg;

        switch (off & ~3u) {
            case 0x00:
                reg = vdev->device_feature_select;
                break;
            case 0x04:
                reg = (vdev->device_feature_select & 1)
                    ? (uint32_t) (vdev->host_features >> 32)
                    : (uint32_t) vdev->host_features;
                break;
            case 0x08:
                reg = vdev->driver_feature_select;
                break;
            case 0x0c:
                reg = (vdev->driver_feature_select & 1)
                    ? (uint32_t) (vdev->driver_features >> 32)
                    : (uint32_t) vdev->driver_features;
                break;
            default:
                return 0;
        }

        return (reg >> ((off & 3) * 8)) & 0xff;
    }

    if (off < 0x20) {
        uint16_t reg;

        switch (off & ~1u) {
            case 0x10: /* MSI-X configuration vector: none */
                reg = 0xffff;
                break;
            case 0x12:
                reg = (uint16_t) vdev->num_queues;
                break;
            case 0x14: /* status, then the configuration generation */
                return (off == 0x14) ? vdev->status : vdev->config_gen;
            case 0x16:
                reg = vdev->queue_select;
                break;
            case 0x18:
                reg = vq ? vq->num : 0;
                break;
            case 0x1a: /* queue MSI-X vector: none */
                reg = 0xffff;
                break;
            case 0x1c:
                reg = vq ? vq->enabled : 0;
                break;
            case 0x1e:
                reg = vq ? vq->notify_off : 0;
                break;
            default:
                return 0;
        }

        return (reg >> ((off & 1) * 8)) & 0xff;
    }

    {
        uint64_t reg;

        switch (off & ~7u) {
            case 0x20:
                reg = vq ? vq->desc_addr : 0;
                break;
            case 0x28:
                reg = vq ? vq->avail_addr : 0;
                break;
            case 0x30:
                reg = vq ? vq->used_addr : 0;
                break;
            default:
                return 0;
        }

        return (uint8_t) (reg >> ((off & 7) * 8));
    }
}

static void
virtio_common_write(virtio_t *vdev, uint32_t off, uint8_t val)
{
    virtio_queue_t *vq = NULL;

    if (vdev->queue_select < vdev->num_queues)
        vq = &vdev->vq[vdev->queue_select];

    if (off < 0x10) {
        uint64_t *reg  = NULL;
        int       word = 0;
        uint8_t   select;

        switch (off & ~3u) {
            case 0x00:
                if ((off & 3) == 0)
                    vdev->device_feature_select = val;
                return;
            case 0x08:
                if ((off & 3) == 0)
                    vdev->driver_feature_select = val;
                return;
            case 0x0c:
                select = vdev->driver_feature_select & 1;
                reg    = &vdev->driver_features;
                word   = select ? 1 : 0;
                break;
            default:
                return;
        }

        {
            int shift = word * 32 + (int) ((off & 3) * 8);

            *reg &= ~((uint64_t) 0xff << shift);
            *reg |= (uint64_t) val << shift;
        }

        return;
    }

    if (off < 0x20) {
        uint16_t reg16;

        switch (off & ~1u) {
            case 0x14:
                if (off != 0x14)
                    return;

                vdev->status = val;

                if (!vdev->status)
                    virtio_reset(vdev);
                else if (vdev->status_changed)
                    vdev->status_changed(vdev->priv, vdev->status);

                virtio_update_irq(vdev);
                return;

            case 0x16:
                if ((off & 1) == 0)
                    vdev->queue_select = val;
                else
                    vdev->queue_select = (uint16_t) ((vdev->queue_select & 0xff) | ((uint16_t) val << 8));
                return;

            case 0x18: /* queue size */
                if (vq == NULL)
                    return;

                reg16 = vq->num;
                break;

            case 0x1c: /* queue enable */
                if (vq == NULL)
                    return;

                reg16 = vq->enabled;
                break;

            default:
                return;
        }

        if ((off & 1) == 0)
            reg16 = (uint16_t) ((reg16 & 0xff00) | val);
        else
            reg16 = (uint16_t) ((reg16 & 0x00ff) | ((uint16_t) val << 8));

        if ((off & ~1u) == 0x18) {
            /* The driver may ask for a smaller ring, which must still be a
               power of two. */
            if ((reg16 > 0) && !(reg16 & (reg16 - 1)) && (reg16 <= vq->max_num))
                vq->num = reg16;
        } else {
            if (reg16 && !vq->enabled) {
                vq->last_avail = 0;
                vq->last_used  = 0;
            }

            vq->enabled = !!reg16;
        }

        return;
    }

    if (vq != NULL) {
        uint32_t *addr;

        switch (off & ~7u) {
            case 0x20:
                addr = &vq->desc_addr;
                break;
            case 0x28:
                addr = &vq->avail_addr;
                break;
            case 0x30:
                addr = &vq->used_addr;
                break;
            default:
                return;
        }

        if ((off & 7) < 4) {
            int shift = (int) ((off & 3) * 8);

            *addr &= ~(0xffu << shift);
            *addr |= (uint32_t) val << shift;
        }
    }
}

static uint8_t
virtio_mmio_readb(uint32_t addr, void *priv)
{
    virtio_t *vdev = (virtio_t *) priv;
    uint32_t  off  = addr - vdev->bar_mem;

    switch (off & 0xf000) {
        case VIRTIO_MODERN_COMMON:
            return (uint8_t) virtio_common_read(vdev, off);

        case VIRTIO_MODERN_ISR:
            {
                uint8_t isr = vdev->isr;

                vdev->isr = 0;
                virtio_update_irq(vdev);
                return isr;
            }

        case VIRTIO_MODERN_DEVICE:
            if (vdev->config_read && ((off - VIRTIO_MODERN_DEVICE) < vdev->config_size)) {
                uint32_t val = 0;

                vdev->config_read(vdev->priv, off - VIRTIO_MODERN_DEVICE, 1, &val);
                return (uint8_t) val;
            }
            return 0;

        default:
            return 0;
    }
}

static uint16_t
virtio_mmio_readw(uint32_t addr, void *priv)
{
    virtio_t *vdev = (virtio_t *) priv;
    uint32_t  off  = addr - vdev->bar_mem;

    switch (off & 0xf000) {
        case VIRTIO_MODERN_COMMON:
            return (uint16_t) (virtio_common_read(vdev, off) | (virtio_common_read(vdev, off + 1) << 8));

        case VIRTIO_MODERN_DEVICE:
            if (vdev->config_read && ((off - VIRTIO_MODERN_DEVICE) < vdev->config_size)) {
                uint32_t val = 0;

                vdev->config_read(vdev->priv, off - VIRTIO_MODERN_DEVICE, 2, &val);
                return (uint16_t) val;
            }
            return 0;

        default:
            return 0;
    }
}

static uint32_t
virtio_mmio_readl(uint32_t addr, void *priv)
{
    virtio_t *vdev = (virtio_t *) priv;
    uint32_t  off  = addr - vdev->bar_mem;

    switch (off & 0xf000) {
        case VIRTIO_MODERN_COMMON:
            return virtio_common_read(vdev, off) | (virtio_common_read(vdev, off + 1) << 8) | (virtio_common_read(vdev, off + 2) << 16) | (virtio_common_read(vdev, off + 3) << 24);

        case VIRTIO_MODERN_DEVICE:
            if (vdev->config_read && ((off - VIRTIO_MODERN_DEVICE) < vdev->config_size)) {
                uint32_t val = 0;

                vdev->config_read(vdev->priv, off - VIRTIO_MODERN_DEVICE, 4, &val);
                return val;
            }
            return 0;

        default:
            return 0;
    }
}

static void
virtio_mmio_writeb(uint32_t addr, uint8_t val, void *priv)
{
    virtio_t *vdev = (virtio_t *) priv;
    uint32_t  off  = addr - vdev->bar_mem;

    switch (off & 0xf000) {
        case VIRTIO_MODERN_COMMON:
            virtio_common_write(vdev, off, val);
            break;

        case VIRTIO_MODERN_NOTIFY:
            /* The driver writes the queue index; the slot it lands in says
               which queue it is, the value is only a hint. */
            {
                int queue = (off - VIRTIO_MODERN_NOTIFY) / VIRTIO_NOTIFY_MULT;

                if (queue < vdev->num_queues)
                    vdev->queue_notify(vdev->priv, queue);
            }
            break;

        case VIRTIO_MODERN_DEVICE:
            if (vdev->config_write && ((off - VIRTIO_MODERN_DEVICE) < vdev->config_size))
                vdev->config_write(vdev->priv, off - VIRTIO_MODERN_DEVICE, 1, val);
            break;

        default:
            break;
    }
}

static void
virtio_mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    virtio_t *vdev = (virtio_t *) priv;
    uint32_t  off  = addr - vdev->bar_mem;

    switch (off & 0xf000) {
        case VIRTIO_MODERN_COMMON:
            virtio_common_write(vdev, off, val & 0xff);
            virtio_common_write(vdev, off + 1, (val >> 8) & 0xff);
            break;

        case VIRTIO_MODERN_NOTIFY:
            {
                int queue = (off - VIRTIO_MODERN_NOTIFY) / VIRTIO_NOTIFY_MULT;

                if (queue < vdev->num_queues)
                    vdev->queue_notify(vdev->priv, queue);
            }
            break;

        case VIRTIO_MODERN_DEVICE:
            if (vdev->config_write && ((off - VIRTIO_MODERN_DEVICE) < vdev->config_size))
                vdev->config_write(vdev->priv, off - VIRTIO_MODERN_DEVICE, 2, val);
            break;

        default:
            break;
    }
}

static void
virtio_mmio_writel(uint32_t addr, uint32_t val, void *priv)
{
    virtio_t *vdev = (virtio_t *) priv;
    uint32_t  off  = addr - vdev->bar_mem;

    switch (off & 0xf000) {
        case VIRTIO_MODERN_COMMON:
            for (int i = 0; i < 4; i++)
                virtio_common_write(vdev, off + i, (val >> (i * 8)) & 0xff);
            break;

        case VIRTIO_MODERN_NOTIFY:
            {
                int queue = (off - VIRTIO_MODERN_NOTIFY) / VIRTIO_NOTIFY_MULT;

                if (queue < vdev->num_queues)
                    vdev->queue_notify(vdev->priv, queue);
            }
            break;

        case VIRTIO_MODERN_DEVICE:
            if (vdev->config_write && ((off - VIRTIO_MODERN_DEVICE) < vdev->config_size))
                vdev->config_write(vdev->priv, off - VIRTIO_MODERN_DEVICE, 4, val);
            break;

        default:
            break;
    }
}

/*--- PCI configuration space ------------------------------------------*/

/* One vendor specific capability (the PCI SIG "vendor specific" ID, 0x09):
   a bar, an offset into it and a length. */
static void
virtio_cap(uint8_t *conf, uint8_t pos, uint8_t next, uint8_t type, uint8_t bar,
           uint32_t offset, uint32_t length)
{
    conf[pos + 0]  = 0x09;
    conf[pos + 1]  = next;
    conf[pos + 2]  = 16;
    conf[pos + 3]  = type;
    conf[pos + 4]  = bar;
    conf[pos + 5]  = 0;
    conf[pos + 6]  = 0;
    conf[pos + 7]  = 0;
    conf[pos + 8]  = (uint8_t) offset;
    conf[pos + 9]  = (uint8_t) (offset >> 8);
    conf[pos + 10] = (uint8_t) (offset >> 16);
    conf[pos + 11] = (uint8_t) (offset >> 24);
    conf[pos + 12] = (uint8_t) length;
    conf[pos + 13] = (uint8_t) (length >> 8);
    conf[pos + 14] = (uint8_t) (length >> 16);
    conf[pos + 15] = (uint8_t) (length >> 24);
}

static void
virtio_pci_bars(virtio_t *vdev)
{
    if ((vdev->pci_conf[0x04] & PCI_COMMAND_L_IO) && (vdev->bar_io != 0)) {
        if (vdev->io_registered != vdev->bar_io) {
            if (vdev->io_registered != 0)
                io_removehandler(vdev->io_registered, vdev->legacy_io_size,
                                 virtio_io_inb, virtio_io_inw, virtio_io_inl,
                                 virtio_io_outb, virtio_io_outw, virtio_io_outl, vdev);

            io_sethandler(vdev->bar_io, vdev->legacy_io_size,
                          virtio_io_inb, virtio_io_inw, virtio_io_inl,
                          virtio_io_outb, virtio_io_outw, virtio_io_outl, vdev);
            vdev->io_registered = vdev->bar_io;
        }
    } else if (vdev->io_registered != 0) {
        io_removehandler(vdev->io_registered, vdev->legacy_io_size,
                         virtio_io_inb, virtio_io_inw, virtio_io_inl,
                         virtio_io_outb, virtio_io_outw, virtio_io_outl, vdev);
        vdev->io_registered = 0;
    }

    if ((vdev->pci_conf[0x04] & PCI_COMMAND_L_MEM) && (vdev->bar_mem != 0))
        mem_mapping_set_addr(&vdev->mmio, vdev->bar_mem, VIRTIO_MODERN_SIZE);
    else
        mem_mapping_disable(&vdev->mmio);
}

/* The PCI device ID of a transitional device: 0x1000 plus the legacy 0.9.5
   device number, which is what a BIOS or a legacy-only driver keys off.
   The subsystem device ID carries the virtio 1.0 type instead. */
static uint16_t
virtio_pci_device_id(const virtio_t *vdev)
{
    return VIRTIO_PCI_LEGACY_ID + vdev->legacy_id;
}

static uint8_t
virtio_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    virtio_t *vdev = (virtio_t *) priv;

    switch (addr) {
        case 0x00:
            return VIRTIO_PCI_VENDOR_ID & 0xff;
        case 0x01:
            return VIRTIO_PCI_VENDOR_ID >> 8;
        case 0x02:
            return virtio_pci_device_id(vdev) & 0xff;
        case 0x03:
            return virtio_pci_device_id(vdev) >> 8;
        case 0x04 ... 0x05:
        case 0x06 ... 0x07:
        case 0x0c ... 0x0d:
        case 0x2c ... 0x2f:
        case 0x3c ... 0x3f:
            return vdev->pci_conf[addr];
        case 0x08:
            return vdev->revision;
        case 0x09:
            return 0x00;
        case 0x0a:
            return vdev->pci_subclass;
        case 0x0b:
            return vdev->pci_class;
        case 0x0e:
            return 0x00;
        case 0x10 ... 0x13: /* legacy I/O BAR, the low bit says I/O */
            return ((vdev->bar_io | 0x01) >> ((addr - 0x10) * 8)) & 0xff;
        case 0x20 ... 0x23: /* modern memory BAR */
            return (vdev->bar_mem >> ((addr - 0x20) * 8)) & 0xff;
        default:
            return vdev->pci_conf[addr & 0xff];
    }
}

static void
virtio_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    virtio_t *vdev = (virtio_t *) priv;
    uint32_t  shift;

    switch (addr) {
        case 0x04:
        case 0x05:
            vdev->pci_conf[addr] = val;
            virtio_pci_bars(vdev);
            break;

        case 0x0c:
        case 0x0d:
            vdev->pci_conf[addr] = val;
            break;

        case 0x10 ... 0x13: /* legacy I/O BAR, byte becomes of the address */
            shift = (addr - 0x10) * 8;
            vdev->bar_io &= ~(0xffu << shift);
            vdev->bar_io |= ((uint32_t) val << shift);
            /* The low bits are the window's own, the driver reads them as
               zero and the size mask says what it is. */
            vdev->bar_io &= ~(uint32_t) (vdev->legacy_io_size - 1);
            virtio_pci_bars(vdev);
            break;

        case 0x20 ... 0x23: /* modern memory BAR */
            shift = (addr - 0x20) * 8;
            vdev->bar_mem &= ~(0xffu << shift);
            vdev->bar_mem |= ((uint32_t) val << shift);
            vdev->bar_mem &= ~(uint32_t) (VIRTIO_MODERN_SIZE - 1);
            virtio_pci_bars(vdev);
            break;

        case 0x3c:
            vdev->pci_conf[addr] = val;
            break;

        default:
            break;
    }
}

static void
virtio_pci_update(virtio_t *vdev)
{
    memset(vdev->pci_conf, 0x00, sizeof(vdev->pci_conf));

    vdev->pci_conf[0x06] = PCI_STATUS_L_CAPAB | PCI_STATUS_L_FAST_B2B;
    vdev->pci_conf[0x07] = PCI_STATUS_H_DEVSEL;
    vdev->pci_conf[0x0e] = 0x00; /* single function, header type 0 */
    vdev->pci_conf[0x2c] = VIRTIO_PCI_VENDOR_ID & 0xff;
    vdev->pci_conf[0x2d] = VIRTIO_PCI_VENDOR_ID >> 8;
    /* For a transitional device the subsystem device ID is the virtio 1.0
       device type, which is what the driver takes it for; the PCI device ID
       above is the legacy number, and the 0x1040 range of PCI device IDs is
       only for modern-only ones. */
    vdev->pci_conf[0x2e] = vdev->device_type;
    vdev->pci_conf[0x2f] = 0x00;
    vdev->pci_conf[0x34] = VIRTIO_CAP_BASE;
    vdev->pci_conf[0x3d] = PCI_INTA;
    vdev->pci_conf[0x3e] = 0x01;
    vdev->pci_conf[0x3f] = 0x00;

    /* The modern structures: common, notify, ISR and device, in that
       order, each pointing into BAR4. */
    virtio_cap(vdev->pci_conf, VIRTIO_CAP_BASE, VIRTIO_CAP_BASE + 16,
               VIRTIO_PCI_CAP_COMMON_CFG, 4, VIRTIO_MODERN_COMMON, 0x1000);
    virtio_cap(vdev->pci_conf, VIRTIO_CAP_BASE + 16, VIRTIO_CAP_BASE + 36,
               VIRTIO_PCI_CAP_NOTIFY_CFG, 4, VIRTIO_MODERN_NOTIFY, 0x1000);
    /* The notify capability carries the multiplier the driver needs. */
    vdev->pci_conf[VIRTIO_CAP_BASE + 18] = 20;
    vdev->pci_conf[VIRTIO_CAP_BASE + 32] = VIRTIO_NOTIFY_MULT;
    vdev->pci_conf[VIRTIO_CAP_BASE + 33] = 0;
    vdev->pci_conf[VIRTIO_CAP_BASE + 34] = 0;
    vdev->pci_conf[VIRTIO_CAP_BASE + 35] = 0;
    virtio_cap(vdev->pci_conf, VIRTIO_CAP_BASE + 36, VIRTIO_CAP_BASE + 52,
               VIRTIO_PCI_CAP_ISR_CFG, 4, VIRTIO_MODERN_ISR, 0x1000);
    virtio_cap(vdev->pci_conf, VIRTIO_CAP_BASE + 52, 0,
               VIRTIO_PCI_CAP_DEVICE_CFG, 4, VIRTIO_MODERN_DEVICE, vdev->config_size);
}

void
virtio_reset(virtio_t *vdev)
{
    virtio_log("%s: reset\n", vdev->name);

    vdev->status                = 0;
    vdev->isr                   = 0;
    vdev->config_gen            = 0;
    vdev->legacy                = 0;
    vdev->driver_features       = 0;
    vdev->device_feature_select = 0;
    vdev->driver_feature_select = 0;
    vdev->queue_select          = 0;

    for (int i = 0; i < VIRTIO_MAX_QUEUES; i++) {
        virtio_queue_t *vq = &vdev->vq[i];

        vq->enabled     = 0;
        vq->num         = vq->max_num;
        vq->desc_addr   = 0;
        vq->avail_addr  = 0;
        vq->used_addr   = 0;
        vq->last_avail  = 0;
        vq->last_used   = 0;
        vq->avail_flags = 0;
        vq->used_flags  = 0;
        vq->notify_off  = (uint16_t) i;
    }

    vdev->irq_asserted = 0;
    virtio_update_irq(vdev);
}

/* RST#: the PCI function goes back to its power-on state as well, BARs and
   the command register included, and something has to put it back. */
void
virtio_pci_reset(virtio_t *vdev)
{
    virtio_pci_update(vdev);

    vdev->bar_io  = 0;
    vdev->bar_mem = 0;
    virtio_pci_bars(vdev);

    virtio_reset(vdev);
}

void
virtio_init(virtio_t *vdev, const device_t *info, int pci_type)
{
    for (int i = 0; i < VIRTIO_MAX_QUEUES; i++) {
        if (!vdev->vq[i].max_num)
            vdev->vq[i].max_num = vdev->vq[i].num ? vdev->vq[i].num : 128;
        vdev->vq[i].num        = vdev->vq[i].max_num;
        vdev->vq[i].notify_off = (uint16_t) i;
    }

    virtio_pci_update(vdev);

    vdev->irq_asserted  = 0;
    vdev->io_registered = 0;
    vdev->slot          = PCI_CARD_INVALID;

    mem_mapping_add(&vdev->mmio, 0, 0,
                    virtio_mmio_readb, virtio_mmio_readw, virtio_mmio_readl,
                    virtio_mmio_writeb, virtio_mmio_writew, virtio_mmio_writel,
                    NULL, MEM_MAPPING_EXTERNAL, vdev);

    pci_add_card(pci_type, virtio_pci_read, virtio_pci_write, vdev, &vdev->slot);

    virtio_pci_reset(vdev);

    virtio_log("%s: initialized as %04X:%04X, %i queues\n", vdev->name,
               VIRTIO_PCI_VENDOR_ID, virtio_pci_device_id(vdev),
               vdev->num_queues);
}

void
virtio_close(virtio_t *vdev)
{
    if (vdev->io_registered != 0) {
        io_removehandler(vdev->io_registered, vdev->legacy_io_size,
                         virtio_io_inb, virtio_io_inw, virtio_io_inl,
                         virtio_io_outb, virtio_io_outw, virtio_io_outl, vdev);
        vdev->io_registered = 0;
    }

    mem_mapping_disable(&vdev->mmio);
}
