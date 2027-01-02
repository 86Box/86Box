/* PCI cards on one interrupt line: INTx is an open-drain wire, so the line
   stays up until the last card lets go of it. Boards without IRQ steering put
   the cards on an IRQ line by jumper; a board with steering is the control. */
#include "../../src/pci.c"
#include "../../src/pic.c"
#include "../../src/chipset/intel_sio.c"

#define IRQ  11
#define BIT  (1 << (IRQ - 8))
#define BITS (BIT | (BIT << 1))

static int elcr_ports; /* 4D0h and 4D1h are there */

/* What pci.c, pic.c and intel_sio.c need from the rest of the emulator. */
int             machine;
int             AT = 1;
int             is286 = 1;
int             is486 = 1;
int             is8086;
int             nmi_mask;
int             cpu_use_dynarec;
cpu_events_t    cpu_events;
int             cpu_alt_reset;
int             cpu_cpurst_on_sr;
int             mem_a20_alt;
int             acpi_rtc_status;
int             acpi_sleeping;
int             isa_cycles;
uint64_t        TIMER_USEC;
uint64_t        PITCONST;
uint64_t        tsc;
double          PCICLK;
int             cpu_pci_speed;
uint16_t        cpu_fast_off_count;
uint16_t        cpu_fast_off_val;
uint32_t        cpu_fast_off_flags;
const device_t  apm_pci_device;
const device_t  port_92_pci_device;
cpu_state_t     cpu_state;
const device_t  dec21150_device;
const machine_t machines[1];
pit_intf_t      pit_devs[2];
#ifdef USE_AUTOMATION
char            automation_path[1024];
#endif

void  pclog_ex(const char *fmt, va_list ap) { (void) fmt; (void) ap; }
void  fatal(const char *fmt, ...) { (void) fmt; abort(); }
void  io_handler(uint8_t set, uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *),
                 uint32_t (*inl)(uint16_t, void *), void (*outb)(uint16_t, uint8_t, void *), void (*outw)(uint16_t, uint16_t, void *),
                 void (*outl)(uint16_t, uint32_t, void *), void *priv)
{ if (base == 0x4d1) elcr_ports = set; (void) size; (void) inb; (void) inw; (void) inl; (void) outb; (void) outw; (void) outl; (void) priv; }
void  io_sethandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *),
                    uint32_t (*inl)(uint16_t, void *), void (*outb)(uint16_t, uint8_t, void *), void (*outw)(uint16_t, uint16_t, void *),
                    void (*outl)(uint16_t, uint32_t, void *), void *priv)
{ io_handler(1, base, size, inb, inw, inl, outb, outw, outl, priv); }
void  io_removehandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *),
                       uint32_t (*inl)(uint16_t, void *), void (*outb)(uint16_t, uint8_t, void *), void (*outw)(uint16_t, uint16_t, void *),
                       void (*outl)(uint16_t, uint32_t, void *), void *priv)
{ io_handler(0, base, size, inb, inw, inl, outb, outw, outl, priv); }
void  timer_stop(pc_timer_t *t) { (void) t; }
void  timer_enable(pc_timer_t *t) { (void) t; }
void  timer_disable(pc_timer_t *t) { (void) t; }
void  timer_add(pc_timer_t *t, void (*cb)(void *), void *priv, int start) { (void) t; (void) cb; (void) priv; (void) start; }
void  timer_on_auto(pc_timer_t *t, double period) { (void) t; (void) period; }
void *device_add_inst(const device_t *d, int inst) { (void) d; (void) inst; return NULL; }
void  device_reset_all(uint32_t match) { (void) match; }
const char *device_get_name_from_priv(void *priv) { (void) priv; return NULL; }
void *device_add(const device_t *d) { (void) d; return NULL; }
void  apm_set_do_smi(apm_t *dev, uint8_t do_smi) { (void) dev; (void) do_smi; }
void  port_92_add(void *priv) { (void) priv; }
void  port_92_remove(void *priv) { (void) priv; }
void  cpu_register_fast_off_handler(void *timer) { (void) timer; }
void  cpu_fast_off_period_set(uint16_t val, double period) { (void) val; (void) period; }
int   machine_at_opti560l_init(const machine_t *m) { (void) m; return 0; }
void  dma_alias_set(void) { }
void  dma_alias_remove(void) { }
void  dma_ext_mode_init(void) { }
void  dma_high_page_init(void) { }
void  dma_remove_sg(void) { }
void  dma_set_params(uint8_t advanced, uint32_t mask) { (void) advanced; (void) mask; }
void  dma_set_sg_base(uint8_t sg_base) { (void) sg_base; }
void  dma_reset(void) { }
void  dma_set_at(uint8_t at) { (void) at; }
void  mem_a20_recalc(void) { }
void  flushmmucache(void) { }
void  resetx86(void) { }
void  softresetx86(void) { }
int   ui_msgbox(int flags, char *msg) { (void) flags; (void) msg; return 0; }
void  smi_raise(void) { }
void  acpi_irq_resume(uint16_t num, uint16_t unmasked) { (void) num; (void) unmasked; }
int   machine_has_bus(int m, uintptr_t flags) { (void) m; (void) flags; return 1; }
int   machine_has_flags(int m, uintptr_t flags) { (void) m; (void) flags; return 0; }
uintptr_t machine_has_flags_64(int m, uintptr_t flags) { (void) m; (void) flags; return 0; }
void  cpu_fast_off_advance(void) { }
void *pit_ps2_watchdog;
int   machine_at_tandy_vis_init(const machine_t *m) { (void) m; return 0; }
int   machine_xt_xi8088_init(const machine_t *m) { (void) m; return 0; }
void  ioapic_set_mmio_base(void *ioapic, uint32_t base) { (void) ioapic; (void) base; }
void  ioapic_set_intr_masked(void *ioapic, int masked) { (void) ioapic; (void) masked; }
void  ioapic_set_pin0_smi(void *ioapic, int smi) { (void) ioapic; (void) smi; }
void  ioapic_pic_intr(int level) { (void) level; }
void  ioapic_legacy_irq(uint16_t num, int level, int set) { (void) num; (void) level; (void) set; }
void  ioapic_intin_irq(uint8_t intin, int level, int set) { (void) intin; (void) level; (void) set; }
int   ioapic_legacy_irq_enabled(void) { return 0; }
uint8_t ioapic_legacy_irq_intin(uint8_t irq) { (void) irq; return 0xff; }
int   ioapic_pci_intin_own_wire(uint8_t intin, uint8_t irq) { (void) intin; (void) irq; return 0; }
uint8_t ioapic_pirq_intin(uint8_t pirq) { (void) pirq; return 0xff; }
int   ioapic_pirq_steered_isa(void) { return 0; }

/* Cards that only have an interrupt line register. A and B are plain ones, C is
   a VFIO card. A has a second source on its pin, like an IDE card with two
   channels. */
typedef struct card_t { uint8_t slot; uint8_t line; uint8_t state; } card_t;
static card_t cards[3];
static uint8_t second;
static void  *sio;

static uint8_t card_read(int func, int addr, int len, void *priv) { (void) func; (void) len; return (addr == PCI_REG_INT_LINE) ? ((card_t *) priv)->line : 0; }
static void    card_write(int func, int addr, int len, uint8_t val, void *priv) { (void) func; (void) addr; (void) len; (void) val; (void) priv; }

static void raise_irq(int n) { pci_set_irq(cards[n].slot, PCI_INTA, &cards[n].state); }
static void lower_irq(int n) { pci_clear_irq(cards[n].slot, PCI_INTA, &cards[n].state); }
static void raise_second(void) { pci_set_irq(cards[0].slot, PCI_INTA, &second); }
static void lower_second(void) { pci_clear_irq(cards[0].slot, PCI_INTA, &second); }
static int  asked(void) { return !!(pic2.irr & BIT); }
static int  asked_next(void) { return !!(pic2.irr & (BIT << 1)); } /* IRQ + 1 */
static void eoi(void) { pic_write(0xa0, 0x20, &pic2); pic_write(0x20, 0x20, &pic); }

typedef struct board_t {
    const char     *name;
    int             flags; /* pci_init() */
    const device_t *sio;
    uint8_t         icw1;  /* bit 3, LTIM: all lines of the controller level */
    uint8_t         elcr;  /* written to 4D1h, if the board has it */
    int             level; /* the guest gets a level line */
} board_t;

static const board_t boards[] = {
    { "82378IB, edge",                PCI_CONFIG_TYPE_2 | PCI_NO_IRQ_STEERING, &sio_device,    0x11, 0x00, 0 },
    { "82378IB, ICW1 level",          PCI_CONFIG_TYPE_2 | PCI_NO_IRQ_STEERING, &sio_device,    0x19, 0x00, 1 },
    { "82378IB, no 4D1h",             PCI_CONFIG_TYPE_2 | PCI_NO_IRQ_STEERING, &sio_device,    0x11, BITS, 0 },
    { "82378ZB, edge",                PCI_CONFIG_TYPE_2 | PCI_NO_IRQ_STEERING, &sio_zb_device, 0x11, 0x00, 0 },
    { "82378ZB, 4D1h level",          PCI_CONFIG_TYPE_2 | PCI_NO_IRQ_STEERING, &sio_zb_device, 0x11, BITS, 1 },
    { "82378ZB with steering, level", PCI_CONFIG_TYPE_1,                       &sio_zb_device, 0x11, BITS, 1 },
};

static void
setup_pics(const board_t *b)
{
    pic_write(0x20, b->icw1, &pic);
    pic_write(0x21, 0x08, &pic);
    pic_write(0x21, 0x04, &pic);
    pic_write(0x21, 0x01, &pic);
    pic_write(0x21, 0x00, &pic);
    pic_write(0xa0, b->icw1, &pic2);
    pic_write(0xa1, 0x70, &pic2);
    pic_write(0xa1, 0x02, &pic2);
    pic_write(0xa1, 0x01, &pic2);
    pic_write(0xa1, 0x00, &pic2);
    if (elcr_ports)
        pic_elcr_write(0x4d1, b->elcr, &pic2);
}

static void
start(const board_t *b)
{
    free(sio);
    memset(cards, 0, sizeof(cards));
    second = 0;
    pci_init(b->flags);
    pci_register_slot(0x03, PCI_CARD_NORMAL, 1, 2, 3, 4);
    pci_register_slot(0x04, PCI_CARD_NORMAL, 2, 3, 4, 1);
    pci_register_slot(0x02, PCI_CARD_SOUTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x05, PCI_CARD_NORMAL, 3, 4, 1, 2);
    for (int i = 0; i < 3; i++) {
        cards[i].line = (b->flags & PCI_NO_IRQ_STEERING) ? IRQ : 0xff; /* a router does not look at it */
        pci_add_card(PCI_ADD_NORMAL | ((i == 2) ? PCI_ADD_VFIO : 0), card_read, card_write, &cards[i], &cards[i].slot);
    }
    sio = b->sio->init(b->sio);
    pci_register_cards();
    for (int i = PCI_INTA; i <= PCI_INTD; i++)
        pci_set_irq_routing(i, IRQ);

    pic_init();
    pic2_init();
    setup_pics(b);
}

static int bad;

static void
check(const board_t *b, const char *what, int is, int want)
{
    printf("%-30s %-50s %d, should be %d%s\n", b->name, what, is, want, (is == want) ? "" : "   WRONG");
    bad += (is != want);
}

/* Without IRQ steering, a card is on the line that the guest gave it in 3Ch. */
static void
own_line(const board_t *b)
{
    /* Cards on two lines do not hold each other's. */
    start(b);
    cards[1].line = IRQ + 1;
    raise_irq(0);
    raise_irq(1);
    lower_irq(0);
    check(b, "A up, B up on another line, A down", asked(), 0);
    check(b, "the same, the other line", asked_next(), 1);

    /* A card given another line lets go of the old one when it calls again. */
    start(b);
    raise_irq(1);
    cards[1].line = IRQ + 1;
    lower_irq(1);
    raise_irq(0);
    lower_irq(0);
    check(b, "B up, B on another line, B down, A up and down", asked(), 0);
    raise_irq(1);
    cards[1].line = IRQ;
    raise_irq(1);
    check(b, "B up on another line, B moved here", asked(), 1);
    check(b, "the same, the other line", asked_next(), 0);

    /* The same for a card with two sources, with B on the new line. */
    start(b);
    cards[1].line = IRQ + 1;
    raise_irq(0);
    raise_second();
    raise_irq(1);
    cards[0].line = IRQ + 1;
    lower_irq(0);
    check(b, "both sources of A up, A moved to B, one down", asked(), 1);
    lower_second();
    check(b, "the same, the other down", asked(), 0);
    check(b, "the same, sources on the old line", pic2.lines[IRQ - 8], 0);
    check(b, "the same, B still asks", asked_next(), 1);

    start(b);
    cards[0].line = 0xff;
    raise_irq(0);
    check(b, "A up without a line, A holds nothing", cards[0].state, 0);
    cards[0].line = IRQ;
    raise_irq(0);
    check(b, "the same, A moved here, up", asked(), 1);
    cards[0].line = 0xff;
    lower_irq(0);
    check(b, "the same, A without a line, down", asked(), 0);

    /* The first line and the last one. */
    start(b);
    cards[0].line = 0;
    raise_irq(0);
    check(b, "A up on IRQ 0", pic.irr & 1, 1);
    lower_irq(0);
    check(b, "the same, A down", pic.irr & 1, 0);
    start(b);
    cards[0].line = cards[1].line = 15;
    raise_irq(0);
    raise_irq(1);
    lower_irq(0);
    check(b, "A and B up on IRQ 15, A down", pic2.irr >> 7, 1);
    lower_irq(1);
    check(b, "the same, B down", pic2.irr >> 7, 0);

    /* An ISA device on the line. It is not in the list. */
    start(b);
    picint(1 << IRQ);
    lower_irq(0);
    check(b, "an ISA device up, A, which did not ask, down", asked(), 1);

    /* Something else takes the request away while A holds the line: an ISA
       device that lets go of it, or a change from edge to level. */
    start(b);
    raise_irq(0);
    picintc(1 << IRQ);
    raise_irq(1);
    check(b, "A up, an ISA device down, B up", asked(), 1);
    lower_irq(0);
    lower_irq(1);
    check(b, "the same, A and B down", asked(), 0);
    if (elcr_ports) {
        start(b);
        pic_elcr_write(0x4d1, 0x00, &pic2);
        raise_irq(0);
        (void) picinterrupt();
        eoi();
        pic_elcr_write(0x4d1, BITS, &pic2);
        raise_irq(0);
        check(b, "A up, taken, EOI, line to level, A up again", asked(), 1);
    }

    /* Writes to the router's registers do not reach the cards. */
    start(b);
    cards[0].line = 3;
    raise_irq(0);
    pci_set_irq_routing(PCI_INTD, IRQ + 1);
    check(b, "A up on IRQ 3, router set to another line", asked_next(), 0);
    lower_irq(0);
    check(b, "the same, A down", pic.irr & (1 << 3), 0);

    /* After the card alone was reset it does not know that it holds the line,
       and after a reset of the board it does not know that it does not. */
    start(b);
    raise_irq(0);
    cards[0].state = 0;
    lower_irq(0);
    check(b, "A up, A forgets, A down", asked(), 0);
    start(b);
    raise_irq(0);
    pci_reset();
    setup_pics(b);
    raise_irq(1);
    lower_irq(0);
    check(b, "A up, reset, B up, A down", asked(), 1);

    /* VFIO cards are an edge to the 8259, and nobody keeps track of them. */
    start(b);
    raise_irq(2);
    check(b, "VFIO card up", asked(), 1);
    check(b, "the same, its state", cards[2].state, 0);
    check(b, "the same, sources on the line", pic2.lines[IRQ - 8], 0);
}

int
main(void)
{
    for (size_t i = 0; i < sizeof(boards) / sizeof(boards[0]); i++) {
        const board_t *b = &boards[i];

        start(b);
        raise_irq(1);
        check(b, "B up", asked(), 1);
        lower_irq(1);
        check(b, "B up and down", asked(), 0);

        /* Neither an edge nor a level request goes away while the line is up. */
        start(b);
        raise_irq(0);
        raise_irq(1);
        lower_irq(0);
        check(b, "A up, B up, A down", asked(), 1);
        check(b, "the same, the processor gets it", pic.int_pending ? picinterrupt() : -1, 0x70 + IRQ - 8);

        start(b);
        raise_irq(1);
        lower_irq(0);
        check(b, "B up, A, which did not ask, down", asked(), 1);

        /* Both are taken with one interrupt and only A is served: a level line
           asks again after the EOI, an edge line has seen no new edge. */
        start(b);
        raise_irq(0);
        raise_irq(1);
        (void) picinterrupt();
        lower_irq(0);
        eoi();
        check(b, "A and B up, taken, A down, EOI", asked(), b->level);
        lower_irq(1);
        check(b, "the same, then B down", asked(), 0);

        /* A card that asks while another one holds the line: a level line
           asks anyway, and an edge line is given a new request. */
        start(b);
        raise_irq(0);
        (void) picinterrupt();
        eoi();
        raise_irq(1);
        check(b, "A up, taken, EOI, B up", asked(), 1);

        /* A reset that A does not notice. */
        start(b);
        raise_irq(0);
        pci_reset();
        check(b, "A up, reset", asked(), 0);
        check(b, "the same, sources on the line", pic2.lines[IRQ - 8], 0);

        start(b);
        raise_irq(0);
        raise_irq(0);
        lower_irq(0);
        check(b, "A up twice, down once", asked(), 0);
        check(b, "the same, sources on the line", pic2.lines[IRQ - 8], 0);

        start(b);
        raise_irq(0);
        raise_second();
        lower_irq(0);
        check(b, "both sources of A up, one down", asked(), 1);
        lower_second();
        check(b, "the same, the other down", asked(), 0);

        if (b->flags & PCI_NO_IRQ_STEERING)
            own_line(b);
    }
    printf("%d wrong\n", bad);

    return bad != 0;
}
