/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the code generator.
 *
 *
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2020 Miran Grca.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free  Software  Foundation; either  version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is  distributed in the hope that it will be useful, but
 * WITHOUT   ANY  WARRANTY;  without  even   the  implied  warranty  of
 * MERCHANTABILITY  or FITNESS  FOR A PARTICULAR  PURPOSE. See  the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the:
 *
 *   Free Software Foundation, Inc.
 *   59 Temple Place - Suite 330
 *   Boston, MA 02111-1307
 *   USA.
 */
#ifndef _CODEGEN_PUBLIC_H_
#define _CODEGEN_PUBLIC_H_

#define PAGE_MASK_SHIFT 6
#define PAGE_MASK_MASK 63

#define BLOCK_PC_INVALID 0xffffffff
#define BLOCK_INVALID    0

extern void codegen_init(void);
extern void codegen_flush(void);
struct page_t;
extern void codegen_invalidate_page_masks(struct page_t *page);
#if defined(USE_DYNAREC) && !defined(USE_GDBSTUB) && (defined(__amd64__) || defined(_M_X64))
extern void codegen_direct_unlink_page(struct page_t *page);
extern void codegen_direct_unlink_all(void);
#else
static inline void
codegen_direct_unlink_page(struct page_t *page)
{
    (void) page;
}
static inline void
codegen_direct_unlink_all(void)
{
}
#endif

/*Current physical page of block being recompiled. -1 if no recompilation taking place */
extern uint32_t recomp_page;
extern int      codegen_in_recompile;

#endif
