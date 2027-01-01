/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the USRobotics Courier modem.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
#ifndef EMU_CHAR_COURIER_H
#define EMU_CHAR_COURIER_H

#include <stdint.h>

/* The ROM inside its signal processor. */
#define COURIER_ROM_DSP "roms/modem/courier/tms320c5x.bin"

/* And inside a Megahertz card's only processor, a later one. */
#define MEGAHERTZ_ROM_DSP "roms/modem/megahertz/tms320c5x.bin"

/* And beside the processors of the 1991 HST, in two chips: the low bytes and the high ones. */
#define COURIER_HST_ROM_DSP_LOW  "roms/modem/courier/dsp0529_lo.bin"
#define COURIER_HST_ROM_DSP_HIGH "roms/modem/courier/dsp0529_hi.bin"

/* The lamps, in the order of the front panel but for the last ones. */
enum {
    COURIER_LAMP_AA = 0, /* auto answer */
    COURIER_LAMP_CD,     /* carrier detect */
    COURIER_LAMP_OH,     /* off hook */
    COURIER_LAMP_RD,     /* received data */
    COURIER_LAMP_SD,     /* send data */
    COURIER_LAMP_TR,     /* data terminal ready */
    COURIER_LAMP_MR,     /* modem ready */
    COURIER_LAMP_RS,     /* request to send */
    COURIER_LAMP_CS,     /* clear to send */
    COURIER_LAMP_SYN,    /* synchronous mode */
    COURIER_LAMP_ARQ,    /* error control, or fax */
    COURIER_LAMP_NS,     /* the I-modem's: network status, */
    COURIER_LAMP_B1,     /* and its two channels */
    COURIER_LAMP_B2,
    COURIER_LAMP_HS,     /* high speed; not on the I-modem */
    COURIER_LAMP_MAX
};

/* Set while the modem is there. */
#define COURIER_LAMPS_ONLINE 0x8000
/* It has the I-modem's panel. */
#define COURIER_LAMPS_ISDN   0x10000

/* And from this bit up, how its account with a SIP server is. */
#define COURIER_LAMPS_ACCOUNT 20
enum {
    COURIER_ACCOUNT_NONE = 0, /* or it does not register */
    COURIER_ACCOUNT_TRYING,
    COURIER_ACCOUNT_REGISTERED,
    COURIER_ACCOUNT_REFUSED,
    COURIER_ACCOUNT_NO_ANSWER,
    COURIER_ACCOUNT_NO_ADDRESS /* for the server's name */
};

/* The NVR file with the settings of the built-in modem on a COM port, counting
   from 1, or of the internal one for 0. Those of the I-modem are not like the
   others', and have a file of their own. */
#define COURIER_NVR_NAME(str, port, imodem)                                                       \
    do {                                                                                          \
        if ((port) > 0)                                                                           \
            snprintf(str, sizeof(str), "courier_com%i%s.nvr", (port), (imodem) ? "_imodem" : ""); \
        else                                                                                      \
            snprintf(str, sizeof(str), "courier_isa%s.nvr", (imodem) ? "_imodem" : "");           \
    } while (0)

#ifdef __cplusplus
extern "C" {
#endif

/* The lamps of the modem on a COM port, counting from 0, as a mask of
   1 << COURIER_LAMP_*; -1 if that port has no Courier. Any thread. RD and SD
   are cleared by the call, so that a short burst is seen once. */
extern int courier_lamps_take(int port);

#ifdef EMU_CHAR_H
extern const device_t courier_isa_device;

/* Plugs the internal modem, configured by the current device, into a port that
   is not one of the user's COM ports. The port must outlive the modem. */
extern void *courier_internal_open(const device_t *info, char_port_t *port, int instance);
/* The same for the modem of a card, with the settings in the NVR file nvr_name.
   It has no lamps. NULL if there is something wrong with its ROMs. */
extern void *courier_card_open(const device_t *info, char_port_t *port, const char *nvr_name);
extern void  courier_close(void *priv);

/* The settings that a telephone line has. */
extern int courier_line_connected(const char *line);
extern int courier_line_outside(const char *line);
extern int courier_line_sip(const char *line);

/* The Megahertz PC Cards, pccard_megahertz.c. */
extern const device_t xj5560_device;
extern const device_t xj1560_device;
extern const device_t ibm56k_device;
#endif

#ifdef __cplusplus
}
#endif

enum {
    COURIER_LINE_NONE = 0,
    COURIER_LINE_LOCAL,  /* the other modems of this machine */
    COURIER_LINE_OUTSIDE, /* and the software modem */
    COURIER_LINE_SIP      /* or a SIP server */
};

/* What both kinds of Courier have in their configuration. For the software modem,
   whatever is left out here has a sensible value if it is not found. */
#define COURIER_CHECK(id, text) \
    { .name = id, .description = text, .type = CONFIG_BINARY, .default_int = 0 }

/* The versions of its firmware. The list has those whose files are there. This has to be
   the first of the settings: the modem is then only offered if there is one.

   Each is for one model of the modem, and the choice of it is that of the model too. What
   its name here starts with says which: COURIER_MODELS has those, but for the first. */
#define COURIER_MODELS \
    { { "", "20 MHz" }, { "25_", "25 MHz" }, { COURIER_IMODEM, "I-modem, for ISDN" } }
#define COURIER_IMODEM "imodem_"

#define COURIER_FIRMWARE(text, id, file)                                                       \
    { .name = text, .internal_name = id, .bios_type = BIOS_NORMAL, .files_no = 2,              \
      .size = 524288, .files = { "roms/modem/courier/" file, COURIER_ROM_DSP, "" } }

#define COURIER_FIRMWARE_IMODEM(text, id, file)                                                \
    { .name = text, .internal_name = COURIER_IMODEM id, .bios_type = BIOS_NORMAL, .files_no = 2, \
      .size = 753664, .files = { "roms/modem/courier/" file, COURIER_ROM_DSP, "" } }

#define COURIER_FIRMWARE_CONFIG                                                                \
    { .name = "firmware", .description = "Firmware", .type = CONFIG_BIOS,                      \
      .default_string = "v403",                                                                \
      .bios = { COURIER_FIRMWARE("ID_SDL 4.03 (7.4.16), V.90 and x2, 2000", "v403", "courier403.bin"),\
                COURIER_FIRMWARE("7.6.7, V.90 and x2, December 1998", "v767", "courier767.bin"),\
                COURIER_FIRMWARE("7.4.16, V.90 and x2, April 1998", "v7416", "courier7416.bin"),\
                COURIER_FIRMWARE("7.3.14, V.90 and x2, March 1998", "v7314", "courier7314.bin"),\
                COURIER_FIRMWARE("7.2.1, x2, July 1997", "v721", "courier721.bin"),            \
                COURIER_FIRMWARE("7.2.0, x2, June 1997", "v720", "courier720.bin"),            \
                COURIER_FIRMWARE("7.1.4, x2, February 1997", "v714", "courier714.bin"),        \
                COURIER_FIRMWARE("6.5.4, V.34, September 1996", "v654", "courier654.bin"),     \
                COURIER_FIRMWARE("ID_SDL 4.03 (7.4.16), V.90 and x2, 2000", "25_v403", "courier403_25.bin"),\
                COURIER_FIRMWARE("7.3.14, V.90 and x2, March 1998", "25_v7314", "courier7314_25.bin"),\
                COURIER_FIRMWARE_IMODEM("3.0.2, V.90 and x2", "v302", "imodem302.bin"),        \
                { .files_no = 0 } } }

/* And what follows it. */
#define COURIER_CONFIG(own_number)                                                             \
    COURIER_CONFIG_LINE,                                                                       \
    { .name = "direct", .description = "Processor use", .type = CONFIG_SELECTION, .default_int = 0, \
      .selection = { { .description = "Run the modem all the time", .value = 0 },              \
                     { .description = "Low: stop it when idle or connected", .value = 1 },     \
                     { .description = "" } } },                                                \
    COURIER_CONFIG_NUMBER(own_number),                                                         \
    { .name = "caller_id", .description = "Caller ID", .type = CONFIG_SELECTION, .default_int = 0, \
      .selection = { { .description = "American", .value = 0 },                                \
                     { .description = "Russian (for firmware 4.03)", .value = 1 },             \
                     { .description = "" } } },                                                \
    COURIER_CONFIG_SWITCHES,                                                                   \
    COURIER_CONFIG_CALLS

#define COURIER_CONFIG_SWITCHES                                                                \
    { .name = "", .description = "Option switches", .type = CONFIG_GROUP },                    \
    COURIER_CHECK("sw_dtr", "Ignore DTR"),                                                     \
    COURIER_CHECK("sw_noanswer", "Do not answer calls"),                                       \
    COURIER_CHECK("sw_noecho", "Do not echo commands"),                                        \
    COURIER_CHECK("sw_numeric", "Result codes as numbers"),                                    \
    COURIER_CHECK("sw_quiet", "No result codes"),                                              \
    COURIER_CHECK("sw_quietanswer", "No result codes when answering"),                         \
    COURIER_CHECK("sw_escape", "+++ does not hang up"),                                        \
    COURIER_CHECK("sw_factory", "Start with factory settings"),                                \
    COURIER_CHECK("sw_dumb", "Ignore AT commands"),                                            \
    COURIER_CHECK("sw_carrier", "Always show a carrier")

/* The parts that any modem has, whatever the model. */
#define COURIER_CONFIG_LINE                                                                    \
    { .name = "line", .description = "Telephone line", .type = CONFIG_SELECTION, .default_int = COURIER_LINE_LOCAL, \
      .selection = { { .description = "Not connected", .value = COURIER_LINE_NONE },           \
                     { .description = "Local exchange", .value = COURIER_LINE_LOCAL },         \
                     { .description = "Local exchange, internet and Telnet", .value = COURIER_LINE_OUTSIDE }, \
                     { .description = "Local exchange and SIP", .value = COURIER_LINE_SIP },   \
                     { .description = "" } } }

/* In the order of the library's COURIER_CABLE_*. */
#define COURIER_CONFIG_CABLE                                                                   \
    { .name = "cable", .description = "Cellular telephone", .type = CONFIG_SELECTION, .default_int = 0, \
      .selection = { { .description = "None: use the telephone line", .value = 0 },            \
                     { .description = "Motorola", .value = 1 },                                \
                     { .description = "Nokia", .value = 2 },                                   \
                     { .description = "Ericsson", .value = 3 },                                \
                     { .description = "" } } }

#define COURIER_CONFIG_NUMBER(own_number)                                                      \
    { .name = "number", .description = "Own telephone number", .type = CONFIG_STRING,          \
      .default_string = own_number }

/* This is the last of them. */
#define COURIER_CONFIG_CALLS                                                                   \
    { .name = "", .description = "Other 86Box machines", .type = CONFIG_GROUP,                 \
      .depends_on = "line", .applies = courier_line_connected },                                  \
    { .name = "others", .description = "Calls to and from", .type = CONFIG_SELECTION, .default_int = 0, \
      .selection = { { .description = "None", .value = 0 },                                    \
                     { .description = "Machines on this computer", .value = 1 },               \
                     { .description = "Machines on the network", .value = 2 },                 \
                     { .description = "" } } },                                                \
    { .name = "other_hosts", .description = "Addresses of other computers", .type = CONFIG_STRING, \
      .default_string = "" },                                                                  \
    { .name = "", .description = "Internet and Telnet", .type = CONFIG_GROUP,                  \
      .depends_on = "line", .applies = courier_line_outside },                                    \
    { .name = "internet_number", .description = "Internet telephone number", .type = CONFIG_STRING, \
      .default_string = "5551234" },                                                           \
    { .name = "connection_type", .description = "Connection type", .type = CONFIG_SELECTION,   \
      .default_int = MODEM_TYPE_PPP,                                                           \
      .selection = { { .description = "PPP", .value = MODEM_TYPE_PPP },                        \
                     { .description = "SLIP", .value = MODEM_TYPE_SLIP },                      \
                     { .description = "CSLIP", .value = MODEM_TYPE_CSLIP },                    \
                     { .description = "" } } },                                                \
    { .name = "username", .description = "Username", .type = CONFIG_STRING, .default_string = "" }, \
    { .name = "password", .description = "Password", .type = CONFIG_STRING, .default_string = "" }, \
    { .name = "modem_standard", .description = "Other end", .type = CONFIG_SELECTION,          \
      .default_int = MODEM_SOUND_STD_V90,                                                      \
      .selection = { { .description = "V.90 (56000 bps)", .value = MODEM_SOUND_STD_V90 },      \
                     { .description = "x2 (56000 bps)", .value = MODEM_SOUND_STD_X2 },         \
                     { .description = "V.34 (33600 bps)", .value = MODEM_SOUND_STD_V34 },      \
                     { .description = "" } } },                                                \
    { .name = "phonebook_file", .description = "Phonebook file", .type = CONFIG_FNAME,         \
      .file_filter = "Text files (*.txt)|*.txt" },                                             \
    { .name = "listen_port", .description = "Answer calls on TCP port", .type = CONFIG_SPINNER, \
      .default_int = 0, .spinner = { .min = 0, .max = 32767, .step = 1 } },                    \
    COURIER_CHECK("telnet_mode", "Telnet protocol"),                                           \
    { .name = "", .description = "SIP", .type = CONFIG_GROUP,                                  \
      .depends_on = "line", .applies = courier_line_sip },                                        \
    { .name = "sip_server", .description = "Server", .type = CONFIG_STRING, .default_string = "" }, \
    { .name = "sip_user", .description = "User name", .type = CONFIG_STRING, .default_string = "" }, \
    { .name = "sip_password", .description = "Password", .type = CONFIG_STRING, .default_string = "" }, \
    { .name = "sip_law", .description = "Sound coding", .type = CONFIG_SELECTION, .default_int = 0, \
      .selection = { { .description = "\xC2\xB5-law (America, Japan)", .value = 0 },           \
                     { .description = "A-law (elsewhere)", .value = 1 },                       \
                     { .description = "" } } },                                                \
    { .name = "sip_port", .description = "Own UDP port (0: any)", .type = CONFIG_SPINNER,      \
      .default_int = 0, .spinner = { .min = 0, .max = 65535, .step = 1 } },                    \
    { .name = "", .description = "", .type = CONFIG_END }

#endif /*EMU_CHAR_COURIER_H*/
