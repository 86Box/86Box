/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Locating PC-98 C-BUS board firmware.
 *
 *          86Box already searches every configured ROM root for a given
 *          relative path, so a user's ROM directory does not have to be the
 *          one next to the executable.  What it does not do is try more than
 *          one relative path, and PC-98 ROM sets are laid out several
 *          different ways in the wild - MAME-style per-board directories
 *          (pc9801_26/, pc9801_86/), everything dropped into one
 *          pc9801/ directory, or the Yamaha sample ROM under sound/.
 *
 *          pc98_rom_find() walks a candidate list against every configured
 *          root and reports which one it used, or logs all of them when the
 *          file is nowhere to be found, so a missing ROM says where it was
 *          looked for instead of the board silently not appearing.
 */
#ifndef EMU_PC98_ROM_H
#define EMU_PC98_ROM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PC98_ROM_PATH_MAX 512

typedef enum pc98_model_t {
    PC98_MODEL_VX   = 0,
    PC98_MODEL_BX4  = 1,
    PC98_MODEL_DA   = 2,
    PC98_MODEL_AP2  = 3,
    PC98_MODEL_AN   = 4,
    PC98_MODEL_XE10 = 5
} pc98_model_t;

/* What a machine's board has.  Ask about the hardware with pc98_has(), and
 * compare models only for a quirk of one machine: product lines and firmware
 * do not predict what is fitted.  A new machine is one more row in
 * pc98_features(). */
enum {
    PC98_FEAT_EXT_IO         = 1 << 0,  /* the newer system-board I/O: 32-bit DMA banks, banked
                                         * software DIPs, 0022h, 0128h, 043Bh, 045Fh, 98D7h */
    PC98_FEAT_PEGC           = 1 << 1,  /* 256-colour graphics */
    PC98_FEAT_ONBOARD_86     = 1 << 2,  /* PC-9801-86 sound, switched by SETUP */
    PC98_FEAT_S3             = 1 << 3,  /* optional S3 accelerator at 0FAAh */
    PC98_FEAT_GD5430         = 1 << 4,  /* GD5430 accelerator and its output relay, 0FACh */
    PC98_FEAT_SDIP_CG        = 1 << 5,  /* SDIP 8E1Eh bit 2 maps the CG backup RAM */
    PC98_FEAT_MEMSW_NVR      = 1 << 6,  /* memory switches in a file of their own, saved at each reset */
    PC98_FEAT_MBCFG          = 1 << 7,  /* motherboard configurator, 0411h/0413h, and the RS-232C
                                         * extras beside it, 0034h, 013Ah and 0434h */
    PC98_FEAT_BIOS_SHADOW    = 1 << 8,  /* BIOS shadow RAM and flash windows, 0461h/063Ch */
    PC98_FEAT_KBD_119        = 1 << 9,  /* PC-9801-119 keyboard */
    PC98_FEAT_SIMM           = 1 << 10, /* DRAM row registers, sized by the ITF */
    PC98_FEAT_BX4_XE10_BOARD = 1 << 11, /* registers seen only on the PC-9801BX4 and PC-9821Xe10
                                         * board (pc98_bx4_xe10.c), and its power-on values */
    PC98_FEAT_IEEE1284       = 1 << 12, /* 36-pin printer port with IEEE 1284 registers, 0140h-014Eh */
    PC98_FEAT_ECP            = 1 << 13, /* ECP mode on that port */
    PC98_FEAT_RS_FIFO        = 1 << 14, /* RS-232C with 16-byte FIFOs, 0130h-0138h */
    PC98_FEAT_PEGC_PLANAR    = 1 << 15, /* the PEGC's planar mode, E0100h and E0104h-E019Fh */
    PC98_FEAT_9821_CG        = 1 << 16, /* PC-9821 character generator and font ROM */
    PC98_FEAT_72020          = 1 << 17  /* uPD72020 GDC */
};

static inline int
pc98_features(pc98_model_t model)
{
    switch (model) {
        case PC98_MODEL_AP2:
            return PC98_FEAT_EXT_IO | PC98_FEAT_PEGC | PC98_FEAT_ONBOARD_86 | PC98_FEAT_S3 |
                   PC98_FEAT_SDIP_CG | PC98_FEAT_MEMSW_NVR | PC98_FEAT_IEEE1284 |
                   PC98_FEAT_PEGC_PLANAR | PC98_FEAT_9821_CG | PC98_FEAT_72020;
        case PC98_MODEL_AN:
            return PC98_FEAT_EXT_IO | PC98_FEAT_PEGC | PC98_FEAT_ONBOARD_86 | PC98_FEAT_S3 |
                   PC98_FEAT_SDIP_CG | PC98_FEAT_MEMSW_NVR | PC98_FEAT_SIMM |
                   PC98_FEAT_IEEE1284 | PC98_FEAT_ECP | PC98_FEAT_RS_FIFO |
                   PC98_FEAT_PEGC_PLANAR | PC98_FEAT_9821_CG | PC98_FEAT_72020;
        case PC98_MODEL_BX4:
        case PC98_MODEL_XE10:
            return PC98_FEAT_EXT_IO | PC98_FEAT_PEGC | PC98_FEAT_GD5430 | PC98_FEAT_MBCFG |
                   PC98_FEAT_BIOS_SHADOW | PC98_FEAT_KBD_119 | PC98_FEAT_SIMM |
                   PC98_FEAT_BX4_XE10_BOARD | PC98_FEAT_IEEE1284 | PC98_FEAT_ECP |
                   PC98_FEAT_RS_FIFO | PC98_FEAT_9821_CG | PC98_FEAT_72020;
        default:
            return 0;
    }
}

static inline int
pc98_has(pc98_model_t model, int feature)
{
    return (pc98_features(model) & feature) != 0;
}

#define PC98_IPL_WINDOW_SIZE 0x18000u
#define PC98_IPL_REGION_SIZE 0x30000u

#define PC98_BX4_BANK_SIZE  0x8000u
#define PC98_BX4_BANKS_SIZE (8u * PC98_BX4_BANK_SIZE)
int      pc98_ipl_available_for_model(pc98_model_t model);
/* The caller owns the IPL and, for a banked image, the original banks. */
uint8_t *pc98_ipl_load_for_model(pc98_model_t model, uint8_t **firmware_banks);
/* The DA merged dump's C-Bus view (00000-0FFFF); NULL for split/HRC sets. */
const uint8_t *pc98_da_cbus_rom(void);
/* Exact, complete getitf98 dump; never falls back to VX firmware. */
uint8_t *pc98_bx4_banks_load(void);
/* All eight banks of the BX4/Xe10 set are present at their exact size. */
int      pc98_bx4_banks_available(void);

/* Load VX firmware. Returned IPL is heap owned.
 * Availability and loading use the same exact sizes; partial sets fail closed. */
int      pc98_rom_read_exact(const char *path, uint8_t *dst, size_t bytes);
int      pc98_rom_has_size(const char *path, size_t bytes);
int      pc98_ipl_available(void);
uint8_t *pc98_ipl_load(void);
uint32_t pc98_ipl_window_offset(uint32_t addr);
/* Logical banks 0-7 of the Ap2's 512 KiB phd0104.rom, as for the BX4. */
uint8_t *pc9821ap2_banks_load(void);

/*
 * candidates is a NULL-terminated list of relative paths, most preferred
 * first.  On success `out` receives the one that exists and 1 is returned.
 * `what` names the ROM for the log line.
 */
int pc98_rom_find(const char *const *candidates, char *out, size_t out_len,
                  const char *what);

/*
 * The same, but silent when nothing is found - for ROMs a board can do
 * without, where the caller wants to word its own message.
 */
int pc98_rom_find_quiet(const char *const *candidates, char *out,
                        size_t out_len);

#ifdef __cplusplus
}
#endif

#endif /*EMU_PC98_ROM_H*/
