/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the IDE emulation for hard disks and ATAPI
 *          CD-ROM devices.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2016-2019 Miran Grca.
 */
#ifndef EMU_IDE_H
#define EMU_IDE_H

#define IDE_BUS_MAX         12    /* The four legacy boards, and two for each of the
                                     four disk controller slots: never more */
#define IDE_CHAN_MAX        2
#define IDE_DRIVES_MAX      (IDE_BUS_MAX * IDE_CHAN_MAX)

#define IDE_NUM             (IDE_DRIVES_MAX + 2) /* The AT IDE drives + 2 for XT IDE */
#define ATAPI_NUM           (IDE_DRIVES_MAX + 2) /* The AT IDE drives + 2 for XT IDE */

/* The boards shown in the settings even with no controller on them. */
#define IDE_BUS_SHOWN_MIN   4

/* What a device's ide_boards() returns: a mask of the boards it claims, or
   this, for a PCI card whose two channels take boards as
   ide_pci_card_boards() gives them. */
#define IDE_BOARDS_PCI_CARD 0x80000000

#define HDC_PRIMARY_BASE    0x01f0
#define HDC_PRIMARY_SIDE    0x03f6
#define HDC_PRIMARY_IRQ     14
#define HDC_SECONDARY_BASE  0x0170
#define HDC_SECONDARY_SIDE  0x0376
#define HDC_SECONDARY_IRQ   15
#define HDC_TERTIARY_BASE   0x01e8
#define HDC_TERTIARY_SIDE   0x03ee
#define HDC_TERTIARY_IRQ    11
#define HDC_QUATERNARY_BASE 0x0168
#define HDC_QUATERNARY_SIDE 0x036e
#define HDC_QUATERNARY_IRQ  10

enum {
    IDE_NONE = 0,       /* Absent master or both. */
    IDE_HDD,            /* Hard disk. */
    IDE_ATAPI,          /* ATAPI device. */
    IDE_RESERVED,       /* Reserved, do not use. */
    IDE_SHADOW,         /* Shadow flag, do not assign on is own. */
    IDE_HDD_SHADOW,     /* Shadow of a hard disk. */
    IDE_ATAPI_SHADOW    /* Shadow of an ATAPI device. */
};

typedef struct ide_tf_s {
    union {
        uint8_t cylprecomp;
        uint8_t features;
    };
    union {
        uint8_t secount;
        uint8_t phase;
    };
    union {
        uint16_t cylinder;
        uint16_t request_length;
    };
    union {
        uint8_t atastat;
        uint8_t status;
    };
    uint8_t error;
    uint8_t sector;
    union {
        uint8_t drvsel;
        struct {
            uint8_t head :4;
            uint8_t pad  :2;
            uint8_t lba  :1;
            uint8_t pad0 :1;
        };
    };
    uint32_t pos;
    /* ATA-6 48-bit "high order bytes": the previous contents of the
       Features, Sector Count, LBA Low, LBA Mid and LBA High registers,
       shifted in on every write and read back with Device Control HOB set. */
    uint8_t  hob_features;
    uint8_t  hob_secount;
    uint8_t  hob_sector;
    uint8_t  hob_lcyl;
    uint8_t  hob_hcyl;
} ide_tf_t;

#ifdef _TIMER_H_
typedef struct ide_s {
    /* The rest. */
    uint8_t  selected;
    uint8_t  command;
    uint8_t  head;
    uint8_t  params_specified;
    int      type;
    int      board;
    int      irqstat;
    int      service;
    int      blocksize;
    int      blockcount;
    int      hdd_num;
    int      channel;
    int      sector_pos;
    int      reset;
    int      mdma_mode;
    int      do_initial_read;
    uint8_t  is_jride;
    uint8_t  removable;  /* ATA removable drive (hdd_num is an rdisk slot) */
    uint8_t  lba48;      /* Current command is a 48-bit (EXT) command */
    uint8_t  lba48_oor;  /* Its 48-bit LBA does not fit the image */
    struct ide_cf_t *cf; /* private CompactFlash channel and image, if attached */
    uint32_t drive;
    uint32_t cfg_spt;
    uint32_t cfg_hpc;
    uint32_t lba_addr;
    uint32_t tracks;
    uint32_t spt;
    uint32_t hpc;

    uint16_t *buffer;
    uint8_t  *sector_buffer;

    pc_timer_t timer;

    /* A completion held back until the device has had time to finish. */
    pc_timer_t irq_timer;
    uint8_t    irq_status;
    uint8_t    irq_pending;

    /* Task file. */
    ide_tf_t *     tf;

    /* Stuff mostly used by ATAPI */
#ifdef SCSI_DEVICE_H
    scsi_common_t *sc;
#else
    void *         sc;
#endif
    int            interrupt_drq;
    int            legacy_atapi;
    double         pending_delay;

#ifdef SCSI_DEVICE_H
    int     (*get_max)(const struct ide_s *ide, const int ide_has_dma, const int type);
    int     (*get_timings)(const struct ide_s *ide, const int ide_has_dma, const int type);
    void    (*identify)(const struct ide_s *ide, const int ide_has_dma);
    void    (*stop)(const scsi_common_t *sc);
    void    (*packet_command)(scsi_common_t *sc, const uint8_t *cdb);
    void    (*device_reset)(scsi_common_t *sc);
    uint8_t (*phase_data_out)(scsi_common_t *sc);
    void    (*command_stop)(scsi_common_t *sc);
    void    (*bus_master_error)(scsi_common_t *sc);
    void    (*read)(scsi_common_t *sc);
    void    (*write)(scsi_common_t *sc);
#else
    void *  get_max;
    void *  get_timings;
    void *  identify;
    void *  stop;
    void *  packet_command;
    void *  device_reset;
    void *  phase_data_out;
    void *  command_stop;
    void *  bus_master_error;
    void *  read;
    void *  write;
#endif
} ide_t;

extern ide_t *ide_drives[IDE_NUM];
#endif

/* Type:
        0 = PIO,
        1 = SDMA,
        2 = MDMA,
        3 = UDMA
   Return:
        -1 = Not supported,
        Anything else = maximum mode

   This will eventually be hookable. */
enum {
    TYPE_PIO  = 0,
    TYPE_SDMA = 1,
    TYPE_MDMA = 2,
    TYPE_UDMA = 3
};

/* Return:
        0 = Not supported,
        Anything else = timings

   This will eventually be hookable. */
enum {
    TIMINGS_DMA    = 0,
    TIMINGS_PIO    = 1,
    TIMINGS_PIO_FC = 2
};

extern int ide_turbo;

extern void ide_turbo_update(void);

#ifdef SCSI_DEVICE_H
extern ide_t *ide_get_drive(int ch);
extern void   ide_irq(ide_t *ide, int set, int log);
extern void   ide_allocate_buffer(ide_t *dev);
extern void   ide_atapi_attach(ide_t *dev);
extern int    ide_ata_removable_attach(int ch, int hdd_num);
#endif

enum {
    IDE_PC98_256B_MODE = 1 /* Onboard IDE BIOS supports 256-byte sector mode (SW1-7) */
};

extern void *ide_xtide_init(void);
extern void  ide_xtide_close(void);
extern void *ide_pc98_init(int board, uint32_t flags);
extern void  ide_pc98_reset(int board);
extern void  ide_pc98_close(int board);
extern void *ide_lpt_init(int port);
extern void  ide_lpt_close(int port);
extern int   ide_lpt_intrq(int port);
extern int   ide_lpt_channel(int port);
extern void  ide_lpt_set_irq(int port, void (*lpt_irq)(int set, void *priv), void *priv);
extern void  ide_xtide_set_is_jride(int is_jride);
extern uint8_t *ide_get_pio_buffer(void *priv);
extern void  ide_complete_pio_buffer_read(void *priv);
extern void  ide_complete_pio_buffer_write(void *priv);

extern void  ide_drives_set_shadow(void);

extern void     ide_writew(uint16_t addr, uint16_t val, void *priv);
extern void     ide_write_devctl(uint16_t addr, uint8_t val, void *priv);
extern void     ide_writeb(uint16_t addr, uint8_t val, void *priv);
extern uint8_t  ide_readb(uint16_t addr, void *priv);
extern uint8_t  ide_read_alt_status(uint16_t addr, void *priv);
extern uint16_t ide_readw(uint16_t addr, void *priv);

/* A private PIO ATA channel for a CompactFlash PC Card. The caller decodes
   card addresses and owns the channel from insertion to removal. */
typedef struct ide_cf_t ide_cf_t;
extern int       ide_cf_image_valid(const char *fn);
extern ide_cf_t *ide_cf_open(const char *fn, int wp, void (*irq)(int, void *), void *priv);
extern void      ide_cf_close(ide_cf_t *cf);
extern void      ide_cf_reset(ide_cf_t *cf);
extern uint8_t   ide_cf_read(ide_cf_t *cf, int reg);
extern void      ide_cf_write(ide_cf_t *cf, int reg, uint8_t val);
extern uint16_t  ide_cf_read_data(ide_cf_t *cf);
extern void      ide_cf_write_data(ide_cf_t *cf, uint16_t val);

extern void ide_set_bus_master(int board,
                               int (*dma)(uint8_t *data, int transfer_length, int total_length, int out, void *priv),
                               void (*set_irq)(uint8_t status, void *priv), void *priv);

extern void win_cdrom_eject(uint8_t id);
extern void win_cdrom_reload(uint8_t id);

extern void ide_set_base_addr(int board, int base, uint16_t port);
extern void ide_set_irq(int board, int irq);
extern void ide_set_pio_wait_ns(int board, double ns_per_word);
extern void ide_set_single_sector_gap_ns(int board, double ns_per_sector);

extern void ide_handlers(uint8_t board, int set);

extern int  ide_board_claimed(int board);
extern int  ide_pci_card_boards(uint32_t taken, int boards[2]);
extern void ide_pci_boards_init(uint32_t boards);
extern void ide_board_set_force_ata3(int board, int force_ata3);
extern void ide_board_set_pdc20262_quirk(int board, int on);
extern void ide_board_set_intrq_callback(int board, void (*cb)(int set, void *priv), void *priv);
#ifdef EMU_ISAPNP_H
extern void ide_pnp_config_changed(uint8_t ld, isapnp_device_config_t *config, void *priv);
extern void ide_pnp_config_changed_opti931(uint8_t ld, isapnp_device_config_t *config, void *priv);
extern void ide_pnp_config_changed_1addr(uint8_t ld, isapnp_device_config_t *config, void *priv);
#endif

extern double ide_atapi_get_period(uint8_t channel);
#ifdef SCSI_DEVICE_H
extern void ide_set_callback(ide_t *ide, double callback);
#endif
extern void ide_set_board_callback(uint8_t board, double callback);

extern void ide_padstr(char *str, const char *src, int len);
extern void ide_padstr8(uint8_t *buf, int buf_size, const char *src);

extern uint8_t ide_read_ali_75(void);
extern uint8_t ide_read_ali_76(void);

extern void    ide_hard_reset(void);

#ifdef EMU_DEVICE_H
typedef bus_owner_t ide_owner_t;

/* A device whose claim on IDE boards another device had first: the boards
   it lost, or none for a PCI card that found no free pair. */
#define IDE_CONFLICTS_MAX 16
typedef struct ide_conflict_t {
    const device_t *device;
    int             instance;
    int             onboard;
    uint32_t        lost;
} ide_conflict_t;

/* The owner of each board for a machine and its disk controllers and sound
   cards, worked out the way they claim them when the machine starts; the
   return is the number of boards to show. */
extern int  ide_plan(ide_owner_t owners[IDE_BUS_MAX], int mach, const int hdc[], const int snd[],
                     ide_conflict_t conflicts[IDE_CONFLICTS_MAX], int *conflict_count);
extern int  ide_channel_usable(const ide_owner_t owners[IDE_BUS_MAX], int count, int channel);
extern int  ide_plan_card_boards(const device_t *dev, int inst, int boards[2]);
extern void ide_plan_check(void);

extern uint32_t ide_boards_generic(const device_t *dev);
extern uint32_t ide_boards_primary(const device_t *dev);
extern uint32_t ide_boards_pri_sec(const device_t *dev);
extern uint32_t ide_boards_ter_qua(const device_t *dev);
extern uint32_t ide_boards_quaternary(const device_t *dev);
extern uint32_t ide_boards_pci_card(const device_t *dev);
#endif
extern void    ide_wait_for_async_reads(void);

/* Legacy #define's. */
#define ide_irq_raise(ide) ide_irq(ide, 1, 1)
#define ide_irq_lower(ide) ide_irq(ide, 0, 1)

#define ide_set_base(board, port) ide_set_base_addr(board, 0, port)
#define ide_set_side(board, port) ide_set_base_addr(board, 1, port)

#define ide_pri_enable()     ide_handlers(0, 1)
#define ide_pri_disable()    ide_handlers(0, 0)
#define ide_sec_enable()     ide_handlers(1, 1)
#define ide_sec_disable()    ide_handlers(1, 0)

#define ide_set_handlers(board) ide_handlers(board, 1)
#define ide_remove_handlers(board) ide_handlers(board, 0)

#endif /*EMU_IDE_H*/
