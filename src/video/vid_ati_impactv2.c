/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ATI ImpacTV2 TV encoder, as a part on a Rage 128's MPP port.
 *
 *          The chip (marked 213TV2UA21 on the All-In-Wonder 128) turns
 *          the graphics chip's TV-out byte stream into a TV signal. Its
 *          host interface is a handful of byte ports on the MPP bus: a
 *          16-bit register index at ports 08h and 09h, a chip ID at port
 *          0Bh, and the four bytes of the indexed 32-bit register at ports
 *          18h-1Bh, byte 0 at 18h. ATI's display driver and video BIOS for
 *          the board use exactly these ports (RE: ATI2I9AA.DLL 4.11
 *          @1088:09c6, @1088:0cfc; RE: Rage128gl_aiw128pci_zerostate.VBI
 *          @c000:9f9d, @c000:901f, @c000:906d), as does the open-source
 *          mach64 driver for the first ImpacTV (xf86-video-mach64
 *          atimach64i2c.c ATIMach64MPPSetAddress, ATIMach64ImpacTVProbe).
 *
 *          No datasheet for the chip is known. The model is its register
 *          file, which keeps what is written (modeled), plus the few
 *          behaviors the clients depend on, each with its source below.
 *          The open-source mach64 driver names the first ImpacTV's
 *          registers at the indexes used here: 10h master control, 60h,
 *          61h and 62h the host read data, host write data and host
 *          read/write control, A0h the TV DAC control (xf86-video-mach64
 *          atiregs.h). The same TV-out core in the Rage Theatre sits at
 *          the index times four (Haiku radeon theatre_regs.h), so the bit
 *          layouts the Haiku radeon driver gives for that core apply. No
 *          TV signal is generated, and no TV set is ever connected.
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/vid_ati_impactv2.h>

/* A register read. Two bits read 0 whatever was written:

   - Bit 5 of register A0h, the TV DAC control register, is CMPOUT, the
     output of the DAC's load comparator (Haiku radeon tv_out_regs.h); 1
     means a TV set loads the output. ATI's display driver senses the
     cable by reading it until it is stable and takes 1 as connected (RE:
     ATI2I9AA.DLL 4.11 @1080:6b52). No TV set is ever connected, so it
     reads 0.
   - Bit 20 of register 41h, the sync lock control register: the video
     BIOS sets bit 21, then waits with no time limit for bit 20 to read 0
     (RE: Rage128gl_aiw128pci_zerostate.VBI @c000:a835). What the bits do
     is not documented; the operation is modeled as finished at once, so
     bit 20 reads 0. */
static uint32_t
impactv2_reg(const impactv2_t *dev, uint16_t index)
{
    uint32_t v;

    if (index >= IMPACTV2_REGS)
        return 0x00000000;
    v = dev->regs[index];
    if (index == IMPACTV2_TV_DAC_CNTL)
        v &= ~IMPACTV2_TV_DAC_CNTL_CMPOUT;
    else if (index == IMPACTV2_SYNC_LOCK_CNTL)
        v &= ~IMPACTV2_SYNC_LOCK_BUSY;
    return v;
}

/* Register 62h, the host read/write control register, is the host's
   window on the 512-word timing FIFO, which holds the horizontal and
   vertical timing tables. The host writes a word by loading register
   61h, the host write data, and then writing the word address with the
   write bit, 14; it reads one by writing the address with the read bit,
   12, and then reading register 60h, the host read data. Each waits for
   the matching acknowledge bit, 15 for a write and 13 for a read, then
   writes 0 (Haiku radeon tv_out_regs.h; Haiku radeon theatre_out.c
   Radeon_TheatreWriteFIFO, Radeon_TheatreReadFIFO; ATI's display driver
   does the same, RE: ATI2I9AA.DLL 4.11 @1088:08ae, @1088:092e). The
   video BIOS waits for the write acknowledge with no time limit while it
   loads the tables at POST (RE: Rage128gl_aiw128pci_zerostate.VBI
   @c000:9107). The address field is 9 bits: the driver masks it with
   1FFh.

   The clients show only that sequence; how the chip carries it out is
   modeled. The transfer completes at once. The read and write bits and
   the address sit in bytes 0 and 1 and every client writes byte 0 first,
   so the command runs when byte 1 is written: a read copies the
   addressed word to register 60h and sets the read acknowledge, a write
   stores register 61h at the address and sets the write acknowledge, and
   a byte 1 with neither clears both acknowledges. The acknowledge bits
   are not writable. */
static void
impactv2_host_rd_wt(impactv2_t *dev, uint32_t v, int byte1)
{
    uint32_t *cntl = &dev->regs[IMPACTV2_HOST_RD_WT_CNTL];
    uint32_t  acks = IMPACTV2_HOST_RD_WT_RD_ACK | IMPACTV2_HOST_RD_WT_WT_ACK;
    uint32_t  addr = v & IMPACTV2_HOST_RD_WT_ADDR;

    if (!byte1) {
        *cntl = (v & ~acks) | (*cntl & acks);
        return;
    }
    v &= ~acks;
    if (v & IMPACTV2_HOST_RD_WT_WT) {
        dev->fifo[addr] = dev->regs[IMPACTV2_HOST_WRITE_DATA];
        v |= IMPACTV2_HOST_RD_WT_WT_ACK;
    }
    if (v & IMPACTV2_HOST_RD_WT_RD) {
        dev->regs[IMPACTV2_HOST_READ_DATA] = dev->fifo[addr];
        v |= IMPACTV2_HOST_RD_WT_RD_ACK;
    }
    *cntl = v;
}

/* A byte written to the indexed register lands at once: the mach64
   driver drives the chip's I2C lines by writing byte 0 of its I2C
   control register alone (xf86-video-mach64 atimach64i2c.c
   ATIMach64ImpacTVSetBits). Register 60h, the host read data, is modeled
   as read-only, since only the FIFO read fills it. Indexes from 200h up
   hold no register: a write is dropped and a read returns 0 (modeled). */
static void
impactv2_write_byte(impactv2_t *dev, unsigned byte, uint8_t val)
{
    uint16_t index = dev->index;
    uint32_t sh    = byte * 8;
    uint32_t v;

    if (index >= IMPACTV2_REGS || index == IMPACTV2_HOST_READ_DATA)
        return;
    v = (dev->regs[index] & ~(0xffu << sh)) | ((uint32_t) val << sh);
    if (index == IMPACTV2_HOST_RD_WT_CNTL)
        impactv2_host_rd_wt(dev, v, byte == 1);
    else
        dev->regs[index] = v;
}

/* Ports the chip does not use read 0 and ignore writes (modeled). That
   matters to ATI's display driver: after the chip ID it reads ports
   23h, 27h, 0Bh and 0Fh and switches to another register window if any
   of them reads 54h, which no client uses on this board (RE: ATI2I9AA.DLL
   4.11 @1080:7a46). ATI's MPP code in the miniVDD probes ports 40h and
   41h for another kind of part, which must not answer (RE: ATI2VXAA.VXD
   4.11 @0x1001db80). */
uint8_t
impactv2_mpp_read(void *priv, uint8_t port)
{
    impactv2_t *dev = (impactv2_t *) priv;

    switch (port) {
        case IMPACTV2_PORT_INDEX_LO:
            return (uint8_t) dev->index;
        case IMPACTV2_PORT_INDEX_HI:
            return (uint8_t) (dev->index >> 8);
        case IMPACTV2_PORT_ID:
            /* The chip ID. 1Bh is inferred, with no datasheet or hardware
               read behind it, and is modeled: the board's video BIOS
               carries 1Bh as its built-in ImpacTV chip ID and accepts 1Bh
               from its probe of this port (RE:
               Rage128gl_aiw128pci_zerostate.VBI @c000:804b, @c000:9f9d),
               and ATI's display driver takes 1Bh as the encoder type after
               the first ImpacTV's 1Ah and as one that supports
               Macrovision copy protection (RE: ATI2I9AA.DLL 4.11
               @1080:79ca, @1080:5a00), which ATI lists as an ImpacTV2
               addition. */
            return IMPACTV2_CHIP_ID;
        case IMPACTV2_PORT_DATA:
        case IMPACTV2_PORT_DATA + 1:
        case IMPACTV2_PORT_DATA + 2:
        case IMPACTV2_PORT_DATA + 3:
            return (uint8_t) (impactv2_reg(dev, dev->index)
                              >> ((port - IMPACTV2_PORT_DATA) * 8));
        default:
            return 0x00;
    }
}

void
impactv2_mpp_write(void *priv, uint8_t port, uint8_t val)
{
    impactv2_t *dev = (impactv2_t *) priv;

    switch (port) {
        case IMPACTV2_PORT_INDEX_LO:
            dev->index = (dev->index & 0xff00) | val;
            break;
        case IMPACTV2_PORT_INDEX_HI:
            dev->index = (dev->index & 0x00ff) | (uint16_t) (val << 8);
            break;
        case IMPACTV2_PORT_DATA:
        case IMPACTV2_PORT_DATA + 1:
        case IMPACTV2_PORT_DATA + 2:
        case IMPACTV2_PORT_DATA + 3:
            impactv2_write_byte(dev, port - IMPACTV2_PORT_DATA, val);
            break;
        default:
            break;
    }
}

/* Every register, the index and the timing FIFO come up 0 (modeled; the
   reset values are not documented). */
impactv2_t *
impactv2_init(void)
{
    impactv2_t *dev = calloc(1, sizeof(impactv2_t));

    if (!dev)
        fatal("ImpacTV2: could not allocate the chip\n");
    return dev;
}

void
impactv2_close(impactv2_t *dev)
{
    free(dev);
}
