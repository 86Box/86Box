/* Recording I/O bus for standalone PC-98 device tests. */
#ifndef TEST_PC98_IO_H
#define TEST_PC98_IO_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
static io_slot_t io_slots[0x10000];

static void
io_bus_reset(void)
{
    memset(io_slots, 0, sizeof(io_slots));
}

/* An unregistered read must not pass a check for a device returning FFh. */
static void
missing_handler(const char *op, uint32_t addr)
{
    fprintf(stderr, "No handler for %s at 0x%08x\n", op, (unsigned) addr);
    failures++;
}

static void
record_io(uint16_t base, uint16_t size, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *),
          void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void *priv)
{
    if ((uint32_t) base + size > 0x10000)
        abort();
    for (uint32_t p = base; p < (uint32_t) base + size; p++) {
        io_slot_t *s = &io_slots[p];
#ifdef PC98_BOARD_SOURCE
        /* The pre-split board registered the ARTIC byte read at 5Fh twice. */
        if (p == 0x5f && s->priv == priv && s->in && s->in == ib && !iw && !s->out && ob && !ow) {
            s->out = ob;
            continue;
        }
#endif
        if (s->in || s->inw || s->out || s->outw) {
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
    (void) il, (void) ol;
    if ((uint32_t) base + size > 0x10000)
        abort();
    for (uint32_t p = base; p < (uint32_t) base + size; p++) {
        io_slot_t *s = &io_slots[p];
        if (s->in == ib && s->inw == iw && s->out == ob && s->outw == ow && s->priv == priv)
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

static inline void
io_outw(uint16_t port, uint16_t val)
{
    if (io_slots[port].outw)
        io_slots[port].outw(port, val, io_slots[port].priv);
    else
        missing_handler("outw", port);
}

#endif
