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
#if defined(__aarch64__) || defined(_M_ARM64)
extern void codegen_idle_reset(void);
#endif
struct page_t;
extern void codegen_invalidate_page_masks(struct page_t *page);

/*Moves on whenever a translation, the memory map or a block may have
  changed (codegen_link_epoch_bump()): a link record whose checks passed at
  this epoch need not check its page's translation or mem_exec (or the
  target block) again until it does. Never 0, which no record passes*/
extern uint32_t codegen_link_epoch;
extern void     codegen_link_epoch_wrap(void);
static inline void
codegen_link_epoch_bump(void)
{
    if (!++codegen_link_epoch)
        codegen_link_epoch_wrap();
}

/*Current physical page of block being recompiled. -1 if no recompilation taking place */
extern uint32_t recomp_page;
extern uint32_t recomp_page2;
extern int      codegen_in_recompile;
extern int      codegen_follow_near(void);

#endif
