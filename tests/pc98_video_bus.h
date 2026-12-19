/* Recording bus for the standalone PC-98 video and C-bus board tests. */
#ifndef TEST_PC98_VIDEO_BUS_H
#define TEST_PC98_VIDEO_BUS_H

static unsigned checks, failures;
#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                \
        }                                                              \
    } while (0)

typedef struct {
    uint8_t (*in)(uint16_t, void *);
    void (*out)(uint16_t, uint8_t, void *);
    void (*outw)(uint16_t, uint16_t, void *);
    void *priv;
    uint16_t (*inw)(uint16_t, void *);
} io_slot_t;
static io_slot_t      io_slots[0x10000];
static mem_mapping_t *maps[32];
static unsigned       map_count;

static void
video_bus_reset(void)
{
    memset(io_slots, 0, sizeof(io_slots));
    map_count = 0;
}

/* An unregistered read must not pass a check for a device returning FFh. */
static void
missing_handler(const char *op, uint32_t addr)
{
    fprintf(stderr, "No handler for %s at 0x%08x\n", op, (unsigned) addr);
    failures++;
}

void
io_sethandler(uint16_t base, uint16_t size, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *),
              uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *),
              void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *priv)
{
    (void) il, (void) ol;
    if ((uint32_t) base + size > 0x10000)
        abort();
    for (uint32_t p = base; p < (uint32_t) base + size; p++) {
        io_slot_t *s = &io_slots[p];
        if (s->in || s->out || s->outw) {
            fprintf(stderr, "Duplicate I/O registration at 0x%04x\n", (unsigned) p);
            failures++;
        }
        *s = (io_slot_t) { ib, ob, ow, priv, iw };
    }
}

void
io_removehandler(uint16_t base, uint16_t size, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *),
                 uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *),
                 void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *priv)
{
    (void) iw, (void) il, (void) ol;
    if ((uint32_t) base + size > 0x10000)
        abort();
    for (uint32_t p = base; p < (uint32_t) base + size; p++) {
        io_slot_t *s = &io_slots[p];
        if (s->in == ib && s->out == ob && s->outw == ow && s->priv == priv)
            *s = (io_slot_t) { 0 };
    }
}

static uint8_t
io_in(uint16_t port)
{
    if (io_slots[port].in)
        return io_slots[port].in(port, io_slots[port].priv);
    missing_handler("inb", port);
    return 0xff;
}

static inline uint16_t
io_inw(uint16_t port)
{
    if (io_slots[port].inw)
        return io_slots[port].inw(port, io_slots[port].priv);
    missing_handler("inw", port);
    return 0xffff;
}

static void
io_out(uint16_t port, uint8_t val)
{
    if (io_slots[port].out)
        io_slots[port].out(port, val, io_slots[port].priv);
    else
        missing_handler("outb", port);
}

static void
io_outw(uint16_t port, uint16_t val)
{
    if (io_slots[port].outw)
        io_slots[port].outw(port, val, io_slots[port].priv);
    else
        missing_handler("outw", port);
}

void
mem_mapping_set_handler(mem_mapping_t *m, uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *),
                        uint32_t (*rl)(uint32_t, void *), void (*wb)(uint32_t, uint8_t, void *),
                        void (*ww)(uint32_t, uint16_t, void *), void (*wl)(uint32_t, uint32_t, void *))
{
    m->read_b  = rb;
    m->read_w  = rw;
    m->read_l  = rl;
    m->write_b = wb;
    m->write_w = ww;
    m->write_l = wl;
}

void
mem_mapping_add(mem_mapping_t *m, uint32_t base, uint32_t size, uint8_t (*rb)(uint32_t, void *),
                uint16_t (*rw)(uint32_t, void *), uint32_t (*rl)(uint32_t, void *),
                void (*wb)(uint32_t, uint8_t, void *), void (*ww)(uint32_t, uint16_t, void *),
                void (*wl)(uint32_t, uint32_t, void *), uint8_t *exec, uint32_t flags, void *priv)
{
    if (map_count >= sizeof(maps) / sizeof(maps[0]))
        abort();
    *m = (mem_mapping_t) { .base = base, .size = size, .enable = size != 0,
                            .exec = exec, .flags = flags, .priv = priv };
    mem_mapping_set_handler(m, rb, rw, rl, wb, ww, wl);
    maps[map_count++] = m;
}

void
mem_mapping_set_addr(mem_mapping_t *m, uint32_t base, uint32_t size)
{
    m->base   = base;
    m->size   = size;
    m->enable = 1;
}

void mem_mapping_disable(mem_mapping_t *m) { m->enable = 0; }
void mem_mapping_enable(mem_mapping_t *m) { m->enable = 1; }
void mem_mapping_set_exec(mem_mapping_t *m, uint8_t *exec) { m->exec = exec; }
void mem_mapping_set_p(mem_mapping_t *m, void *priv) { m->priv = priv; }

static mem_mapping_t *
mapping_at(uint32_t addr)
{
    /* Last mapping wins. The reset alias ends at FFFFFFFFh. */
    for (unsigned i = map_count; i; i--) {
        mem_mapping_t *m = maps[i - 1];
        if (m->enable && addr >= m->base && addr - m->base < m->size)
            return m;
    }
    return NULL;
}

static int
mapped(uint32_t base, uint32_t size)
{
    const mem_mapping_t *m = mapping_at(base);
    return m && m->base == base && m->size == size;
}

static uint8_t
bus_readb(uint32_t addr)
{
    mem_mapping_t *m = mapping_at(addr);
    if (m && m->read_b)
        return m->read_b(addr, m->priv);
    missing_handler("readb", addr);
    return 0xff;
}

static uint16_t
bus_readw(uint32_t addr)
{
    mem_mapping_t *m = mapping_at(addr);
    if (m && m->read_w)
        return m->read_w(addr, m->priv);
    missing_handler("readw", addr);
    return 0xffff;
}

static inline uint32_t
bus_readl(uint32_t addr)
{
    mem_mapping_t *m = mapping_at(addr);
    if (m && m->read_l)
        return m->read_l(addr, m->priv);
    missing_handler("readl", addr);
    return 0xffffffffu;
}

static void
bus_writeb(uint32_t addr, uint8_t val)
{
    mem_mapping_t *m = mapping_at(addr);
    if (m && m->write_b)
        m->write_b(addr, val, m->priv);
    else
        missing_handler("writeb", addr);
}

static void
bus_writew(uint32_t addr, uint16_t val)
{
    mem_mapping_t *m = mapping_at(addr);
    if (m && m->write_w)
        m->write_w(addr, val, m->priv);
    else
        missing_handler("writew", addr);
}

static inline void
bus_writel(uint32_t addr, uint32_t val)
{
    mem_mapping_t *m = mapping_at(addr);
    if (m && m->write_l)
        m->write_l(addr, val, m->priv);
    else
        missing_handler("writel", addr);
}

#endif
