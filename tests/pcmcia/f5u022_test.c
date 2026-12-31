/*
 * 86Box       The Belkin F5U022 CardBus USB card (src/usb_card.c) on the
 *             real OHCI core (src/usb.c): its configuration space, its
 *             registers reached only through the bridge's windows, CINT# as
 *             51h routes the OHCI interrupt, CRST#, and the card going out
 *             and back in with a device on its port.
 *
 *             No test framework; returns non-zero on failure.
 *
 * Authors:    Dizzy O'Malley-Morrison
 *
 *             Copyright 2026 Dizzy O'Malley-Morrison.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/mem.h>
#include <86box/io.h>
#include <86box/timer.h>
#include <86box/pci.h>
#include <86box/pcmcia.h>
#include <86box/thread.h>
#include <86box/usb.h>
#include <86box/usb_dev.h>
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
void warning(UNUSED(const char *f), ...) { }
void fatal(UNUSED(const char *f), ...) { abort(); }

int usb_hub_type[USB_HUB_MAX];

static int msgboxes;
int  ui_msgbox_header(UNUSED(int flags), UNUSED(void *header), UNUSED(void *message)) { msgboxes++; return 0; }
wchar_t *plat_get_string(UNUSED(int id)) { return L""; }

mutex_t *thread_create_mutex(void) { return (mutex_t *) 1; }
int  thread_wait_mutex(UNUSED(mutex_t *m)) { return 0; }
int  thread_release_mutex(UNUSED(mutex_t *m)) { return 0; }
void thread_close_mutex(UNUSED(mutex_t *m)) { }

/* Timers: recorded, run by hand. */
#define TIMERS 64
static pc_timer_t *timers[TIMERS];
static int         n_timers;
uint64_t           TIMER_USEC = 1;
uint64_t           tsc;
void timer_add(pc_timer_t *t, void (*cb)(void *priv), void *priv, UNUSED(int start))
{
    memset(t, 0, sizeof(*t));
    t->callback = cb;
    t->priv     = priv;
    if (n_timers < TIMERS)
        timers[n_timers++] = t;
}
void timer_enable(pc_timer_t *t) { t->flags |= TIMER_ENABLED; }
void timer_disable(pc_timer_t *t) { t->flags &= ~TIMER_ENABLED; }
void timer_stop(pc_timer_t *t) { t->flags &= ~TIMER_ENABLED; }
void timer_on_auto(pc_timer_t *t, UNUSED(double period)) { t->flags |= TIMER_ENABLED; }

/* Fires the enabled timers whose priv is p, once each. */
static void
run_timers(void *p)
{
    for (int i = 0; i < n_timers; i++) {
        pc_timer_t *t = timers[i];

        if ((t->priv == p) && (t->flags & TIMER_ENABLED)) {
            t->flags &= ~TIMER_ENABLED;
            t->callback(t->priv);
        }
    }
}

/* Guest memory for the OHCI's bus master cycles: the HCCA lives here. */
static uint8_t test_ram[0x10000];
void dma_bm_read(uint32_t a, uint8_t *d, int n, UNUSED(int s)) { for (int i = 0; i < n; i++) d[i] = test_ram[(a + i) & 0xffff]; }
void dma_bm_write(uint32_t a, const uint8_t *d, int n, UNUSED(int s)) { for (int i = 0; i < n; i++) test_ram[(a + i) & 0xffff] = d[i]; }

/* A board OHCI would have a host mapping; the card's must never. */
static int mappings;
void mem_mapping_add(UNUSED(mem_mapping_t *m), UNUSED(uint32_t b), UNUSED(uint32_t s),
                     UNUSED(uint8_t (*rb)(uint32_t, void *)), UNUSED(uint16_t (*rw)(uint32_t, void *)),
                     UNUSED(uint32_t (*rl)(uint32_t, void *)), UNUSED(void (*wb)(uint32_t, uint8_t, void *)),
                     UNUSED(void (*ww)(uint32_t, uint16_t, void *)), UNUSED(void (*wl)(uint32_t, uint32_t, void *)),
                     UNUSED(uint8_t *e), UNUSED(uint32_t f), UNUSED(void *p)) { mappings++; }
void mem_mapping_set_addr(UNUSED(mem_mapping_t *m), UNUSED(uint32_t b), UNUSED(uint32_t s)) { mappings++; }
void mem_mapping_disable(UNUSED(mem_mapping_t *m)) { mappings++; }
void io_removehandler(UNUSED(uint16_t b), UNUSED(uint16_t s),
                      UNUSED(uint8_t (*ib)(uint16_t, void *)), UNUSED(uint16_t (*iw)(uint16_t, void *)),
                      UNUSED(uint32_t (*il)(uint16_t, void *)), UNUSED(void (*ob)(uint16_t, uint8_t, void *)),
                      UNUSED(void (*ow)(uint16_t, uint16_t, void *)), UNUSED(void (*ol)(uint16_t, uint32_t, void *)),
                      UNUSED(void *p)) { }
void io_sethandler(UNUSED(uint16_t b), UNUSED(uint16_t s),
                   UNUSED(uint8_t (*ib)(uint16_t, void *)), UNUSED(uint16_t (*iw)(uint16_t, void *)),
                   UNUSED(uint32_t (*il)(uint16_t, void *)), UNUSED(void (*ob)(uint16_t, uint8_t, void *)),
                   UNUSED(void (*ow)(uint16_t, uint16_t, void *)), UNUSED(void (*ol)(uint16_t, uint32_t, void *)),
                   UNUSED(void *p)) { }

/* The device list: only the desktop card's usb_device would go here. */
static int context_inst;
void  device_context_inst(UNUSED(const device_t *d), int inst) { context_inst = inst; }
void  device_context_restore(void) { context_inst = 0; }
int   device_get_instance(void) { return context_inst; }
int   device_is_valid(UNUSED(const device_t *d), UNUSED(int mch)) { return 1; }
void *device_add(const device_t *d) { return d->init(d); }
void *device_add_inst(const device_t *d, UNUSED(int inst)) { return d->init(d); }
void *device_add(const device_t *d) { return device_add_inst(d, 0); }
int   device_is_valid(UNUSED(const device_t *d), UNUSED(int mch)) { return 1; }
const char *device_get_internal_name(const device_t *d) { return d->internal_name; }
const device_t device_none = { .name = "None", .internal_name = "none" };
const device_t usb_via_vt83c572_device = { .name = "VT83C572", .internal_name = "via_vt83c572" };

void pci_add_card(UNUSED(uint8_t add_type), UNUSED(uint8_t (*r)(int, int, int, void *)),
                  UNUSED(void (*w)(int, int, int, uint8_t, void *)), UNUSED(void *p), UNUSED(uint8_t *slot)) { }
void pci_irq(UNUSED(uint8_t slot), UNUSED(uint8_t pci_int), UNUSED(int level), UNUSED(int set), UNUSED(uint8_t *irq_state)) { }

/* The bridge side: one socket's card and its CINT#. */
static const cardbus_card_t *inserted[PCMCIA_SOCKETS];
static int                   cint[PCMCIA_SOCKETS];
static int                   cint_edges;
/* As the PCI1131 does: a card leaving loses its power, and with it is reset. */
static int old_card_resets;
void
cardbus_insert(int s, const cardbus_card_t *c)
{
    const cardbus_card_t *old = inserted[s];

    if (old && (old != c) && old->reset) {
        old->reset(old->priv);
        old_card_resets++;
    }
    inserted[s] = c;
}
void cardbus_card_irq(int s, int level)
{
    if (level != cint[s])
        cint_edges++;
    cint[s] = level;
}

void usb_flash_reconcile(UNUSED(int at_reset)) { }
int  usb_flash_cfg_get(UNUSED(int i), UNUSED(char *label), UNUSED(char *fn), UNUSED(uint8_t *wp)) { return 0; }
void usb_flash_cfg_rehome(UNUSED(const char *from), UNUSED(const char *to)) { }
int  usb_flash_dev_info(UNUSED(const usb_dev_t *d), UNUSED(char *fn), UNUSED(int n), UNUSED(uint8_t *wp)) { return 0; }

/* ---- helpers --------------------------------------------------------- */

static const cardbus_card_t *card;

/* The card's controller: the first member of its state (usb_card.c). */
static usb_t *card_usb(void) { return *(usb_t *const *) card->priv; }

static uint8_t cfg(int a) { return card->pci_read(0, a, 1, card->priv); }
static void    cfgw(int a, uint8_t v) { card->pci_write(0, a, 1, v, card->priv); }

static void
cfgw32(int a, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        cfgw(a + i, v >> (i * 8));
}

static uint32_t
cfg32(int a)
{
    return cfg(a) | (cfg(a + 1) << 8) | (cfg(a + 2) << 16) | ((uint32_t) cfg(a + 3) << 24);
}

static int
rd(uint32_t a, int len, uint32_t *v)
{
    *v = 0xdeadbeef;
    return card->mem_read(a, len, v, card->priv);
}

static int
wr(uint32_t a, int len, uint32_t v)
{
    return card->mem_write(a, len, v, card->priv);
}

/* A device for the mouse slot, with nothing behind its pipe. */
static const usb_dev_ops_t fake_ops;
/* Configuration descriptor: one interface, no endpoints past EP0. */
static const uint8_t       mouse_cfg[] = { 9, 2, 18, 0, 1, 1, 0, 0x80, 50, 9, 4, 0, 0, 0, 3, 1, 2, 0 };
static usb_dev_t           mouse = { .name = "mouse", .ops = &fake_ops, .cfg_desc = mouse_cfg, .cfg_len = sizeof(mouse_cfg) };
static const device_t      mouse_info = { .name = "USB mouse", .internal_name = "usb_mouse" };

#define BASE    0x000c9000u /* where Win95 put the Belkin's window, in the ISA hole */
#define HCREV   0x00
#define HCCTL   0x04
#define HCINTEN 0x10
#define HCHCCA  0x18
#define HCRHDA  0x48

int
main(void)
{
    const device_t *dev = &usb_belkin_f5u022_device;
    void           *priv;
    uint32_t        v;
    usb_port_info_t ports[USB_PORTS_MAX];
    int             n;

    /* Into socket B (pcmcia.c makes a card in context socket + 1). */
    device_context_inst(dev, 2);
    priv = dev->init(dev);
    device_context_restore();
    card = inserted[1];
    CHECK((priv != NULL) && (card != NULL), "the card went into socket B");
    if (card == NULL)
        return 1;
    CHECK(card->voltages == CARDBUS_3V, "3.3 V only (%02x)", card->voltages);
    CHECK(mappings == 0, "no host mapping for the card's OHCI (%d calls)", mappings);

    /* Configuration space: the data book's defaults. */
    CHECK(cfg32(0x00) == 0xc8611045, "1045h:C861h (%08x)", cfg32(0x00));
    CHECK((cfg32(0x08) >> 8) == 0x0c0310, "class 0C0310h (%06x)", cfg32(0x08) >> 8);
    CHECK(cfg32(0x28) == 0, "no CIS: pointer 0, as the card has it (%08x)", cfg32(0x28));
    CHECK(cfg32(0x2c) == 0xc8611045, "subsystem 1045:C861 (%08x)", cfg32(0x2c));
    CHECK(cfg(0x42) == 0x0f, "42h = 0Fh (%02x)", cfg(0x42));
    CHECK(cfg(0x3d) == 0x01, "interrupt pin INTA#");
    CHECK(cfg(0x51) == 0x01, "51h routes the OHCI interrupt to INTA# by default");
    CHECK(card->pci_read(1, 0x00, 1, card->priv) == 0xff, "no function 1");
    cfgw32(0x10, 0xffffffff);
    CHECK(cfg32(0x10) == 0xfffff000, "BAR0 is 4 KB of memory (%08x)", cfg32(0x10));

    /* The registers, only inside BAR0 with Memory Access on. */
    cfgw32(0x10, BASE);
    CHECK(!rd(BASE + HCREV, 4, &v), "Memory Access off: master abort");
    cfgw(0x04, 0x06);
    CHECK(rd(BASE + HCREV, 4, &v) && ((v & 0xff) == 0x10), "HcRevision 10h (%08x)", v);
    CHECK(rd(BASE + 0x44, 4, &v) && (v == 0x628), "HcLSThreshold 0628h, as measured (%08x)", v);
    CHECK(rd(BASE + HCRHDA, 1, &v) && (v == 2), "two root ports (NDP %u)", v);
    CHECK(!rd(BASE - 4, 4, &v) && !rd(BASE + 0x1000, 1, &v), "outside BAR0: master abort");
    CHECK(!rd(BASE + 0xffe, 4, &v), "a dword running past the window is not claimed");
    CHECK(!card->io_read(BASE, 1, &v, card->priv), "no I/O BAR");
    CHECK(wr(BASE + HCHCCA, 4, 0x00008000) && rd(BASE + HCHCCA, 4, &v) && (v == 0x00008000), "HcHCCA written through the window (%08x)", v);

    /* SOF with MIE: INT, which 51h sends to CINT#. Bus Master is on (04h
       = 06h), so the frame can write the HCCA. */
    wr(BASE + HCINTEN, 4, 0x80000004);     /* MIE | SF */
    wr(BASE + HCCTL, 4, 0x00000080);       /* USBOPERATIONAL */
    run_timers(card_usb()->ohci);
    CHECK(cint[1] == 1, "a frame's SF raises CINT#");
    cfgw(0x51, 0x00);
    CHECK(cint[1] == 0, "51h[4:0] = 0: CINT# released");
    cfgw(0x51, 0x01);
    CHECK(cint[1] == 1, "and back with 51h = 01h");
    cfgw(0x04, 0x04);
    CHECK(cint[1] == 0, "Memory Access off halts interrupts");

    /* CRST#: everything to defaults, CINT# released. */
    cfgw(0x04, 0x06);
    card->reset(card->priv);
    CHECK((cfg(0x04) == 0) && (cfg32(0x10) == 0) && (cint[1] == 0), "CRST#: no window, no CINT#");
    CHECK(!rd(BASE + HCREV, 4, &v), "and nothing claimed");

    /* A mouse on the card's first port. */
    usb_dev_add(&mouse, &mouse_info);
    n = usb_ports_get(ports, USB_PORTS_MAX);
    CHECK((n == 2) && (ports[0].where == USB_PORT_ON_CARD), "two card ports listed (%d)", n);
    CHECK(mouse.port != NULL, "the mouse is on a card port");

    /* The card out: the mouse goes with it, quietly. */
    msgboxes        = 0;
    old_card_resets = 0;
    dev->close(priv);
    CHECK(inserted[1] == NULL, "the socket is empty");
    CHECK(old_card_resets == 1, "the card was reset as its power went (%d)", old_card_resets);
    CHECK(mouse.port == NULL, "the mouse lost its port");
    n = usb_ports_get(ports, USB_PORTS_MAX);
    CHECK(n == 0, "no ports listed (%d)", n);
    usb_hotplug_process();
    CHECK((mouse.port == NULL) && (msgboxes == 0), "it waits without a message (%d)", msgboxes);

    /* Back in: the mouse returns to port 1. */
    device_context_inst(dev, 2);
    priv = dev->init(dev);
    device_context_restore();
    card = inserted[1];
    usb_hotplug_process();
    CHECK(mouse.port != NULL, "the mouse is back with the card");
    {
        char label[USB_PORT_LABEL];

        usb_port_label(&mouse, label, sizeof(label));
        CHECK(!strcmp(label, "1"), "on its port 1 (\"%s\")", label);
    }
    CHECK(mappings == 0, "still no host mapping (%d)", mappings);

    usb_dev_remove(&mouse);
    dev->close(priv);

    /* A hard reset with the card set: the mouse is made before the slots
       open the card, and goes in once they have, without a message. */
    msgboxes = 0;
    usb_attach_defer(1);
    usb_dev_add(&mouse, &mouse_info);
    CHECK((mouse.port == NULL) && (msgboxes == 0), "deferred: not plugged in yet, no message (%d)", msgboxes);
    device_context_inst(dev, 2);
    priv = dev->init(dev);
    device_context_restore();
    card = inserted[1];
    usb_attach_defer(0);
    CHECK((mouse.port != NULL) && (msgboxes == 0), "in once the card is (%d messages)", msgboxes);
    CHECK(!usb_attach_is_deferred(), "and the reset is over");
    usb_dev_remove(&mouse);
    dev->close(priv);

    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
