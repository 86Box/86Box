/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the M-Systems DiskOnChip emulation.
 *
 * Authors: Nathan Lewis
 *
 *          Copyright 2026 Nathan Lewis.
 */
#ifndef EMU_DISKONCHIP_H
#define EMU_DISKONCHIP_H

#define DOC_WINDOW_SIZE 0x2000 /* Bytes of address space a chip takes. */

struct nand_part_t;

/* The controller families. */
enum {
    DOC_ASIC_2000 = 0,   /* DiskOnChip 2000, with its boot code in a ROM */
    DOC_ASIC_MILLENNIUM, /* Boot code loaded from the flash at power on */
    DOC_ASIC_2000_LATE   /* The later DiskOnChip 2000, much like the Millennium. Linux calls it "2000 TSOP". */
};

/* The packages. The TSOP ones are for soldering, and are no pin-compatible ROMs. */
enum {
    DOC_PACKAGE_DIP = 0, /* 32 pins, for the socket of a ROM */
    DOC_PACKAGE_TSOP     /* 32 pins (TSOP-II) or 48 (TSOP-I) */
};

/* Where a chip has the boot code that the BIOS finds. */
enum {
    DOC_BOOT_FLASH = 0, /* in its flash */
    DOC_BOOT_MASK_ROM   /* in a ROM: DOC_BOOT_ROM_FILE, which needs an 80186 */
};

/* The directory for the files below. */
#define DOC_ROM_DIR       "roms/hdd/diskonchip/"
#define DOC_BOOT_ROM_FILE DOC_ROM_DIR "doc2000_ipl.bin"

/* The numbers of the models, to be saved in settings: the controller, and the
   capacity in MB. */
#define DOC_2000(mb)       ((DOC_ASIC_2000 << 12) | (mb))
#define DOC_MILLENNIUM(mb) ((DOC_ASIC_MILLENNIUM << 12) | (mb))
#define DOC_2000_LATE(mb)  ((DOC_ASIC_2000_LATE << 12) | (mb))

/* The models, for tables that have to be constant, like the choices in the
   settings. The same is in doc_models, to look things up and to leave out what
   does not go together.

   X() gets the name, a short one that does not change, the number,
   the part number, the capacity in MB, the package as in DOC_PACKAGE_x, the
   controller as in DOC_ASIC_x, the number of flash chips and their kind as in
   nand_part_x, and where its boot code is as in DOC_BOOT_x. */
// clang-format off
#define DOC_MODEL_LIST(X)                                                                                                                            \
    X("DiskOnChip 2000, 4 MB (MD2200-D04)",       "md2200_d04",  DOC_2000(4),         "MD2200-D04",  4,   DIP, 2000,       1, 4mb,         MASK_ROM) \
    X("DiskOnChip 2000, 8 MB (MD2200-D08)",       "md2200_d08",  DOC_2000(8),         "MD2200-D08",  8,   DIP, 2000,       1, 8mb,         MASK_ROM) \
    X("DiskOnChip 2000, 12 MB (MD2200-D12)",      "md2200_d12",  DOC_2000(12),        "MD2200-D12",  12,  DIP, 2000,       3, 4mb,         MASK_ROM) \
    X("DiskOnChip 2000, 16 MB (MD2202-D16)",      "md2202_d16",  DOC_2000(16),        "MD2202-D16",  16,  DIP, 2000,       1, 16mb,        MASK_ROM) \
    X("DiskOnChip 2000, 24 MB (MD2200-D24)",      "md2200_d24",  DOC_2000(24),        "MD2200-D24",  24,  DIP, 2000,       3, 8mb,         MASK_ROM) \
    X("DiskOnChip 2000, 32 MB (MD2202-D32)",      "md2202_d32",  DOC_2000(32),        "MD2202-D32",  32,  DIP, 2000,       1, 32mb,        MASK_ROM) \
    X("DiskOnChip 2000, 40 MB (MD2201-D40)",      "md2201_d40",  DOC_2000(40),        "MD2201-D40",  40,  DIP, 2000,       5, 8mb,         MASK_ROM) \
    X("DiskOnChip 2000, 48 MB (MD2202-D48)",      "md2202_d48",  DOC_2000(48),        "MD2202-D48",  48,  DIP, 2000,       3, 16mb,        MASK_ROM) \
    X("DiskOnChip 2000, 64 MB (MD2202-D64)",      "md2202_d64",  DOC_2000(64),        "MD2202-D64",  64,  DIP, 2000,       2, 32mb,        MASK_ROM) \
    X("DiskOnChip 2000, 72 MB (MD2201-D72)",      "md2201_d72",  DOC_2000(72),        "MD2201-D72",  72,  DIP, 2000,       9, 8mb,         MASK_ROM) \
    X("DiskOnChip 2000, 80 MB (MD2203-D80)",      "md2203_d80",  DOC_2000(80),        "MD2203-D80",  80,  DIP, 2000,       5, 16mb,        MASK_ROM) \
    X("DiskOnChip 2000, 96 MB (MD2202-D96)",      "md2202_d96",  DOC_2000(96),        "MD2202-D96",  96,  DIP, 2000,       3, 32mb,        MASK_ROM) \
    X("DiskOnChip 2000, 112 MB (MD2203-D112)",    "md2203_d112", DOC_2000(112),       "MD2203-D112", 112, DIP, 2000,       7, 16mb,        MASK_ROM) \
    X("DiskOnChip 2000, 128 MB (MD2202-D128)",    "md2202_d128", DOC_2000(128),       "MD2202-D128", 128, DIP, 2000,       2, 64mb,        MASK_ROM) \
    X("DiskOnChip 2000, 144 MB (MD2203-D144)",    "md2203_d144", DOC_2000(144),       "MD2203-D144", 144, DIP, 2000,       9, 16mb,        MASK_ROM) \
    X("DiskOnChip 2000, 160 MB (MD2203-D160)",    "md2203_d160", DOC_2000(160),       "MD2203-D160", 160, DIP, 2000,       5, 32mb,        MASK_ROM) \
    X("DiskOnChip 2000, 192 MB (MD2202-D192)",    "md2202_d192", DOC_2000_LATE(192),  "MD2202-D192", 192, DIP, 2000_LATE,  3, 64mb,        FLASH)    \
    X("DiskOnChip 2000, 224 MB (MD2203-D224)",    "md2203_d224", DOC_2000(224),       "MD2203-D224", 224, DIP, 2000,       7, 32mb,        MASK_ROM) \
    X("DiskOnChip 2000, 256 MB (MD2202-D256)",    "md2202_d256", DOC_2000_LATE(256),  "MD2202-D256", 256, DIP, 2000_LATE,  2, 128mb,       FLASH)    \
    X("DiskOnChip 2000, 256 MB (MD2203-D256)",    "md2203_d256", DOC_2000(256),       "MD2203-D256", 256, DIP, 2000,       8, 32mb,        MASK_ROM) \
    X("DiskOnChip 2000, 288 MB (MD2203-D288)",    "md2203_d288", DOC_2000(288),       "MD2203-D288", 288, DIP, 2000,       9, 32mb,        MASK_ROM) \
    X("DiskOnChip 2000, 384 MB (MD2202-D384)",    "md2202_d384", DOC_2000_LATE(384),  "MD2202-D384", 384, DIP, 2000_LATE,  3, 128mb,       FLASH)    \
    X("DiskOnChip 2000, 576 MB (MD2203-D576)",    "md2203_d576", DOC_2000_LATE(576),  "MD2203-D576", 576, DIP, 2000_LATE,  9, 64mb,        FLASH)    \
    X("DiskOnChip 2000, 768 MB (MD2203-D768)",    "md2203_d768", DOC_2000_LATE(768),  "MD2203-D768", 768, DIP, 2000_LATE,  6, 128mb,       FLASH)    \
    X("DiskOnChip Millennium, 8 MB (MD2800-D08)", "md2800_d08",  DOC_MILLENNIUM(8),   "MD2800-D08",  8,   DIP, MILLENNIUM, 1, 8mb_toshiba, FLASH)
// clang-format on

typedef struct doc_model_t {
    const char               *name;
    const char               *internal_name;
    int                       id;
    const char               *part_number;
    uint16_t                  size; /* in MB */
    uint8_t                   package;
    uint8_t                   asic;
    uint8_t                   chips; /* Flash chips. */
    const struct nand_part_t *part;
    uint8_t                   boot;
} doc_model_t;

typedef struct doc_t doc_t;

#ifdef __cplusplus
extern "C" {
#endif

/* The models, ended by one without a name. */
extern const doc_model_t doc_models[];

/* How many flash chips a floor of the model has. The last can have fewer. */
extern int doc_floor_chips(const doc_model_t *model);

/* The one with this number, or NULL. */
extern const doc_model_t *doc_get_model(int id);

/* If the boot code of the model is there: some need DOC_BOOT_ROM_FILE. */
extern int doc_has_boot_code(const doc_model_t *model);

/* Puts a chip together. The file has the contents of its flash, as made by
   nand_make(). Returns NULL if the file cannot be used, or the boot code is not
   there. */
extern doc_t *doc_open(const doc_model_t *model, const char *path);
extern void   doc_close(doc_t *dev);

/* The reset at power on. */
extern void doc_reset(doc_t *dev);

/* The 8 KB window. Higher address bits are ignored. It is no memory for a
   mapping's exec: what the bus writes there would change the boot code. */
extern uint8_t doc_read(doc_t *dev, uint32_t addr);
extern void    doc_write(doc_t *dev, uint32_t addr, uint8_t val);

/* The flash chips have pages of this size, which the error correction and the
   disk formats depend on. */
#define DOC_PAGE_DATA 512
#define DOC_PAGE_OOB  16
#define DOC_PAGE_SIZE (DOC_PAGE_DATA + DOC_PAGE_OOB)

/* The error correction code over 512 bytes, as stored in the spare area. */
extern void doc_calc_ecc(const uint8_t *data, uint8_t *ecc);
extern int  doc_page_is_good(const uint8_t *page); /* If the code there is the right one. */

#ifdef __cplusplus
}
#endif

#endif /* EMU_DISKONCHIP_H */
