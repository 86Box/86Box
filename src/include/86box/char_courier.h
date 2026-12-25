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

#define COURIER_DEFAULT_HOST "127.0.0.1"
#define COURIER_DEFAULT_PORT 3368

/* The front panel, left to right. HS is left out: which output of the
   modem's board drives it is not known. */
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
    COURIER_LAMP_MAX
};

/* Set while the modem is there, and for one that is run by CourierEmu. */
#define COURIER_LAMPS_ONLINE 0x8000
#define COURIER_LAMPS_LINK   0x10000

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
   from 1, or of the internal one for 0. */
#define COURIER_NVR_NAME(str, port)                             \
    do {                                                        \
        if ((port) > 0)                                         \
            snprintf(str, sizeof(str), "courier_com%i.nvr", (port)); \
        else                                                    \
            snprintf(str, sizeof(str), "courier_isa.nvr");      \
    } while (0)

#ifdef __cplusplus
extern "C" {
#endif

/* The lamps of the modem on a COM port, counting from 0, as a mask of
   1 << COURIER_LAMP_*; -1 if that port has no Courier. Any thread. RD and SD
   are cleared by the call, so that a short burst is seen once. */
extern int courier_lamps_take(int port);

#ifdef EMU_CHAR_H
/* Plugs the internal modem, configured by the current device, into a port that
   is not one of the user's COM ports. The port must outlive the modem. */
extern void *courier_internal_open(char_port_t *port, int instance);
extern void  courier_close(void *priv);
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

#define COURIER_CONFIG(own_number)                                                             \
    { .name = "link", .description = "Run by", .type = CONFIG_SELECTION, .default_int = 0,     \
      .selection = { { .description = "86Box", .value = 0 },                                   \
                     { .description = "CourierEmu, over a network", .value = 1 },              \
                     { .description = "" } } },                                                \
    { .name = "line", .description = "Telephone line", .type = CONFIG_SELECTION, .default_int = COURIER_LINE_LOCAL, \
      .selection = { { .description = "Not connected", .value = COURIER_LINE_NONE },           \
                     { .description = "Local exchange", .value = COURIER_LINE_LOCAL },         \
                     { .description = "Local exchange, internet and Telnet", .value = COURIER_LINE_OUTSIDE }, \
                     { .description = "Local exchange and SIP", .value = COURIER_LINE_SIP },   \
                     { .description = "" } } },                                                \
    { .name = "direct", .description = "Processor use", .type = CONFIG_SELECTION, .default_int = 0, \
      .selection = { { .description = "Run the modem all the time", .value = 0 },              \
                     { .description = "Low: stop it when idle or connected", .value = 1 },     \
                     { .description = "" } } },                                                \
    { .name = "number", .description = "Own telephone number", .type = CONFIG_STRING,          \
      .default_string = own_number },                                                          \
    { .name = "", .description = "Option switches", .type = CONFIG_GROUP },                    \
    COURIER_CHECK("sw_dtr", "Ignore DTR"),                                                     \
    COURIER_CHECK("sw_noanswer", "Do not answer calls"),                                       \
    COURIER_CHECK("sw_noecho", "Do not echo commands"),                                        \
    COURIER_CHECK("sw_numeric", "Result codes as numbers"),                                    \
    COURIER_CHECK("sw_quiet", "No result codes"),                                              \
    COURIER_CHECK("sw_quietanswer", "No result codes when answering"),                         \
    COURIER_CHECK("sw_factory", "Start with factory settings"),                                \
    { .name = "", .description = "Other 86Box machines", .type = CONFIG_GROUP },               \
    { .name = "others", .description = "Calls to and from", .type = CONFIG_SELECTION, .default_int = 0, \
      .selection = { { .description = "None", .value = 0 },                                    \
                     { .description = "Machines on this computer", .value = 1 },               \
                     { .description = "Machines on the network", .value = 2 },                 \
                     { .description = "" } } },                                                \
    { .name = "other_hosts", .description = "Addresses of other computers", .type = CONFIG_STRING, \
      .default_string = "" },                                                                  \
    { .name = "", .description = "Internet and Telnet", .type = CONFIG_GROUP },                \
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
    { .name = "", .description = "SIP", .type = CONFIG_GROUP },                                \
    { .name = "sip_server", .description = "Server", .type = CONFIG_STRING, .default_string = "" }, \
    { .name = "sip_user", .description = "User name", .type = CONFIG_STRING, .default_string = "" }, \
    { .name = "sip_password", .description = "Password", .type = CONFIG_STRING, .default_string = "" }, \
    { .name = "sip_law", .description = "Sound coding", .type = CONFIG_SELECTION, .default_int = 0, \
      .selection = { { .description = "\xC2\xB5-law (America, Japan)", .value = 0 },           \
                     { .description = "A-law (elsewhere)", .value = 1 },                       \
                     { .description = "" } } },                                                \
    { .name = "sip_port", .description = "Own UDP port (0: any)", .type = CONFIG_SPINNER,      \
      .default_int = 0, .spinner = { .min = 0, .max = 65535, .step = 1 } },                    \
    { .name = "", .description = "CourierEmu", .type = CONFIG_GROUP },                         \
    { .name = "host", .description = "Host", .type = CONFIG_STRING,                            \
      .default_string = COURIER_DEFAULT_HOST },                                                \
    { .name = "port", .description = "Port", .type = CONFIG_SPINNER,                           \
      .default_int = COURIER_DEFAULT_PORT, .spinner = { .min = 1, .max = 32767, .step = 1 } }, \
    { .name = "", .description = "", .type = CONFIG_END }

#endif /*EMU_CHAR_COURIER_H*/
