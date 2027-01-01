/* IBM Dual Async Adapter/A: that the POS registers put the ports where IBM's
   adapter description file says. The Micro Channel
   and the port chip are replaced here.
 *
 * Authors: shadwolf-labs, written with Claude (Anthropic).
 *
 *          Copyright 2026 shadwolf-labs.
 */
#include "../../src/device/serial_board_mca.c"

#include <stdio.h>

#define CHECK(expr)                                                    \
    do {                                                               \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            exit(1);                                                   \
        }                                                              \
    } while (0)

static int           next_com;
static serial_t      uarts[SERIAL_MAX];
static mca_serial_t *card;

ser_port_t     com_ports[SERIAL_PORTS];
const device_t ns16550_device;

void
serial_set_next_inst(int ni)
{
    next_com = ni;
}

void *
device_add_inst(UNUSED(const device_t *dev), int inst)
{
    CHECK(inst == (next_com + 1));
    uarts[next_com].inst = next_com;
    if (next_com == 2)
        serial_setup(&uarts[next_com], COM3_ADDR, COM3_IRQ);
    else
        serial_setup(&uarts[next_com], COM4_ADDR, COM4_IRQ);
    return &uarts[next_com];
}

void
serial_remove(serial_t *dev)
{
    dev->base_address = 0;
}

void
serial_irq(serial_t *dev, uint8_t irq)
{
    dev->irq = irq;
}

void
serial_setup(serial_t *dev, uint16_t addr, uint8_t irq)
{
    if (!com_ports[dev->inst].enabled)
        return;

    dev->base_address = addr;
    dev->irq          = irq;
}

uint8_t
mca_add(UNUSED(uint8_t (*read)(uint16_t port, void *priv)), UNUSED(void (*write)(uint16_t port, uint8_t val, void *priv)),
        UNUSED(uint8_t (*feedb)(void *priv)), UNUSED(void (*reset)(void *priv)), void *priv)
{
    card = (mca_serial_t *) priv;
    return 0;
}

static int selected;   /* card selected feedback */
static int watched[8]; /* how many handlers report each SERIAL n */

static int
serial_n(uint16_t addr)
{
    for (int i = 0; i < 8; i++) {
        if (serial_ports[i].address == addr)
            return i;
    }
    CHECK(0);
    return -1;
}

void
mca_feedback_set(void)
{
    selected = 1;
}

void
io_sethandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t addr, void *priv),
              UNUSED(uint16_t (*inw)(uint16_t addr, void *priv)), UNUSED(uint32_t (*inl)(uint16_t addr, void *priv)),
              void (*outb)(uint16_t addr, uint8_t val, void *priv),
              UNUSED(void (*outw)(uint16_t addr, uint16_t val, void *priv)),
              UNUSED(void (*outl)(uint16_t addr, uint32_t val, void *priv)), void *priv)
{
    CHECK(size == 8);
    watched[serial_n(base)]++;

    /* A read or write of the port reports the card and changes nothing. */
    selected = 0;
    CHECK((inb(base, priv) == 0xff) && selected);
    selected = 0;
    outb(base, 0x55, priv);
    CHECK(selected);
}

void
io_removehandler(uint16_t base, UNUSED(uint16_t size), UNUSED(uint8_t (*inb)(uint16_t addr, void *priv)),
                 UNUSED(uint16_t (*inw)(uint16_t addr, void *priv)), UNUSED(uint32_t (*inl)(uint16_t addr, void *priv)),
                 UNUSED(void (*outb)(uint16_t addr, uint8_t val, void *priv)),
                 UNUSED(void (*outw)(uint16_t addr, uint16_t val, void *priv)),
                 UNUSED(void (*outl)(uint16_t addr, uint32_t val, void *priv)), UNUSED(void *priv))
{
    watched[serial_n(base)] = 0; /* removes all that are the same */
}

static uint16_t
card_id(void)
{
    return mca_serial_pos_read(0x100, card) | (mca_serial_pos_read(0x101, card) << 8);
}

int
main(void)
{
    static const uint16_t addresses[8] = { 0x3f8, 0x2f8, 0x3220, 0x3228, 0x4220, 0x4228, 0x5220, 0x5228 };
    void                 *dev;

    com_ports[2].enabled = com_ports[3].enabled = 1;
    dev = mca_serial_init(&ibm_mca_serial_device);

    CHECK(dev == card);

    /* Both ports are off the bus until they are set up. */
    CHECK(card_id() == 0xeeff);
    CHECK((uarts[2].base_address == 0) && (uarts[3].base_address == 0));
    CHECK((uarts[2].irq == 0xff) && (uarts[3].irq == 0xff));
    CHECK(!mca_serial_feedback(card));

    /* As in the Mopar Diagnostic System: SERIAL 3 and SERIAL 4. */
    mca_serial_pos_write(0x102, 0xb5, card);
    CHECK((uarts[2].base_address == 0x3220) && (uarts[2].irq == 3));
    CHECK((uarts[3].base_address == 0x3228) && (uarts[3].irq == 3));
    CHECK(mca_serial_feedback(card));
    for (int i = 0; i < 8; i++)
        CHECK(watched[i] == ((i == 2) || (i == 3)));

    /* Both at SERIAL 1, then one moves to SERIAL 8: the other stays. */
    mca_serial_pos_write(0x102, 0x81, card);
    mca_serial_pos_write(0x102, 0xf1, card);
    CHECK((watched[0] > 0) && (watched[7] > 0));

    /* Every choice of address, for each connector. */
    for (int i = 0; i < 8; i++) {
        const int other = (i + 1) & 7;

        mca_serial_pos_write(0x102, 0x81 | (other << 4) | (i << 1), card);
        CHECK((uarts[2].base_address == addresses[i]) && (uarts[2].irq == ((i == 0) ? 4 : 3)));
        CHECK((uarts[3].base_address == addresses[other]) && (uarts[3].irq == ((other == 0) ? 4 : 3)));
    }

    /* The ID cannot be written, the settings read back. */
    mca_serial_pos_write(0x100, 0x55, card);
    CHECK(card_id() == 0xeeff);
    mca_serial_pos_write(0x102, 0xb5, card);
    CHECK(mca_serial_pos_read(0x102, card) == 0xb5);
    CHECK((mca_serial_pos_read(0x103, card) == 0xff) && (mca_serial_pos_read(0x106, card) == 0xb5));

    /* Connector 2 off, the card off, and channel reset. */
    mca_serial_pos_write(0x102, 0x35, card);
    CHECK((uarts[2].base_address == 0x3220) && (uarts[3].base_address == 0));
    CHECK((uarts[2].irq == 3) && (uarts[3].irq == 0xff));
    mca_serial_pos_write(0x102, 0xb4, card);
    CHECK((uarts[2].base_address == 0) && (uarts[3].base_address == 0));
    CHECK((uarts[2].irq == 0xff) && (uarts[3].irq == 0xff));
    mca_serial_pos_write(0x102, 0xb5, card);
    CHECK((uarts[2].irq == 3) && (uarts[3].irq == 3));
    mca_serial_reset(card);
    CHECK((uarts[2].base_address == 0) && (uarts[3].base_address == 0));
    CHECK((uarts[2].irq == 0xff) && (uarts[3].irq == 0xff));
    for (int i = 0; i < 8; i++)
        CHECK(watched[i] == 0);

    /* POS cannot make a COM port disabled in Settings respond on the bus. */
    com_ports[2].enabled = 0;
    mca_serial_pos_write(0x102, 0xb5, card);
    CHECK(!watched[2] && watched[3] && mca_serial_feedback(card));
    mca_serial_pos_write(0x102, 0x35, card);
    CHECK(!watched[2] && !watched[3] && !mca_serial_feedback(card));
    com_ports[3].enabled = 0;
    mca_serial_pos_write(0x102, 0xb5, card);
    CHECK(!watched[2] && !watched[3] && !mca_serial_feedback(card));
    CHECK(card_id() == 0xeeff && mca_serial_pos_read(0x102, card) == 0xb5);
    com_ports[2].enabled = 1;
    mca_serial_pos_write(0x102, 0xb5, card);
    CHECK(watched[2] && !watched[3] && mca_serial_feedback(card));
    mca_serial_reset(card);
    mca_serial_close(dev);

    printf("PASS\n");
    return 0;
}
