/*
 * 86Box experimental NEC PC-9801 series main framework.
 *
 * VERY IMPORTANT FOR CONTRIBUTERS:
 * This is deliberately a PC-98 motherboard, not an AT with ports moved around.
 * The low I/O decoder follows the PC-9801 split-byte bus: 8259 and 8237 share
 * 00h-1fh on opposite byte lanes, the two 8255s and two 8251s are interleaved,
 * and the PIT lives on odd ports while the display/GRCG registers occupy the
 * even ports in the same 70h-7fh window.
 */
#ifndef EMU_M_PC98_H
#define EMU_M_PC98_H

#include <86box/device.h>
#include <86box/machine.h>
#include <86box/pc98_rom.h>

enum {
    PC98_FLOPPY_DENSITY_AUTO = 0,
    PC98_FLOPPY_DENSITY_HD,
    PC98_FLOPPY_DENSITY_DD
};

/* Key mapping enum */
enum {
    PC98_HOST_KEYS_NATIVE,
    PC98_HOST_KEYS_US_PC98,
    PC98_HOST_KEYS_US_PLAMO
};

/* PC-9861K RS-232C expansion board jumpers and DIP switches.  The board's
 * two channels sit on the COM2 and COM3 slots and are fitted by enabling
 * those in the Ports settings. */
// clang-format off
#define PC9861K_BAUD_SELECTION                         \
    {                                                  \
        { .description = "75 bps", .value = 75 },       \
        { .description = "150 bps", .value = 150 },     \
        { .description = "300 bps", .value = 300 },     \
        { .description = "600 bps", .value = 600 },     \
        { .description = "1200 bps", .value = 1200 },   \
        { .description = "2400 bps", .value = 2400 },   \
        { .description = "4800 bps", .value = 4800 },   \
        { .description = "9600 bps", .value = 9600 },   \
        { .description = "19200 bps", .value = 19200 }, \
        { .description = "38400 bps", .value = 38400 }, \
        { .description = "" }                           \
    }

#define PC98_PC9861K_CONFIG                                                        \
    { .name = "", .description = "PC-9861K serial board", .type = CONFIG_ADVANCED }, \
    { .name        = "pc9861k_ch2_irq",                                            \
      .description = "Channel 2 (COM2) interrupt",                                 \
      .type        = CONFIG_SELECTION,                                             \
      .default_int = 0,                                                            \
      .selection   = {                                                             \
          { .description = "INT0 (IRQ 3)", .value = 0 },                           \
          { .description = "INT1 (IRQ 5)", .value = 1 },                           \
          { .description = "INT2 (IRQ 6)", .value = 2 },                           \
          { .description = "INT3 (IRQ 9)", .value = 3 },                           \
          { .description = "" } } },                                               \
    { .name        = "pc9861k_ch2_baud",                                           \
      .description = "Channel 2 (COM2) bit rate",                                  \
      .type        = CONFIG_SELECTION,                                             \
      .default_int = 9600,                                                         \
      .selection   = PC9861K_BAUD_SELECTION },                                     \
    { .name        = "pc9861k_ch3_irq",                                            \
      .description = "Channel 3 (COM3) interrupt",                                 \
      .type        = CONFIG_SELECTION,                                             \
      .default_int = 2,                                                            \
      .selection   = {                                                             \
          { .description = "INT0 (IRQ 3)", .value = 0 },                           \
          { .description = "INT41 (IRQ 10)", .value = 1 },                         \
          { .description = "INT5 (IRQ 12)", .value = 2 },                          \
          { .description = "INT6 (IRQ 13)", .value = 3 },                          \
          { .description = "" } } },                                               \
    { .name        = "pc9861k_ch3_baud",                                           \
      .description = "Channel 3 (COM3) bit rate",                                  \
      .type        = CONFIG_SELECTION,                                             \
      .default_int = 9600,                                                         \
      .selection   = PC9861K_BAUD_SELECTION }
// clang-format on

int pc98_machine_init(const machine_t *model, pc98_model_t firmware_model);

#endif /*EMU_M_PC98_H*/
