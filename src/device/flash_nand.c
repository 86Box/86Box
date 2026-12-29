/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of NAND flash with pages of up to 512 bytes, such as
 *          the Samsung KM29U64000 and K9F2808, as arrays of equal chips.
 *
 *          The contents are kept in a file, page by page, each page
 *          followed by its spare area. Pages are read from the file
 *          when they are needed, and programming and erasing change it
 *          at once, so nothing is left to be saved at the end.
 *
 * Authors: Nathan Lewis
 *
 *          Copyright 2026 Nathan Lewis.
 */
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/hdd.h>
#include <86box/plat.h>
#include <86box/timer.h>
#include <86box/flash_nand.h>

/* Typical times, in microseconds. The parts' data sheets agree within
   a small factor. */
#define TIME_READ    10 /* Array to page register. */
#define TIME_PROGRAM 200
#define TIME_ERASE   2000
#define TIME_RESET   5

#define MAX_ADDRESS  4 /* Address cycles: the column, and up to three for the page. */

#ifdef ENABLE_NAND_LOG
int nand_do_log = ENABLE_NAND_LOG;

static void
nand_log(const char *fmt, ...)
{
    va_list ap;

    if (nand_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define nand_log(fmt, ...)
#endif

enum {
    STATE_READ = 0,
    STATE_STATUS,
    STATE_ID,
    STATE_LOAD, /* Loading the page register for programming. */
    STATE_ERASE,
    STATE_IGNORE /* Between a program or erase and the next command. */
};

typedef struct nand_chip_t {
    uint8_t    state;
    uint8_t    area;   /* The last of the three read commands. */
    uint8_t    status; /* The fail bit of the last operation. */
    uint8_t    id_pos;
    uint8_t    addrs; /* Address cycles so far. */
    uint8_t    address[MAX_ADDRESS];
    uint8_t    addressed; /* The address for a program or erase is complete. */
    uint8_t    read_on;   /* The page came after the end of another, and nothing of it was read. */
    uint16_t   column;
    uint32_t   page;
    uint8_t   *reg; /* The page register. */
    pc_timer_t busy;
} nand_chip_t;

struct nand_t {
    const nand_part_t *part;
    int                chips;
    int                page_size; /* with the spare area */
    int                wp;
    FILE              *fp;
    char              *path;
    nand_t            *next; /* The other ones that are open. */
    uint8_t           *work; /* A page that is being changed, or erased. */
    nand_chip_t        chip[NAND_MAX_CHIPS];
    uint8_t            buffers[]; /* That one, and the page registers. */
};

static nand_t *nand_arrays = NULL;

/* The spare area has no part in the names: 4M x 8 is 4 MB of data. */
/* clang-format off */
/*                                          name          data  spare  block    chip     ID */
const nand_part_t nand_part_4mb         = { "KM29V32000",  512,    16,    16,   8192, 2, { 0xec, 0xe5 } };
const nand_part_t nand_part_8mb         = { "KM29U64000",  512,    16,    16,  16384, 2, { 0xec, 0xe6 } };
const nand_part_t nand_part_8mb_toshiba = { "TC58V64",     512,    16,    16,  16384, 2, { 0x98, 0xe6 } };
const nand_part_t nand_part_16mb        = { "KM29U128",    512,    16,    32,  32768, 2, { 0xec, 0x73 } };
const nand_part_t nand_part_32mb        = { "K9F5608",     512,    16,    32,  65536, 2, { 0xec, 0x75 } };
const nand_part_t nand_part_64mb        = { "K9F1208",     512,    16,    32, 131072, 2, { 0xec, 0x76 } };
const nand_part_t nand_part_128mb       = { "K9K1G08",     512,    16,    32, 262144, 2, { 0xec, 0x79 } };
/* clang-format on */

int
nand_page_size(const nand_part_t *part)
{
    return part->page_data + part->page_oob;
}

int64_t
nand_file_size(const nand_part_t *part, int chips)
{
    return (int64_t) part->pages * chips * nand_page_size(part);
}

/* What the commands and addresses here are for. */
static int
nand_is_supported(const nand_part_t *part, int chips)
{
    return ((part->page_data == 256) || (part->page_data == 512)) && (part->page_oob > 0) && (part->id_bytes > 0) && (chips >= 1) && (chips <= NAND_MAX_CHIPS);
}

uint32_t
nand_pages(const nand_t *nand)
{
    return nand->part->pages * (uint32_t) nand->chips;
}

const nand_part_t *
nand_get_part(const nand_t *nand)
{
    return nand->part;
}

static uint64_t
nand_offset(const nand_t *nand, uint32_t page)
{
    return (uint64_t) page * nand->page_size;
}

int
nand_load_page(nand_t *nand, uint32_t page, uint8_t *buf)
{
    if ((page >= nand_pages(nand)) || (hdd_file_pread(nand->fp, buf, nand->page_size, nand_offset(nand, page)) != 0)) {
        memset(buf, 0xff, nand->page_size);
        return 0;
    }

    return 1;
}

int
nand_store_page(nand_t *nand, uint32_t page, const uint8_t *buf)
{
    return (page < nand_pages(nand)) && (hdd_file_pwrite(nand->fp, buf, nand->page_size, nand_offset(nand, page)) == 0);
}

static int
nand_erase_block(nand_t *nand, uint32_t page)
{
    memset(nand->work, 0xff, nand->page_size);
    page -= page % nand->part->block_pages;

    for (int i = 0; i < nand->part->block_pages; i++) {
        if (!nand_store_page(nand, page + i, nand->work))
            return 0;
    }

    return 1;
}

static nand_chip_t *
nand_get_chip(nand_t *nand, int chip)
{
    return ((chip >= 0) && (chip < nand->chips)) ? &nand->chip[chip] : NULL;
}

static uint32_t
nand_first_page(const nand_t *nand, int chip)
{
    return nand->part->pages * (uint32_t) chip;
}

static void
nand_timer(UNUSED(void *priv))
{
    /* Only the time is used. */
}

static void
nand_set_busy(nand_chip_t *dev, int usec)
{
    timer_set_delay_u64(&dev->busy, usec * TIMER_USEC);
}

int
nand_ready(nand_t *nand, int chip)
{
    nand_chip_t *dev = nand_get_chip(nand, chip);

    return (dev == NULL) || (timer_get_remaining_u64(&dev->busy) == 0);
}

void
nand_set_wp(nand_t *nand, int wp)
{
    nand->wp = !!wp;
}

/* Reads the page that is addressed into the page register. */
static void
nand_start_read(nand_t *nand, int chip)
{
    nand_chip_t *dev = &nand->chip[chip];

    nand_load_page(nand, nand_first_page(nand, chip) + dev->page, dev->reg);
    dev->read_on = 0;
    nand_set_busy(dev, TIME_READ);
}

static void
nand_program(nand_t *nand, int chip)
{
    nand_chip_t *dev  = &nand->chip[chip];
    uint32_t     page = nand_first_page(nand, chip) + dev->page;
    uint8_t     *old  = nand->work;

    dev->status = 0;
    if (nand->wp)
        return;

    /* Programming can only clear bits. */
    if (nand_load_page(nand, page, old)) {
        for (int i = 0; i < nand->page_size; i++)
            old[i] &= dev->reg[i];
        if (!nand_store_page(nand, page, old))
            dev->status = NAND_STATUS_FAIL;
    } else
        dev->status = NAND_STATUS_FAIL;

    nand_log("NAND: program chip %i page %05x: %s\n", chip, dev->page, dev->status ? "failed" : "done");
    nand_set_busy(dev, TIME_PROGRAM);
}

static void
nand_erase(nand_t *nand, int chip)
{
    nand_chip_t *dev = &nand->chip[chip];

    dev->status = 0;
    if (nand->wp)
        return;

    if (!nand_erase_block(nand, nand_first_page(nand, chip) + dev->page))
        dev->status = NAND_STATUS_FAIL;

    nand_log("NAND: erase chip %i page %05x: %s\n", chip, dev->page, dev->status ? "failed" : "done");
    nand_set_busy(dev, TIME_ERASE);
}

/* "The sequential row read operation is terminated by bringing CE high", also
   while busy with it (K9F2808U0B, Read1 and tCRY), and also if the status was
   read since. Otherwise a busy chip ignores its CE, and between the bytes of a
   page that may go up. */
void
nand_deselect(nand_t *nand, int chip)
{
    nand_chip_t *dev = nand_get_chip(nand, chip);

    if ((dev == NULL) || !dev->read_on)
        return;

    timer_disable(&dev->busy);
    dev->read_on = 0;
    if (dev->state == STATE_READ)
        dev->state = STATE_IGNORE;
}

void
nand_command(nand_t *nand, int chip, uint8_t val)
{
    nand_chip_t *dev = nand_get_chip(nand, chip);

    /* Only the status and reset commands are accepted while busy. */
    if ((dev == NULL) || (!nand_ready(nand, chip) && (val != NAND_CMD_STATUS) && (val != NAND_CMD_RESET)))
        return;

    dev->addrs = 0;
    if (val != NAND_CMD_STATUS)
        dev->read_on = 0;

    switch (val) {
        case NAND_CMD_READ1:
            /* One byte addresses all of a page of 256 bytes. */
            if (nand->part->page_data <= 256) {
                dev->state = STATE_IGNORE;
                break;
            }
            /* fallthrough */
        case NAND_CMD_READ0:
        case NAND_CMD_READOOB:
            dev->area  = val;
            dev->state = STATE_READ;
            break;

        case NAND_CMD_SEQIN:
            memset(dev->reg, 0xff, nand->page_size);
            dev->addressed = 0;
            dev->state     = STATE_LOAD;
            break;

        case NAND_CMD_PROGRAM:
            if ((dev->state == STATE_LOAD) && dev->addressed)
                nand_program(nand, chip);
            dev->state = STATE_IGNORE;
            break;

        case NAND_CMD_ERASE:
            dev->addressed = 0;
            dev->state     = STATE_ERASE;
            break;

        case NAND_CMD_ERASE_GO:
            if ((dev->state == STATE_ERASE) && dev->addressed)
                nand_erase(nand, chip);
            dev->state = STATE_IGNORE;
            break;

        case NAND_CMD_STATUS:
            dev->state = STATE_STATUS;
            break;

        case NAND_CMD_READID:
            dev->id_pos = 0;
            dev->state  = STATE_ID;
            break;

        case NAND_CMD_RESET:
            dev->area   = NAND_CMD_READ0;
            dev->status = 0;
            dev->state  = STATE_IGNORE;
            nand_set_busy(dev, TIME_RESET);
            break;

        default:
            nand_log("NAND: chip %i: unknown command %02x\n", chip, val);
            dev->state = STATE_IGNORE;
            break;
    }
}

void
nand_address(nand_t *nand, int chip, uint8_t val)
{
    nand_chip_t *dev = nand_get_chip(nand, chip);

    if ((dev == NULL) || !nand_ready(nand, chip))
        return;

    if (dev->addrs < MAX_ADDRESS)
        dev->address[dev->addrs++] = val;
}

/* The parts take three or four address cycles, depending on their size.
   Waiting for the end of the cycles accepts either: the high bits that
   were not sent are 0. */
void
nand_address_end(nand_t *nand, int chip)
{
    nand_chip_t *dev = nand_get_chip(nand, chip);
    uint32_t     page;
    int          first;

    if ((dev == NULL) || (dev->addrs == 0))
        return;

    /* An erase has no column. */
    first = (dev->state == STATE_ERASE) ? 0 : 1;
    page  = 0;
    for (int i = first; i < dev->addrs; i++)
        page |= (uint32_t) dev->address[i] << (8 * (i - first));

    switch (dev->state) {
        case STATE_READ:
        case STATE_LOAD:
            dev->page = page % nand->part->pages;
            if (dev->area == NAND_CMD_READOOB)
                dev->column = nand->part->page_data + (dev->address[0] % nand->part->page_oob);
            else
                dev->column = dev->address[0] + ((dev->area == NAND_CMD_READ1) ? 0x100 : 0);

            /* The second half stays selected for one operation only. */
            if (dev->area == NAND_CMD_READ1)
                dev->area = NAND_CMD_READ0;

            if (dev->state == STATE_READ)
                nand_start_read(nand, chip);
            dev->addressed = 1;
            break;

        case STATE_ERASE:
            dev->page      = page % nand->part->pages;
            dev->addressed = 1;
            break;

        default:
            break;
    }

    dev->addrs = 0;
}

void
nand_write(nand_t *nand, int chip, uint8_t val)
{
    nand_chip_t *dev = nand_get_chip(nand, chip);

    if ((dev == NULL) || (dev->state != STATE_LOAD) || !dev->addressed)
        return;

    if (dev->column < nand->page_size)
        dev->reg[dev->column++] = val;
}

uint8_t
nand_read(nand_t *nand, int chip)
{
    nand_chip_t *dev = nand_get_chip(nand, chip);
    uint8_t      ret = 0xff;

    if (dev == NULL)
        return 0xff;

    switch (dev->state) {
        case STATE_STATUS:
            ret = dev->status;
            if (nand_ready(nand, chip))
                ret |= NAND_STATUS_READY;
            if (!nand->wp)
                ret |= NAND_STATUS_WRITABLE;
            break;

        case STATE_ID:
            ret         = nand->part->id[dev->id_pos];
            dev->id_pos = (dev->id_pos + 1) % nand->part->id_bytes;
            break;

        case STATE_READ:
            if (!nand_ready(nand, chip))
                break;

            /* After a page was loaded for programming, the column can be past
               its end if there was no address since. */
            if (dev->column < nand->page_size)
                ret = dev->reg[dev->column++];
            dev->read_on = 0;

            /* Reading on from the end of a page gives the next one. */
            if (dev->column >= nand->page_size) {
                dev->column = (dev->area == NAND_CMD_READOOB) ? nand->part->page_data : 0;
                dev->page   = (dev->page + 1) % nand->part->pages;
                nand_start_read(nand, chip);
                dev->read_on = 1;
            }
            break;

        default:
            break;
    }

    return ret;
}

void
nand_reset(nand_t *nand)
{
    for (int i = 0; i < nand->chips; i++) {
        nand_chip_t *dev = &nand->chip[i];

        timer_disable(&dev->busy);
        dev->state     = STATE_IGNORE;
        dev->area      = NAND_CMD_READ0;
        dev->status    = 0;
        dev->addrs     = 0;
        dev->addressed = 0;
        dev->column    = 0;
        dev->page      = 0;
        memset(dev->reg, 0xff, nand->page_size);
    }
}

/* Writes the erased pages of a new file. */
static int
nand_write_erased(FILE *fp, int64_t size)
{
    uint8_t erased[8192];

    memset(erased, 0xff, sizeof(erased));
    for (int64_t pos = 0; pos < size; pos += sizeof(erased)) {
        size_t len = ((size - pos) < (int64_t) sizeof(erased)) ? (size_t) (size - pos) : sizeof(erased);

        if (hdd_file_pwrite(fp, erased, len, pos) != 0)
            return 0;
    }

    return 1;
}

/* An array in an open file, which has the right size. */
static nand_t *
nand_attach(const nand_part_t *part, int chips, FILE *fp)
{
    int     size = nand_page_size(part);
    nand_t *nand = (nand_t *) calloc(1, sizeof(nand_t) + ((size_t) size * (chips + 1)));

    if (nand == NULL)
        return NULL;

    nand->part      = part;
    nand->chips     = chips;
    nand->page_size = size;
    nand->wp        = 1;
    nand->fp        = fp;
    nand->work      = nand->buffers;
    for (int i = 0; i < chips; i++)
        nand->chip[i].reg = &nand->buffers[(size_t) size * (i + 1)];
    for (int i = 0; i < chips; i++)
        timer_add(&nand->chip[i].busy, nand_timer, &nand->chip[i], 0);
    nand_reset(nand);

    return nand;
}

/* Returns 0 if closing the file failed. Some network drives only tell then that
   they could not keep what was written. */
static int
nand_release(nand_t *nand)
{
    int ok;

    for (int i = 0; i < nand->chips; i++)
        timer_disable(&nand->chip[i].busy);

    ok = (fclose(nand->fp) == 0);
    free(nand->path);
    free(nand);

    return ok;
}

int
nand_make(const nand_part_t *part, int chips, const char *path, nand_fill_t fill, void *priv)
{
    nand_t *nand = NULL;
    FILE   *fp;
    int     err;
    int     ok;

    if (!nand_is_supported(part, chips) || (path == NULL) || (path[0] == '\0')) {
        errno = EINVAL;
        return 0;
    }

    fp = plat_fopen(path, "w+bx");
    if (fp == NULL) {
        err = errno;
        if (err != EEXIST)
            pclog("NAND: cannot make %s: %s\n", path, strerror(err));
        errno = err;
        return 0;
    }

    errno = 0;
    ok    = nand_write_erased(fp, nand_file_size(part, chips));
    if (ok)
        nand = nand_attach(part, chips, fp);
    ok  = (nand != NULL) && ((fill == NULL) || fill(nand, priv));
    err = (errno != 0) ? errno : EIO;

    if (nand == NULL)
        fclose(fp);
    else if (!nand_release(nand) && ok) {
        err = errno;
        ok  = 0;
    }
    if (!ok)
        plat_remove((char *) path);
    errno = err;

    return ok;
}

nand_t *
nand_open(const nand_part_t *part, int chips, const char *path)
{
    nand_t *nand;
    FILE   *fp;
    int64_t size;
    int64_t right;
    int     err;

    if (!nand_is_supported(part, chips) || (path == NULL) || (path[0] == '\0')) {
        errno = EINVAL;
        return NULL;
    }

    /* Two arrays in one file would destroy each other's contents. Only the
       names are compared, as for the other images. */
    for (nand = nand_arrays; nand != NULL; nand = nand->next) {
        if (!strcmp(nand->path, path)) {
            pclog("NAND: %s is already in use\n", path);
            errno = EBUSY;
            return NULL;
        }
    }

    fp = plat_fopen(path, "rb+");
    if (fp == NULL) {
        err = errno;
        pclog("NAND: cannot open %s for writing: %s\n", path, strerror(err));
        errno = err;
        return NULL;
    }

    /* Another size is some other array, or no array at all. */
    fseeko64(fp, 0, SEEK_END);
    size  = ftello64(fp);
    right = nand_file_size(part, chips);
    err   = EINVAL;
    if (size == right) {
        nand = nand_attach(part, chips, fp);
        err  = errno;
    } else
        pclog("NAND: %s has %" PRIi64 " bytes instead of %" PRIi64 "\n", path, size, right);
    if (nand == NULL) {
        fclose(fp);
        errno = err;
        return NULL;
    }

    nand->path = strdup(path);
    if (nand->path == NULL) {
        nand_close(nand);
        return NULL;
    }
    nand->next  = nand_arrays;
    nand_arrays = nand;

    return nand;
}

int64_t
nand_peek(const char *path, int page_size, uint32_t page, uint8_t *buf)
{
    FILE   *fp     = plat_fopen(path, "rb");
    int64_t offset = (int64_t) page * page_size;
    int64_t size   = -1;

    if (fp == NULL)
        return -1;
    if (fseeko64(fp, 0, SEEK_END) == 0)
        size = ftello64(fp);
    if (((offset + page_size) > size) || (hdd_file_pread(fp, buf, page_size, offset) != 0))
        size = -1;
    fclose(fp);

    return size;
}

void
nand_close(nand_t *nand)
{
    if (nand == NULL)
        return;

    for (nand_t **link = &nand_arrays; *link != NULL; link = &(*link)->next) {
        if (*link == nand) {
            *link = nand->next;
            break;
        }
    }

    nand_release(nand);
}
