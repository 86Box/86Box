/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          IBM 4690 POS "Controller NVRAM" PCI card.
 *
 *          
 *          Reverse-engineered from an IBM 08L2684 PCI NVRAM Card.
 *          This card is required for the IBM/Toshiba 4690 Operating System
 *          to IPL on compatable hardware. 
 *
 *          Author: Michaeldim
 *
 *
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/plat_unused.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/machine.h>
#include <86box/nvr.h>
#include <86box/pci.h>
#include <86box/timer.h>

/* --- PCI identity ------------------------------------------------------- */
#define NV4690_VENDOR   0x1014 /* IBM */
#define NV4690_DID_F0   0x0295 /* NVRAM controller */
#define NV4690_DID_F1   0x0297 /* 16550 SIO serial */
#define NV4690_REV      0x10
/*
 * Function 0 subsystem id.
 *
 */
#define NV4690_SUBSYS   0x031b
#define NV4690_SUBSYS1  0x0336 /* function 1 subsystem id */

/* --- Region geometry (from working-machine lspci) ----------------------- */
#define NV4690_IO_SIZE    16    
#define NV4690_MEM1_SIZE  0x400 
#define NV4690_MEM2_SIZE  0x20000 
#define NV4690_NVRAM_SIZE 0x8000  
#define NV4690_NUM_BARS   4


#define NV4690_W_MAGIC0   0x0FEC 
#define NV4690_W_STAT0    0x0FF0 
#define NV4690_W_MAGIC1   0x1FEC 
#define NV4690_W_STATUS   0x1FCE 
#define NV4690_W_CONTROL  0x1FCF 
#define NV4690_W_STAT1    0x1FF0 
#define NV4690_W_MAGIC    0xAA

/* --- Control registers (BAR1, 1 K) -------------------------------------- */
#define NV4690_REG_PAGESEL 0x0000 
#define NV4690_REG_STATUS  0x0002
#define NV4690_REG_CONTROL 0x0003

typedef struct {
    uint8_t    pci_slot;
    uint8_t    pci_regs[2][64];
    bar_t      pci_bar[NV4690_NUM_BARS];

    uint32_t   io_base;
    uint32_t   mem1_base;
    uint32_t   mem2_base;
    int        io_enabled;
    int        mem1_enabled;
    int        mem2_enabled;

    /* Memory region */
    mem_mapping_t mem1_mapping;
    mem_mapping_t mem2_mapping;

    /* Card state. */
    uint8_t   *nvram;            /* 32 K NVRAM */
    char      *nvram_fn;         /* .nvr save-file name */
    uint16_t   nvram_pagesel;    /* page index reported by the 1 K region */
    uint16_t   reg_status;
    uint16_t   reg_control;
    uint16_t   reg_lsr;          /* 16550A line status (off 4): 0x60 at reset */
    uint16_t   reg_mcr;          /* 16550A modem control (off 3) */

    /* 128 K window register latches */
    uint8_t    win_status;       
    uint8_t    win_control;      
} nv4690_t;

static nv4690_t *nv4690;

/* ------------------------------------------------------------------------
 * BAR storage helpers
 * ---------------------------------------------------------------------- */
static inline uint32_t
nv4690_bar(const nv4690_t *dev, int bar)
{
    return dev->pci_bar[bar].addr;
}

static inline void
nv4690_bar_set_byte(nv4690_t *dev, int bar, int byte, uint8_t val)
{
    dev->pci_bar[bar].addr_regs[byte] = val;
}

/* ------------------------------------------------------------------------
 * Debug logging
 * ---------------------------------------------------------------------- */
static uint32_t nv4690_dbg_count = 0;

#define NV4690_LOG(...)                     \
    do {                                    \
        if (nv4690_dbg_count++ < 40000)     \
            always_log(__VA_ARGS__);        \
    } while (0)

/* ------------------------------------------------------------------------
 * NVRAM defaults
 * ---------------------------------------------------------------------- */
static void
nv4690_nvr_defaults(nv4690_t *dev)
{
    /*
     * Factory-blank NVRAM: all zeros, used when no .nvr save file
     */
    memset(dev->nvram, 0, NV4690_NVRAM_SIZE);
}

/* ------------------------------------------------------------------------
 * 128 K NVRAM window (BAR3)
 * ---------------------------------------------------------------------- */
static uint8_t
nv4690_mem2_readb(uint32_t addr, void *priv)
{
    nv4690_t *dev = (nv4690_t *) priv;
    uint32_t  off = addr - dev->mem2_base;
    uint8_t   ret = 0x00;

    /* Register/status overlay — shadows NVRAM data at these offsets. */
    switch (off) {
        case NV4690_W_MAGIC0:
        case NV4690_W_MAGIC1:
            ret = NV4690_W_MAGIC;
            break;
        case NV4690_W_STATUS:
            ret = dev->win_status;
            break;
        case NV4690_W_CONTROL:
            ret = dev->win_control;
            break;
        default:
            /* Status data + checksum blocks read 0 (healthy, blank card:
             * CheckCM requires the 0xFF0-0xFFF / 0x1FF0-0x1FFF sums to be 0). */
            if ((off >= NV4690_W_STAT0 && off <= 0x0fff) ||
                (off >= NV4690_W_STAT1 && off <= 0x1fff))
                ret = 0x00;
            else if (off < NV4690_NVRAM_SIZE)
                ret = dev->nvram[off];
            break;
    }

    NV4690_LOG("NV4690: mem2 off %05X rd = %02X\n", off, ret);

    return ret;
}

static void
nv4690_mem2_writeb(uint32_t addr, uint8_t val, void *priv)
{
    nv4690_t *dev = (nv4690_t *) priv;
    uint32_t  off = addr - dev->mem2_base;

    NV4690_LOG("NV4690: mem2 off %05X wr = %02X\n", off, val);

    switch (off) {
        case NV4690_W_STATUS:
            /* The driver reads the status then writes 0 to clear it;
             * any write clears the latch. */
            dev->win_status = 0;
            return;
        case NV4690_W_CONTROL:
            /* Control latch: the driver writes 0x00/0xD0/0xE0/0xF0 or a
             * computed page/mode value, and reads it back. */
            dev->win_control = val;
            return;
        default:
            break;
    }

    /* Magic and status/checksum blocks are read-only on the card. */
    switch (off) {
        case NV4690_W_MAGIC0:
        case NV4690_W_MAGIC1:
            return;
        default:
            break;
    }
    if ((off >= NV4690_W_STAT0 && off <= 0x0fff) ||
        (off >= NV4690_W_STAT1 && off <= 0x1fff))
        return;

    /* NVRAM data: direct 32 K map. */
    if (off < NV4690_NVRAM_SIZE)
        dev->nvram[off] = val;
}

/* ------------------------------------------------------------------------
 * 1 K control region (BAR1)
 * ---------------------------------------------------------------------- */
static uint8_t
nv4690_mem1_readb(uint32_t addr, void *priv)
{
    nv4690_t *dev = (nv4690_t *) priv;
    uint32_t  off = addr - dev->mem1_base;
    uint8_t   ret = 0;

    switch (off) {
        case 0x0000: ret = dev->nvram_pagesel & 0xFF; break;
        case 0x0001: ret = (dev->nvram_pagesel >> 8) & 0xFF; break;
        case 0x0002: ret = dev->reg_status & 0xFF; break;
        case 0x0003: ret = (dev->reg_status >> 8) & 0xFF; break;
        case 0x0004: ret = dev->reg_control & 0xFF; break;
        case 0x0005: ret = (dev->reg_control >> 8) & 0xFF; break;
        default: ret = 0; break;
    }

    NV4690_LOG("NV4690: mem1 off %04X rd = %02X (byte)\n", off, ret);
    return ret;
}

static uint16_t
nv4690_mem1_readw(uint32_t addr, void *priv)
{
    nv4690_t *dev = (nv4690_t *) priv;
    uint32_t  off = addr - dev->mem1_base;

    uint16_t ret;

    switch (off) {
        case NV4690_REG_PAGESEL:
            ret = dev->nvram_pagesel;
            break;
        case NV4690_REG_STATUS:
            ret = dev->reg_status;
            break;
        case NV4690_REG_CONTROL:
            ret = dev->reg_control;
            break;
        default:
            ret = 0x0000;
            break;
    }

    NV4690_LOG("NV4690: mem1 off %04X rd = %04X\n", off, ret);

    return ret;
}

static void
nv4690_mem1_writew(uint32_t addr, uint16_t val, void *priv)
{
    nv4690_t *dev = (nv4690_t *) priv;
    uint32_t  off = addr - dev->mem1_base;

    NV4690_LOG("NV4690: mem1 off %04X wr = %04X\n", off, val);

    switch (off) {
        case NV4690_REG_PAGESEL:
            dev->nvram_pagesel = val & 0x0007;
            break;
        case NV4690_REG_CONTROL:
            dev->reg_control   = val;
            break;
        default:
            break;
    }
}

/* ------------------------------------------------------------------------
 * 16 I/O ports (BAR0)
 * ---------------------------------------------------------------------- */
static uint8_t
nv4690_io_readb(uint16_t port, void *priv)
{
    nv4690_t *dev = (nv4690_t *) priv;
    int       off = port - dev->io_base;
    uint8_t   ret;


    switch (off & 0xf) {
        case 0x0:
            ret = dev->reg_status & 0xff;
            break;
        case 0x1:
            ret = dev->reg_control & 0xff;
            break;
        case 0x3:
            ret = dev->reg_mcr & 0xff;
            break;
        case 0x4:
            /* 16550A LSR: 0=DR 1=OE 2=PE 3=FE 4=BI 5=THRE 6=TE. */
            ret = dev->reg_lsr & 0xff;
            break;
        case 0x5: {
            uint32_t base = (dev->nvram_pagesel & 7) << 12;
            ret = dev->nvram[base & (NV4690_NVRAM_SIZE - 1)];
            break;
        }
        default:
            ret = 0x00;
            break;
    }

    NV4690_LOG("NV4690: io port %04X (off %d) rd = %02X\n", port, off, ret);

    return ret;
}

static void
nv4690_io_writeb(uint16_t port, uint8_t val, void *priv)
{
    nv4690_t *dev = (nv4690_t *) priv;
    int       off = port - dev->io_base;

    NV4690_LOG("NV4690: io port %04X (off %d) wr = %02X\n", port, off, val);

    switch (off & 0xf) {
        case 0x1:
            dev->reg_control = (dev->reg_control & 0xff00) | val;
            break;
        case 0x3:
            dev->reg_mcr = (dev->reg_mcr & 0xff00) | val;
            break;
        case 0x4:
            dev->reg_lsr &= ~(val & 0x38);
            break;
        default:
            break;
    }
}

/* ------------------------------------------------------------------------
 * Region enable/disable (BAR decoding)
 * ---------------------------------------------------------------------- */
static void
nv4690_set_io(nv4690_t *dev)
{
    if (dev->io_enabled) {
        io_removehandler(dev->io_base, NV4690_IO_SIZE,
                         nv4690_io_readb, NULL, NULL, nv4690_io_writeb, NULL, NULL, dev);
        dev->io_enabled = 0;
    }
    if (dev->io_base && (dev->pci_regs[0][PCI_REG_COMMAND] & PCI_COMMAND_L_IO)) {
        io_sethandler(dev->io_base, NV4690_IO_SIZE,
                      nv4690_io_readb, NULL, NULL,
                      nv4690_io_writeb, NULL, NULL, dev);
        dev->io_enabled = 1;
    }

    NV4690_LOG("NV4690: io region base %04X enabled=%d cmd=%02X\n",
               dev->io_base, dev->io_enabled, dev->pci_regs[0][PCI_REG_COMMAND]);
}

static void
nv4690_set_mem(nv4690_t *dev)
{
    if (dev->pci_regs[0][PCI_REG_COMMAND] & PCI_COMMAND_L_MEM) {
        if (dev->mem1_base)
            mem_mapping_set_addr(&dev->mem1_mapping, dev->mem1_base, NV4690_MEM1_SIZE);
        else
            mem_mapping_disable(&dev->mem1_mapping);
        if (dev->mem2_base)
            mem_mapping_set_addr(&dev->mem2_mapping, dev->mem2_base, NV4690_MEM2_SIZE);
        else
            mem_mapping_disable(&dev->mem2_mapping);
    } else {
        mem_mapping_disable(&dev->mem1_mapping);
        mem_mapping_disable(&dev->mem2_mapping);
    }

    NV4690_LOG("NV4690: mem regions mem1 %08X mem2 %08X cmd=%02X\n",
               dev->mem1_base, dev->mem2_base, dev->pci_regs[0][PCI_REG_COMMAND]);
}

/* ------------------------------------------------------------------------
 * PCI config-space access
 * ---------------------------------------------------------------------- */
static uint8_t nv4690_pci_read_val(int func, int addr, int len, void *priv);

static uint8_t
nv4690_pci_read(int func, int addr, int len, void *priv)
{
    uint8_t ret = nv4690_pci_read_val(func, addr, len, priv);

    NV4690_LOG("NV4690: cfg rd f%d reg %02X = %02X\n", func, addr, ret);

    return ret;
}

static uint8_t
nv4690_pci_read_val(int func, int addr, UNUSED(int len), void *priv)
{
    nv4690_t *dev = (nv4690_t *) priv;

    /*
     * Functions 2-7 do not exist on this card; the BIOS expects 0xFF
     * for every config byte of a non-existent function.
     */
    if (func > 1)
        return 0xff;

    if (func == 1) {
        /* Function 1: 16550 SIO serial. */
        switch (addr) {
            case 0x00:
                return NV4690_VENDOR & 0xff;
            case 0x01:
                return (NV4690_VENDOR >> 8) & 0xff;
            case 0x02:
                return NV4690_DID_F1 & 0xff;
            case 0x03:
                return (NV4690_DID_F1 >> 8) & 0xff;
            case 0x04:
                return dev->pci_regs[1][PCI_REG_COMMAND] & 0xff;
            case 0x05:
                return dev->pci_regs[1][PCI_REG_COMMAND] >> 8;
            case 0x06:
                return dev->pci_regs[1][PCI_REG_STATUS_L] & 0xff;
            case 0x07:
                return dev->pci_regs[1][PCI_REG_STATUS_L] >> 8;
            case 0x08:
                return NV4690_REV;
            case 0x09:
                return 0x02; /* prog-if: 16550 */
            case 0x0b:
                return 0x07; /* class: communication controller */
            case 0x0a:
                return 0x00; /* subclass: serial */
            case 0x0e:
                return 0x80; /* header type: matches the real card */
            case 0x3c:
                return 0x05; /* int line (legacy 5, routed to IRQ 17) */
            case 0x2c:
                return NV4690_VENDOR & 0xff;
            case 0x2d:
                return (NV4690_VENDOR >> 8) & 0xff;
            case 0x2e:
                return NV4690_SUBSYS1 & 0xff;
            case 0x2f:
                return (NV4690_SUBSYS1 >> 8) & 0xff;
            case 0x3d:
                return PCI_INTB; /* pin B */
            default:
                return 0x00;
        }
    }

    /* Function 0: NVRAM controller. */
    switch (addr) {
        case 0x00:
            return NV4690_VENDOR & 0xff;
        case 0x01:
            return (NV4690_VENDOR >> 8) & 0xff;
        case 0x02:
            return NV4690_DID_F0 & 0xff;
        case 0x03:
            return (NV4690_DID_F0 >> 8) & 0xff;
        case PCI_REG_COMMAND:
            return dev->pci_regs[0][PCI_REG_COMMAND];
        case PCI_REG_STATUS_L:
            return dev->pci_regs[0][PCI_REG_STATUS_L];
        case PCI_REG_REVISION:
            return NV4690_REV;
        case PCI_REG_PROG_IF:
            return dev->pci_regs[0][PCI_REG_PROG_IF];
        case PCI_REG_SUBCLASS:
            return 0x80; /* other */
        case PCI_REG_CLASS:
            return 0x08; /* class: system peripheral (matches real card) */
        case PCI_REG_CACHELINE_SIZE:
            return dev->pci_regs[0][PCI_REG_CACHELINE_SIZE];
        case PCI_REG_LATENCY_TIMER:
            return dev->pci_regs[0][PCI_REG_LATENCY_TIMER];
        case PCI_REG_HEADER_TYPE:
            return 0x80; /* matches the real card (not "multifunction" bit) */
        case 0x0f: /* BIST */
            return 0x00;

        /* BAR0: I/O, 16 bytes.  Hardware zeroes the size/alignment bits on
         * readback, so an all-ones probe reads back 0x..F1 (=> 16 B size);
         * only the I/O flag bit is preserved (see net_pcnet.c BAR0). */
        case PCI_REG_BAR0_BYTE0:
            return ((nv4690_bar(dev, 0) & 0xfffffff0) | 0x01) & 0xff;
        case PCI_REG_BAR0_BYTE1:
            return (nv4690_bar(dev, 0) >> 8) & 0xff;
        case PCI_REG_BAR0_BYTE2:
            return (nv4690_bar(dev, 0) >> 16) & 0xff;
        case PCI_REG_BAR0_BYTE3:
            return (nv4690_bar(dev, 0) >> 24) & 0xff;

        /* BAR1: Memory, 1 K.  Readback zeroes the low 10 alignment bits,
         * so an all-ones probe reads back 0xFFFFFC00 (=> 1 K size); no size
         * bits are ORed (see net_pcnet.c / net_tulip.c). */
        case PCI_REG_BAR1_BYTE0:
            return (nv4690_bar(dev, 1) & 0xfffffc00) & 0xff;
        case PCI_REG_BAR1_BYTE1:
            return (nv4690_bar(dev, 1) & 0xfffffc00) >> 8 & 0xff;
        case PCI_REG_BAR1_BYTE2:
            return (nv4690_bar(dev, 1) & 0xfffffc00) >> 16 & 0xff;
        case PCI_REG_BAR1_BYTE3:
            return (nv4690_bar(dev, 1) & 0xfffffc00) >> 24 & 0xff;

        /* BAR2 (0x18-0x1B): unused on the real card - reads back 0. */
        case PCI_REG_BAR2_BYTE0:
        case PCI_REG_BAR2_BYTE1:
        case PCI_REG_BAR2_BYTE2:
        case PCI_REG_BAR2_BYTE3:
            return 0x00;

        /* BAR3: Memory, 128 K.  Readback zeroes the low 18 alignment bits,
         * so an all-ones probe reads back 0xFFFE0000 (=> 128 K size). */
        case PCI_REG_BAR3_BYTE0:
            return (nv4690_bar(dev, 3) & 0xfffe0000) & 0xff;
        case PCI_REG_BAR3_BYTE1:
            return (nv4690_bar(dev, 3) & 0xfffe0000) >> 8 & 0xff;
        case PCI_REG_BAR3_BYTE2:
            return (nv4690_bar(dev, 3) & 0xfffe0000) >> 16 & 0xff;
        case PCI_REG_BAR3_BYTE3:
            return (nv4690_bar(dev, 3) & 0xfffe0000) >> 24 & 0xff;

        case 0x2c:
            return NV4690_VENDOR & 0xff;
        case 0x2d:
            return (NV4690_VENDOR >> 8) & 0xff;
        case 0x2e:
            return NV4690_SUBSYS & 0xff;
        case 0x2f:
            return (NV4690_SUBSYS >> 8) & 0xff;

        case PCI_REG_INT_LINE:
            return dev->pci_regs[0][PCI_REG_INT_LINE];
        case PCI_REG_INT_PIN:
            return PCI_INTA; /* pin A */
        default:
            return 0x00;
    }
}

static void
nv4690_pci_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    nv4690_t *dev = (nv4690_t *) priv;

    NV4690_LOG("NV4690: cfg wr f%d reg %02X = %02X\n", func, addr, val);

    if (func == 1) {
        /* Function 1 has no BARs; only command/status are kept. */
        switch (addr) {
            case PCI_REG_COMMAND:
                dev->pci_regs[1][PCI_REG_COMMAND] = val;
                break;
            case PCI_REG_STATUS_L:
                dev->pci_regs[1][PCI_REG_STATUS_L] = val;
                break;
            default:
                break;
        }
        return;
    }
    if (func > 1)
        return; /* non-existent function */

    switch (addr) {
        case PCI_REG_COMMAND:
            dev->pci_regs[0][PCI_REG_COMMAND] = val;
            nv4690_set_io(dev);
            nv4690_set_mem(dev);
            break;
        case PCI_REG_STATUS_L:
            dev->pci_regs[0][PCI_REG_STATUS_L] = val;
            break;

        /* BAR0: I/O base (16 bits, 16-aligned). */
        case PCI_REG_BAR0_BYTE0:
        case PCI_REG_BAR0_BYTE1:
            nv4690_bar_set_byte(dev, 0, addr & 1, val);
            dev->io_base = nv4690_bar(dev, 0) & 0xffff0;
            nv4690_set_io(dev);
            break;

        /* BAR1: Memory base (1 K-aligned, 32-bit address). */
        case PCI_REG_BAR1_BYTE0:
        case PCI_REG_BAR1_BYTE1:
        case PCI_REG_BAR1_BYTE2:
        case PCI_REG_BAR1_BYTE3:
            nv4690_bar_set_byte(dev, 1, (addr - PCI_REG_BAR1_BYTE0) & 3, val);
            dev->mem1_base = nv4690_bar(dev, 1) & 0xfffffc00;
            nv4690_set_mem(dev);
            break;

        /* BAR2 (0x18-0x1B): unused on the real card; writes have no effect. */
        case PCI_REG_BAR2_BYTE0:
        case PCI_REG_BAR2_BYTE1:
        case PCI_REG_BAR2_BYTE2:
        case PCI_REG_BAR2_BYTE3:
            break;

        /* BAR3: Memory base (128 K-aligned: low 18 bits zero). */
        case PCI_REG_BAR3_BYTE0:
        case PCI_REG_BAR3_BYTE1:
        case PCI_REG_BAR3_BYTE2:
        case PCI_REG_BAR3_BYTE3:
            nv4690_bar_set_byte(dev, 3, (addr - PCI_REG_BAR3_BYTE0) & 3, val);
            dev->mem2_base = nv4690_bar(dev, 3) & 0xfffe0000;
            nv4690_set_mem(dev);
            break;

        default:
            break;
    }
}

/* ------------------------------------------------------------------------
 * device init/close
 * ---------------------------------------------------------------------- */
static inline void
nv4690_bar_init(nv4690_t *dev)
{
    /*
     * Start with the address spaces inactive (BARs = 0)
     */
    dev->io_base   = 0;
    dev->mem1_base = 0;
    dev->mem2_base = 0;

    dev->pci_bar[0].addr = 0;
    dev->pci_bar[1].addr = 0;
    dev->pci_bar[2].addr = 0; /* BAR2 unused on the real card */
    dev->pci_bar[3].addr = 0;
}

/* ------------------------------------------------------------------------
 * device init/close
 * ---------------------------------------------------------------------- */
static void *
nv4690_init(UNUSED(const device_t *info))
{
    nv4690_t *dev = calloc(1, sizeof(nv4690_t));
    FILE     *fp   = NULL;
    int       loaded = 0;

    dev->nvram = calloc(1, NV4690_NVRAM_SIZE);


    {
        int len = strlen(machine_get_internal_name()) + 12;
        dev->nvram_fn = (char *) calloc(1, len + 1);
        snprintf(dev->nvram_fn, len + 1, "%s_nv4690.nvr", machine_get_internal_name());
    }

    fp = nvr_fopen(dev->nvram_fn, "rb");
    if (fp != NULL) {
        if (fread(dev->nvram, 1, NV4690_NVRAM_SIZE, fp) == NV4690_NVRAM_SIZE)
            loaded = 1;
        fclose(fp);
    }
    if (!loaded)
        nv4690_nvr_defaults(dev);

    dev->nvram_pagesel = 0;
    dev->reg_lsr = 0x60;   /* THRE | TE, 16550A power-up state */
    dev->win_status = 0;
    dev->win_control = 0;
    nv4690_bar_init(dev);

    /* Memory mappings (disabled until the OS decodes the BARs). */
    mem_mapping_add(&dev->mem1_mapping, 0, NV4690_MEM1_SIZE,
                    nv4690_mem1_readb, nv4690_mem1_readw, NULL,
                    NULL, nv4690_mem1_writew, NULL,
                    NULL, 0, dev);
    mem_mapping_add(&dev->mem2_mapping, 0, NV4690_MEM2_SIZE,
                    nv4690_mem2_readb, NULL, NULL,
                    nv4690_mem2_writeb, NULL, NULL,
                    NULL, 0, dev);
    mem_mapping_disable(&dev->mem1_mapping);
    mem_mapping_disable(&dev->mem2_mapping);

    dev->pci_regs[0][PCI_REG_COMMAND] = 0x03; /* IO + MEM enabled */
    dev->pci_regs[0][PCI_REG_STATUS_L] = 0x02; /* ready */

    nv4690 = dev;

    /* One slot, multifunction: func 0 (NVRAM) + func 1 (16550). */
    pci_add_card(PCI_ADD_NORMAL, nv4690_pci_read, nv4690_pci_write, dev, &dev->pci_slot);

    NV4690_LOG("NV4690: init pci slot %02X, io %04X, mem1 %08X, mem2 %08X\n",
               dev->pci_slot, dev->io_base, dev->mem1_base, dev->mem2_base);

    return dev;
}

static void
nv4690_close(void *priv)
{
    nv4690_t *dev = (nv4690_t *) priv;

    if (dev->io_enabled)
        io_removehandler(dev->io_base, NV4690_IO_SIZE,
                         nv4690_io_readb, NULL, NULL, nv4690_io_writeb, NULL, NULL, dev);
    mem_mapping_disable(&dev->mem1_mapping);
    mem_mapping_disable(&dev->mem2_mapping);

    /* Persist the NVRAM so it survives power cycles, like the real card. */
    if (dev->nvram_fn != NULL) {
        FILE *fp = nvr_fopen(dev->nvram_fn, "wb");
        if (fp != NULL) {
            (void) fwrite(dev->nvram, 1, NV4690_NVRAM_SIZE, fp);
            fclose(fp);
        }
        free(dev->nvram_fn);
    }

    free(dev->nvram);
    free(dev);
}

/* ------------------------------------------------------------------------
 * device reset
 * ---------------------------------------------------------------------- */
static void
nv4690_reset(void *priv)
{
    nv4690_t *dev = (nv4690_t *) priv;

    dev->reg_lsr       = 0x60; /* THRE | TE, 16550A power-up state */
    dev->reg_mcr       = 0;
    dev->reg_status    = 0;
    dev->reg_control   = 0;
    dev->nvram_pagesel = 0;
    dev->win_status    = 0;
    dev->win_control   = 0;
}

const device_t nvram4690_device = {
    .name          = "IBM 4690 POS Controller NVRAM (PCI 1014:0295)",
    .internal_name = "nvram4690",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = nv4690_init,
    .close         = nv4690_close,
    .reset         = nv4690_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
