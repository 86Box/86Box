/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the Crystal (later Cirrus Logic) CS8900A ISA Ethernet
 *          controller.
 *
 *          The chip has 4 KB of buffer RAM and registers, the "PacketPage",
 *          reached through eight 16-bit I/O ports or a 4 KB memory window.
 *          There are no jumpers: the I/O base, the interrupt pin and the
 *          station address come from a 93C46 EEPROM that is loaded at every
 *          reset, and which the drivers read for the settings of their own.
 *
 *          Written against "CS8900A Product Data Sheet", Cirrus Logic
 *          DS271PP4, April 2001. The section, table and figure numbers below
 *          are that revision's; DS271F2 (2004) numbers some differently.
 *          The drivers' part of the EEPROM is described in application note
 *          AN83, "CS8900A Ethernet Controller Technical Reference Manual",
 *          Cirrus Logic AN83REV3, June 2001, and the 8-bit mode in AN181,
 *          "Using the Crystal CS8900A in 8-Bit Mode", AN181REV1, January 2000.
 *
 *          The boards modelled are:
 *            - A plain ISA adapter, wired as in tables 1 and 2: INTRQ0-3 to
 *              IRQ 10, 11, 12 and 5, and DMARQ0-2 to DRQ 5, 6 and 7. The I/O
 *              base is set by the chip.
 *            - The same for an 8-bit bus, wired as in AN181: SBHE is tied
 *              high, and there is no interrupt, memory window, DMA or
 *              EEPROM. The driver has to poll the chip and give it its station
 *              address.
 *              Without an EEPROM the chip is at 300h. AN181's diagram only
 *              has a CHIPSEL from decoding outside of the chip. It is our
 *              choice to have the board decode the base in the settings, with
 *              the chip still seeing 300h, as on the TS-ETH10.
 *            - The Technologic Systems TS-ETH10 PC/104 module. A CPLD
 *              decodes the I/O base chosen by jumpers, and the chip always
 *              sees 300h. INTRQ2 is wired to IRQ 12, and INTRQ3 to the
 *              CPLD, which passes it to the IRQ chosen by a jumper. Neither
 *              the memory window nor DMA is wired.
 *
 *          Not implemented:
 *            - DMAextend, which only shows on the bus: it moves the edge of
 *              DMARQ, and lets go of the bus between two words.
 *            - The boot PROM decode, hardware standby and suspend (the
 *              SLEEP pin is strapped high), and boundary scan.
 *            - External address decode logic (ELSEL and UseSA), and the time
 *              domain reflectometer: TDR always reads 0.
 *
 *          Known differences from the chip:
 *            - The host network has no collisions, late collisions or damaged
 *              frames, so those are only seen in the chip's test modes.
 *            - Nothing is attached to the AUI: what is sent there reports a
 *              loss of carrier. There is no loopback plug for 10BASE-T.
 *            - A frame that finds no buffer space is lost, as on the chip
 *              (4.4.14). The data sheet does not say when in the frame that
 *              is decided. Here it is at the start.
 *            - The chip's 4 KB are for frames and registers (4.1.1), shared
 *              by transmit and receive as needed (4.7). The data sheet does
 *              not say how much of it frames can have: here it is all.
 *            - All of a receive frame can be read in any order through the
 *              memory window, not just its first 118 bytes (4.8.2).
 *            - After a reset the chip is in 8-bit mode until SBHE changes
 *              (AN83). On a 16-bit bus it is in 16-bit mode at once here, as
 *              any transfer on the bus of a word or an odd byte changes SBHE.
 *            - The data port and the PacketPage addresses from 0400h on share
 *              one position in the frame, so what was read in order by one is
 *              not read again by the other. The data sheet has the port read
 *              these same locations (4.7.1), but not what a mix of both does.
 *            - The TxCMD port reads as register 9, which has the last command.
 *              The data sheet has the port as write-only (table 17), but
 *              Crystal's NDIS and ODI drivers look for the register's number.
 *            - A word at an odd I/O port is taken as the one at the even port
 *              below it. AN83 says that the chip does not support those.
 *            - PCap and the network switches only pass on the frames for the
 *              MAC address in the settings, even if a guest gives the chip
 *              another one.
 *            - DMA moves a word every 1.25 us, five clocks of the 4 MHz that
 *              the DMA controllers of an 8 MHz AT run at (IBM's "Personal
 *              Computer AT Technical Reference", March 1986, p. 1-7). They are
 *              written up to 22 at a time, and the CPU is not held up.
 *            - The holes between frames in the host's DMA buffer (5.4.6) are
 *              written as 0 and are in the DMA byte count. The data sheet
 *              has neither, but the controller only gets past them if they
 *              are transferred.
 *            - A stream (5.6) goes to the host by DMA as a whole, so only
 *              RxDMAFrame is reported at its end. The data sheet also has an
 *              RxOK interrupt there, but does not say for which frame.
 *            - The options in the EEPROM for the drivers are settings if what
 *              they are for is emulated, and it is up to the driver to follow
 *              them. The others are at AN83's defaults:
 *                - Full duplex: frames can always go both ways at once here,
 *                  and TestCTL's FDX bit only matters for the loopback test.
 *                - LoRxSquelch and PolarityDis: the cable has no levels.
 *                - IOCHRDY: a read always takes as long as with it.
 *                - UseSA: the memory window is always decoded by the chip.
 *                - The optimization for a kind of system: nothing on the
 *                  chip, and no driver that was tried reads it.
 *                - Boot PROM, 10BASE-2, AUI, LA decode, hardware standby.
 *              On the TS-ETH10, the memory window and DMA are not wired.
 *            - StreamTransfer can overrun the DMA buffer of Linux 2.4, which
 *              then crashes: the chip only protects the space that the host
 *              has learned of (5.4.5).
 *            - The EEPROM is made from the settings, and kept in a file once
 *              a guest has written to it. It is made again when a setting
 *              is changed, which loses what the guest wrote.
 *
 * Authors: Nathan Lewis
 *
 *          Copyright 2026 Nathan Lewis.
 */
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/dma.h>
#include <86box/io.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/pic.h>
#include <86box/random.h>
#include <86box/thread.h>
#include <86box/timer.h>
#include <86box/network.h>
#include <86box/nvr.h>
#include <86box/plat_unused.h>

/* I/O ports (table 17). */
#define PORT_DATA0  0x00
#define PORT_DATA1  0x02
#define PORT_TXCMD  0x04
#define PORT_TXLEN  0x06
#define PORT_ISQ    0x08
#define PORT_PPPTR  0x0a
#define PORT_PPDAT0 0x0c
#define PORT_PPDAT1 0x0e

/* PacketPage addresses (4.1, 4.2). */
#define PP_ID       0x000
#define PP_REV      0x002
#define PP_IOBASE   0x020
#define PP_INTNUM   0x022
#define PP_DMACH    0x024
#define PP_DMASOF   0x026
#define PP_DMACOUNT 0x028
#define PP_DMABYTES 0x02a
#define PP_MEMBASE  0x02c
#define PP_EECMD    0x040
#define PP_EEDATA   0x042
#define PP_RXCOUNT  0x050
#define PP_RXCFG    0x102
#define PP_RXCTL    0x104
#define PP_TXCFG    0x106
#define PP_TXCMD_RO 0x108
#define PP_BUFCFG   0x10a
#define PP_LINECTL  0x112
#define PP_SELFCTL  0x114
#define PP_BUSCTL   0x116
#define PP_TESTCTL  0x118
#define PP_ISQ      0x120
#define PP_RXEVENT  0x124
#define PP_TXEVENT  0x128
#define PP_BUFEVENT 0x12c
#define PP_RXMISS   0x130
#define PP_TXCOL    0x132
#define PP_LINEST   0x134
#define PP_SELFST   0x136
#define PP_BUSST    0x138
#define PP_TDR      0x13c
#define PP_TXCMD    0x144
#define PP_TXLEN    0x146
#define PP_LAF      0x150
#define PP_IA       0x158
#define PP_RXFRAME  0x400
#define PP_TXFRAME  0xa00

/* The registers from 100h to 13Fh carry their number in bits 0-5. */
#define REG_RXEVENT  0x04
#define REG_TXEVENT  0x08
#define REG_BUFEVENT 0x0c
#define REG_RXMISS   0x10
#define REG_TXCOL    0x12
#define REG_NUMBER   0x003f

/* The product identification code (4.3.1). */
#define CHIP_ID      0x630e
#define CHIP_REV     0x0900 /* CS8900A revision D */

/* RxCFG, RxEvent and RxCTL have the frame status bits in common. */
#define RXCFG_SKIP_1    0x0040
#define RXCFG_STREAM    0x0080
#define RXCFG_DMAONLY   0x0200
#define RXCFG_AUTODMA   0x0400
#define RXCFG_BUFFERCRC 0x0800
#define RXE_IAHASH      0x0040
#define RXE_OK          0x0100
#define RXE_HASHED      0x0200
#define RXE_INDIVIDUAL  0x0400
#define RXE_BROADCAST   0x0800
#define RXE_CRCERROR    0x1000
#define RXE_RUNT        0x2000
#define RXE_EXTRADATA   0x4000
#define RXE_STATUS      (RXE_OK | RXE_CRCERROR | RXE_RUNT | RXE_EXTRADATA)
#define RXCTL_IAHASH    0x0040
#define RXCTL_PROMISC   0x0080
#define RXCTL_MULTICAST 0x0200
#define RXCTL_INDIV     0x0400
#define RXCTL_BROADCAST 0x0800

/* TxCFG and TxEvent have the same layout, but for the collision count. */
#define TXE_LOSSOFCRS    0x0040
#define TXE_SQEERROR     0x0080
#define TXE_OK           0x0100
#define TXE_STATUS       0x87c0
#define TXE_COLL_SHIFT   11
#define TXE_COLL_MASK    0x7800
#define TXE_16COLL       0x8000
#define TXCFG_ANYCOLL    0x0800

#define TXCMD_START      0x00c0
#define TXCMD_FORCE      0x0100
#define TXCMD_ONECOLL    0x0200
#define TXCMD_INHIBITCRC 0x1000
#define TXCMD_PADDIS     0x2000

/* BufCFG and BufEvent. */
#define BUF_SWINT         0x0040
#define BUF_RXDMA         0x0080
#define BUF_RDY4TX        0x0100
#define BUF_TXUNDERRUN    0x0200
#define BUF_RXMISS        0x0400
#define BUF_RX128         0x0800
#define BUF_TXCOLOVF      0x1000 /* BufCFG only */
#define BUF_MISSOVF       0x2000 /* BufCFG only */
#define BUF_RXDEST        0x8000
#define BUF_EVENTS        (BUF_RDY4TX | BUF_TXUNDERRUN | BUF_RXMISS | BUF_RX128 | BUF_RXDEST)

#define LINECTL_RXON      0x0040
#define LINECTL_TXON      0x0080
#define LINECTL_AUIONLY   0x0100
#define LINECTL_AUTO      0x0200

#define LINEST_LINKOK     0x0080
#define LINEST_AUI        0x0100
#define LINEST_10BT       0x0200
#define LINEST_POLARITY   0x1000
#define LINEST_CRS        0x4000

#define SELFCTL_RESET     0x0040
#define SELFCTL_SUSPEND   0x0100

#define SELFST_INITD      0x0080
#define SELFST_SIBUSY     0x0100
#define SELFST_EEPROM     0x0200
#define SELFST_EEPROMOK   0x0400
#define SELFST_EESIZE     0x1000

#define BUSCTL_RESETRXDMA 0x0040
#define BUSCTL_MEMORYE    0x0400
#define BUSCTL_DMABURST   0x0800
#define BUSCTL_RXDMASIZE  0x2000
#define BUSCTL_ENABLEIRQ  0x8000

#define BUSST_TXBIDERR    0x0080
#define BUSST_RDY4TX      0x0100

#define TESTCTL_DISABLELT 0x0080
#define TESTCTL_ENDECLOOP 0x0200
#define TESTCTL_AUILOOP   0x0400
#define TESTCTL_FDX       0x4000

#define EEPROM_WORDS      64
#define EEPROM_DRIVER     0x1c /* where AN83's Driver Configuration Block starts */

/* Its options for the driver (AN83, table 8). ISA Configuration Flags: */
#define EE_ISA_CONFIG     0x1f
#define EE_ISA_MEMORY     0x8000
#define EE_ISA_STREAM     0x2000
#define EE_ISA_DMABURST   0x1000
#define EE_ISA_RXDMAONLY  0x0800
#define EE_ISA_AUTORXDMA  0x0400
#define EE_ISA_DMA64K     0x0200
#define EE_ISA_IOCHRDY    0x0100
#define EE_ISA_USESA      0x0080
#define EE_ISA_NODMA      0x0030
#define EE_ISA_NOCARE     (EE_ISA_IOCHRDY | EE_ISA_USESA) /* on by default */
/* PacketPage Memory Base: */
#define EE_MEMBASE        0x20
/* Transmission Control: */
#define EE_XMIT           0x23
#define EE_XMIT_IMM       0x0040
/* Adapter Configuration: */
#define EE_ADAPTER        0x24
#define EE_ADAPTER_DOS    0x0800 /* "Optimization Flags", the default */
#define EE_ADAPTER_10BT   0x0001

#define ETH_MIN           60 /* without the CRC */
#define ETH_MAX           1514
#define ETH_CRC           4
#define ETH_PREAMBLE      8
#define ETH_IFG           12
#define BYTE_USEC         0.8

#define CS_RAM_SIZE       4096
#define RX_QUEUE          64
#define RX_HEADER         4 /* RxStatus and RxLength */
#define RX_MAX            1518
#define WIRE_QUEUE        16 /* what network_rx_queue() can pass on at once */
#define TX_QUEUE          32
#define TX_REPORTS        32

/* A DMA cycle is five clocks of 4 MHz on an 8 MHz AT. */
#define DMA_WORD_USEC     1.25
#define DMA_BURST_WORDS   22  /* in 28 us, the length of a burst (5.4.4) */
#define DMA_GAP_USEC      1.3 /* between two bursts */
/* StreamTransfer (5.6). */
#define STREAM_USEC       52  /* the longest gap between two frames */
#define STREAM_CYCLE      8   /* frames to an interrupt */

/* What the byte read latch holds: a memory address, a port, or nothing. */
#define LATCH_MEMORY      0x8000
#define LATCH_NONE        0xffff

#define RESET_USEC        10000 /* 3.3.2 */
#define INTRQ_LOW_USEC    1.6   /* 5.1 */
/* EEPROM commands (table 7). */
#define EE_READ_USEC      25
#define EE_WRITE_USEC     10000
#define EE_CMD_USEC       9

enum {
    STREAM_OFF = 0,
    STREAM_HELD,   /* one good frame is in, and may be the first of a stream */
    STREAM_ACTIVE,
    STREAM_ENDING  /* the last frames are on their way to the host */
};

enum {
    CS8900_ISA = 0,
    CS8900_TSETH10
};

/* What a board can have wires for. Without them, the chip's pins go nowhere,
   and the board has no settings for it. */
#define WIRED_MEMORY 0x01 /* the memory strobes and the address lines */
#define WIRED_DMA    0x02 /* the DMARQ and DMACK pins */

#define IRQ_JUMPER   0xff /* an INTRQ pin that jumpers connect to an IRQ */

typedef struct cs8900_board_t {
    uint8_t  oui[3];
    uint8_t  wired;
    uint8_t  fits_8bit;    /* works in an 8-bit slot, with only the ports */
    uint8_t  intrq_irq[4]; /* IRQ of each INTRQ pin, 0 = none */
    uint8_t  dmarq_drq[3]; /* DRQ of each DMARQ pin, 0 = none */
    uint16_t chip_base;    /* where the board's own decoder puts the chip,
                              0 = the chip decodes the address itself */
} cs8900_board_t;

static const cs8900_board_t cs8900_boards[] = {
    [CS8900_ISA] = {
        .oui       = { 0x00, 0x60, 0x11 }, /* Crystal Semiconductor */
        .wired     = WIRED_MEMORY | WIRED_DMA,
        .fits_8bit = 1,
        .intrq_irq = { 10, 11, 12, 5 },    /* table 1 */
        .dmarq_drq = { 5, 6, 7 }           /* table 2 */
    },
    [CS8900_TSETH10] = {
        .oui       = { 0x00, 0xd0, 0x69 }, /* Technologic Systems */
        .wired     = 0,
        .intrq_irq = { 0, 0, 12, IRQ_JUMPER },
        .chip_base = 0x300
    }
};

typedef struct cs8900_rx_t {
    uint16_t event;    /* RxEvent without the register number */
    uint16_t status;   /* its RXE_STATUS bits; event may hold a hash index */
    uint16_t len;      /* as in RxLength */
    uint8_t  complete; /* the end of the frame has arrived */
    uint8_t  accepted; /* passed the acceptance filter, so it has data */
    uint8_t  queued;   /* the ISQ got a report of it as it ended */
    uint8_t  reported; /* the host has read the RxEvent */
    uint8_t  known;    /* the host knows of the frame: it is committed */
    uint8_t  drained;  /* read to its end, or skipped */
    uint8_t  stream;   /* part of a StreamTransfer */
    uint8_t  counted;  /* the host has read its final byte count */
    uint16_t used;     /* buffer space taken */
    uint8_t  data[RX_MAX + 2];
} cs8900_rx_t;

typedef struct cs8900_tx_t {
    uint16_t cmd;
    uint16_t len;
    uint16_t loaded;
    uint8_t  data[RX_MAX + 2];
} cs8900_tx_t;

/* A frame that is still to arrive. */
typedef struct cs8900_wire_t {
    uint16_t len; /* without its CRC */
    uint8_t  bad_crc;
    uint8_t  looped; /* from the chip's own transmitter */
    uint8_t  data[RX_MAX + ETH_CRC];
} cs8900_wire_t;

typedef struct cs8900_t {
    uint8_t wired;        /* WIRED_ bits */
    uint8_t eight_bit;    /* wired for an 8-bit bus */
    uint8_t intrq_irq[4]; /* IRQ each INTRQ pin is wired to, 0 = none */
    uint8_t dmarq_drq[3]; /* DRQ each DMARQ pin is wired to, 0 = none */

    uint16_t io_base;     /* where the ports are decoded now, 0 = nowhere */
    uint16_t jumper_base; /* base decoded outside of the chip, 0 = none */
    uint16_t chip_base;   /* the base that the chip then has to have */

    /* The registers that only hold their value, by PacketPage address. */
    uint8_t  regs[0x160];
    uint16_t pp_ptr;
    uint16_t read_latch;
    uint16_t read_latch_from; /* the word it is the high half of, or in 8-bit
                                 mode the port of the half not read yet */
    uint8_t  write_latch;

    char       nvr_name[64];
    uint16_t   eeprom_made[EEPROM_WORDS]; /* as the settings make it */
    uint16_t   eeprom[EEPROM_WORDS];
    uint8_t    eeprom_ok;
    uint8_t    eeprom_wen;
    pc_timer_t si_timer;    /* runs while SIBUSY is set */
    pc_timer_t reset_timer; /* runs until INITD is set */
    uint8_t    suspended;

    /* Interrupts. */
    int8_t     irq;       /* line that is raised, -1 = none */
    uint8_t    servicing; /* between the first ISQ read and the null word */
    pc_timer_t irq_timer; /* runs while the pin has to stay low */
    uint16_t   buf_event;
    uint16_t   rx_miss;
    uint16_t   tx_col;
    uint8_t    rx_miss_ovf;
    uint8_t    tx_col_ovf;

    /* Buffer RAM. */
    uint16_t ram_used;

    /* Receiver. */
    cs8900_rx_t rx[RX_QUEUE];
    uint8_t     rx_head;
    uint8_t     rx_count;
    uint16_t    rx_pos; /* where the host is in the visible frame */
    uint8_t     rx_active;
    uint8_t     rx_short; /* no space yet for all of the arriving frame */
    uint8_t     rx_stage;
    uint16_t    rx_until;               /* bytes that are in when rx_timer is due */
    uint16_t    rx_total;               /* bytes of the arriving frame, with its CRC */
    uint16_t    rx_final;               /* what the byte counter holds between frames */
    pc_timer_t  rx_timer;

    /* The next frames to arrive. The core hands them over in bursts. */
    cs8900_wire_t wire[WIRE_QUEUE];
    uint8_t       wire_head;
    uint8_t       wire_count;

    /* Receive DMA. */
    uint8_t    dma_only;      /* the frame on the wire began with RxDMAonly set */
    uint8_t    dma_started;   /* and one that did has ended: frames go to the host */
    uint8_t    dma_switched;  /* Auto-Switch DMA or a stream turned DMA on */
    uint8_t    dma_wanted;    /* and has to be, once the host is done with a frame */
    uint8_t    dma_none;      /* the host has read a count of 0 since the last frame */
    uint8_t    dma_active;    /* the oldest frame is on its way to the host */
    uint8_t    dma_drq;       /* the DRQ that is raised, 0 = none */
    uint8_t    dma_gap;       /* between two bursts */
    uint8_t    dma_frame;     /* RxDMAFrame */
    uint8_t    dma_report;    /* RxDMAFrame has not been read since it was set */
    uint16_t   dma_pos;       /* bytes of the frame that are over */
    uint16_t   dma_offset;    /* where the next frame goes in the host's buffer */
    uint16_t   dma_sof;
    uint16_t   dma_count;
    uint16_t   dma_bytes;
    uint32_t   dma_new;       /* bytes the host has not learned of */
    uint32_t   dma_committed; /* and those before them that it holds */
    pc_timer_t dma_timer;
    uint8_t    stream;
    uint8_t    stream_count; /* frames transferred in this cycle */
    pc_timer_t stream_timer; /* runs in the gap after a frame of a stream */

    /* Transmitter. */
    cs8900_tx_t tx[TX_QUEUE];
    uint8_t     tx_head;
    uint8_t     tx_count;
    uint16_t    tx_cmd;
    uint16_t    tx_len;
    uint8_t     tx_bid;   /* a bid waits for buffer space */
    uint8_t     tx_ready; /* a bid was granted: Rdy4TxNOW */
    uint8_t     tx_bid_err;
    uint8_t     tx_loading; /* the newest frame is being written */
    uint8_t     tx_active;
    uint16_t    tx_waited; /* bytes that were loaded when tx_timer was set */
    uint16_t    tx_sent;   /* bytes that are on the wire when it is due */
    uint16_t    tx_report[TX_REPORTS];
    uint8_t     tx_report_count;
    pc_timer_t  tx_timer;

    uint8_t       link_up;
    uint8_t       mac[6];
    netcard_t    *netcard;
    mem_mapping_t mapping;
} cs8900_t;

#ifdef ENABLE_CS8900_LOG
int cs8900_do_log = ENABLE_CS8900_LOG;

static void
cs8900_log(const char *fmt, ...)
{
    va_list ap;

    if (cs8900_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define cs8900_log(fmt, ...)
#endif

static void     cs8900_reset_chip(cs8900_t *dev);
static void     cs8900_suspend(cs8900_t *dev);
static uint16_t cs8900_pp_read(cs8900_t *dev, uint16_t addr);
static void     cs8900_tx_kick(cs8900_t *dev);
static void     cs8900_tx_grant(cs8900_t *dev, int late);
static cs8900_rx_t *cs8900_rx_visible(cs8900_t *dev);
static void     cs8900_dma_kick(cs8900_t *dev);
static void     cs8900_dma_start(cs8900_t *dev);
static void     cs8900_dma_signal(cs8900_t *dev);
static void     cs8900_dma_switch(cs8900_t *dev);
static void     cs8900_stream_frame(cs8900_t *dev, cs8900_rx_t *f);
static void     cs8900_stream_end(cs8900_t *dev);

static uint16_t
cs8900_reg(const cs8900_t *dev, uint16_t addr)
{
    return (uint16_t) (dev->regs[addr] | (dev->regs[addr + 1] << 8));
}

static void
cs8900_set_reg(cs8900_t *dev, uint16_t addr, uint16_t val)
{
    dev->regs[addr]     = (uint8_t) val;
    dev->regs[addr + 1] = (uint8_t) (val >> 8);
}

/* Every access by the guest starts here. The recompiler adds up its cycles
   late, and catching up runs the timers that have come due, which may be the
   chip's own: that must not happen halfway through an access. */
static void
cs8900_sync(void)
{
#ifdef USE_DYNAREC
    if (cpu_use_dynarec)
        update_tsc();
#endif
}

static uint32_t
cs8900_crc(const uint8_t *data, int len)
{
    uint32_t crc = 0xffffffff;

    for (int i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
    }
    return crc;
}

/* ---- interrupts ------------------------------------------------------------ */

/* Whether receive frames go to the host by DMA. They are not reported as
   RxEvent then (5.4.4). A transfer that has begun is finished. */
static int
cs8900_dma_mode(const cs8900_t *dev)
{
    return dev->dma_active || dev->dma_switched || (cs8900_reg(dev, PP_RXCFG) & RXCFG_DMAONLY);
}

/* Whether the ISQ reports a frame. The report is made as the frame ends (5.1).
   It is taken to stay if the interrupt is turned off later. The data sheet
   does not say what turning it on does for frames that are in already. Here
   they are reported: Linux closes the interface with the receiver on, and
   could not receive again if nothing told it of the frames in the buffer. */
static int
cs8900_rx_interrupts(const cs8900_t *dev, const cs8900_rx_t *f)
{
    return f->queued || (f->status & cs8900_reg(dev, PP_RXCFG));
}

/* A rejected frame that raises no interrupt. It only shows in RxEvent until
   there is another frame to report. */
static int
cs8900_rx_idle(const cs8900_t *dev, const cs8900_rx_t *f)
{
    return f->complete && !f->accepted && !cs8900_rx_interrupts(dev, f);
}

/* How many frames RxEvent may report. With DMA there is only the one that the
   host is on, as it has to finish that. */
static uint8_t
cs8900_rx_reports(cs8900_t *dev)
{
    return cs8900_dma_mode(dev) ? (cs8900_rx_visible(dev) != NULL) : dev->rx_count;
}

/* The next frame the host has not been told of, or NULL. A frame it already
   knows, and idle ones, may come before that one. */
static cs8900_rx_t *
cs8900_rx_unreported(cs8900_t *dev)
{
    uint8_t      count = cs8900_rx_reports(dev);
    cs8900_rx_t *idle  = NULL;
    cs8900_rx_t *f;

    for (uint8_t i = 0; i < count; i++) {
        f = &dev->rx[(dev->rx_head + i) % RX_QUEUE];
        if (f->reported)
            continue;
        if (!f->complete || f->stream)
            break;
        if (!cs8900_rx_idle(dev, f))
            return f;
        idle = f;
    }
    return idle;
}

/* The next frame that the ISQ reports, or NULL. One that has its interrupt off
   does not hold up those behind it. */
static cs8900_rx_t *
cs8900_rx_interrupting(cs8900_t *dev)
{
    uint8_t      count = cs8900_rx_reports(dev);
    cs8900_rx_t *f;

    for (uint8_t i = 0; i < count; i++) {
        f = &dev->rx[(dev->rx_head + i) % RX_QUEUE];
        if (f->stream) /* the interrupt is delayed (5.6.3) */
            break;
        if (f->complete && !f->reported && cs8900_rx_interrupts(dev, f))
            return f;
    }
    return NULL;
}

static int
cs8900_tx_enabled(const cs8900_t *dev, uint16_t event)
{
    uint16_t cfg = cs8900_reg(dev, PP_TXCFG);

    return (event & cfg & TXE_STATUS) || ((cfg & TXCFG_ANYCOLL) && (event & TXE_COLL_MASK));
}

/* The register at the front of the ISQ (5.1), or 0 when it is empty. */
static uint16_t
cs8900_isq_front(cs8900_t *dev)
{
    uint16_t bufcfg = cs8900_reg(dev, PP_BUFCFG);

    if (cs8900_rx_interrupting(dev) != NULL)
        return PP_RXEVENT;
    if (dev->tx_report_count && cs8900_tx_enabled(dev, dev->tx_report[0]))
        return PP_TXEVENT;
    /* SWint-X has no enable bit of its own. */
    if ((dev->buf_event & ((bufcfg & BUF_EVENTS) | BUF_SWINT)) || (dev->dma_report && (bufcfg & BUF_RXDMA)))
        return PP_BUFEVENT;
    if (dev->rx_miss_ovf && (bufcfg & BUF_MISSOVF))
        return PP_RXMISS;
    if (dev->tx_col_ovf && (bufcfg & BUF_TXCOLOVF))
        return PP_TXCOL;
    return 0;
}

static void
cs8900_irq_update(cs8900_t *dev)
{
    uint16_t pin = cs8900_reg(dev, PP_INTNUM);
    int8_t   irq = -1;

    if ((cs8900_reg(dev, PP_BUSCTL) & BUSCTL_ENABLEIRQ) && (pin < 4) && dev->intrq_irq[pin] &&
        !dev->servicing && !timer_is_enabled(&dev->irq_timer) && cs8900_isq_front(dev))
        irq = (int8_t) dev->intrq_irq[pin];

    if (irq == dev->irq)
        return;
    if (dev->irq >= 0)
        picintc(1 << dev->irq);
    if (irq >= 0)
        picint(1 << irq);
    dev->irq = irq;
}

static void
cs8900_irq_timer(void *priv)
{
    cs8900_irq_update((cs8900_t *) priv);
}

static void
cs8900_buf_event(cs8900_t *dev, uint16_t bit)
{
    dev->buf_event |= bit;
    cs8900_irq_update(dev);
}

/* ---- receive --------------------------------------------------------------- */

static void
cs8900_rx_release(cs8900_t *dev, cs8900_rx_t *f)
{
    dev->ram_used -= f->used;
    f->used    = 0;
    f->drained = 1;
}

static cs8900_rx_t *
cs8900_rx_newest(cs8900_t *dev)
{
    return &dev->rx[(dev->rx_head + dev->rx_count - 1) % RX_QUEUE];
}

/* Take the oldest frame off the queue. */
static void
cs8900_rx_pop(cs8900_t *dev)
{
    cs8900_rx_release(dev, &dev->rx[dev->rx_head]);
    dev->rx_head = (dev->rx_head + 1) % RX_QUEUE;
    dev->rx_count--;
    dev->rx_pos = 0;
}

/* The one frame the host can see: the oldest, once it knows of it. */
static cs8900_rx_t *
cs8900_rx_visible(cs8900_t *dev)
{
    cs8900_rx_t *f = &dev->rx[dev->rx_head];

    return (dev->rx_count && f->known && !f->drained) ? f : NULL;
}

/* The host has read the frame to its end, or skipped it. One that has not
   been reported stays in the queue until its RxEvent is read. */
static void
cs8900_rx_done(cs8900_t *dev)
{
    if (dev->rx[dev->rx_head].reported)
        cs8900_rx_pop(dev);
    else
        cs8900_rx_release(dev, &dev->rx[dev->rx_head]);
    if (dev->dma_wanted)
        cs8900_dma_switch(dev);
    cs8900_dma_kick(dev);
    cs8900_tx_grant(dev, 1);
}

/* Report a frame, the next one or the next that interrupts, as RxEvent. */
static uint16_t
cs8900_rx_report(cs8900_t *dev, cs8900_rx_t *f)
{
    uint16_t event;

    if (f == NULL)
        return REG_RXEVENT;

    /* Learning of another frame is an implied skip of the one before (5.2.5). */
    while (f != &dev->rx[dev->rx_head])
        cs8900_rx_pop(dev);

    event       = f->event;
    f->reported = 1;
    f->known    = 1;
    if (!f->accepted || f->drained)
        cs8900_rx_pop(dev);
    cs8900_tx_grant(dev, 1);
    cs8900_irq_update(dev);
    return event | REG_RXEVENT;
}

/* Reading RxStatus is another way to learn of a frame (5.2.6). A frame that
   was read as it arrived is passed over: its RxEvent may never be read. */
static void
cs8900_rx_status_read(cs8900_t *dev)
{
    cs8900_rx_t *f = NULL;

    if ((cs8900_rx_visible(dev) != NULL) || cs8900_dma_mode(dev))
        return;
    for (uint8_t i = 0; i < dev->rx_count; i++) {
        f = &dev->rx[(dev->rx_head + i) % RX_QUEUE];
        if (!f->drained || (!f->accepted && !cs8900_rx_idle(dev, f)))
            break;
    }
    if ((f == NULL) || !f->complete || !f->accepted || f->drained || f->stream)
        return;
    while (f != &dev->rx[dev->rx_head])
        cs8900_rx_pop(dev);
    f->reported = 1;
    f->known    = 1;
    cs8900_irq_update(dev);
}

static uint16_t
cs8900_rx_received(cs8900_t *dev, const cs8900_rx_t *f)
{
    uint64_t left;
    uint16_t bytes;

    if (f->complete)
        return f->len;
    left  = (uint64_t) timer_get_remaining_u64(&dev->rx_timer);
    left  = ((left * 5) + (TIMER_USEC * 4) - 1) / (TIMER_USEC * 4);
    bytes = (left < dev->rx_until) ? ((dev->rx_until - (uint16_t) left) & ~1) : 0;
    return (bytes > f->len) ? f->len : bytes;
}

/* A byte of a frame as the host gets it, with its status and length. */
static uint8_t
cs8900_rx_byte(cs8900_t *dev, const cs8900_rx_t *f, uint16_t off)
{
    switch (off) {
        case 0:
            return f->complete ? (uint8_t) (f->event | REG_RXEVENT) : REG_RXEVENT;
        case 1:
            return f->complete ? (uint8_t) (f->event >> 8) : 0;
        case 2:
            return f->complete ? (uint8_t) f->len : 0;
        case 3:
            return f->complete ? (uint8_t) (f->len >> 8) : 0;
        default:
            off -= RX_HEADER;
            return (off < cs8900_rx_received(dev, f)) ? f->data[off] : 0;
    }
}

static uint8_t
cs8900_rx_peek(cs8900_t *dev, uint16_t off)
{
    const cs8900_rx_t *f = cs8900_rx_visible(dev);

    return (f != NULL) ? cs8900_rx_byte(dev, f, off) : 0;
}

/* Move on after a sequential read. */
static void
cs8900_rx_advance(cs8900_t *dev, uint16_t pos)
{
    const cs8900_rx_t *f = cs8900_rx_visible(dev);

    if (f == NULL)
        return;
    dev->rx_pos = pos;
    if (f->complete && (pos >= (RX_HEADER + f->len)))
        cs8900_rx_done(dev);
}

static void
cs8900_rx_skip(cs8900_t *dev)
{
    if (cs8900_rx_visible(dev) != NULL)
        cs8900_rx_done(dev);
}

/* The final count is held until it is read, and 0 follows it (5.2.9). It is
   held for the frame the host is on, as more may have arrived since. */
static uint16_t
cs8900_rx_count_read(cs8900_t *dev)
{
    cs8900_rx_t *f = &dev->rx[dev->rx_head];
    uint16_t     ret;

    if (dev->rx_count && f->known && f->complete) {
        if (!f->counted) {
            f->counted = 1;
            if (!dev->rx_active && (f == cs8900_rx_newest(dev)))
                dev->rx_final = 0;
            return f->len;
        }
        if (!f->reported)
            return 0;
    }
    if (dev->rx_active)
        return cs8900_rx_received(dev, cs8900_rx_newest(dev));

    ret           = dev->rx_final;
    dev->rx_final = 0;
    return ret;
}

/* The six most significant bits of the CRC index the filter (5.3.2.1). */
static uint8_t
cs8900_hash(const uint8_t *addr)
{
    return (uint8_t) (cs8900_crc(addr, 6) >> 26);
}

/* The destination address filter (5.3). Returns whether the frame passes,
   and the RxEvent bits that a good frame gets for its address. IndividualAdr
   and Broadcast are only set if the filter bit of that name is (4.4.7). */
static int
cs8900_rx_filter(const cs8900_t *dev, const uint8_t *da, uint16_t *event)
{
    static const uint8_t bcast[6]     = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    static const uint8_t bcast_laf[8] = { 0, 0, 0, 0, 0, 0x80, 0, 0 };
    uint16_t             ctl          = cs8900_reg(dev, PP_RXCTL);
    const uint8_t       *laf          = &dev->regs[PP_LAF];
    uint8_t              hash         = cs8900_hash(da);
    int                  hit          = (laf[hash >> 3] >> (hash & 7)) & 1;
    int                  pass         = !!(ctl & RXCTL_PROMISC);

    *event = 0;
    if (!memcmp(da, bcast, 6)) {
        *event = (ctl & RXCTL_BROADCAST) ? RXE_BROADCAST : 0;
        /* Table 25, note 6: a broadcast only counts as hashed with this one
           filter and these RxCTL bits. */
        if (!memcmp(laf, bcast_laf, 8) &&
            ((ctl & 0x7f40) == (RXCTL_IAHASH | RXE_OK | RXCTL_MULTICAST | RXCTL_INDIV | RXCTL_BROADCAST)))
            *event |= RXE_HASHED;
        if ((ctl & RXCTL_BROADCAST) || ((ctl & RXCTL_MULTICAST) && hit))
            pass = 1;
    } else if (da[0] & 1) {
        if (hit) {
            *event = (uint16_t) (RXE_HASHED | (hash << 10));
            pass |= !!(ctl & RXCTL_MULTICAST);
        }
    } else {
        if (!memcmp(da, &dev->regs[PP_IA], 6)) {
            *event = (ctl & RXCTL_INDIV) ? RXE_INDIVIDUAL : 0;
            pass |= !!(ctl & RXCTL_INDIV);
        }
        /* The hash index takes the place of the other bits. */
        if (hit && (ctl & RXCTL_IAHASH)) {
            *event = (uint16_t) (RXE_HASHED | RXE_IAHASH | (hash << 10));
            pass   = 1;
        }
    }
    return pass;
}

static int
cs8900_ready(cs8900_t *dev)
{
    return !dev->suspended && !timer_is_enabled(&dev->reset_timer);
}

static int
cs8900_uses_aui(const cs8900_t *dev)
{
    uint16_t ctl = cs8900_reg(dev, PP_LINECTL);

    return (ctl & LINECTL_AUIONLY) || ((ctl & LINECTL_AUTO) && !dev->link_up);
}

/* The internal loopback tests (tables 36 and 37). */
static int
cs8900_loopback(const cs8900_t *dev)
{
    uint16_t test = cs8900_reg(dev, PP_TESTCTL);

    if (!(test & TESTCTL_ENDECLOOP))
        return 0;
    return !!(test & (cs8900_uses_aui(dev) ? TESTCTL_AUILOOP : TESTCTL_FDX));
}

/* The overflow is reported when the count reaches 200h (4.4.14). */
static void
cs8900_rx_missed(cs8900_t *dev)
{
    cs8900_log("CS8900A: missed a frame\n");
    dev->rx_miss = (dev->rx_miss + 1) & 0x3ff;
    if (dev->rx_miss == 0x200)
        dev->rx_miss_ovf = 1;
    cs8900_buf_event(dev, BUF_RXMISS);
}

static int
cs8900_rx_fits(const cs8900_t *dev, uint16_t len)
{
    return (dev->ram_used + RX_HEADER + ((len + 1) & ~1)) <= CS_RAM_SIZE;
}

/* Take the space for the newest frame, if there is enough by now. */
static void
cs8900_rx_reserve(cs8900_t *dev)
{
    cs8900_rx_t *f = cs8900_rx_newest(dev);

    if (!cs8900_rx_fits(dev, f->len))
        return;
    f->used = RX_HEADER + ((f->len + 1) & ~1);
    dev->ram_used += f->used;
    dev->rx_short = 0;
}

/* How much of the arriving frame there is space for, while rx_short is set. */
static int
cs8900_rx_space(const cs8900_t *dev)
{
    return CS_RAM_SIZE - dev->ram_used - RX_HEADER;
}

/* Wait for the end of the stage the arriving frame is in, or until there is no
   space left for what comes in. */
static void
cs8900_rx_wait(cs8900_t *dev)
{
    uint16_t from = dev->rx_until;

    dev->rx_until = (dev->rx_stage == 1) ? 128 : dev->rx_total;
    if (dev->rx_short && (dev->rx_until > cs8900_rx_space(dev)))
        dev->rx_until = (uint16_t) cs8900_rx_space(dev);
    timer_on_auto(&dev->rx_timer, (dev->rx_until - from) * BYTE_USEC);
}

/* Whether the receiver is on, and frames from the network get to it. */
static int
cs8900_rx_listens(cs8900_t *dev, int looped)
{
    if (!(cs8900_reg(dev, PP_LINECTL) & LINECTL_RXON) || !cs8900_ready(dev))
        return 0;
    return looped || (dev->link_up && !cs8900_uses_aui(dev) && !(cs8900_reg(dev, PP_TESTCTL) & TESTCTL_ENDECLOOP));
}

/* Start on a frame from the wire. Returns zero if it is not for this card. */
static int
cs8900_rx_begin(cs8900_t *dev, cs8900_wire_t *w)
{
    cs8900_rx_t *f;
    uint16_t     len = w->len;
    uint16_t     event;
    uint32_t     crc;

    /* Frames shorter than 8 bytes are always discarded (4.4.6). */
    if (!cs8900_rx_listens(dev, w->looped) || ((len + ETH_CRC) < 8) || !cs8900_rx_filter(dev, w->data, &event)) {
        cs8900_stream_end(dev);
        return 0;
    }

    timer_disable(&dev->stream_timer);
    dev->dma_only = !!(cs8900_reg(dev, PP_RXCFG) & RXCFG_DMAONLY);

    /* An idle report gives way to this frame. */
    if (dev->rx_count && cs8900_rx_idle(dev, cs8900_rx_newest(dev))) {
        if (dev->rx_count == 1)
            cs8900_rx_pop(dev);
        else
            dev->rx_count--;
    }

    if (cs8900_reg(dev, PP_RXCFG) & RXCFG_BUFFERCRC)
        len += ETH_CRC;
    if (len > RX_MAX)
        len = RX_MAX;
    /* Auto-Switch DMA wants space for the longest frame, whatever comes (5.5.3). */
    if (((cs8900_reg(dev, PP_RXCFG) & (RXCFG_DMAONLY | RXCFG_AUTODMA)) == RXCFG_AUTODMA) && !cs8900_rx_fits(dev, RX_MAX))
        cs8900_dma_switch(dev);
    /* DMA can still make space for it as it comes in (5.5.3). */
    if ((dev->rx_count == RX_QUEUE) || (!cs8900_rx_fits(dev, len) && !cs8900_dma_mode(dev) && !dev->dma_wanted)) {
        /* It is lost (4.4.14), but still takes its time on the wire. */
        timer_on_auto(&dev->rx_timer, (ETH_PREAMBLE + w->len + ETH_CRC + ETH_IFG) * BYTE_USEC);
        cs8900_stream_end(dev);
        cs8900_rx_missed(dev);
        return 1;
    }

    dev->rx_count++;
    f = cs8900_rx_newest(dev);
    memset(f, 0, offsetof(cs8900_rx_t, data));
    f->len        = len;
    dev->rx_short = 1;
    cs8900_rx_reserve(dev);

    crc = ~cs8900_crc(w->data, w->len);
    if (w->bad_crc)
        crc = ~crc;
    for (uint8_t i = 0; i < ETH_CRC; i++)
        w->data[w->len + i] = (uint8_t) (crc >> (i * 8));
    memcpy(f->data, w->data, len);
    f->data[len] = 0;

    dev->rx_total = w->len + ETH_CRC;
    if (w->bad_crc)
        f->status = RXE_CRCERROR;
    if (dev->rx_total > RX_MAX)
        f->status |= RXE_EXTRADATA;
    else if (dev->rx_total < 64)
        f->status |= RXE_RUNT;
    if (!f->status)
        f->status = RXE_OK;
    f->event = f->status | ((f->status == RXE_OK) ? event : 0);

    dev->rx_active = 1;
    dev->rx_stage  = 0;
    dev->rx_until  = 6;
    timer_on_auto(&dev->rx_timer, (ETH_PREAMBLE + 6) * BYTE_USEC);
    return 1;
}

/* Start on the next frame that waits on the wire. */
static void
cs8900_rx_next(cs8900_t *dev)
{
    cs8900_wire_t *w;
    int            begun = 0;

    while (dev->wire_count && !begun) {
        w              = &dev->wire[dev->wire_head];
        dev->wire_head = (dev->wire_head + 1) % WIRE_QUEUE;
        dev->wire_count--;
        begun = cs8900_rx_begin(dev, w);
    }
}

/* The arriving frame has filled the buffer: it is lost, with the events it made
   (5.5.4). */
static void
cs8900_rx_overrun(cs8900_t *dev)
{
    uint16_t left = dev->rx_total - dev->rx_until;

    dev->rx_count--;
    if (!dev->rx_count) {
        /* The host had begun to read it. */
        dev->rx_pos = 0;
    }
    dev->rx_active  = 0;
    dev->rx_short   = 0;
    dev->rx_final   = 0;
    dev->dma_wanted = 0;
    dev->buf_event &= ~(BUF_RXDEST | BUF_RX128);
    timer_on_auto(&dev->rx_timer, (left + ETH_IFG) * BYTE_USEC);
    cs8900_stream_end(dev);
    cs8900_rx_missed(dev);
}

static void
cs8900_rx_timer(void *priv)
{
    cs8900_t          *dev = (cs8900_t *) priv;
    cs8900_rx_t       *f;
    const cs8900_rx_t *visible;

    if (!dev->rx_active) {
        /* Also after a frame that was lost. */
        cs8900_dma_start(dev);
        cs8900_rx_next(dev);
        return;
    }

    f       = cs8900_rx_newest(dev);
    visible = cs8900_rx_visible(dev);

    if (dev->rx_short) {
        cs8900_rx_reserve(dev);
        if (dev->rx_short && (dev->rx_until >= cs8900_rx_space(dev))) {
            cs8900_rx_overrun(dev);
            return;
        }
    }
    if (dev->rx_stage && (dev->rx_until < ((dev->rx_stage == 1) ? 128 : dev->rx_total))) {
        cs8900_rx_wait(dev);
        return;
    }

    /* The early events are held back while a committed frame waits for the
       host (5.2.5). */
    switch (dev->rx_stage) {
        case 0: /* the destination address is in */
            if (visible == NULL)
                cs8900_buf_event(dev, BUF_RXDEST);
            dev->rx_stage = (dev->rx_total > 128) ? 1 : 2;
            cs8900_rx_wait(dev);
            return;

        case 1: /* 128 bytes are in, and Rx128 takes over from RxDest (5.2.3.2) */
            dev->rx_stage = 2;
            dev->buf_event &= ~BUF_RXDEST;
            if ((visible == NULL) || (visible == f))
                dev->buf_event |= BUF_RX128;
            cs8900_irq_update(dev);
            cs8900_rx_wait(dev);
            return;

        default:
            break;
    }

    /* The end of the frame. */
    dev->buf_event &= ~(BUF_RXDEST | BUF_RX128);
    dev->rx_active  = 0;
    dev->dma_wanted = 0;
    f->complete     = 1;
    f->accepted    = !!(f->status & cs8900_reg(dev, PP_RXCTL));
    f->queued      = !!(f->status & cs8900_reg(dev, PP_RXCFG));
    if (!f->accepted) {
        f->len = 0;
        cs8900_rx_release(dev, f);
    } else if ((visible == f) && (dev->rx_pos >= (RX_HEADER + f->len)))
        cs8900_rx_release(dev, f);
    dev->rx_final = f->len;
    cs8900_log("CS8900A: received %u bytes, event %04X, %u queued\n", f->len, f->event, dev->rx_count);

    timer_on_auto(&dev->rx_timer, ETH_IFG * BYTE_USEC);
    cs8900_stream_frame(dev, f);
    cs8900_dma_start(dev);
    cs8900_dma_kick(dev);
    cs8900_tx_grant(dev, 1);
    cs8900_irq_update(dev);
}

/* ---- receive DMA ------------------------------------------------------------ */

static uint32_t
cs8900_dma_size(const cs8900_t *dev)
{
    return (cs8900_reg(dev, PP_BUSCTL) & BUSCTL_RXDMASIZE) ? 0x10000 : 0x4000;
}

/* What a frame takes in the host's buffer: its status, length and data, and
   then what is left of the last 32 bits (5.4.6). */
static uint16_t
cs8900_dma_len(const cs8900_rx_t *f)
{
    return (RX_HEADER + f->len + 3) & ~3;
}

/* Drive the DMARQ pin that is selected (table 2). A board may not have it
   wired, and then the request is never answered. */
static void
cs8900_dma_request(cs8900_t *dev, int set)
{
    uint16_t pin = cs8900_reg(dev, PP_DMACH);
    uint8_t  drq = (set && (pin < 3)) ? dev->dmarq_drq[pin] : 0;

    if (drq == dev->dma_drq)
        return;
    if (dev->dma_drq)
        dma_set_drq(dev->dma_drq, 0);
    if (drq)
        dma_set_drq(drq, 1);
    dev->dma_drq = drq;
}

/* Forget the transfers and what the host was told of them. The data sheet does
   not say that ResetRxDMA clears the counts, but the frames in them are not
   where the host starts to look again. */
static void
cs8900_dma_clear(cs8900_t *dev)
{
    timer_disable(&dev->dma_timer);
    cs8900_dma_request(dev, 0);
    timer_disable(&dev->stream_timer);
    dev->stream        = STREAM_OFF;
    dev->stream_count  = 0;
    dev->dma_only      = 0;
    dev->dma_started   = 0;
    dev->dma_switched  = 0;
    dev->dma_wanted    = 0;
    dev->dma_active    = 0;
    dev->dma_gap       = 0;
    dev->dma_frame     = 0;
    dev->dma_report    = 0;
    dev->dma_offset    = 0;
    dev->dma_sof       = 0;
    dev->dma_count     = 0;
    dev->dma_bytes     = 0;
    dev->dma_new       = 0;
    dev->dma_committed = 0;
}

/* Ask for the bus, and wait for the time that the next words take. */
static void
cs8900_dma_burst(cs8900_t *dev)
{
    uint16_t words = (cs8900_dma_len(&dev->rx[dev->rx_head]) - dev->dma_pos) >> 1;

    dev->dma_gap = 0;
    cs8900_dma_request(dev, 1);
    if (dev->dma_drq)
        timer_on_auto(&dev->dma_timer, ((words < DMA_BURST_WORDS) ? words : DMA_BURST_WORDS) * DMA_WORD_USEC);
    else
        timer_disable(&dev->dma_timer);
}

/* Whether a frame of a StreamTransfer is still on the chip. */
static int
cs8900_stream_pending(const cs8900_t *dev)
{
    for (uint8_t i = 0; i < dev->rx_count; i++) {
        if (dev->rx[(dev->rx_head + i) % RX_QUEUE].stream)
            return 1;
    }
    return 0;
}

/* Start on the oldest frame, if it is all there and may go. */
static void
cs8900_dma_kick(cs8900_t *dev)
{
    const cs8900_rx_t *f;

    if (dev->dma_active || !(dev->dma_started || dev->dma_switched))
        return;
    /* Only accepted frames go to the host (5.4.9), and none that it has read. */
    while (dev->rx_count) {
        f = &dev->rx[dev->rx_head];
        if (!f->complete || (f->accepted && !f->drained))
            break;
        cs8900_rx_pop(dev);
    }
    /* One that the host is reading has to be finished first (5.5.3). */
    if (!dev->rx_count || !f->complete || f->known)
        return;
    /* No data goes over the frames that the host holds (5.4.5). A stream can not
       go on then, and the host has to be told of the frames that are over: that
       is what makes it free the others. */
    if (dev->dma_committed && ((dev->dma_committed + dev->dma_new + cs8900_dma_len(f)) > cs8900_dma_size(dev))) {
        if (dev->dma_count && !dev->dma_frame) {
            dev->stream_count = 0;
            cs8900_dma_signal(dev);
            cs8900_irq_update(dev);
        }
        return;
    }

    dev->dma_active = 1;
    dev->dma_pos    = 0;
    cs8900_dma_burst(dev);
}

/* The frame on the wire has ended. The chip looks at RxDMAonly as a frame
   begins (figure 26), and asks for DMA when all of it is in (5.4.4). Frames that
   were there before are held for the host (5.2.4). The data sheet does not say
   what becomes of them when RxDMAonly is set. Here they wait for the end of the
   first frame that began after that, lost or not, and then go before it, as
   frames keep their order (5.5.3). Until then ResetRxDMA can drop them: Linux
   opens the interface with old frames on the chip, starts the DMA controller,
   sets RxDMAonly, and 48 us later ResetRxDMA. Data that went over in between
   would put the controller out of step with the chip. */
static void
cs8900_dma_start(cs8900_t *dev)
{
    if (!dev->dma_only || dev->dma_started)
        return;
    dev->dma_started = 1;
    cs8900_dma_kick(dev);
}

/* Auto-Switch DMA goes on when a frame begins and the buffer is short of space,
   if there is a whole frame to transfer. A frame that the host is reading has to
   be finished first (5.5.3). */
static void
cs8900_dma_switch(cs8900_t *dev)
{
    const cs8900_rx_t *f;
    int                whole = 0;

    for (uint8_t i = 0; i < dev->rx_count; i++) {
        f = &dev->rx[(dev->rx_head + i) % RX_QUEUE];
        whole |= f->complete && f->accepted && !f->known;
    }
    if (!whole || dev->dma_switched)
        return;
    dev->dma_wanted = (cs8900_rx_visible(dev) != NULL);
    if (dev->dma_wanted)
        return;
    cs8900_log("CS8900A: switching to DMA\n");
    dev->dma_switched = 1;
    dev->dma_none     = 0;
    cs8900_dma_kick(dev);
    cs8900_irq_update(dev);
}

/* And it goes off when the host has read all event reports and then a count of
   0, and no frame is on its way (5.5.5). The frames of a stream all are. */
static void
cs8900_dma_exit(cs8900_t *dev)
{
    if (!dev->dma_none || dev->dma_active || (dev->stream >= STREAM_ACTIVE) ||
        (dev->buf_event & ((cs8900_reg(dev, PP_BUFCFG) & BUF_EVENTS) | BUF_SWINT)))
        return;
    dev->dma_switched = 0;
}

/* Tell the host of the frames in its memory. */
static void
cs8900_dma_signal(cs8900_t *dev)
{
    if (!dev->dma_count)
        return;
    dev->dma_frame  = 1;
    dev->dma_report = 1;
}

/* A stream is over when the last of its frames is in the host's memory. */
static void
cs8900_stream_finish(cs8900_t *dev)
{
    if ((dev->stream != STREAM_ENDING) || cs8900_stream_pending(dev))
        return;
    dev->stream       = STREAM_OFF;
    dev->stream_count = 0;
    cs8900_dma_signal(dev);
    cs8900_dma_exit(dev);
}

/* A frame is in the host's memory (5.4.4). */
static void
cs8900_dma_complete(cs8900_t *dev)
{
    uint16_t len    = cs8900_dma_len(&dev->rx[dev->rx_head]);
    uint8_t  stream = dev->rx[dev->rx_head].stream;
    uint32_t size   = cs8900_dma_size(dev);

    cs8900_dma_request(dev, 0);
    dev->dma_active = 0;
    dev->dma_sof    = dev->dma_offset;
    dev->dma_offset = (uint16_t) ((dev->dma_offset + len) & (size - 1));
    dev->dma_count  = (dev->dma_count + 1) & 0x0fff;
    dev->dma_bytes += len;
    dev->dma_new += len;
    if (dev->dma_new > size)
        dev->dma_new = size;
    dev->dma_none = 0;
    cs8900_log("CS8900A: frame of %u bytes at %04X by DMA, %u new\n", len, dev->dma_sof, dev->dma_count);

    cs8900_rx_pop(dev);
    /* In a stream, the host is only told at the end of a cycle (table 27). */
    if (!stream || (++dev->stream_count == STREAM_CYCLE)) {
        dev->stream_count = 0;
        cs8900_dma_signal(dev);
    }
    cs8900_stream_finish(dev);
    cs8900_dma_kick(dev);
    cs8900_tx_grant(dev, 1);
    cs8900_irq_update(dev);
}

/* Move what went over the bus since the last time. When the DMA controller does
   not answer, as the channel is masked or set up to read from memory, the
   request stays up. The chip has no pin for the terminal count, so what follows
   it is up to the controller as well. */
static void
cs8900_dma_timer(void *priv)
{
    cs8900_t          *dev = (cs8900_t *) priv;
    const cs8900_rx_t *f   = &dev->rx[dev->rx_head];
    uint16_t           len = cs8900_dma_len(f);
    uint16_t           pos = dev->dma_pos;
    uint8_t            words;
    uint16_t           val;

    if (dev->dma_gap) {
        cs8900_dma_burst(dev);
        return;
    }

    for (words = 0; (words < DMA_BURST_WORDS) && (pos < len); words++) {
        val = (uint16_t) (cs8900_rx_byte(dev, f, pos) | (cs8900_rx_byte(dev, f, pos + 1) << 8));
        if (dma_channel_write(dev->dma_drq, val) == DMA_NODATA)
            break;
        pos += 2;
    }
    dev->dma_pos = pos;

    if (pos >= len)
        cs8900_dma_complete(dev);
    else if (!words)
        timer_on_auto(&dev->dma_timer, DMA_BURST_WORDS * DMA_WORD_USEC);
    else if (cs8900_reg(dev, PP_BUSCTL) & BUSCTL_DMABURST) {
        dev->dma_gap = 1;
        cs8900_dma_request(dev, 0);
        timer_on_auto(&dev->dma_timer, DMA_GAP_USEC);
    } else
        cs8900_dma_burst(dev);
}

/* The frames that are left are like any other. */
static void
cs8900_stream_drop(cs8900_t *dev)
{
    timer_disable(&dev->stream_timer);
    for (uint8_t i = 0; i < dev->rx_count; i++)
        dev->rx[(dev->rx_head + i) % RX_QUEUE].stream = 0;
    dev->stream       = STREAM_OFF;
    dev->stream_count = 0;
}

/* No more frames for the stream: the gap was too long, or one came that does
   not belong to it (5.6.4). All frames of a stream go by DMA here, so there is
   no RxOK report at its end. */
static void
cs8900_stream_end(cs8900_t *dev)
{
    timer_disable(&dev->stream_timer);
    if (dev->stream == STREAM_OFF)
        return;
    if ((dev->stream == STREAM_HELD) && !(dev->dma_started || dev->dma_switched)) {
        /* A single frame, which gets its normal report. */
        cs8900_stream_drop(dev);
    } else {
        dev->stream = STREAM_ENDING;
        cs8900_stream_finish(dev);
    }
    cs8900_irq_update(dev);
}

static void
cs8900_stream_timer(void *priv)
{
    cs8900_stream_end((cs8900_t *) priv);
}

/* A frame is in. Table 28 has what StreamTransfer needs to be set. A frame that
   the host learned of while it came in is left for it to read, and one that
   began before RxDMAonly was set is not for DMA yet. */
static void
cs8900_stream_frame(cs8900_t *dev, cs8900_rx_t *f)
{
    uint16_t cfg    = cs8900_reg(dev, PP_RXCFG);
    uint16_t bufcfg = cs8900_reg(dev, PP_BUFCFG);

    if (!(cfg & RXCFG_STREAM) || !((cfg & RXCFG_DMAONLY) ? dev->dma_only : (cfg & RXCFG_AUTODMA)) || !(cfg & RXE_OK) ||
        ((bufcfg & (BUF_RXDMA | BUF_RXDEST | BUF_RX128)) != BUF_RXDMA) ||
        !f->accepted || (f->status != RXE_OK) || f->known) {
        cs8900_stream_end(dev);
        return;
    }
    if (dev->stream == STREAM_ENDING)
        return;

    f->stream = 1;
    if (dev->stream == STREAM_HELD) {
        cs8900_log("CS8900A: StreamTransfer\n");
        /* DMA takes the frames in order, so also those before the stream. */
        for (uint8_t i = 0; i < dev->rx_count; i++) {
            f = &dev->rx[(dev->rx_head + i) % RX_QUEUE];
            f->stream |= f->accepted && !f->known;
        }
        dev->stream = STREAM_ACTIVE;
        /* With Auto-Switch DMA the chip goes over to DMA (5.6.3), and back only
           as from any DMA (5.5.5). Otherwise the host would read what comes
           after the stream before the frames in its memory. */
        if (!(cfg & RXCFG_DMAONLY)) {
            dev->dma_switched = 1;
            dev->dma_none     = 0;
        }
    } else if (dev->stream == STREAM_OFF)
        dev->stream = STREAM_HELD;
    timer_on_auto(&dev->stream_timer, STREAM_USEC);
}

/* RxCFG is written. With neither RxDMAonly nor AutoRxDMAE there is no more DMA
   (table 29) after the frame that is going over, and what else is on the chip is
   held for the host. */
static void
cs8900_dma_config(cs8900_t *dev, uint16_t val)
{
    if (!(val & RXCFG_DMAONLY)) {
        dev->dma_only    = 0;
        dev->dma_started = 0;
    }
    if (!(val & (RXCFG_DMAONLY | RXCFG_AUTODMA))) {
        dev->dma_switched = 0;
        dev->dma_wanted   = 0;
        if (dev->stream != STREAM_OFF) {
            cs8900_stream_drop(dev);
            cs8900_dma_signal(dev);
        }
    } else if (!(val & RXCFG_DMAONLY) && (dev->stream >= STREAM_ACTIVE))
        dev->dma_switched = 1; /* the stream is finished as with Auto-Switch DMA */
}

/* The count tells the host of the new frames, and their space is held for it
   until it reads the count again (5.4.5). */
static uint16_t
cs8900_dma_count_read(cs8900_t *dev)
{
    uint16_t ret = dev->dma_count;

    dev->dma_committed = dev->dma_new;
    dev->dma_new       = 0;
    dev->dma_count     = 0;
    dev->dma_frame     = 0;
    dev->dma_report    = 0;
    dev->dma_none      = !ret;
    cs8900_dma_kick(dev);
    cs8900_dma_exit(dev);
    cs8900_irq_update(dev);
    return ret;
}

/* ResetRxDMA empties the receive buffers (4.4.20), here with the frame that is
   still arriving, and ends the DMA. */
static void
cs8900_rx_flush(cs8900_t *dev)
{
    cs8900_dma_clear(dev);
    if (dev->rx_active) {
        dev->rx_active = 0;
        timer_disable(&dev->rx_timer);
    }
    while (dev->rx_count)
        cs8900_rx_pop(dev);
    dev->rx_short = 0;
    dev->rx_final = 0;
    dev->buf_event &= ~(BUF_RXDEST | BUF_RX128);
    cs8900_tx_grant(dev, 1);
    if (!timer_is_enabled(&dev->rx_timer))
        cs8900_rx_next(dev);
}

/* Put a frame, without its CRC, on the wire to the receiver. */
static void
cs8900_rx_wire(cs8900_t *dev, const uint8_t *buf, uint16_t len, uint8_t bad_crc, uint8_t looped)
{
    cs8900_wire_t *w = &dev->wire[(dev->wire_head + dev->wire_count) % WIRE_QUEUE];

    memcpy(w->data, buf, len);
    w->len     = len;
    w->bad_crc = bad_crc;
    w->looped  = looped;
    dev->wire_count++;
    if (!timer_is_enabled(&dev->rx_timer))
        cs8900_rx_next(dev);
}

static int
cs8900_rx(void *priv, uint8_t *buf, int len)
{
    cs8900_t *dev = (cs8900_t *) priv;
    uint8_t   padded[ETH_MIN];

    /* Not listening, so the frame goes by. */
    if (!cs8900_rx_listens(dev, 0) || (len < 14))
        return 1;
    if (dev->wire_count == WIRE_QUEUE)
        return 0;

    if (len >= ETH_MIN)
        cs8900_rx_wire(dev, buf, (uint16_t) ((len > RX_MAX) ? RX_MAX : len), 0, 0);
    else {
        /* The host stack does not pad; every sender on a wire does. */
        memcpy(padded, buf, len);
        memset(padded + len, 0, ETH_MIN - len);
        cs8900_rx_wire(dev, padded, ETH_MIN, 0, 0);
    }
    return 1;
}

/* ---- transmit -------------------------------------------------------------- */

static void
cs8900_tx_pop(cs8900_t *dev)
{
    if (dev->tx_loading && (dev->tx_count == 1))
        dev->tx_loading = 0;
    dev->ram_used -= (dev->tx[dev->tx_head].len + 1) & ~1;
    dev->tx_head = (dev->tx_head + 1) % TX_QUEUE;
    dev->tx_count--;
}

/* Queue a TxEvent. One that raises no interrupt is not kept for the ISQ: it
   shows in the register until the next takes its place. */
static void
cs8900_tx_event(cs8900_t *dev, uint16_t event)
{
    if (dev->tx_report_count &&
        ((dev->tx_report_count == TX_REPORTS) || !cs8900_tx_enabled(dev, dev->tx_report[dev->tx_report_count - 1])))
        dev->tx_report_count--;
    dev->tx_report[dev->tx_report_count++] = event;
    cs8900_irq_update(dev);
}

static uint16_t
cs8900_tx_event_read(cs8900_t *dev)
{
    uint16_t event = 0;

    if (dev->tx_report_count) {
        event = dev->tx_report[0];
        dev->tx_report_count--;
        memmove(&dev->tx_report[0], &dev->tx_report[1], dev->tx_report_count * sizeof(uint16_t));
        cs8900_irq_update(dev);
    }
    return event | REG_TXEVENT;
}

/* The transmit frame is written: give it to the network, or to the chip's
   own receiver, and report. Table 35 has the padding. */
static void
cs8900_tx_complete(cs8900_t *dev)
{
    cs8900_tx_t *f       = &dev->tx[dev->tx_head];
    uint16_t     len     = f->len;
    uint8_t      bad_crc = 0;
    uint16_t     event   = TXE_OK;
    uint8_t      colls;
    uint32_t     crc;

    if ((len < ETH_MIN) && !(f->cmd & TXCMD_PADDIS)) {
        memset(&f->data[len], 0, ETH_MIN - len);
        len = ETH_MIN;
    }
    if (f->cmd & TXCMD_INHIBITCRC) {
        /* The host's last four bytes stand where the CRC belongs. */
        len = (len > ETH_CRC) ? (len - ETH_CRC) : 0;
        crc = ~cs8900_crc(f->data, len);
        for (uint8_t i = 0; i < ETH_CRC; i++)
            bad_crc |= f->data[len + i] ^ (uint8_t) (crc >> (i * 8));
    }

    if (cs8900_loopback(dev)) {
        /* What waits from the network does not get to the receiver any more. */
        if (dev->wire_count && !dev->wire[dev->wire_head].looped)
            dev->wire_count = 0;
        if (dev->wire_count)
            cs8900_rx_missed(dev);
        else if (len)
            cs8900_rx_wire(dev, f->data, len, !!bad_crc, 1);
    } else if (cs8900_uses_aui(dev)) /* with no transceiver on the port (3.9.3.1, 3.9.3.2) */
        event |= TXE_LOSSOFCRS | TXE_SQEERROR;
    else if (cs8900_reg(dev, PP_TESTCTL) & TESTCTL_ENDECLOOP) {
        /* The collision test: every attempt collides (table 36). */
        colls = (f->cmd & TXCMD_ONECOLL) ? 1 : 16;
        event = (colls == 1) ? (1 << TXE_COLL_SHIFT) : (TXE_16COLL | TXE_COLL_MASK);
        while (colls--) {
            dev->tx_col = (dev->tx_col + 1) & 0x3ff;
            if (dev->tx_col == 0x200)
                dev->tx_col_ovf = 1;
        }
    } else if (dev->link_up && !bad_crc && (len >= ETH_MIN))
        network_tx(dev->netcard, f->data, len);

    cs8900_log("CS8900A: transmitted %u bytes, event %04X\n", len, event);
    dev->tx_active = 0;
    cs8900_tx_pop(dev);
    cs8900_tx_event(dev, event);
    cs8900_tx_grant(dev, 1);
    cs8900_tx_kick(dev);
}

/* Wait until the data written so far has been sent. */
static void
cs8900_tx_wait(cs8900_t *dev)
{
    const cs8900_tx_t *f     = &dev->tx[dev->tx_head];
    uint16_t           bytes = ETH_PREAMBLE + f->loaded;
    uint16_t           sent  = dev->tx_sent;

    if (f->loaded == f->len) {
        if ((f->len < ETH_MIN) && !(f->cmd & TXCMD_PADDIS))
            bytes = ETH_PREAMBLE + ETH_MIN;
        if (!(f->cmd & TXCMD_INHIBITCRC))
            bytes += ETH_CRC;
        bytes += ETH_IFG;
    }
    dev->tx_sent = (bytes > sent) ? bytes : (sent + 1);
    timer_on_auto(&dev->tx_timer, (dev->tx_sent - sent) * BYTE_USEC);
}

static void
cs8900_tx_kick(cs8900_t *dev)
{
    static const uint16_t start[4] = { 5, 381, 1021, 0xffff }; /* table 34 */
    const cs8900_tx_t    *f        = &dev->tx[dev->tx_head];

    if (dev->tx_active || !dev->tx_count || !(cs8900_reg(dev, PP_LINECTL) & LINECTL_TXON))
        return;
    if ((f->loaded < f->len) && (f->loaded < start[(f->cmd & TXCMD_START) >> 6]))
        return;
    /* 10BASE-T is silent without a link, unless DisableLT is set (4.4.22). */
    if (!dev->link_up && !cs8900_uses_aui(dev) &&
        !(cs8900_reg(dev, PP_TESTCTL) & (TESTCTL_DISABLELT | TESTCTL_ENDECLOOP)))
        return;

    dev->tx_active = 1;
    dev->tx_waited = f->loaded;
    dev->tx_sent   = 0;
    cs8900_tx_wait(dev);
}

static void
cs8900_tx_timer(void *priv)
{
    cs8900_t          *dev = (cs8900_t *) priv;
    const cs8900_tx_t *f   = &dev->tx[dev->tx_head];

    if (!dev->tx_active)
        return;
    if (dev->tx_waited == f->len) {
        cs8900_tx_complete(dev);
        return;
    }
    if (f->loaded > dev->tx_waited) {
        dev->tx_waited = f->loaded;
        cs8900_tx_wait(dev);
        return;
    }
    /* The host was too slow, or gave the frame up (3.9.3.6). */
    cs8900_log("CS8900A: transmit underrun, %u of %u bytes\n", f->loaded, f->len);
    dev->tx_active = 0;
    cs8900_tx_pop(dev);
    cs8900_buf_event(dev, BUF_TXUNDERRUN);
    cs8900_tx_grant(dev, 1);
    cs8900_tx_kick(dev);
}

static void
cs8900_tx_grant(cs8900_t *dev, int late)
{
    uint16_t need = (dev->tx_len + 1) & ~1;

    /* Space that is free again goes to the arriving frame first (5.5.3). */
    if (dev->rx_short)
        cs8900_rx_reserve(dev);
    if (!dev->tx_bid || (dev->tx_count == TX_QUEUE) || ((dev->ram_used + need) > CS_RAM_SIZE))
        return;
    dev->ram_used += need;
    dev->tx_bid   = 0;
    dev->tx_ready = 1;
    /* Rdy4Tx is for the bids that had to wait (5.7.10). */
    if (late && (cs8900_reg(dev, PP_BUFCFG) & BUF_RDY4TX))
        cs8900_buf_event(dev, BUF_RDY4TX);
}

/* TxCMD and then TxLength make a bid for buffer space (5.7.5). */
static void
cs8900_tx_request(cs8900_t *dev, uint16_t len)
{
    uint16_t cmd = cs8900_reg(dev, PP_TXCMD_RO);

    dev->tx_bid     = 0;
    dev->tx_bid_err = 0;
    if (dev->tx_ready) {
        dev->ram_used -= (dev->tx_len + 1) & ~1;
        dev->tx_ready = 0;
    }
    /* A new command loses the frame that was not written to its end (figure
       30). One that is already on the wire runs out of data. */
    if (dev->tx_loading) {
        dev->tx_loading = 0;
        if (!dev->tx_active || (dev->tx_count > 1)) {
            dev->tx_count--;
            dev->ram_used -= (dev->tx[(dev->tx_head + dev->tx_count) % TX_QUEUE].len + 1) & ~1;
        }
    }
    /* Force clears what is committed or queued, sent or not (5.7.10). */
    if (cmd & TXCMD_FORCE) {
        timer_disable(&dev->tx_timer);
        dev->tx_active = 0;
        while (dev->tx_count)
            cs8900_tx_pop(dev);
    }

    dev->tx_len = len;
    /* TxBidErr is for the frames that are too long (4.4.21). Those below 3
       bytes are just not sent (5.7.11). */
    if ((len > RX_MAX) || ((len > ETH_MAX) && !(cmd & TXCMD_INHIBITCRC)))
        dev->tx_bid_err = 1;
    else if (len >= 3) {
        dev->tx_bid = 1;
        cs8900_tx_grant(dev, 0);
    }
}

/* A byte of the frame at the offset, or in sequence with 0xffff. The first
   takes the buffer space that was granted. The host should have read Rdy4TxNOW
   or Rdy4Tx by then (5.7.10), but that is not checked. */
static void
cs8900_tx_data(cs8900_t *dev, uint16_t off, uint8_t val)
{
    cs8900_tx_t *f;

    if (dev->tx_ready) {
        f               = &dev->tx[(dev->tx_head + dev->tx_count++) % TX_QUEUE];
        f->cmd          = cs8900_reg(dev, PP_TXCMD_RO);
        f->len          = dev->tx_len;
        f->loaded       = 0;
        dev->tx_ready   = 0;
        dev->tx_loading = 1;
    }
    if (!dev->tx_loading)
        return;

    f = &dev->tx[(dev->tx_head + dev->tx_count - 1) % TX_QUEUE];
    if (off == 0xffff)
        off = f->loaded;
    if (off >= f->len)
        return;
    f->data[off] = val;
    if (off >= f->loaded)
        f->loaded = off + 1;
    if (f->loaded == f->len)
        dev->tx_loading = 0;
    cs8900_tx_kick(dev);
}

/* ---- EEPROM ---------------------------------------------------------------- */

/* The file has what the settings made of the EEPROM and then what is in it,
   each as 64 little-endian words. */
static void
cs8900_eeprom_save(const cs8900_t *dev)
{
    FILE   *fp = nvr_fopen((char *) dev->nvr_name, "wb");
    uint8_t buf[EEPROM_WORDS * 4];

    if (fp == NULL)
        return;
    for (uint8_t i = 0; i < EEPROM_WORDS; i++) {
        buf[i * 2]                        = (uint8_t) dev->eeprom_made[i];
        buf[i * 2 + 1]                    = (uint8_t) (dev->eeprom_made[i] >> 8);
        buf[(EEPROM_WORDS + i) * 2]       = (uint8_t) dev->eeprom[i];
        buf[((EEPROM_WORDS + i) * 2) + 1] = (uint8_t) (dev->eeprom[i] >> 8);
    }
    fwrite(buf, 1, sizeof(buf), fp);
    fclose(fp);
}

/* Take what a guest wrote, unless a setting has changed since. */
static void
cs8900_eeprom_restore(cs8900_t *dev)
{
    FILE   *fp = nvr_fopen((char *) dev->nvr_name, "rb");
    uint8_t buf[EEPROM_WORDS * 4];
    size_t  size;

    if (fp == NULL)
        return;
    size = fread(buf, 1, sizeof(buf), fp);
    fclose(fp);
    if (size != sizeof(buf))
        return;
    for (uint8_t i = 0; i < EEPROM_WORDS; i++) {
        if (dev->eeprom_made[i] != (buf[i * 2] | (buf[i * 2 + 1] << 8)))
            return;
    }
    for (uint8_t i = 0; i < EEPROM_WORDS; i++)
        dev->eeprom[i] = (uint16_t) (buf[(EEPROM_WORDS + i) * 2] | (buf[((EEPROM_WORDS + i) * 2) + 1] << 8));
}

/* Table 7 has the commands. */
static void
cs8900_eeprom_command(cs8900_t *dev, uint16_t cmd)
{
    uint8_t  addr = cmd & (EEPROM_WORDS - 1);
    uint32_t busy = EE_WRITE_USEC;
    uint16_t old[EEPROM_WORDS];

    /* ELSEL talks to external decode logic, which none of the boards has. */
    if ((cmd & 0x0400) || timer_is_enabled(&dev->si_timer))
        return;

    memcpy(old, dev->eeprom, sizeof(old));
    switch ((cmd >> 8) & 3) {
        case 2: /* read */
            cs8900_set_reg(dev, PP_EEDATA, dev->eeprom[addr]);
            busy = EE_READ_USEC;
            break;
        case 1: /* write */
            if (dev->eeprom_wen)
                dev->eeprom[addr] = cs8900_reg(dev, PP_EEDATA);
            break;
        case 3: /* erase */
            if (dev->eeprom_wen)
                dev->eeprom[addr] = 0xffff;
            break;
        default:
            switch (addr >> 4) {
                case 0: /* erase/write disable */
                case 3: /* erase/write enable */
                    dev->eeprom_wen = ((addr >> 4) == 3) && !dev->eight_bit;
                    busy            = EE_CMD_USEC;
                    break;
                default: /* write all, erase all */
                    for (uint8_t i = 0; dev->eeprom_wen && (i < EEPROM_WORDS); i++)
                        dev->eeprom[i] = (addr & 0x20) ? 0xffff : cs8900_reg(dev, PP_EEDATA);
                    break;
            }
            break;
    }
    if (memcmp(old, dev->eeprom, sizeof(old)))
        cs8900_eeprom_save(dev);
    timer_on_auto(&dev->si_timer, busy);
}

/* The pin that is wired to a line, or the count of them if none is. */
static uint8_t
cs8900_pin(const uint8_t *lines, uint8_t count, int line)
{
    uint8_t pin = 0;

    while ((pin < count) && (!line || (lines[pin] != line)))
        pin++;
    return pin;
}

/* A setting's value, or its default if the value is not one of the choices.
   0 if the board does not have it. */
static int
cs8900_setting(const device_t *info, const char *name)
{
    const device_config_t *config = info->config;
    int                    value;

    while ((config->type != CONFIG_END) && strcmp(config->name, name))
        config++;
    if (config->type == CONFIG_END)
        return 0;
    if (config->type == CONFIG_BINARY)
        return !!device_get_config_int(name);
    value = (config->type == CONFIG_HEX20) ? device_get_config_hex20(name) :
            (config->type == CONFIG_HEX16) ? device_get_config_hex16(name) : device_get_config_int(name);
    for (const device_config_selection_t *s = config->selection; s->description[0]; s++) {
        if (s->value == value)
            return value;
    }
    return config->default_int;
}

/* An option that is only there on a board with the wires for it. */
static int
cs8900_option(const cs8900_t *dev, const device_t *info, const char *name, uint8_t wires, int unwired)
{
    return ((dev->wired & wires) == wires) ? cs8900_setting(info, name) : unwired;
}

/* The options for the driver. They do nothing to the chip by themselves. Those
   for what is not emulated or not wired are at AN83's defaults. */
static void
cs8900_eeprom_options(cs8900_t *dev, const device_t *info, uint8_t pin)
{
    uint16_t *e   = dev->eeprom;
    uint16_t  isa = pin | EE_ISA_NOCARE;
    int       mem = cs8900_option(dev, info, "mem_base", WIRED_MEMORY, 0);
    uint8_t   dma = cs8900_pin(dev->dmarq_drq, 3, cs8900_option(dev, info, "dma", WIRED_DMA, 0));

    if (mem) {
        isa |= EE_ISA_MEMORY;
        e[EE_MEMBASE] = (uint16_t) (mem >> 8);
    }
    if (dma < 3)
        isa |= (uint16_t) ((dma << 4) | cs8900_setting(info, "dma_mode"));
    else
        isa |= EE_ISA_NODMA;
    if (cs8900_option(dev, info, "dma_burst", WIRED_DMA, 1))
        isa |= EE_ISA_DMABURST;
    if (cs8900_option(dev, info, "dma_64k", WIRED_DMA, 0))
        isa |= EE_ISA_DMA64K;
    if (cs8900_option(dev, info, "stream", WIRED_DMA, 0))
        isa |= EE_ISA_STREAM;
    e[EE_ISA_CONFIG] = isa;

    e[EE_XMIT]    = cs8900_setting(info, "ignore_media") ? EE_XMIT_IMM : 0;
    e[EE_ADAPTER] = (uint16_t) (EE_ADAPTER_DOS | EE_ADAPTER_10BT | (cs8900_setting(info, "media") << 5));
}

/* The contents a board is delivered with: the Reset Configuration Block that
   the chip loads (3.4), and the Driver Configuration Block (AN83). */
static void
cs8900_eeprom_build(cs8900_t *dev, const device_t *info, uint16_t base, uint8_t pin)
{
    uint16_t *e   = dev->eeprom;
    uint8_t   sum = 0;
    uint16_t  drv = 0;

    memset(e, 0, sizeof(dev->eeprom));
    e[0x00] = 0xa110;             /* 16 bytes follow */
    e[0x01] = 0x1000 | PP_IOBASE; /* two words */
    e[0x02] = base;
    e[0x03] = pin;
    e[0x04] = 0x2000 | PP_IA; /* three words */
    for (uint8_t i = 0; i < 3; i++) {
        e[0x05 + i]          = (uint16_t) (dev->mac[i * 2] | (dev->mac[i * 2 + 1] << 8));
        e[EEPROM_DRIVER + i] = e[0x28 + i] = e[0x05 + i];
    }
    for (uint8_t i = 0; i < 8; i++)
        sum += (uint8_t) e[i] + (uint8_t) (e[i] >> 8);
    e[0x08] = (uint16_t) ((uint8_t) -sum << 8);

    cs8900_eeprom_options(dev, info, pin);
    for (uint8_t i = EEPROM_DRIVER; i < 0x2f; i++)
        drv += e[i];
    e[0x2f] = (uint16_t) -drv;
    memcpy(dev->eeprom_made, e, sizeof(dev->eeprom_made));
}

/* Load the Reset Configuration Block, if its header and checksum hold (3.4.3.4,
   3.4.8). */
static void
cs8900_eeprom_load(cs8900_t *dev)
{
    const uint16_t *e     = dev->eeprom;
    uint8_t         words = (e[0] & 0xff) >> 1;
    uint8_t         sum   = 0;
    uint16_t        addr;

    dev->eeprom_ok = 0;
    if (((e[0] >> 13) != 5) || !words || (words >= EEPROM_WORDS))
        return;
    for (uint8_t i = 0; i < words; i++)
        sum += (uint8_t) e[i] + (uint8_t) (e[i] >> 8);
    if ((uint8_t) (sum + (e[words] >> 8)))
        return;

    dev->eeprom_ok = 1;
    for (uint8_t i = 1; i < words;) {
        uint8_t count = (e[i] >> 12) + 1;

        addr = e[i++] & 0x1fe;
        for (; count && (i < words); count--, i++, addr += 2) {
            if (addr >= sizeof(dev->regs))
                continue;
            if ((addr >= PP_RXCFG) && (addr <= PP_TESTCTL))
                cs8900_set_reg(dev, addr, (e[i] & ~REG_NUMBER) | (cs8900_reg(dev, addr) & REG_NUMBER));
            else if (addr >= PP_IOBASE)
                cs8900_set_reg(dev, addr, e[i]);
        }
    }
    dev->regs[PP_SELFCTL] &= ~SELFCTL_RESET;
    dev->regs[PP_SELFCTL + 1] &= ~(SELFCTL_SUSPEND >> 8);
}

/* ---- registers ------------------------------------------------------------- */

static uint16_t
cs8900_isq_read(cs8900_t *dev)
{
    uint16_t front = cs8900_isq_front(dev);
    uint16_t ret   = 0;

    /* The first read lowers the interrupt pin. It stays low until the host has
       read the null word, or for 1.6 us if that is longer (5.1). */
    if (dev->irq >= 0)
        timer_on_auto(&dev->irq_timer, INTRQ_LOW_USEC);
    dev->servicing = !!front;
    switch (front) {
        case PP_RXEVENT:
            ret = cs8900_rx_report(dev, cs8900_rx_interrupting(dev));
            break;
        case PP_TXEVENT:
            ret = cs8900_tx_event_read(dev);
            break;
        case PP_BUFEVENT:
        case PP_RXMISS:
        case PP_TXCOL:
            ret = cs8900_pp_read(dev, front);
            break;
        default:
            break;
    }
    cs8900_irq_update(dev);
    return ret;
}

static uint16_t
cs8900_pp_read(cs8900_t *dev, uint16_t addr)
{
    cs8900_rx_t *f;
    uint16_t     ret;
    uint16_t     off;

    addr &= 0xffe;
    if (addr >= PP_TXFRAME)
        return 0;
    if (addr >= PP_RXFRAME) {
        off = addr - PP_RXFRAME;
        if (off == 0)
            cs8900_rx_status_read(dev);
        ret = (uint16_t) (cs8900_rx_peek(dev, off) | (cs8900_rx_peek(dev, off + 1) << 8));
        /* The status and length may be skipped. The data port goes on from here
           too: Crystal's driver for Windows for Workgroups reads the length at
           0402h, and then the data from the port. */
        if ((off == dev->rx_pos) || ((off > dev->rx_pos) && (off <= RX_HEADER)))
            cs8900_rx_advance(dev, off + 2);
        return ret;
    }

    switch (addr) {
        case PP_ID:
            return CHIP_ID;
        case PP_REV:
            return CHIP_REV;
        case PP_DMASOF:
            return dev->dma_sof;
        case PP_DMACOUNT:
            return cs8900_dma_count_read(dev);
        case PP_DMABYTES:
            ret            = dev->dma_bytes;
            dev->dma_bytes = 0;
            return ret;
        case PP_RXCOUNT:
            return cs8900_rx_count_read(dev);
        case PP_ISQ:
            return cs8900_isq_read(dev);
        case PP_RXEVENT:
            if (cs8900_dma_mode(dev) && !cs8900_rx_reports(dev))
                return 0; /* 5.4.4 */
            return cs8900_rx_report(dev, cs8900_rx_unreported(dev));
        case PP_TXEVENT:
            return cs8900_tx_event_read(dev);
        case PP_BUFEVENT:
            ret = dev->buf_event | REG_BUFEVENT;
            if (dev->dma_frame) {
                /* An implied skip of the frames the host holds (5.4.5). */
                ret |= BUF_RXDMA;
                dev->dma_report    = 0;
                dev->dma_committed = 0;
                cs8900_dma_kick(dev);
            }
            /* This is how the host learns of a frame still arriving. */
            if ((dev->buf_event & (BUF_RXDEST | BUF_RX128)) && dev->rx_active && !cs8900_dma_mode(dev)) {
                f = cs8900_rx_newest(dev);
                if (f == &dev->rx[dev->rx_head])
                    f->known = 1;
            }
            dev->buf_event = 0;
            cs8900_dma_exit(dev);
            cs8900_irq_update(dev);
            return ret;
        case PP_RXMISS:
            ret              = (uint16_t) (dev->rx_miss << 6) | REG_RXMISS;
            dev->rx_miss     = 0;
            dev->rx_miss_ovf = 0;
            cs8900_irq_update(dev);
            return ret;
        case PP_TXCOL:
            ret             = (uint16_t) (dev->tx_col << 6) | REG_TXCOL;
            dev->tx_col     = 0;
            dev->tx_col_ovf = 0;
            cs8900_irq_update(dev);
            return ret;
        case PP_LINEST:
            ret = LINEST_POLARITY | 0x14;
            if (dev->link_up)
                ret |= LINEST_LINKOK;
            if (dev->rx_active)
                ret |= LINEST_CRS;
            return ret | (cs8900_uses_aui(dev) ? LINEST_AUI : LINEST_10BT);
        case PP_SELFST:
            ret = 0x16 | (dev->eight_bit ? 0 : (SELFST_EEPROM | SELFST_EESIZE));
            if (dev->eeprom_ok)
                ret |= SELFST_EEPROMOK;
            if (!timer_is_enabled(&dev->reset_timer))
                ret |= SELFST_INITD;
            if (timer_is_enabled(&dev->si_timer))
                ret |= SELFST_SIBUSY;
            return ret;
        case PP_BUSST:
            return 0x18 | (dev->tx_bid_err ? BUSST_TXBIDERR : 0) | (dev->tx_ready ? BUSST_RDY4TX : 0);
        case PP_TDR:
            return 0x1c;
        case PP_TXCMD:
        case PP_TXLEN:
            return 0;
        default:
            break;
    }
    return (addr < sizeof(dev->regs)) ? cs8900_reg(dev, addr) : 0;
}

static uint8_t  cs8900_read8(uint16_t port, void *priv);
static void     cs8900_write8(uint16_t port, uint8_t val, void *priv);
static uint8_t  cs8900_readb(uint16_t port, void *priv);
static uint16_t cs8900_readw(uint16_t port, void *priv);
static void     cs8900_writeb(uint16_t port, uint8_t val, void *priv);
static void     cs8900_writew(uint16_t port, uint16_t val, void *priv);

/* On an 8-bit bus a word is two transfers of a byte, the low one first. */
static void
cs8900_ports(cs8900_t *dev, int set, uint16_t base)
{
    if (dev->eight_bit)
        io_handler(set, base, 0x10, cs8900_read8, NULL, NULL,
                   cs8900_write8, NULL, NULL, dev);
    else
        io_handler(set, base, 0x10, cs8900_readb, cs8900_readw, NULL,
                   cs8900_writeb, cs8900_writew, NULL, dev);
}

/* Follow the I/O and memory base registers. */
static void
cs8900_remap(cs8900_t *dev)
{
    uint16_t base = cs8900_reg(dev, PP_IOBASE) & 0xfff0;
    uint32_t mem  = (cs8900_reg(dev, PP_MEMBASE) & 0xf000) | ((cs8900_reg(dev, PP_MEMBASE + 2) & 0x0f) << 16);

    /* With the decode done by the board, the chip only sees one address. If a
       guest writes another base to it, it does not answer until the next
       reset. */
    if (dev->jumper_base)
        base = (base == dev->chip_base) ? dev->jumper_base : 0;
    if (base != dev->io_base) {
        if (dev->io_base)
            cs8900_ports(dev, 0, dev->io_base);
        if (base)
            cs8900_ports(dev, 1, base);
        dev->io_base = base;
    }

    if (!(dev->wired & WIRED_MEMORY))
        return;
    if ((cs8900_reg(dev, PP_BUSCTL) & BUSCTL_MEMORYE) && mem)
        mem_mapping_set_addr(&dev->mapping, mem, 0x1000);
    else
        mem_mapping_disable(&dev->mapping);
}

static void
cs8900_pp_write(cs8900_t *dev, uint16_t addr, uint16_t val)
{
    addr &= 0xffe;
    if (addr >= PP_TXFRAME) {
        cs8900_tx_data(dev, addr - PP_TXFRAME, (uint8_t) val);
        cs8900_tx_data(dev, addr - PP_TXFRAME + 1, (uint8_t) (val >> 8));
        return;
    }

    if ((addr >= PP_RXCFG) && (addr <= PP_TESTCTL)) {
        if ((addr == PP_TXCMD_RO) || !(cs8900_reg(dev, addr) & REG_NUMBER))
            return;
        cs8900_log("CS8900A: PP %03X = %04X\n", addr, val);
        cs8900_set_reg(dev, addr, (val & ~REG_NUMBER) | (cs8900_reg(dev, addr) & REG_NUMBER));
        /* The act-once bits read back as 0 (4.4.3.1). */
        switch (addr) {
            case PP_RXCFG:
                dev->regs[addr] &= ~RXCFG_SKIP_1;
                cs8900_dma_config(dev, val);
                if (val & RXCFG_SKIP_1)
                    cs8900_rx_skip(dev);
                break;
            case PP_BUFCFG:
                dev->regs[addr] &= ~BUF_SWINT;
                if (val & BUF_SWINT)
                    dev->buf_event |= BUF_SWINT;
                break;
            case PP_SELFCTL:
                if (val & SELFCTL_RESET) {
                    cs8900_reset_chip(dev);
                    return;
                }
                if (val & SELFCTL_SUSPEND) {
                    cs8900_suspend(dev);
                    return;
                }
                break;
            case PP_BUSCTL:
                dev->regs[addr] &= ~BUSCTL_RESETRXDMA;
                if (val & BUSCTL_RESETRXDMA)
                    cs8900_rx_flush(dev);
                cs8900_remap(dev);
                break;
            default:
                break;
        }
        cs8900_tx_kick(dev);
        cs8900_irq_update(dev);
        return;
    }

    switch (addr) {
        case PP_EECMD:
            cs8900_set_reg(dev, addr, val & 0x07ff);
            cs8900_eeprom_command(dev, val);
            break;
        case PP_TXCMD:
            cs8900_set_reg(dev, PP_TXCMD_RO, (val & ~REG_NUMBER) | 0x09);
            break;
        case PP_TXLEN:
            cs8900_tx_request(dev, val);
            break;
        case PP_IOBASE:
        case PP_INTNUM:
        case PP_MEMBASE:
        case PP_MEMBASE + 2:
            cs8900_set_reg(dev, addr, val);
            cs8900_remap(dev);
            cs8900_irq_update(dev);
            break;
        case PP_DMACH:
            cs8900_set_reg(dev, addr, val);
            if (dev->dma_active && !dev->dma_gap)
                cs8900_dma_burst(dev);
            break;
        default:
            if (((addr > PP_MEMBASE + 2) && (addr <= 0x036)) || (addr == PP_EEDATA) ||
                ((addr >= PP_LAF) && (addr < (PP_IA + 6))))
                cs8900_set_reg(dev, addr, val);
            break;
    }
}

/* ---- bus ------------------------------------------------------------------- */

/* The address a PacketPage data port stands for (4.10.5, 4.10.6). With the
   pointer fixed, port 1 is the word after port 0. The pointer does not move on
   in 8-bit mode (AN181). */
static uint16_t
cs8900_pp_port(cs8900_t *dev, uint8_t port)
{
    uint16_t addr = dev->pp_ptr & 0x0ffe;

    if ((dev->pp_ptr & 0x8000) && !dev->eight_bit)
        dev->pp_ptr = 0x8000 | ((dev->pp_ptr + 2) & 0x0fff);
    else if (port == PORT_PPDAT1)
        addr = (addr + 2) & 0x0ffe;
    return addr;
}

static uint8_t
cs8900_rx_data(cs8900_t *dev)
{
    uint8_t ret = cs8900_rx_peek(dev, dev->rx_pos);

    cs8900_rx_advance(dev, dev->rx_pos + 1);
    return ret;
}

static uint16_t
cs8900_port_read(cs8900_t *dev, uint16_t port)
{
    uint16_t ret;

    if (dev->suspended)
        return 0xffff;

    switch (port & 0x0e) {
        case PORT_DATA0:
        case PORT_DATA1:
            /* A frame of odd length ends in the low byte of its last word. */
            ret = cs8900_rx_data(dev);
            if (dev->rx_pos & 1)
                ret |= (uint16_t) (cs8900_rx_data(dev) << 8);
            return ret;
        case PORT_ISQ:
            return cs8900_isq_read(dev);
        case PORT_PPPTR:
            return (dev->pp_ptr & 0x8fff) | 0x3000; /* 4.10.5 */
        case PORT_PPDAT0:
        case PORT_PPDAT1:
            return cs8900_pp_read(dev, cs8900_pp_port(dev, port & 0x0e));
        case PORT_TXCMD:
            /* Write-only in the data sheet (table 17), but Crystal's NDIS and
               ODI drivers find the chip by the register's number here. */
            return cs8900_reg(dev, PP_TXCMD_RO);
        default: /* TxLength is write-only */
            return 0xffff;
    }
}

/* Some drivers wait by reading a register a number of times: NetBSD's cs(4)
   for the end of a reset, and FreeBSD's for the EEPROM. So a read takes its
   time on the bus, about 1 us, however fast the CPU is. */
static void
cs8900_bus_time(uint16_t port)
{
    if ((port & 0x0f) >= PORT_TXCMD)
        cycles -= ISA_CYCLES(8);
}

static uint16_t
cs8900_readw(uint16_t port, void *priv)
{
    cs8900_sync();
    cs8900_bus_time(port);
    return cs8900_port_read((cs8900_t *) priv, port);
}

static void
cs8900_writew(uint16_t port, uint16_t val, void *priv)
{
    cs8900_t *dev = (cs8900_t *) priv;

    cs8900_sync();
    /* A write does nothing but wake the chip up (3.7.3). */
    if (dev->suspended) {
        cs8900_reset_chip(dev);
        return;
    }

    switch (port & 0x0e) {
        case PORT_DATA0:
        case PORT_DATA1:
            cs8900_tx_data(dev, 0xffff, (uint8_t) val);
            cs8900_tx_data(dev, 0xffff, (uint8_t) (val >> 8));
            break;
        case PORT_TXCMD:
            cs8900_pp_write(dev, PP_TXCMD, val);
            break;
        case PORT_TXLEN:
            cs8900_pp_write(dev, PP_TXLEN, val);
            break;
        case PORT_PPPTR:
            dev->pp_ptr          = val & 0x8fff;
            dev->read_latch_from = LATCH_NONE;
            break;
        case PORT_PPDAT0:
        case PORT_PPDAT1:
            cs8900_pp_write(dev, cs8900_pp_port(dev, port & 0x0e), val);
            break;
        default:
            break;
    }
}

/* The registers are accessed as words only (table 12), and the data sheet does
   not say what a byte access does. Here a byte read of the low half does the
   access and keeps the high half for the read that follows; a byte write of
   the high half completes the one before it. */
static uint8_t
cs8900_readb(uint16_t port, void *priv)
{
    cs8900_t *dev = (cs8900_t *) priv;

    cs8900_sync();
    cs8900_bus_time(port);
    if (((port & 0x0f) < PORT_TXCMD) && !dev->suspended)
        return cs8900_rx_data(dev);
    if (!(port & 1) || (dev->read_latch_from != (port & 0x0e))) {
        dev->read_latch      = cs8900_port_read(dev, port & ~1);
        dev->read_latch_from = port & 0x0e;
    }
    if (!(port & 1))
        return (uint8_t) dev->read_latch;
    dev->read_latch_from = LATCH_NONE;
    return (uint8_t) (dev->read_latch >> 8);
}

static void
cs8900_writeb(uint16_t port, uint8_t val, void *priv)
{
    cs8900_t *dev = (cs8900_t *) priv;

    cs8900_sync();
    if (dev->suspended)
        cs8900_reset_chip(dev);
    else if ((port & 0x0f) < PORT_TXCMD)
        cs8900_tx_data(dev, 0xffff, val);
    else if (port & 1)
        cs8900_writew(port & ~1, (uint16_t) (dev->write_latch | (val << 8)), dev);
    else
        dev->write_latch = val;
}

/* The data port in 8-bit mode. AN181 has RxStatus and RxLength read high byte
   first, and then the frame low byte first. So it is taken that the low byte
   moves the chip on: to the next word after it was read from the first two, and
   before that in the frame. In another order the halves of words get mixed up,
   or bytes are left out. */
static uint8_t
cs8900_rx_data8(cs8900_t *dev, uint8_t high)
{
    uint16_t pos = dev->rx_pos;
    uint8_t  ret;

    if (pos < RX_HEADER) {
        ret = cs8900_rx_peek(dev, pos + high);
        if (!high)
            cs8900_rx_advance(dev, pos + 2);
    } else if (!high) {
        pos = (pos + 1) & ~1;
        ret = cs8900_rx_peek(dev, pos);
        cs8900_rx_advance(dev, pos + 1);
    } else if (pos & 1) {
        ret = cs8900_rx_peek(dev, pos);
        cs8900_rx_advance(dev, pos + 1);
    } else /* a high byte without its low one, or again */
        ret = cs8900_rx_peek(dev, (pos == RX_HEADER) ? (pos + 1) : (pos - 1));
    return ret;
}

/* A register read in 8-bit mode. AN181 has the driver read both bytes of a
   status or event register, but not in what order. Here the first does the
   access, and the other half is kept for the read that follows. */
static uint8_t
cs8900_read8(uint16_t port, void *priv)
{
    cs8900_t *dev  = (cs8900_t *) priv;
    uint8_t   high = port & 1;

    cs8900_sync();
    cs8900_bus_time(port);
    if (dev->suspended)
        return 0xff;
    if ((port & 0x0f) < PORT_TXCMD)
        return cs8900_rx_data8(dev, high);

    if (dev->read_latch_from == (port & 0x0f))
        dev->read_latch_from = LATCH_NONE;
    else {
        dev->read_latch      = cs8900_port_read(dev, port & ~1);
        dev->read_latch_from = (port & 0x0f) ^ 1;
    }
    return (uint8_t) (high ? (dev->read_latch >> 8) : dev->read_latch);
}

/* A register write in 8-bit mode. The sources do not say when a byte takes
   effect. Drivers for 8-bit boards write only the low byte to set SelfCTL's
   RESET and RxCFG's Skip_1, so it is at once. What acts as a whole waits for
   the high byte, which AN181 writes last. */
static void
cs8900_pp_write8(cs8900_t *dev, uint16_t addr, uint8_t val)
{
    uint16_t word = addr & 0xffe;
    uint16_t reg  = (word == PP_TXCMD) ? PP_TXCMD_RO : word;

    if (word >= PP_TXFRAME)
        cs8900_tx_data(dev, (addr & 0xfff) - PP_TXFRAME, val);
    else if ((word == PP_TXLEN) || (word == PP_IOBASE) || (word == PP_EECMD)) {
        if (addr & 1)
            cs8900_pp_write(dev, word, (uint16_t) (dev->write_latch | (val << 8)));
        else
            dev->write_latch = val;
    } else if (word < sizeof(dev->regs)) {
        if (addr & 1)
            cs8900_pp_write(dev, word, (uint16_t) ((cs8900_reg(dev, reg) & 0x00ff) | (val << 8)));
        else
            cs8900_pp_write(dev, word, (cs8900_reg(dev, reg) & 0xff00) | val);
    }
}

static void
cs8900_write8(uint16_t port, uint8_t val, void *priv)
{
    cs8900_t *dev  = (cs8900_t *) priv;
    uint8_t   high = port & 1;

    cs8900_sync();
    if (dev->suspended) {
        cs8900_reset_chip(dev);
        return;
    }

    dev->read_latch_from = LATCH_NONE;
    switch (port & 0x0e) {
        case PORT_DATA0:
        case PORT_DATA1:
            cs8900_tx_data(dev, 0xffff, val);
            break;
        case PORT_TXCMD:
            cs8900_pp_write8(dev, PP_TXCMD + high, val);
            break;
        case PORT_TXLEN:
            cs8900_pp_write8(dev, PP_TXLEN + high, val);
            break;
        case PORT_PPPTR:
            if (high)
                dev->pp_ptr = (uint16_t) ((dev->pp_ptr & 0x00ff) | ((val & 0x8f) << 8));
            else
                dev->pp_ptr = (dev->pp_ptr & 0xff00) | val;
            break;
        case PORT_PPDAT0:
        case PORT_PPDAT1:
            cs8900_pp_write8(dev, cs8900_pp_port(dev, port & 0x0e) + high, val);
            break;
        default:
            break;
    }
}

static uint8_t cs8900_mem_readb(uint32_t addr, void *priv);
static void    cs8900_mem_writeb(uint32_t addr, uint8_t val, void *priv);

/* The bus makes two byte cycles of a word at an odd address. */
static uint16_t
cs8900_mem_readw(uint32_t addr, void *priv)
{
    cs8900_t *dev = (cs8900_t *) priv;
    uint16_t  ret;

    if (addr & 1) {
        ret = cs8900_mem_readb(addr, dev);
        return (uint16_t) (ret | (cs8900_mem_readb(addr + 1, dev) << 8));
    }
    cs8900_sync();
    return dev->suspended ? 0xffff : cs8900_pp_read(dev, addr & 0xffe);
}

static uint8_t
cs8900_mem_readb(uint32_t addr, void *priv)
{
    cs8900_t *dev = (cs8900_t *) priv;
    uint16_t  from = LATCH_MEMORY | (addr & 0xffe);

    cs8900_sync();
    if (!(addr & 1) || (dev->read_latch_from != from)) {
        dev->read_latch      = cs8900_mem_readw(addr & ~1, dev);
        dev->read_latch_from = from;
    }
    if (!(addr & 1))
        return (uint8_t) dev->read_latch;
    dev->read_latch_from = LATCH_NONE;
    return (uint8_t) (dev->read_latch >> 8);
}

static void
cs8900_mem_writew(uint32_t addr, uint16_t val, void *priv)
{
    cs8900_t *dev = (cs8900_t *) priv;

    if (addr & 1) {
        cs8900_mem_writeb(addr, (uint8_t) val, dev);
        cs8900_mem_writeb(addr + 1, (uint8_t) (val >> 8), dev);
        return;
    }
    cs8900_sync();
    if (!dev->suspended)
        cs8900_pp_write(dev, addr & 0xffe, val);
}

static void
cs8900_mem_writeb(uint32_t addr, uint8_t val, void *priv)
{
    cs8900_t *dev = (cs8900_t *) priv;

    cs8900_sync();
    if (dev->suspended)
        return;
    if ((addr & 0xfff) >= PP_TXFRAME)
        cs8900_tx_data(dev, (addr & 0xfff) - PP_TXFRAME, val);
    else if (addr & 1)
        cs8900_mem_writew(addr & ~1, (uint16_t) (dev->write_latch | (val << 8)), dev);
    else
        dev->write_latch = val;
}

/* ---- reset ----------------------------------------------------------------- */

static void
cs8900_defaults(cs8900_t *dev)
{
    cs8900_dma_clear(dev);
    timer_disable(&dev->rx_timer);
    timer_disable(&dev->tx_timer);
    timer_disable(&dev->si_timer);
    timer_disable(&dev->reset_timer);
    timer_disable(&dev->irq_timer);

    memset(dev->regs, 0, sizeof(dev->regs));
    /* Table 3 */
    cs8900_set_reg(dev, PP_IOBASE, 0x0300);
    cs8900_set_reg(dev, PP_INTNUM, 4); /* no pin driven */
    cs8900_set_reg(dev, PP_DMACH, 3);
    cs8900_set_reg(dev, PP_RXCFG, 0x03);
    cs8900_set_reg(dev, PP_RXCTL, 0x05);
    cs8900_set_reg(dev, PP_TXCFG, 0x07);
    cs8900_set_reg(dev, PP_TXCMD_RO, 0x09);
    cs8900_set_reg(dev, PP_BUFCFG, 0x0b);
    cs8900_set_reg(dev, PP_LINECTL, 0x13);
    cs8900_set_reg(dev, PP_SELFCTL, 0x15);
    cs8900_set_reg(dev, PP_BUSCTL, 0x17);
    cs8900_set_reg(dev, PP_TESTCTL, 0x19);

    dev->pp_ptr          = 0;
    dev->read_latch_from = LATCH_NONE;
    dev->servicing       = 0;
    dev->buf_event       = 0;
    dev->rx_miss         = 0;
    dev->tx_col          = 0;
    dev->rx_miss_ovf     = 0;
    dev->tx_col_ovf      = 0;
    dev->ram_used        = 0;
    dev->rx_head         = 0;
    dev->rx_count        = 0;
    dev->rx_pos          = 0;
    dev->rx_active       = 0;
    dev->rx_short        = 0;
    dev->rx_final        = 0;
    dev->wire_head       = 0;
    dev->wire_count      = 0;
    dev->tx_head         = 0;
    dev->tx_count        = 0;
    dev->tx_bid          = 0;
    dev->tx_ready        = 0;
    dev->tx_bid_err      = 0;
    dev->tx_loading      = 0;
    dev->tx_active       = 0;
    dev->tx_report_count = 0;
}

/* A chip-wide reset, which every kind of reset is but software suspend (3.3.1).
   The registers have their values at once, but the host has to wait for INITD
   (3.3.2). */
static void
cs8900_reset_chip(cs8900_t *dev)
{
    cs8900_defaults(dev);
    dev->suspended  = 0;
    dev->eeprom_wen = 0;
    cs8900_eeprom_load(dev);
    timer_on_auto(&dev->reset_timer, RESET_USEC);
    if (!dev->eight_bit)
        timer_on_auto(&dev->si_timer, RESET_USEC);
    cs8900_remap(dev);
    cs8900_irq_update(dev);
}

/* Software suspend keeps the I/O base and SelfCTL, and nothing else (3.3.1.7). */
static void
cs8900_suspend(cs8900_t *dev)
{
    uint16_t base    = cs8900_reg(dev, PP_IOBASE);
    uint16_t selfctl = cs8900_reg(dev, PP_SELFCTL);

    cs8900_defaults(dev);
    cs8900_set_reg(dev, PP_IOBASE, base);
    cs8900_set_reg(dev, PP_SELFCTL, selfctl);
    dev->suspended = 1;
    cs8900_remap(dev);
    cs8900_irq_update(dev);
}

static void
cs8900_reset(void *priv)
{
    cs8900_reset_chip((cs8900_t *) priv);
}

static int
cs8900_set_link_state(void *priv, uint32_t link_state)
{
    cs8900_t *dev = (cs8900_t *) priv;

    dev->link_up = !(link_state & (NET_LINK_DOWN | NET_LINK_TEMP_DOWN));
    cs8900_tx_kick(dev);
    return 0;
}

static void *
cs8900_init_board(const device_t *info, const cs8900_board_t *board)
{
    cs8900_t *dev  = calloc(1, sizeof(cs8900_t));
    uint16_t  base = (uint16_t) cs8900_setting(info, "base");
    uint8_t   irq  = (uint8_t) cs8900_setting(info, "irq");
    uint32_t  mac  = device_get_config_mac("mac", -1);

    dev->irq = -1;
    memcpy(dev->mac, board->oui, sizeof(board->oui));

    if (board->fits_8bit)
        dev->eight_bit = (device_get_config_int("bus_width") == 8) || !machine_has_bus(machine, MACHINE_BUS_ISA16);
    if (dev->eight_bit) {
        /* Without an EEPROM, the chip stays at 300h. */
        dev->jumper_base = base;
        dev->chip_base   = 0x300;
    } else {
        if (board->chip_base) {
            dev->jumper_base = base;
            dev->chip_base   = board->chip_base;
            base             = board->chip_base;
        }
        dev->wired = board->wired;
        memcpy(dev->intrq_irq, board->intrq_irq, sizeof(dev->intrq_irq));
        /* The jumpers are open for an IRQ that a pin is always wired to. */
        for (uint8_t pin = 0; pin < 4; pin++) {
            if (dev->intrq_irq[pin] == IRQ_JUMPER)
                dev->intrq_irq[pin] = memchr(board->intrq_irq, irq, sizeof(board->intrq_irq)) ? 0 : irq;
        }
        if (dev->wired & WIRED_DMA)
            memcpy(dev->dmarq_drq, board->dmarq_drq, sizeof(dev->dmarq_drq));
    }
    if (mac & 0xff000000) {
        /* Generate a new local MAC. */
        mac = (random_generate() << 16) | (random_generate() << 8) | random_generate();
        device_set_config_mac("mac", mac);
    }
    dev->mac[3] = (uint8_t) (mac >> 16);
    dev->mac[4] = (uint8_t) (mac >> 8);
    dev->mac[5] = (uint8_t) mac;

    snprintf(dev->nvr_name, sizeof(dev->nvr_name), "eeprom_%s_%d.nvr", info->internal_name, device_get_instance());
    if (!dev->eight_bit) {
        cs8900_eeprom_build(dev, info, base, cs8900_pin(dev->intrq_irq, 4, irq));
        cs8900_eeprom_restore(dev);
    }

    timer_add(&dev->rx_timer, cs8900_rx_timer, dev, 0);
    timer_add(&dev->dma_timer, cs8900_dma_timer, dev, 0);
    timer_add(&dev->stream_timer, cs8900_stream_timer, dev, 0);
    timer_add(&dev->tx_timer, cs8900_tx_timer, dev, 0);
    timer_add(&dev->si_timer, NULL, NULL, 0);
    timer_add(&dev->reset_timer, NULL, NULL, 0);
    timer_add(&dev->irq_timer, cs8900_irq_timer, dev, 0);
    if (dev->wired & WIRED_MEMORY) {
        mem_mapping_add(&dev->mapping, 0, 0,
                        cs8900_mem_readb, cs8900_mem_readw, NULL,
                        cs8900_mem_writeb, cs8900_mem_writew, NULL,
                        NULL, MEM_MAPPING_EXTERNAL, dev);
        mem_mapping_disable(&dev->mapping);
    }

    cs8900_reset_chip(dev);

    dev->netcard = network_attach(dev, dev->mac, cs8900_rx, cs8900_set_link_state);
    cs8900_set_link_state(dev, dev->netcard->link_state);

    return dev;
}

static void *
cs8900_init(const device_t *info)
{
    return cs8900_init_board(info, &cs8900_boards[info->local]);
}

static void
cs8900_close(void *priv)
{
    cs8900_t *dev = (cs8900_t *) priv;

    cs8900_dma_clear(dev);
    timer_disable(&dev->rx_timer);
    timer_disable(&dev->tx_timer);
    timer_disable(&dev->si_timer);
    timer_disable(&dev->reset_timer);
    timer_disable(&dev->irq_timer);
    netcard_close(dev->netcard);
    free(dev);
}

/* What both cards have of the options in the EEPROM for the driver. */
// clang-format off
#define CS8900_NETWORK_CONFIG                                       \
    { .name = "", .description = "Network", .type = CONFIG_GROUP }, \
    {                                                               \
        .name           = "media",                                  \
        .description    = "Media type",                             \
        .type           = CONFIG_SELECTION,                         \
        .default_string = NULL,                                     \
        .default_int    = 1,                                        \
        .file_filter    = NULL,                                     \
        .spinner        = { 0 },                                    \
        .selection      = {                                         \
            { .description = "Automatic", .value = 0 },             \
            { .description = "10BASE-T",  .value = 1 },             \
            { .description = ""                     }               \
        },                                                          \
        .bios           = { { 0 } }                                 \
    },                                                              \
    {                                                               \
        .name           = "ignore_media",                           \
        .description    = "Ignore missing media",                   \
        .type           = CONFIG_BINARY,                            \
        .default_string = NULL,                                     \
        .default_int    = 0,                                        \
        .file_filter    = NULL,                                     \
        .spinner        = { 0 },                                    \
        .selection      = { { 0 } },                                \
        .bios           = { { 0 } }                                 \
    }
// clang-format on

/* For a board with WIRED_MEMORY. */
// clang-format off
#define CS8900_MEMORY_CONFIG                                    \
    { .name = "", .description = "Bus", .type = CONFIG_GROUP }, \
    {                                                           \
        .name           = "mem_base",                           \
        .description    = "Memory window",                      \
        .type           = CONFIG_HEX20,                         \
        .default_string = NULL,                                 \
        .default_int    = 0,                                    \
        .file_filter    = NULL,                                 \
        .spinner        = { 0 },                                \
        .selection      = {                                     \
            { .description = "Disabled", .value = 0 },          \
            { .description = "0xC8000",  .value = 0xc8000 },    \
            { .description = "0xCC000",  .value = 0xcc000 },    \
            { .description = "0xD0000",  .value = 0xd0000 },    \
            { .description = "0xD4000",  .value = 0xd4000 },    \
            { .description = "0xD8000",  .value = 0xd8000 },    \
            { .description = "0xDC000",  .value = 0xdc000 },    \
            { .description = ""                    }            \
        },                                                      \
        .bios           = { { 0 } }                             \
    }
// clang-format on

/* For a board with WIRED_DMA, next to a "dma" setting with its channels. */
// clang-format off
#define CS8900_DMA_CONFIG                                               \
    { .name = "", .description = "Receive DMA", .type = CONFIG_GROUP }, \
    {                                                                   \
        .name           = "dma_mode",                                   \
        .description    = "Mode",                                       \
        .type           = CONFIG_SELECTION,                             \
        .default_string = NULL,                                         \
        .default_int    = EE_ISA_RXDMAONLY,                             \
        .file_filter    = NULL,                                         \
        .spinner        = { 0 },                                        \
        .selection      = {                                             \
            { .description = "All frames", .value = EE_ISA_RXDMAONLY }, \
            { .description = "Automatic",  .value = EE_ISA_AUTORXDMA }, \
            { .description = ""                      }                  \
        },                                                              \
        .bios           = { { 0 } }                                     \
    },                                                                  \
    {                                                                   \
        .name           = "dma_burst",                                  \
        .description    = "Bursts",                                     \
        .type           = CONFIG_BINARY,                                \
        .default_string = NULL,                                         \
        .default_int    = 1,                                            \
        .file_filter    = NULL,                                         \
        .spinner        = { 0 },                                        \
        .selection      = { { 0 } },                                    \
        .bios           = { { 0 } }                                     \
    },                                                                  \
    {                                                                   \
        .name           = "dma_64k",                                    \
        .description    = "64 KB buffer",                               \
        .type           = CONFIG_BINARY,                                \
        .default_string = NULL,                                         \
        .default_int    = 0,                                            \
        .file_filter    = NULL,                                         \
        .spinner        = { 0 },                                        \
        .selection      = { { 0 } },                                    \
        .bios           = { { 0 } }                                     \
    },                                                                  \
    {                                                                   \
        .name           = "stream",                                     \
        .description    = "StreamTransfer",                             \
        .type           = CONFIG_BINARY,                                \
        .default_string = NULL,                                         \
        .default_int    = 0,                                            \
        .file_filter    = NULL,                                         \
        .spinner        = { 0 },                                        \
        .selection      = { { 0 } },                                    \
        .bios           = { { 0 } }                                     \
    }
// clang-format on

static const device_config_t cs8900_isa_config[] = {
    // clang-format off
    {
        .name           = "base",
        .description    = "Address",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0x300,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "0x200", .value = 0x200 },
            { .description = "0x220", .value = 0x220 },
            { .description = "0x240", .value = 0x240 },
            { .description = "0x260", .value = 0x260 },
            { .description = "0x280", .value = 0x280 },
            { .description = "0x2A0", .value = 0x2a0 },
            { .description = "0x2C0", .value = 0x2c0 },
            { .description = "0x2E0", .value = 0x2e0 },
            { .description = "0x300", .value = 0x300 },
            { .description = "0x320", .value = 0x320 },
            { .description = "0x340", .value = 0x340 },
            { .description = "0x360", .value = 0x360 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "irq",
        .description    = "IRQ",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 10,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "IRQ 5",  .value =  5 },
            { .description = "IRQ 10", .value = 10 },
            { .description = "IRQ 11", .value = 11 },
            { .description = "IRQ 12", .value = 12 },
            { .description = ""                    }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "dma",
        .description    = "DMA",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "None",  .value = 0 },
            { .description = "DMA 5", .value = 5 },
            { .description = "DMA 6", .value = 6 },
            { .description = "DMA 7", .value = 7 },
            { .description = ""                  }
        },
        .bios           = { { 0 } }
    },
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
    {
        .name           = "bus_width",
        .description    = "Bus width",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 16,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "8-bit",  .value =  8 },
            { .description = "16-bit", .value = 16 },
            { .description = ""                    }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "EEPROM", .type = CONFIG_ADVANCED },
    CS8900_NETWORK_CONFIG,
    CS8900_MEMORY_CONFIG,
    CS8900_DMA_CONFIG,
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t tseth10_config[] = {
    // clang-format off
    {
        .name           = "base",
        .description    = "Address",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0x300,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "0x300", .value = 0x300 },
            { .description = "0x310", .value = 0x310 },
            { .description = "0x320", .value = 0x320 },
            { .description = "0x330", .value = 0x330 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "irq",
        .description    = "IRQ",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 12,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "IRQ 5",  .value =  5 },
            { .description = "IRQ 6",  .value =  6 },
            { .description = "IRQ 7",  .value =  7 },
            { .description = "IRQ 12", .value = 12 },
            { .description = ""                    }
        },
        .bios           = { { 0 } }
    },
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
    { .name = "", .description = "EEPROM", .type = CONFIG_ADVANCED },
    CS8900_NETWORK_CONFIG,
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t cs8900a_device = {
    .name          = "Crystal CS8900A",
    .internal_name = "cs8900a",
    .flags         = DEVICE_ISA | DEVICE_ISA16,
    .local         = CS8900_ISA,
    .init          = cs8900_init,
    .close         = cs8900_close,
    .reset         = cs8900_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = cs8900_isa_config
};

const device_t tseth10_device = {
    .name          = "Technologic Systems TS-ETH10",
    .internal_name = "tseth10",
    .flags         = DEVICE_ISA16,
    .local         = CS8900_TSETH10,
    .init          = cs8900_init,
    .close         = cs8900_close,
    .reset         = cs8900_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = tseth10_config
};
