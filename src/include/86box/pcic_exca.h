/*
 * 86Box       A hypervisor and IBM PC system emulator.
 *
 *             The Intel 82365SL-compatible ("ExCA") PC Card controller core
 *             shared by the Cirrus Logic controllers: two sockets, their
 *             indexed registers, memory and I/O windows, status changes,
 *             interrupts and hot plugging.  pcic_pd6722.c (ISA) and
 *             pcic_pd6729.c (PCI) are the chips around it.
 *
 * Authors:    Marcos Alves
 *             Dizzy O'Malley-Morrison
 *
 *             Copyright 2026 Marcos Alves.
 *             Copyright 2026 Dizzy O'Malley-Morrison.
 *
 *             Released under the GNU General Public License version 2 or
 *             later.  See COPYING for more information.
 */
#ifndef EMU_PCIC_EXCA_H
#define EMU_PCIC_EXCA_H

#define EXCA_SOCKETS 2
#define EXCA_MEMWIN  5
#define EXCA_IOWIN   2

/* Indexed registers, socket A's index (socket B's is 0x40 more). */
#define EXCA_IDENT      0x00
#define EXCA_STATUS     0x01
#define EXCA_POWER      0x02
#define EXCA_INTCTL     0x03
#define EXCA_CSC        0x04
#define EXCA_CSCINT     0x05
#define EXCA_WINEN      0x06
#define EXCA_IO_BASE    0x08 /* four registers per I/O window          */
#define EXCA_MEM_BASE   0x10 /* eight registers per memory window      */
#define EXCA_MISC1      0x16
#define EXCA_CHIP_INFO  0x1f
#define EXCA_EXT_INDEX  0x2e
#define EXCA_EXT_DATA   0x2f
#define EXCA_MEM_PAGE   0x3c /* memory window page register (EXCA_MEM_PAGE_REG) */
#define EXCA_IO_OFFSET  0x36 /* two registers per I/O window (Cirrus)  */

#define EXCA_POWER_VCC     0x10
#define EXCA_POWER_OUT     0x80
#define EXCA_INTCTL_IRQ    0x0f
#define EXCA_INTCTL_IOCARD 0x20
#define EXCA_INTCTL_NRESET 0x40
#define EXCA_CSC_DETECT    0x08
#define EXCA_CSC_READY     0x04
#define EXCA_CSC_EVENTS    0x0f

/* What a chip adds to the 82365 register set. */
#define EXCA_SW_IRQ    0x01 /* Misc Control 1 bit 5 is the 82365 software
                               interrupt (else a plain register bit)      */
#define EXCA_IO_OFF    0x02 /* Card I/O Map offsets (0x36-0x39)           */
#define EXCA_MEM_UPPER 0x04 /* memory windows decode A31-A24 (32-bit host) */
#define EXCA_IDENT_RW  0x08 /* index 0x00 is a register the host may write */
#define EXCA_MEM_PAGE_REG 0x10 /* one A31-A24 page byte at 0x3C for all windows */
#define EXCA_NO_INFO   0x20 /* no Chip Information at 0x1F: a plain register */

struct exca_t;

typedef struct exca_chip_t {
    const char *name;        /* for the log                                 */
    uint8_t     ident;       /* Chip Revision, index 0x00                   */
    uint8_t     chip_info;   /* Chip Information bits 5:0, index 0x1F      */
    uint8_t     status_set;  /* Interface Status bits always read as 1     */
    uint16_t    irq_levels;  /* the IRQ levels its steering can select     */
    uint32_t    flags;       /* EXCA_SW_IRQ, EXCA_IO_OFF, EXCA_MEM_UPPER     */

    /* Extended Data (index 0x2F behind Extended Index 0x2E).  NULL: kept
       and read back, 64 per socket. */
    uint8_t (*ext_read)(struct exca_t *dev, int s, uint8_t idx);
    void (*ext_write)(struct exca_t *dev, int s, uint8_t idx, uint8_t val);

    /* A register write about to be applied; returns what to store.  NULL:
       the value as written. */
    uint8_t (*reg_write)(struct exca_t *dev, int s, int r, uint8_t val);

    /* A card went in or came out of socket s (the core has already
       updated the socket).  May be NULL. */
    void (*card_changed)(struct exca_t *dev, int s);

    /* The interrupt outputs may have changed (exca_socket_irq() says
       what they are).  NULL: ISA IRQ lines, the selected level raised
       while an output is active. */
    void (*irq_update)(struct exca_t *dev);

    /* A register read; returns the value, or -1 for the core's own (and
       its side effects).  May be NULL. */
    int (*reg_read)(struct exca_t *dev, int s, int r);

    /* Whether socket s's Vcc switch is on, given Power Control's Vcc bit
       is set.  NULL: it is. */
    int (*vcc_gate)(const struct exca_t *dev, int s);
} exca_chip_t;

typedef struct exca_win_t {
    struct exca_t *dev;
    int            socket;
    int            win;
} exca_win_t;

typedef struct exca_socket_t {
    const pccard_t *card;    /* what the socket holds now                  */
    int             live;    /* powered, outputs on and out of RESET       */
    int             ireq;    /* the card's interrupt request line          */
    int             sw_irq;  /* a software interrupt is pending            */
    uint8_t         mem_upper[EXCA_MEMWIN];     /* A31-A24 (EXCA_MEM_UPPER) */
    uint16_t        io_base[EXCA_IOWIN];
    uint32_t        io_len[EXCA_IOWIN];         /* 0 = no handler installed */
    exca_win_t      io_win[EXCA_IOWIN];
    mem_mapping_t   mem[EXCA_MEMWIN];
    exca_win_t      mem_win[EXCA_MEMWIN];
} exca_socket_t;

typedef struct exca_t {
    const exca_chip_t *chip;
    void              *host;       /* the chip's own state                 */
    int                first;      /* the machine's socket number of its
                                      socket A (0, 2, ...); -1: none left  */
    uint8_t            index;
    uint8_t            reg[EXCA_SOCKETS][0x40];
    uint8_t            ext[EXCA_SOCKETS][0x40];
    uint8_t            info_toggle;
    int                io_on;      /* the host lets I/O windows decode     */
    int                mem_on;     /* and memory windows                   */
    uint16_t           irq_lines;  /* ISA IRQs raised (default delivery)   */
    int                running;    /* past power-on: cards coming and going
                                      are changes the guest is told about */
    exca_socket_t      sock[EXCA_SOCKETS];
    pc_timer_t         poll_timer;
} exca_t;

/* Socket s's two interrupt outputs: the level each is steered to (0: none)
   and whether it is active. */
typedef struct exca_irq_t {
    int card_level;
    int card_on;
    int mgmt_level;
    int mgmt_on;
} exca_irq_t;

/* A controller: init gives it the machine's next two sockets (the first
   controller made A and B, the next C and D), which the PC Card slots
   (pcmcia.c) put cards into; close gives them back. */
extern void exca_init(exca_t *dev, const exca_chip_t *chip, void *host);
extern void exca_close(exca_t *dev);
extern void exca_reset(exca_t *dev);

/* One register of socket s, as the Index/Data ports reach it. */
extern uint8_t exca_reg_read(exca_t *dev, int s, int r);
extern void    exca_reg_write(exca_t *dev, int s, int r, uint8_t val);

/* The Index and Data ports: port bit 0 selects Data. */
extern uint8_t exca_read(exca_t *dev, uint16_t port);
extern void    exca_write(exca_t *dev, uint16_t port, uint8_t val);

/* Whether the host decodes I/O and memory windows at all (a PCI chip's
   Command register). */
extern void exca_set_decode(exca_t *dev, int io_on, int mem_on);

extern void exca_mem_remap(exca_t *dev, int s, int w);
extern void exca_remap_all(exca_t *dev, int s);
extern void exca_irq_refresh(exca_t *dev);
extern void exca_card_power_update(exca_t *dev, int s);
extern void exca_socket_irq(const exca_t *dev, int s, exca_irq_t *irq);

/* The controller that has the machine's socket, and its own number for it
   (0 or 1); NULL: none has it. */
extern exca_t *exca_socket_owner(int socket, int *s);

#endif /*EMU_PCIC_EXCA_H*/
