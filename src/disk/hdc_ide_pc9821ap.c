/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the NEC PC-9821Ap/Ap2 onboard IDE interface.
 *
 *          NEC never documented these ports. This models only what the
 *          Ap2's IDE BIOS uses; where a value is needed it comes from
 *          real PC-9821Xe10 probe logs in
 *          github.com/doublej472/MiSTer_PC9821 at commit bfa0fc4 (cited
 *          below as "MiSTer_PC9821 docs/probes/<file>:<line>"). Anything
 *          not measured is marked as an assumption where it is made.
 *
 *            - 0640h..64Eh: even-port ATA task file, 16-bit data port
 *            - 074Ch      : ATA Alternate Status (R) / Device Control (W)
 *            - 1E8Eh      : IDE work-RAM gate (bit 0: 1 = map DA000h..DBFFFh)
 *            - DA000h..DBFFFh : 8 KiB onboard IDE BIOS work RAM
 *            - IRQ 9 (slave 8259 IR1): INTRQ
 *
 *          The Ap/Ap2 has a single onboard IDE channel (its optical drives
 *          used SCSI, and its IDE BIOS at D8000h..D9FFFh never switches
 *          0432h). Exposing dual-bank 0432h bank selection from later
 *          models causes callers such as Windows NT 3.1 Setup's ATAPI
 *          probe (0432h <- 07h, checking read-back 01h) to select bank 1
 *          and strand the single-bank IDE BIOS off the primary disk.
 *
 *          The IDE BIOS itself (D8000h..D9FFFh) is part of each machine's own
 *          firmware, so the machine maps it, not this interface: for the
 *          Ap2, see pc98_ide_bios_find() in vid_pc98.c.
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

#define PC9821AP_IDE_PORT_TF       0x0640 /* task file, even ports 0640h..064Eh */
#define PC9821AP_IDE_TF_SPAN       16
#define PC9821AP_IDE_PORT_ALT      0x074c /* Alternate Status / Device Control */
#define PC9821AP_IDE_PORT_GATE     0x1e8e /* work-RAM gate */

/* Task-file data register, as hdc_ide.c numbers it. */
#define PC9821AP_IDE_REG_DATA      0u

#define PC9821AP_IDE_GATE_OPEN     0x01u /* 1E8Eh: work RAM mapped */
#define PC9821AP_IDE_GATE_FIXED    0xfeu /* 1E8Eh: bits 1..7 read 1 */

#define PC9821AP_IDE_WORK_RAM_BASE 0x000da000u
#define PC9821AP_IDE_WORK_RAM_SIZE 0x00002000u
#define PC9821AP_IDE_WORK_RAM_MASK (PC9821AP_IDE_WORK_RAM_SIZE - 1u)

/* IR9, the slave 8259's IR1: CHECK POWER MODE on bank 0 moves the slave IRR
   from 10h to 12h, MiSTer_PC9821 docs/probes/KIT1-XE10-IDE1.TXT:18
   (`pre433/preirr/433/irr/... 00 10 01 12 ...`). */
#define PC9821AP_IDE_IRQ           9

#ifdef ENABLE_PC9821AP_IDE_LOG
int pc9821ap_ide_do_log = ENABLE_PC9821AP_IDE_LOG;

static void
pc9821ap_ide_log(const char *fmt, ...)
{
    va_list ap;

    if (pc9821ap_ide_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define pc9821ap_ide_log(fmt, ...)
#endif

typedef struct pc9821ap_ide_t {
    void         *board;
    uint8_t       gate;
    uint8_t       irq_line;
    uint8_t       work_ram[PC9821AP_IDE_WORK_RAM_SIZE];
    mem_mapping_t work_ram_map;
} pc9821ap_ide_t;

/* The channel's INTRQ as the IDE core gives it, already gated by nIEN. */
static void
pc9821ap_ide_irq(int set, void *priv)
{
    pc9821ap_ide_t *dev  = (pc9821ap_ide_t *) priv;
    const uint8_t   line = !!set;

    if (line != dev->irq_line) {
        dev->irq_line = line;
        picint_common(1 << PC9821AP_IDE_IRQ, PIC_IRQ_EDGE, line, NULL);
    }
}

static void
pc9821ap_ide_set_work_ram(pc9821ap_ide_t *dev, uint8_t val)
{
    const uint8_t gate = val & PC9821AP_IDE_GATE_OPEN;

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
pc9821ap_ide_ram_readb(uint32_t addr, void *priv)
{
    const pc9821ap_ide_t *dev = (const pc9821ap_ide_t *) priv;
    return dev->work_ram[addr & PC9821AP_IDE_WORK_RAM_MASK];
}

static uint16_t
pc9821ap_ide_ram_readw(uint32_t addr, void *priv)
{
    const pc9821ap_ide_t *dev = (const pc9821ap_ide_t *) priv;
    const uint32_t        off = addr & PC9821AP_IDE_WORK_RAM_MASK;

    if (off >= PC9821AP_IDE_WORK_RAM_MASK)
        return (uint16_t) dev->work_ram[off] | 0xff00u;

    return (uint16_t) dev->work_ram[off] | ((uint16_t) dev->work_ram[off + 1u] << 8);
}

static uint32_t
pc9821ap_ide_ram_readl(uint32_t addr, void *priv)
{
    return (uint32_t) pc9821ap_ide_ram_readw(addr, priv) |
           ((uint32_t) pc9821ap_ide_ram_readw(addr + 2u, priv) << 16);
}

static void
pc9821ap_ide_ram_writeb(uint32_t addr, uint8_t val, void *priv)
{
    pc9821ap_ide_t *dev = (pc9821ap_ide_t *) priv;
    dev->work_ram[addr & PC9821AP_IDE_WORK_RAM_MASK] = val;
}

static void
pc9821ap_ide_ram_writew(uint32_t addr, uint16_t val, void *priv)
{
    pc9821ap_ide_t *dev = (pc9821ap_ide_t *) priv;
    const uint32_t  off = addr & PC9821AP_IDE_WORK_RAM_MASK;

    dev->work_ram[off] = (uint8_t) (val & 0xffu);
    if (off < PC9821AP_IDE_WORK_RAM_MASK)
        dev->work_ram[off + 1u] = (uint8_t) (val >> 8);
}

static void
pc9821ap_ide_ram_writel(uint32_t addr, uint32_t val, void *priv)
{
    pc9821ap_ide_ram_writew(addr, (uint16_t) (val & 0xffffu), priv);
    pc9821ap_ide_ram_writew(addr + 2u, (uint16_t) (val >> 16), priv);
}

static uint8_t
pc9821ap_ide_gate_inb(UNUSED(uint16_t port), void *priv)
{
    const pc9821ap_ide_t *dev = (const pc9821ap_ide_t *) priv;

    /* FEh with the gate closed, FFh open (MiSTer_PC9821
       docs/probes/XE10CFG-XE10-CFGWR.TXT:9 `was/gate/back FE FF FE`,
       docs/probes/RBOOT-XE10.TXT:2-3). */
    return (uint8_t) (PC9821AP_IDE_GATE_FIXED | dev->gate);
}

static void
pc9821ap_ide_gate_outb(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    pc9821ap_ide_t *dev = (pc9821ap_ide_t *) priv;

    pc9821ap_ide_set_work_ram(dev, val);
}

/* The task file sits on the even ports 0640h..064Eh, register n at 0640h + 2n,
   on a 16-bit bus. Only the data port (0640h) takes 16-bit accesses; a dword
   access is split by io.c into words at 0640h and 0642h, the same as
   ide_readl()/ide_writel() do for a board without bit32. */
static uint8_t
pc9821ap_ide_tf_inb(uint16_t port, void *priv)
{
    const pc9821ap_ide_t *dev = (const pc9821ap_ide_t *) priv;
    const uint16_t        reg = (uint16_t) ((port >> 1) & 7u);

    return ide_readb(reg, dev->board);
}

static uint16_t
pc9821ap_ide_tf_inw(uint16_t port, void *priv)
{
    const pc9821ap_ide_t *dev = (const pc9821ap_ide_t *) priv;
    const uint16_t        reg = (uint16_t) ((port >> 1) & 7u);

    if (reg == PC9821AP_IDE_REG_DATA)
        return ide_readw(PC9821AP_IDE_REG_DATA, dev->board);

    return (uint16_t) pc9821ap_ide_tf_inb(port, priv) | 0xff00u;
}

static void
pc9821ap_ide_tf_outb(uint16_t port, uint8_t val, void *priv)
{
    const pc9821ap_ide_t *dev = (const pc9821ap_ide_t *) priv;
    const uint16_t        reg = (uint16_t) ((port >> 1) & 7u);

    ide_writeb(reg, val, dev->board);
}

static void
pc9821ap_ide_tf_outw(uint16_t port, uint16_t val, void *priv)
{
    const pc9821ap_ide_t *dev = (const pc9821ap_ide_t *) priv;
    const uint16_t        reg = (uint16_t) ((port >> 1) & 7u);

    if (reg == PC9821AP_IDE_REG_DATA)
        ide_writew(PC9821AP_IDE_REG_DATA, val, dev->board);
    else
        ide_writeb(reg, (uint8_t) (val & 0xffu), dev->board);
}

static uint8_t
pc9821ap_ide_alt_inb(UNUSED(uint16_t port), void *priv)
{
    const pc9821ap_ide_t *dev = (const pc9821ap_ide_t *) priv;

    return ide_read_alt_status(0u, dev->board);
}

static void
pc9821ap_ide_devctl_outb(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    const pc9821ap_ide_t *dev = (const pc9821ap_ide_t *) priv;

    ide_write_devctl(0u, val, dev->board);
}

static void
pc9821ap_ide_handlers(pc9821ap_ide_t *dev, int set)
{
    if (set)
        io_sethandler_interleaved(PC9821AP_IDE_PORT_TF, PC9821AP_IDE_TF_SPAN,
                                  pc9821ap_ide_tf_inb, pc9821ap_ide_tf_inw, NULL,
                                  pc9821ap_ide_tf_outb, pc9821ap_ide_tf_outw, NULL, dev);
    else
        io_removehandler_interleaved(PC9821AP_IDE_PORT_TF, PC9821AP_IDE_TF_SPAN,
                                     pc9821ap_ide_tf_inb, pc9821ap_ide_tf_inw, NULL,
                                     pc9821ap_ide_tf_outb, pc9821ap_ide_tf_outw, NULL, dev);
    io_handler(set, PC9821AP_IDE_PORT_ALT, 1,
               pc9821ap_ide_alt_inb, NULL, NULL,
               pc9821ap_ide_devctl_outb, NULL, NULL, dev);
    io_handler(set, PC9821AP_IDE_PORT_GATE, 1,
               pc9821ap_ide_gate_inb, NULL, NULL,
               pc9821ap_ide_gate_outb, NULL, NULL, dev);
}

/* A hard reset: the work-RAM gate closed (1E8Eh reads FEh as found,
   MiSTer_PC9821 docs/probes/IDE.TXT:6). The work RAM keeps its contents, as
   RAM does: the Ap2's IDE BIOS clears all 8 KiB itself whenever it installs
   at POST (flash bank 3 + 09DDh..0A24h: 1E8Eh <- 81h, then 0000h, FFFFh,
   0000h written to DA000h..DBFFFh, reached from its second init entry
   whenever it owns the disk service at BDA 04B0h), and nothing clears it on
   a CPU-only reset. */
static void
pc9821ap_ide_reset(void *priv)
{
    pc9821ap_ide_t *dev = (pc9821ap_ide_t *) priv;

    pc9821ap_ide_set_work_ram(dev, 0x00u); /* gate closed */

    if (dev->board != NULL)
        ide_pc98_reset(0);

    pc9821ap_ide_irq(0, dev);
}

static void
pc9821ap_ide_close(void *priv)
{
    pc9821ap_ide_t *dev = (pc9821ap_ide_t *) priv;

    if (!dev)
        return;

    pc9821ap_ide_handlers(dev, 0);

    mem_mapping_disable(&dev->work_ram_map);

    if (dev->board != NULL) {
        ide_board_set_intrq_callback(0, NULL, NULL);
        ide_pc98_close(0);
        dev->board = NULL;
    }

    free(dev);
}

static void *
pc9821ap_ide_init(UNUSED(const device_t *info))
{
    pc9821ap_ide_t *dev = (pc9821ap_ide_t *) calloc(1, sizeof(*dev));
    if (!dev)
        return NULL;

    dev->board = ide_pc98_init(0);
    if (!dev->board) {
        pc9821ap_ide_log("PC-9821Ap IDE: primary board already claimed\n");
        free(dev);
        return NULL;
    }

    ide_board_set_intrq_callback(0, pc9821ap_ide_irq, dev);

    mem_mapping_add(&dev->work_ram_map, PC9821AP_IDE_WORK_RAM_BASE, PC9821AP_IDE_WORK_RAM_SIZE,
                    pc9821ap_ide_ram_readb, pc9821ap_ide_ram_readw, pc9821ap_ide_ram_readl,
                    pc9821ap_ide_ram_writeb, pc9821ap_ide_ram_writew, pc9821ap_ide_ram_writel,
                    NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->work_ram_map);

    pc9821ap_ide_handlers(dev, 1);

    return dev;
}

const device_t ide_pc9821ap_device = {
    .name          = "NEC PC-9821Ap Onboard IDE",
    .internal_name = "ide_pc9821ap",
    .flags         = DEVICE_ONBOARD | DEVICE_CBUS,
    .local         = 0,
    .init          = pc9821ap_ide_init,
    .close         = pc9821ap_ide_close,
    .reset         = pc9821ap_ide_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "PC-9821Ap IDE",
    .ide_boards    = ide_boards_primary
};
