/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the PCjr cartridge emulation.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2021 Miran Grca.
 */
#ifndef EMU_CARTRIDGE_H
#define EMU_CARTRIDGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CART_NUM              2
#define CART_IMAGE_HISTORY    10

extern char cart_fns[CART_NUM][MAX_IMAGE_PATH_LEN];
extern char *cart_image_history[CART_NUM][CART_IMAGE_HISTORY];

extern void cart_load(int drive, char *fn);
extern void cart_close(int drive);

/**
 * @brief Inserts a cartridge image and resets the machine.
 *
 * Reports the change through media_changed().
 *
 * Pauses the emulation thread while the slot changes (see runctl_sync_pause()),
 * so it can be called from any thread.
 *
 * @param id       Cartridge slot.
 * @param path     Image path; NULL or an empty string ejects.
 * @param wp       Unused.
 * @param left_out If not NULL, set to 0.
 * @return FAT_IMAGE_OK. A failed load leaves the slot empty.
 */
extern int  cartridge_mount(const uint8_t id, const char *path, int wp, int *left_out);
/**
 * @brief Removes the cartridge from a slot and resets the machine.
 *
 * Reports the change through media_changed().
 *
 * Pauses the emulation thread like cartridge_mount().
 *
 * @param id Cartridge slot.
 */
extern void cartridge_eject(const uint8_t id);

extern void cart_reset(void);
/* Return presence separately from the byte, including populated FF bytes. */
extern int cart_read_resource(uint32_t address, uint8_t *value);

/* Cartridge backend interface. */
typedef struct cart_backend_t {
    int  (*load)(int drive, const char *fn);
    void (*close)(int drive);
    void (*reset)(void);
    void (*attach)(void);
    int  (*read_resource)(uint32_t address, uint8_t *value);
} cart_backend_t;

extern const cart_backend_t cart_pcjr_backend;
extern const cart_backend_t cart_mindset_backend;

#ifdef __cplusplus
}
#endif

#endif /*EMU_CARTRIDGE_H*/
