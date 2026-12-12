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
 *          The PC-9801BX4 and PC-9821Xe10 (ide_pc9801bx4_device) have two
 *          banks, each an IDE channel behind the same task file: their IDE BIOS
 *          (flash bank 3) selects one through 0432h (unit / 2, bank 3 offset
 *          0D16h), and its interrupt handler saves 0432h (write 80h, which
 *          changes nothing, then read), selects its bank, reads the status,
 *          writes 0433h and restores the saved bank (offsets 19BCh-1A4Bh).
 *          NP2kai's cbus/ideio.c decodes the same ports: a write with bit 7
 *          clear selects, 0430h latches the bank that raised the interrupt
 *          with bit 7 set until it is read.  The MiSTer PC-9821 core measured
 *          the Xe10 with an ATAPI CD-ROM or a second disk on bank 1.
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
#include <86box/hdd.h>
#include <86box/cdrom.h>
#include <86box/mem.h>
#include <86box/pic.h>
#include <86box/plat_unused.h>

#define PC9821AP_IDE_PORT_TF       0x0640 /* task file, even ports 0640h..064Eh */
#define PC9821AP_IDE_TF_SPAN       16
#define PC9821AP_IDE_PORT_ALT      0x074c /* Alternate Status / Device Control */
#define PC9821AP_IDE_PORT_DIR      0x074e /* Digital Input Register */
#define PC9821AP_IDE_PORT_GATE     0x1e8e /* work-RAM gate */
#define PC9821AP_IDE_PORT_BANK_IRQ 0x0430 /* dual-bank: bank that interrupted */
#define PC9821AP_IDE_PORT_BANK     0x0432 /* dual-bank: task-file bank select */
#define PC9821AP_IDE_PORT_BANK_ACK 0x0433 /* dual-bank: written by the IRQ handler */
#define PC9821AP_IDE_PORT_PRES     0x0435 /* dual-bank: IDE HDD presence (bit 1) */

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
    void         *boards[2]; /* [1] only on the dual-bank interface */
    uint8_t       banks;     /* 1 or 2 */
    uint8_t       bank;      /* 0432h: the bank the task file addresses */
    uint8_t       bank_reg;  /* 0432h as written (bits 6-4 and 0) */
    uint8_t       bank_irq;  /* 0430h: bank that interrupted, bit 7 = unread */
    uint8_t       hdd_presence; /* 0435h: bit 1 = 1 when no IDE drive present */
    uint8_t       gate;
    uint8_t       irq_lines[2];
    uint8_t       irq_line;
    uint8_t       work_ram[PC9821AP_IDE_WORK_RAM_SIZE];
    mem_mapping_t work_ram_map;
} pc9821ap_ide_t;

#define PC9821AP_IDE_BOARD(dev) ((dev)->boards[(dev)->bank])

/* A channel's INTRQ as the IDE core gives it, already gated by nIEN.  Both
   banks share the one interrupt line. */
static void
pc9821ap_ide_bank_irq(pc9821ap_ide_t *dev, unsigned bank, int set)
{
    const uint8_t was = dev->irq_lines[bank];

    dev->irq_lines[bank] = !!set;
    if (set && !was)
        dev->bank_irq = (uint8_t) (0x80u | bank);

    const uint8_t line = dev->irq_lines[0] | dev->irq_lines[1];
    if (line != dev->irq_line) {
        dev->irq_line = line;
        picint_common(1 << PC9821AP_IDE_IRQ, PIC_IRQ_EDGE, line, NULL);
    }
}

static void
pc9821ap_ide_irq(int set, void *priv)
{
    pc9821ap_ide_bank_irq((pc9821ap_ide_t *) priv, 0, set);
}

static void
pc9821ap_ide_irq1(int set, void *priv)
{
    pc9821ap_ide_bank_irq((pc9821ap_ide_t *) priv, 1, set);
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

    return ide_readb(reg, PC9821AP_IDE_BOARD(dev));
}

static uint16_t
pc9821ap_ide_tf_inw(uint16_t port, void *priv)
{
    const pc9821ap_ide_t *dev = (const pc9821ap_ide_t *) priv;
    const uint16_t        reg = (uint16_t) ((port >> 1) & 7u);

    if (reg == PC9821AP_IDE_REG_DATA)
        return ide_readw(PC9821AP_IDE_REG_DATA, PC9821AP_IDE_BOARD(dev));

    return (uint16_t) pc9821ap_ide_tf_inb(port, priv) | 0xff00u;
}

static void
pc9821ap_ide_tf_outb(uint16_t port, uint8_t val, void *priv)
{
    const pc9821ap_ide_t *dev = (const pc9821ap_ide_t *) priv;
    const uint16_t        reg = (uint16_t) ((port >> 1) & 7u);

    ide_writeb(reg, val, PC9821AP_IDE_BOARD(dev));
}

static void
pc9821ap_ide_tf_outw(uint16_t port, uint16_t val, void *priv)
{
    const pc9821ap_ide_t *dev = (const pc9821ap_ide_t *) priv;
    const uint16_t        reg = (uint16_t) ((port >> 1) & 7u);

    if (reg == PC9821AP_IDE_REG_DATA)
        ide_writew(PC9821AP_IDE_REG_DATA, val, PC9821AP_IDE_BOARD(dev));
    else
        ide_writeb(reg, (uint8_t) (val & 0xffu), PC9821AP_IDE_BOARD(dev));
}

static uint8_t
pc9821ap_ide_alt_inb(UNUSED(uint16_t port), void *priv)
{
    const pc9821ap_ide_t *dev = (const pc9821ap_ide_t *) priv;

    return ide_read_alt_status(0u, PC9821AP_IDE_BOARD(dev));
}

static void
pc9821ap_ide_devctl_outb(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    const pc9821ap_ide_t *dev = (const pc9821ap_ide_t *) priv;

    ide_write_devctl(0u, val, PC9821AP_IDE_BOARD(dev));
}

/* Dual-bank interface: 0432h selects the bank the task file addresses and
   reads it back; 0430h reads the bank that last raised the interrupt, with
   bit 7 set until this read.  A write with bit 7 set changes neither (the IDE
   BIOS writes 80h before it reads 0432h).  Bit 6 of a select is kept for the
   read-back, as NP2kai keeps it (dat & 71h); only bit 0 selects.

   A write with bit 5 or 4 set programs a bank's PIO timing instead and
   leaves the selection alone: the IDE BIOS builds those values as
   ((unit / 2) + 1) << 4 | (PIO mode - 1) (flash bank 3 + 0EDDh..0EE7h, kept
   at work RAM 2080h, written at 0CD4h..0CE2h), and NEC's NECCDM.SYS writes
   1Fh + mode (22h for PIO mode 3) after SET FEATURES 03h and then clears
   nIEN through 074Ch without selecting bank 1 again.  Taking 22h as a bank 0
   select left the CD-ROM's nIEN set from the BIOS probe, so NECCDM waited
   forever for its interrupt. */
static uint8_t
pc9821ap_ide_bank_inb(uint16_t port, void *priv)
{
    pc9821ap_ide_t *dev = (pc9821ap_ide_t *) priv;

    if (port == PC9821AP_IDE_PORT_BANK)
        return dev->bank_reg;

    const uint8_t ret = dev->bank_irq;
    dev->bank_irq &= 0x7fu;
    return ret;
}

static void
pc9821ap_ide_bank_outb(uint16_t port, uint8_t val, void *priv)
{
    pc9821ap_ide_t *dev = (pc9821ap_ide_t *) priv;

    if (val & 0x80u)
        return;
    if (port == PC9821AP_IDE_PORT_BANK) {
        if (val & 0x30u)
            return; /* PIO timing, not emulated */
        dev->bank_reg = val & 0x41u;
        dev->bank     = val & 0x01u;
    } else
        dev->bank_irq = val & 0x71u;
}

/* Whether a disk or an ATAPI drive is configured on board b's channel. */
static int
pc9821ap_ide_bank_present(unsigned b)
{
    for (int i = 0; i < HDD_NUM; i++) {
        if ((hdd[i].bus_type == HDD_BUS_IDE) && ((hdd[i].ide_channel >> 1) == b))
            return 1;
    }
    for (int i = 0; i < CDROM_NUM; i++) {
        if ((cdrom[i].bus_type == CDROM_BUS_ATAPI) && ((cdrom[i].ide_channel >> 1) == b))
            return 1;
    }
    return 0;
}

/* 0433h: the IDE BIOS's interrupt handler writes 01h; nothing is known to
   depend on it.  Reads give 02h while bank 1 is selected and has a device
   (NP2kai's ideio_i433), else 00h. */
static uint8_t
pc9821ap_ide_ack_inb(UNUSED(uint16_t port), void *priv)
{
    const pc9821ap_ide_t *dev = (const pc9821ap_ide_t *) priv;

    return (dev->bank && pc9821ap_ide_bank_present(1)) ? 0x02u : 0x00u;
}

static void
pc9821ap_ide_ack_outb(UNUSED(uint16_t port), UNUSED(uint8_t val), UNUSED(void *priv))
{
}

static uint8_t
pc9821ap_ide_dir_inb(UNUSED(uint16_t port), void *priv)
{
    const pc9821ap_ide_t *dev = (const pc9821ap_ide_t *) priv;
    const uint8_t         sdh = ide_readb(6u, PC9821AP_IDE_BOARD(dev));

    /* Bit 6 = Write Gate (1 = normal), bits 5-2 = inverted head select,
     * bits 1-0 = 10b master / 01b slave. */
    return (uint8_t) (0x40u | (((~sdh) & 0x0fu) << 2) | ((sdh & 0x10u) ? 0x01u : 0x02u));
}

static uint8_t
pc9821ap_ide_435_inb(UNUSED(uint16_t port), void *priv)
{
    return ((const pc9821ap_ide_t *) priv)->hdd_presence;
}

static void
pc9821ap_ide_435_outb(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    ((pc9821ap_ide_t *) priv)->hdd_presence = val;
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
    io_handler(set, PC9821AP_IDE_PORT_DIR, 1,
               pc9821ap_ide_dir_inb, NULL, NULL,
               NULL, NULL, NULL, dev);
    io_handler(set, PC9821AP_IDE_PORT_GATE, 1,
               pc9821ap_ide_gate_inb, NULL, NULL,
               pc9821ap_ide_gate_outb, NULL, NULL, dev);
    if (dev->banks > 1) {
        io_handler(set, PC9821AP_IDE_PORT_BANK_IRQ, 1,
                   pc9821ap_ide_bank_inb, NULL, NULL,
                   pc9821ap_ide_bank_outb, NULL, NULL, dev);
        io_handler(set, PC9821AP_IDE_PORT_BANK, 1,
                   pc9821ap_ide_bank_inb, NULL, NULL,
                   pc9821ap_ide_bank_outb, NULL, NULL, dev);
        io_handler(set, PC9821AP_IDE_PORT_BANK_ACK, 1,
                   pc9821ap_ide_ack_inb, NULL, NULL,
                   pc9821ap_ide_ack_outb, NULL, NULL, dev);
        io_handler(set, PC9821AP_IDE_PORT_PRES, 1,
                   pc9821ap_ide_435_inb, NULL, NULL,
                   pc9821ap_ide_435_outb, NULL, NULL, dev);
    }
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

    for (unsigned b = 0; b < dev->banks; b++) {
        if (dev->boards[b] != NULL)
            ide_pc98_reset((int) b);
        pc9821ap_ide_bank_irq(dev, b, 0);
    }
    dev->bank = dev->bank_reg = dev->bank_irq = 0;
    dev->hdd_presence = (pc9821ap_ide_bank_present(0) || pc9821ap_ide_bank_present(1)) ? 0x00u : 0x02u;
}

/* The interface in use, for pc9821ap_ide_restart(). */
static pc9821ap_ide_t *pc9821ap_ide_cur;

/* A restart through port F0h with SHUT0 set (m_pc98.c), as Windows 95's
   "restart the computer" does: the drives come back from a hardware reset.
   The IDE BIOS probes each drive at POST before it resets one (flash bank 3
   + 0D39h..0DA6h): it waits for BSY to clear, then takes a drive only if
   the error register holds the power-on diagnostic code, 01h (81h on a
   master whose slave failed).  After a command it reads 00h, so a drive
   left as the last program had it drops out of the BIOS's drive map and
   the IPL falls through to N88-BASIC.  The work-RAM gate and its contents
   are left alone: the IDE BIOS reinstalls itself from POST. */
void
pc9821ap_ide_restart(void)
{
    pc9821ap_ide_t *dev = pc9821ap_ide_cur;

    if (dev == NULL)
        return;

    for (unsigned b = 0; b < dev->banks; b++) {
        if (dev->boards[b] != NULL)
            ide_pc98_reset((int) b);
        pc9821ap_ide_bank_irq(dev, b, 0);
    }
    dev->bank = dev->bank_reg = dev->bank_irq = 0;
}

static void
pc9821ap_ide_close(void *priv)
{
    pc9821ap_ide_t *dev = (pc9821ap_ide_t *) priv;

    if (!dev)
        return;

    if (pc9821ap_ide_cur == dev)
        pc9821ap_ide_cur = NULL;

    pc9821ap_ide_handlers(dev, 0);

    mem_mapping_disable(&dev->work_ram_map);

    for (unsigned b = 0; b < dev->banks; b++) {
        if (dev->boards[b] != NULL) {
            ide_board_set_intrq_callback((int) b, NULL, NULL);
            ide_pc98_close((int) b);
            dev->boards[b] = NULL;
        }
    }

    free(dev);
}

static void *
pc9821ap_ide_init(const device_t *info)
{
    pc9821ap_ide_t *dev = (pc9821ap_ide_t *) calloc(1, sizeof(*dev));
    if (!dev)
        return NULL;

    dev->banks = info->local ? 2 : 1;
    for (unsigned b = 0; b < dev->banks; b++) {
        dev->boards[b] = ide_pc98_init((int) b);
        if (!dev->boards[b]) {
            pc9821ap_ide_log("PC-98 onboard IDE: board %u already claimed\n", b);
            if (b)
                ide_pc98_close(0);
            free(dev);
            return NULL;
        }
    }

    ide_board_set_intrq_callback(0, pc9821ap_ide_irq, dev);
    if (dev->banks > 1)
        ide_board_set_intrq_callback(1, pc9821ap_ide_irq1, dev);

    mem_mapping_add(&dev->work_ram_map, PC9821AP_IDE_WORK_RAM_BASE, PC9821AP_IDE_WORK_RAM_SIZE,
                    pc9821ap_ide_ram_readb, pc9821ap_ide_ram_readw, pc9821ap_ide_ram_readl,
                    pc9821ap_ide_ram_writeb, pc9821ap_ide_ram_writew, pc9821ap_ide_ram_writel,
                    NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->work_ram_map);

    pc9821ap_ide_handlers(dev, 1);

    pc9821ap_ide_cur = dev;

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

/* PC-9801BX4 / PC-9821Xe10: the same interface with a second bank. */
const device_t ide_pc9801bx4_device = {
    .name          = "NEC PC-9801BX4/PC-9821Xe10 Onboard IDE",
    .internal_name = "ide_pc9801bx4",
    .flags         = DEVICE_ONBOARD | DEVICE_CBUS,
    .local         = 1,
    .init          = pc9821ap_ide_init,
    .close         = pc9821ap_ide_close,
    .reset         = pc9821ap_ide_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "PC-9801BX4 IDE",
    .ide_boards    = ide_boards_pri_sec
};
