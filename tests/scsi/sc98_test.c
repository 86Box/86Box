/* Exercises the real I-O DATA SC-98II adapter model and its WD33C93B core
 * (board registers, indirect register pair, ROM banking and reset bookkeeping) without
 * redistributing firmware.  The 8 KiB option ROM is replaced by synthetic
 * banks whose first byte identifies the bank, as in the PC-9801-55 test. */
#include "../../src/scsi/scsi_iodata_sc98.c"

double   cpuclock = 1000000.0;
uint64_t tsc      = 0;

static unsigned checks, failures;
static unsigned irq_mask, irq_assertions;
static unsigned dma_drq, dma_position, dma_accept = 1, dma_limit = 16;
static unsigned invalidate_calls, flush_calls, exec_sets;
static unsigned rom_variants   = 1;
static unsigned configured_irq = 5, configured_id = 7, configured_base = 0x0cc0;
static int      configured_rom = 0xdc000;
static const char *configured_bios = "sc98bios_107";

static uint8_t (*io_read)(uint16_t, void *);
static void (*io_write)(uint16_t, uint8_t, void *);
static mem_mapping_t *rom_mapping;
static uint8_t        dma_sink[1024];

#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                \
        }                                                              \
    } while (0)

void(pclog)(const char *fmt, ...)
{
    (void) fmt;
}
void(pclog_ex)(const char *fmt, va_list ap)
{
    (void) fmt;
    (void) ap;
}
void
picint_common(uint16_t mask, int level, int set, uint8_t *p)
{
    (void) level;
    (void) p;
    if (set) {
        irq_mask |= mask;
        irq_assertions++;
    } else
        irq_mask &= ~mask;
}
void
dma_set_drq(int ch, int set)
{
    CHECK(ch == (int) 0 || ch == 2 || ch == 3);
    dma_drq = !!set;
}
int
dma_channel_read(int ch)
{
    (void) ch;
    if (!dma_accept || (dma_position >= dma_limit) || (dma_position >= sizeof(dma_sink)))
        return DMA_NODATA;
    return dma_sink[dma_position++];
}
int
dma_channel_write(int ch, uint16_t value)
{
    (void) ch;
    if (!dma_accept || (dma_position >= dma_limit) || (dma_position >= sizeof(dma_sink)))
        return DMA_NODATA;
    dma_sink[dma_position++] = (uint8_t) value;
    return 0;
}
/* Timers never expire here. */
void
timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, int start_timer)
{
    timer->callback = callback;
    timer->priv     = priv;
    timer->flags    = start_timer ? TIMER_ENABLED : 0;
}
void
timer_on_auto(pc_timer_t *timer, double period)
{
    CHECK(period > 0.0);
    timer->period = period;
    timer->flags |= TIMER_ENABLED;
}
void
timer_stop(pc_timer_t *timer)
{
    timer->flags &= ~TIMER_ENABLED;
}
void
timer_disable(pc_timer_t *timer)
{
    timer->flags &= ~TIMER_ENABLED;
}
double
pc98_dma_byte_us(int channel)
{
    (void) channel;
    return 1.6;
}
double
scsi_bus_get_speed(uint8_t bus)
{
    (void) bus;
    return 5000000.0;
}
int
device_get_config_int(const char *name)
{
    if (!strcmp(name, "base"))
        return (int) configured_base;
    if (!strcmp(name, "irq"))
        return (int) configured_irq;
    if (!strcmp(name, "scsi_id"))
        return (int) configured_id;
    if (!strcmp(name, "dma"))
        return 0;
    return 0;
}
int
device_get_config_hex20(const char *name)
{
    (void) name;
    return configured_rom;
}
const char *
device_get_config_bios(const char *name)
{
    (void) name;
    return configured_bios;
}
const char *
device_get_bios_file(const device_t *d, const char *name, unsigned int n)
{
    (void) d;
    (void) n;
    if (name && !strcmp(name, "sc98bios_103"))
        return SC98_BIOS_103;
    if (name && !strcmp(name, "sc98bios_div0_107"))
        return SC98_BIOS_DIV0_107;
    if (name && !strcmp(name, "sc98bios_107"))
        return SC98_BIOS_107;
    return NULL;
}
int
rom_present(const char *path)
{
    if (strstr(path, "SC98BIOS_DIV0.107"))
        return (rom_variants & 4) != 0;
    if (strstr(path, "SC98BIOS.107"))
        return (rom_variants & 1) != 0;
    if (strstr(path, "SC98BIOS.103"))
        return (rom_variants & 2) != 0;
    return 0;
}
int
rom_init(rom_t *r, const char *fn, uint32_t addr, int size, int mask, int offset, uint32_t flags)
{
    CHECK(size == SC98_ROM_SIZE && mask == (SC98_ROM_SIZE - 1) && offset == 0);
    CHECK(flags == MEM_MAPPING_EXTERNAL);
    CHECK(fn != NULL);
    r->rom = calloc(1, (size_t) size);
    if (!r->rom)
        abort();
    /* Bank 0 answers 0x01 everywhere, bank 1 answers 0x02. */
    memset(r->rom, 0x01, SC98_ROM_WINDOW_SIZE);
    memset(r->rom + SC98_ROM_WINDOW_SIZE, 0x02, SC98_ROM_WINDOW_SIZE);
    r->rom[0] = 0x10;
    r->rom[SC98_ROM_WINDOW_SIZE] = 0x20;
    r->mapping.base = addr;
    r->mapping.size = size;
    r->mapping.exec = r->rom;
    rom_mapping     = &r->mapping;
    return 0;
}
void
mem_mapping_set_addr(mem_mapping_t *m, uint32_t addr, uint32_t size)
{
    m->base = addr;
    m->size = size;
}
void
mem_mapping_set_handler(mem_mapping_t *m,
                        uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *), uint32_t (*rl)(uint32_t, void *),
                        void (*wb)(uint32_t, uint8_t, void *), void (*ww)(uint32_t, uint16_t, void *), void (*wl)(uint32_t, uint32_t, void *))
{
    m->read_b  = rb;
    m->read_w  = rw;
    m->read_l  = rl;
    m->write_b = wb;
    m->write_w = ww;
    m->write_l = wl;
}
void
mem_mapping_set_p(mem_mapping_t *m, void *p)
{
    m->priv = p;
}
void
mem_mapping_set_exec(mem_mapping_t *m, uint8_t *exec)
{
    m->exec = exec;
    exec_sets++;
}
void
mem_mapping_disable(mem_mapping_t *m)
{
    m->enable = 0;
}
void
mem_invalidate_range(uint32_t start_addr, uint32_t end_addr)
{
    CHECK(start_addr <= end_addr);
    invalidate_calls++;
}
void
flushmmucache(void)
{
    flush_calls++;
}
void
io_sethandler(uint16_t base, uint16_t size,
              uint8_t (*rb)(uint16_t, void *), uint16_t (*rw)(uint16_t, void *), uint32_t (*rl)(uint16_t, void *),
              void (*wb)(uint16_t, uint8_t, void *), void (*ww)(uint16_t, uint16_t, void *), void (*wl)(uint16_t, uint32_t, void *), void *p)
{
    (void) rw;
    (void) rl;
    (void) ww;
    (void) wl;
    if (size == 8) {
        io_read  = rb;
        io_write = wb;
    }
    (void) base;
    (void) p;
}
void
io_removehandler(uint16_t base, uint16_t size,
                 uint8_t (*rb)(uint16_t, void *), uint16_t (*rw)(uint16_t, void *), uint32_t (*rl)(uint16_t, void *),
                 void (*wb)(uint16_t, uint8_t, void *), void (*ww)(uint16_t, uint16_t, void *), void (*wl)(uint16_t, uint32_t, void *), void *p)
{
    (void) base;
    (void) size;
    (void) rb;
    (void) rw;
    (void) rl;
    (void) wb;
    (void) ww;
    (void) wl;
    (void) p;
}
uint8_t
scsi_get_bus(void)
{
    return 0;
}
void
scsi_bus_set_speed(uint8_t bus, double speed)
{
    (void) bus;
    (void) speed;
}

/* ---- helpers ---------------------------------------------------------- */

static uint8_t
io_in(void *dev, uint16_t off)
{
    return io_read((uint16_t) (((sc98_t *) dev)->io_base + off), dev);
}

static void
io_out(void *dev, uint16_t off, uint8_t value)
{
    io_write((uint16_t) (((sc98_t *) dev)->io_base + off), value, dev);
}

static void
board_write(void *dev, uint8_t reg, uint8_t value)
{
    io_out(dev, 0, reg);
    io_out(dev, 2, value);
}

static uint8_t
board_read(void *dev, uint8_t reg)
{
    io_out(dev, 0, reg);
    return io_in(dev, 2);
}

static void
close_adapter(void *dev)
{
    /* sc98_close() releases the ROM window and the board structure itself;
     * the production memory map stays linked to the core's mapping list,
     * which this isolated harness does not own. */
    scsi_iodata_sc98_device.close(dev);
}

/* ---- tests ------------------------------------------------------------ */

static void
test_reset_state(void *dev)
{
    sc98_t *d = (sc98_t *) dev;

    scsi_iodata_sc98_device.reset(dev);
    /* The option ROM probes for bit 1 set (ready) and bit 3 clear (idle). */
    CHECK(d->board_regs[0x37] == SC98_STATUS_READY);
    CHECK((d->board_regs[0x37] & 0x02) != 0);
    CHECK((d->board_regs[0x37] & SC98_STATUS_CONFIG_BUSY) == 0);
    CHECK(d->memory_bank == 0);
    CHECK(d->board_dma_status == 0);
    CHECK(d->board_addr == 0);
    CHECK(d->wd.addr == 0);
    CHECK(d->wd.own_id == (uint8_t) configured_id);
    CHECK(d->wd.regs[WD33C93B_SOURCE_ID] == (uint8_t) configured_id);
    CHECK(d->wd.regs[WD33C93B_SCSI_STATUS] == WD33C93B_CSR_RESET);
    CHECK(d->irq_pending == 0);
    CHECK(irq_mask == 0);
    /* The indirect port pair reports the ASR at base+0. */
    CHECK(io_in(dev, 0) == d->wd.regs[WD33C93B_AUX_STATUS]);
    /* base+4 exposes the configured DMA channel. */
    CHECK(io_in(dev, 4) == 0);
}

static void
test_config_gate(void *dev)
{
    sc98_t *d = (sc98_t *) dev;

    scsi_iodata_sc98_device.reset(dev);
    /* Pretend a previous probe left the busy bit set. */
    d->board_regs[0x37] = (uint8_t) (SC98_STATUS_CONFIG_BUSY | 0x10);
    board_write(dev, SC98_REG_CONFIG_GATE, 0x00);
    CHECK(d->board_regs[0x37] == (SC98_STATUS_CONFIG_BUSY | 0x10));
    board_write(dev, SC98_REG_CONFIG_GATE, SC98_CONFIG_ENABLE);
    CHECK((d->board_regs[0x37] & SC98_STATUS_CONFIG_BUSY) == 0);
    CHECK((d->board_regs[0x37] & SC98_STATUS_READY) != 0);
    CHECK(d->board_regs[0x37] == (SC98_STATUS_READY | 0x10));
    CHECK(d->board_regs[SC98_REG_CONFIG_GATE] == SC98_CONFIG_ENABLE);
    CHECK(board_read(dev, SC98_REG_CONFIG_GATE) == SC98_CONFIG_ENABLE);
    /* A wrong value keeps the busy bit and does not set ready. */
    d->board_regs[0x37] = SC98_STATUS_CONFIG_BUSY;
    board_write(dev, SC98_REG_CONFIG_GATE, 0x0d);
    CHECK(d->board_regs[0x37] == SC98_STATUS_CONFIG_BUSY);
}

static void
test_board_register_indirection(void *dev)
{
    sc98_t *d = (sc98_t *) dev;

    scsi_iodata_sc98_device.reset(dev);
    /* Every board register index must stay in range even for 0x80..0xFF. */
    io_out(dev, 0, 0xff);
    CHECK(d->board_addr < SC98_BOARD_REGS);
    CHECK(d->board_addr == (uint8_t) (0xff & (SC98_BOARD_REGS - 1)));
    io_out(dev, 2, 0xa5);
    CHECK(d->board_regs[d->board_addr] == 0xa5);
    CHECK(board_read(dev, 0xff) == 0xa5);
    CHECK(board_read(dev, 0x7f) == 0xa5);

    /* Walking every index must stay in range and leave the WD indirect
       address pointing at a valid register after each access. */
    for (unsigned i = 0; i < 256; i++) {
        io_out(dev, 0, (uint8_t) i);
        CHECK(d->board_addr < SC98_BOARD_REGS);
        (void) io_in(dev, 2);
        CHECK(d->wd.addr < WD33C93B_REG_COUNT);
        CHECK(d->board_addr < SC98_BOARD_REGS);
    }

    /* Board addresses below WD33C93B_REG_COUNT go to the WD indirect port and
       return the next WD register plus its post-increment address. */
    io_out(dev, 0, WD33C93B_TARGET_LUN);
    CHECK(d->board_addr == WD33C93B_TARGET_LUN);
    CHECK(d->wd.addr == WD33C93B_TARGET_LUN);
    io_out(dev, 2, 0x07);
    CHECK(d->wd.regs[WD33C93B_TARGET_LUN] == 0x07);
    CHECK(d->board_addr == (uint8_t) ((WD33C93B_TARGET_LUN + 1) & (WD33C93B_REG_COUNT - 1)));
    io_out(dev, 0, WD33C93B_TARGET_LUN);
    CHECK(io_in(dev, 2) == 0x07);
    CHECK(d->board_addr == (uint8_t) (WD33C93B_TARGET_LUN + 1));
}

static void
test_host_irq_register(void *dev)
{
    /* Bits 0..2 carry the host SCSI id, bits 3..5 the jumpered IRQ code. */
    static const struct { unsigned irq, code; } expect[] = {
        { 3, 0x00 }, { 5, 0x08 }, { 6, 0x10 }, { 9, 0x18 }, { 12, 0x20 }, { 13, 0x28 }
    };

    scsi_iodata_sc98_device.reset(dev);
    for (size_t i = 0; i < sizeof(expect) / sizeof(expect[0]); i++) {
        configured_irq = expect[i].irq;
        ((sc98_t *) dev)->irq = (uint8_t) expect[i].irq;
        scsi_iodata_sc98_device.reset(dev);
        CHECK(((sc98_t *) dev)->source_id == (uint8_t) configured_id);
        CHECK((board_read(dev, SC98_REG_HOST_IRQ) & 7) == (configured_id & 7));
        CHECK((board_read(dev, SC98_REG_HOST_IRQ) & 0x38) == expect[i].code);
    }
    configured_irq          = 5;
    ((sc98_t *) dev)->irq = 5;
    scsi_iodata_sc98_device.reset(dev);
    CHECK(board_read(dev, SC98_REG_HOST_IRQ) == (uint8_t) ((configured_id & 7) | 0x08));
}

static void
enter_fifo_read(sc98_t *d)
{
    d->wd.state          = WD33C93B_STATE_TRANSFER;
    d->wd.scsibus.bus_out = SCSI_PHASE_DATA_IN;
}

static void
test_fifo_routes_incoming_dma(void *dev)
{
    sc98_t *d = (sc98_t *) dev;

    scsi_iodata_sc98_device.reset(dev);
    irq_mask = 0;
    memset(dma_sink, 0xa5, sizeof(dma_sink));
    dma_position = 0;
    dma_accept   = 0;
    board_write(dev, SC98_REG_BOARD_STATUS, SC98_BOARD_FIFO_ENABLE);
    /* This flag selects the board FIFO, not polled transfers inside the WD.
       The controller's DMA-select bits must remain intact. */
    board_write(dev, WD33C93B_CONTROL, WD33C93B_CONTROL_DM_BURST | WD33C93B_CONTROL_HA);
    CHECK((d->wd.regs[WD33C93B_CONTROL] & WD33C93B_CONTROL_DM) == WD33C93B_CONTROL_DM_BURST);
    CHECK((d->wd.regs[WD33C93B_CONTROL] & WD33C93B_CONTROL_HA) != 0);
    CHECK(d->wd.tx_mode == WD33C93B_TX_DMA_IN);
    CHECK(sc98_dma_enabled(dev) == 0);
    CHECK(d->fifo_count == 0);

    enter_fifo_read(d);
    CHECK(sc98_fifo_capture(dev));
    CHECK(sc98_dma_enabled(dev) != 0);
    uint8_t byte = 0x11;
    CHECK(sc98_dma_read(dev, &byte) == -1);
    CHECK(byte == 0x11);
    CHECK(sc98_dma_write(dev, 0xa5) == 0);
    CHECK(sc98_dma_write(dev, 0x5a) == 0);
    CHECK(sc98_dma_write(dev, 0x3c) == 0);
    CHECK(d->fifo_count == 3);
    CHECK(d->fifo_head == 0);
    CHECK(dma_position == 0);
    CHECK(dma_sink[0] == 0xa5);
    /* The host reads 256 bytes at a time while the transfer runs, and whatever
       is left once it has ended. */
    CHECK((board_read(dev, SC98_REG_BOARD_STATUS) & SC98_BOARD_FIFO_READY) == 0);
    d->fifo_count = SC98_FIFO_CHUNK;
    CHECK((board_read(dev, SC98_REG_BOARD_STATUS) & SC98_BOARD_FIFO_READY) != 0);
    d->fifo_count = 3;
    d->wd.state   = WD33C93B_STATE_IDLE;
    CHECK((board_read(dev, SC98_REG_BOARD_STATUS) & SC98_BOARD_FIFO_READY) != 0);

    /* Draining the byte port returns the captured bytes in order without
       disturbing the controller's temporarily selected register. */
    io_out(dev, 0, WD33C93B_TRANSFER_COUNT_LSB);
    const uint8_t latched = d->wd.addr;
    d->wd.regs[WD33C93B_AUX_STATUS] = 0;
    CHECK(io_in(dev, 6) == 0xa5);
    CHECK(io_in(dev, 6) == 0x5a);
    CHECK(d->fifo_head == 2 && d->fifo_count == 1);
    CHECK((board_read(dev, SC98_REG_BOARD_STATUS) & SC98_BOARD_FIFO_READY) != 0);
    CHECK(io_in(dev, 6) == 0x3c);
    CHECK(d->fifo_count == 0);
    CHECK((board_read(dev, SC98_REG_BOARD_STATUS) & SC98_BOARD_FIFO_READY) == 0);
    CHECK(d->wd.addr == latched);
    CHECK(d->board_addr == SC98_REG_BOARD_STATUS);

    enter_fifo_read(d);

    /* The ring wraps at 64 KiB. */
    d->fifo_head  = SC98_FIFO_SIZE - 1;
    d->fifo_count = 0;
    CHECK(sc98_dma_write(dev, 0xc1) == 0);
    CHECK(sc98_dma_write(dev, 0xd2) == 0);
    CHECK(d->fifo_head == SC98_FIFO_SIZE - 1 && d->fifo_count == 2);
    CHECK(io_in(dev, 6) == 0xc1);
    CHECK(d->fifo_head == 0 && d->fifo_count == 1);
    CHECK(io_in(dev, 6) == 0xd2);
    CHECK(d->fifo_head == 1 && d->fifo_count == 0);

    /* An outgoing transfer uses the controller's polled data port. */
    d->wd.scsibus.bus_out = SCSI_PHASE_DATA_OUT;
    CHECK(!sc98_fifo_capture(dev));
    CHECK(sc98_dma_enabled(dev) == 0);
    CHECK(sc98_dma_write(dev, 0x77) == -1);
    CHECK(d->fifo_count == 0);

    /* A full board buffer leaves the byte with the controller. */
    d->wd.scsibus.bus_out = SCSI_PHASE_DATA_IN;
    d->fifo_head          = 0;
    d->fifo_count         = SC98_FIFO_SIZE;
    CHECK(sc98_dma_write(dev, 0x77) == -1);
    CHECK(d->fifo_count == SC98_FIFO_SIZE);
    d->fifo_count = 0;

    /* Opening the host DMA gate restores transfers directly to DMA memory. */
    dma_accept = 1;
    io_out(dev, 4, 0x01);
    CHECK(d->board_dma_status == 1);
    CHECK(dma_position == 0);
    CHECK(sc98_dma_write(dev, 0x5b) == 0);
    CHECK(dma_position == 1 && dma_sink[0] == 0x5b);
    CHECK(d->fifo_count == 0);
    CHECK(sc98_dma_read(dev, &byte) == 0);
    CHECK(byte == 0xa5);
    CHECK(dma_position == 2);
    io_out(dev, 4, 0x02);
    CHECK(d->board_dma_status == 0);
    dma_accept = 1;
    scsi_iodata_sc98_device.reset(dev);
}

static void
test_fifo_status_bit(void *dev)
{
    sc98_t *d = (sc98_t *) dev;

    scsi_iodata_sc98_device.reset(dev);
    d->board_regs[SC98_REG_BOARD_STATUS] = SC98_BOARD_FIFO_ENABLE;
    d->wd.regs[WD33C93B_AUX_STATUS] = 0x00;
    CHECK((board_read(dev, SC98_REG_BOARD_STATUS) & SC98_BOARD_FIFO_READY) == 0);
    /* The same status bit also covers captured bytes when DBR is clear. */
    d->fifo_count = 1;
    CHECK((board_read(dev, SC98_REG_BOARD_STATUS) & SC98_BOARD_FIFO_READY) != 0);
    d->fifo_count = 0;
    CHECK((board_read(dev, SC98_REG_BOARD_STATUS) & SC98_BOARD_FIFO_READY) == 0);
    d->wd.regs[WD33C93B_AUX_STATUS] |= WD33C93B_ASR_DBR;
    CHECK((board_read(dev, SC98_REG_BOARD_STATUS) & SC98_BOARD_FIFO_READY) != 0);
    /* Bit 0 is only synthesised while the FIFO enable is set. */
    d->board_regs[SC98_REG_BOARD_STATUS] = 0x00;
    CHECK((board_read(dev, SC98_REG_BOARD_STATUS) & SC98_BOARD_FIFO_READY) == 0);
    d->wd.regs[WD33C93B_AUX_STATUS] = 0x00;
}

static void
test_fifo_port_preserves_address(void *dev)
{
    sc98_t *d = (sc98_t *) dev;

    scsi_iodata_sc98_device.reset(dev);
    io_out(dev, 0, WD33C93B_TRANSFER_COUNT_LSB);
    const uint8_t latched = d->wd.addr;
    /* Reading base+6 must go through the WD data register. */
    d->wd.regs[WD33C93B_AUX_STATUS] |= WD33C93B_ASR_DBR;
    d->wd.fifo[0]    = 0x5c;
    d->wd.fifo_r     = 0;
    d->wd.fifo_w     = 1;
    d->wd.fifo_cnt   = 1;
    const uint8_t val = io_in(dev, 6);
    CHECK(val == 0x5c);
    CHECK(d->wd.addr == latched);
    CHECK(d->board_addr == latched);

    /* Writing base+6 likewise targets only the data register. */
    d->wd.regs[WD33C93B_AUX_STATUS] |= WD33C93B_ASR_DBR;
    io_out(dev, 6, 0x3a);
    CHECK(d->wd.addr == latched);
    CHECK(d->board_addr == latched);
    CHECK(d->wd.regs[WD33C93B_DATA] == 0x3a);
    d->wd.regs[WD33C93B_AUX_STATUS] = 0x00;
}

static void
test_fifo_completion_irq(void *dev)
{
    sc98_t *d = (sc98_t *) dev;

    scsi_iodata_sc98_device.reset(dev);
    irq_mask = 0;
    board_write(dev, SC98_REG_BOARD_CTRL, SC98_CTRL_IRQ_ENABLE);
    board_write(dev, SC98_REG_BOARD_STATUS, SC98_BOARD_FIFO_ENABLE);
    enter_fifo_read(d);
    CHECK(sc98_dma_write(dev, 0x12) == 0);
    CHECK(sc98_dma_write(dev, 0x34) == 0);

    /* Completion is held while the host still has data to collect. */
    sc98_irq(dev, 1);
    CHECK(d->irq_pending == 1 && d->irq_deferred == 1);
    CHECK(d->irq_line == 0 && irq_mask == 0);
    CHECK(io_in(dev, 6) == 0x12);
    CHECK(d->irq_pending == 1 && d->irq_deferred == 1);
    CHECK(d->irq_line == 0 && irq_mask == 0);
    CHECK(io_in(dev, 6) == 0x34);
    CHECK(d->irq_deferred == 0 && d->irq_pending == 1);
    CHECK(d->irq_line == 1 && irq_mask == (1u << configured_irq));
    sc98_irq(dev, 0);
    CHECK(d->irq_pending == 0 && d->irq_line == 0 && irq_mask == 0);

    /* With the host DMA gate open there is no FIFO to drain, so a
       completion interrupt is not delayed even if stale bytes exist. */
    d->fifo_head        = 0;
    d->fifo_count       = 1;
    d->board_dma_status = 1;
    sc98_irq(dev, 1);
    CHECK(d->irq_deferred == 0 && d->irq_pending == 1);
    CHECK(d->irq_line == 1 && irq_mask == (1u << configured_irq));
    sc98_irq(dev, 0);
    d->board_dma_status = 0;
    CHECK(d->irq_pending == 0 && d->irq_line == 0 && irq_mask == 0);

    /* A fresh controller command discards any undispatched IRQ. */
    CHECK(sc98_dma_write(dev, 0x56) == 0);
    sc98_irq(dev, 1);
    CHECK(d->irq_deferred == 1);
    board_write(dev, WD33C93B_COMMAND, WD33C93B_CMD_RESET);
    CHECK(d->fifo_head == 0 && d->fifo_count == 0 && d->irq_deferred == 0);
    scsi_iodata_sc98_device.reset(dev);
    CHECK(d->fifo_head == 0 && d->fifo_count == 0 && d->irq_deferred == 0);
}

static void
test_rom_banking(void *dev)
{
    sc98_t *d = (sc98_t *) dev;

    scsi_iodata_sc98_device.reset(dev);
    CHECK(rom_mapping->base == 0xdc000 && rom_mapping->size == SC98_ROM_WINDOW_SIZE);
    CHECK(rom_mapping->priv == dev);
    CHECK(rom_mapping->read_b(0xdc000, dev) == 0x10);
    CHECK(rom_mapping->read_w(0xdc000, dev) == (uint16_t) (0x10 | (0x01 << 8)));
    CHECK(rom_mapping->read_l(0xdc004, dev) == 0x01010101u);
    CHECK(d->rom_window_dirty == 0);

    const unsigned invalidates = invalidate_calls;
    const unsigned flushes     = flush_calls;
    board_write(dev, SC98_REG_BOARD_CTRL, SC98_CTRL_ROM_BANK);
    CHECK(rom_mapping->read_b(0xdc000, dev) == 0x20);
    CHECK(rom_mapping->exec[0] == 0x20);
    CHECK(d->rom_window_dirty == 1);
    /* Switching the window must discard translated and compiled code. */
    CHECK(invalidate_calls == (invalidates + 1));
    CHECK(flush_calls == (flushes + 1));

    /* Writing the same bit again is not a bank change. */
    board_write(dev, SC98_REG_BOARD_CTRL, SC98_CTRL_ROM_BANK | SC98_CTRL_IRQ_ENABLE);
    CHECK(invalidate_calls == (invalidates + 1));
    CHECK(flush_calls == (flushes + 1));
    CHECK(d->rom_window_dirty == 1);

    /* Returning to bank 0 is a bank change again. */
    board_write(dev, SC98_REG_BOARD_CTRL, 0x00);
    CHECK(rom_mapping->read_b(0xdc000, dev) == 0x10);
    CHECK(invalidate_calls == (invalidates + 2));

    /* A board reset while dirty still has to discard the stale blocks
       once, and only once. */
    board_write(dev, SC98_REG_BOARD_CTRL, SC98_CTRL_ROM_BANK);
    const unsigned before_reset = invalidate_calls;
    CHECK(d->rom_window_dirty == 1);
    scsi_iodata_sc98_device.reset(dev);
    CHECK(d->rom_window_dirty == 0);
    CHECK(invalidate_calls == (before_reset + 1));
    scsi_iodata_sc98_device.reset(dev);
    CHECK(invalidate_calls == (before_reset + 1));
}

static void
test_config_options(void)
{
    CHECK(!strcmp(sc98_config[0].name, "bios_ver"));
    CHECK(sc98_config[0].type == CONFIG_BIOS);
    CHECK(sc98_config[0].bios[0].files_no == 1 && !strcmp(sc98_config[0].bios[0].internal_name, "sc98bios_107"));
    CHECK(!strcmp(sc98_config[0].bios[0].files[0], SC98_BIOS_107));
    CHECK(sc98_config[0].bios[1].files_no == 1 && !strcmp(sc98_config[0].bios[1].internal_name, "sc98bios_103"));
    CHECK(!strcmp(sc98_config[0].bios[1].files[0], SC98_BIOS_103));
    CHECK(sc98_config[0].bios[2].files_no == 1 && !strcmp(sc98_config[0].bios[2].internal_name, "sc98bios_div0_107"));
    CHECK(!strcmp(sc98_config[0].bios[2].files[0], SC98_BIOS_DIV0_107));
    CHECK(sc98_config[0].bios[3].files_no == 0);

    CHECK(!strcmp(sc98_config[1].name, "bios_addr"));
    CHECK(sc98_config[1].type == CONFIG_HEX20);
    CHECK(!strcmp(sc98_config[1].selection[0].description, "None"));
    CHECK(sc98_config[1].selection[0].value == 0);
    CHECK(sc98_config[1].selection[1].value == 0xd0000);
    CHECK(sc98_config[1].default_int == 0xdc000);
}

static void
test_rom_variants(void)
{
    static const char *const ids[]      = { "sc98bios_107", "sc98bios_103", "sc98bios_div0_107" };
    static const char *const files[]    = { SC98_BIOS_107, SC98_BIOS_103, SC98_BIOS_DIV0_107 };
    static const unsigned      present[] = { 1, 2, 4 };

    for (unsigned i = 0; i < 3; i++) {
        configured_bios = ids[i];
        rom_variants    = present[i];
        rom_mapping     = NULL;
        CHECK(rom_present(files[i]));
        void *dev = scsi_iodata_sc98_device.init(&scsi_iodata_sc98_device);
        CHECK(dev != NULL);
        if (dev) {
            CHECK(((sc98_t *) dev)->rom_addr == 0xdc000);
            CHECK(rom_mapping != NULL && rom_mapping->priv == dev);
            CHECK(rom_mapping != NULL && rom_mapping->base == 0xdc000 && rom_mapping->size == SC98_ROM_WINDOW_SIZE);
            close_adapter(dev);
        }
    }

    /* Selecting an absent dump fails initialization even when another is installed. */
    configured_bios = "sc98bios_div0_107";
    rom_variants    = 1;
    CHECK(scsi_iodata_sc98_device.init(&scsi_iodata_sc98_device) == NULL);
    configured_bios = "sc98bios_107";
    rom_variants    = 1;
    rom_mapping     = NULL;
}

static void
test_rom_disabled(void)
{
    const int    saved_rom     = configured_rom;
    const char  *saved_bios    = configured_bios;
    const unsigned saved_variants = rom_variants;

    configured_rom  = 0;
    configured_bios = "sc98bios_107";
    rom_variants    = 1;
    rom_mapping     = NULL;
    CHECK(scsi_iodata_sc98_device.available());
    void *dev       = scsi_iodata_sc98_device.init(&scsi_iodata_sc98_device);
    CHECK(dev != NULL);
    if (dev) {
        sc98_t *d = (sc98_t *) dev;
        CHECK(d->bios == NULL);
        CHECK(d->rom_addr == 0);
        CHECK(board_read(dev, SC98_REG_BOARD_STATUS) == SC98_STATUS_READY);
        const unsigned invalidates = invalidate_calls;
        const unsigned flushes     = flush_calls;
        board_write(dev, SC98_REG_BOARD_CTRL, SC98_CTRL_ROM_BANK);
        CHECK(d->memory_bank == SC98_CTRL_ROM_BANK);
        CHECK(d->rom_window_dirty == 0);
        CHECK(invalidate_calls == invalidates && flush_calls == flushes);
        scsi_iodata_sc98_device.reset(dev);
        CHECK(d->memory_bank == 0 && d->bios == NULL);
        close_adapter(dev);
    }

    configured_rom  = saved_rom;
    configured_bios = saved_bios;
    rom_variants    = saved_variants;
    rom_mapping     = NULL;
}

static void
test_dma_gate(void *dev)
{
    sc98_t *d = (sc98_t *) dev;

    scsi_iodata_sc98_device.reset(dev);
    CHECK(sc98_dma_enabled(dev) == 0);
    io_out(dev, 4, 0x01);
    CHECK(d->board_dma_status == 1);
    CHECK(sc98_dma_enabled(dev) != 0);
    io_out(dev, 4, 0x02);
    CHECK(d->board_dma_status == 0);
    CHECK(sc98_dma_enabled(dev) == 0);
    /* Unknown gate values are ignored. */
    io_out(dev, 4, 0x03);
    CHECK(d->board_dma_status == 0);
    CHECK(io_in(dev, 4) == (d->dma_channel & 0x03));

    /* The DMA callbacks refuse to move data while the gate is shut. */
    uint8_t byte = 0x11;
    CHECK(sc98_dma_read(dev, &byte) == -1);
    CHECK(byte == 0x11);
    CHECK(sc98_dma_write(dev, 0x22) == -1);
    io_out(dev, 4, 0x01);
    dma_position = 0;
    dma_sink[0]  = 0x7e;
    CHECK(sc98_dma_read(dev, &byte) == 0);
    CHECK(byte == 0x7e);
    CHECK(sc98_dma_write(dev, 0x5b) == 0);
    CHECK(dma_sink[1] == 0x5b);
    dma_accept = 0;
    CHECK(sc98_dma_read(dev, &byte) == -1);
    CHECK(sc98_dma_write(dev, 0x5b) == -1);
    dma_accept = 1;
    io_out(dev, 4, 0x02);
}

static void
test_irq_gating(void *dev)
{
    sc98_t *d = (sc98_t *) dev;

    scsi_iodata_sc98_device.reset(dev);
    irq_mask = 0;
    /* IRQ enable lives in board control register 0x30, bit 2. */
    board_write(dev, SC98_REG_BOARD_CTRL, 0x00);
    sc98_irq(dev, 1);
    CHECK(d->irq_pending == 1);
    CHECK(irq_mask == 0);
    board_write(dev, SC98_REG_BOARD_CTRL, SC98_CTRL_IRQ_ENABLE);
    CHECK(irq_mask == (1u << configured_irq));
    board_write(dev, SC98_REG_BOARD_CTRL, 0x00);
    CHECK(irq_mask == 0);
    sc98_irq(dev, 0);
    CHECK(d->irq_pending == 0);
    CHECK(d->irq_line == 0);
}

static void
test_roller_reset_bit(void *dev)
{
    sc98_t *d = (sc98_t *) dev;

    scsi_iodata_sc98_device.reset(dev);
    board_write(dev, WD33C93B_TARGET_LUN, 0x03);
    board_write(dev, SC98_REG_BOARD_CTRL, SC98_CTRL_RESET);
    /* WD33C93B MR preserves registers 01h..15h, including Target LUN. */
    CHECK(d->wd.regs[WD33C93B_TARGET_LUN] == 0x03);
    CHECK(d->board_addr == SC98_REG_BOARD_CTRL);
    CHECK(d->board_regs[0x37] == SC98_STATUS_READY);
    /* Holding the bit set does not re-reset; the edge does. */
    board_write(dev, WD33C93B_TARGET_LUN, 0x04);
    board_write(dev, SC98_REG_BOARD_CTRL, SC98_CTRL_RESET);
    CHECK(d->wd.regs[WD33C93B_TARGET_LUN] == 0x04);
    board_write(dev, SC98_REG_BOARD_CTRL, 0x00);
    board_write(dev, SC98_REG_BOARD_CTRL, SC98_CTRL_RESET);
    CHECK(d->wd.regs[WD33C93B_TARGET_LUN] == 0x04);
}

/* ---- init-time configuration validation ------------------------------- */

static int
try_init(unsigned base, int rom, unsigned irq, unsigned id)
{
    const unsigned saved_base = configured_base;
    const int      saved_rom   = configured_rom;
    const unsigned saved_irq   = configured_irq;
    const unsigned saved_id    = configured_id;

    configured_base = base;
    configured_rom  = rom;
    configured_irq  = irq;
    configured_id   = id;
    void *dev       = scsi_iodata_sc98_device.init(&scsi_iodata_sc98_device);
    if (dev)
        close_adapter(dev);

    configured_base = saved_base;
    configured_rom  = saved_rom;
    configured_irq  = saved_irq;
    configured_id   = saved_id;
    rom_mapping     = NULL;
    return dev != NULL;
}

static void
test_invalid_config(void)
{
    CHECK(try_init(0x0cc0, 0xdc000, 5, 7));
    /* I/O base must be 8-byte aligned. */
    CHECK(!try_init(0x0cc4, 0xdc000, 5, 7));
    /* ROM address must be 4 KiB aligned and inside the upper 64 KiB window. */
    CHECK(!try_init(0x0cc0, 0xdc800, 5, 7));
    CHECK(!try_init(0x0cc0, 0xa0000, 5, 7));
    CHECK(!try_init(0x0cc0, 0xf0000, 5, 7));
    CHECK(try_init(0x0cc0, 0xc0000, 5, 7));
    CHECK(try_init(0x0cc0, 0xefff0, 5, 7) == 0);
    /* Host id and DMA/IRQ ranges. */
    CHECK(!try_init(0x0cc0, 0xdc000, 5, 8));
    CHECK(!try_init(0x0cc0, 0xdc000, 16, 7));
    CHECK(try_init(0x0cc0, 0xdc000, 13, 6));
}

int
main(void)
{
    for (unsigned b = 0; b < SCSI_BUS_MAX; b++)
        for (unsigned id = 0; id < SCSI_ID_MAX; id++)
            scsi_devices[b][id].type = SCSI_NONE;

    CHECK(scsi_iodata_sc98_device.available());
    void *dev = scsi_iodata_sc98_device.init(&scsi_iodata_sc98_device);
    CHECK(dev != NULL);
    if (dev) {
        test_reset_state(dev);
        test_config_gate(dev);
        test_board_register_indirection(dev);
        test_host_irq_register(dev);
        test_fifo_routes_incoming_dma(dev);
        test_fifo_status_bit(dev);
        test_fifo_port_preserves_address(dev);
        test_fifo_completion_irq(dev);
        test_rom_banking(dev);
        test_config_options();
        test_rom_variants();
        test_rom_disabled();
        test_dma_gate(dev);
        test_irq_gating(dev);
        test_roller_reset_bit(dev);
        close_adapter(dev);
    }

    test_invalid_config();

    /* The generic device list requires at least one selectable ROM dump. */
    rom_variants = 0;
    configured_rom = 0xdc000;
    configured_bios = "sc98bios_107";
    CHECK(!scsi_iodata_sc98_device.available());
    CHECK(scsi_iodata_sc98_device.init(&scsi_iodata_sc98_device) == NULL);
    configured_rom = 0xdc000;
    rom_variants = 2;
    CHECK(scsi_iodata_sc98_device.available());
    configured_bios = "sc98bios_103";
    dev             = scsi_iodata_sc98_device.init(&scsi_iodata_sc98_device);
    CHECK(dev != NULL);
    if (dev)
        close_adapter(dev);
    configured_bios = "sc98bios_107";
    rom_variants    = 1;

    printf("SC-98II: %u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}
