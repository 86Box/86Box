/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The 3Com EtherLink III adapters: the ISA revision B (3C509B),
 *          and the Micro Channel 3C529 and 3C529-TP.
 *
 *          The parallel tasking EtherLink III: eight sixteen byte register
 *          windows behind one command register, programmed I/O only, with
 *          an 8 KB packet RAM split into a transmit and a receive FIFO. The
 *          B differs from the original 3C509 in its RAM, its Internal
 *          Configuration register and Plug and Play; this is the B.
 *          The card has no jumpers. After reset it answers nothing but the
 *          ID sequence at an 01x0h port; the ID command state then reads
 *          the EEPROM out bit by bit and activates the card at the I/O
 *          base the EEPROM or the host names. A Global Reset returns it to
 *          that state, which is how drivers find it again on reload.
 *
 *          The MCA adapters have neither ID sequence nor Plug and Play: the
 *          system configuration program writes their I/O base, transceiver,
 *          boot PROM window and IRQ into the POS registers (10-1). They
 *          carry an Adapter ID, 627Ch for the coax board and 627Dh for the
 *          twisted-pair board, where the ISA cards carry a Product ID, and
 *          Window 0's Address Configuration register is a read-only copy
 *          of the POS bits.
 *
 *          Written against the "EtherLink III Parallel Tasking ISA, EISA,
 *          Micro Channel, and PCMCIA Adapter Drivers Technical Reference",
 *          3Com part 09-0398-002B. Register and command names below are
 *          that book's. Both ISA activation mechanisms are modelled, 3Com's
 *          ID contention and Plug and Play. The boot PROM is: the configuration's
 *          ROM size and base name the part and its window, and ROM Control
 *          pages a part of 32 or 64 K through the ISA card's 16 K window.
 *
 *          The transmit and receive FIFO handling follows the Fast
 *          EtherLink EISA model in net_3c59x_eisa.c, which shares the
 *          EtherLink III programming model.
 *
 * Authors: Mike Lycett and contributors
 *          Marcos Alves
 *
 *          Copyright 2026 Mike Lycett.
 *          Copyright 2026 Marcos Alves.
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
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mca.h>
#include <86box/mem.h>
#include <86box/pic.h>
#include <86box/timer.h>
#include <86box/random.h>
#include <86box/rom.h>
#include <86box/thread.h>
#include <86box/network.h>
#include <86box/nvr.h>
#include <86box/isapnp.h>
#include <86box/pcmcia.h>
#include <86box/plat_unused.h>

#ifdef ENABLE_3C509B_LOG
int el3_do_log = ENABLE_3C509B_LOG;

static void
el3_log(const char *fmt, ...)
{
    va_list ap;

    if (el3_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define el3_log(fmt, ...)
#endif

/* The ISA cards, by EEPROM Product ID. */
enum {
    BOARD_TPO   = 0, /* 3C509B-TPO: 10BASE-T */
    BOARD_TPAUI = 1, /* 3C509B-TP: 10BASE-T and AUI */
    BOARD_COMBO = 2, /* 3C509B-COMBO: 10BASE-T, 10BASE2 and AUI */
    BOARD_BNC   = 3  /* 3C509B: 10BASE2 and AUI */
};

/* The MCA adapters carry an Adapter ID in EEPROM word 3 where the ISA and
   EISA cards carry a Product ID. It is what POS registers 0 and 1, and
   Window 0 offset 2, read back (7-10, 7-14, 10-1). */
#define MCA_ADAPTER_ID_COAX 0x627c /* 3C529 */
#define MCA_ADAPTER_ID_TP   0x627d /* 3C529-TP */

/* The MCA cards, by EEPROM Adapter ID. */
enum {
    BOARD_3C529    = 0, /* 3C529: 10BASE2 and AUI */
    BOARD_3C529_TP = 1  /* 3C529-TP: 10BASE-T and AUI */
};

/* The PC Card, as its device's local; and the LAN function of
   the 3C562 LAN+modem PC Card (src/pcmcia/pccard_3c562.c). */
#define BOARD_PCCARD     0x589
#define BOARD_PCCARD_MFC 0x562

/* The on-board 3C509B of the Dell OptiPlex GXL/GXM: a Plug and Play ISA
   adapter fixed to the 10BASE-T and AUI model. */
#define BOARD_ONBOARD    0x509

/* Everything that differs from one card in the family to the next: the
   identity in EEPROM word 3, the EEPROM's default transceiver, and the
   connector the board has fitted (AUI 0x20, coax 0x10, TP 0x02), which
   Configuration Control reports (7-12, 7-15). An MCA card takes its
   transceiver from POS instead, so its EEPROM field is only what an
   unconfigured card would carry. */
typedef struct el3_variant_t {
    uint16_t identity;
    uint16_t transceiver;
    uint8_t  connectors;
} el3_variant_t;

static const el3_variant_t el3_isa_variants[4] = {
    { 0x9550, 0x0000, 0x02 },
    { 0x9050, 0x0000, 0x22 },
    { 0x9450, 0x0000, 0x32 },
    { 0x9150, 0xc000, 0x30 }
};

static const el3_variant_t el3_mca_variants[2] = {
    { MCA_ADAPTER_ID_COAX, 0xc000, 0x30 },
    { MCA_ADAPTER_ID_TP,   0x0000, 0x22 }
};

/* The PC Card, the 3C589D -- 10BASE-T and 10BASE2 through its
   dongle, Product ID 9058h. */
static const el3_variant_t el3_pccard_variant = { 0x9058, 0x0000, 0x12 };

/* The 3C562's LAN function -- 10BASE-T only.  Product ID 9562h
   by the family's numbering; not checked against a real card. */
static const el3_variant_t el3_3c562_variant = { 0x9562, 0x0000, 0x02 };

/* The boot EPROM's image, in the layout the ROM directory uses. */
#define ROM_PATH_3C509 "roms/network/3c509/BootWare_3C509_v1.0.BIN"
#define ROM_PATH_3C509B "roms/network/3c509/3C5-TriROMv1.7.BIN"
#define PROM_MAX        0x10000 /* the largest part ROM SIZE names (7-17) */

/* ---- the register map ---------------------------------------------------- */

#define REG_COMMAND 0x0e

#define W0_MANUFACTURER_ID 0x00
#define W0_PRODUCT_ID      0x02
#define W0_CONFIG_CONTROL  0x04
#define W0_ADDRESS_CONFIG  0x06
#define W0_RESOURCE_CONFIG 0x08
#define W0_EEPROM_COMMAND  0x0a
#define W0_EEPROM_DATA     0x0c

#define W1_DATA      0x00 /* TX PIO data on write, RX PIO data on read */
#define W1_RX_STATUS 0x08
#define W1_TIMER     0x0a
#define W1_TX_STATUS 0x0b
#define W1_TX_FREE   0x0c

#define W3_INTERNAL_CONFIG 0x00
#define W3_ROM_CONTROL     0x05
#define W3_RX_FREE         0x0a
#define W3_TX_FREE         0x0c

#define W4_FIFO_DIAGNOSTIC    0x04
#define W4_NETWORK_DIAGNOSTIC 0x06
#define W4_CONTROLLER_STATUS  0x08
#define W4_MEDIA_STATUS       0x0a

#define W5_TX_START_THRESH 0x00
#define W5_TX_AVAIL_THRESH 0x02
#define W5_RX_EARLY_THRESH 0x06
#define W5_RX_FILTER       0x08
#define W5_INTERRUPT_MASK  0x0a
#define W5_READ_ZERO_MASK  0x0c

#define W6_CARRIER_LOST      0x00
#define W6_SQE_ERRORS        0x01
#define W6_MULTIPLE_COLL     0x02
#define W6_SINGLE_COLL       0x03
#define W6_LATE_COLL         0x04
#define W6_RX_OVERRUNS       0x05
#define W6_FRAMES_XMITTED_OK 0x06
#define W6_FRAMES_RCVD_OK    0x07
#define W6_FRAMES_DEFERRED   0x08
#define W6_BYTES_RCVD_OK     0x0a
#define W6_BYTES_XMITTED_OK  0x0c

/* Commands: the top five bits of the word written to REG_COMMAND. */
#define CMD_GLOBAL_RESET        0x00
#define CMD_SELECT_WINDOW       0x01
#define CMD_START_COAX          0x02
#define CMD_RX_DISABLE          0x03
#define CMD_RX_ENABLE           0x04
#define CMD_RX_RESET            0x05
#define CMD_RX_DISCARD          0x08
#define CMD_TX_ENABLE           0x09
#define CMD_TX_DISABLE          0x0a
#define CMD_TX_RESET            0x0b
#define CMD_REQUEST_INTERRUPT   0x0c
#define CMD_ACK_INTERRUPT       0x0d
#define CMD_SET_INTERRUPT_MASK  0x0e
#define CMD_SET_READ_ZERO_MASK  0x0f
#define CMD_SET_RX_FILTER       0x10
#define CMD_SET_RX_EARLY_THRESH 0x11
#define CMD_SET_TX_AVAIL_THRESH 0x12
#define CMD_SET_TX_START_THRESH 0x13
#define CMD_STATISTICS_ENABLE   0x15
#define CMD_STATISTICS_DISABLE  0x16
#define CMD_STOP_COAX           0x17
#define CMD_SET_TX_RECLAIM      0x18
#define CMD_POWER_UP            0x1b
#define CMD_POWER_DOWN_FULL     0x1c
#define CMD_POWER_AUTO          0x1d

/* Status. */
#define INT_LATCH           0x0001
#define INT_ADAPTER_FAILURE 0x0002
#define INT_TX_COMPLETE     0x0004
#define INT_TX_AVAILABLE    0x0008
#define INT_RX_COMPLETE     0x0010
#define INT_RX_EARLY        0x0020
#define INT_REQUESTED       0x0040
#define INT_UPDATE_STATS    0x0080
#define INT_SOURCES         0x00fe

/* TX Status. */
#define TXS_OVERFLOW       0x04
#define TXS_MAX_COLLISIONS 0x08
#define TXS_UNDERRUN       0x10
#define TXS_JABBER         0x20
#define TXS_INT_REQUESTED  0x40
#define TXS_COMPLETE       0x80

/* RX Status. */
#define RXS_INCOMPLETE 0x8000
#define RXS_ERROR      0x4000
#define RXS_OVERSIZE   0x0800 /* error code 001 in bits 13:11 */
#define RXS_BYTES      0x07ff

#define RXF_INDIVIDUAL 0x01
#define RXF_MULTICAST  0x02
#define RXF_BROADCAST  0x04
#define RXF_ALL        0x08

#define FIFO_TX_OVERRUN  0x0400
#define FIFO_RX_OVERRUN  0x0800
#define FIFO_RX_UNDERRUN 0x2000

#define MEDIA_CRC_STRIP_DIS    0x0004
#define MEDIA_SQE_STATS        0x0008
#define MEDIA_JABBER_ENABLE    0x0040
#define MEDIA_LINK_BEAT_ENABLE 0x0080
#define MEDIA_LINK_BEAT_DETECT 0x0800
#define MEDIA_RESERVED_ONE     0x2000
#define MEDIA_COAX_ENABLED     0x4000
#define MEDIA_TP_ENABLED       0x8000
#define MEDIA_WRITABLE         (MEDIA_CRC_STRIP_DIS | MEDIA_SQE_STATS | MEDIA_JABBER_ENABLE | MEDIA_LINK_BEAT_ENABLE)

#define DIAG_ASIC_REV_B    0x0004 /* revision 2 in bits 5:1 */
#define DIAG_STATS_ENABLED 0x0080
#define DIAG_TX_RESET_REQD 0x0100
#define DIAG_RX_ENABLED    0x0400
#define DIAG_TX_ENABLED    0x0800
#define DIAG_LOOPBACK      0xf000 /* external, encoder/decoder, controller, FIFO */
#define DIAG_EXT_LOOPBACK  0x8000
#define DIAG_FIFO_LOOPBACK 0x1000

#define CC_ENABLE 0x0001
#define CC_RESET  0x0004

#define AC_IO_BASE 0x001f
#define AC_EISA    0x001f
#define AC_ROM     0x3f00 /* ROM size and base */
#define AC_XCVR    0xc000

/* The transmit preamble's first word. */
#define TXP_INTERRUPT   0x8000
#define TXP_CRC_DISABLE 0x2000
#define TXP_LENGTH      0x07ff

/* Every threshold is a byte count with the low two bits dropped. Anything
   above 1,792 disables the three of them; 2,044 is the power-on value. */
#define THRESH_MASK 0x07fc
#define THRESH_MAX  1792
#define THRESH_OFF  2044

#define RX_FRAME_MAX (NET_MAX_FRAME + 4)
#define TX_FRAME_MAX (NET_MAX_FRAME + 4)
#define RX_QUEUE     32
#define TX_STATUS_MAX 31
#define RAM_SIZE     8192
/* Frames held while the transmitter is off, each a six byte header and its
   data. The worst case is one byte frames, each taking a dword of the TX
   FIFO and seven bytes here, in the largest TX FIFO: half of 32 KB. */
#define TX_PEND_MAX  (((32768 / 2) / 4) * 7 + TX_FRAME_MAX + 8)

/* The ID sequence state machine. */
enum {
    IDS_WAIT = 0,
    IDS_CMD
};

typedef struct el3_rx_frame_t {
    uint8_t  data[RX_FRAME_MAX];
    uint16_t len;
    uint16_t pos;
    uint16_t error; /* RX Status bits 14:11 */
} el3_rx_frame_t;

typedef struct el3_t {
    uint8_t board;

    netcard_t *card;
    uint8_t    mac[6];

    /* MCA adapters only. */
    uint8_t mca;
    uint8_t pos_regs[8];

    /* The PC Card (3C589D).  Its socket gives it its I/O window
       and steers its interrupt; the card answers once its Configuration
       Option Register holds a configuration index. */
    uint8_t  pccard;
    int      pc_socket;
    uint8_t  pc_cor;
    pccard_t pc;
    uint8_t  pc_cis[256];
    int      pc_cis_len;
    /* ...or a function of a multi-function card (the 3C562), which holds
       the configuration registers and the card's IREQ. */
    pccard_mfc_t *pc_mfc;
    int           pc_func;
    pccard_func_t pc_fn;

    /* The EEPROM file. */
    char    nvr_name[64];

    /* Plug and Play: the card's resource data is EEPROM words 18h-3Fh, and
       its power-up registers the configuration the EEPROM last loaded. */
    uint8_t                pnp;
    void                  *pnp_card;
    uint8_t                pnp_rom[80];
    isapnp_device_config_t pnp_power_up;

    /* The ISA activation mechanism. */
    uint8_t  ids_state;
    uint16_t id_port;    /* the last 01x0h port a zero was written to */
    uint8_t  id_next;    /* the next byte the sequence expects */
    uint8_t  id_count;
    uint8_t  tag;
    uint8_t  active;
    uint16_t io_base;

    /* Interrupts. */
    uint8_t  irq;
    uint8_t  irq_line; /* what the card is driving now */
    uint8_t  latch;
    uint64_t timer_start;
    uint16_t int_status;
    uint16_t int_mask;
    uint16_t read_zero_mask;

    /* Window 0. */
    uint8_t  window;
    uint16_t config_control;
    uint16_t address_config;
    uint16_t resource_config;
    uint16_t product_id;
    uint16_t eeprom_command;
    uint16_t eeprom_data;
    uint16_t eeprom[64];
    uint8_t  eeprom_write_enabled;
    uint64_t eeprom_busy_until; /* tsc when EEPROM Busy goes off */
    uint8_t  cmd_low;

    uint8_t station_addr[6];

    uint32_t internal_config;
    uint8_t  rom_control;

    /* The boot PROM: the EPROM's image, and the part and window the
       configuration names (el3_rom_window). A paged part is read through
       its window one 16 KB page at a time, the page being bits 1:0 of the
       ROM Control register (6-22). */
    uint8_t      *prom;        /* the image, a power of two long */
    uint32_t      prom_mask;   /* its length less one */
    mem_mapping_t prom_mapping;
    uint32_t      prom_base;   /* the window, 0 when none */
    uint32_t      prom_window; /* its size */
    uint32_t      prom_part;   /* the part's size as ROM SIZE names it */
    uint8_t       prom_paged;  /* the window shows the page ROM Control picks */

    uint16_t fifo_diag;
    uint8_t  bist_ctl; /* FIFO Diagnostic's write-only BIST and BFC bits as last written */
    uint16_t network_diagnostic;
    uint8_t  rx_testen; /* Ethernet Controller Status bit 0 */
    uint16_t media_status;
    uint8_t  coax_running;
    uint8_t  powered_down; /* Power Down Full */

    uint16_t tx_start_thresh;
    uint16_t tx_avail_thresh;
    uint16_t rx_early_thresh;
    uint16_t rx_filter;

    uint8_t  stats_enabled;
    uint16_t stat_pend_rx; /* a latched update: its byte count + 1, or 0 */
    uint16_t stat_pend_tx;
    uint8_t  carrier_lost;
    uint8_t  sqe_errors;
    uint8_t  multiple_coll;
    uint8_t  single_coll;
    uint8_t  late_coll;
    uint8_t  rx_overruns;
    uint8_t  frames_xmitted_ok;
    uint8_t  frames_rcvd_ok;
    uint8_t  frames_deferred;
    uint16_t bytes_rcvd_ok;
    uint16_t bytes_xmitted_ok;
    uint8_t  stat_latch_hi;

    uint8_t link_up;

    /* Transmit: one frame assembled at a time. Frames completed while the
       transmitter is disabled wait in tx_pend as a six byte header (length
       kept, length written, preamble flags) and their data. */
    uint8_t  tx_enabled;
    uint32_t tx_size;
    uint8_t  tx_pre[4];
    uint8_t  tx_pre_got;
    uint16_t tx_length;
    uint16_t tx_flags;
    uint8_t  tx_frame[TX_FRAME_MAX + 4];
    uint16_t tx_got;
    uint16_t tx_count;
    uint8_t  tx_pend[TX_PEND_MAX];
    uint32_t tx_pend_len;
    uint32_t tx_pend_fifo;
    uint8_t  tx_out[TX_FRAME_MAX + 64];
    uint8_t  tx_pad_left;
    uint8_t  tx_status[TX_STATUS_MAX];
    uint8_t  tx_status_count;
    uint8_t  tx_status_full; /* the transmitter stopped for a full stack */

    /* Receive. */
    uint8_t        rx_enabled;
    uint32_t       rx_size;
    uint32_t       rx_used;
    el3_rx_frame_t rx_queue[RX_QUEUE];
    uint8_t        rx_head;
    uint8_t        rx_count;
} el3_t;

static void el3_update_irq(el3_t *dev);
static void el3_mca_pos_apply(el3_t *dev);
static void el3_prom_place(el3_t *dev, uint8_t field);
static void el3_prom_show(el3_t *dev);
static void el3_isa_prom_update(el3_t *dev);
static uint16_t el3_status(const el3_t *dev);
static void el3_pccard_plug(el3_t *dev);

/* The card this instance is, from the bus it sits on and the board it was
   made as. */
static const el3_variant_t *
el3_variant(const el3_t *dev)
{
    if (dev->pccard)
        return dev->board ? &el3_3c562_variant : &el3_pccard_variant;   /* board 1: the 3C562's LAN */
    return dev->mca ? &el3_mca_variants[dev->board] : &el3_isa_variants[dev->board];
}

/* ---- the serial EEPROM ---------------------------------------------------- */

static uint8_t
el3_xor_bytes(const uint16_t *e, uint8_t from, uint8_t to)
{
    uint8_t sum = 0;

    for (uint8_t i = from; i <= to; i++)
        sum ^= (uint8_t) ((e[i] & 0xff) ^ (e[i] >> 8));
    return sum;
}

/* A real 3C509B-COMBO's EEPROM, read through the ID port. Word 13h selects
   ISA contention only, so the card never takes part in Plug and Play
   isolation. Words 18h-3Fh are its Plug and Play resource data, as read. */
static const uint16_t el3_eeprom_image[64] = {
    0x0020, 0xaf6f, 0x105e, 0x9450, 0xbd6c, 0x0036, 0x4841, 0x6d50,
    0x0812, 0x3000, 0x0020, 0xaf6f, 0x105e, 0xbf10, 0x0000, 0x1785,
    0x2083, 0x0000, 0x0000, 0x0004, 0x0001, 0x0000, 0x0000, 0xc405,
    0x6d50, 0x9450, 0x105e, 0xaf6f, 0x0a2e, 0x1010, 0x1982, 0x3300,
    0x6f43, 0x206d, 0x4333, 0x3035, 0x4239, 0x4520, 0x6874, 0x7265,
    0x694c, 0x6b6e, 0x4920, 0x4949, 0x5015, 0x506d, 0x0394, 0x411c,
    0x80d0, 0x22f7, 0x9ea8, 0x0147, 0x0210, 0x03e0, 0x1010, 0x0981,
    0x4300, 0x0c80, 0x0de0, 0x2000, 0x0020, 0xb179, 0x0000, 0x0000
};

/* The Plug and Play checksums in words 18h-3Fh: the serial identifier's
   LFSR checksum (the ISA Plug and Play specification's, byte 8) and the
   resource data checksum after the end tag (the sum of resource data
   comes to zero). Then word 17h, the secondary checksum, as 3C5X9CFG
   computes it (its routines at 156E:05D4 and 156E:0660): the high byte
   XORs every byte of words 10h-12h and 18h-3Fh, the low byte those of
   words 13h-16h. Both give the real card's values from its own image. */
static void
el3_pnp_checksums(uint16_t *e)
{
    uint8_t b[80];
    uint8_t lfsr = 0x6a;
    uint8_t sum  = 0;
    int     i;

    for (i = 0; i < 40; i++) {
        b[i * 2]     = (uint8_t) e[0x18 + i];
        b[i * 2 + 1] = (uint8_t) (e[0x18 + i] >> 8);
    }
    for (i = 0; i < 64; i++) {
        const uint8_t bit = (b[i >> 3] >> (i & 7)) & 1;
        const uint8_t in  = (uint8_t) (((lfsr ^ (lfsr >> 1)) & 1) ^ bit);

        lfsr = (uint8_t) ((lfsr >> 1) | (in << 7));
    }
    b[8] = lfsr;
    for (i = 9; i < 79; i++) {
        if (b[i] == 0x79) { /* the end tag, which the checksum covers too */
            b[i + 1] = (uint8_t) -(uint8_t) (sum + b[i]);
            break;
        }
        sum += b[i];
        if (b[i] & 0x80) { /* a large item: its tag, length and data */
            const int len = b[i + 1] | (b[i + 2] << 8);

            for (int j = 1; j <= len + 2; j++)
                sum += b[i + j];
            i += len + 2;
        } else {
            for (int j = 1; j <= (b[i] & 7); j++)
                sum += b[i + j];
            i += b[i] & 7;
        }
    }
    for (i = 0; i < 40; i++)
        e[0x18 + i] = (uint16_t) (b[i * 2] | (b[i * 2 + 1] << 8));

    e[0x17] = (uint16_t) ((el3_xor_bytes(e, 0x10, 0x12) ^ el3_xor_bytes(e, 0x18, 0x3f)) << 8 |
                          el3_xor_bytes(e, 0x13, 0x16));
}

/* Writes an EEPROM word, saying whether it differed. */
static int
el3_eeprom_put(uint16_t *e, uint8_t word, uint16_t value)
{
    if (e[word] == value)
        return 0;
    e[word] = value;
    return 1;
}

/* The fields the emulator owns, written over whatever is in the EEPROM:
   the node address with its OEM copy (words 00h-02h, 0Ah-0Ch), the product,
   and the Plug and Play serial identifier that carries the node address's last
   four bytes (words 19h-1Bh), as on the real card. Whether an EPROM is fitted
   and where it sits, the I/O base, the IRQ and how the card is activated are
   the configuration software's to set (3C5X9CFG), so they are not touched
   here. Says whether anything had to change. */
static int
el3_eeprom_host_fields(el3_t *dev)
{
    const el3_variant_t *var = el3_variant(dev);
    uint16_t            *e   = dev->eeprom;
    int                  changed = 0;

    changed |= el3_eeprom_put(e, 0x00, (uint16_t) ((dev->mac[0] << 8) | dev->mac[1]));
    changed |= el3_eeprom_put(e, 0x01, (uint16_t) ((dev->mac[2] << 8) | dev->mac[3]));
    changed |= el3_eeprom_put(e, 0x02, (uint16_t) ((dev->mac[4] << 8) | dev->mac[5]));
    changed |= el3_eeprom_put(e, 0x0a, e[0x00]);
    changed |= el3_eeprom_put(e, 0x0b, e[0x01]);
    changed |= el3_eeprom_put(e, 0x0c, e[0x02]);
    changed |= el3_eeprom_put(e, 0x03, var->identity);
    changed |= el3_eeprom_put(e, 0x19, var->identity);
    changed |= el3_eeprom_put(e, 0x1a, (uint16_t) ((dev->mac[4] << 8) | dev->mac[5]));
    changed |= el3_eeprom_put(e, 0x1b, (uint16_t) ((dev->mac[2] << 8) | dev->mac[3]));

    /* The logical device ID carries the board's product: TCM5090, 5091, 5094 or 5095. */
    changed |= el3_eeprom_put(e, 0x2d, (uint16_t) ((e[0x2d] & 0x00ff) | ((var->identity & 0xff) << 8)));
    changed |= el3_eeprom_put(e, 0x2e, (uint16_t) ((e[0x2e] & 0xff00) | (var->identity >> 8)));

    return changed;
}

/* The checksums the card checks over its EEPROM (7-28): the Plug and Play
   data's own, and the one over words 00h-0Eh. High byte over words 0-0Eh
   less 8, 9 and 0Dh; low byte over those three. The real card's own
   checksum agrees with this, and so does 3C5X9CFG's. */
static void
el3_eeprom_checksums(el3_t *dev)
{
    uint16_t *e = dev->eeprom;
    uint8_t   hi;
    uint8_t   lo;

    el3_pnp_checksums(e);

    hi      = el3_xor_bytes(e, 0x00, 0x07) ^ el3_xor_bytes(e, 0x0a, 0x0c) ^ el3_xor_bytes(e, 0x0e, 0x0e);
    lo      = el3_xor_bytes(e, 0x08, 0x09) ^ el3_xor_bytes(e, 0x0d, 0x0d);
    e[0x0f] = (uint16_t) ((hi << 8) | lo);
}

/* The part and window a ROM field names: ROM SIZE in its bits 5:4 and ROM
   BASE in 3:0, as Address Configuration bits 13:8 hold them (7-16). ROM
   SIZE is "the size of the ROM installed", 8, 16, 32 or 64 K. An 8 K part
   shows whole in an 8 K window, ROM BASE its 8 K step from C0000h; a larger
   one only through a 16 K window, ROM BASE bit 0 not decoded and 0001b
   C0000h, "ROMs larger than 16 K ... must be paged using the ROM Page bits
   in the ROM Control register" (7-17, 7-18). ROM BASE 0000b is no PROM. */
static void
el3_rom_window(uint8_t field, uint32_t *base, uint32_t *window, uint32_t *part, uint8_t *paged)
{
    const uint32_t step = field & 0x0f;
    const uint32_t size = 0x2000u << ((field >> 4) & 3);

    *base   = 0x00000;
    *window = 0;
    *part   = 0;
    *paged  = 0;
    if (step == 0)
        return;

    *part = size;
    if (size == 0x2000) {
        *window = 0x2000;
        *base   = 0xc0000 + (step << 13);
    } else {
        *window = 0x4000;
        *base   = 0xc0000 + ((step >> 1) << 14);
        *paged  = (size > 0x4000);
    }
}

/* The 3C529's: its POS ROM Size "selects the window size of the boot PROM.
   The PROM may be 8 K, 16 K, or 32 K", each a whole window -- 32 K at
   C0000h for 0001b, and at C8000h, D0000h, D8000h for 01xxb, 10xxb, 11xxb
   (7-11). There is no ROM Control register to page it ("3C509B only",
   6-22), and no 64 K size. ROM BASE 0000b is no PROM. */
static void
el3_mca_rom_window(uint8_t field, uint32_t *base, uint32_t *window, uint32_t *part, uint8_t *paged)
{
    const uint32_t step = field & 0x0f;
    const uint32_t size = 0x2000u << ((field >> 4) & 3);

    *base   = 0x00000;
    *window = 0;
    *part   = 0;
    *paged  = 0;
    if ((step == 0) || (size > 0x8000))
        return;

    *part   = size;
    *window = size;
    if (size == 0x2000)
        *base = 0xc0000 + (step << 13);
    else if (size == 0x4000)
        *base = 0xc0000 + ((step >> 1) << 14);
    else
        *base = 0xc0000 + ((step >> 2) << 15);
}

/* The EEPROM a card ships with: the image read from a real card, with the
   settings the configuration software owns set to their factory defaults -
   I/O base, IRQ, transceiver and no boot PROM (7-16) - and the emulator's
   own fields on top. */
static void
el3_eeprom_build(el3_t *dev, uint16_t base, uint8_t irq)
{
    const el3_variant_t *var = el3_variant(dev);
    uint16_t            *e   = dev->eeprom;

    memcpy(e, el3_eeprom_image, sizeof(dev->eeprom));

    /* The ROM field is left zero: the card ships without an EPROM fitted, and
       where one is fitted is the EEPROM's business, named from software (7-16). */
    e[0x08] = (uint16_t) ((e[0x08] & ~(AC_XCVR | AC_ROM | AC_IO_BASE)) | var->transceiver | (((base - 0x200) >> 4) & AC_IO_BASE));
    e[0x09] = (uint16_t) ((e[0x09] & 0x0fff) | (irq << 12));

    /* Word 13h bits 3:2 load ISA ACTIVATION SELECT (7-23): 00b, both
       mechanisms, with Plug and Play on; 01b, ISA contention only, as the
       card this image was read from was set and as 3C5X9CFG /PNP:N sets it. */
    e[0x13] = dev->pnp ? 0x0000 : 0x0004;

    el3_eeprom_host_fields(dev);
    el3_eeprom_checksums(dev);
}

/* The EEPROM is kept in the VM's folder, so what a configuration utility
   writes survives power-off as it does on the card. The file is the EEPROM
   itself, its 64 words little-endian, nothing of the emulator's in it but
   the fields it owns. */
static void
el3_eeprom_save(const el3_t *dev)
{
    FILE   *fp = nvr_fopen((char *) dev->nvr_name, "wb");
    uint8_t buf[128];

    if (fp == NULL)
        return;
    for (uint8_t i = 0; i < 64; i++) {
        buf[i * 2]     = (uint8_t) dev->eeprom[i];
        buf[i * 2 + 1] = (uint8_t) (dev->eeprom[i] >> 8);
    }
    fwrite(buf, 1, sizeof(buf), fp);
    fclose(fp);
}

static int
el3_eeprom_restore(el3_t *dev)
{
    FILE   *fp = nvr_fopen((char *) dev->nvr_name, "rb");
    uint8_t buf[128];
    long    size;
    int     changed;

    if (fp == NULL)
        return 0;

    /* The EEPROM is the last 128 bytes of the file. Files written before it
       was kept on its own have the settings it was built from in front of
       them; how long that is does not have to be known. */
    if ((fseek(fp, 0, SEEK_END) != 0) || ((size = ftell(fp)) < (long) sizeof(buf)) ||
        (fseek(fp, size - (long) sizeof(buf), SEEK_SET) != 0) ||
        (fread(buf, 1, sizeof(buf), fp) != sizeof(buf))) {
        fclose(fp);
        return 0;
    }
    fclose(fp);

    for (uint8_t i = 0; i < 64; i++)
        dev->eeprom[i] = (uint16_t) (buf[i * 2] | (buf[i * 2 + 1] << 8));

    /* A board or node address the configuration has since changed takes the
       fields that name it with it, and the checksums over them. */
    changed = el3_eeprom_host_fields(dev);
    if (changed)
        el3_eeprom_checksums(dev);

    /* Write the file back the way it is kept now: the EEPROM alone, in one
       piece. */
    if (changed || (size != (long) sizeof(buf)))
        el3_eeprom_save(dev);
    return 1;
}

/* The automatic configuration at reset: Address Configuration, Resource
   Configuration and the Product ID from words 8, 9 and 3, and Internal
   Configuration from words 12h and 13h. */
static void
el3_eeprom_load(el3_t *dev)
{
    dev->address_config  = dev->eeprom[0x08];
    dev->resource_config = dev->eeprom[0x09];
    dev->product_id      = dev->eeprom[0x03];
    dev->internal_config = ((uint32_t) dev->eeprom[0x13] << 16) | dev->eeprom[0x12];
    /* RAM width reads zero on this ASIC whatever the EEPROM says. */
    dev->internal_config &= ~0x00000008U;
}

/* ---- the RAM partition ---------------------------------------------------- */

static void
el3_partition(el3_t *dev)
{
    uint32_t total = ((dev->internal_config & 7) == 2) ? 32768 : RAM_SIZE;

    switch ((dev->internal_config >> 16) & 3) {
        case 1: /* TX:RX 1:3 */
            dev->tx_size = total / 4;
            break;
        case 2: /* 1:1 */
            dev->tx_size = total / 2;
            break;
        default: /* 3:5 */
            dev->tx_size = total * 3 / 8;
            break;
    }
    dev->rx_size = total - dev->tx_size;
}

/* ---- interrupts ------------------------------------------------------------- */

static uint8_t
el3_irq_of(uint16_t resource_config)
{
    switch (resource_config >> 12) {
        case 0x3:
        case 0x5:
        case 0x7:
        case 0x9:
        case 0xa:
        case 0xb:
        case 0xc:
        case 0xf:
            return (uint8_t) (resource_config >> 12);
        default:
            return 0; /* the other values disable the IRQ line drivers */
    }
}

static uint64_t
el3_now(void)
{
#ifdef USE_DYNAREC
    if (cpu_use_dynarec)
        update_tsc();
#endif
    return tsc;
}

/* Timer: "a free-running 8-bit counter" at 3.2 us a count, "reset to zero
   whenever the interrupt output transitions from inactive to active", which
   stops at 255 (6-22). It runs from power-on, so a card that has not
   interrupted since reads FFh. */
static uint8_t
el3_timer_read(const el3_t *dev)
{
    double per_tick = ((double) TIMER_USEC / 4294967296.0) * 3.2;
    double ticks;

    if (per_tick <= 0.0)
        return 0xff;

    ticks = (double) (el3_now() - dev->timer_start) / per_tick;
    return (ticks >= 255.0) ? 0xff : (uint8_t) ticks;
}

/* The Interrupt Latch is the interrupt. The line drivers are off until the
   driver sets ENA, and off whenever Window 0 is selected. ISA interrupts
   are edges, so the PIC hears only the transitions. */
static void
el3_update_irq(el3_t *dev)
{
    uint16_t live = dev->int_status & dev->read_zero_mask & dev->int_mask & INT_SOURCES;
    uint8_t  line;

    if (live && !dev->latch) {
        dev->latch       = 1;
        dev->timer_start = el3_now();
    }

    line = dev->latch && dev->irq && dev->active && (dev->config_control & CC_ENABLE) && (dev->window != 0);
    if (dev->pccard && !dev->pc_mfc)
        line = line && (dev->pc_cor & 0x3f);
    if (line == dev->irq_line)
        return;
    dev->irq_line = line;
    if (dev->pc_mfc)
        pccard_mfc_irq(dev->pc_mfc, dev->pc_func, line);   /* its COR gates it */
    else if (dev->pccard)
        pcmcia_card_irq(dev->pc_socket, line);   /* the socket steers it */
    else if (line)
        picint(1 << dev->irq);
    else
        picintc(1 << dev->irq);
    el3_log("3C509B: IRQ %i %s (status %04x)\n", dev->irq, line ? "up" : "down", el3_status(dev));
}

static void
el3_set_irq(el3_t *dev, uint8_t irq)
{
    if (irq == dev->irq)
        return;
    if (dev->irq_line && !dev->pccard)
        picintc(1 << dev->irq);
    dev->irq_line = 0;
    dev->irq      = irq;
    el3_update_irq(dev);
}

static void
el3_raise(el3_t *dev, uint16_t bits)
{
    dev->int_status |= bits;
    el3_update_irq(dev);
}

static void
el3_lower(el3_t *dev, uint16_t bits)
{
    dev->int_status &= (uint16_t) ~bits;
    el3_update_irq(dev);
}

/* Adapter Failure stands for its causes in FIFO Diagnostic, each cleared
   only by the reset of its own side. */
static void
el3_adapter_failure(el3_t *dev, uint16_t cause)
{
    dev->fifo_diag |= cause;
    el3_raise(dev, INT_ADAPTER_FAILURE);
}

static void
el3_adapter_failure_check(el3_t *dev)
{
    if (!(dev->fifo_diag & (FIFO_TX_OVERRUN | FIFO_RX_UNDERRUN)))
        el3_lower(dev, INT_ADAPTER_FAILURE);
}

static uint16_t
el3_status(const el3_t *dev)
{
    uint16_t ret = (uint16_t) ((dev->window << 13) | (dev->int_status & dev->read_zero_mask & INT_SOURCES));

    if (dev->latch)
        ret |= INT_LATCH;
    return ret;
}

/* ---- statistics ------------------------------------------------------------- */

/* Update Statistics stands while any counter is past half way; the two
   16-bit counters wait for their top three bits. */
static void
el3_stats_indicate(el3_t *dev)
{
    if ((dev->carrier_lost >= 0x08) || (dev->sqe_errors >= 0x08) || (dev->multiple_coll >= 0x20) ||
        (dev->single_coll >= 0x20) || (dev->late_coll >= 0x80) || (dev->rx_overruns >= 0x80) ||
        (dev->frames_xmitted_ok >= 0x80) || (dev->frames_rcvd_ok >= 0x80) || (dev->frames_deferred >= 0x80) ||
        ((dev->bytes_rcvd_ok & 0xe000) == 0xe000) || ((dev->bytes_xmitted_ok & 0xe000) == 0xe000))
        el3_raise(dev, INT_UPDATE_STATS);
    else
        el3_lower(dev, INT_UPDATE_STATS);
}

/* "The adapter latches statistics update requests while the statistics
   are disabled" (6-23), so one frame's update in each direction waits for
   Statistics Enable rather than being lost. */
static void
el3_stat_count(el3_t *dev, uint8_t *frames, uint16_t *bytes, uint16_t n, uint16_t *pend)
{
    if (!dev->stats_enabled) {
        if (*pend == 0)
            *pend = (uint16_t) (n + 1);
        return;
    }
    (*frames)++;
    *bytes = (uint16_t) (*bytes + n);
    el3_stats_indicate(dev);
}

static void
el3_stats_enable(el3_t *dev)
{
    uint16_t rx = dev->stat_pend_rx;
    uint16_t tx = dev->stat_pend_tx;

    dev->stats_enabled = 1;
    dev->network_diagnostic |= DIAG_STATS_ENABLED;
    dev->stat_pend_rx = 0;
    dev->stat_pend_tx = 0;
    if (rx)
        el3_stat_count(dev, &dev->frames_rcvd_ok, &dev->bytes_rcvd_ok, (uint16_t) (rx - 1), &dev->stat_pend_rx);
    if (tx)
        el3_stat_count(dev, &dev->frames_xmitted_ok, &dev->bytes_xmitted_ok, (uint16_t) (tx - 1), &dev->stat_pend_tx);
}

static uint8_t
el3_stat8_read(el3_t *dev, uint8_t *counter)
{
    uint8_t ret = *counter;

    *counter = 0;
    el3_stats_indicate(dev);
    return ret;
}

/* A 16-bit statistic read as two bytes: the low byte read takes the whole
   counter, holding the high byte for the read that follows. */
static uint8_t
el3_stat16_read(el3_t *dev, uint16_t *counter, uint8_t high)
{
    uint8_t ret;

    if (high)
        return dev->stat_latch_hi;
    ret                = (uint8_t) (*counter & 0xff);
    dev->stat_latch_hi = (uint8_t) (*counter >> 8);
    *counter           = 0;
    el3_stats_indicate(dev);
    return ret;
}

/* A write adds to the counter, and only while statistics are disabled
   (6-23, 6-24). Whether a narrow counter wraps or sticks at its top is not
   in the book, and no driver writes the statistics; they stick, as the
   model first had them, unverified. */
static void
el3_stat_add(el3_t *dev, uint8_t *counter, uint8_t n, uint8_t max)
{
    unsigned v = *counter + n;

    if (dev->stats_enabled)
        return;
    *counter = (uint8_t) ((v > max) ? max : v);
    el3_stats_indicate(dev);
}

static void
el3_stat16_add(el3_t *dev, uint16_t *counter, uint16_t n)
{
    if (dev->stats_enabled)
        return;
    *counter = (uint16_t) (*counter + n);
    el3_stats_indicate(dev);
}

/* ---- CRC -------------------------------------------------------------------- */

/* 86Box frames carry no FCS; this is the one the wire would have. */
static uint32_t
el3_crc32(const uint8_t *data, uint16_t len)
{
    uint32_t crc = 0xffffffff;

    for (uint16_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t b = 0; b < 8; b++)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
    }
    return ~crc;
}

/* ---- receive ------------------------------------------------------------- */

static el3_rx_frame_t *
el3_rx_top(el3_t *dev)
{
    if (dev->rx_count == 0)
        return NULL;
    return &dev->rx_queue[dev->rx_head];
}

static void
el3_rx_indicate(el3_t *dev)
{
    /* RX Complete masks RX Early, and every frame here arrives whole. */
    if (dev->rx_count > 0)
        el3_raise(dev, INT_RX_COMPLETE);
    else
        el3_lower(dev, INT_RX_COMPLETE);
}

static void
el3_rx_discard(el3_t *dev)
{
    el3_rx_frame_t *f = el3_rx_top(dev);

    if (f == NULL)
        return;
    dev->rx_used -= (f->len + 3U) & ~3U;
    dev->rx_head = (uint8_t) ((dev->rx_head + 1) % RX_QUEUE);
    dev->rx_count--;
    dev->fifo_diag &= (uint16_t) ~FIFO_RX_OVERRUN;
    el3_rx_indicate(dev);
}

static void
el3_rx_flush(el3_t *dev)
{
    dev->rx_head  = 0;
    dev->rx_count = 0;
    dev->rx_used  = 0;
    dev->fifo_diag &= (uint16_t) ~FIFO_RX_OVERRUN;
    el3_lower(dev, INT_RX_COMPLETE | INT_RX_EARLY);
}

static int
el3_rx_accept(const el3_t *dev, const uint8_t *dst)
{
    if (dev->rx_filter & RXF_ALL)
        return 1;
    if ((dst[0] & dst[1] & dst[2] & dst[3] & dst[4] & dst[5]) == 0xff)
        return (dev->rx_filter & (RXF_BROADCAST | RXF_MULTICAST)) != 0;
    if (dst[0] & 0x01)
        return (dev->rx_filter & RXF_MULTICAST) != 0;
    if (dev->rx_filter & RXF_INDIVIDUAL)
        return memcmp(dst, dev->station_addr, 6) == 0;
    return 0;
}

/* A frame into the RX FIFO. mac is zero for FIFO loopback, which bypasses
   the address filter, padding and CRC handling. Returns zero only when the
   FIFO has no room, so the network offers the frame again later; a frame
   the filter rejects is taken and dropped. */
static int
el3_rx_frame(el3_t *dev, const uint8_t *buf, int io_len, int mac)
{
    el3_rx_frame_t *f;
    uint16_t        len = (uint16_t) io_len;
    uint32_t        crc;

    if (!dev->rx_enabled || dev->powered_down || (io_len < (mac ? 14 : 1)))
        return 1;
    if (mac && !el3_rx_accept(dev, buf))
        return 1;

    if (len > NET_MAX_FRAME)
        len = NET_MAX_FRAME;
    /* The host stack does not pad; every sender on a wire does. */
    if (mac && (len < 60))
        len = 60;

    /* Room for the frame as stored: its CRC too while CRC stripping is off. */
    if ((dev->rx_count >= RX_QUEUE) ||
        (dev->rx_used + ((len + ((mac && (dev->media_status & MEDIA_CRC_STRIP_DIS)) ? 4U : 0U) + 3U) & ~3U) > dev->rx_size)) {
        dev->fifo_diag |= FIFO_RX_OVERRUN;
        return 0;
    }

    f = &dev->rx_queue[(dev->rx_head + dev->rx_count) % RX_QUEUE];
    memcpy(f->data, buf, (io_len < len) ? io_len : len);
    if (io_len < len)
        memset(f->data + io_len, 0, len - io_len);
    f->len   = len;
    f->pos   = 0;
    f->error = 0;
    if (mac && (len > 1514))
        f->error = RXS_ERROR | RXS_OVERSIZE;
    if (mac && (dev->media_status & MEDIA_CRC_STRIP_DIS)) {
        crc              = el3_crc32(f->data, len);
        f->data[len]     = (uint8_t) crc;
        f->data[len + 1] = (uint8_t) (crc >> 8);
        f->data[len + 2] = (uint8_t) (crc >> 16);
        f->data[len + 3] = (uint8_t) (crc >> 24);
        f->len += 4;
    }
    dev->rx_used += (f->len + 3U) & ~3U;
    dev->rx_count++;

    if (mac && !f->error)
        el3_stat_count(dev, &dev->frames_rcvd_ok, &dev->bytes_rcvd_ok, f->len, &dev->stat_pend_rx);

    el3_log("3C509B: received %u bytes, %u queued\n", f->len, dev->rx_count);
    el3_rx_indicate(dev);
    return 1;
}

static int
el3_rx(void *priv, uint8_t *buf, int io_len)
{
    return el3_rx_frame((el3_t *) priv, buf, io_len, 1);
}

/* Reading into the padding to the dword boundary is allowed; RX Bytes goes
   negative through it. Reading past the padding, or an empty FIFO, is an
   RX underrun. */
static uint8_t
el3_rx_data_read(el3_t *dev)
{
    el3_rx_frame_t *f = el3_rx_top(dev);

    if (f == NULL) {
        el3_adapter_failure(dev, FIFO_RX_UNDERRUN);
        return 0;
    }
    if (f->pos < f->len)
        return f->data[f->pos++];
    if (f->pos < ((f->len + 3U) & ~3U)) {
        f->pos++;
        return 0;
    }
    el3_adapter_failure(dev, FIFO_RX_UNDERRUN);
    return 0;
}

static uint16_t
el3_rx_status(const el3_t *dev)
{
    const el3_rx_frame_t *f;

    if (dev->rx_count == 0)
        return RXS_INCOMPLETE;
    f = &dev->rx_queue[dev->rx_head];
    return (uint16_t) (((f->len - f->pos) & RXS_BYTES) | f->error);
}

/* ---- transmit -------------------------------------------------------------- */

/* The stack "can hold exactly 31 entries". The status that fills it is
   flagged TX Status Overflow and the transmitter is disabled, so "No
   packets are dropped or confirmations lost" (6-19). */
static void
el3_tx_status_push(el3_t *dev, uint8_t status)
{
    if (dev->tx_status_count >= TX_STATUS_MAX)
        return;
    dev->tx_status[dev->tx_status_count++] = status;
    if (dev->tx_status_count == TX_STATUS_MAX) {
        dev->tx_status[TX_STATUS_MAX - 1] |= TXS_OVERFLOW;
        dev->tx_status_full = dev->tx_enabled;
        dev->tx_enabled = 0;
        dev->network_diagnostic &= (uint16_t) ~DIAG_TX_ENABLED;
    }
    el3_raise(dev, INT_TX_COMPLETE);
}

static void el3_tx_drain(el3_t *dev);

/* Writing TX Status pops it. Popping a full stack "clears this condition;
   no other action is required" (6-19): the transmitter carries on. */
static void
el3_tx_status_pop(el3_t *dev)
{
    if (dev->tx_status_count == 0)
        return;
    memmove(dev->tx_status, dev->tx_status + 1, dev->tx_status_count - 1);
    dev->tx_status_count--;
    if (dev->tx_status_count == 0)
        el3_lower(dev, INT_TX_COMPLETE);
    if (dev->tx_status_full) {
        dev->tx_status_full = 0;
        dev->tx_enabled     = 1;
        dev->network_diagnostic |= DIAG_TX_ENABLED;
        el3_tx_drain(dev);
    }
}

/* The space the FIFO has left: each frame costs its data padded to a
   dword. "The transmit preamble for the current packet is read as soon as
   it is written by the host. Therefore it will not cause a decrease in the
   TX Free value" (10-7). */
static uint16_t
el3_tx_free(const el3_t *dev)
{
    uint32_t used = dev->tx_pend_fifo;

    if (dev->tx_pre_got != 0)
        used += (dev->tx_count + 3U) & ~3U;
    return (uint16_t) ((used > dev->tx_size) ? 0 : (dev->tx_size - used));
}

static void
el3_tx_avail_check(el3_t *dev)
{
    if ((dev->tx_avail_thresh <= THRESH_MAX) && (el3_tx_free(dev) > dev->tx_avail_thresh))
        el3_raise(dev, INT_TX_AVAILABLE);
}

static void
el3_tx_frame_reset(el3_t *dev)
{
    dev->tx_pre_got  = 0;
    dev->tx_got      = 0;
    dev->tx_count    = 0;
    dev->tx_length   = 0;
    dev->tx_flags    = 0;
    dev->tx_pad_left = 0;
}

/* A frame leaves the FIFO: onto the wire, or back into the receiver under
   a loopback mode. Status is posted only when the preamble asked for it. */
static void
el3_tx_emit(el3_t *dev, const uint8_t *data, uint16_t len, uint16_t flags)
{
    uint8_t *frame = dev->tx_out;

    memcpy(frame, data, len);

    if (dev->network_diagnostic & DIAG_FIFO_LOOPBACK) {
        el3_rx_frame(dev, frame, len, 0);
    } else {
        /* The driver supplied the FCS; 86Box's wire carries none. */
        if ((flags & TXP_CRC_DISABLE) && (len >= 4))
            len -= 4;
        while (len < 60)
            frame[len++] = 0;
        /* External loopback goes out of the connector and back in,
           "allowing simultaneous transmit and receive"; ENDEC and
           controller loopback turn it round inside the chip (6-28). */
        if (dev->network_diagnostic & DIAG_EXT_LOOPBACK) {
            network_tx(dev->card, frame, len);
            el3_rx_frame(dev, frame, len, 1);
        } else if (dev->network_diagnostic & DIAG_LOOPBACK)
            el3_rx_frame(dev, frame, len, 1);
        else
            network_tx(dev->card, frame, len);
        el3_stat_count(dev, &dev->frames_xmitted_ok, &dev->bytes_xmitted_ok, len, &dev->stat_pend_tx);
    }

    if (flags & TXP_INTERRUPT)
        el3_tx_status_push(dev, TXS_COMPLETE | TXS_INT_REQUESTED);
}

/* Frames completed while the transmitter was disabled are neither sent nor
   discarded; TX Enable sends them. */
static void
el3_tx_drain(el3_t *dev)
{
    uint32_t pos = 0;

    while (dev->tx_enabled && (pos < dev->tx_pend_len)) {
        const uint8_t *r       = dev->tx_pend + pos;
        uint16_t       kept    = (uint16_t) (r[0] | (r[1] << 8));
        uint16_t       written = (uint16_t) (r[2] | (r[3] << 8));
        uint16_t       flags   = (uint16_t) (r[4] | (r[5] << 8));

        el3_tx_emit(dev, r + 6, kept, flags);
        dev->tx_pend_fifo -= (written + 3U) & ~3U;
        pos += 6 + kept;
    }
    if (pos > 0) {
        memmove(dev->tx_pend, dev->tx_pend + pos, dev->tx_pend_len - pos);
        dev->tx_pend_len -= pos;
    }
    el3_tx_avail_check(dev);
}

static void
el3_tx_send(el3_t *dev)
{
    if (dev->tx_enabled && (dev->tx_pend_len == 0))
        el3_tx_emit(dev, dev->tx_frame, dev->tx_got, dev->tx_flags);
    else {
        uint8_t *r = dev->tx_pend + dev->tx_pend_len;

        r[0] = (uint8_t) dev->tx_got;
        r[1] = (uint8_t) (dev->tx_got >> 8);
        r[2] = (uint8_t) dev->tx_count;
        r[3] = (uint8_t) (dev->tx_count >> 8);
        r[4] = (uint8_t) dev->tx_flags;
        r[5] = (uint8_t) (dev->tx_flags >> 8);
        memcpy(r + 6, dev->tx_frame, dev->tx_got);
        dev->tx_pend_len += 6 + dev->tx_got;
        dev->tx_pend_fifo += (dev->tx_count + 3U) & ~3U;
    }

    el3_tx_frame_reset(dev);
    el3_tx_avail_check(dev);
}

/* One byte into the TX FIFO. Each frame opens with the two word preamble,
   and its data is padded to a dword; the pad is swallowed. */
static void
el3_tx_data_write(el3_t *dev, uint8_t val)
{
    if (dev->tx_pad_left) {
        dev->tx_pad_left--;
        return;
    }
    if (dev->tx_pre_got < 4) {
        dev->tx_pre[dev->tx_pre_got++] = val;
        if (dev->tx_pre_got == 4) {
            uint16_t pre   = (uint16_t) (dev->tx_pre[0] | (dev->tx_pre[1] << 8));
            dev->tx_length = pre & TXP_LENGTH;
            dev->tx_flags  = pre & (TXP_INTERRUPT | TXP_CRC_DISABLE);
            if (dev->tx_length == 0)
                el3_tx_frame_reset(dev);
        }
        return;
    }
    if (dev->tx_pend_fifo + dev->tx_count >= dev->tx_size) {
        el3_adapter_failure(dev, FIFO_TX_OVERRUN);
        dev->tx_enabled     = 0;
        dev->tx_status_full = 0;
        dev->network_diagnostic &= (uint16_t) ~DIAG_TX_ENABLED;
        return;
    }
    if (dev->tx_got < TX_FRAME_MAX)
        dev->tx_frame[dev->tx_got++] = val;
    dev->tx_count++;
    if (dev->tx_count == dev->tx_length) {
        uint8_t pad = (uint8_t) ((4 - (dev->tx_length & 3)) & 3);

        el3_tx_send(dev);
        dev->tx_pad_left = pad;
    }
}

static void
el3_tx_flush(el3_t *dev)
{
    el3_tx_frame_reset(dev);
    dev->tx_pend_len  = 0;
    dev->tx_pend_fifo = 0;
    el3_lower(dev, INT_TX_AVAILABLE);
}

/* ---- reset ---------------------------------------------------------------- */

/* The masks name what is kept out of the reset: bit 2 the network side,
   bit 3 the FIFO. */
static void
el3_rx_reset(el3_t *dev, uint8_t mask)
{
    if (!(mask & 0x04)) {
        dev->rx_enabled = 0;
        dev->rx_filter  = 0;
        dev->network_diagnostic &= (uint16_t) ~DIAG_RX_ENABLED;
    }
    if (!(mask & 0x08)) {
        el3_rx_flush(dev);
        dev->rx_filter       = 0;
        dev->rx_early_thresh = THRESH_OFF;
        dev->fifo_diag &= (uint16_t) ~(FIFO_RX_UNDERRUN | 0x0030); /* and RX BIST's result */
        dev->bist_ctl &= (uint8_t) ~0xc0;
    }
    el3_adapter_failure_check(dev);
}

static void
el3_tx_reset(el3_t *dev, uint8_t mask)
{
    if (!(mask & 0x04)) {
        dev->tx_enabled = 0;
        dev->network_diagnostic &= (uint16_t) ~(DIAG_TX_ENABLED | DIAG_TX_RESET_REQD);
        dev->tx_status_count = 0;
        dev->tx_status_full  = 0;
        el3_lower(dev, INT_TX_COMPLETE);
    }
    if (!(mask & 0x08)) {
        el3_tx_flush(dev);
        dev->tx_start_thresh = THRESH_OFF;
        dev->tx_avail_thresh = THRESH_OFF;
        dev->fifo_diag &= (uint16_t) ~(FIFO_TX_OVERRUN | 0x0003); /* and TX BIST's result */
        dev->bist_ctl &= (uint8_t) ~0x0c;
    }
    el3_adapter_failure_check(dev);
}

static void el3_deactivate(el3_t *dev);
static void el3_pnp_update(el3_t *dev);
static void el3_pnp_load_rom(el3_t *dev);
static void el3_pnp_load_power_up(el3_t *dev);
static void el3_pnp_mirror_active(el3_t *dev);
static void el3_pnp_mirror_config(el3_t *dev);

/* Global Reset. Bit 4 is the auto-initialize state machine: resetting it
   rereads the EEPROM and returns the card to ID_WAIT, inactive, so a driver
   that reset it has to find it again with the ID sequence. Bit 5 is the
   host interface. */
static void
el3_global_reset(el3_t *dev, uint8_t mask)
{
    el3_rx_reset(dev, mask);
    el3_tx_reset(dev, mask);

    if (!(mask & 0x04)) {
        dev->media_status       = 0;
        dev->network_diagnostic = DIAG_ASIC_REV_B;
        dev->rx_testen          = 0;
        dev->stats_enabled      = 0;
        dev->stat_pend_rx       = 0;
        dev->stat_pend_tx       = 0;
        dev->coax_running       = 0;
        memset(dev->station_addr, 0, sizeof(dev->station_addr));
    }
    if (!(mask & 0x20)) {
        dev->int_status     = 0;
        dev->int_mask       = 0;
        dev->read_zero_mask = 0;
        dev->latch          = 0;
        dev->powered_down   = 0; /* power-up is "the default state at power-on/reset" */
        dev->window         = 0;
        dev->cmd_low        = 0;
        dev->rom_control    = 0;
        /* The page bits are a reset value too, so the window they place has to
           follow them back to page 0. */
        el3_prom_show(dev);
    }
    if (!(mask & 0x10)) {
        dev->eeprom_command       = 0;
        dev->eeprom_data          = 0;
        dev->eeprom_write_enabled = 0;
        dev->config_control       = (dev->mca ? CC_ENABLE : 0);
        el3_eeprom_load(dev);
        el3_deactivate(dev);
        /* The 3C529 takes its I/O base, transceiver, boot PROM window and
           IRQ from the POS registers instead of the EEPROM (10-1). */
        if (dev->mca)
            el3_mca_pos_apply(dev);
        else {
            /* An ISA card takes the boot PROM's window from the Address
               Configuration register the EEPROM has just loaded into it
               (7-16): the part is fitted or not, and sits where software
               put it. */
            el3_isa_prom_update(dev);
        }
        /* "Plug and Play configuration is also placed in a reset state"
           (6-3): the Plug and Play registers -- the same registers as
           Address and Resource Configuration (Table 7-2) -- hold what the
           EEPROM just loaded into those, the card inactive. That is the
           Plug and Play Reset command's reset, which keeps the CSN (Plug
           and Play ISA 1.0a, 4.4.2), not RESETDRV's, which clears it: the
           book names the configuration, and drivers rely on the CSN
           surviving. Solaris 2.6's real-mode elx.bef sends the ID Global
           Reset, then wakes the card by the CSN its configuration
           assistant gave it to set the card's resources. */
        if (dev->pnp_card != NULL) {
            el3_pnp_load_rom(dev);
            el3_pnp_load_power_up(dev);
            isapnp_reset_card(dev->pnp_card);
            el3_pnp_update(dev);
        }
        dev->ids_state = IDS_WAIT;
        dev->id_next   = 0xff;
        dev->id_count  = 0;
        dev->tag       = 0;
    }
    el3_partition(dev);
    /* "A Host Reset ... clears the interrupt bits but does not clear the
       interrupt source" (6-13): what the rest of the card still holds sets
       them again, to reappear once the masks let it. */
    if (!(mask & 0x20)) {
        if (dev->rx_count > 0)
            dev->int_status |= INT_RX_COMPLETE;
        if (dev->tx_status_count > 0)
            dev->int_status |= INT_TX_COMPLETE;
        if (dev->fifo_diag & (FIFO_TX_OVERRUN | FIFO_RX_UNDERRUN))
            dev->int_status |= INT_ADAPTER_FAILURE;
        el3_stats_indicate(dev);
    }
    el3_set_irq(dev, el3_irq_of(dev->resource_config));
    el3_update_irq(dev);
}

/* ---- the EEPROM commands -------------------------------------------------- */

static int
el3_eeprom_busy(const el3_t *dev)
{
    return el3_now() < dev->eeprom_busy_until;
}

/* Writes can only clear bits, erases set them. Each command keeps EEPROM
   Busy set for its execution time (7-22): 162 us to read, 60 us to enable
   or disable writes, 11 ms to write or erase; while it is set, writes to
   the command register are disabled (7-21). The hardware "automatically
   executes the Erase/Write Disable command" after every erase and write. */
static void
el3_eeprom_command(el3_t *dev, uint8_t val)
{
    uint8_t  address = val & 0x3f;
    uint8_t  changed = 0;
    uint32_t us;

    if (el3_eeprom_busy(dev))
        return;

    dev->eeprom_command = val;
    switch (val >> 6) {
        case 0:
            switch ((address >> 4) & 3) {
                case 0: /* Erase/Write Disable */
                    dev->eeprom_write_enabled = 0;
                    us                        = 60;
                    break;
                case 1: /* Write All */
                    if (dev->eeprom_write_enabled) {
                        for (uint8_t i = 0; i < 64; i++)
                            dev->eeprom[i] &= dev->eeprom_data;
                        changed = 1;
                    }
                    dev->eeprom_write_enabled = 0;
                    us                        = 11000;
                    break;
                case 2: /* Erase All */
                    if (dev->eeprom_write_enabled) {
                        memset(dev->eeprom, 0xff, sizeof(dev->eeprom));
                        changed = 1;
                    }
                    dev->eeprom_write_enabled = 0;
                    us                        = 11000;
                    break;
                default: /* Erase/Write Enable */
                    dev->eeprom_write_enabled = 1;
                    us                        = 60;
                    break;
            }
            break;
        case 1: /* Write */
            if (dev->eeprom_write_enabled) {
                dev->eeprom[address] &= dev->eeprom_data;
                changed = 1;
            }
            dev->eeprom_write_enabled = 0;
            us                        = 11000;
            break;
        case 2: /* Read */
            dev->eeprom_data = dev->eeprom[address];
            us               = 162;
            break;
        default: /* Erase */
            if (dev->eeprom_write_enabled) {
                dev->eeprom[address] = 0xffff;
                changed = 1;
            }
            dev->eeprom_write_enabled = 0;
            us                        = 11000;
            break;
    }
    dev->eeprom_busy_until = el3_now() + (((uint64_t) us * TIMER_USEC) >> 32);
    if (changed)
        el3_eeprom_save(dev);
}

/* ---- commands --------------------------------------------------------------- */

static void
el3_command(el3_t *dev, uint16_t val)
{
    uint8_t  cmd   = (uint8_t) (val >> 11);
    uint16_t param = val & 0x07ff;

    /* In Power Down Full "the only legal access to the chip is the Power
       Up command" (6-11). */
    if (dev->powered_down && (cmd != CMD_POWER_UP))
        return;

    /* Commands act in every window. The book lists only Select Register
       Window as valid in Window 0, but ELNK3.VXD issues TX Reset, RX Reset
       and Acknowledge Interrupt there and depends on them. */
    switch (cmd) {
        case CMD_GLOBAL_RESET:
            el3_global_reset(dev, (uint8_t) (param & 0x3f));
            break;
        case CMD_SELECT_WINDOW:
            dev->window = param & 7;
            el3_update_irq(dev);
            break;
        case CMD_START_COAX:
            dev->coax_running = 1;
            break;
        case CMD_RX_DISABLE:
            dev->rx_enabled = 0;
            dev->network_diagnostic &= (uint16_t) ~DIAG_RX_ENABLED;
            break;
        case CMD_RX_ENABLE:
            dev->rx_enabled = 1;
            dev->network_diagnostic |= DIAG_RX_ENABLED;
            break;
        case CMD_RX_RESET:
            el3_rx_reset(dev, (uint8_t) (param & 0x0f));
            break;
        case CMD_RX_DISCARD:
            el3_rx_discard(dev);
            break;
        case CMD_TX_ENABLE:
            dev->tx_enabled = 1;
            dev->network_diagnostic |= DIAG_TX_ENABLED;
            el3_tx_drain(dev);
            break;
        case CMD_TX_DISABLE:
            dev->tx_enabled     = 0;
            dev->tx_status_full = 0;
            dev->network_diagnostic &= (uint16_t) ~DIAG_TX_ENABLED;
            break;
        case CMD_TX_RESET:
            el3_tx_reset(dev, (uint8_t) (param & 0x0f));
            break;
        case CMD_REQUEST_INTERRUPT:
            el3_raise(dev, INT_REQUESTED);
            break;
        case CMD_ACK_INTERRUPT:
            if (param & INT_LATCH)
                dev->latch = 0;
            /* Acknowledging TX Available also disables its threshold. */
            if ((param & INT_TX_AVAILABLE) && (dev->int_status & INT_TX_AVAILABLE))
                dev->tx_avail_thresh = THRESH_OFF;
            dev->int_status &= (uint16_t) ~(param & (INT_TX_AVAILABLE | INT_RX_EARLY | INT_REQUESTED));
            el3_update_irq(dev);
            break;
        case CMD_SET_INTERRUPT_MASK:
            dev->int_mask = param & INT_SOURCES;
            el3_update_irq(dev);
            break;
        case CMD_SET_READ_ZERO_MASK:
            dev->read_zero_mask = param & INT_SOURCES;
            el3_update_irq(dev);
            break;
        case CMD_SET_RX_FILTER:
            dev->rx_filter = param & 0x0f;
            break;
        case CMD_SET_RX_EARLY_THRESH:
            dev->rx_early_thresh = param & THRESH_MASK;
            break;
        case CMD_SET_TX_AVAIL_THRESH:
            dev->tx_avail_thresh = param & THRESH_MASK;
            el3_tx_avail_check(dev);
            break;
        case CMD_SET_TX_START_THRESH:
            dev->tx_start_thresh = param & THRESH_MASK;
            break;
        case CMD_STATISTICS_ENABLE:
            el3_stats_enable(dev);
            break;
        case CMD_STATISTICS_DISABLE:
            dev->stats_enabled = 0;
            dev->network_diagnostic &= (uint16_t) ~DIAG_STATS_ENABLED;
            break;
        case CMD_STOP_COAX:
            dev->coax_running = 0;
            break;
        case CMD_POWER_UP:
            dev->powered_down = 0;
            break;
        case CMD_POWER_DOWN_FULL:
            /* It stops the DC-DC converter as Stop Coaxial Transceiver
               would; the rest of the chip keeps its state (6-11). */
            dev->powered_down = 1;
            dev->coax_running = 0;
            break;
        case CMD_SET_TX_RECLAIM: /* Micro Channel only */
        case CMD_POWER_AUTO:     /* wakes by itself for a packet, so no different here */
            break;
        default:
            el3_log("3C509B: reserved command %02x\n", cmd);
            break;
    }
}

/* ---- the register file ----------------------------------------------------- */

static uint16_t
el3_media_status(const el3_t *dev)
{
    uint16_t ret  = (uint16_t) ((dev->media_status & MEDIA_WRITABLE) | MEDIA_RESERVED_ONE);
    uint16_t xcvr = dev->address_config & AC_XCVR;

    if (xcvr == 0x0000)
        ret |= MEDIA_TP_ENABLED;
    else if ((xcvr == 0xc000) && dev->coax_running)
        ret |= MEDIA_COAX_ENABLED;
    /* Link beat from 86Box's link state, and forced on while it is not
       being checked. */
    if (dev->link_up || !(dev->media_status & MEDIA_LINK_BEAT_ENABLE))
        ret |= MEDIA_LINK_BEAT_DETECT;
    return ret;
}

/* The POR jumper bits in the high byte of Configuration Control: an ISA
   bus interface, normal mode, internal VCO, and the connectors fitted. */
static uint8_t
el3_config_control_hi(const el3_t *dev)
{
    uint8_t ret = (uint8_t) (0x0c | 0x01 | el3_variant(dev)->connectors);

    /* Bit 14 reads as "ISA bus interface" and bit 15 is set with it on the
       ISA and EISA cards; both are clear on the MCA adapter (7-16). */
    if (!dev->mca)
        ret |= 0x80 | 0x40;
    return ret;
}

static uint8_t
el3_reg_read(el3_t *dev, uint8_t off)
{
    uint16_t w;

    if (off >= REG_COMMAND)
        return (uint8_t) (el3_status(dev) >> ((off & 1) * 8));

    switch (dev->window) {
        case 0:
            switch (off) {
                case W0_MANUFACTURER_ID:
                    return 0x50;
                case W0_MANUFACTURER_ID + 1:
                    return 0x6d;
                case W0_PRODUCT_ID:
                case W0_PRODUCT_ID + 1:
                    return (uint8_t) (dev->product_id >> ((off & 1) * 8));
                case W0_CONFIG_CONTROL:
                    /* On the MCA adapter the Enable Adapter bit is always
                       a one and writing to it has no effect (10-1). */
                    return (uint8_t) (dev->mca ? CC_ENABLE : (dev->config_control & CC_ENABLE));
                case W0_CONFIG_CONTROL + 1:
                    return el3_config_control_hi(dev);
                case W0_ADDRESS_CONFIG:
                case W0_ADDRESS_CONFIG + 1:
                    return (uint8_t) (dev->address_config >> ((off & 1) * 8));
                case W0_RESOURCE_CONFIG:
                case W0_RESOURCE_CONFIG + 1:
                    return (uint8_t) (dev->resource_config >> ((off & 1) * 8));
                case W0_EEPROM_COMMAND:
                    return (uint8_t) dev->eeprom_command;
                case W0_EEPROM_COMMAND + 1:
                    /* EEPROM Busy (15), Test Mode (14, never set here) and
                       TAG (10:8) (7-21). */
                    return (uint8_t) ((el3_eeprom_busy(dev) ? 0x80 : 0x00) | dev->tag);
                case W0_EEPROM_DATA:
                case W0_EEPROM_DATA + 1:
                    return (uint8_t) (dev->eeprom_data >> ((off & 1) * 8));
                default:
                    break;
            }
            break;

        case 1:
            switch (off) {
                case W1_DATA:
                case W1_DATA + 1:
                case W1_DATA + 2:
                case W1_DATA + 3:
                    return el3_rx_data_read(dev);
                case W1_RX_STATUS:
                case W1_RX_STATUS + 1:
                    return (uint8_t) (el3_rx_status(dev) >> ((off & 1) * 8));
                case W1_TIMER:
                    return el3_timer_read(dev);
                case W1_TX_STATUS:
                    return dev->tx_status_count ? dev->tx_status[0] : 0;
                case W1_TX_FREE:
                case W1_TX_FREE + 1:
                    /* Truncated to a dword multiple here, exact in Window 3. */
                    return (uint8_t) ((el3_tx_free(dev) & ~3U) >> ((off & 1) * 8));
                default:
                    break;
            }
            break;

        case 2:
            if (off < 6)
                return dev->station_addr[off];
            break;

        case 3:
            switch (off) {
                case W3_INTERNAL_CONFIG:
                case W3_INTERNAL_CONFIG + 1:
                case W3_INTERNAL_CONFIG + 2:
                case W3_INTERNAL_CONFIG + 3:
                    return (uint8_t) (dev->internal_config >> ((off & 3) * 8));
                case W3_ROM_CONTROL:
                    return dev->mca ? 0x00 : dev->rom_control; /* 3C509B only (6-22) */
                case W3_RX_FREE:
                case W3_RX_FREE + 1:
                    w = (uint16_t) ((dev->rx_used >= dev->rx_size) ? 0 : (dev->rx_size - dev->rx_used));
                    return (uint8_t) (w >> ((off & 1) * 8));
                case W3_TX_FREE:
                case W3_TX_FREE + 1:
                    return (uint8_t) (el3_tx_free(dev) >> ((off & 1) * 8));
                default:
                    break;
            }
            break;

        case 4:
            switch (off) {
                case W4_FIFO_DIAGNOSTIC:
                case W4_FIFO_DIAGNOSTIC + 1:
                    return (uint8_t) (dev->fifo_diag >> ((off & 1) * 8));
                case W4_NETWORK_DIAGNOSTIC:
                case W4_NETWORK_DIAGNOSTIC + 1:
                    return (uint8_t) (dev->network_diagnostic >> ((off & 1) * 8));
                case W4_CONTROLLER_STATUS:
                    /* The controller's own status bits read idle; RX TESTEN
                       (bit 0) is the one writable bit (6-32). */
                    return dev->rx_testen;
                case W4_CONTROLLER_STATUS + 1:
                    return 0;
                case W4_MEDIA_STATUS:
                case W4_MEDIA_STATUS + 1:
                    return (uint8_t) (el3_media_status(dev) >> ((off & 1) * 8));
                default:
                    break;
            }
            break;

        case 5:
            switch (off) {
                case W5_TX_START_THRESH:
                case W5_TX_START_THRESH + 1:
                    return (uint8_t) (dev->tx_start_thresh >> ((off & 1) * 8));
                case W5_TX_AVAIL_THRESH:
                case W5_TX_AVAIL_THRESH + 1:
                    return (uint8_t) (dev->tx_avail_thresh >> ((off & 1) * 8));
                case W5_RX_EARLY_THRESH:
                case W5_RX_EARLY_THRESH + 1:
                    return (uint8_t) (dev->rx_early_thresh >> ((off & 1) * 8));
                case W5_RX_FILTER:
                    return (uint8_t) dev->rx_filter;
                case W5_INTERRUPT_MASK:
                case W5_INTERRUPT_MASK + 1:
                    return (uint8_t) (dev->int_mask >> ((off & 1) * 8));
                case W5_READ_ZERO_MASK:
                case W5_READ_ZERO_MASK + 1:
                    return (uint8_t) (dev->read_zero_mask >> ((off & 1) * 8));
                default:
                    break;
            }
            break;

        case 6:
            switch (off) {
                case W6_CARRIER_LOST:
                    return el3_stat8_read(dev, &dev->carrier_lost);
                case W6_SQE_ERRORS:
                    return el3_stat8_read(dev, &dev->sqe_errors);
                case W6_MULTIPLE_COLL:
                    return el3_stat8_read(dev, &dev->multiple_coll);
                case W6_SINGLE_COLL:
                    return el3_stat8_read(dev, &dev->single_coll);
                case W6_LATE_COLL:
                    return el3_stat8_read(dev, &dev->late_coll);
                case W6_RX_OVERRUNS:
                    return el3_stat8_read(dev, &dev->rx_overruns);
                case W6_FRAMES_XMITTED_OK:
                    return el3_stat8_read(dev, &dev->frames_xmitted_ok);
                case W6_FRAMES_RCVD_OK:
                    return el3_stat8_read(dev, &dev->frames_rcvd_ok);
                case W6_FRAMES_DEFERRED:
                    return el3_stat8_read(dev, &dev->frames_deferred);
                case W6_BYTES_RCVD_OK:
                case W6_BYTES_RCVD_OK + 1:
                    return el3_stat16_read(dev, &dev->bytes_rcvd_ok, off & 1);
                case W6_BYTES_XMITTED_OK:
                case W6_BYTES_XMITTED_OK + 1:
                    return el3_stat16_read(dev, &dev->bytes_xmitted_ok, off & 1);
                default:
                    break;
            }
            break;

        default:
            break;
    }
    return 0;
}

static void el3_activate(el3_t *dev, uint16_t base);

static void
el3_reg_write(el3_t *dev, uint8_t off, uint8_t val)
{
    /* A command runs when its high byte is written, so a word write and a
       low-then-high byte pair are the same command. */
    if (off == REG_COMMAND) {
        dev->cmd_low = val;
        return;
    }
    if (off == REG_COMMAND + 1) {
        el3_command(dev, (uint16_t) ((val << 8) | dev->cmd_low));
        dev->cmd_low = 0;
        return;
    }

    switch (dev->window) {
        case 0:
            switch (off) {
                case W0_CONFIG_CONTROL:
                    if (val & CC_RESET) {
                        el3_global_reset(dev, 0);
                        break;
                    }
                    dev->config_control = (dev->mca ? CC_ENABLE : (val & CC_ENABLE));
                    el3_update_irq(dev);
                    break;
                case W0_ADDRESS_CONFIG:
                    /* Read-only on the MCA adapter: it is a copy of the POS
                       bits (7-19). */
                    if (dev->mca)
                        break;
                    dev->address_config = (uint16_t) ((dev->address_config & 0xff00) | (val & 0xbf));
                    el3_pnp_mirror_config(dev); /* the same register as Plug and Play's (Table 7-2) */
                    break;
                case W0_ADDRESS_CONFIG + 1:
                    if (dev->mca)
                        break;
                    dev->address_config = (uint16_t) ((dev->address_config & 0x00ff) | (val << 8));
                    /* ROM SIZE and ROM BASE are this register's: the window
                       follows them. */
                    el3_isa_prom_update(dev);
                    el3_pnp_mirror_config(dev);
                    break;
                case W0_RESOURCE_CONFIG:
                    dev->resource_config = (uint16_t) ((dev->resource_config & 0xff00) | val);
                    break;
                case W0_RESOURCE_CONFIG + 1:
                    /* The IRQ nibble is a POS bit on the MCA adapter; the
                       rest of the register, Synchronous Ready included, is
                       written normally (7-22, 10-1). */
                    if (dev->mca)
                        val = (uint8_t) ((val & 0x0f) | ((dev->resource_config >> 8) & 0xf0));
                    dev->resource_config = (uint16_t) ((dev->resource_config & 0x00ff) | (val << 8));
                    el3_set_irq(dev, el3_irq_of(dev->resource_config));
                    el3_pnp_mirror_config(dev);
                    break;
                case W0_EEPROM_COMMAND:
                    el3_eeprom_command(dev, val);
                    break;
                case W0_EEPROM_DATA:
                    dev->eeprom_data = (uint16_t) ((dev->eeprom_data & 0xff00) | val);
                    break;
                case W0_EEPROM_DATA + 1:
                    dev->eeprom_data = (uint16_t) ((dev->eeprom_data & 0x00ff) | (val << 8));
                    break;
                default:
                    break;
            }
            break;

        case 1:
            if (off < 4)
                el3_tx_data_write(dev, val);
            else if (off == W1_TX_STATUS)
                el3_tx_status_pop(dev);
            break;

        case 2:
            if (off < 6)
                dev->station_addr[off] = val;
            break;

        case 3:
            switch (off) {
                case W3_INTERNAL_CONFIG:
                    /* RAM SPEED (5:4) and RAM SIZE (2:0) are read/write; RAM
                       WIDTH (3) is hard-wired and reads 0 (7-23, 7-24). */
                    dev->internal_config = (dev->internal_config & 0xffffffc0) | (val & 0x37);
                    el3_partition(dev);
                    break;
                case W3_INTERNAL_CONFIG + 2:
                    /* ISA ACTIVATION SELECT (19:18) and RAM PARTITION (17:16). */
                    dev->internal_config = (dev->internal_config & 0xfff0ffff) | ((uint32_t) (val & 0x0f) << 16);
                    el3_partition(dev);
                    el3_pnp_update(dev);
                    break;
                case W3_ROM_CONTROL:
                    /* "ROM Control Register (3C509B only)" (6-22). */
                    if (dev->mca)
                        break;
                    dev->rom_control = val & 0x03;
                    /* Writing the page bits moves the page the window shows. */
                    el3_prom_show(dev);
                    break;
                default:
                    break;
            }
            break;

        case 4:
            switch (off) {
                case W4_FIFO_DIAGNOSTIC:
                    /* The FIFO built-in self-test, bits 7:0. The book defines it
                       for the 3C509 and calls the bits "reserved, undefined" on
                       the 3C509B (6-31). Microsoft's WfW 3.11 ELNK3.386 runs it on
                       every card with product ID 9x50h, the B included, and waits
                       without a timeout for BIST Complete (at 1009A9h, 100A70h), so
                       the B must answer as the 3C509 does. Setting BIST (7, 3)
                       runs the test, which passes: BIST Failed (5, 1) clear and
                       BIST Complete (4, 0) set. Setting BFC (6, 2) sets BIST
                       Failed, which then stays set until the next test. */
                    {
                        const uint8_t rise = (uint8_t) (val & ~dev->bist_ctl);

                        if (rise & 0x08)
                            dev->fifo_diag = (uint16_t) ((dev->fifo_diag & ~0x0003) | 0x0001);
                        if (rise & 0x80)
                            dev->fifo_diag = (uint16_t) ((dev->fifo_diag & ~0x0030) | 0x0010);
                        if (val & 0x04)
                            dev->fifo_diag |= 0x0002;
                        if (val & 0x40)
                            dev->fifo_diag |= 0x0020;
                        dev->bist_ctl = val & 0xcc;
                    }
                    break;
                case W4_NETWORK_DIAGNOSTIC:
                    /* Testing the low-voltage detector resets the ASIC. */
                    if (val & 0x01)
                        el3_global_reset(dev, 0);
                    break;
                case W4_NETWORK_DIAGNOSTIC + 1:
                    dev->network_diagnostic = (uint16_t) ((dev->network_diagnostic & 0x0fff) | ((val & 0xf0) << 8));
                    break;
                case W4_CONTROLLER_STATUS:
                    dev->rx_testen = val & 0x01;
                    break;
                case W4_MEDIA_STATUS:
                    dev->media_status = (uint16_t) ((dev->media_status & ~MEDIA_WRITABLE) | (val & MEDIA_WRITABLE));
                    break;
                default:
                    break;
            }
            break;

        case 6:
            switch (off) {
                case W6_CARRIER_LOST:
                    el3_stat_add(dev, &dev->carrier_lost, val, 0x0f);
                    break;
                case W6_SQE_ERRORS:
                    el3_stat_add(dev, &dev->sqe_errors, val, 0x0f);
                    break;
                case W6_MULTIPLE_COLL:
                    el3_stat_add(dev, &dev->multiple_coll, val, 0x3f);
                    break;
                case W6_SINGLE_COLL:
                    el3_stat_add(dev, &dev->single_coll, val, 0x3f);
                    break;
                case W6_LATE_COLL:
                    el3_stat_add(dev, &dev->late_coll, val, 0xff);
                    break;
                case W6_RX_OVERRUNS:
                    el3_stat_add(dev, &dev->rx_overruns, val, 0xff);
                    break;
                case W6_FRAMES_XMITTED_OK:
                    el3_stat_add(dev, &dev->frames_xmitted_ok, val, 0xff);
                    break;
                case W6_FRAMES_RCVD_OK:
                    el3_stat_add(dev, &dev->frames_rcvd_ok, val, 0xff);
                    break;
                case W6_FRAMES_DEFERRED:
                    el3_stat_add(dev, &dev->frames_deferred, val, 0xff);
                    break;
                case W6_BYTES_RCVD_OK:
                case W6_BYTES_RCVD_OK + 1:
                    el3_stat16_add(dev, &dev->bytes_rcvd_ok, (uint16_t) (val << ((off & 1) * 8)));
                    break;
                case W6_BYTES_XMITTED_OK:
                case W6_BYTES_XMITTED_OK + 1:
                    el3_stat16_add(dev, &dev->bytes_xmitted_ok, (uint16_t) (val << ((off & 1) * 8)));
                    break;
                default:
                    break;
            }
            break;

        default:
            break;
    }
}

/* ---- the card's I/O -------------------------------------------------------- */

static uint8_t
el3_read(uint16_t port, void *priv)
{
    return el3_reg_read((el3_t *) priv, (uint8_t) (port & 0x0f));
}

static void
el3_write(uint16_t port, uint8_t val, void *priv)
{
    el3_reg_write((el3_t *) priv, (uint8_t) (port & 0x0f), val);
}

static uint16_t
el3_readw(uint16_t port, void *priv)
{
    el3_t  *dev = (el3_t *) priv;
    uint8_t off = port & 0x0f;

    if (off >= REG_COMMAND)
        return el3_status(dev);
    return (uint16_t) (el3_reg_read(dev, off) | (el3_reg_read(dev, (uint8_t) (off + 1)) << 8));
}

static void
el3_writew(uint16_t port, uint16_t val, void *priv)
{
    el3_t  *dev = (el3_t *) priv;
    uint8_t off = port & 0x0f;

    if (off == REG_COMMAND) {
        el3_command(dev, val);
        return;
    }
    el3_reg_write(dev, off, (uint8_t) val);
    el3_reg_write(dev, (uint8_t) (off + 1), (uint8_t) (val >> 8));
}

static uint32_t
el3_readl(uint16_t port, void *priv)
{
    el3_t   *dev = (el3_t *) priv;
    uint8_t  off = port & 0x0f;
    uint32_t ret = 0;

    for (uint8_t i = 0; i < 4; i++)
        ret |= (uint32_t) el3_reg_read(dev, (uint8_t) (off + i)) << (i * 8);
    return ret;
}

static void
el3_writel(uint16_t port, uint32_t val, void *priv)
{
    el3_t  *dev = (el3_t *) priv;
    uint8_t off = port & 0x0f;

    for (uint8_t i = 0; i < 4; i++)
        el3_reg_write(dev, (uint8_t) (off + i), (uint8_t) (val >> (i * 8)));
}

static void
el3_deactivate(el3_t *dev)
{
    if (dev->pccard)
        return;   /* the socket's I/O window is the card's activation */
    if (!dev->active)
        return;
    io_removehandler(dev->io_base, 0x10, el3_read, el3_readw, el3_readl, el3_write, el3_writew, el3_writel, dev);
    dev->active = 0;
    el3_update_irq(dev);
    el3_pnp_mirror_active(dev);
}

static void
el3_activate(el3_t *dev, uint16_t base)
{
    if (dev->pccard)
        return;
    el3_deactivate(dev);
    dev->io_base = base;
    io_sethandler(dev->io_base, 0x10, el3_read, el3_readw, el3_readl, el3_write, el3_writew, el3_writel, dev);
    dev->active = 1;
    el3_log("3C509B: active at %03x, IRQ %i\n", dev->io_base, dev->irq);
    el3_update_irq(dev);
    el3_pnp_mirror_active(dev);
}

/* ---- the MCA POS registers --------------------------------------------------- */

/* The POS bits are the adapter's configuration on this bus: Card Enable bit 0
   turns the card on, and the I/O base, the transceiver, the boot PROM window
   and the IRQ come from the POS registers rather than the EEPROM (7-10 to
   7-12, 10-1). Window 0's Address Configuration register is a read-only
   copy of them (7-19): transceiver in bits 15:14, ROM size in 13:12,
   ROM base in 11:8, and the six bit I/O base in 5:0. */
static void
el3_mca_pos_apply(el3_t *dev)
{
    uint16_t xcvr      = (uint16_t) (dev->pos_regs[4] & 0x03);
    uint16_t rom       = (uint16_t) ((dev->pos_regs[3] & 0xfc) << 6);
    uint16_t iobase    = (uint16_t) ((dev->pos_regs[4] >> 2) & 0x3f);
    uint16_t base      = (uint16_t) (0x200 + (iobase * 0x400));
    uint8_t  irq       = (uint8_t) (dev->pos_regs[5] & 0x0f);

    dev->address_config  = (uint16_t) ((xcvr << 14) | rom | iobase);
    dev->resource_config = (uint16_t) ((dev->resource_config & 0x0fff) | (irq << 12));

    if (dev->pos_regs[2] & 0x01) {
        el3_activate(dev, base);
        el3_set_irq(dev, el3_irq_of(dev->resource_config));

        /* The POS register's ROM field names the boot PROM's window, its
           own way (el3_mca_rom_window). */
        el3_prom_place(dev, (uint8_t) (rom >> 8));
    } else {
        el3_deactivate(dev);
        el3_set_irq(dev, 0);

        /* A disabled adapter holds none of its resources. */
        el3_prom_place(dev, 0);
    }
}

static uint8_t
el3_mca_read(uint16_t port, void *priv)
{
    const el3_t *dev = (el3_t *) priv;

    return dev->pos_regs[port & 7];
}

static void
el3_mca_write(uint16_t port, uint8_t val, void *priv)
{
    el3_t *dev = (el3_t *) priv;

    if (port < 0x0102)
        return;

    dev->pos_regs[port & 7] = val;
    el3_mca_pos_apply(dev);
}

static uint8_t
el3_mca_feedb(void *priv)
{
    const el3_t *dev = (el3_t *) priv;

    return (dev->pos_regs[2] & 0x01);
}

/* ---- the ID port ------------------------------------------------------------ */

static void
el3_id_command(el3_t *dev, uint8_t val)
{
    if (val < 0x80) {
        dev->ids_state = IDS_WAIT;
    } else if (val < 0xc0) {
        dev->eeprom_data = dev->eeprom[val & 0x3f];
    } else if (val < 0xd0) {
        el3_global_reset(dev, 0);
    } else if (val < 0xd8) {
        if ((dev->tag == 0) || (val == 0xd0))
            dev->tag = val & 7;
    } else if (val < 0xe0) {
        if (dev->tag != (val & 7))
            dev->ids_state = IDS_WAIT;
    } else {
        /* Activate: E0h-FEh names the base, FFh keeps the EEPROM's. The
           last value is also EISA mode, which an ISA slot cannot reach. */
        if (val != 0xff) {
            dev->address_config = (uint16_t) ((dev->address_config & ~AC_IO_BASE) | (val & AC_IO_BASE));
            el3_pnp_mirror_config(dev); /* the same register as Plug and Play's (Table 7-2) */
        }
        if ((dev->address_config & AC_IO_BASE) != AC_EISA)
            el3_activate(dev, (uint16_t) (0x200 + ((dev->address_config & AC_IO_BASE) << 4)));
        dev->ids_state = IDS_WAIT;
    }
}

/* Every write to an 01x0h port is watched. A zero makes that port the ID
   port and restarts the sequence; the 255 byte sequence written to it moves
   the card into the command state, where the next writes are commands. */
static void
el3_id_write(uint16_t port, uint8_t val, void *priv)
{
    el3_t *dev = (el3_t *) priv;

    /* The ID sequence works only while ISA ACTIVATION SELECT allows
       contention (not 10b, Plug and Play only) and the I/O base is an ISA
       one, not EISA's 1Fh (7-2, 7-23). */
    if ((((dev->internal_config >> 18) & 3) == 2) || ((dev->address_config & AC_IO_BASE) == AC_EISA))
        return;
    /* "if Plug and Play initiation is in progress (either the Initiation
       Key is being received, or the adapter is no longer in the Wait4Key
       state), an ID sequence from the host will be ignored" (7-5). */
    if ((dev->pnp_card != NULL) && !isapnp_card_waiting_for_key(dev->pnp_card)) {
        dev->ids_state = IDS_WAIT;
        dev->id_next   = 0xff;
        dev->id_count  = 0;
        return;
    }

    if (val == 0) {
        dev->id_port   = port;
        dev->ids_state = IDS_WAIT;
        dev->id_next   = 0xff;
        dev->id_count  = 0;
        return;
    }
    if (port != dev->id_port)
        return;

    if (dev->ids_state == IDS_CMD) {
        el3_id_command(dev, val);
        return;
    }

    if (val != dev->id_next) {
        /* A wrong value restarts the sequence; FFh is also its first byte. */
        dev->id_next  = 0xff;
        dev->id_count = 0;
        if (val != 0xff)
            return;
    }
    dev->id_count++;
    dev->id_next = (uint8_t) (val << 1);
    if (val & 0x80)
        dev->id_next ^= 0xcf;
    if (dev->id_count == 255) {
        dev->ids_state = IDS_CMD;
        dev->id_next   = 0xff;
        dev->id_count  = 0;
    }
}

/* Contention: bit 15 of the EEPROM Data register goes out on data bit 0,
   open drain, and the register shifts left (7-3). Contention between two
   of these cards is not modelled; each behaves as if it won. A tagged card
   stays off the bus. */
static uint8_t
el3_id_read(uint16_t port, void *priv)
{
    el3_t  *dev = (el3_t *) priv;
    uint8_t bit;

    if ((port != dev->id_port) || (dev->ids_state != IDS_CMD) || (dev->tag != 0))
        return 0xff;
    bit              = (uint8_t) (dev->eeprom_data >> 15);
    dev->eeprom_data = (uint16_t) (dev->eeprom_data << 1);
    return (uint8_t) (0xfe | bit);
}

/* ---- Plug and Play ---------------------------------------------------------- */

/* "an in-progress ID sequence will be aborted by the adapter if any write
   is detected to the Plug and Play Address port" (7-5). */
static void
el3_pnp_addr_write(UNUSED(uint16_t port), UNUSED(uint8_t val), void *priv)
{
    el3_t *dev = (el3_t *) priv;

    if (dev->ids_state == IDS_WAIT) {
        dev->id_next  = 0xff;
        dev->id_count = 0;
    }
}

/* Where the window Address Configuration's ROM SIZE and ROM BASE select
   starts, 0 when they select none (el3_rom_window). */
static uint32_t
el3_rom_start(const el3_t *dev)
{
    uint32_t base;
    uint32_t window;
    uint32_t part;
    uint8_t  paged;

    el3_rom_window((uint8_t) ((dev->address_config & AC_ROM) >> 8), &base, &window, &part, &paged);
    return window ? base : 0;
}

/* The ROM BASE that starts a window at rom, for the part ROM SIZE names: an
   8 K part's 8 K step, a larger one's 16 K step, 0001b for C0000h (7-17,
   7-18); 0000b, no PROM, for an address no window of it starts at. */
static uint8_t
el3_rom_base_for(const el3_t *dev, uint32_t rom)
{
    if (!(dev->address_config & 0x3000)) {
        if ((rom >= 0xc2000) && (rom <= 0xde000) && !(rom & 0x1fff))
            return (uint8_t) ((rom - 0xc0000) >> 13);
        return 0;
    }
    if ((rom < 0xc0000) || (rom > 0xdc000) || (rom & 0x3fff))
        return 0;
    if (rom == 0xc0000)
        return 1;
    return (uint8_t) (((rom - 0xc0000) >> 14) << 1);
}

/* The Plug and Play resource registers are "Same as" Address and Resource
   Configuration (Table 7-2): the I/O base unless it is EISA's, the IRQ, the
   ROM window. The interrupt type is 02h, edge-triggered and active high. */
static void
el3_pnp_config_of(const el3_t *dev, isapnp_device_config_t *config)
{
    memset(config, 0, sizeof(*config));
    if ((dev->address_config & AC_IO_BASE) != AC_EISA)
        config->io[0].base = (uint16_t) (0x200 + ((dev->address_config & AC_IO_BASE) << 4));
    config->irq[0].irq   = (uint8_t) (dev->resource_config >> 12);
    config->irq[0].level = 1;
    config->mem[0].base  = el3_rom_start(dev);
    config->activate     = dev->active;
    config->dma[0].dma   = ISAPNP_DMA_DISABLED;
    config->dma[1].dma   = ISAPNP_DMA_DISABLED;
}

/* The power-up values Plug and Play loads at a reset: what the EEPROM put
   in Address and Resource Configuration, the card inactive -- it comes out
   of reset in ID_WAIT (7-3). */
static void
el3_pnp_load_power_up(el3_t *dev)
{
    el3_pnp_config_of(dev, &dev->pnp_power_up);
    dev->pnp_power_up.activate = 0;
}

/* Activate reads what the card is: "Cards must report their actual active
   status when the Activate register is read" (Plug and Play ISA 1.0a,
   5.1), whichever way it was turned on or off. */
static void
el3_pnp_mirror_active(el3_t *dev)
{
    if (dev->pnp_card != NULL)
        isapnp_set_reg(dev->pnp_card, 0, 0x30, dev->active);
}

/* The resource registers as a read finds them after Address or Resource
   Configuration changed some other way: a window 0 write, an ID sequence
   activation. */
static void
el3_pnp_mirror_config(el3_t *dev)
{
    isapnp_device_config_t config;

    if (dev->pnp_card == NULL)
        return;
    el3_pnp_config_of(dev, &config);
    isapnp_set_reg(dev->pnp_card, 0, 0x40, (uint8_t) (config.mem[0].base >> 16));
    isapnp_set_reg(dev->pnp_card, 0, 0x41, (uint8_t) (config.mem[0].base >> 8));
    isapnp_set_reg(dev->pnp_card, 0, 0x60, (uint8_t) (config.io[0].base >> 8));
    isapnp_set_reg(dev->pnp_card, 0, 0x61, (uint8_t) config.io[0].base);
    isapnp_set_reg(dev->pnp_card, 0, 0x70, config.irq[0].irq);
}

/* The registers that do not keep what is written: Memory Control reads 0
   (fixed size), the range length is not a register of this card ("Any Plug
   and Play registers that are not shown ... return zero when read"), and
   the interrupt type is 02h (Table 7-2). */
static void
el3_pnp_fixed_regs(el3_t *dev)
{
    isapnp_set_reg(dev->pnp_card, 0, 0x42, 0x00);
    isapnp_set_reg(dev->pnp_card, 0, 0x43, 0x00);
    isapnp_set_reg(dev->pnp_card, 0, 0x44, 0x00);
    isapnp_set_reg(dev->pnp_card, 0, 0x71, 0x02);
}

/* The Plug and Play registers for the I/O base, the IRQ and the ROM base
   "are also transferred into their respective Address Configuration and
   Resource Configuration fields" as they are written, and Activate turns
   the card's I/O on and off (7-5). A reset hands over the power-up values,
   which are what the EEPROM loaded (el3_pnp_load_power_up). */
static void
el3_pnp_config_changed(uint8_t ld, isapnp_device_config_t *config, void *priv)
{
    el3_t   *dev  = (el3_t *) priv;
    uint16_t base = config->io[0].base;
    uint32_t rom  = config->mem[0].base;

    if (ld != 0)
        return;

    if ((base >= 0x200) && (base <= 0x3e0))
        dev->address_config = (uint16_t) ((dev->address_config & ~AC_IO_BASE) | ((base - 0x200) >> 4));
    /* The registers hold the window's base and go to ROM BASE; ROM SIZE is
       the part's, "the size of the ROM installed" (7-16), and stays. The
       window already selected keeps ROM BASE as it is. */
    if (rom != el3_rom_start(dev))
        dev->address_config = (uint16_t) ((dev->address_config & ~0x0f00) | (el3_rom_base_for(dev, rom) << 8));
    dev->resource_config = (uint16_t) ((dev->resource_config & 0x0fff) | ((config->irq[0].irq & 0x0f) << 12));
    el3_set_irq(dev, el3_irq_of(dev->resource_config));

    if (config->activate && (base >= 0x200) && (base <= 0x3e0))
        el3_activate(dev, base);
    else
        el3_deactivate(dev);

    /* The window the resource data named goes on the bus the way the
       reset paths place one, so an activated card shows its PROM where the
       configuration program put it. */
    el3_isa_prom_update(dev);

    el3_pnp_fixed_regs(dev);
    el3_pnp_mirror_active(dev);
}

/* The serial identifier and resource data are the EEPROM's words 18h-3Fh,
   low byte first (Table 7-2), as loaded at reset. */
static void
el3_pnp_load_rom(el3_t *dev)
{
    for (uint8_t i = 0; i < 40; i++) {
        dev->pnp_rom[i * 2]     = (uint8_t) dev->eeprom[0x18 + i];
        dev->pnp_rom[i * 2 + 1] = (uint8_t) (dev->eeprom[0x18 + i] >> 8);
    }
    if (dev->pnp_card != NULL)
        isapnp_update_card_rom(dev->pnp_card, dev->pnp_rom, sizeof(dev->pnp_rom));
}

/* Plug and Play answers while ISA ACTIVATION SELECT allows it (not 01b,
   ISA contention only) and the I/O base is not EISA's (7-5, 7-6, 7-23). */
static void
el3_pnp_update(el3_t *dev)
{
    if (dev->pnp_card == NULL)
        return;
    isapnp_enable_card(dev->pnp_card, ((((dev->internal_config >> 18) & 3) != 1) &&
                                       ((dev->address_config & AC_IO_BASE) != AC_EISA)) ?
                                          ISAPNP_CARD_ENABLE :
                                          ISAPNP_CARD_DISABLE);
}

/* ---- the device ------------------------------------------------------------- */

static int
el3_set_link_state(void *priv, uint32_t link_state)
{
    el3_t *dev = (el3_t *) priv;

    dev->link_up = !(link_state & (NET_LINK_DOWN | NET_LINK_TEMP_DOWN));
    return 0;
}

static void
el3_reset(void *priv)
{
    el3_global_reset((el3_t *) priv, 0);
}

/* The page of a paged part the window shows: "It is ignored except for ROM
   sizes of 32 or 64 K" (6-22), and a 32 K part has two pages. */
static uint32_t
el3_prom_page(const el3_t *dev)
{
    if (!dev->prom_paged)
        return 0;
    return dev->rom_control & ((dev->prom_part >> 14) - 1);
}

/* The EPROM address a read in the window reaches: the offset into the
   window, the page above it. An image smaller than the part repeats, as a
   part's unconnected address lines would make it. */
static uint32_t
el3_prom_addr(const el3_t *dev, uint32_t addr)
{
    return ((el3_prom_page(dev) << 14) | ((addr - dev->prom_base) & (dev->prom_window - 1))) & dev->prom_mask;
}

static uint8_t
el3_prom_readb(uint32_t addr, void *priv)
{
    const el3_t *dev = (el3_t *) priv;

    return dev->prom[el3_prom_addr(dev, addr)];
}

static uint16_t
el3_prom_readw(uint32_t addr, void *priv)
{
    return (uint16_t) (el3_prom_readb(addr, priv) | (el3_prom_readb(addr + 1, priv) << 8));
}

static uint32_t
el3_prom_readl(uint32_t addr, void *priv)
{
    return (uint32_t) (el3_prom_readw(addr, priv) | ((uint32_t) el3_prom_readw(addr + 2, priv) << 16));
}

/* The boot PROM's image, read the first time a register names a window for
   it: up to the largest part, padded to a power of two. */
static int
el3_prom_load(el3_t *dev)
{
    FILE    *fp;
    long     len;
    uint32_t size;

    if (dev->prom != NULL)
        return 1;

    fp = rom_fopen(ROM_PATH_3C509B, "rb");
    if (fp == NULL) {
        el3_log("3C509B: no boot PROM image at %s\n", ROM_PATH_3C509B);
        return 0;
    }
    if ((fseek(fp, 0L, SEEK_END) != 0) || ((len = ftell(fp)) <= 0) || (fseek(fp, 0L, SEEK_SET) != 0)) {
        (void) fclose(fp);
        return 0;
    }
    if (len > PROM_MAX)
        len = PROM_MAX;
    for (size = 0x2000; size < (uint32_t) len; size <<= 1)
        ;

    dev->prom = (uint8_t *) malloc(size);
    memset(dev->prom, 0xff, size);
    if (fread(dev->prom, 1, (size_t) len, fp) != (size_t) len) {
        (void) fclose(fp);
        free(dev->prom);
        dev->prom = NULL;
        return 0;
    }
    (void) fclose(fp);
    dev->prom_mask = size - 1;

    /* Kept off the bus until a register names a window for it. */
    mem_mapping_add(&dev->prom_mapping, 0xc0000, 0x2000, el3_prom_readb, el3_prom_readw, el3_prom_readl,
                    NULL, NULL, NULL, NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->prom_mapping);
    return 1;
}

/* Put on the bus what the registers name: nothing, or the window, showing
   the page ROM Control picks of a paged part. Code runs from the image in
   place where the window is one stretch of it. */
static void
el3_prom_show(el3_t *dev)
{
    if (dev->prom == NULL)
        return;

    if (dev->prom_window == 0) {
        if (dev->prom_mapping.enable) {
            mem_mapping_disable(&dev->prom_mapping);
            el3_log("3C509B: boot PROM window closed\n");
        }
        return;
    }

    mem_mapping_set_exec(&dev->prom_mapping, (dev->prom_window <= (dev->prom_mask + 1)) ?
                                                 (dev->prom + ((el3_prom_page(dev) << 14) & dev->prom_mask)) :
                                                 NULL);
    if (!dev->prom_mapping.enable || (dev->prom_mapping.base != dev->prom_base) ||
        (dev->prom_mapping.size != dev->prom_window)) {
        mem_mapping_set_addr(&dev->prom_mapping, dev->prom_base, dev->prom_window);
        el3_log("3C509B: %u KB boot PROM, %u KB window at %05x\n", dev->prom_part >> 10, dev->prom_window >> 10,
                dev->prom_base);
    }
}

/* The part and window a ROM field names, the ISA card's way or the 3C529's,
   put on the bus. A window smaller than the part shows its start, as on the
   adapter: a BootWare that needs more of itself is configured wrong there
   too. */
static void
el3_prom_place(el3_t *dev, uint8_t field)
{
    if (dev->mca)
        el3_mca_rom_window(field, &dev->prom_base, &dev->prom_window, &dev->prom_part, &dev->prom_paged);
    else
        el3_rom_window(field, &dev->prom_base, &dev->prom_window, &dev->prom_part, &dev->prom_paged);
    if ((dev->prom_window != 0) && !el3_prom_load(dev))
        dev->prom_window = 0;

    el3_prom_show(dev);
}

/* The ISA card's boot PROM: fitted when the EEPROM's word 08h names one --
   Plug and Play and window 0 move the window, not the part -- and shown
   where Address Configuration's ROM SIZE and ROM BASE say (7-16). */
static void
el3_isa_prom_update(el3_t *dev)
{
    el3_prom_place(dev, (dev->eeprom[0x08] & AC_ROM) ? (uint8_t) ((dev->address_config & AC_ROM) >> 8) : 0);
}

static void *
el3_init(const device_t *info)
{
    el3_t   *dev = (el3_t *) calloc(1, sizeof(el3_t));
    int      mac;

    if ((info->local == BOARD_PCCARD) || (info->local == BOARD_PCCARD_MFC)) {
        /* The 3C589D PC Card, in the socket its instance names;
           no Plug and Play, no ID port.  Or the 3C562's LAN function, made by
           that card (in its device context, so the same socket and the
           card's settings), which then takes el3_mfc_function(). */
        dev->pccard    = 1;
        dev->board     = (info->local == BOARD_PCCARD_MFC);
        dev->pnp       = 0;
        dev->pc_socket = device_get_instance() - 1;
        if ((dev->pc_socket < 0) || (dev->pc_socket >= PCMCIA_SOCKETS))
            dev->pc_socket = 0;
    } else if (info->flags & DEVICE_MCA) {
        /* The MCA adapter has no jumpers and Plug and Play: the system
           configuration program gives it its resources through the POS
           registers, so nothing here comes from the device's own options. */
        uint16_t id = (uint16_t) ((info->local == BOARD_3C529_TP) ? MCA_ADAPTER_ID_TP : MCA_ADAPTER_ID_COAX);

        dev->board       = (uint8_t) info->local;
        dev->mca         = 1;
        dev->pnp         = 0;
        dev->pos_regs[0] = (uint8_t) id;
        dev->pos_regs[1] = (uint8_t) (id >> 8);
    } else if (info->local == BOARD_ONBOARD) {
        dev->board = BOARD_TPAUI;
        dev->pnp   = 1;
    } else {
        dev->board = (uint8_t) device_get_config_int("board");
        /* Plug and Play is on as the card ships; 3C5X9CFG can turn it off in
           the EEPROM, so the stamp says nothing about it (7-23). */
        dev->pnp   = 1;
    }

    dev->mac[0] = 0x00;
    dev->mac[1] = 0x20;
    dev->mac[2] = 0xaf;
    mac         = device_get_config_mac("mac", -1);
    if (mac & 0xff000000) {
        dev->mac[3] = random_generate();
        dev->mac[4] = random_generate();
        dev->mac[5] = random_generate();
        mac         = (dev->mac[3] << 16) | (dev->mac[4] << 8) | dev->mac[5];
        device_set_config_mac("mac", mac);
    } else {
        dev->mac[3] = (mac >> 16) & 0xff;
        dev->mac[4] = (mac >> 8) & 0xff;
        dev->mac[5] = mac & 0xff;
    }

    snprintf(dev->nvr_name, sizeof(dev->nvr_name), "eeprom_%s_%d.nvr", info->internal_name, device_get_instance());

    if (!el3_eeprom_restore(dev)) {
        /* What a card ships with, as 3Com documents it for the 3C509B-TP: I/O
           base 300h, IRQ 10, Plug and Play enabled and no boot PROM - the last
           is why word 08h's ROM field is left alone.  The PC Card's address
           and resource configuration are 0 and IRQ 3, which its drivers set
           anyway (3c589_cs): the socket decodes the address, and IRQ 3
           sends the interrupt to the card's IREQ pin. */
        if (dev->pccard)
            el3_eeprom_build(dev, 0x200, 3);
        else
            el3_eeprom_build(dev, 0x300, 10);
        el3_eeprom_save(dev);
    }
    /* The Plug and Play card before the power-up reset, which loads its
       registers with the EEPROM's configuration as every reset does. */
    if (!dev->mca) {
        el3_pnp_load_rom(dev);
        dev->pnp_card = isapnp_add_card(dev->pnp_rom, sizeof(dev->pnp_rom), el3_pnp_config_changed, NULL, NULL, NULL, dev);
        isapnp_set_device_defaults(dev->pnp_card, 0, &dev->pnp_power_up);
    }
    el3_global_reset(dev, 0);

    if (dev->pccard) {
        /* Nothing on the bus of its own: the socket's windows lead here. */
    } else if (dev->mca) {
        mca_add(el3_mca_read, el3_mca_write, el3_mca_feedb, NULL, dev);
    } else {
        io_sethandler(0x279, 1, NULL, NULL, NULL, el3_pnp_addr_write, NULL, NULL, dev);

        /* The ID port can be any 01x0h port the host picks. */
        for (uint16_t p = 0x100; p < 0x200; p += 0x10)
            io_sethandler(p, 1, el3_id_read, NULL, NULL, el3_id_write, NULL, NULL, dev);
    }

    dev->link_up = 1;
    if (dev->pccard) {
        dev->active = 1;
        dev->card   = pcmcia_network_attach(dev->pc_socket, dev, dev->mac, el3_rx, el3_set_link_state);
        if (info->local == BOARD_PCCARD)
            el3_pccard_plug(dev);
    } else
        dev->card = network_attach(dev, dev->mac, el3_rx, el3_set_link_state);
    if (dev->card->link_state & NET_LINK_DOWN)
        dev->link_up = 0;

    el3_log("3C509B: %s, EEPROM base %03x IRQ %i, %02x:%02x:%02x:%02x:%02x:%02x\n", info->name,
            (0x200 + ((dev->eeprom[0x08] & AC_IO_BASE) << 4)), (dev->eeprom[0x09] >> 12),
            dev->mac[0], dev->mac[1], dev->mac[2], dev->mac[3], dev->mac[4], dev->mac[5]);

    return dev;
}

static void
el3_close(void *priv)
{
    el3_t *dev = (el3_t *) priv;

    if (dev == NULL)
        return;
    el3_deactivate(dev);
    if (!dev->mca && !dev->pccard) {
        for (uint16_t p = 0x100; p < 0x200; p += 0x10)
            io_removehandler(p, 1, el3_id_read, NULL, NULL, el3_id_write, NULL, NULL, dev);
        io_removehandler(0x279, 1, NULL, NULL, NULL, el3_pnp_addr_write, NULL, NULL, dev);
    }
    if (dev->pccard && !dev->board)
        pcmcia_insert(dev->pc_socket, NULL);   /* the 3C562's card takes itself out */
    else if (dev->irq_line && !dev->pccard)
        picintc(1 << dev->irq);
    if (dev->prom != NULL) {
        mem_mapping_disable(&dev->prom_mapping);
        free(dev->prom);
    }
    netcard_close(dev->card);
    free(dev);
}

/* ---- The PC Card (3C589D) --------------------------------------- */

#define PC_COR        0x0200   /* attribute memory: the Configuration Option Register */
#define PC_COR_SRESET 0x80
#define PC_COR_INDEX  0x3f

static uint8_t
el3_pc_attr_read(uint32_t addr, void *priv)
{
    const el3_t *dev = (el3_t *) priv;

    if (addr & 1)
        return 0xff;
    if (addr == PC_COR)
        return dev->pc_cor;
    return ((addr >> 1) < (uint32_t) dev->pc_cis_len) ? dev->pc_cis[addr >> 1] : 0xff;
}

static void
el3_pc_attr_write(uint32_t addr, uint8_t val, void *priv)
{
    el3_t *dev = (el3_t *) priv;

    if (addr != PC_COR)
        return;
    if (val & PC_COR_SRESET) {
        el3_global_reset(dev, 0);
        dev->pc_cor = PC_COR_SRESET;
    } else
        dev->pc_cor = val;
    el3_update_irq(dev);
}

/* The card's sixteen ports, wherever the socket's I/O window put them. */
static uint8_t
el3_pc_read(uint16_t port, void *priv)
{
    el3_t *dev = (el3_t *) priv;
    return (dev->pc_cor & PC_COR_INDEX) ? el3_read(port, dev) : 0xff;
}

static uint16_t
el3_pc_readw(uint16_t port, void *priv)
{
    el3_t *dev = (el3_t *) priv;
    return (dev->pc_cor & PC_COR_INDEX) ? el3_readw(port, dev) : 0xffff;
}

static void
el3_pc_write(uint16_t port, uint8_t val, void *priv)
{
    el3_t *dev = (el3_t *) priv;
    if (dev->pc_cor & PC_COR_INDEX)
        el3_write(port, val, dev);
}

static void
el3_pc_writew(uint16_t port, uint16_t val, void *priv)
{
    el3_t *dev = (el3_t *) priv;
    if (dev->pc_cor & PC_COR_INDEX)
        el3_writew(port, val, dev);
}

/* Power-on, power-off and the RESET pin: the card's own reset, and an
   unconfigured card. */
static void
el3_pc_reset(void *priv)
{
    el3_t *dev = (el3_t *) priv;

    dev->pc_cor = 0;
    el3_global_reset(dev, 0);
}

static void
el3_pccard_plug(el3_t *dev)
{
    dev->pc_cis_len = pccard_cis_3c589d(dev->pc_cis);
    dev->pc         = (pccard_t) {
        .name       = "3Com 3C589D",
        .attr_read  = el3_pc_attr_read,
        .attr_write = el3_pc_attr_write,
        .io_read    = el3_pc_read,
        .io_readw   = el3_pc_readw,
        .io_write   = el3_pc_write,
        .io_writew  = el3_pc_writew,
        .reset      = el3_pc_reset,
        .priv       = dev
    };
    pcmcia_insert(dev->pc_socket, &dev->pc);
}

/* ---- The 3C562's LAN function ---------------------------------- */

/* The function's I/O: the offset into its sixteen ports is the register. */
static uint8_t
el3_mfc_read(uint16_t off, void *priv)
{
    return el3_read(off, priv);
}

static uint16_t
el3_mfc_readw(uint16_t off, void *priv)
{
    return el3_readw(off, priv);
}

static void
el3_mfc_write(uint16_t off, uint8_t val, void *priv)
{
    el3_write(off, val, priv);
}

static void
el3_mfc_writew(uint16_t off, uint16_t val, void *priv)
{
    el3_writew(off, val, priv);
}

/* RESET, power-off or the function's COR SRESET: an unconfigured card. */
static void
el3_mfc_reset(void *priv)
{
    el3_global_reset((el3_t *) priv, 0);
}

/* For pccard_3c562.c: the LAN function made by threec562_lan_device's init,
   as function func of m; its station address into mac (for the CIS). */
const pccard_func_t *
el3_mfc_function(void *priv, pccard_mfc_t *m, int func, uint8_t mac[6])
{
    el3_t *dev = (el3_t *) priv;

    dev->pc_mfc  = m;
    dev->pc_func = func;
    dev->pc_fn   = (pccard_func_t) {
        .io_len    = 16,
        .io_read   = el3_mfc_read,
        .io_write  = el3_mfc_write,
        .io_readw  = el3_mfc_readw,
        .io_writew = el3_mfc_writew,
        .reset     = el3_mfc_reset,
        .enable    = NULL,
        .priv      = dev
    };
    memcpy(mac, dev->mac, 6);
    return &dev->pc_fn;
}

static const device_config_t el3_isa_config[] = {
    // clang-format off
    {
        .name           = "board",
        .description    = "Model",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = BOARD_COMBO,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "3C509B (BNC, AUI)",                   .value = BOARD_BNC   },
            { .description = "3C509B-TPO (10BASE-T)",               .value = BOARD_TPO   },
            { .description = "3C509B-TP (10BASE-T, AUI)",           .value = BOARD_TPAUI },
         // { .description = "3C509B-TPC (10BASE-T, Coaxial)",      .value = BOARD_TPC   }, TODO: to implement its coaxial (wireless?) version
            { .description = "3C509B-COMBO (10BASE-T, BNC, AUI)",   .value = BOARD_COMBO },
            { .description = ""                                                          }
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
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t el3_mca_config[] = {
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
    // clang-format on
};

const device_t threec509b_device = {
    .name          = "3Com EtherLink III ISA (3C509B)",
    .internal_name = "3c509b",
    .flags         = DEVICE_ISA, /* "The 3C509B ... support[s] 8-bit accesses" (10-5) */
    .local         = 0,
    .init          = el3_init,
    .close         = el3_close,
    .reset         = el3_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = el3_isa_config
};

const device_t threec509b_onboard_device = {
    .name          = "3Com EtherLink III ISA (3C509B) On-Board",
    .internal_name = "3c509b_onboard",
    .flags         = DEVICE_ISA,
    .local         = BOARD_ONBOARD,
    .init          = el3_init,
    .close         = el3_close,
    .reset         = el3_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = el3_mca_config
};

const device_t threec529_mc_device = {
    .name          = "3Com EtherLink III MCA (3C529)",
    .internal_name = "3c529",
    .flags         = DEVICE_MCA,
    .local         = BOARD_3C529,
    .init          = el3_init,
    .close         = el3_close,
    .reset         = el3_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = el3_mca_config
};

const device_t threec529_tp_device = {
    .name          = "3Com EtherLink III MCA (3C529-TP)",
    .internal_name = "3c529tp",
    .flags         = DEVICE_MCA,
    .local         = BOARD_3C529_TP,
    .init          = el3_init,
    .close         = el3_close,
    .reset         = el3_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = el3_mca_config
};

/* The 3C589D, a PC Card (pcmcia.c's list). */
const device_t threec589d_device = {
    .name          = "3Com EtherLink III LAN PC Card (3C589D)",
    .internal_name = "3c589d",
    .flags         = DEVICE_ISA,
    .local         = BOARD_PCCARD,
    .init          = el3_init,
    .close         = el3_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = el3_mca_config
};

/* The LAN function of the 3C562D LAN+modem PC Card; made by
   pccard_3c562.c, in no list of its own.  Its EEPROM file is
   eeprom_3c562d_lan_<socket + 1>.nvr. */
const device_t threec562_lan_device = {
    .name          = "3Com EtherLink III LAN+33.6 Modem PC Card (3C562D)",
    .internal_name = "3c562d_lan",
    .flags         = DEVICE_ISA,
    .local         = BOARD_PCCARD_MFC,
    .init          = el3_init,
    .close         = el3_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
