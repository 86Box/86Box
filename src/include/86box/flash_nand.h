/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the NAND flash emulation.
 *
 * Authors: Nathan Lewis
 *
 *          Copyright 2026 Nathan Lewis.
 */
#ifndef EMU_FLASH_NAND_H
#define EMU_FLASH_NAND_H

#define NAND_MAX_CHIPS 16 /* Chips in one array. */
#define NAND_MAX_ID    8  /* Bytes that a chip can have as its ID. */

/* Commands. */
#define NAND_CMD_READ0    0x00 /* Read from the first half of the page. */
#define NAND_CMD_READ1    0x01 /* Read from the second half of the page. */
#define NAND_CMD_PROGRAM  0x10 /* Program the page register into the array. */
#define NAND_CMD_READOOB  0x50 /* Read from the spare area. */
#define NAND_CMD_ERASE    0x60 /* Block erase, followed by the block's address. */
#define NAND_CMD_STATUS   0x70
#define NAND_CMD_SEQIN    0x80 /* Load the page register. */
#define NAND_CMD_READID   0x90
#define NAND_CMD_ERASE_GO 0xd0 /* Confirms a block erase. */
#define NAND_CMD_RESET    0xff

/* Status register. */
#define NAND_STATUS_FAIL     0x01
#define NAND_STATUS_READY    0x40
#define NAND_STATUS_WRITABLE 0x80 /* The write protect input is not active. */

/* The parts with pages of 256 and 512 bytes have the same commands. Those with
   larger ones have others, for which nand_command() and nand_address_end() would
   have to be extended. Until then, nand_open() and nand_make() refuse them. */
typedef struct nand_part_t {
    const char *name;
    uint16_t    page_data;   /* Data bytes in a page. */
    uint16_t    page_oob;    /* Spare bytes in a page. */
    uint16_t    block_pages; /* Pages in an erase block. */
    uint32_t    pages;       /* Pages in the chip. */
    uint8_t     id_bytes;
    uint8_t     id[NAND_MAX_ID]; /* The maker comes first. */
} nand_part_t;

typedef struct nand_t nand_t;

#ifdef __cplusplus
extern "C" {
#endif

extern const nand_part_t nand_part_4mb;
extern const nand_part_t nand_part_8mb;
extern const nand_part_t nand_part_8mb_toshiba;
extern const nand_part_t nand_part_16mb;
extern const nand_part_t nand_part_32mb;
extern const nand_part_t nand_part_64mb;
extern const nand_part_t nand_part_128mb;

/* Opens an array of equal chips whose contents are in a file, which holds the
   pages in order, each with its spare area. The part has to stay as long as the
   array. The path should not be a relative one, as in 86Box these do not always
   start from the same directory. Returns NULL if the file cannot be used, with
   the reason in errno: EINVAL for a wrong size, or EBUSY if an array has it already
   under this name. */
extern nand_t *nand_open(const nand_part_t *part, int chips, const char *path);
extern void    nand_close(nand_t *nand);

/* The size of a page with its spare area, and of the file of an array. */
extern int     nand_page_size(const nand_part_t *part);
extern int64_t nand_file_size(const nand_part_t *part, int chips);

/* Reads a page of such a file by the size of its pages, to find out what it is of.
   Returns the size of the file in bytes, or -1. This does not open an array:
   another one can have the file open. */
extern int64_t nand_peek(const char *path, int page_size, uint32_t page, uint8_t *buf);

/* Makes such a file, with fill() to put something in the erased array, or NULL.
   Returns 0, and leaves no file, if that fails or something fails before or
   after it, with the reason in errno. What already exists is never touched, and
   is a failure too: EEXIST. */
typedef int (*nand_fill_t)(nand_t *nand, void *priv);
extern int nand_make(const nand_part_t *part, int chips, const char *path, nand_fill_t fill, void *priv);

/* The bus. A chip number outside the array addresses nothing. */
extern void    nand_command(nand_t *nand, int chip, uint8_t val);
extern void    nand_address(nand_t *nand, int chip, uint8_t val);
extern void    nand_address_end(nand_t *nand, int chip); /* The end of the address cycles. */
extern void    nand_write(nand_t *nand, int chip, uint8_t val);
extern uint8_t nand_read(nand_t *nand, int chip);
extern void    nand_deselect(nand_t *nand, int chip); /* The chip enable goes away. */
extern int     nand_ready(nand_t *nand, int chip);
extern void    nand_reset(nand_t *nand);

/* The write protect input of all chips, active if wp is not 0. It is when an
   array is opened, and nand_reset() does not change it. Programs and erases then
   do nothing, and the status only shows it as no NAND_STATUS_WRITABLE. */
extern void nand_set_wp(nand_t *nand, int wp);

/* Access to the contents without the bus, by page from the start of the array.
   The buffer has nand_page_size() bytes. */
extern uint32_t           nand_pages(const nand_t *nand);
extern const nand_part_t *nand_get_part(const nand_t *nand);
extern int                nand_load_page(nand_t *nand, uint32_t page, uint8_t *buf);
extern int                nand_store_page(nand_t *nand, uint32_t page, const uint8_t *buf);

#ifdef __cplusplus
}
#endif

#endif /* EMU_FLASH_NAND_H */
