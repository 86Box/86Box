/*
 * MiniVHD	Minimalist VHD implementation in C.
 *
 *		This file is part of the MiniVHD Project.
 *
 *		Sector reading and writing implementations.
 *
 * Version:	@(#)io.c	1.0.3	2021/04/16
 *
 * Author:	Sherman Perry, <shermperry@gmail.com>
 *
 *		Copyright 2019-2021 Sherman Perry.
 *
 *		MIT License
 *
 *		Permission is hereby granted, free of  charge, to any person
 *		obtaining a copy of this software  and associated documenta-
 *		tion files (the "Software"), to deal in the Software without
 *		restriction, including without limitation the rights to use,
 *		copy, modify, merge, publish, distribute, sublicense, and/or
 *		sell copies of  the Software, and  to permit persons to whom
 *		the Software is furnished to do so, subject to the following
 *		conditions:
 *
 *		The above  copyright notice and this permission notice shall
 *		be included in  all copies or  substantial  portions of  the
 *		Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING  BUT NOT LIMITED TO THE  WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A  PARTICULAR PURPOSE AND NONINFRINGEMENT. IN  NO EVENT  SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER  IN AN ACTION OF  CONTRACT, TORT OR  OTHERWISE, ARISING
 * FROM, OUT OF  O R IN  CONNECTION WITH THE  SOFTWARE OR  THE USE  OR  OTHER
 * DEALINGS IN THE SOFTWARE.
 */
#ifndef _FILE_OFFSET_BITS
# define _FILE_OFFSET_BITS 64
#endif
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "minivhd.h"
#include "internal.h"
#define HAVE_STDARG_H

#include "cpu.h"
#include <86box/86box.h>

/*
 * The following bit array macros adapted from:
 *
 * http://www.mathcs.emory.edu/~cheung/Courses/255/Syllabus/1-C-intro/bit-array.html
 */
#define VHD_SETBIT(A,k)     ( A[(k>>3)] |= (0x80 >> (k&7)) )
#define VHD_CLEARBIT(A,k)   ( A[(k>>3)] &= ~(0x80 >> (k&7)) )
#define VHD_TESTBIT(A,k)    ( A[(k>>3)] & (0x80 >> (k&7)) )

/**
 * \brief Check that we will not be overflowing buffers
 *
 * \param [in] offset The offset from which we are beginning from
 * \param [in] num_sectors The number of sectors which we desire to read/write
 * \param [in] total_sectors The total number of sectors available
 * \param [out] transfer_sect The number of sectors to actually write.
 * This may be lower than num_sectors if offset + num_sectors >= total_sectors
 * \param [out] trunc_sectors The number of sectors truncated if transfer_sectors < num_sectors
 */
static inline void
check_sectors(uint32_t offset, int num_sectors, uint32_t total_sectors, int *transfer_sect, int *trunc_sect)
{
    *transfer_sect = num_sectors;
    *trunc_sect = 0;

    if ((total_sectors - offset) < ((uint32_t) *transfer_sect)) {
        *transfer_sect = total_sectors - offset;
        *trunc_sect = num_sectors - *transfer_sect;
    }
}

bool
mvhd_write_empty_sectors(FILE *f, int sector_count)
{
    uint8_t zero_bytes[MVHD_SECTOR_SIZE] = {0};

    for (int i = 0; i < sector_count; i++) {
        if (!fwrite(zero_bytes, sizeof zero_bytes, 1, f))
            return 0;
    }

    fflush(f);
    return 1;
}

/**
 * \brief Read the sector bitmap for a block.
 *
 * If the block is sparse, the sector bitmap in memory will be
 * zeroed. Otherwise, the sector bitmap is read from the VHD file.
 *
 * All data access after mvhd_open() uses positioned I/O (mvhd_pread() and
 * mvhd_pwrite()), which goes straight to the OS, so no fflush() is needed
 * after writes.
 *
 * \param [in] vhdm MiniVHD data structure
 * \param [in] blk The block for which to read the sector bitmap from
 */
static void
read_sect_bitmap(MVHDMeta *vhdm, int blk)
{
    const size_t len = (size_t) vhdm->bitmap.sector_count * MVHD_SECTOR_SIZE;

    if (vhdm->block_offset[blk] != MVHD_SPARSE_BLK) {
        if (mvhd_pread(vhdm->f, vhdm->bitmap.curr_bitmap, len,
                       (int64_t) vhdm->block_offset[blk] * MVHD_SECTOR_SIZE) != (int64_t) len)
            vhdm->error = 1;
    } else
        memset(vhdm->bitmap.curr_bitmap, 0, len);

    vhdm->bitmap.curr_block = blk;
    vhdm->bitmap.dirty      = 0;
}

/**
 * \brief Write the current sector bitmap in memory to file, if it changed
 *
 * \param [in] vhdm MiniVHD data structure
 */
static void
write_curr_sect_bitmap(MVHDMeta* vhdm)
{
    if ((vhdm->bitmap.curr_block >= 0) && vhdm->bitmap.dirty) {
        const size_t  len        = (size_t) vhdm->bitmap.sector_count * MVHD_SECTOR_SIZE;
        const int64_t abs_offset = (int64_t) vhdm->block_offset[vhdm->bitmap.curr_block] * MVHD_SECTOR_SIZE;

        if (mvhd_pwrite(vhdm->f, vhdm->bitmap.curr_bitmap, len, abs_offset) != (int64_t) len)
            vhdm->error = 1;
        vhdm->bitmap.dirty = 0;
    }
}

/**
 * \brief Write block offset from memory into file
 *
 * \param [in] vhdm MiniVHD data structure
 * \param [in] blk The block for which to write the offset for
 */
static void
write_bat_entry(MVHDMeta *vhdm, int blk)
{
    uint64_t table_offset = vhdm->sparse.bat_offset + ((uint64_t)blk * sizeof *vhdm->block_offset);
    uint32_t offset = mvhd_to_be32(vhdm->block_offset[blk]);

    if (mvhd_pwrite(vhdm->f, &offset, sizeof offset, (int64_t) table_offset) != (int64_t) sizeof offset)
        vhdm->error = 1;
}

/**
 * \brief Write len zero bytes at offset
 */
static void
write_zeros(MVHDMeta *vhdm, int64_t offset, int64_t len)
{
    const int64_t zero_len = (int64_t) vhdm->format_buffer.sector_count * MVHD_SECTOR_SIZE;

    while (len > 0) {
        const size_t chunk = (size_t) ((len > zero_len) ? zero_len : len);

        if (mvhd_pwrite(vhdm->f, vhdm->format_buffer.zero_data, chunk, offset) != (int64_t) chunk) {
            vhdm->error = 1;
            return;
        }
        offset += chunk;
        len -= chunk;
    }
}

/**
 * \brief Create an empty block in a sparse or differencing VHD image
 *
 * VHD images store data in blocks, which are typically 4096 sectors in size
 * (~2MB). These blocks may be stored on disk in any order. Blocks are created
 * on demand when required.
 *
 * This function creates new, empty blocks, by replacing the footer at the end of the file
 * and then re-inserting the footer at the new file end. The BAT table entry for the
 * new block is updated with the new offset.
 *
 * Only the old footer's bytes and the new sector bitmap are written as
 * zeroes; writing the footer past the end of the file extends it, and the
 * OS guarantees that the skipped range (the block data) reads as zeroes.
 *
 * \param [in] vhdm MiniVHD data structure
 * \param [in] blk The block number to create
 */
static void
create_block(MVHDMeta *vhdm, int blk)
{
    uint8_t footer[MVHD_FOOTER_SIZE] = { 0 };
    int64_t file_end = mvhd_fsize(vhdm->f);
    int64_t start;

    if (file_end < MVHD_FOOTER_SIZE) {
        vhdm->error = 1;
        return;
    }

    /* Read where the footer SHOULD be */
    start = file_end - MVHD_FOOTER_SIZE;
    if (mvhd_pread(vhdm->f, footer, sizeof footer, start) != (int64_t) sizeof footer)
        vhdm->error = 1;

    if (!mvhd_is_conectix_str(footer)) {
        /* Oh dear. We use the header instead, since something has gone wrong at the footer */
        if (mvhd_pread(vhdm->f, footer, sizeof footer, 0) != (int64_t) sizeof footer)
            vhdm->error = 1;
        start = file_end;
    }

    int64_t abs_offset = start;
    if ((abs_offset % MVHD_SECTOR_SIZE) != 0) {
        /* Yikes! We're supposed to be on a sector boundary. Add some padding */
        abs_offset += ((int64_t) MVHD_SECTOR_SIZE) - (abs_offset % MVHD_SECTOR_SIZE);
    }

    uint32_t sect_offset = (uint32_t)(abs_offset / MVHD_SECTOR_SIZE);
    int blk_size_sectors = vhdm->sparse.block_sz / MVHD_SECTOR_SIZE;

    /* Padding, then the (empty) sector bitmap; this also clears the old footer. */
    write_zeros(vhdm, start, (abs_offset - start) + (int64_t) vhdm->bitmap.sector_count * MVHD_SECTOR_SIZE);

    /* Then the block data, a bit of padding (that's what Windows appears to do,
       although it's not strictly necessary...) and we finish with the footer. */
    const int64_t footer_offset = abs_offset +
        ((int64_t) vhdm->bitmap.sector_count + blk_size_sectors + 5) * MVHD_SECTOR_SIZE;
    if (mvhd_pwrite(vhdm->f, footer, sizeof footer, footer_offset) != (int64_t) sizeof footer)
        vhdm->error = 1;

    /* We no longer have a sparse block. Update that BAT! */
    vhdm->block_offset[blk] = sect_offset;
    write_bat_entry(vhdm, blk);
}

int
mvhd_fixed_read(MVHDMeta *vhdm, uint32_t offset, int num_sectors, void *out_buff) {
    int transfer_sectors = 0;
    int truncated_sectors = 0;
    uint32_t total_sectors = (uint32_t)(vhdm->footer.curr_sz / MVHD_SECTOR_SIZE);

    check_sectors(offset, num_sectors, total_sectors, &transfer_sectors, &truncated_sectors);

    const size_t len = (size_t) transfer_sectors * MVHD_SECTOR_SIZE;
    if (mvhd_pread(vhdm->f, out_buff, len, (int64_t) offset * MVHD_SECTOR_SIZE) != (int64_t) len)
        vhdm->error = 1;

    return truncated_sectors;
}

int
mvhd_sparse_read(MVHDMeta *vhdm, uint32_t offset, int num_sectors, void *out_buff)
{
    int transfer_sectors = 0;
    int truncated_sectors;
    uint32_t total_sectors = (uint32_t)(vhdm->footer.curr_sz / MVHD_SECTOR_SIZE);

    check_sectors(offset, num_sectors, total_sectors, &transfer_sectors, &truncated_sectors);

    uint8_t* buff = (uint8_t*)out_buff;
    uint32_t s = offset;
    const uint32_t ls = offset + transfer_sectors;

    while (s < ls) {
        const int blk = s / vhdm->sect_per_block;
        int       sib = s % vhdm->sect_per_block;

        if (vhdm->bitmap.curr_block != blk)
            read_sect_bitmap(vhdm, blk);

        /* Sectors of this block covered by the request */
        int n = vhdm->sect_per_block - sib;
        if ((uint32_t) n > (ls - s))
            n = (int) (ls - s);

        if (vhdm->block_offset[blk] == MVHD_SPARSE_BLK) {
            memset(buff, 0, (size_t) n * MVHD_SECTOR_SIZE);
        } else {
            const int end = sib + n;
            while (sib < end) {
                /* Run of sectors that are all present, or all absent */
                const int present = VHD_TESTBIT(vhdm->bitmap.curr_bitmap, sib) ? 1 : 0;
                int       run     = 1;
                for (int next = sib + 1; next < end; next++, run++) {
                    if ((VHD_TESTBIT(vhdm->bitmap.curr_bitmap, next) ? 1 : 0) != present)
                        break;
                }

                const size_t len = (size_t) run * MVHD_SECTOR_SIZE;
                if (present) {
                    const int64_t addr = ((int64_t) vhdm->block_offset[blk] + vhdm->bitmap.sector_count + sib) *
                                         MVHD_SECTOR_SIZE;
                    if (mvhd_pread(vhdm->f, buff, len, addr) != (int64_t) len)
                        vhdm->error = 1;
                } else
                    memset(buff, 0, len);

                buff += len;
                sib += run;
            }
            s += n;
            continue;
        }

        buff += (size_t) n * MVHD_SECTOR_SIZE;
        s += n;
    }

    return truncated_sectors;
}

/**
 * \brief Find which image in a differencing chain holds a sector
 */
static MVHDMeta *
diff_sector_owner(MVHDMeta *vhdm, uint32_t s)
{
    MVHDMeta *curr_vhdm = vhdm;

    while (curr_vhdm->footer.disk_type == MVHD_TYPE_DIFF) {
        const int blk = s / curr_vhdm->sect_per_block;
        const int sib = s % curr_vhdm->sect_per_block;

        if (curr_vhdm->bitmap.curr_block != blk)
            read_sect_bitmap(curr_vhdm, blk);
        if (VHD_TESTBIT(curr_vhdm->bitmap.curr_bitmap, sib))
            break;
        curr_vhdm = curr_vhdm->parent;
    }

    return curr_vhdm;
}

int
mvhd_diff_read(MVHDMeta *vhdm, uint32_t offset, int num_sectors, void *out_buff)
{
    int transfer_sectors = 0;
    int truncated_sectors = 0;
    uint32_t total_sectors = (uint32_t)(vhdm->footer.curr_sz / MVHD_SECTOR_SIZE);

    check_sectors(offset, num_sectors, total_sectors, &transfer_sectors, &truncated_sectors);

    uint8_t *buff = (uint8_t*)out_buff;
    uint32_t s = offset;
    const uint32_t ls = offset + transfer_sectors;

    while (s < ls) {
        /* Gather a run of sectors held by the same image in the chain, then
           read them with one call to that image's read function. */
        MVHDMeta *owner = diff_sector_owner(vhdm, s);
        int       run   = 1;
        while (((s + run) < ls) && (diff_sector_owner(vhdm, s + run) == owner))
            run++;

        /* We handle actual sector reading using the fixed or sparse functions,
           as a differencing VHD is also a sparse VHD */
        if ((owner->footer.disk_type == MVHD_TYPE_DIFF) ||
            (owner->footer.disk_type == MVHD_TYPE_DYNAMIC))
            mvhd_sparse_read(owner, s, run, buff);
        else
            mvhd_fixed_read(owner, s, run, buff);
        if (owner->error) {
            owner->error = 0;
            vhdm->error = 1;
        }

        buff += (size_t) run * MVHD_SECTOR_SIZE;
        s += run;
    }

    return truncated_sectors;
}

int
mvhd_fixed_write(MVHDMeta *vhdm, uint32_t offset, int num_sectors, void *in_buff)
{
    int transfer_sectors = 0;
    int truncated_sectors = 0;
    uint32_t total_sectors = (uint32_t)(vhdm->footer.curr_sz / MVHD_SECTOR_SIZE);

    check_sectors(offset, num_sectors, total_sectors, &transfer_sectors, &truncated_sectors);

    const size_t len = (size_t) transfer_sectors * MVHD_SECTOR_SIZE;
    if (mvhd_pwrite(vhdm->f, in_buff, len, (int64_t) offset * MVHD_SECTOR_SIZE) != (int64_t) len)
        vhdm->error = 1;

    return truncated_sectors;
}

int
mvhd_sparse_diff_write(MVHDMeta *vhdm, uint32_t offset, int num_sectors, void *in_buff)
{
    int transfer_sectors = 0;
    int truncated_sectors = 0;
    uint32_t total_sectors = (uint32_t)(vhdm->footer.curr_sz / MVHD_SECTOR_SIZE);

    check_sectors(offset, num_sectors, total_sectors, &transfer_sectors, &truncated_sectors);

    uint8_t* buff = (uint8_t *) in_buff;
    uint32_t s = offset;
    const uint32_t ls = offset + transfer_sectors;

    if (offset < total_sectors) {
        while (s < ls) {
            const int blk = s / vhdm->sect_per_block;
            const int sib = s % vhdm->sect_per_block;

            if (vhdm->bitmap.curr_block != blk) {
                /* Write the sector bitmap for the previous block, before we replace it. */
                write_curr_sect_bitmap(vhdm);
                /* For a sparse block this just zeroes the bitmap, which is
                   what a newly created block has on disk too. */
                read_sect_bitmap(vhdm, blk);
            }

            if (vhdm->block_offset[blk] == MVHD_SPARSE_BLK)
                create_block(vhdm, blk);

            /* Sectors of this block covered by the request */
            int n = vhdm->sect_per_block - sib;
            if ((uint32_t) n > (ls - s))
                n = (int) (ls - s);

            const size_t  len  = (size_t) n * MVHD_SECTOR_SIZE;
            const int64_t addr = ((int64_t) vhdm->block_offset[blk] + vhdm->bitmap.sector_count + sib) *
                                 MVHD_SECTOR_SIZE;
            if (mvhd_pwrite(vhdm->f, buff, len, addr) != (int64_t) len)
                vhdm->error = 1;

            for (int i = sib; i < (sib + n); i++) {
                if (!VHD_TESTBIT(vhdm->bitmap.curr_bitmap, i)) {
                    VHD_SETBIT(vhdm->bitmap.curr_bitmap, i);
                    vhdm->bitmap.dirty = 1;
                }
            }

            buff += len;
            s += n;
        }
    }

    /* And write the sector bitmap for the last block we visited to disk,
       if this write allocated any sectors in it */
    write_curr_sect_bitmap(vhdm);

    return truncated_sectors;
}

int
mvhd_noop_write(MVHDMeta *vhdm, uint32_t offset, int num_sectors, void *in_buff)
{
    (void) vhdm;
    (void) offset;
    (void) num_sectors;
    (void) in_buff;

    return 0;
}
