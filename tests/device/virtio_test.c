/* Register and virtqueue level tests for the virtio devices.  The drivers
 * are included directly, with guest memory, the PCI bus, DMA, the network
 * layer, the SCSI layer and the disk images replaced by stubs, so that a
 * test can act as the guest: build a chain in guest memory, kick a queue
 * and look at what the device wrote back. */
#include "../../src/device/virtio/virtio.c"
#include "../../src/device/virtio/virtio_balloon.c"
#include "../../src/device/virtio/virtio_blk.c"
#include "../../src/device/virtio/virtio_net.c"
#include "../../src/device/virtio/virtio_rng.c"
#include "../../src/device/virtio/virtio_scsi.c"

#include <stdbool.h>

/* The drivers include 86box/plat.h, which leaves UNUSED() out of
   plat_unused.h; the stubs below still want it for their parameters. */
#ifndef UNUSED
#    define UNUSED(arg) __attribute__((unused)) arg
#endif

static uint8_t guest_ram[0x40000];
static int     failures;
static int     irq_line;
static int     irq_count;

#define CHECK(x)                                                         \
    do {                                                                 \
        if (!(x)) {                                                      \
            printf("%s:%d: check failed: %s\n", __func__, __LINE__, #x); \
            failures++;                                                  \
        }                                                                \
    } while (0)

/*--- Host side stubs ---------------------------------------------------*/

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
    if (set && !irq_line)
        irq_count++;
    irq_line = set;
}

/* The PCI configuration callbacks of the card under test. */
static uint8_t (*pci_read_cb)(int func, int addr, int len, void *priv);
static void (*pci_write_cb)(int func, int addr, int len, uint8_t val, void *priv);
static void *pci_priv;

void
pci_add_card(UNUSED(uint8_t add_type), uint8_t (*read)(int func, int addr, int len, void *priv),
             void (*write)(int func, int addr, int len, uint8_t val, void *priv), void *priv,
             UNUSED(uint8_t *slot))
{
    pci_read_cb  = read;
    pci_write_cb = write;
    pci_priv     = priv;
}

/* The legacy I/O window of the card under test. */
static uint16_t io_base;
static uint16_t io_size;
static uint8_t (*io_inb)(uint16_t port, void *priv);
static uint16_t (*io_inw)(uint16_t port, void *priv);
static uint32_t (*io_inl)(uint16_t port, void *priv);
static void (*io_outb)(uint16_t port, uint8_t val, void *priv);
static void (*io_outw)(uint16_t port, uint16_t val, void *priv);
static void (*io_outl)(uint16_t port, uint32_t val, void *priv);
static void *io_priv;

void
io_sethandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t, void *),
              uint16_t (*inw)(uint16_t, void *), uint32_t (*inl)(uint16_t, void *),
              void (*outb)(uint16_t, uint8_t, void *), void (*outw)(uint16_t, uint16_t, void *),
              void (*outl)(uint16_t, uint32_t, void *), void *priv)
{
    io_base = base;
    io_size = size;
    io_inb  = inb;
    io_inw  = inw;
    io_inl  = inl;
    io_outb = outb;
    io_outw = outw;
    io_outl = outl;
    io_priv = priv;
}

void
io_removehandler(UNUSED(uint16_t base), UNUSED(uint16_t size), UNUSED(uint8_t (*inb)(uint16_t, void *)),
                 UNUSED(uint16_t (*inw)(uint16_t, void *)), UNUSED(uint32_t (*inl)(uint16_t, void *)),
                 UNUSED(void (*outb)(uint16_t, uint8_t, void *)), UNUSED(void (*outw)(uint16_t, uint16_t, void *)),
                 UNUSED(void (*outl)(uint16_t, uint32_t, void *)), UNUSED(void *priv))
{
    io_base = 0;
}

/* The modern memory window of the card under test. */
static uint32_t mmio_base;
static uint32_t mmio_size;
static uint8_t (*mmio_readb)(uint32_t addr, void *priv);
static uint16_t (*mmio_readw)(uint32_t addr, void *priv);
static uint32_t (*mmio_readl)(uint32_t addr, void *priv);
static void (*mmio_writeb)(uint32_t addr, uint8_t val, void *priv);
static void (*mmio_writew)(uint32_t addr, uint16_t val, void *priv);
static void (*mmio_writel)(uint32_t addr, uint32_t val, void *priv);
static void *mmio_priv;

void
mem_mapping_add(mem_mapping_t *m, uint32_t base, uint32_t size, uint8_t (*rb)(uint32_t, void *),
                uint16_t (*rw)(uint32_t, void *), uint32_t (*rl)(uint32_t, void *),
                void (*wb)(uint32_t, uint8_t, void *), void (*ww)(uint32_t, uint16_t, void *),
                void (*wl)(uint32_t, uint32_t, void *), UNUSED(uint8_t *exec),
                UNUSED(uint32_t flags), void *priv)
{
    memset(m, 0, sizeof(*m));
    mmio_base   = base;
    mmio_size   = size;
    mmio_readb  = rb;
    mmio_readw  = rw;
    mmio_readl  = rl;
    mmio_writeb = wb;
    mmio_writew = ww;
    mmio_writel = wl;
    mmio_priv   = priv;
}

void
mem_mapping_set_addr(UNUSED(mem_mapping_t *m), uint32_t base, uint32_t size)
{
    mmio_base = base;
    mmio_size = size;
}

void
mem_mapping_disable(UNUSED(mem_mapping_t *m))
{
    mmio_base = 0;
}

void
mem_mapping_enable(UNUSED(mem_mapping_t *m))
{
}

/* The entropy source counts up, so that a test knows which byte is which. */
static uint8_t random_state;
uint8_t
random_generate(void)
{
    return random_state++;
}

/* The network layer: attach gives a card back and transmit records the
   frames the device sends. */
static netcard_t net_card;
static NETRXCB   net_rx;
static uint8_t   net_tx_frame[NET_MAX_FRAME];
static int       net_tx_len;
static int       net_tx_count;

netcard_t *
network_attach(UNUSED(void *drv), UNUSED(uint8_t *mac), NETRXCB rx, UNUSED(NETSETLINKSTATE link))
{
    net_rx = rx;
    return &net_card;
}

void
network_tx(UNUSED(netcard_t *card), uint8_t *buf, int len)
{
    if ((len > 0) && (len <= (int) sizeof(net_tx_frame))) {
        memcpy(net_tx_frame, buf, len);
        net_tx_len = len;
    }
    net_tx_count++;
}

void
netcard_close(UNUSED(netcard_t *card))
{
}

int
device_get_config_mac(UNUSED(const char *name), int def)
{
    return def;
}

void
device_set_config_mac(UNUSED(const char *name), UNUSED(int val))
{
}

/* The disk images: one fake image of 2048 sectors, filled from its sector
   number, and counters for the calls the tests look at. */
static uint8_t disk_image[2048 * 512];
static int     disk_reads;
static int     disk_writes;
static int     disk_flushes;

hard_disk_t hdd[HDD_SLOTS];

int
hdd_image_load(UNUSED(int id))
{
    return 1;
}

void
hdd_image_close(UNUSED(uint8_t id))
{
}

int
hdd_image_read(uint8_t id, uint32_t sector, uint32_t count, uint8_t *buffer)
{
    (void) id;

    if ((sector + count) > 2048)
        return -1;

    memcpy(buffer, &disk_image[sector * 512], count * 512);
    disk_reads++;

    return 0;
}

int
hdd_image_write(uint8_t id, uint32_t sector, uint32_t count, uint8_t *buffer)
{
    (void) id;

    if ((sector + count) > 2048)
        return -1;

    memcpy(&disk_image[sector * 512], buffer, count * 512);
    disk_writes++;

    return 0;
}

int
hdd_image_flush(UNUSED(uint8_t id))
{
    disk_flushes++;

    return 0;
}

uint32_t
hdd_image_get_last_sector(UNUSED(uint8_t id))
{
    return 2047;
}

int
hdd_is_valid(UNUSED(int c))
{
    return 1;
}

/* The device layer: only the adapter adds devices, and the tests do not
   want them. */
void *
device_add_params(UNUSED(const device_t *dev), UNUSED(void *params))
{
    return NULL;
}

void
fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");

    exit(1);
}

void
warning(UNUSED(const char *fmt), ...)
{
}

void
pclog_ex(UNUSED(const char *fmt), UNUSED(va_list ap))
{
}

/*--- The SCSI layer ----------------------------------------------------*/

scsi_device_t scsi_devices[SCSI_BUS_MAX][SCSI_ID_MAX];

/* One target, a direct access device that answers INQUIRY and READ(10). */
static uint8_t scsi_sense[256];
static uint8_t scsi_dummy_tf[64];
static int     scsi_commands;

static void
scsi_test_command(scsi_common_t *sc, const uint8_t *cdb)
{
    scsi_commands++;

    if (cdb[0] == 0x12) { /* INQUIRY */
        sc->temp_buffer[0] = 0x00;
        sc->temp_buffer[1] = 0x00;
        sc->temp_buffer[2] = 0x05; /* SPC-3 */
        sc->temp_buffer[3] = 0x02;
        sc->temp_buffer[4] = 31;
        memcpy(&sc->temp_buffer[8], "86BOX   ", 8);
        memcpy(&sc->temp_buffer[16], "VIRTIO TEST     ", 16);
        sc->temp_buffer[32]              = 0x00;
        scsi_devices[0][0].buffer_length = 36;
        scsi_devices[0][0].phase         = SCSI_PHASE_DATA_IN;
    } else if (cdb[0] == 0x28) { /* READ (10) */
        uint32_t lba = ((uint32_t) cdb[2] << 24) | ((uint32_t) cdb[3] << 16) | ((uint32_t) cdb[4] << 8) | cdb[5];
        uint32_t len = ((uint32_t) cdb[7] << 8) | cdb[8];

        memcpy(sc->temp_buffer, &disk_image[lba * 512], len * 512);
        scsi_devices[0][0].buffer_length = (int32_t) (len * 512);
        scsi_devices[0][0].phase         = SCSI_PHASE_DATA_IN;
    } else {
        scsi_devices[0][0].phase  = SCSI_PHASE_STATUS;
        scsi_devices[0][0].status = SCSI_STATUS_CHECK_CONDITION;
    }
}

uint8_t
scsi_get_bus(void)
{
    return 0;
}

int
scsi_device_present(scsi_device_t *dev)
{
    return (dev == &scsi_devices[0][0]);
}

int
scsi_device_valid(scsi_device_t *dev)
{
    return (dev->sc != NULL);
}

int
scsi_device_lun_present(scsi_device_t *dev, uint8_t lun)
{
    return (lun == 0) && scsi_device_present(dev);
}

void
scsi_device_identify(UNUSED(scsi_device_t *dev), UNUSED(uint8_t lun))
{
}

void
scsi_device_command_phase0(scsi_device_t *dev, uint8_t *cdb)
{
    dev->phase  = SCSI_PHASE_COMMAND;
    dev->status = SCSI_STATUS_OK;
    dev->command(dev->sc, cdb);
}

void
scsi_device_command_phase1(scsi_device_t *dev)
{
    dev->phase = SCSI_PHASE_STATUS;
}

void
scsi_device_request_sense(scsi_device_t *dev, uint8_t *buffer, uint8_t alloc_length)
{
    memset(buffer, 0, alloc_length);
    memcpy(buffer, scsi_sense, alloc_length);
}

void
scsi_device_reset(UNUSED(scsi_device_t *dev))
{
}

/*--- The guest side ----------------------------------------------------*/

static void
put16(uint32_t addr, uint16_t val)
{
    guest_ram[addr]     = val & 0xff;
    guest_ram[addr + 1] = (val >> 8) & 0xff;
}

static void
put32(uint32_t addr, uint32_t val)
{
    put16(addr, val & 0xffff);
    put16(addr + 2, val >> 16);
}

static void
put64(uint32_t addr, uint64_t val)
{
    put32(addr, (uint32_t) val);
    put32(addr + 4, (uint32_t) (val >> 32));
}

static uint16_t
get16(uint32_t addr)
{
    return guest_ram[addr] | (guest_ram[addr + 1] << 8);
}

static uint32_t
get32(uint32_t addr)
{
    return (uint32_t) get16(addr) | ((uint32_t) get16(addr + 2) << 16);
}

/* The three rings of a split virtqueue, laid out the legacy way. */
static uint32_t
ring_desc(uint32_t base)
{
    return base;
}

static uint32_t
ring_avail(uint32_t base, int num)
{
    return base + (uint32_t) num * 16;
}

static uint32_t
ring_used(uint32_t base, int num)
{
    uint32_t avail = ring_avail(base, num);

    return (avail + 6 + (uint32_t) num * 2 + 0xfff) & ~0xfff;
}

static void
desc_set(uint32_t base, int index, uint32_t addr, uint32_t len, uint16_t flags, uint16_t next)
{
    uint32_t d = ring_desc(base) + (uint32_t) index * 16;

    put64(d, addr);
    put32(d + 8, len);
    put16(d + 12, flags);
    put16(d + 14, next);
}

static void
avail_push(uint32_t base, int num, uint16_t head)
{
    uint32_t avail = ring_avail(base, num);
    uint16_t idx   = get16(avail + 2);

    put16(avail + 4 + (uint32_t) (idx % (uint16_t) num) * 2, head);
    put16(avail + 2, idx + 1);
}

static uint16_t
used_idx(uint32_t base, int num)
{
    return get16(ring_used(base, num) + 2);
}

/* The guest programs the legacy window of the card. */
static void
legacy_start(virtio_t *vdev, uint16_t io, uint32_t ring_base)
{
    pci_write_cb(0, 0x04, 1, PCI_COMMAND_L_IO, pci_priv);
    pci_write_cb(0, 0x10, 1, io & 0xff, pci_priv);
    pci_write_cb(0, 0x11, 1, (io >> 8) & 0xff, pci_priv);
    pci_write_cb(0, 0x12, 1, 0x00, pci_priv);
    pci_write_cb(0, 0x13, 1, 0x00, pci_priv);

    /* Guest features: take what the device offers. */
    for (uint32_t i = 0; i < 4; i++)
        io_outb(io + 0x04 + i, (vdev->host_features >> (i * 8)) & 0xff, io_priv);

    io_outb(io + 0x12, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_DRIVER_OK, io_priv);

    for (int q = 0; q < vdev->num_queues; q++) {
        io_outb(io + 0x0e, (uint8_t) q, io_priv);
        io_outb(io + 0x0f, 0x00, io_priv);
        io_outl(io + 0x08, ring_base >> 12, io_priv);
    }
}

static void
legacy_kick(uint16_t io, int queue)
{
    io_outw(io + 0x10, (uint16_t) queue, io_priv);
}

/* The PCI IDs a transitional device reports: the legacy 0.9.5 number as the
   device ID (which is what a BIOS or a legacy-only driver keys off) and the
   virtio 1.0 type as the subsystem device ID. */
static void
check_pci_ids(uint8_t legacy_id, uint8_t device_type)
{
    uint16_t device = VIRTIO_PCI_LEGACY_ID + legacy_id;

    CHECK(pci_read_cb(0, 0x02, 1, pci_priv) == (device & 0xff));
    CHECK(pci_read_cb(0, 0x03, 1, pci_priv) == (device >> 8));
    CHECK(pci_read_cb(0, 0x2e, 1, pci_priv) == device_type);
    CHECK(pci_read_cb(0, 0x2f, 1, pci_priv) == 0x00);
}

static uint32_t mmio_bar;

static void
mmio_wr8(uint32_t off, uint8_t val)
{
    mmio_writeb(mmio_bar + off, val, mmio_priv);
}

static void
mmio_wr16(uint32_t off, uint16_t val)
{
    mmio_writew(mmio_bar + off, val, mmio_priv);
}

static void
mmio_wr32(uint32_t off, uint32_t val)
{
    mmio_writel(mmio_bar + off, val, mmio_priv);
}

static uint16_t
mmio_rd16(uint32_t off)
{
    return mmio_readw(mmio_bar + off, mmio_priv);
}

static uint8_t
mmio_rd8(uint32_t off)
{
    return mmio_readb(mmio_bar + off, mmio_priv);
}

static uint32_t
mmio_rd32(uint32_t off)
{
    return mmio_readl(mmio_bar + off, mmio_priv);
}

/* The guest drives the modern interface of the card. */
static void
modern_start(virtio_t *vdev, uint32_t bar)
{
    mmio_bar = bar;

    pci_write_cb(0, 0x04, 1, PCI_COMMAND_L_MEM | PCI_COMMAND_L_BM, pci_priv);
    pci_write_cb(0, 0x20, 1, bar & 0xff, pci_priv);
    pci_write_cb(0, 0x21, 1, (bar >> 8) & 0xff, pci_priv);
    pci_write_cb(0, 0x22, 1, (bar >> 16) & 0xff, pci_priv);
    pci_write_cb(0, 0x23, 1, (bar >> 24) & 0xff, pci_priv);

    /* Feature word 0, then word 1 (which holds VIRTIO_F_VERSION_1). */
    mmio_wr32(0x00, 0);
    uint32_t lo = mmio_rd32(0x04);
    CHECK(lo & 0x08000000); /* VIRTIO_F_ANY_LAYOUT */
    mmio_wr32(0x08, 0);
    mmio_wr32(0x0c, lo);

    mmio_wr32(0x00, 1);
    uint32_t hi = mmio_rd32(0x04);
    CHECK(hi & 1); /* VIRTIO_F_VERSION_1 */
    mmio_wr32(0x08, 1);
    mmio_wr32(0x0c, hi);

    mmio_wr8(0x14, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK);
}

static void
modern_queue(virtio_t *vdev, int queue, uint32_t desc, uint32_t avail, uint32_t used, uint16_t num)
{
    mmio_wr16(0x16, (uint16_t) queue);
    mmio_wr16(0x18, num);
    mmio_wr32(0x20, desc);
    mmio_wr32(0x24, 0);
    mmio_wr32(0x28, avail);
    mmio_wr32(0x2c, 0);
    mmio_wr32(0x30, used);
    mmio_wr32(0x34, 0);
    mmio_wr16(0x1c, 1);
}

/*--- virtio-rng --------------------------------------------------------*/

static void
test_rng_legacy(void)
{
    static const device_t info = { .name = "test", .internal_name = "test", .local = 1 };
    virtio_rng_t         *rng;
    const uint16_t        io   = 0xc400;
    const uint32_t        base = 0x20000;
    const uint32_t        buf  = 0x30000;

    memset(guest_ram, 0, sizeof(guest_ram));
    irq_line = irq_count = 0;
    random_state         = 0;

    rng = virtio_rng_init(&info);

    CHECK(pci_read_cb != NULL);
    CHECK(pci_read_cb(0, 0x00, 1, pci_priv) == 0xf4);
    CHECK(pci_read_cb(0, 0x01, 1, pci_priv) == 0x1a);
    check_pci_ids(VIRTIO_LEGACY_ID_RNG, VIRTIO_ID_RNG);

    legacy_start(&rng->vdev, io, base);

    /* The queue size the guest reads back. */
    io_outb(io + 0x0e, 0, io_priv);
    CHECK(io_inw(io + 0x0c, io_priv) == VIRTIO_RNG_QNUM);

    /* One request: four bytes wanted, 64 bytes of buffer. */
    desc_set(base, 0, 0x1000, 4, VRING_DESC_F_NEXT, 1);
    desc_set(base, 1, buf, 64, VRING_DESC_F_WRITE, 0);
    put32(0x1000, 64);
    avail_push(base, VIRTIO_RNG_QNUM, 0);
    legacy_kick(io, VIRTIO_RNG_QUEUE);

    CHECK(used_idx(base, VIRTIO_RNG_QNUM) == 1);
    CHECK(get32(ring_used(base, VIRTIO_RNG_QNUM) + 4) == 0);
    CHECK(irq_count == 1);
    CHECK(guest_ram[buf] == 0);
    CHECK(guest_ram[buf + 1] == 1);
    CHECK(guest_ram[buf + 63] == 63);

    /* Reading the ISR clears it and releases the line. */
    CHECK(io_inb(io + 0x13, io_priv) == VIRTIO_ISR_QUEUE);
    CHECK(!irq_line);

    /* A request larger than the buffer is cut down to the buffer. */
    desc_set(base, 0, 0x1000, 4, VRING_DESC_F_NEXT, 1);
    desc_set(base, 1, buf, 8, VRING_DESC_F_WRITE, 0);
    put32(0x1000, 4096);
    avail_push(base, VIRTIO_RNG_QNUM, 0);
    legacy_kick(io, VIRTIO_RNG_QUEUE);
    CHECK(used_idx(base, VIRTIO_RNG_QNUM) == 2);

    virtio_rng_close(rng);
}

static void
test_rng_modern(void)
{
    static const device_t info = { .name = "test", .internal_name = "test", .local = 1 };
    virtio_rng_t         *rng;
    const uint32_t        bar   = 0xfe000000;
    const uint32_t        desc  = 0x20000;
    const uint32_t        avail = 0x21000;
    const uint32_t        used  = 0x22000;
    const uint32_t        buf   = 0x30000;

    memset(guest_ram, 0, sizeof(guest_ram));
    irq_line = irq_count = 0;
    random_state         = 0;

    rng = virtio_rng_init(&info);

    /* The capability list: a vendor specific capability for the common
       configuration first, then notify, ISR and device configuration. */
    CHECK(pci_read_cb(0, 0x06, 1, pci_priv) & PCI_STATUS_L_CAPAB);
    CHECK(pci_read_cb(0, 0x34, 1, pci_priv) == 0x40);
    CHECK(pci_read_cb(0, 0x40, 1, pci_priv) == 0x09);
    CHECK(pci_read_cb(0, 0x43, 1, pci_priv) == VIRTIO_PCI_CAP_COMMON_CFG);
    CHECK(pci_read_cb(0, 0x44, 1, pci_priv) == 4);
    CHECK(pci_read_cb(0, 0x50, 1, pci_priv) == 0x09);
    CHECK(pci_read_cb(0, 0x53, 1, pci_priv) == VIRTIO_PCI_CAP_NOTIFY_CFG);
    CHECK(pci_read_cb(0, 0x64, 1, pci_priv) == 0x09);
    CHECK(pci_read_cb(0, 0x67, 1, pci_priv) == VIRTIO_PCI_CAP_ISR_CFG);
    CHECK(pci_read_cb(0, 0x74, 1, pci_priv) == 0x09);
    CHECK(pci_read_cb(0, 0x77, 1, pci_priv) == VIRTIO_PCI_CAP_DEVICE_CFG);

    /* Sizing the BARs: the memory window is 16 KB. */
    pci_write_cb(0, 0x20, 1, 0xff, pci_priv);
    pci_write_cb(0, 0x21, 1, 0xff, pci_priv);
    pci_write_cb(0, 0x22, 1, 0xff, pci_priv);
    pci_write_cb(0, 0x23, 1, 0xff, pci_priv);
    CHECK(pci_read_cb(0, 0x22, 1, pci_priv) == 0xff);
    CHECK(pci_read_cb(0, 0x23, 1, pci_priv) == 0xff);
    CHECK(pci_read_cb(0, 0x20, 1, pci_priv) == 0x00);
    CHECK(pci_read_cb(0, 0x21, 1, pci_priv) == 0xc0);

    modern_start(&rng->vdev, bar);
    CHECK(mmio_base == bar);
    CHECK(mmio_size == 0x4000);

    mmio_wr8(0x14, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK | VIRTIO_STATUS_DRIVER_OK);

    CHECK(mmio_rd16(0x12) == 1); /* number of queues */

    modern_queue(&rng->vdev, 0, desc, avail, used, VIRTIO_RNG_QNUM);

    desc_set(desc, 0, 0x1000, 4, VRING_DESC_F_NEXT, 1);
    desc_set(desc, 1, buf, 4, VRING_DESC_F_WRITE, 0);
    put32(0x1000, 4);
    put16(avail + 2, 0);
    put16(avail + 4, 0); /* head 0 in available slot 0 */
    put16(avail + 2, 1);

    /* The notify slot of queue 0, as the multiplier says. */
    mmio_wr16(0x3000 + 0 * VIRTIO_NOTIFY_MULT, 0);

    CHECK(get16(used + 2) == 1);
    CHECK(get32(used + 4) == 0);
    CHECK(guest_ram[buf] == 0);
    CHECK(guest_ram[buf + 3] == 3);
    CHECK(mmio_rd8(0x1000) == VIRTIO_ISR_QUEUE);

    virtio_rng_close(rng);
}

/*--- virtio-blk --------------------------------------------------------*/

static void
test_blk(void)
{
    device_t       info = { .name = "test", .internal_name = "test", .local = 1 };
    virtio_blk_t  *blk;
    const uint16_t io   = 0xc800;
    const uint32_t base = 0x20000;
    const uint32_t copy = 0x30000;

    memset(guest_ram, 0, sizeof(guest_ram));
    memset(disk_image, 0, sizeof(disk_image));
    irq_line = irq_count = 0;
    disk_reads = disk_writes = disk_flushes = 0;

    memset(hdd, 0, sizeof(hdd));
    hdd[0].bus_type = HDD_BUS_VIRTIO;
    hdd[0].tracks   = 3;
    hdd[0].hpc      = 16;
    hdd[0].spt      = 63;

    /* The image starts with a pattern the read test can recognise. */
    for (int i = 0; i < 512; i++)
        disk_image[512 * 2 + i] = (uint8_t) i;

    blk = virtio_blk_init(&info);
    CHECK(blk != NULL);
    check_pci_ids(VIRTIO_LEGACY_ID_BLOCK, VIRTIO_ID_BLOCK);

    legacy_start(&blk->vdev, io, base);

    /* Capacity and block size out of the legacy configuration space. */
    CHECK(io_inl(io + 0x14, io_priv) == 2048);
    CHECK(io_inl(io + 0x18, io_priv) == 0);
    CHECK(io_inl(io + 0x28, io_priv) == 512); /* blk_size at 0x14 + 20 */

    /* A read of one sector: request out, data in, status in. */
    put32(0x1000, VIRTIO_BLK_T_IN); /* type */
    put32(0x1004, 0);               /* ioprio */
    put64(0x1008, 2);               /* sector */

    desc_set(base, 0, 0x1000, 16, VRING_DESC_F_NEXT, 1);
    desc_set(base, 1, copy, 512, VRING_DESC_F_WRITE | VRING_DESC_F_NEXT, 2);
    desc_set(base, 2, 0x1800, 1, VRING_DESC_F_WRITE, 0);
    avail_push(base, VIRTIO_BLK_QNUM, 0);
    legacy_kick(io, VIRTIO_BLK_QUEUE);

    CHECK(used_idx(base, VIRTIO_BLK_QNUM) == 1);
    CHECK(disk_reads == 1);
    CHECK(guest_ram[copy] == 0);
    CHECK(guest_ram[copy + 255] == 255);
    CHECK(guest_ram[0x1800] == VIRTIO_BLK_S_OK);

    /* A write of one sector, from the guest. */
    put32(0x1000, VIRTIO_BLK_T_OUT);
    for (int i = 0; i < 512; i++)
        guest_ram[copy + i] = (uint8_t) (255 - i);

    desc_set(base, 0, 0x1000, 16, VRING_DESC_F_NEXT, 1);
    desc_set(base, 1, copy, 512, VRING_DESC_F_NEXT, 2);
    desc_set(base, 2, 0x1800, 1, VRING_DESC_F_WRITE, 0);
    avail_push(base, VIRTIO_BLK_QNUM, 0);
    legacy_kick(io, VIRTIO_BLK_QUEUE);

    CHECK(used_idx(base, VIRTIO_BLK_QNUM) == 2);
    CHECK(disk_writes == 1);
    CHECK(disk_image[512 * 2] == 255);
    CHECK(guest_ram[0x1800] == VIRTIO_BLK_S_OK);

    /* A flush. */
    put32(0x1000, VIRTIO_BLK_T_FLUSH);
    desc_set(base, 0, 0x1000, 16, VRING_DESC_F_NEXT, 1);
    desc_set(base, 1, 0x1800, 1, VRING_DESC_F_WRITE, 0);
    avail_push(base, VIRTIO_BLK_QNUM, 0);
    legacy_kick(io, VIRTIO_BLK_QUEUE);

    CHECK(used_idx(base, VIRTIO_BLK_QNUM) == 3);
    CHECK(disk_flushes == 1);
    CHECK(guest_ram[0x1800] == VIRTIO_BLK_S_OK);

    /* An unknown request type is refused. */
    put32(0x1000, 0x1234);
    desc_set(base, 0, 0x1000, 16, VRING_DESC_F_NEXT, 1);
    desc_set(base, 1, 0x1800, 1, VRING_DESC_F_WRITE, 0);
    avail_push(base, VIRTIO_BLK_QNUM, 0);
    legacy_kick(io, VIRTIO_BLK_QUEUE);

    CHECK(guest_ram[0x1800] == VIRTIO_BLK_S_UNSUPP);

    virtio_blk_close(blk);
}

/*--- virtio-net --------------------------------------------------------*/

static void
test_net(void)
{
    device_t       info = { .name = "test", .internal_name = "test", .local = 1 };
    virtio_net_t  *net;
    const uint16_t io    = 0xcc00;
    const uint32_t base  = 0x20000;
    const uint32_t frame = 0x30000;

    memset(guest_ram, 0, sizeof(guest_ram));
    irq_line = irq_count = 0;
    net_tx_count = net_tx_len = 0;

    net = virtio_net_init(&info);
    CHECK(net != NULL);
    check_pci_ids(VIRTIO_LEGACY_ID_NET, VIRTIO_ID_NET);
    CHECK(net->mac[0] == 0x52);
    CHECK(net->mac[1] == 0x54);
    CHECK(net->mac[2] == 0x00);

    legacy_start(&net->vdev, io, base);

    /* The MAC address out of the legacy configuration space. */
    CHECK(io_inb(io + 0x14, io_priv) == 0x52);
    CHECK(io_inb(io + 0x15, io_priv) == 0x54);
    CHECK(io_inb(io + 0x16, io_priv) == 0x00);
    CHECK(io_inw(io + 0x1a, io_priv) == 0x0001); /* link up */

    /* Receive: a frame arrives from the network and lands behind the ten
       byte header in a posted buffer. */
    desc_set(base, 0, frame, 10 + 60, VRING_DESC_F_WRITE, 0);
    avail_push(base, VIRTIO_NET_QNUM, 0);

    for (int i = 0; i < 60; i++)
        guest_ram[0x1000 + i] = (uint8_t) (0xa0 + i);

    CHECK(net_rx(net, &guest_ram[0x1000], 60) == 1);
    CHECK(used_idx(base, VIRTIO_NET_QNUM) == 1);
    CHECK(guest_ram[frame] == 0);
    CHECK(guest_ram[frame + 9] == 0);
    CHECK(guest_ram[frame + 10] == 0xa0);
    CHECK(guest_ram[frame + 10 + 59] == (uint8_t) (0xa0 + 59));

    /* A frame with no buffer posted is left for later. */
    CHECK(net_rx(net, &guest_ram[0x1000], 60) == 0);

    /* Transmit: the guest posts a header and a frame, the device sends the
       frame without the header. */
    put32(0x2000, 0); /* flags */
    put32(0x2004, 0);
    put16(0x2008, 0);
    for (int i = 0; i < 60; i++)
        guest_ram[0x2000 + 10 + i] = (uint8_t) (0x10 + i);

    desc_set(base, 1, 0x2000, 10 + 60, 0, 0);
    avail_push(base, VIRTIO_NET_QNUM, 1);
    legacy_kick(io, VIRTIO_NET_TX_QUEUE);

    CHECK(net_tx_count == 1);
    CHECK(net_tx_len == 60);
    CHECK(net_tx_frame[0] == 0x10);
    CHECK(net_tx_frame[59] == (uint8_t) (0x10 + 59));
    CHECK(used_idx(base, VIRTIO_NET_QNUM) == 2);

    virtio_net_close(net);
}

/*--- virtio-scsi -------------------------------------------------------*/

static void
test_scsi(void)
{
    static const device_t info = { .name = "test", .internal_name = "test", .local = 1 };
    virtio_scsi_t        *scsi;
    const uint16_t        io   = 0xd000;
    const uint32_t        base = 0x20000;
    uint32_t              req  = 0x1000;
    uint32_t              resp = 0x30000;
    uint32_t              data = 0x31000;

    memset(guest_ram, 0, sizeof(guest_ram));
    memset(scsi_sense, 0, sizeof(scsi_sense));
    memset(disk_image, 0, sizeof(disk_image));
    irq_line = irq_count = 0;
    scsi_commands        = 0;

    /* One target on the bus: a disk that answers INQUIRY. */
    memset(scsi_devices, 0, sizeof(scsi_devices));
    scsi_devices[0][0].type            = SCSI_FIXED_DISK;
    scsi_devices[0][0].sc              = calloc(1, sizeof(scsi_common_t));
    scsi_devices[0][0].sc->tf          = scsi_dummy_tf;
    scsi_devices[0][0].command         = scsi_test_command;
    scsi_devices[0][0].sc->temp_buffer = calloc(1, 65536);

    scsi = virtio_scsi_init(&info);
    CHECK(scsi != NULL);
    check_pci_ids(VIRTIO_LEGACY_ID_SCSI, VIRTIO_ID_SCSI);
    CHECK(scsi->vdev.num_queues == 3);

    legacy_start(&scsi->vdev, io, base);

    /* Configuration: one request queue, eight targets, LUN 0 only. */
    CHECK(io_inl(io + 0x14, io_priv) == 1);
    CHECK(io_inw(io + 0x14 + 30, io_priv) == (SCSI_ID_MAX - 1));
    CHECK(io_inw(io + 0x14 + 28, io_priv) == 0); /* max_channel */
    CHECK(io_inl(io + 0x14 + 32, io_priv) == 0);

    /* INQUIRY on target 0, LUN 0. */
    memset(&guest_ram[req], 0, 51);
    guest_ram[req + 0] = 1;    /* LUN format */
    guest_ram[req + 1] = 0;    /* target */
    guest_ram[req + 2] = 0x40; /* single level LUN 0 */
    guest_ram[req + 3] = 0;
    put64(req + 8, 0x1122334455667788ULL);
    guest_ram[req + 19]     = 0x12; /* INQUIRY */
    guest_ram[req + 19 + 4] = 36;

    /* The response is the first device-writable buffer and the data-in comes
       after it, as spec 5.6.6.1 lays a request out (request, dataout,
       response, datain) and as the Linux driver builds it. */
    desc_set(base, 0, req, 51, VRING_DESC_F_NEXT, 1);
    desc_set(base, 1, resp, 108, VRING_DESC_F_WRITE | VRING_DESC_F_NEXT, 2);
    desc_set(base, 2, data, 36, VRING_DESC_F_WRITE, 0);
    avail_push(base, VIRTIO_SCSI_QNUM, 0);
    legacy_kick(io, VIRTIO_SCSI_VQ_REQUEST);

    CHECK(scsi_commands == 1);
    CHECK(used_idx(base, VIRTIO_SCSI_QNUM) == 1);
    CHECK(get32(resp + 0) == 0);      /* sense length */
    CHECK(get32(resp + 4) == 0);      /* residual */
    CHECK(guest_ram[resp + 10] == 0); /* SCSI status: good */
    CHECK(guest_ram[resp + 11] == VIRTIO_SCSI_S_OK);
    CHECK(guest_ram[data + 8] == '8');
    CHECK(guest_ram[data + 9] == '6');

    /* A target with nothing on it is refused as a bad target. */
    memset(&guest_ram[req], 0, 51);
    guest_ram[req + 1]  = 3;
    guest_ram[req + 19] = 0x12;

    desc_set(base, 0, req, 51, VRING_DESC_F_NEXT, 1);
    desc_set(base, 1, resp, 108, VRING_DESC_F_WRITE, 0);
    avail_push(base, VIRTIO_SCSI_QNUM, 0);
    legacy_kick(io, VIRTIO_SCSI_VQ_REQUEST);

    CHECK(guest_ram[resp + 11] == VIRTIO_SCSI_S_BAD_TARGET);

    /* READ (10) of two sectors, straight into the response chain. */
    memset(&guest_ram[req], 0, 51);
    guest_ram[req + 0]      = 1;
    guest_ram[req + 1]      = 0;
    guest_ram[req + 2]      = 0x40;
    guest_ram[req + 19]     = 0x28; /* READ (10) */
    guest_ram[req + 19 + 7] = 0;
    guest_ram[req + 19 + 8] = 2;

    for (int i = 0; i < 512; i++)
        disk_image[i] = (uint8_t) (i & 0xff);

    desc_set(base, 0, req, 51, VRING_DESC_F_NEXT, 1);
    desc_set(base, 1, resp, 108, VRING_DESC_F_WRITE | VRING_DESC_F_NEXT, 2);
    desc_set(base, 2, data, 1024, VRING_DESC_F_WRITE, 0);
    avail_push(base, VIRTIO_SCSI_QNUM, 0);
    legacy_kick(io, VIRTIO_SCSI_VQ_REQUEST);

    CHECK(guest_ram[resp + 11] == VIRTIO_SCSI_S_OK);
    CHECK(guest_ram[data] == 0);
    CHECK(guest_ram[data + 300] == (uint8_t) (300 & 0xff));

    /* A driver that leaves padding after the request header (QEMU works
       around the same thing) must still get its data and response in the
       buffers that follow the request. */
    memset(&guest_ram[data], 0, 1024);
    memset(&guest_ram[resp], 0, 108);
    for (int i = 51; i < 83; i++)
        guest_ram[req + i] = 0xa5; /* padding */

    desc_set(base, 0, req, 83, VRING_DESC_F_NEXT, 1);
    desc_set(base, 1, resp, 108, VRING_DESC_F_WRITE | VRING_DESC_F_NEXT, 2);
    desc_set(base, 2, data, 1024, VRING_DESC_F_WRITE, 0);
    avail_push(base, VIRTIO_SCSI_QNUM, 0);
    legacy_kick(io, VIRTIO_SCSI_VQ_REQUEST);

    CHECK(guest_ram[resp + 11] == VIRTIO_SCSI_S_OK);
    CHECK(guest_ram[data] == 0);
    CHECK(guest_ram[data + 300] == (uint8_t) (300 & 0xff));

    /* A command the target does not implement comes back with its sense
       data in the response. */
    scsi_sense[0]  = 0x70;
    scsi_sense[2]  = 0x05; /* illegal request */
    scsi_sense[12] = 0x20;

    memset(&guest_ram[req], 0, 51);
    guest_ram[req + 1]  = 0;
    guest_ram[req + 2]  = 0x40;
    guest_ram[req + 19] = 0xa1; /* something else */

    desc_set(base, 0, req, 51, VRING_DESC_F_NEXT, 1);
    desc_set(base, 1, resp, 108, VRING_DESC_F_WRITE, 0);
    avail_push(base, VIRTIO_SCSI_QNUM, 0);
    legacy_kick(io, VIRTIO_SCSI_VQ_REQUEST);

    CHECK(guest_ram[resp + 10] == SCSI_STATUS_CHECK_CONDITION);
    CHECK(guest_ram[resp + 11] == VIRTIO_SCSI_S_OK);
    CHECK(get32(resp) == 96);
    CHECK(guest_ram[resp + 12 + 2] == 0x05);
    CHECK(guest_ram[resp + 12 + 12] == 0x20);

    virtio_scsi_close(scsi);

    free(scsi_devices[0][0].sc->temp_buffer);
    free(scsi_devices[0][0].sc);
}

/*--- virtio-balloon ----------------------------------------------------*/

static void
test_balloon(void)
{
    static const device_t info = { .name = "test", .internal_name = "test", .local = 1 };
    virtio_balloon_t     *balloon;
    const uint16_t        io   = 0xd400;
    const uint32_t        base = 0x20000;

    memset(guest_ram, 0, sizeof(guest_ram));
    irq_line = irq_count = 0;

    balloon = virtio_balloon_init(&info);
    CHECK(balloon != NULL);
    check_pci_ids(VIRTIO_LEGACY_ID_BALLOON, VIRTIO_ID_BALLOON);

    legacy_start(&balloon->vdev, io, base);

    CHECK(io_inl(io + 0x14, io_priv) == 0);
    CHECK(io_inl(io + 0x18, io_priv) == 0);

    /* Inflate: the guest hands two pages back. */
    put32(0x1000, 0x12345);
    put32(0x1004, 0x23456);

    desc_set(base, 0, 0x1000, 8, 0, 0);
    avail_push(base, VIRTIO_BALLOON_QNUM, 0);
    legacy_kick(io, VIRTIO_BALLOON_DEFLATE);

    CHECK(used_idx(base, VIRTIO_BALLOON_QNUM) == 1);

    virtio_balloon_close(balloon);
}

int
main(void)
{
    test_rng_legacy();
    test_rng_modern();
    test_blk();
    test_net();
    test_scsi();
    test_balloon();

    if (failures != 0) {
        printf("%i check(s) failed\n", failures);
        return 1;
    }

    printf("all virtio checks passed\n");

    return 0;
}
