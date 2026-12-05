/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the NEC PC-98 onboard IDE interface, as on
 *          the PC-9821Ap2.
 *
 *          NEC never documented these ports. The behaviour here follows
 *          real PC-9821Xe10 probe logs in
 *          github.com/doublej472/MiSTer_PC9821 at commit bfa0fc4 (cited
 *          below as "MiSTer_PC9821 docs/probes/<file>:<line>"). Anything
 *          no probe measured is marked as an assumption where it is made.
 *
 *            - 0430h      : connection report (R), 41h. Writes are ignored.
 *            - 0432h      : bank select (bit 0: 0 = bank 0, 1 = bank 1)
 *            - 0640h..64Eh: even-port ATA task file, 16-bit data port
 *            - 074Ch      : ATA Alternate Status (R) / Device Control (W)
 *            - 1E8Eh      : IDE work-RAM gate (bit 0: 1 = map DA000h..DBFFFh)
 *            - DA000h..DBFFFh : 8 KiB onboard IDE BIOS work RAM
 *            - IRQ 9 (slave 8259 IR1): both banks' INTRQs, ORed
 *
 *          The IDE BIOS itself (D8000h..D9FFFh) is part of each machine's own
 *          firmware, so the machine maps it, not this interface: for the
 *          Ap2, see pc98_ide_bios_find() in vid_pc98.c.
 *
 *          Not modelled: 0432h bit 1 (writing 02h/03h makes the task file
 *          read 00h/04h, MiSTer_PC9821 docs/probes/KIT1-XE10-IDE1.TXT:8-10),
 *          0432h bit 2 (the task file reads back 0432h,
 *          docs/probes/KIT2-XE10-IDE2.TXT:4-8), what a bank with nothing
 *          answering reads (0Eh/0Fh with 0432h = 00h in docs/probes/IDE.TXT:8-10,
 *          where the same bank answers in KIT1-XE10-IDEPROBE.TXT:8-10),
 *          and the 0740h..074Ah and 074Eh values.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/timer.h>
#include <86box/io.h>
#include <86box/device.h>
#include <86box/hdc_ide.h>
#include <86box/hdc.h>
#include <86box/mem.h>
#include <86box/pic.h>
#include <86box/plat_unused.h>

#define PC9801_IDE_WORK_RAM_BASE 0x000da000u
#define PC9801_IDE_WORK_RAM_SIZE 0x00002000u
#define PC9801_IDE_WORK_RAM_MASK (PC9801_IDE_WORK_RAM_SIZE - 1u)

/* IR9, the slave 8259's IR1: CHECK POWER MODE on bank 0 moves the slave IRR
   from 10h to 12h, MiSTer_PC9821 docs/probes/KIT1-XE10-IDE1.TXT:18
   (`pre433/preirr/433/irr/... 00 10 01 12 ...`). */
#define PC9801_IDE_IRQ 9

/* What 0430h reads: 41h as found, MiSTer_PC9821 docs/probes/IDE.TXT:6
   (`0430=41 0432=00 0433=00 0435=00 1E8E=FE`). Other Xe10 runs read 40h
   (docs/probes/KIT1-XE10-IDEPROBE.TXT:6); what bit 0 reflects is unknown. */
#define PC9801_IDE_PORT430 0x41u

#ifdef ENABLE_PC9801_IDE_LOG
int pc9801_ide_do_log = ENABLE_PC9801_IDE_LOG;

static void
pc9801_ide_log(const char *fmt, ...)
{
    va_list ap;

    if (pc9801_ide_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define pc9801_ide_log(fmt, ...)
#endif

typedef struct pc9801_ide_t {
    void         *boards[2];
    uint8_t       sel;
    uint8_t       port432;
    uint8_t       gate;
    uint8_t       intrq[2];
    uint8_t       irq_line;
    uint8_t       work_ram[PC9801_IDE_WORK_RAM_SIZE];
    mem_mapping_t work_ram_map;
} pc9801_ide_t;

/* Both banks' INTRQs reach IR9 wire-ORed, so the line only changes when the
   OR does: a bank that raises or lowers while the other holds the line makes
   no edge.

   Not measured: no probe has had a bank 1 interrupt pending. The evidence is
   indirect, from NEC's own PC-98 DOS CD-ROM drivers (1996-1999). Their IR9
   handlers all save the bank from 0432h, select the CD-ROM's bank, read its
   status at 064Eh, send EOI and restore the saved bank:
   NECCDC.SYS 0x2BD3-0x2C23, NECCDD.SYS 0x278E-0x27E0, NECCDG.SYS
   0x2BBF-0x2C0F, NECCDH.SYS
   0x4E40-0x4E92, NECCDK.SYS 0x2D1B-0x2D75, NECCDM.SYS 0x2DBB-0x2E15 (file
   offsets). Selecting the CD-ROM's bank before acknowledging it only makes
   sense if its INTRQ reaches IR9 while the other bank is selected. Bank 0's
   INTRQ reaches IR9 while selected (KIT1-XE10-IDE1.TXT:18), so both banks
   drive the line, which here means an OR. */
static void
pc9801_ide_irq_update(pc9801_ide_t *dev)
{
    const uint8_t line = dev->intrq[0] || dev->intrq[1];

    if (line != dev->irq_line) {
        dev->irq_line = line;
        picint_common(1 << PC9801_IDE_IRQ, PIC_IRQ_EDGE, line, NULL);
    }
}

/* A bank's INTRQ as the IDE core gives it, already gated by that bank's own
   nIEN. */
static void
pc9801_ide_bank0_irq(int set, void *priv)
{
    pc9801_ide_t *dev = (pc9801_ide_t *) priv;

    dev->intrq[0] = !!set;
    pc9801_ide_irq_update(dev);
}

static void
pc9801_ide_bank1_irq(int set, void *priv)
{
    pc9801_ide_t *dev = (pc9801_ide_t *) priv;

    dev->intrq[1] = !!set;
    pc9801_ide_irq_update(dev);
}

static void
pc9801_ide_set_work_ram(pc9801_ide_t *dev, uint8_t val)
{
    const uint8_t gate = val & 1u;

    if (gate != dev->gate) {
        dev->gate = gate;
        if (gate)
            mem_mapping_enable(&dev->work_ram_map);
        else
            mem_mapping_disable(&dev->work_ram_map);

        flushmmucache();
    }
}

static uint8_t
pc9801_ide_ram_readb(uint32_t addr, void *priv)
{
    const pc9801_ide_t *dev = (const pc9801_ide_t *) priv;
    return dev->work_ram[addr & PC9801_IDE_WORK_RAM_MASK];
}

static uint16_t
pc9801_ide_ram_readw(uint32_t addr, void *priv)
{
    const pc9801_ide_t *dev = (const pc9801_ide_t *) priv;
    const uint32_t      off = addr & PC9801_IDE_WORK_RAM_MASK;

    if (off >= PC9801_IDE_WORK_RAM_MASK)
        return (uint16_t) dev->work_ram[off] | 0xff00u;

    return (uint16_t) dev->work_ram[off] | ((uint16_t) dev->work_ram[off + 1u] << 8);
}

static uint32_t
pc9801_ide_ram_readl(uint32_t addr, void *priv)
{
    return (uint32_t) pc9801_ide_ram_readw(addr, priv) |
           ((uint32_t) pc9801_ide_ram_readw(addr + 2u, priv) << 16);
}

static void
pc9801_ide_ram_writeb(uint32_t addr, uint8_t val, void *priv)
{
    pc9801_ide_t *dev = (pc9801_ide_t *) priv;
    dev->work_ram[addr & PC9801_IDE_WORK_RAM_MASK] = val;
}

static void
pc9801_ide_ram_writew(uint32_t addr, uint16_t val, void *priv)
{
    pc9801_ide_t  *dev = (pc9801_ide_t *) priv;
    const uint32_t off = addr & PC9801_IDE_WORK_RAM_MASK;

    dev->work_ram[off] = (uint8_t) (val & 0xffu);
    if (off < PC9801_IDE_WORK_RAM_MASK)
        dev->work_ram[off + 1u] = (uint8_t) (val >> 8);
}

static void
pc9801_ide_ram_writel(uint32_t addr, uint32_t val, void *priv)
{
    pc9801_ide_ram_writew(addr, (uint16_t) (val & 0xffffu), priv);
    pc9801_ide_ram_writew(addr + 2u, (uint16_t) (val >> 16), priv);
}

static uint8_t
pc9801_ide_ctrl_inb(uint16_t port, void *priv)
{
    const pc9801_ide_t *dev = (const pc9801_ide_t *) priv;

    switch (port) {
        case 0x0430:
            return PC9801_IDE_PORT430;

        case 0x0432:
            /* Bit 6 reads FFh (MiSTer_PC9821 docs/probes/KIT2-XE10-IDE2.TXT:18,
               `w=40 ... FF`); otherwise bits 0, 4 and 5 read back, bit 1 only
               beside bit 5, and bits 2, 3 and 7 never: writes of
               00/01/02/03/2A read 00/01/00/01/22 (KIT1-XE10-IDE1.TXT:4-12) and
               04/06/07/10/20/22/23 read 00/00/01/10/20/22/23
               (KIT2-XE10-IDE2.TXT:4-16). */
            if (dev->port432 & 0x40u)
                return 0xffu;
            return (uint8_t) ((dev->port432 & 0x31u) |
                              ((dev->port432 & 0x20u) ? (dev->port432 & 0x02u) : 0x00u));

        case 0x1e8e:
            /* FEh with the gate closed, FFh open (MiSTer_PC9821
               docs/probes/XE10CFG-XE10-CFGWR.TXT:9 `was/gate/back FE FF FE`,
               docs/probes/RBOOT-XE10.TXT:2-3). */
            return (uint8_t) (0xfeu | dev->gate);

        default:
            return 0xffu;
    }
}

static void
pc9801_ide_ctrl_outb(uint16_t port, uint8_t val, void *priv)
{
    pc9801_ide_t *dev = (pc9801_ide_t *) priv;

    switch (port) {
        case 0x0430:
            /* ASSUMPTION: what a write does was never measured (no probe
               writes 0430h); the bank is selected through 0432h (IDE.TXT:14
               `0432<-01 rb=01 st=50`), so writes are ignored here. */
            break;

        case 0x0432:
            /* The bank select. A write with bit 7 set changes nothing: 01
               then 80 still reads 01 and the status of bank 1
               (MiSTer_PC9821 docs/probes/IDE.TXT:14-15, `0432<-01 rb=01` then
               `0432<-80 rb=01`). */
            if (!(val & 0x80u)) {
                dev->port432 = val;
                dev->sel     = val & 1u;
            }
            break;

        case 0x1e8e:
            pc9801_ide_set_work_ram(dev, val);
            break;

        default:
            break;
    }
}

/* The task file sits on the even ports 0640h..064Eh, register n at 0640h + 2n,
   on a 16-bit bus. Only the data port (0640h) takes 16-bit accesses; a dword
   access is split by io.c into words at 0640h and 0642h, the same as
   ide_readl()/ide_writel() do for a board without bit32. */
static uint8_t
pc9801_ide_tf_inb(uint16_t port, void *priv)
{
    const pc9801_ide_t *dev = (const pc9801_ide_t *) priv;
    const uint16_t      reg = (uint16_t) ((port >> 1) & 7u);

    return ide_readb(reg, dev->boards[dev->sel & 1u]);
}

static uint16_t
pc9801_ide_tf_inw(uint16_t port, void *priv)
{
    const pc9801_ide_t *dev   = (const pc9801_ide_t *) priv;
    const uint16_t      reg   = (uint16_t) ((port >> 1) & 7u);
    void               *board = dev->boards[dev->sel & 1u];

    if (reg == 0u)
        return ide_readw(0u, board);

    return (uint16_t) ide_readb(reg, board) | 0xff00u;
}

static void
pc9801_ide_tf_outb(uint16_t port, uint8_t val, void *priv)
{
    const pc9801_ide_t *dev = (const pc9801_ide_t *) priv;
    const uint16_t      reg = (uint16_t) ((port >> 1) & 7u);

    ide_writeb(reg, val, dev->boards[dev->sel & 1u]);
}

static void
pc9801_ide_tf_outw(uint16_t port, uint16_t val, void *priv)
{
    const pc9801_ide_t *dev   = (const pc9801_ide_t *) priv;
    const uint16_t      reg   = (uint16_t) ((port >> 1) & 7u);
    void               *board = dev->boards[dev->sel & 1u];

    if (reg == 0u)
        ide_writew(0u, val, board);
    else
        ide_writeb(reg, (uint8_t) (val & 0xffu), board);
}

static uint8_t
pc9801_ide_alt_inb(UNUSED(uint16_t port), void *priv)
{
    const pc9801_ide_t *dev = (const pc9801_ide_t *) priv;

    return ide_read_alt_status(0u, dev->boards[dev->sel & 1u]);
}

/* Device Control goes to the selected bank only. ASSUMPTION: unmeasured
   across banks; it follows from each bank being its own ATA bus, whose
   devices hold their own nIEN and SRST. */
static void
pc9801_ide_devctl_outb(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    const pc9801_ide_t *dev = (const pc9801_ide_t *) priv;

    ide_write_devctl(0u, val, dev->boards[dev->sel & 1u]);
}

static void
pc9801_ide_handlers(pc9801_ide_t *dev, int set)
{
    io_handler(set, 0x0430, 1,
               pc9801_ide_ctrl_inb, NULL, NULL,
               pc9801_ide_ctrl_outb, NULL, NULL, dev);
    io_handler(set, 0x0432, 1,
               pc9801_ide_ctrl_inb, NULL, NULL,
               pc9801_ide_ctrl_outb, NULL, NULL, dev);
    if (set)
        io_sethandler_interleaved(0x0640, 16,
                                  pc9801_ide_tf_inb, pc9801_ide_tf_inw, NULL,
                                  pc9801_ide_tf_outb, pc9801_ide_tf_outw, NULL, dev);
    else
        io_removehandler_interleaved(0x0640, 16,
                                     pc9801_ide_tf_inb, pc9801_ide_tf_inw, NULL,
                                     pc9801_ide_tf_outb, pc9801_ide_tf_outw, NULL, dev);
    io_handler(set, 0x074c, 1,
               pc9801_ide_alt_inb, NULL, NULL,
               pc9801_ide_devctl_outb, NULL, NULL, dev);
    io_handler(set, 0x1e8e, 1,
               pc9801_ide_ctrl_inb, NULL, NULL,
               pc9801_ide_ctrl_outb, NULL, NULL, dev);
}

/* A hard reset: bank 0 (0432h reads 00h as found, MiSTer_PC9821
   docs/probes/IDE.TXT:13) and the work-RAM gate closed (1E8Eh reads FEh as
   found, IDE.TXT:6). The work RAM itself is kept, as it was zeroed once at
   init; the IDE BIOS tests and clears it at boot. */
static void
pc9801_ide_reset(void *priv)
{
    pc9801_ide_t *dev = (pc9801_ide_t *) priv;

    dev->sel     = 0u;
    dev->port432 = 0u;
    pc9801_ide_set_work_ram(dev, 0x00u);

    for (int i = 0; i < 2; i++) {
        if (dev->boards[i] != NULL)
            ide_pc98_reset(i);
    }

    dev->intrq[0] = dev->intrq[1] = 0u;
    pc9801_ide_irq_update(dev);
}

static void
pc9801_ide_close(void *priv)
{
    pc9801_ide_t *dev = (pc9801_ide_t *) priv;

    if (!dev)
        return;

    pc9801_ide_handlers(dev, 0);

    mem_mapping_disable(&dev->work_ram_map);

    for (int i = 0; i < 2; i++) {
        if (dev->boards[i] != NULL) {
            ide_pc98_close(i);
            dev->boards[i] = NULL;
        }
    }

    free(dev);
}

static void *
pc9801_ide_init(UNUSED(const device_t *info))
{
    pc9801_ide_t *dev = (pc9801_ide_t *) calloc(1, sizeof(*dev));
    if (!dev)
        return NULL;

    for (int i = 0; i < 2; i++) {
        dev->boards[i] = ide_pc98_init(i);
        if (!dev->boards[i]) {
            pc9801_ide_log("PC-98 IDE: board %d already claimed\n", i);
            for (int j = 0; j < i; j++) {
                ide_pc98_close(j);
                dev->boards[j] = NULL;
            }
            free(dev);
            return NULL;
        }
    }

    ide_board_set_intrq_callback(0, pc9801_ide_bank0_irq, dev);
    ide_board_set_intrq_callback(1, pc9801_ide_bank1_irq, dev);

    mem_mapping_add(&dev->work_ram_map, PC9801_IDE_WORK_RAM_BASE, PC9801_IDE_WORK_RAM_SIZE,
                    pc9801_ide_ram_readb, pc9801_ide_ram_readw, pc9801_ide_ram_readl,
                    pc9801_ide_ram_writeb, pc9801_ide_ram_writew, pc9801_ide_ram_writel,
                    NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->work_ram_map);

    pc9801_ide_handlers(dev, 1);

    return dev;
}

const device_t ide_pc9801_device = {
    .name          = "NEC PC-98 Onboard IDE",
    .internal_name = "ide_pc9801",
    .flags         = DEVICE_ONBOARD | DEVICE_CBUS,
    .local         = 0,
    .init          = pc9801_ide_init,
    .close         = pc9801_ide_close,
    .reset         = pc9801_ide_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "PC-98 IDE",
    .ide_boards    = ide_boards_pri_sec
};
