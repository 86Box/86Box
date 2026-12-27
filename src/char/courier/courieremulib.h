/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the interface of the library that runs it.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
/* courieremulib - a USRobotics Courier, running its own firmware.
 *
 * The library is the modem's board and nothing else: no threads, no files, no
 * clock of its own. The host gives it a ROM and settings, moves the serial
 * cable's signals in and out, and calls courier_run() to let time pass. */
#ifndef COURIEREMULIB_H
#define COURIEREMULIB_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct courier_modem courier_t;

#define COURIER_ROM_SIZE      0x80000u
#define COURIER_DSP_ROM_SIZE  0x4000u
#define COURIER_SETTINGS_SIZE 512u

/* The four-bit board strap. The firmware calls 7 and 11 external too, but
 * USRobotics' updates are only for 2, 9, 12 and 13. */
#define COURIER_BOARD_INTERNAL 2
#define COURIER_BOARD_EXTERNAL 13

/* Signals from the computer. */
#define COURIER_DTR 0x01
#define COURIER_RTS 0x02

/* Front-panel lamps, as courier_lamps() reports them. CS and CD follow the
 * cable's CTS and carrier detect: hold back data while CS is out. */
#define COURIER_LAMP_AA  0x01
#define COURIER_LAMP_CD  0x02
#define COURIER_LAMP_OH  0x04
#define COURIER_LAMP_MR  0x08
#define COURIER_LAMP_CS  0x10
#define COURIER_LAMP_SYN 0x20
#define COURIER_LAMP_ARQ 0x40

/* `rom` is the whole 512 KiB flash; `settings` the 512-byte EEPROM, or NULL
 * for a new modem's. `dsp_rom` is the 16 KiB ROM inside the signal processor,
 * low byte first; without it, NULL, the modem answers commands but cannot use
 * the line. All are copied. NULL if the ROM is not a Courier's,
 * or the other is not one of these, as when its bytes are the wrong way round. */
courier_t *courier_new(const uint8_t *rom, size_t rom_size,
                       const uint8_t *dsp_rom, size_t dsp_rom_size,
                       const uint8_t *settings, int board_id);
/* The model a ROM is for, which courier_new() makes; -1 if it is not one of these. */
#define COURIER_MODEL_20MHZ 0
/* A faster 80186. Its codec is a TLC320AC03, which is run as the 20 MHz model's
 * AC01: V.90 connects some 4000 to 6000 bit/s lower than on that model. */
#define COURIER_MODEL_25MHZ 1
int        courier_rom_model(const uint8_t *rom, size_t rom_size);
/* The countries that its firmware can be set for, by the number COUNTRY has in
 * the settings: 0, US/Canada, and up. -1 from the first that there is not. The
 * versions before 7.4.16 have others too, but obey no command there, so that
 * only 0 is given for them. */
#define COURIER_COUNTRY_LENGTH 16
int        courier_rom_country(const uint8_t *rom, size_t rom_size, int country, char name[COURIER_COUNTRY_LENGTH + 1]);
void       courier_free(courier_t *modem);
void       courier_reset(courier_t *modem);

/* Option switches, as a mask of those that are closed. The firmware reads them
 * when it starts, so set them and then reset. */
#define COURIER_SWITCH_RESULT_CODES   0x01 /* ATQ0; ATQ1 when open */
#define COURIER_SWITCH_NUMERIC        0x02 /* ATV0 */
#define COURIER_SWITCH_NO_AUTO_ANSWER 0x04 /* ATS0=0, whatever is stored */
#define COURIER_SWITCH_NO_ECHO        0x08 /* ATE0 */
#define COURIER_SWITCH_QUIET_ANSWER   0x10 /* ATQ2 */
#define COURIER_SWITCH_ESCAPE         0x20 /* ATS14=0: +++ does not hang up */
#define COURIER_SWITCH_COMMANDS       0x40 /* obeys AT commands; takes none when open */
#define COURIER_SWITCH_DTR_OVERRIDE   0x100 /* AT&D0 */
#define COURIER_SWITCH_FACTORY        0x80 /* start from AT&F0, not what is stored */
#define COURIER_SWITCH_CARRIER_OVERRIDE 0x200 /* AT&C0 */
#define COURIER_SWITCHES_DEFAULT      (COURIER_SWITCH_RESULT_CODES | COURIER_SWITCH_COMMANDS)
void courier_set_switches(courier_t *modem, unsigned switches);

/* Let this much of the modem's time pass. */
void courier_run(courier_t *modem, uint32_t microseconds);

/* The serial cable. The modem finds the speed and format from the line itself,
 * so what it hears is the computer's real speed. */
void courier_set_line(courier_t *modem, uint32_t baud, int data_bits,
                      int parity /* 'N', 'E', 'O' */, int stop_bits);
void courier_set_signals(courier_t *modem, unsigned mask);
/* Signals to the computer. DSR is inferred from the firmware, not traced on a
 * board. */
#define COURIER_CTS 0x10
#define COURIER_DSR 0x20
#define COURIER_DCD 0x80
unsigned courier_status(const courier_t *modem);
/* Both return how many bytes were taken or given. */
size_t courier_write(courier_t *modem, const uint8_t *data, size_t size);
size_t courier_read(courier_t *modem, uint8_t *data, size_t size);

/* The telephone line and the speaker, as 16-bit samples at 8000 Hz. Each
 * millisecond of courier_run() takes eight samples from the line, silence if
 * there are none, and gives eight to each output. About a second is kept. */
#define COURIER_LINE_RATE 8000
size_t courier_line_write(courier_t *modem, const int16_t *samples, size_t count);
size_t courier_line_read(courier_t *modem, int16_t *samples, size_t count);
size_t courier_speaker_read(courier_t *modem, int16_t *samples, size_t count);
int    courier_off_hook(const courier_t *modem);
void   courier_set_ring(courier_t *modem, int ringing);

unsigned courier_lamps(const courier_t *modem);

/* The settings EEPROM as it is now; the host decides when to save it. */
const uint8_t *courier_settings(const courier_t *modem);

/* The flash as it is now, of the size given to courier_new(). The modem rewrites
 * it when it is sent new firmware. `changes`, if not NULL, gets a number that
 * goes up when it does. Save it only when that has been still for a few seconds:
 * until then the firmware is not all there. */
const uint8_t *courier_rom(const courier_t *modem, uint64_t *changes);

/* Reading and changing a settings image without running the modem. `name` is an
 * AT command that AT&W saves: B F L M X &A &B &G &H &I &K &L &M &N &P &R &S &T
 * &U &Y (&T is 4 or 5), an S register as S0, or P for pulse dialling, 0 or 1.
 * They return -1 for a name that is not stored or a value that does not fit.
 * E, Q, V and &D are not stored: the option switches set them.
 *   FEATURES is what the modem was sold with, the sum of those below; it takes
 * effect when the modem next starts.
 *   COUNTRY, likewise, is a number of courier_rom_country(). Nothing here checks
 * that the firmware has it, and one without it does not obey commands. */
#define COURIER_FEATURE_FAX   0x02
#define COURIER_FEATURE_TERBO 0x04 /* V.32terbo */
#define COURIER_FEATURE_V90   0x10 /* and x2; 7.4.16, 7.6.7 and 4.03 have both without it */
void courier_settings_factory(uint8_t *settings);
int  courier_settings_valid(const uint8_t *settings);
int  courier_settings_get(const uint8_t *settings, const char *name);
int  courier_settings_set(uint8_t *settings, const char *name, int value);
/* COUNTRY, with the times for dialling that this firmware has for it, S6, S7, S8
 * and S11, and the level, S39: with those of US/Canada it does not find the dial
 * tone as Germany, or sends too loud.
 * AT&F1 loads what else is different. -1 if it does not have that country. */
int  courier_settings_set_country(uint8_t *settings, const uint8_t *rom, size_t rom_size, int country);
/* The stored telephone numbers, AT&Z0 to AT&Z5: digits and * # , ; ! @ - ( ) /
 * P R T W. Setting fails, with -1, on anything else or if it is too long. */
#define COURIER_PHONES       6
#define COURIER_PHONE_LENGTH 36
void courier_settings_get_phone(const uint8_t *settings, int slot, char number[COURIER_PHONE_LENGTH + 1]);
int  courier_settings_set_phone(uint8_t *settings, int slot, const char *number);

/* For tests and debugging. */
typedef struct {
    uint64_t cycles, instructions, interrupts[32], faults;
    uint32_t cs, ip;
    uint32_t dsp_pc, codec_rate;
    uint64_t dsp_instructions;
    uint64_t dsp_faults; /* opcodes that do not exist: it stops until it is reset */
} courier_stats_t;
void courier_stats(const courier_t *modem, courier_stats_t *stats);
uint8_t courier_peek(const courier_t *modem, uint32_t address);

#ifdef __cplusplus
}
#endif
#endif
