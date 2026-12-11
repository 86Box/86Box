/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ATI Rage 128 Pro -- MPP general-purpose port: MPP_GP_ADDR,
 *          MPP_GP_DATA, MPP_GP_CONFIG and MPP_GP_STROBE_SEQ.
 *
 *          The multimedia peripheral port (MPP) is a small byte bus on
 *          the chip's AMC pads, with address/data, address strobe, data
 *          strobe and ready lines (RRG: AMCGPIO_A_REG, p. 3-211 /
 *          PDF 229). The chip masters it: a client puts the peripheral's
 *          port address in MPP_GP_ADDR, and a write of MPP_GP_DATA sends a
 *          byte to that port, while setting the read-prefetch buffer mode
 *          in MPP_GP_CONFIG fetches a byte from it into MPP_GP_DATA. The
 *          client waits for MPP_GP_RDY in GEN_STATUS to read 0 between
 *          cycles (RRG: GEN_STATUS, p. 3-201 / PDF 219).
 *
 *          Every board's chip has the port. Only the All-In-Wonder 128
 *          wires a part to it, its ImpacTV2 TV encoder (vid_ati_impactv2.c,
 *          attached by vid_ati_rage128_aiw.c); on every other board the
 *          bus is empty.
 *
 *          The guide names the port only through GEN_STATUS and the
 *          DAC_CNTL text (RRG: DAC_CNTL, p. 3-124 / PDF 142), and lists
 *          MPP_GP_STROBE_SEQ as changed on the Rage 128 Pro without
 *          giving the new layout (RRG: Revision History, p. B-7 /
 *          PDF 321); it has no entry for MPP_GP_ADDR, MPP_GP_DATA or
 *          MPP_GP_CONFIG. The fields come from the 1999 supplement,
 *          written for the earlier chips; the same layout on the Pro is
 *          modeled. ATI's drivers and video BIOS for the All-In-Wonder
 *          128, and the open-source mach64 driver's code for the same
 *          port on the mach64, show how the cycles are started. Not
 *          modeled, because no client of this chip uses them: the second
 *          MPP port
 *          (MPP_TB_ADDR, MPP_TB_DATA, MPP_TB_CONFIG, MPP_TB_STROBE_SEQ),
 *          which the guide's revision history lists as deleted from the
 *          Rage 128 Pro (RRG: Revision History, p. B-8 / PDF 322); the
 *          alternate register path (MPP_GP_ALT_REG_ADDR,
 *          MPP_GP_ALT_REG_DATA and GEN_STATUS MPP_GP_ALT_RDY); the MPP
 *          interrupt; and the bus master buffer modes. Those offsets read
 *          0 and drop writes, and the bus master modes start no cycle.
 *
 *          Relevant literature:
 *
 *          [1] ATI Technologies, "RAGE 128 PRO Register Reference Guide",
 *              RRG-G04500-C Rev 1.01, January 2000. Cited below as
 *              "RRG: <register>, p. <printed page> / PDF <viewer page>".
 *
 *          [2] ATI Technologies, "RAGE 128 Register Reference Supplement,
 *              Multimedia Registers", 1999: the MPP port register pages.
 *              Cited as "Multimedia Registers: <register>".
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
#include <86box/device.h>
#include <86box/mem.h>
#include <86box/thread.h>
#include <86box/timer.h>
#include <86box/video.h>
#include <86box/vid_svga.h>
#include <86box/vid_ati_rage128.h>
#include <86box/vid_ati_rage128_regs.h>

typedef struct rage128_mpp_t {
    mutex_t *mtx;

    uint32_t addr;   /* MPP_GP_ADDR */
    uint32_t data;   /* MPP_GP_DATA */
    uint32_t config; /* MPP_GP_CONFIG */
    uint32_t strobe; /* MPP_GP_STROBE_SEQ */

    /* The part on the bus, if any. */
    rage128_mpp_read_t  read;
    rage128_mpp_write_t write;
    void               *priv;
} rage128_mpp_t;

static unsigned
mpp_buf_mode(const rage128_mpp_t *mpp)
{
    return (mpp->config >> RAGE128_MPP_GP_BUF_MODE_SHIFT) & 3;
}

/* MPP_GP_AUTO_INC_EN steps the address after every data cycle: 2 counts
   the whole address, 3 only its two low bits, 0 leaves it (Multimedia
   Registers: MPP_GP_CONFIG). That the two low bits wrap within their
   group of four, and that 1, which has no listed meaning, leaves the
   address alone, are modeled. The video BIOS runs with full
   auto-increment to send a peripheral's 16-bit register index, or read a
   32-bit register, as consecutive ports after a single address write (RE:
   Rage128gl_aiw128pci_zerostate.VBI @c000:901f, @c000:906d); the mach64
   driver does the same with the index (xf86-video-mach64
   atimach64i2c.c ATIMach64MPPSetAddress). */
static void
mpp_step(rage128_mpp_t *mpp)
{
    switch ((mpp->config >> RAGE128_MPP_GP_AUTO_INC_SHIFT) & 3) {
        case RAGE128_MPP_GP_AUTO_INC_FULL:
            mpp->addr = (mpp->addr + 1) & RAGE128_MPP_GP_ADDR_MASK;
            break;
        case RAGE128_MPP_GP_AUTO_INC_LS2:
            mpp->addr = (mpp->addr & ~3u) | ((mpp->addr + 1) & 3u);
            break;
        default:
            break;
    }
}

/* One read cycle: the byte at the addressed port lands in MPP_GP_DATA.
   Every known client runs the bus in the 8-bit address, 8-bit data
   format (RE: ATI2I9AA.DLL 4.11 @1088:0175; RE:
   Rage128gl_aiw128pci_zerostate.VBI @c000:8fdf; xf86-video-mach64
   atimach64.c ATIMach64PreInit), so the device runs every
   cycle that way whatever MPP_GP_FORMAT says: the part sees address bits
   7:0, and the byte read fills bits 7:0 of the register and clears the
   rest (modeled). An empty bus reads 0 (modeled). A cycle needs MPP_GP_EN,
   which every known client sets before its first cycle (modeled).

   The cycle completes inside the access that starts it, so MPP_GP_RDY
   never reads busy (modeled). Every client polls it until it reads 0
   before it touches the port again, so an idle bus is all they need
   (RE: ATI2I9AA.DLL 4.11 @1088:06bb; RE:
   Rage128gl_aiw128pci_zerostate.VBI @c000:8fbb). */
static void
mpp_read_cycle(rage128_mpp_t *mpp)
{
    if (!(mpp->config & RAGE128_MPP_GP_EN))
        return;
    mpp->data = mpp->read ? mpp->read(mpp->priv, (uint8_t) mpp->addr) : 0x00;
    mpp_step(mpp);
}

static void
mpp_write_cycle(rage128_mpp_t *mpp)
{
    if (!(mpp->config & RAGE128_MPP_GP_EN))
        return;
    if (mpp->write)
        mpp->write(mpp->priv, (uint8_t) mpp->addr, (uint8_t) mpp->data);
    mpp_step(mpp);
}

/* Register reads.

   MPP_GP_DATA returns the byte the last read cycle fetched. In the read
   prefetch buffer mode each read then fetches the next byte, from the
   address auto-increment has moved to: the video BIOS reads a 32-bit
   peripheral register as three reads of MPP_GP_DATA in that mode, then
   leaves it and reads the fourth byte, which the third read fetched (RE:
   Rage128gl_aiw128pci_zerostate.VBI @c000:906d). Each CPU access reaches
   this once, whatever its width.

   MPP_GP_CONFIG bit 30 reads BUS_PWR_DOWN, where 0 is normal operation
   (Multimedia Registers: MPP_GP_CONFIG). The bus is modeled as never
   powered down, so it reads 0. */
int
rage128_mpp_reg_read(rage128_t *dev, uint32_t off, uint32_t *val)
{
    rage128_mpp_t *mpp = dev->mpp;

    switch (off) {
        case RAGE128_MPP_GP_ADDR:
            thread_wait_mutex(mpp->mtx);
            *val = mpp->addr;
            thread_release_mutex(mpp->mtx);
            return 1;
        case RAGE128_MPP_GP_DATA:
            thread_wait_mutex(mpp->mtx);
            *val = mpp->data;
            if (mpp_buf_mode(mpp) == RAGE128_MPP_GP_BUF_MODE_READ)
                mpp_read_cycle(mpp);
            thread_release_mutex(mpp->mtx);
            return 1;
        case RAGE128_MPP_GP_CONFIG:
            thread_wait_mutex(mpp->mtx);
            *val = mpp->config & ~RAGE128_MPP_GP_PWR_DOWN;
            thread_release_mutex(mpp->mtx);
            return 1;
        case RAGE128_MPP_GP_STROBE_SEQ:
            thread_wait_mutex(mpp->mtx);
            *val = mpp->strobe;
            thread_release_mutex(mpp->mtx);
            return 1;
        default:
            return 0;
    }
}

/* Register writes.

   - MPP_GP_ADDR keeps MPP_GP_AD [15:0]; bits 31:16 are reserved. ATI's
     MPP code in the miniVDD reads it back after the write and compares
     (RE: ATI2VXAA.VXD 4.11 @0x10014d00). In the read prefetch buffer
     mode a new address starts a read of it: the mach64 driver's probe of
     the ImpacTV selects that mode, then writes each address and reads
     MPP_GP_DATA (xf86-video-mach64 atimach64i2c.c
     ATIMach64ImpacTVProbe).
   - MPP_GP_DATA: a write in the normal buffer mode sends bits 7:0 to the
     addressed port, which is how ATI's display driver and video BIOS
     write the ImpacTV2 (RE: ATI2I9AA.DLL 4.11 @1088:059e; RE:
     Rage128gl_aiw128pci_zerostate.VBI @c000:901f). In the other modes
     the write only sets the register (modeled).
   - MPP_GP_CONFIG: a write that enters the read prefetch buffer mode
     starts a read of the addressed port. ATI's display driver and
     miniVDD start every read that way, after the address write (RE:
     ATI2I9AA.DLL 4.11 @1088:0784; RE: ATI2VXAA.VXD 4.11 @0x10014e50).
     Only entering the mode starts one (modeled): the video BIOS's wait
     routine rewrites the register with the mode already set while it
     polls, and a read per rewrite would skip ports in its
     auto-incremented register read (RE:
     Rage128gl_aiw128pci_zerostate.VBI @c000:8fbb, @c000:906d). Its chip
     probe leaves the mode with an OR of FBFFh into the high word, which
     selects a bus master mode and starts nothing (RE:
     Rage128gl_aiw128pci_zerostate.VBI @c000:9fc8). Bit 30 written is
     BUS_PWR_DOWN_AK and is not kept. The other fields are kept as
     written; the pad timing fields (prescale, states, wait states,
     strobe sequence, ready checks) have no effect, since a cycle takes no
     time.
   - MPP_GP_STROBE_SEQ keeps STB_GP_0_SEQ and STB_GP_1_SEQ [15:0]. */
int
rage128_mpp_reg_write(rage128_t *dev, uint32_t off, uint32_t val, uint32_t mask)
{
    rage128_mpp_t *mpp = dev->mpp;
    unsigned       old_mode;

    switch (off) {
        case RAGE128_MPP_GP_ADDR:
            thread_wait_mutex(mpp->mtx);
            mpp->addr = ((mpp->addr & ~mask) | (val & mask))
                & RAGE128_MPP_GP_ADDR_MASK;
            if (mpp_buf_mode(mpp) == RAGE128_MPP_GP_BUF_MODE_READ)
                mpp_read_cycle(mpp);
            thread_release_mutex(mpp->mtx);
            return 1;
        case RAGE128_MPP_GP_DATA:
            thread_wait_mutex(mpp->mtx);
            mpp->data = (mpp->data & ~mask) | (val & mask);
            if (mpp_buf_mode(mpp) == 0)
                mpp_write_cycle(mpp);
            thread_release_mutex(mpp->mtx);
            return 1;
        case RAGE128_MPP_GP_CONFIG:
            thread_wait_mutex(mpp->mtx);
            old_mode    = mpp_buf_mode(mpp);
            mpp->config = ((mpp->config & ~mask) | (val & mask))
                & ~RAGE128_MPP_GP_PWR_DOWN;
            if (old_mode != RAGE128_MPP_GP_BUF_MODE_READ
                && mpp_buf_mode(mpp) == RAGE128_MPP_GP_BUF_MODE_READ)
                mpp_read_cycle(mpp);
            thread_release_mutex(mpp->mtx);
            return 1;
        case RAGE128_MPP_GP_STROBE_SEQ:
            thread_wait_mutex(mpp->mtx);
            mpp->strobe = ((mpp->strobe & ~mask) | (val & mask))
                & RAGE128_MPP_GP_STROBE_MASK;
            thread_release_mutex(mpp->mtx);
            return 1;
        default:
            return 0;
    }
}

/* All four registers reset to 0 (Multimedia Registers: MPP_GP_ADDR,
   MPP_GP_DATA, MPP_GP_CONFIG, MPP_GP_STROBE_SEQ). The part on the bus
   belongs to the board and keeps its state; whether the board's reset
   line reaches it is not documented, and keeping it is modeled. */
void
rage128_mpp_reset(rage128_t *dev)
{
    rage128_mpp_t *mpp = dev->mpp;

    thread_wait_mutex(mpp->mtx);
    mpp->addr   = 0x00000000;
    mpp->data   = 0x00000000;
    mpp->config = 0x00000000;
    mpp->strobe = 0x00000000;
    thread_release_mutex(mpp->mtx);
}

void
rage128_mpp_attach(rage128_t *dev, rage128_mpp_read_t read, rage128_mpp_write_t write,
                   void *priv)
{
    rage128_mpp_t *mpp = dev->mpp;

    thread_wait_mutex(mpp->mtx);
    mpp->read  = read;
    mpp->write = write;
    mpp->priv  = priv;
    thread_release_mutex(mpp->mtx);
}

void
rage128_mpp_detach(rage128_t *dev)
{
    rage128_mpp_attach(dev, NULL, NULL, NULL);
}

void
rage128_mpp_init(rage128_t *dev)
{
    rage128_mpp_t *mpp = calloc(1, sizeof(rage128_mpp_t));

    if (!mpp)
        fatal("Rage 128: could not allocate the MPP port\n");
    mpp->mtx = thread_create_mutex();
    dev->mpp = mpp;
}

void
rage128_mpp_close(rage128_t *dev)
{
    rage128_mpp_t *mpp = dev->mpp;

    if (!mpp)
        return;
    thread_close_mutex(mpp->mtx);
    free(mpp);
    dev->mpp = NULL;
}
