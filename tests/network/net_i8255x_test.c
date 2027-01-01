/* Register-level tests for the Intel 8255x emulation. The driver is included
 * directly, with guest memory, PCI, timers and the network replaced by stubs. */
#include "../../src/network/net_i8255x.c"

static uint8_t     guest_ram[0x20000];
static int         irq_line;
static int         frames_sent;
static int         failures;
static eepro100_t *nic;
static pc_timer_t *eeprom_timer;

uint64_t    tsc;
uint64_t    TIMER_USEC = 1ULL << 32;
static netcard_t card;

#define CHECK(x)                                                          \
    do {                                                                  \
        if (!(x)) {                                                       \
            printf("%s:%d: check failed: %s\n", __func__, __LINE__, #x); \
            failures++;                                                   \
        }                                                                 \
    } while (0)

void
dma_bm_read(uint32_t addr, uint8_t *data, uint32_t size, UNUSED(int unit))
{
    for (uint32_t i = 0; i < size; i++)
        data[i] = guest_ram[(addr + i) % sizeof(guest_ram)];
}

void
dma_bm_write(uint32_t addr, const uint8_t *data, uint32_t size, UNUSED(int unit))
{
    for (uint32_t i = 0; i < size; i++)
        guest_ram[(addr + i) % sizeof(guest_ram)] = data[i];
}

void
pci_irq(UNUSED(uint8_t slot), UNUSED(uint8_t pci_int), UNUSED(int level), int set, UNUSED(uint8_t *state))
{
    irq_line = set;
}

void
network_tx(UNUSED(netcard_t *c), UNUSED(uint8_t *buf), UNUSED(int len))
{
    frames_sent++;
}

void
timer_enable(pc_timer_t *timer)
{
    timer->flags |= TIMER_ENABLED;
}

void
timer_disable(pc_timer_t *timer)
{
    timer->flags &= ~TIMER_ENABLED;
}

void
timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, UNUSED(int start_timer))
{
    memset(timer, 0, sizeof(*timer));
    timer->callback = callback;
    timer->priv     = priv;
}

netcard_t *
network_attach(UNUSED(void *drv), UNUSED(uint8_t *mac), UNUSED(NETRXCB rx), UNUSED(NETSETLINKSTATE link))
{
    return &card;
}

/* clang-format off */
void netcard_close(UNUSED(netcard_t *c)) { }
void pci_add_card(UNUSED(uint8_t add_type), UNUSED(uint8_t (*read)(int func, int addr, int len, void *priv)), UNUSED(void (*write)(int func, int addr, int len, uint8_t val, void *priv)), UNUSED(void *priv), UNUSED(uint8_t *slot)) { }
void io_sethandler(UNUSED(uint16_t base), UNUSED(uint16_t size), UNUSED(uint8_t (*inb)(uint16_t, void *)), UNUSED(uint16_t (*inw)(uint16_t, void *)), UNUSED(uint32_t (*inl)(uint16_t, void *)), UNUSED(void (*outb)(uint16_t, uint8_t, void *)), UNUSED(void (*outw)(uint16_t, uint16_t, void *)), UNUSED(void (*outl)(uint16_t, uint32_t, void *)), UNUSED(void *priv)) { }
void io_removehandler(UNUSED(uint16_t base), UNUSED(uint16_t size), UNUSED(uint8_t (*inb)(uint16_t, void *)), UNUSED(uint16_t (*inw)(uint16_t, void *)), UNUSED(uint32_t (*inl)(uint16_t, void *)), UNUSED(void (*outb)(uint16_t, uint8_t, void *)), UNUSED(void (*outw)(uint16_t, uint16_t, void *)), UNUSED(void (*outl)(uint16_t, uint32_t, void *)), UNUSED(void *priv)) { }
void mem_mapping_add(UNUSED(mem_mapping_t *m), UNUSED(uint32_t base), UNUSED(uint32_t size), UNUSED(uint8_t (*rb)(uint32_t, void *)), UNUSED(uint16_t (*rw)(uint32_t, void *)), UNUSED(uint32_t (*rl)(uint32_t, void *)), UNUSED(void (*wb)(uint32_t, uint8_t, void *)), UNUSED(void (*ww)(uint32_t, uint16_t, void *)), UNUSED(void (*wl)(uint32_t, uint32_t, void *)), UNUSED(uint8_t *exec), UNUSED(uint32_t flags), UNUSED(void *priv)) { }
void mem_mapping_disable(UNUSED(mem_mapping_t *m)) { }
void mem_mapping_enable(UNUSED(mem_mapping_t *m)) { }
void mem_mapping_set_addr(UNUSED(mem_mapping_t *m), UNUSED(uint32_t base), UNUSED(uint32_t size)) { }
uint8_t random_generate(void) { return 0; }
int device_get_config_mac(UNUSED(const char *s), UNUSED(int def)) { return 0x123456; }
void device_set_config_mac(UNUSED(const char *s), UNUSED(int val)) { }
const char *device_get_config_bios(UNUSED(const char *s)) { return ""; }
uint32_t device_get_bios_local(UNUSED(const device_t *dev), UNUSED(const char *internal_name)) { return 0; }
int device_get_instance(void) { return 1; }
void *log_open(UNUSED(const char *name)) { return NULL; }
void log_close(UNUSED(void *priv)) { }
void log_out(UNUSED(void *priv), UNUSED(const char *fmt), UNUSED(va_list ap)) { }
void log_warning(UNUSED(void *priv), UNUSED(const char *fmt), ...) { }
void fatal(UNUSED(const char *fmt), ...) { abort(); }
FILE *nvr_fopen(UNUSED(char *name), UNUSED(char *mode)) { return NULL; }
/* clang-format on */

void *
device_add_inst_params(const device_t *dev, int inst, void *params)
{
    CHECK(dev == &nmc93cxx_device);
    CHECK(inst == device_get_instance() + 4);
    CHECK(((nmc93cxx_eeprom_params_t *) params)->type == NMC_93C46_x16_64);
    device_t child = *dev;
    child.local    = (uintptr_t) params;
    return child.init(&child);
}

void
timer_on_auto(pc_timer_t *timer, double period)
{
    CHECK(period > 0);
    eeprom_timer = timer;
}

static void
start(const device_t *dev)
{
    memset(guest_ram, 0, sizeof(guest_ram));
    irq_line = frames_sent = 0;
    nic                    = nic_init(dev);
}

static void
stop(void)
{
    nmc93cxx_device.close(nic->eeprom);
    eeprom_timer = NULL;
    nic_close(nic);
}

static void
put16(uint32_t addr, uint16_t val)
{
    guest_ram[addr]     = val & 0xff;
    guest_ram[addr + 1] = val >> 8;
}

static void
put32(uint32_t addr, uint32_t val)
{
    put16(addr, val & 0xffff);
    put16(addr + 2, val >> 16);
}

static uint16_t
get16(uint32_t addr)
{
    return guest_ram[addr] | (guest_ram[addr + 1] << 8);
}

static uint32_t
get32(uint32_t addr)
{
    return get16(addr) | ((uint32_t) get16(addr + 2) << 16);
}

static void
command(uint8_t cmd, uint32_t pointer)
{
    eepro100_write4(nic, SCBPointer, pointer);
    eepro100_write1(nic, SCBCmd, cmd);
}

static void
nop_block(uint32_t addr, uint16_t flags, uint32_t link)
{
    put16(addr, 0);
    put16(addr + 2, flags);
    put32(addr + 4, link);
}

static void
run_timer(void)
{
    if (nic->cu_timer.flags & TIMER_ENABLED) {
        nic->cu_timer.flags &= ~TIMER_ENABLED;
        nic->cu_timer.callback(nic->cu_timer.priv);
    }
}

static void
configure(uint8_t byte, uint8_t val)
{
    put16(0x100, 0);
    put16(0x102, COMMAND_EL | CmdConfigure);
    memcpy(&guest_ram[0x108], eepro100_config_default, sizeof(eepro100_config_default));
    guest_ram[0x108 + byte] = val;
    command(CU_START, 0x100);
    eepro100_write1(nic, SCBAck, 0xff);
}

static void
test_mdi_interrupt(void)
{
    start(&i82557b_onboard_device);

    /* Without interrupt enable only the status bit is set. */
    eepro100_write4(nic, SCBCtrlMDI, 0x08210000);
    CHECK(eepro100_read1(nic, SCBAck) == 0x08);
    eepro100_write1(nic, SCBIntmask, 0x00);
    CHECK(!irq_line);

    /* Acknowledging another cause must release the line. */
    nop_block(0x100, COMMAND_EL | COMMAND_I, 0);
    command(CU_START, 0x100);
    CHECK(irq_line);
    eepro100_write1(nic, SCBAck, 0xf0);
    CHECK(eepro100_read1(nic, SCBAck) == 0x08);
    CHECK(!irq_line);

    /* With interrupt enable, also when no PHY answers. */
    eepro100_write4(nic, SCBCtrlMDI, 0x28410000);
    CHECK(eepro100_read4(nic, SCBCtrlMDI) & BIT(28));
    CHECK(irq_line);
    eepro100_write1(nic, SCBAck, 0x08);
    CHECK(!irq_line);
    CHECK(eepro100_read1(nic, SCBAck) == 0);

    stop();
}

static void
test_static_resume(void)
{
    start(&i82558b_onboard_device);

    nop_block(0x100, COMMAND_S, 0x120);
    nop_block(0x120, COMMAND_S, 0x140);
    nop_block(0x140, COMMAND_EL, 0);

    command(CU_START, 0x100);
    CHECK(get_cu_state(nic) == cu_suspended);
    CHECK(get16(0x120) == 0);
    command(CU_SRESUME, 0);
    CHECK(get16(0x120) & STATUS_C);
    CHECK(get_cu_state(nic) == cu_suspended);
    command(CU_SRESUME, 0);
    CHECK(get16(0x140) & STATUS_C);
    CHECK(get_cu_state(nic) == cu_idle);

    /* Ignored when idle. */
    nop_block(0, COMMAND_EL, 0);
    command(CU_SRESUME, 0);
    CHECK(get16(0) == 0);

    stop();
}

static void
test_dump_and_reset_alias(const device_t *dev)
{
    start(dev);
    command(CU_STATSADDR, 0x200);
    command(0xf0, 0);
    CHECK(get32(0x200 + nic->stats_size) == 0xa007);
    stop();
}

static void
test_long_list(void)
{
    start(&i82557b_onboard_device);

    for (uint32_t i = 0; i < 100; i++)
        nop_block(0x1000 + i * 0x10, (i == 99) ? (COMMAND_EL | COMMAND_I) : 0, 0x1010 + i * 0x10);
    command(CU_START, 0x1000);
    CHECK(get_cu_state(nic) == cu_active);
    CHECK(get16(0x1000 + 99 * 0x10) == 0);
    for (int i = 0; i < 10; i++)
        run_timer();
    for (uint32_t i = 0; i < 100; i++)
        CHECK(get16(0x1000 + i * 0x10) & STATUS_C);
    CHECK(get_cu_state(nic) == cu_idle);
    CHECK((eepro100_read1(nic, SCBAck) & 0xa0) == 0xa0);
    CHECK(!timer_is_enabled(&nic->cu_timer));

    /* An endless list returns to the emulator, and a reset ends it. */
    nop_block(0x1000, 0, 0x1000);
    command(CU_START, 0x1000);
    run_timer();
    CHECK(get_cu_state(nic) == cu_active);
    CHECK(timer_is_enabled(&nic->cu_timer));
    eepro100_write4(nic, SCBPort, PORT_SOFTWARE_RESET);
    CHECK(!timer_is_enabled(&nic->cu_timer));
    CHECK(get_cu_state(nic) == cu_idle);

    stop();
}

static void
test_queues(void)
{
    start(&i82558b_onboard_device);

    /* A high priority list must not end an unfinished low priority one. */
    for (uint32_t i = 0; i < 40; i++)
        nop_block(0x1000 + i * 0x10, (i == 39) ? COMMAND_EL : 0, 0x1010 + i * 0x10);
    nop_block(0x800, COMMAND_EL, 0);
    command(CU_START, 0x1000);
    command(CU_HPQ_START, 0x800);
    CHECK(get16(0x800) & STATUS_C);
    CHECK(get_cu_state(nic) == cu_active);
    for (int i = 0; i < 5; i++)
        run_timer();
    CHECK(get16(0x1000 + 39 * 0x10) & STATUS_C);
    CHECK(get_cu_state(nic) == cu_idle);

    stop();
}

static void
rfd(uint32_t addr, uint16_t flags, uint32_t link, uint32_t rbd, uint16_t size)
{
    put16(addr, 0);
    put16(addr + 2, flags);
    put32(addr + 4, link);
    put32(addr + 8, rbd);
    put16(addr + 12, 0);
    put16(addr + 14, size);
}

static void
rbd(uint32_t addr, uint32_t link, uint32_t buffer, uint16_t size)
{
    put32(addr, 0);
    put32(addr + 4, link);
    put32(addr + 8, buffer);
    put32(addr + 12, size);
}

static void
test_rbd_resume(void)
{
    uint8_t frame[100];

    start(&i82557b_onboard_device);
    memset(frame, 0xff, sizeof(frame));

    rfd(0x1000, COMMAND_SF, 0x1100, 0x2000, 0);
    rfd(0x1100, COMMAND_SF, 0x1200, 0xffffffff, 0);
    rfd(0x1200, COMMAND_SF | COMMAND_EL, 0, 0xffffffff, 0);
    rbd(0x2000, 0xffffffff, 0x3000, 1536 | BIT(15));

    command(RX_START, 0x1000);
    CHECK(eepro100_do_receive(nic, frame, sizeof(frame)) != 0);
    CHECK(get16(0x2000) == (100 | BIT(15) | BIT(14)));
    CHECK(get_ru_state(nic) == ru_no_resources);

    /* Nothing was added yet. */
    command(RX_RESUMENR, 0);
    CHECK(get_ru_state(nic) == ru_no_resources);

    /* Add a buffer behind the last one. */
    rbd(0x2010, 0xffffffff, 0x4000, 1536 | BIT(15));
    put32(0x2004, 0x2010);
    command(RX_RESUMENR, 0);
    CHECK(get_ru_state(nic) == ru_ready);
    CHECK(eepro100_do_receive(nic, frame, sizeof(frame)) != 0);
    CHECK(get16(0x1100) & STATUS_C);
    CHECK(get16(0x2010) == (100 | BIT(15) | BIT(14)));
    CHECK(guest_ram[0x4000 + 99] == 0xff);

    /* Running out of RFDs is not something an RBD resume can fix. */
    rbd(0x2020, 0x2030, 0x5000, 1536 | BIT(15));
    put32(0x2014, 0x2020);
    command(RX_RESUMENR, 0);
    CHECK(eepro100_do_receive(nic, frame, sizeof(frame)) != 0);
    command(RX_RESUMENR, 0);
    CHECK(get_ru_state(nic) == ru_no_resources);

    stop();
}

static void
test_crc_transfer(void)
{
    uint8_t frame[60];

    start(&i82557b_onboard_device);
    configure(18, 0xf2 | BIT(2));
    for (int i = 0; i < 60; i++)
        frame[i] = (i < 6) ? 0xff : i;

    /* Check value of the Ethernet CRC. */
    CHECK(ethernet_fcs((const uint8_t *) "123456789", 9) == 0xcbf43926);

    rfd(0x1000, 0, 0x1800, 0xffffffff, 1520);
    rfd(0x1800, COMMAND_EL, 0, 0xffffffff, 1520);
    command(RX_START, 0x1000);
    CHECK(eepro100_do_receive(nic, frame, sizeof(frame)) != 0);
    CHECK(get16(0x1000) & STATUS_C);
    CHECK(get16(0x100c) == (64 | BIT(15) | BIT(14)));
    CHECK(!memcmp(&guest_ram[0x1010], frame, 60));
    CHECK(get32(0x1010 + 60) == ethernet_fcs(frame, 60));
    CHECK(eepro100_do_receive(nic, frame, sizeof(frame)) != 0);
    CHECK(get16(0x1800) & STATUS_C);

    stop();

    /* Frames are dropped, not kept waiting, while CSMA is disabled. */
    start(&i82558b_onboard_device);
    configure(8, 0x81);
    command(RX_START, 0x1000);
    CHECK(eepro100_do_receive(nic, frame, sizeof(frame)) != 0);
    CHECK(nic->statistics.rx_good_frames == 0);
    stop();
}

static void
test_loopback(void)
{
    start(&i82557b_onboard_device);
    rfd(0x1000, COMMAND_EL, 0, 0xffffffff, 1520);
    nop_block(0x800, COMMAND_EL | CmdTx, 0);
    put32(0x808, 0xffffffff);
    put16(0x80c, 60 | BIT(15));
    memset(&guest_ram[0x810], 0xff, 60);

    command(RX_START, 0x1000);
    command(CU_START, 0x800);
    CHECK(frames_sent == 1);
    CHECK(get16(0x1000) == 0);

    configure(10, 0x6e);
    put16(0x800, 0);
    command(CU_START, 0x800);
    CHECK(frames_sent == 1);
    CHECK(get16(0x1000) & STATUS_C);
    CHECK(get16(0x800) & STATUS_C);
    stop();
}

static void
test_interrupt_masks(void)
{
    /* 82558 and later: a masked cause must not hold the line. */
    start(&i82558b_onboard_device);
    eepro100_write1(nic, SCBIntmask, 0x20); /* mask CNA */
    nop_block(0x100, COMMAND_EL | COMMAND_I, 0);
    command(CU_START, 0x100);
    CHECK(eepro100_read1(nic, SCBAck) == 0xa0);
    CHECK(irq_line);
    eepro100_write1(nic, SCBAck, 0x80);
    CHECK(eepro100_read1(nic, SCBAck) == 0x20);
    CHECK(!irq_line);
    eepro100_write1(nic, SCBIntmask, 0x00);
    CHECK(irq_line);
    eepro100_write1(nic, SCBIntmask, 0x01);
    CHECK(!irq_line);
    stop();

    /* 82557: these mask bits don't exist. */
    start(&i82557b_onboard_device);
    eepro100_write1(nic, SCBIntmask, 0xfc);
    nop_block(0x100, COMMAND_EL, 0);
    command(CU_START, 0x100);
    CHECK(irq_line);
    eepro100_write1(nic, SCBIntmask, 0xfd);
    CHECK(!irq_line);
    stop();
}

static void
check_dump(uint32_t addr)
{
    CHECK(guest_ram[addr + 24] == eepro100_config_default[8]);
    CHECK(guest_ram[addr + 37] == eepro100_config_default[21]);
    CHECK(!memcmp(&guest_ram[addr + 39], "\x00\x11\x22\x33\x44\x55", 6));
    CHECK(get32(addr + 53 * 4) == 7);  /* transmit good frames */
    CHECK(get32(addr + 44 * 4) == 9);  /* receive good frames */
    CHECK(get32(addr + 41 * 4) == 11); /* receive resource errors */
}

static void
test_dump(void)
{
    start(&i82557b_onboard_device);
    memset(&guest_ram[0x2000], 0xee, 0x2000);
    memcpy(nic->mac, "\x00\x11\x22\x33\x44\x55", 6);
    nic->statistics.tx_good_frames     = 7;
    nic->statistics.rx_good_frames     = 9;
    nic->statistics.rx_resource_errors = 11;

    /* Action command, with the buffer relative to the CU base. */
    command(CU_CMD_BASE, 0x1000);
    nop_block(0x1100, COMMAND_EL | CmdDump, 0);
    put32(0x1108, 0x1000);
    command(CU_START, 0x100);
    CHECK(get16(0x1100) == (STATUS_C | STATUS_OK));
    check_dump(0x2000);
    CHECK(get32(0x2000 + 148 * 4) == 0);
    CHECK(get32(0x2000 + 149 * 4) == 0xeeeeeeee);

    /* PORT command, which also writes a completion word. */
    eepro100_write4(nic, SCBPort, 0x3000 | PORT_DUMP);
    check_dump(0x3000);
    CHECK(get32(0x3000 + 149 * 4) == 0xa006);
    CHECK(get32(0x3000 + 150 * 4) == 0xeeeeeeee);
    CHECK(nic->cu_base == 0x1000);
    CHECK(get_cu_state(nic) == cu_idle);
    stop();
}

static void
test_flash_dword(void)
{
    start(&i82558b_onboard_device);
    /* EEPROM control at 0Eh is the upper word of a dword at 0Ch. */
    eepro100_write4(nic, SCBflash, (EEPROM_CS << 16) | 0x1234);
    CHECK(eepro100_read2(nic, SCBeeprom) == (EEPROM_CS | EEPROM_DO));
    CHECK(eepro100_read4(nic, SCBflash) == (((EEPROM_CS | EEPROM_DO) << 16) | 0x1234));
    stop();
}

static uint16_t
eeprom_transfer(uint32_t cmd, int bits)
{
    uint16_t val = 0;

    eepro100_write1(nic, SCBeeprom, EEPROM_CS);
    for (int i = bits - 1; i >= 0; i--) {
        uint8_t out = EEPROM_CS | ((cmd & BIT(i)) ? EEPROM_DI : 0);

        eepro100_write1(nic, SCBeeprom, out);
        eepro100_write1(nic, SCBeeprom, out | EEPROM_SK);
        val = (val << 1) | !!(eepro100_read1(nic, SCBeeprom) & EEPROM_DO);
    }
    eepro100_write1(nic, SCBeeprom, 0);
    return val;
}

static uint16_t
read_eeprom(uint8_t word)
{
    /* Leading zero, start, READ, six address bits and 16 data clocks. */
    return eeprom_transfer((6 << 22) | (word << 16), 26);
}

static void
finish_eeprom_write(void)
{
    eepro100_write2(nic, SCBeeprom, EEPROM_CS);
    CHECK(!(eepro100_read2(nic, SCBeeprom) & EEPROM_DO));
    CHECK(eeprom_timer != NULL);
    if (eeprom_timer)
        eeprom_timer->callback(eeprom_timer->priv);
    eeprom_timer = NULL;
    CHECK(eepro100_read2(nic, SCBeeprom) & EEPROM_DO);
    eepro100_write2(nic, SCBeeprom, 0);
}

static void
test_eeprom_programming(void)
{
    const uint8_t  broadcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    const uint32_t write_cmd    = (5 << 22) | (0x0a << 16) | 0x4081; /* Clear WoL, set bit 0. */

    start(&i82558b_onboard_device);
    CHECK(!memcmp(nic->mac, nic->bia, sizeof(nic->mac)));
    CHECK(read_eeprom(0x0a) == 0x40a0);
    eeprom_transfer(write_cmd, 25); /* Write protected at power-on. */
    CHECK(eeprom_timer == NULL);
    CHECK(read_eeprom(0x0a) == 0x40a0);

    eeprom_transfer(0x130, 9); /* EWEN */
    eeprom_transfer(write_cmd, 25);
    finish_eeprom_write();
    CHECK(read_eeprom(0x0a) == 0x4081);
    nic_reset(nic);
    CHECK(!memcmp(nic->mac, broadcast, sizeof(nic->mac)));

    eeprom_transfer(0x1ca, 9); /* ERASE word Ah */
    finish_eeprom_write();
    CHECK(read_eeprom(0x0a) == 0xffff);
    eeprom_transfer(0x100, 9); /* EWDS */
    eeprom_transfer(write_cmd, 25);
    CHECK(read_eeprom(0x0a) == 0xffff);

    /* Selective reset must drop CS in the middle of a command. */
    eepro100_write1(nic, SCBeeprom, EEPROM_CS);
    eepro100_write1(nic, SCBeeprom, EEPROM_CS | EEPROM_DI | EEPROM_SK);
    nic_selective_reset(nic);
    CHECK(eepro100_read2(nic, SCBeeprom) == EEPROM_DO);
    CHECK(read_eeprom(6) == 0x0701);
    stop();
}

static void
test_phy_identification(const device_t *dev, uint8_t controller)
{
    uint16_t sum = 0;

    start(dev);
    for (int i = 0; i < EEPROM_SIZE; i++)
        sum += read_eeprom(i);
    CHECK(sum == 0xbaba);
    CHECK(read_eeprom(0) == 0xaa00);
    CHECK(read_eeprom(1) == 0x1200);
    CHECK(read_eeprom(2) == 0x5634);
    CHECK((read_eeprom(5) >> 8) == controller);
    CHECK(read_eeprom(5) & 0x0001);
    CHECK(((read_eeprom(6) >> 8) & 0x3f) == 7);
    CHECK((read_eeprom(6) & 0x1f) == 1);

    /* 100 Mbps full duplex. */
    eepro100_write4(nic, SCBCtrlMDI, 0x08300000);
    CHECK((eepro100_read4(nic, SCBCtrlMDI) & 0xffff) == 0x0003);
    eepro100_write4(nic, SCBCtrlMDI, 0x04300000);
    eepro100_write4(nic, SCBCtrlMDI, 0x08300000);
    CHECK((eepro100_read4(nic, SCBCtrlMDI) & 0xffff) == 0x0003);
    stop();
}

int
main(void)
{
    test_mdi_interrupt();
    test_static_resume();
    test_dump_and_reset_alias(&i82557b_onboard_device);
    test_dump_and_reset_alias(&i82558b_onboard_device);
    test_dump_and_reset_alias(&i82559c_onboard_device);
    test_long_list();
    test_queues();
    test_rbd_resume();
    test_crc_transfer();
    test_loopback();
    test_interrupt_masks();
    test_dump();
    test_flash_dword();
    test_eeprom_programming();
    test_phy_identification(&i82557b_onboard_device, 0x01);
    test_phy_identification(&i82558b_onboard_device, 0x40);

    if (!failures)
        printf("All tests passed\n");
    return failures ? 1 : 0;
}
