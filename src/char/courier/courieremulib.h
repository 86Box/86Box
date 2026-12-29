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
#define COURIER_V92_ROM_SIZE     0x100000u /* the whole flash */
/* 3453B/C and C. Early 3453B (2.1.1, 2.2.05) needs its own mask ROM
 * of COURIER_DSP_ROM_SIZE bytes, not the 403's ROM of the same size. */
#define COURIER_V92_DSP_ROM_SIZE 0x2000u
#define COURIER_SETTINGS_SIZE 512u
#define COURIER_V92_SETTINGS_SIZE 0x4000u /* a part of that flash */
#define COURIER_IMODEM_ROM_SIZE      0xb8000u /* the firmware, from 40000h: what an update has */
#define COURIER_IMODEM_SETTINGS_SIZE 0x8000u  /* the rest of its flash, which an update leaves alone */

/* A whole flash, or as much of it as a file has, and the settings block in it. */
#define COURIER_MEGAHERTZ_ROM_SIZE      0x80000u
#define COURIER_XJ1560_ROM_SIZE         0x40000u
#define COURIER_MEGAHERTZ_SETTINGS_SIZE 0x2000u /* of either */

/* The Courier HST Dual Standard of 1991. */
#define COURIER_HST_ROM_SIZE      0x10000u
#define COURIER_HST_DSP_ROM_SIZE  0x20000u /* its DSP's two chips as one: a byte of LO, a byte of HI, and so on */
#define COURIER_HST_SETTINGS_SIZE 520u     /* and eight bytes that are its I/O processor's version */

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
/* The I-modem's own: the network, and its two channels. SYN is not known there. */
#define COURIER_LAMP_NS  0x080
#define COURIER_LAMP_B1  0x100
#define COURIER_LAMP_B2  0x200
/* High speed, 4800 or more: of the last call too, until the next one connects.
 * Not on the I-modem. */
#define COURIER_LAMP_HS  0x400

/* `rom` is the whole flash and `settings` the settings EEPROM, or NULL for a new
 * modem's. In a V.92 modem they are a part of the flash; there, NULL keeps the
 * ones in `rom` if it has any. `dsp_rom` is the ROM inside the signal processor,
 * low byte first; without it, NULL, the modem answers commands but cannot use
 * the line, and a V.92 modem or an I-modem does not start, so it is refused. All
 * are copied. An I-modem has no `board_id`. NULL if the ROM is not a Courier's, or the other is not one of these, as when its bytes are the wrong way round. */
courier_t *courier_new(const uint8_t *rom, size_t rom_size,
                       const uint8_t *dsp_rom, size_t dsp_rom_size,
                       const uint8_t *settings, int board_id);
/* The model a ROM is for, which courier_new() makes; -1 if it is not one of these. */
#define COURIER_MODEL_20MHZ 0
/* A faster 80186. Its codec is a TLC320AC03, which is run as the 20 MHz model's
 * AC01: V.90 connects some 4000 to 6000 bit/s lower than on that model. */
#define COURIER_MODEL_25MHZ 1
/* The 3453 boards, with V.92. */
#define COURIER_MODEL_V92   2
/* The I-modem, on an ISDN line. It has no telephone line, so that
 * courier_line_*(), courier_speaker_read() and courier_set_ring() do nothing with
 * it. Of the option switches it has COMMANDS and FACTORY. Of its settings
 * courier_settings_get() and the like have only COUNTRY and *W, the kind of exchange: 0
 * AT&T 5ESS, 1 DMS-100, 2 National ISDN-1, as in a new modem, 3 National ISDN-2, 4 ETSI
 * NET3, 5 Germany's 1TR6 and 6 France's VNx. With 4 and up it makes no call in the first
 * country, US/Canada. The network here does not speak 1TR6. For the rest use commands. */
#define COURIER_MODEL_IMODEM 3
/* The 3Com/Megahertz XJ5560, a PC Card modem with V.34 and x2 (firmware TC110), and
 * V.90 too (TC204, TC206). One processor does it all, of which `dsp_rom` is the early
 * 3453B's ROM. It has no option switches and of the lamps only OH, CS and CD.
 * courier_rom() has COURIER_MEGAHERTZ_ROM_SIZE bytes, however many courier_new() was
 * given. Of its settings the functions below know only courier_settings_factory(). */
#define COURIER_MODEL_MEGAHERTZ 4
/* The XJ1560, an earlier card with x2 (firmware TB01R). The same, but courier_rom() has
 * COURIER_XJ1560_ROM_SIZE bytes. */
#define COURIER_MODEL_XJ1560 5
/* The Courier HST Dual Standard of 1991, an external modem: HST and V.32bis to 14400,
 * the older ones. It finds the computer's speed up to 38400 and no higher. It has no
 * board_id, and of its settings the library knows only the factory's. */
#define COURIER_MODEL_HST 6
int        courier_rom_model(const uint8_t *rom, size_t rom_size);
/* Whether an I-modem's firmware agrees with the CRC at its end. After an update that
 * was broken off it does not, and as the loader that would wait for another is not in
 * the ROM, the modem does not start again: go back to the firmware from before it. */
int        courier_rom_whole(const uint8_t *rom, size_t rom_size);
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
/* Both return how many bytes were taken or given. Give no more than the serial port has
 * time for: what waits here goes on after the modem has dropped CTS, and can be lost. */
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

/* The XJ5560's cable to a cellular telephone, which may come and go at any time. The
 * modem says whose it is and takes up ETC, its protocol for such calls. While it is in,
 * courier_line_*() is the telephone's sound and courier_off_hook() stays 0: the host is
 * the telephone, and begins and ends the call itself. It hears the number as tones. What
 * the modem and the telephone tell each other on the cable's other wires is not done, and
 * the modem does without. TEST is the factory's cable, with which it stays on the
 * telephone line. -1 if the modem has no socket for one. */
#define COURIER_CABLE_NONE     0
#define COURIER_CABLE_MOTOROLA 1
#define COURIER_CABLE_NOKIA    2
#define COURIER_CABLE_ERICSSON 3
#define COURIER_CABLE_TEST     4
int    courier_set_cable(courier_t *modem, int cable);

/* The I-modem's ISDN line, of which the host is the network. The library has the D
 * channel, and the host only the calls: one at a time, and nothing with the other
 * models. The line comes up 0.8 s after the modem starts. */
#define COURIER_CALL_NONE       0
#define COURIER_CALL_OFFERED    1 /* to the modem, which has yet to say anything */
#define COURIER_CALL_RINGING    2
#define COURIER_CALL_DIALLED    3 /* by the modem: answer or clear it */
#define COURIER_CALL_CONNECTING 4
#define COURIER_CALL_ACTIVE     5
#define COURIER_CALL_CLEARING   6
#define COURIER_BEARER_SPEECH   0x00
#define COURIER_BEARER_DATA     0x08
#define COURIER_BEARER_DATA_56K 0x09
#define COURIER_BEARER_AUDIO    0x10 /* a modem's call, and from the telephone network */
typedef struct {
    char number[33]; /* that is called */
    unsigned bearer;
    unsigned cause;  /* of Q.850, why it ended: 16 normally, 17 busy */
    /* What the caller will use the channel for, as its Q.931 element has it. Take
     * it from the caller to the called: for V.120 or V.110 an I-modem has to have it. */
    uint8_t compatibility[16];
    size_t compatibility_size;
} courier_isdn_call_t;
/* Returns the state, and in `call`, if not NULL, what is known of the call. That
 * stays when it has ended, until the next. */
int  courier_isdn_call(courier_t *modem, courier_isdn_call_t *call);
/* Call the modem, `from` a number or NULL. `cause` is not used. It refuses, with 88,
 * a `number` that is not its own, which AT*P1= and AT*P2= give it; with an empty one
 * the call is for what it has stored of AT*P2=. -1 if it has a call or the line is not up. */
int  courier_isdn_offer(courier_t *modem, const char *from, const courier_isdn_call_t *call);
/* The far end rings, or answers, for the call the modem has made, or ends or refuses
 * any. After a refusal it dials once or twice more, as a modem's call at the last, before it says
 * so. It says RINGING for the first of these, but not with 1TR6. */
void courier_isdn_ringing(courier_t *modem);
void courier_isdn_answer(courier_t *modem);
void courier_isdn_clear(courier_t *modem, unsigned cause);
/* The call's channel, 8000 octets a second each way while it is active, FFh if there
 * are none. The first bit on the line is the highest. About a second is kept.
 * In a speech or audio call they are A-law, or mu-law for a modem that is on that by
 * AT*W=2U. It does not say so in its calls, and refuses one that does. By G.711 the
 * mu-law side converts between the two, but never the octets of a data call. 32767 on
 * courier_line_*() is 5.54 dB above the largest of either. */
size_t courier_isdn_write(courier_t *modem, const uint8_t *octets, size_t count);
size_t courier_isdn_read(courier_t *modem, uint8_t *octets, size_t count);

unsigned courier_lamps(const courier_t *modem);

/* The settings as they are now, of the size below; the host decides when to save
 * them. */
const uint8_t *courier_settings(const courier_t *modem);

size_t courier_settings_size(int model);

/* The flash as it is now, of the size given to courier_new(). The modem rewrites
 * it when it is sent new firmware. `changes`, if not NULL, gets a number that
 * goes up when it does, but not for the settings. Save it only when that has
 * been still for a few seconds: until then the firmware is not all there. */
const uint8_t *courier_rom(const courier_t *modem, uint64_t *changes);

/* Reading and changing a settings image without running the modem. `size` says
 * which model it is for, and nothing is done if it is of none. `name` is an
 * AT command that AT&W saves: B F L M X &A &B &G &H &I &K &L &M &N &P &R &S &T
 * &U &Y (&T is 4 or 5), an S register as S0, or P for pulse dialling, 0 or 1.
 * They return -1 for a name that is not stored or a value that does not fit.
 * E, Q, V and &D are not stored: the option switches set them.
 *   FEATURES is what the modem was sold with, the sum of those below; it takes
 * effect when the modem next starts.
 *   COUNTRY, likewise, is a number of courier_rom_country(). Nothing here checks
 * that the firmware has it, and one without it does not obey commands. */
#define COURIER_FEATURE_FAX   0x02
#define COURIER_FEATURE_TERBO 0x04 /* V.32terbo; the V.92 model has it without this too */
#define COURIER_FEATURE_V90   0x10 /* and x2; 7.4.16, 7.6.7 and 4.03 have both without it */
void courier_settings_factory(uint8_t *settings, size_t size);
int  courier_settings_valid(const uint8_t *settings, size_t size);
int  courier_settings_get(const uint8_t *settings, size_t size, const char *name);
int  courier_settings_set(uint8_t *settings, size_t size, const char *name, int value);
/* COUNTRY, with the times for dialling that this firmware has for it, S6, S7, S8
 * and S11, and the level, S39: with those of US/Canada it does not find the dial
 * tone as Germany, or sends too loud. The I-modem needs only COUNTRY.
 * AT&F1 loads what else is different. -1 if it does not have that country. */
int  courier_settings_set_country(uint8_t *settings, size_t size, const uint8_t *rom, size_t rom_size, int country);
/* The stored telephone numbers, AT&Z0 to AT&Z5: digits and * # , ; ! @ - ( ) /
 * P R T W. Setting fails, with -1, on anything else or if it is too long. */
#define COURIER_PHONES       6
#define COURIER_PHONE_LENGTH 36
void courier_settings_get_phone(const uint8_t *settings, size_t size, int slot, char number[COURIER_PHONE_LENGTH + 1]);
int  courier_settings_set_phone(uint8_t *settings, size_t size, int slot, const char *number);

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
