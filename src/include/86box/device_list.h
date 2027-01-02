/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the list of the machines, processors and cards.
 *
 * Authors: lotar
 *
 *          Copyright 2026 lotar.
 */
#ifndef EMU_DEVICE_LIST_H
#define EMU_DEVICE_LIST_H

#ifdef __cplusplus
extern "C" {
#endif

/* Writes the list as JSON to a file. Returns 0 if that failed. */
extern int device_list_write(const char *fn);

#ifdef __cplusplus
}
#endif

#endif /*EMU_DEVICE_LIST_H*/
