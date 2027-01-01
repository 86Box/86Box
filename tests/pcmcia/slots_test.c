/*
 * 86Box       The PC Card slots (src/pcmcia/pcmcia.c) against fake cards:
 *             hot-plug requests as the PC Card icon and the PCMCIA settings
 *             make them, carried out by the controller's poll -- a card put
 *             in, taken out, swapped for another, and put in again with new
 *             settings (out, the socket empty for a while, then in).
 *
 *             No test framework; returns non-zero on failure.
 *
 * Authors:    Marcos Alves
 *
 *             Copyright 2026 Marcos Alves.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/thread.h>
#include <86box/timer.h>
#include <86box/network.h>
#include <86box/scsi.h>
#include <86box/machine.h>
#include <86box/pcmcia.h>
#include <86box/plat_unused.h>

static int checks, failures;
#define CHECK(c, ...)                                     \
    do {                                                  \
        checks++;                                         \
        if (!(c)) {                                       \
            failures++;                                   \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);   \
            printf(__VA_ARGS__);                          \
            printf("\n");                                 \
        }                                                 \
    } while (0)

/* ---- the platform ---------------------------------------------------- */

void pclog_ex(UNUSED(const char *f), UNUSED(va_list a)) { }
void pclog(UNUSED(const char *f), ...) { }

void *
device_add(const device_t *d)
{
    return d->init(d);
}

static int context_inst;
void device_context_inst(UNUSED(const device_t *dev), int inst) { context_inst = inst; }
void device_context_restore(void) { context_inst = 0; }
int  device_available(UNUSED(const device_t *dev)) { return 1; }
int  device_has_config(const device_t *dev) { return dev->config != NULL; }
const char *device_get_internal_name(const device_t *dev) { return dev->internal_name; }

/* The controller: pcmcia_controller_add() makes the chosen one, once. */
static int  controllers;
int         pcmcia_controller_present(void) { return controllers > 0; }
/* The sockets the controllers have: 4 with a second one (a docking station's). */
static int  sockets = 2;
/* A CardBus controller owns the second pair only (the docked 380D's PCI1131). */
int         pcmcia_socket_is_cardbus(int socket) { return (socket >= 2) && (sockets > 2); }
int         pcmcia_socket_count(void) { return sockets; }
static void *controller_init(UNUSED(const device_t *info)) { controllers++; return &controllers; }
const device_t pcic_pd6722_device = { .name = "PD6722", .internal_name = "pcic_pd6722", .init = controller_init };
const device_t pcic_vg469_device  = { .name = "VG-469", .internal_name = "pcic_vg469", .init = controller_init };
const device_t pcic_pd6729_device = { .name = "PD6729", .internal_name = "pcic_pd6729", .init = controller_init };
const device_t pcic_pci1131_device = { .name = "PCI1131", .internal_name = "pcic_pci1131", .init = controller_init };

/* The machine: one with its own controller, docked or not. */
int         machine;
static int  docked;
static const device_t *internal_controller;
const device_t *machine_get_pcmcia_device(UNUSED(int m)) { return internal_controller; }
int         machine_has_pcmcia_dock(UNUSED(int m)) { return docked; }

uint8_t scsi_get_bus(void) { return 2; }
mutex_t *thread_create_mutex(void) { return NULL; }
int thread_wait_mutex(UNUSED(mutex_t *mutex)) { return 0; }
int thread_release_mutex(UNUSED(mutex_t *mutex)) { return 0; }
int ide_cf_image_valid(UNUSED(const char *fn)) { return 1; }

netcard_conf_t net_cards_conf[NET_CONF_MAX];
uint16_t       net_card_current;
netcard_t *network_attach(UNUSED(void *card_drv), UNUSED(uint8_t *mac), UNUSED(NETRXCB rx), UNUSED(NETSETLINKSTATE s)) { return NULL; }

/* ---- the cards: each open one is a socket's, made with its instance -- */

static int opened[PCMCIA_SOCKETS], closed[PCMCIA_SOCKETS];
static int live[PCMCIA_SOCKETS];   /* the type each socket's open card is, 0: none */

typedef struct fake_t {
    int socket;
    int type;
} fake_t;

static void *
fake_init(const device_t *info)
{
    fake_t *f = calloc(1, sizeof(fake_t));

    f->socket = context_inst - 1;
    f->type   = (int) info->local;
    opened[f->socket]++;
    live[f->socket] = f->type;
    return f;
}

static void
fake_close(void *priv)
{
    fake_t *f = (fake_t *) priv;

    closed[f->socket]++;
    live[f->socket] = 0;
    free(f);
}

#define FAKE(n, t) \
    const device_t n = { .name = #n, .internal_name = #n, .local = t, .init = fake_init, .close = fake_close }

/* In pcmcia.c's list order: 1 3C589D, 2 TE100, 3 APA-1460. */
const device_t device_none = { .name = "None", .internal_name = "none" };
const device_t device_internal = { .name = "Internal", .internal_name = "internal" };
FAKE(threec589d_device, 1);
FAKE(te100pc16_device, 2);
FAKE(apa1460_device, 3);
FAKE(pccard_cf_device, 4);
FAKE(rtl8139c_plus_cardbus_device, 5);
FAKE(usb_belkin_f5u022_device, 6);
FAKE(xj5560_device, 7);
FAKE(xj1560_device, 8);
FAKE(ibm56k_device, 9);

static void
poll(int n)
{
    while (n--)
        pcmcia_slots_poll();
}

#define SWAP_POLLS 200   /* as pcmcia.c */

int
main(void)
{
    pcmcia_cf_config_init();
    /* A hard reset: a 3C589D in A, B empty. */
    pcmcia_controller_type = pcmcia_controller_get_from_internal_name("pcic_pd6722");
    pcmcia_card_type[0]    = 1;
    pcmcia_card_type[1]    = 0;
    pcmcia_reset();
    pcmcia_controller_add();   /* an I/O board asking for it too */
    CHECK(controllers == 1, "one controller (%d)", controllers);
    CHECK(pcmcia_slots_active(), "the slots run after the reset");
    CHECK((live[0] == 1) && (opened[0] == 1), "the 3C589D is in A (live %d, opened %d)", live[0], opened[0]);
    CHECK((live[1] == 0) && (opened[1] == 0), "B is empty");

    /* New settings for the card that came in at the reset (never requested
       before): the same card out, then in again -- not swapped for none. */
    pcmcia_request_reinsert(0);
    poll(1);
    CHECK((live[0] == 0) && (closed[0] == 1), "reinsert: the card is out first");
    poll(SWAP_POLLS - 2);
    CHECK(live[0] == 0, "reinsert: the socket is seen empty for a while");
    poll(1);
    CHECK((live[0] == 1) && (opened[0] == 2), "reinsert: the same card back (live %d, opened %d)", live[0], opened[0]);
    CHECK(pcmcia_card_type[0] == 1, "reinsert keeps the setting");
    poll(SWAP_POLLS * 2);
    CHECK((opened[0] == 2) && (closed[0] == 1), "reinsert: once only");

    /* An empty socket: nothing to put in again. */
    pcmcia_request_reinsert(1);
    poll(SWAP_POLLS + 1);
    CHECK((opened[1] == 0) && (live[1] == 0), "reinsert of an empty socket does nothing");

    /* A card into the empty socket: at once. */
    pcmcia_request_card(1, 2);
    poll(1);
    CHECK((live[1] == 2) && (opened[1] == 1), "a card into an empty socket goes in at once");
    CHECK(pcmcia_card_type[1] == 2, "and the setting follows");

    /* Another card for it: out, then the new one in. */
    pcmcia_request_card(1, 1);
    poll(1);
    CHECK((live[1] == 0) && (closed[1] == 1), "swap: the old card out first");
    poll(SWAP_POLLS - 1);
    CHECK((live[1] == 1) && (opened[1] == 2), "swap: then the new card in (live %d)", live[1]);

    /* New settings while a swap is still waiting: the new card goes in
       once, with them. */
    pcmcia_request_card(1, 2);
    poll(1);
    pcmcia_request_reinsert(1);
    poll(SWAP_POLLS);
    CHECK((live[1] == 2) && (opened[1] == 3) && (closed[1] == 2), "reinsert during a swap: one card in (live %d, opened %d, closed %d)",
          live[1], opened[1], closed[1]);

    /* Out. */
    pcmcia_request_card(1, 0);
    poll(1);
    CHECK((live[1] == 0) && (closed[1] == 3), "a card taken out goes at once");
    poll(SWAP_POLLS + 1);
    CHECK((live[1] == 0) && (opened[1] == 3), "and stays out");

    char image[MAX_IMAGE_PATH_LEN];
    int  wp;
    CHECK(pcmcia_cf_insert_image(1, "card.img", 1), "request a CompactFlash image in B");
    poll(1);
    CHECK(live[1] == 4 && pcmcia_cf_get_image(1, image, sizeof(image), &wp) &&
          !strcmp(image, "card.img") && wp, "B has the requested write-protected card");
    char short_image[5];
    CHECK(pcmcia_cf_get_image(1, short_image, sizeof(short_image), NULL) &&
          !strcmp(short_image, "card"), "a short image buffer is terminated after truncation");
    char empty_image[1] = { 'x' };
    CHECK(!pcmcia_cf_get_image(1, empty_image, sizeof(empty_image), NULL) &&
          empty_image[0] == '\0', "a one-byte image buffer receives only the terminator");

    CHECK(pcmcia_cf_insert_image(0, "card.img", 0), "move the image from B to A");
    poll(1);
    CHECK(!live[0] && !live[1], "the source card and the destination's old card are out");
    poll(SWAP_POLLS - 1);
    CHECK(live[0] == 4 && !live[1], "the moved image is inserted in A only");

    CHECK(pcmcia_cf_insert_image(0, "other.img", 0), "replace a CompactFlash image");
    poll(1);
    CHECK(!live[0], "image replacement removes the old card first");
    poll(SWAP_POLLS - 1);
    CHECK(live[0] == 4 && pcmcia_cf_get_image(0, image, sizeof(image), &wp) &&
          !strcmp(image, "other.img") && !wp, "the new writable card is inserted");

    pcmcia_request_card(0, 0);
    poll(1);
    CHECK(!live[0] && !pcmcia_cf_get_image(0, image, sizeof(image), NULL), "removal clears the socket image");
    CHECK(pcmcia_cf_history_get(0, image, sizeof(image)) && !strcmp(image, "other.img"),
          "the removed image stays in recent images");
    CHECK(pcmcia_cf_history_get(0, short_image, sizeof(short_image)) &&
          !strcmp(short_image, "othe"), "a short recent-image buffer is terminated after truncation");

    /* Sockets C and D are a second controller's.  Without it, a card set
       for C stays out and the setting is kept for when C is there. */
    pcmcia_card_type[2] = 2;
    pcmcia_reset();
    CHECK(!live[2] && !opened[2], "no controller has C: its card stays out");
    pcmcia_request_card(2, 1);
    poll(SWAP_POLLS + 1);
    CHECK(!live[2] && !opened[2] && (pcmcia_card_type[2] == 1), "a request for C: kept, nothing goes in");

    sockets = 4;   /* the hard reset after docking */
    pcmcia_reset();
    CHECK((live[2] == 1) && (opened[2] == 1), "with C there: its card is in at the reset (live %d)", live[2]);
    CHECK(!live[3] && !opened[3], "D is empty");
    pcmcia_request_card(3, 2);
    poll(1);
    CHECK((live[3] == 2) && (opened[3] == 1), "a card into D goes in at once");

    /* A CardBus card (type 5) only in a socket a CardBus controller owns. */
    const int b_card = pcmcia_card_type[1];
    pcmcia_request_card(1, 5);
    poll(SWAP_POLLS + 2);
    CHECK((pcmcia_card_type[1] == b_card) && (live[1] != 5), "a CardBus card is refused in B (type %d, live %d)", pcmcia_card_type[1], live[1]);
    pcmcia_request_card(2, 5);
    poll(SWAP_POLLS + 2);
    CHECK((pcmcia_card_type[2] == 5) && (live[2] == 5), "and accepted in C (type %d, live %d)", pcmcia_card_type[2], live[2]);
    pcmcia_request_card(2, 0);
    poll(1);
    pcmcia_card_type[1] = 5;   /* a saved setting from a machine that had the dock */
    pcmcia_reset();
    CHECK((pcmcia_card_type[1] == 0) && (live[1] != 5), "a saved CardBus card for B is dropped at the reset (type %d)", pcmcia_card_type[1]);

    /* The CardBus USB card (type 6): a CardBus card, the one that brings a
       USB bus; only while saved for a socket, with the controller fitted. */
    CHECK(pcmcia_card_is_cardbus(6) && pcmcia_card_is_usb(6) && !pcmcia_card_is_network(6), "the Belkin F5U022 is a CardBus USB card");
    CHECK(!pcmcia_card_is_usb(5) && !pcmcia_card_is_usb(0) && !pcmcia_card_is_usb(99), "no other card is a USB card");
    CHECK(!pcmcia_usb_card_set(), "no USB card saved: no USB bus from the slots");
    CHECK(!pcmcia_card_fits_socket(6, 1) && pcmcia_card_fits_socket(6, 2), "the USB card only fits a CardBus socket");
    pcmcia_request_card(2, 6);
    poll(SWAP_POLLS + 2);
    CHECK((pcmcia_card_type[2] == 6) && (live[2] == 6), "the USB card goes into C (type %d, live %d)", pcmcia_card_type[2], live[2]);
    CHECK(!pcmcia_usb_card_set(), "saved for C, which this machine has not: no USB bus");

    /* The queries the settings go by: the machine's own 16-bit controller,
       with and without a dock, and a PCI1131 chosen instead. */
    const int saved_controller = pcmcia_controller_type;
    const int pci1131          = pcmcia_controller_get_from_internal_name("pcic_pci1131");
    internal_controller        = &pcic_pd6729_device;
    pcmcia_controller_type     = PCMCIA_CONTROLLER_INTERNAL;
    CHECK((pcmcia_config_sockets(0, PCMCIA_CONTROLLER_INTERNAL) == 2) && !pcmcia_usb_card_set(), "undocked: A and B, and C's card does not count");
    docked = 1;
    CHECK((pcmcia_config_sockets(0, PCMCIA_CONTROLLER_INTERNAL) == 4) && pcmcia_usb_card_set(), "docked: A to D, and it does");
    CHECK(pcmcia_config_card_fits(6, 2, 0, PCMCIA_CONTROLLER_INTERNAL) && !pcmcia_config_card_fits(6, 0, 0, PCMCIA_CONTROLLER_INTERNAL), "CardBus in the dock's sockets only");
    CHECK(pcmcia_config_sockets(0, pci1131) == 2, "no dock sockets behind another controller");
    CHECK(pcmcia_config_card_fits(6, 0, 0, pci1131) && !pcmcia_config_card_fits(6, 0, 0, saved_controller), "a CardBus card goes in A of a PCI1131, not of a PD6722");
    CHECK(pcmcia_config_sockets(0, PCMCIA_CONTROLLER_NONE) == 0, "no controller, no sockets");
    pcmcia_controller_type = PCMCIA_CONTROLLER_NONE;
    CHECK(!pcmcia_usb_card_set(), "with no controller fitted, none");
    pcmcia_controller_type = PCMCIA_CONTROLLER_INTERNAL;
    pcmcia_request_card(2, 0);
    poll(1);
    CHECK(!live[2] && !pcmcia_usb_card_set(), "taken out: no USB bus");
    pcmcia_controller_type = saved_controller;

    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
