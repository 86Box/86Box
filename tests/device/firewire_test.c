#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            fprintf(stderr, "CHECK failed: %s (%s:%d)\n", #cond, __FILE__, __LINE__); \
            fflush(stderr);                                                      \
            _Exit(1);                                                            \
        }                                                                        \
    } while (0)

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/dma.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/timer.h>
#include <86box/firewire.h>
#include <86box/plat_unused.h>

/* Simulated 2 MB guest RAM. */
#define TEST_RAM_SIZE (2 * 1024 * 1024)
static uint8_t test_ram[TEST_RAM_SIZE];

/* Stub globals required by linked C files. */
const device_t device_none = { .internal_name = "none" };
int            other_scsi_present = 0;
uint64_t       tsc = 0;
uint64_t       TIMER_USEC = 1000;

/* IRQ capture. */
static uint8_t test_pci_slot = 6;
static void *test_pci_priv = NULL;
static uint8_t (*test_pci_read_fn)(int, int, int, void *) = NULL;
static void (*test_pci_write_fn)(int, int, int, uint8_t, void *) = NULL;

void
dma_bm_read(uint32_t phys_addr, uint8_t *dst, uint32_t total_size, UNUSED(int xfer_size))
{
    CHECK(phys_addr + total_size <= TEST_RAM_SIZE);
    memcpy(dst, test_ram + phys_addr, total_size);
}

void
dma_bm_write(uint32_t phys_addr, const uint8_t *src, uint32_t total_size, UNUSED(int xfer_size))
{
    CHECK(phys_addr + total_size <= TEST_RAM_SIZE);
    memcpy(test_ram + phys_addr, src, total_size);
}

void timer_add(UNUSED(pc_timer_t *t), UNUSED(void (*cb)(void *)), UNUSED(void *priv), UNUSED(int start)) {}
void timer_on_auto(UNUSED(pc_timer_t *t), UNUSED(double period)) {}
void timer_disable(UNUSED(pc_timer_t *t)) {}
void timer_stop(UNUSED(pc_timer_t *t)) {}

void
mem_mapping_add(UNUSED(mem_mapping_t *m), UNUSED(uint32_t base), UNUSED(uint32_t size),
                UNUSED(uint8_t (*rb)(uint32_t, void *)),
                UNUSED(uint16_t (*rw)(uint32_t, void *)),
                UNUSED(uint32_t (*rl)(uint32_t, void *)),
                UNUSED(void (*wb)(uint32_t, uint8_t, void *)),
                UNUSED(void (*ww)(uint32_t, uint16_t, void *)),
                UNUSED(void (*wl)(uint32_t, uint32_t, void *)),
                UNUSED(uint8_t *exec), UNUSED(uint32_t flags), UNUSED(void *priv))
{
}
void mem_mapping_set_addr(UNUSED(mem_mapping_t *m), UNUSED(uint32_t base), UNUSED(uint32_t size)) {}
void mem_mapping_disable(UNUSED(mem_mapping_t *m)) {}

void
pci_add_card(UNUSED(uint8_t add_type), uint8_t (*rd)(int, int, int, void *),
             void (*wr)(int, int, int, uint8_t, void *), void *priv, uint8_t *slot)
{
    test_pci_read_fn  = rd;
    test_pci_write_fn = wr;
    test_pci_priv     = priv;
    *slot             = test_pci_slot;
}

void
pci_irq(UNUSED(uint8_t slot), UNUSED(uint8_t pci_int), UNUSED(int level), int set, uint8_t *irq_state)
{
    *irq_state = (uint8_t) (!!set);
}

int
machine_has_bus(UNUSED(int mch), UNUSED(uintptr_t bus_flags))
{
    return 0;
}

int
device_is_valid(UNUSED(const device_t *dev), UNUSED(int mch))
{
    return 1;
}

const char *
device_get_internal_name(const device_t *dev)
{
    return dev->internal_name;
}

void *
device_add(const device_t *dev)
{
    return (dev->init != NULL) ? dev->init(dev) : NULL;
}

/* Simulated SCSI target for SBP-2 tests. */
scsi_device_t         scsi_devices[SCSI_BUS_MAX][SCSI_ID_MAX];
static uint8_t        sim_disk_data[4096];
static uint8_t        sim_temp_buf[4096];
static scsi_common_t  sim_sc;
static int            sim_scsi_present = 1;
static uint32_t       sim_pending_lba  = 0;
static uint32_t       sim_pending_len  = 0;
static uint8_t        sim_pending_op   = 0;

uint8_t
scsi_get_bus(void)
{
    return 0;
}

int
scsi_device_present(scsi_device_t *dev)
{
    return sim_scsi_present && (dev == &scsi_devices[0][0]);
}

void
scsi_device_command_phase0(scsi_device_t *sd, uint8_t *cdb)
{
    sd->sc->temp_buffer    = sim_temp_buf;
    sd->sc->temp_buffer_sz = sizeof(sim_temp_buf);
    memset(sd->sc->sense, 0, sizeof(sd->sc->sense));
    sd->status        = SCSI_STATUS_OK;
    sd->buffer_length = 0;
    sd->phase         = SCSI_PHASE_STATUS;
    sim_pending_op    = cdb[0];

    switch (cdb[0]) {
        case 0x12: /* INQUIRY */
            memset(sim_temp_buf, 0, 36);
            sim_temp_buf[0] = 0x00; /* direct-access block device */
            memcpy(sim_temp_buf + 8,  "86Box   ", 8);
            memcpy(sim_temp_buf + 16, "SBP2 Test Drive ", 16);
            memcpy(sim_temp_buf + 32, "1.0 ", 4);
            sd->phase         = SCSI_PHASE_DATA_IN;
            sd->buffer_length = 36;
            break;
        case 0x25: /* READ CAPACITY(10) */
            memset(sim_temp_buf, 0, 8);
            sim_temp_buf[0]   = 0x00;
            sim_temp_buf[1]   = 0x00;
            sim_temp_buf[2]   = 0x00;
            sim_temp_buf[3]   = 0x07; /* last LBA = 7 (8 sectors) */
            sim_temp_buf[6]   = 0x02; /* 512 bytes/sector */
            sd->phase         = SCSI_PHASE_DATA_IN;
            sd->buffer_length = 8;
            break;
        case 0x28: /* READ(10) */
            sim_pending_lba   = ((uint32_t) cdb[2] << 24) | ((uint32_t) cdb[3] << 16) |
                                ((uint32_t) cdb[4] << 8) | cdb[5];
            sim_pending_len   = (((uint32_t) cdb[7] << 8) | cdb[8]) * 512u;
            CHECK(sim_pending_lba * 512u + sim_pending_len <= sizeof(sim_disk_data));
            memcpy(sim_temp_buf, sim_disk_data + sim_pending_lba * 512u, sim_pending_len);
            sd->phase         = SCSI_PHASE_DATA_IN;
            sd->buffer_length = (int32_t) sim_pending_len;
            break;
        case 0x2A: /* WRITE(10) */
            sim_pending_lba   = ((uint32_t) cdb[2] << 24) | ((uint32_t) cdb[3] << 16) |
                                ((uint32_t) cdb[4] << 8) | cdb[5];
            sim_pending_len   = (((uint32_t) cdb[7] << 8) | cdb[8]) * 512u;
            sd->phase         = SCSI_PHASE_DATA_OUT;
            sd->buffer_length = (int32_t) sim_pending_len;
            break;
        case 0x00: /* TEST UNIT READY */
            sd->status = SCSI_STATUS_OK;
            break;
        default:
            sd->status        = SCSI_STATUS_CHECK_CONDITION;
            sd->sc->sense[0]  = 0x70;
            sd->sc->sense[2]  = 0x05; /* ILLEGAL REQUEST */
            sd->sc->sense[12] = 0x20; /* INVALID COMMAND OPERATION CODE */
            sd->sc->sense[13] = 0x00;
            break;
    }
}

void
scsi_device_command_phase1(scsi_device_t *sd)
{
    uint32_t off = sim_pending_lba * 512u;

    if (sim_pending_op == 0x2A) {
        CHECK(sd->sc->temp_buffer != NULL);
        CHECK(off + sim_pending_len <= sizeof(sim_disk_data));
        memcpy(sim_disk_data + off, sd->sc->temp_buffer, sim_pending_len);
    }
    /* Mirror scsi_disk.c: phase1 frees temp_buffer via command_stop(). */
    sd->sc->temp_buffer = NULL;
    sd->status          = SCSI_STATUS_OK;
}

void
scsi_device_command_stop(scsi_device_t *sd)
{
    if (sd->sc != NULL)
        sd->sc->temp_buffer = NULL;
    sd->status = SCSI_STATUS_OK;
}

static void
put_u32(uint32_t addr, uint32_t val)
{
    memcpy(test_ram + addr, &val, 4);
}

static uint32_t
get_u32(uint32_t addr)
{
    uint32_t v = 0;
    memcpy(&v, test_ram + addr, 4);
    return v;
}

static void
put_be32(uint32_t addr, uint32_t val)
{
    test_ram[addr + 0] = (uint8_t) (val >> 24);
    test_ram[addr + 1] = (uint8_t) (val >> 16);
    test_ram[addr + 2] = (uint8_t) (val >> 8);
    test_ram[addr + 3] = (uint8_t) val;
}

static uint32_t
get_be32(uint32_t addr)
{
    return ((uint32_t) test_ram[addr + 0] << 24) |
           ((uint32_t) test_ram[addr + 1] << 16) |
           ((uint32_t) test_ram[addr + 2] << 8) |
           ((uint32_t) test_ram[addr + 3]);
}

/* Helper to issue an AT Request descriptor block (OUTPUT_LAST_Immediate or
   OUTPUT_MORE_Immediate + OUTPUT_LAST) and execute it synchronously. */
static uint16_t
run_at_req_imm(fw_ohci_t *hc, uint32_t desc_addr, const uint32_t *hdr, int hdr_quads)
{
    put_u32(desc_addr + 0x00, (1u << 28) | (2u << 24) | (3u << 20) | (3u << 18) | (uint32_t) (hdr_quads * 4));
    put_u32(desc_addr + 0x04, 0);
    put_u32(desc_addr + 0x08, 0); /* Z=0 */
    put_u32(desc_addr + 0x0C, 0);
    for (int i = 0; i < 4; i++)
        put_u32(desc_addr + 0x10 + (uint32_t) i * 4u, (i < hdr_quads) ? hdr[i] : 0);

    fw_ohci_writel(FW_REG_AT_REQ_BASE + FW_CTX_CTRL_CLEAR, FW_CTX_RUN, hc);
    fw_ohci_writel(FW_REG_AT_REQ_BASE + FW_CTX_COMMAND_PTR, desc_addr | 2u, hc);
    fw_ohci_writel(FW_REG_AT_REQ_BASE + FW_CTX_CTRL_SET, FW_CTX_RUN, hc);
    return (uint16_t) (get_u32(desc_addr + 0x0C) >> 16);
}

static uint16_t
run_at_req_block(fw_ohci_t *hc, uint32_t desc_addr, const uint32_t *hdr,
                 uint32_t data_addr, uint16_t data_len)
{
    /* OUTPUT_MORE_Immediate (32B, 2 blocks). */
    put_u32(desc_addr + 0x00, (0u << 28) | (2u << 24) | (0u << 18) | 16u);
    put_u32(desc_addr + 0x04, 0);
    put_u32(desc_addr + 0x08, 0);
    put_u32(desc_addr + 0x0C, 0);
    for (int i = 0; i < 4; i++)
        put_u32(desc_addr + 0x10 + (uint32_t) i * 4u, hdr[i]);

    /* OUTPUT_LAST (16B, 1 block). */
    put_u32(desc_addr + 0x20, (1u << 28) | (0u << 24) | (3u << 20) | (3u << 18) | data_len);
    put_u32(desc_addr + 0x24, data_addr);
    put_u32(desc_addr + 0x28, 0); /* Z=0 */
    put_u32(desc_addr + 0x2C, 0);

    fw_ohci_writel(FW_REG_AT_REQ_BASE + FW_CTX_CTRL_CLEAR, FW_CTX_RUN, hc);
    fw_ohci_writel(FW_REG_AT_REQ_BASE + FW_CTX_COMMAND_PTR, desc_addr | 3u, hc);
    fw_ohci_writel(FW_REG_AT_REQ_BASE + FW_CTX_CTRL_SET, FW_CTX_RUN, hc);
    return (uint16_t) (get_u32(desc_addr + 0x2C) >> 16);
}

static void
setup_ar_ctx(fw_ohci_t *hc, uint32_t base_reg, uint32_t desc_addr, uint32_t buf_addr, uint16_t buf_size)
{
    put_u32(desc_addr + 0x00, (2u << 28) | (1u << 27) | (3u << 20) | (3u << 18) | buf_size);
    put_u32(desc_addr + 0x04, buf_addr);
    put_u32(desc_addr + 0x08, 0);
    put_u32(desc_addr + 0x0C, buf_size);

    fw_ohci_writel(base_reg + FW_CTX_CTRL_CLEAR, FW_CTX_RUN, hc);
    fw_ohci_writel(base_reg + FW_CTX_COMMAND_PTR, desc_addr | 1u, hc);
    fw_ohci_writel(base_reg + FW_CTX_CTRL_SET, FW_CTX_RUN, hc);
}

static void
test_ohci_registers_and_irqs(void)
{
    memset(test_ram, 0, sizeof(test_ram));
    fw_ohci_t *hc = fw_ohci_create(0x00010010u, 0x00080028u, 0x08002802u, 0x00122600u, 3);
    assert(hc != NULL);

    assert(fw_ohci_readl(FW_REG_VERSION, hc) == 0x00010010u);
    assert(fw_ohci_readl(FW_REG_BUS_ID, hc) == 0x31333934u);
    assert(fw_ohci_readl(FW_REG_GUID_HI, hc) == 0x08002802u);
    assert(fw_ohci_readl(FW_REG_GUID_LO, hc) == 0x00122600u);
    assert(fw_ohci_readl(FW_REG_VENDOR_ID, hc) == 0x00080028u);

    /* GUID is read-only after hardware reset. */
    fw_ohci_writel(FW_REG_GUID_HI, 0xDEADBEEFu, hc);
    assert(fw_ohci_readl(FW_REG_GUID_HI, hc) == 0x08002802u);

    /* Enable LPS so SCLK domain registers are accessible. */
    fw_ohci_writel(FW_REG_HC_CONTROL_SET, FW_HC_LPS, hc);
    assert(fw_ohci_readl(FW_REG_INIT_BW_AVAIL, hc) == 0x1333u);

    /* Iso context count probing returns 8 IT and 8 IR contexts (0xFF). */
    fw_ohci_writel(FW_REG_ISO_XMIT_MASK_SET, 0xFFFFFFFFu, hc);
    assert(fw_ohci_readl(FW_REG_ISO_XMIT_MASK_SET, hc) == 0xFFu);
    fw_ohci_writel(FW_REG_ISO_RECV_MASK_SET, 0xFFFFFFFFu, hc);
    assert(fw_ohci_readl(FW_REG_ISO_RECV_MASK_SET, hc) == 0xFFu);
    fw_ohci_writel(FW_REG_ISO_XMIT_MASK_CLR, 0xFFFFFFFFu, hc);
    fw_ohci_writel(FW_REG_ISO_RECV_MASK_CLR, 0xFFFFFFFFu, hc);

    /* IntEventSet vs IntEventClear masked reads. */
    fw_ohci_writel(FW_REG_INT_EVENT_SET, FW_INT_SOFT_INTERRUPT, hc);
    assert((fw_ohci_readl(FW_REG_INT_EVENT_SET, hc) & FW_INT_SOFT_INTERRUPT) != 0);
    assert((fw_ohci_readl(FW_REG_INT_EVENT_CLEAR, hc) & FW_INT_SOFT_INTERRUPT) == 0);
    fw_ohci_writel(FW_REG_INT_MASK_SET, FW_INT_SOFT_INTERRUPT | FW_INT_MASTER_ENABLE, hc);
    assert((fw_ohci_readl(FW_REG_INT_EVENT_CLEAR, hc) & FW_INT_SOFT_INTERRUPT) != 0);

    /* selfIDComplete and selfIDComplete2 must be writable in IntMask and clearable in IntEvent. */
    fw_ohci_writel(FW_REG_INT_MASK_SET, FW_INT_SELF_ID_COMPLETE | FW_INT_SELF_ID_COMPLETE2, hc);
    CHECK((fw_ohci_readl(FW_REG_INT_MASK_SET, hc) & (FW_INT_SELF_ID_COMPLETE | FW_INT_SELF_ID_COMPLETE2)) ==
          (FW_INT_SELF_ID_COMPLETE | FW_INT_SELF_ID_COMPLETE2));
    fw_ohci_writel(FW_REG_INT_EVENT_SET, FW_INT_SELF_ID_COMPLETE | FW_INT_SELF_ID_COMPLETE2, hc);
    CHECK((fw_ohci_readl(FW_REG_INT_EVENT_SET, hc) & (FW_INT_SELF_ID_COMPLETE | FW_INT_SELF_ID_COMPLETE2)) ==
          (FW_INT_SELF_ID_COMPLETE | FW_INT_SELF_ID_COMPLETE2));
    fw_ohci_writel(FW_REG_INT_EVENT_CLEAR, FW_INT_SELF_ID_COMPLETE | FW_INT_SELF_ID_COMPLETE2, hc);
    CHECK((fw_ohci_readl(FW_REG_INT_EVENT_SET, hc) & (FW_INT_SELF_ID_COMPLETE | FW_INT_SELF_ID_COMPLETE2)) == 0);

    /* isochTx/isochRx are read-only in IntEventSet but writable in IntMaskSet. */
    fw_ohci_writel(FW_REG_INT_EVENT_SET, FW_INT_ISOCH_TX | FW_INT_ISOCH_RX, hc);
    CHECK((fw_ohci_readl(FW_REG_INT_EVENT_SET, hc) & (FW_INT_ISOCH_TX | FW_INT_ISOCH_RX)) == 0);
    fw_ohci_writel(FW_REG_INT_MASK_SET, FW_INT_ISOCH_TX | FW_INT_ISOCH_RX, hc);
    CHECK((fw_ohci_readl(FW_REG_INT_MASK_SET, hc) & (FW_INT_ISOCH_TX | FW_INT_ISOCH_RX)) ==
          (FW_INT_ISOCH_TX | FW_INT_ISOCH_RX));

    /* HCControlClear can clear linkEnable and LPS. */
    fw_ohci_writel(FW_REG_HC_CONTROL_SET, FW_HC_LINK_ENABLE | FW_HC_LPS, hc);
    fw_ohci_writel(FW_REG_HC_CONTROL_CLEAR, FW_HC_LINK_ENABLE | FW_HC_LPS, hc);
    CHECK((fw_ohci_readl(FW_REG_HC_CONTROL_SET, hc) & (FW_HC_LINK_ENABLE | FW_HC_LPS)) == 0);
    fw_ohci_writel(FW_REG_HC_CONTROL_SET, FW_HC_LPS, hc);

    /* IsochronousCycleTimer advances when cycleTimerEnable is set. */
    fw_ohci_writel(FW_REG_CYCLE_TIMER, 0, hc);
    fw_ohci_writel(FW_REG_LINK_CONTROL_SET, FW_LINK_CYCLE_TIMER_EN, hc);
    uint32_t ct0 = fw_ohci_readl(FW_REG_CYCLE_TIMER, hc);
    tsc += 200u * TIMER_USEC;
    uint32_t ct1 = fw_ohci_readl(FW_REG_CYCLE_TIMER, hc);
    CHECK(ct1 != ct0);
    CHECK(((ct1 >> 12) & 0x1FFFu) >= 1u);

    /* Soft reset preserves GUID & ConfigROMhdr. */
    fw_ohci_writel(FW_REG_CONFIG_ROM_HDR, 0x0404ABCDu, hc);
    fw_ohci_writel(FW_REG_HC_CONTROL_SET, FW_HC_SOFT_RESET, hc);
    assert(fw_ohci_readl(FW_REG_GUID_HI, hc) == 0x08002802u);
    assert(fw_ohci_readl(FW_REG_CONFIG_ROM_HDR, hc) == 0x0404ABCDu);
    assert((fw_ohci_readl(FW_REG_INT_MASK_SET, hc) & FW_INT_MASTER_ENABLE) == 0);

    fw_ohci_destroy(hc);
    printf("PASS: test_ohci_registers_and_irqs\n");
}

static void
test_autonomous_csrs(void)
{
    fw_ohci_t *hc = fw_ohci_create(0x00010010u, 0x00080028u, 0x08002802u, 0x00122601u, 3);
    fw_ohci_writel(FW_REG_HC_CONTROL_SET, FW_HC_LPS, hc);

    /* Compare-and-swap BUS_MANAGER_ID from 0x3F -> 0x05. */
    fw_ohci_writel(FW_REG_CSR_COMPARE_DATA, 0x3Fu, hc);
    fw_ohci_writel(FW_REG_CSR_DATA, 0x05u, hc);
    fw_ohci_writel(FW_REG_CSR_CONTROL, 0u, hc);
    assert(fw_ohci_readl(FW_REG_CSR_CONTROL, hc) == (FW_CSR_DONE | 0u));
    assert(fw_ohci_readl(FW_REG_CSR_DATA, hc) == 0x3Fu);

    /* Mismatched compare should leave BUS_MANAGER_ID as 0x05 and return 0x05. */
    fw_ohci_writel(FW_REG_CSR_COMPARE_DATA, 0x3Fu, hc);
    fw_ohci_writel(FW_REG_CSR_DATA, 0x09u, hc);
    fw_ohci_writel(FW_REG_CSR_CONTROL, 0u, hc);
    assert(fw_ohci_readl(FW_REG_CSR_DATA, hc) == 0x05u);

    /* Blocked during busReset. */
    fw_ohci_writel(FW_REG_INT_EVENT_SET, FW_INT_BUS_RESET, hc);
    fw_ohci_writel(FW_REG_CSR_COMPARE_DATA, 0x05u, hc);
    fw_ohci_writel(FW_REG_CSR_DATA, 0x0Au, hc);
    fw_ohci_writel(FW_REG_CSR_CONTROL, 0u, hc);
    fw_ohci_writel(FW_REG_INT_EVENT_CLEAR, FW_INT_BUS_RESET, hc);
    fw_ohci_writel(FW_REG_CSR_COMPARE_DATA, 0x05u, hc);
    fw_ohci_writel(FW_REG_CSR_DATA, 0x05u, hc);
    fw_ohci_writel(FW_REG_CSR_CONTROL, 0u, hc);
    assert(fw_ohci_readl(FW_REG_CSR_DATA, hc) == 0x05u);

    fw_ohci_destroy(hc);
    printf("PASS: test_autonomous_csrs\n");
}

static void
test_phy_and_self_id_bus_reset(void)
{
    memset(test_ram, 0, sizeof(test_ram));
    fw_ohci_t *hc = fw_ohci_create(0x00010010u, 0x00080028u, 0x08002802u, 0x00122602u, 3);
    fw_ohci_set_bus_master(hc, 1);
    fw_ohci_set_phy_vendor(hc, 0x080028u, 0x423103u);

    fw_ohci_writel(FW_REG_HC_CONTROL_SET, FW_HC_LPS, hc);
    fw_ohci_writel(FW_REG_SELF_ID_BUFFER, 0x10000u, hc);
    fw_ohci_writel(FW_REG_LINK_CONTROL_SET, FW_LINK_RCV_SELF_ID, hc);

    /* Configure AR Request buffer to receive synthesized bus reset packet. */
    setup_ar_ctx(hc, FW_REG_AR_REQ_BASE, 0x1000u, 0x2000u, 0x1000u);

    /* Read PHY reg 2 (extended 1394a PHY + num ports = 0xE3). */
    fw_ohci_writel(FW_REG_PHY_CONTROL, FW_PHY_RD_REG | (2u << FW_PHY_REG_ADDR_SHIFT), hc);
    uint32_t pc = fw_ohci_readl(FW_REG_PHY_CONTROL, hc);
    CHECK(pc & FW_PHY_RD_DONE);
    CHECK(((pc >> FW_PHY_RD_DATA_SHIFT) & 0xFFu) == 0xE3u);
    CHECK(fw_ohci_readl(FW_REG_INT_EVENT_SET, hc) & FW_INT_PHY_REG_RCVD);

    /* Select page 1, read vendor OUI byte 0 (reg 10). */
    fw_ohci_writel(FW_REG_PHY_CONTROL, FW_PHY_WR_REG | (7u << FW_PHY_REG_ADDR_SHIFT) | (1u << 5), hc);
    fw_ohci_writel(FW_REG_PHY_CONTROL, FW_PHY_RD_REG | (10u << FW_PHY_REG_ADDR_SHIFT), hc);
    pc = fw_ohci_readl(FW_REG_PHY_CONTROL, hc);
    assert(((pc >> FW_PHY_RD_DATA_SHIFT) & 0xFFu) == 0x08u);

    /* Enable link & run bus reset synchronously. */
    fw_ohci_writel(FW_REG_HC_CONTROL_SET, FW_HC_LINK_ENABLE, hc);
    fw_ohci_process_bus_reset(hc);

    uint32_t nid = fw_ohci_readl(FW_REG_NODE_ID, hc);
    assert((nid & FW_NODE_ID_VALID) != 0);
    assert((nid & FW_NODE_ID_ROOT) != 0);
    assert((nid & FW_NODE_ID_CPS) != 0);

    uint32_t ev = fw_ohci_readl(FW_REG_INT_EVENT_SET, hc);
    assert(ev & FW_INT_SELF_ID_COMPLETE);
    assert(ev & FW_INT_SELF_ID_COMPLETE2);

    /* Verify SelfID buffer generation & size in bits [10:2]. */
    uint32_t sid_cnt = fw_ohci_readl(FW_REG_SELF_ID_COUNT, hc);
    uint32_t gen     = (sid_cnt >> FW_SELF_ID_GEN_SHIFT) & 0xFFu;
    uint32_t quads   = (sid_cnt >> FW_SELF_ID_SIZE_SHIFT) & 0x1FFu;
    assert(quads == 3u); /* 1 header + 1 node * 2 */
    assert(((get_u32(0x10000u) >> 16) & 0xFFu) == gen);
    assert((get_u32(0x10004u) ^ get_u32(0x10008u)) == 0xFFFFFFFFu);

    /* Verify synthesized AR Request bus reset packet (OHCI 1.1 Figure 8-6). */
    assert(get_u32(0x2000u) == 0x000000E0u);
    assert(((get_u32(0x2008u) >> 16) & 0xFFu) == gen);
    assert(((get_u32(0x200Cu) >> 16) & 0x1Fu) == FW_EVT_BUS_RESET);

    fw_ohci_destroy(hc);
    printf("PASS: test_phy_and_self_id_bus_reset\n");
}

static void
test_at_ar_loopback_and_phys_dma(void)
{
    memset(test_ram, 0, sizeof(test_ram));
    fw_ohci_t *hc = fw_ohci_create(0x00010010u, 0x00080028u, 0x08002802u, 0x00122603u, 3);
    fw_ohci_set_bus_master(hc, 1);
    fw_ohci_writel(FW_REG_HC_CONTROL_SET, FW_HC_LPS | FW_HC_LINK_ENABLE, hc);
    fw_ohci_process_bus_reset(hc);
    fw_ohci_writel(FW_REG_INT_EVENT_CLEAR, FW_INT_BUS_RESET, hc);

    setup_ar_ctx(hc, FW_REG_AR_REQ_BASE,  0x1000u, 0x2000u, 0x1000u);
    setup_ar_ctx(hc, FW_REG_AR_RESP_BASE, 0x1100u, 0x3000u, 0x1000u);

    uint16_t host_nid = (uint16_t) (fw_ohci_readl(FW_REG_NODE_ID, hc) & 0xFFFFu);

    /* Loopback quadlet read of BusID (0xFFFFF0000404). */
    uint32_t hdr[4] = {
        (2u << 16) | (7u << 10) | (FW_TCODE_READQ << 4),
        ((uint32_t) host_nid << 16) | 0xFFFFu,
        0xF0000404u,
        0
    };
    uint16_t st = run_at_req_imm(hc, 0x4000u, hdr, 3);
    assert((st & 0x1Fu) == FW_ACK_PENDING);
    assert(fw_ohci_readl(FW_REG_INT_EVENT_SET, hc) & FW_INT_RS_PKT);
    /* noByteSwapData == 0 -> wire quadlet "1394" (0x31333934) is byte-swapped in RAM. */
    assert(get_be32(0x300Cu) == 0x31333934u);

    /* Test missing node returns EVT_MISSING_ACK. */
    hdr[1] = (0xFFC5u << 16) | 0xFFFFu;
    st     = run_at_req_imm(hc, 0x4040u, hdr, 3);
    assert((st & 0x1Fu) == FW_EVT_MISSING_ACK);

    /* Test Physical DMA filtering and PhysicalUpperBound. */
    fw_ohci_writel(FW_REG_PHYS_UPPER_BOUND, 0x00010000u, hc); /* 4 GB? No: 0x10000 << 16 = 4GB; use 0x00000010 (1 MB) */
    fw_ohci_writel(FW_REG_PHYS_UPPER_BOUND, 0x00000010u, hc);
    fw_ohci_writel(FW_REG_ASYNC_REQ_FILT_HI_S, (1u << 31), hc);
    fw_ohci_writel(FW_REG_PHYS_REQ_FILT_HI_S, (1u << 31), hc);

    uint8_t wdata[8] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88 };
    /* Below 1 MB -> direct RAM write. */
    assert(fw_host_write(hc, 0xFFC0u, 0x00050000ULL, wdata, 8) == FW_RCODE_COMPLETE);
    assert(memcmp(test_ram + 0x50000u, wdata, 8) == 0);

    /* Above 1 MB -> routed to AR Request DMA context. */
    fw_ohci_writel(FW_REG_INT_EVENT_CLEAR, FW_INT_RQ_PKT, hc);
    assert(fw_host_write(hc, 0xFFC0u, 0x00200000ULL, wdata, 8) == FW_RCODE_COMPLETE);
    assert(fw_ohci_readl(FW_REG_INT_EVENT_SET, hc) & FW_INT_RQ_PKT);

    fw_ohci_destroy(hc);
    printf("PASS: test_at_ar_loopback_and_phys_dma\n");
}

static void
test_sbp2_end_to_end(void)
{
    memset(test_ram, 0, sizeof(test_ram));
    memset(sim_disk_data, 0, sizeof(sim_disk_data));
    memset(&sim_sc, 0, sizeof(sim_sc));
    memset(scsi_devices, 0, sizeof(scsi_devices));
    sim_sc.temp_buffer       = sim_temp_buf;
    sim_sc.temp_buffer_sz    = sizeof(sim_temp_buf);
    scsi_devices[0][0].sc    = &sim_sc;
    scsi_devices[0][0].type  = SCSI_FIXED_DISK;

    fw_ohci_t *hc = fw_ohci_create(0x00010010u, 0x00080028u, 0x08002802u, 0x00122604u, 3);
    fw_ohci_set_bus_master(hc, 1);
    fw_ohci_writel(FW_REG_HC_CONTROL_SET, FW_HC_LPS | FW_HC_LINK_ENABLE, hc);

    /* Attach SBP-2 bridge device. */
    void *sbp2_priv = firewire_sbp2_device.init(&firewire_sbp2_device);
    assert(sbp2_priv != NULL);

    fw_ohci_process_bus_reset(hc);
    fw_ohci_writel(FW_REG_INT_EVENT_CLEAR, FW_INT_BUS_RESET, hc);
    fw_ohci_writel(FW_REG_ASYNC_REQ_FILT_HI_S, (1u << 31), hc);
    fw_ohci_writel(FW_REG_PHYS_REQ_FILT_HI_S, (1u << 31), hc);

    setup_ar_ctx(hc, FW_REG_AR_REQ_BASE,  0x1000u, 0x2000u, 0x1000u);
    setup_ar_ctx(hc, FW_REG_AR_RESP_BASE, 0x1100u, 0x3000u, 0x1000u);

    uint16_t sbp2_nid = 0xFFC0u;

    /* 1. Read SBP-2 Config ROM Bus Info Block quadlet 1 ("1394"). */
    uint32_t hdr[4] = {
        (2u << 16) | (1u << 10) | (FW_TCODE_READQ << 4),
        ((uint32_t) sbp2_nid << 16) | 0xFFFFu,
        0xF0000404u,
        0
    };
    uint16_t st = run_at_req_imm(hc, 0x4000u, hdr, 3);
    assert((st & 0x1Fu) == FW_ACK_PENDING);
    assert(get_be32(0x300Cu) == 0x31333934u);

    /* 2. Build Management ORB for LOGIN at 0x6000 (NCITS 325-1998 Table 13). */
    uint32_t login_resp_addr = 0x6100u;
    uint32_t status_fifo     = 0x6200u;
    put_be32(0x6008u, 0x0000u);
    put_be32(0x600Cu, login_resp_addr);
    put_be32(0x6010u, (1u << 31) | (1u << 28) | (2u << 20) | (0u << 16) | 0x4000u); /* notify, exclusive, reconnect=2, LOGIN, ordered LUN 0 (0x4000) */
    put_be32(0x6014u, 16u);                                                    /* login_response_length */
    put_be32(0x6018u, 0x0000u);
    put_be32(0x601Cu, status_fifo);

    /* Write Management ORB pointer to MANAGEMENT_AGENT (0xFFFFF0010000). */
    put_be32(0x5000u, 0x0000u);
    put_be32(0x5004u, 0x6000u);
    hdr[0] = (2u << 16) | (2u << 10) | (FW_TCODE_WRITEB << 4);
    hdr[1] = ((uint32_t) sbp2_nid << 16) | 0xFFFFu;
    hdr[2] = 0xF0010000u;
    hdr[3] = (8u << 16);
    st     = run_at_req_block(hc, 0x4100u, hdr, 0x5000u, 8);
    CHECK((st & 0x1Fu) == FW_ACK_PENDING);

    /* Verify Login Response (reserved high 16 bits = 0) and Command Block Agent base. */
    CHECK(get_be32(login_resp_addr + 4u) == 0x0000FFFFu);
    uint32_t agent_lo = get_be32(login_resp_addr + 8u);
    CHECK(agent_lo == 0xF0020000u);
    CHECK((test_ram[status_fifo] & 0x30u) == 0x00u); /* RESP_COMPLETE */
    CHECK(((test_ram[status_fifo + 2] << 8) | test_ram[status_fifo + 3]) == 0x0000u);
    CHECK(get_be32(status_fifo + 4u) == 0x6000u);

    /* 3. Issue INQUIRY Command Block ORB at 0x7000 -> data buffer 0x7100. */
    memset(test_ram + status_fifo, 0xAA, 32);
    put_be32(0x7000u, 0x80000000u); /* null next_ORB */
    put_be32(0x7004u, 0x00000000u);
    put_be32(0x7008u, 0x00000000u);
    put_be32(0x700Cu, 0x7100u);     /* data_descriptor */
    put_be32(0x7010u, (1u << 31) | (1u << 27) | 36u); /* notify=1, dir=1 (read), len=36 */
    test_ram[0x7014u] = 0x12;       /* INQUIRY */
    test_ram[0x7018u] = 36;

    put_be32(0x5000u, 0x0000u);
    put_be32(0x5004u, 0x7000u);
    hdr[2] = agent_lo + 0x08u;      /* ORB_POINTER */
    st     = run_at_req_block(hc, 0x4200u, hdr, 0x5000u, 8);
    CHECK((st & 0x1Fu) == FW_ACK_PENDING);
    CHECK(memcmp(test_ram + 0x7108u, "86Box   ", 8) == 0);
    CHECK(memcmp(test_ram + 0x7110u, "SBP2 Test Drive ", 16) == 0);
    CHECK((test_ram[status_fifo] & 0x30u) == 0x00u);
    CHECK(((test_ram[status_fifo + 2] << 8) | test_ram[status_fifo + 3]) == 0x0000u);
    CHECK(get_be32(status_fifo + 4u) == 0x7000u);

    /* 3b. Issue READ CAPACITY(10) Command Block ORB at 0x7140 -> data buffer 0x7180. */
    memset(test_ram + 0x7180u, 0xCC, 8);
    put_be32(0x7140u, 0x80000000u);
    put_be32(0x7144u, 0x00000000u);
    put_be32(0x7148u, 0x00000000u);
    put_be32(0x714Cu, 0x7180u);
    put_be32(0x7150u, (1u << 31) | (1u << 27) | 8u);
    memset(test_ram + 0x7154u, 0, 12);
    test_ram[0x7154u] = 0x25;       /* READ CAPACITY(10) */

    put_be32(0x5000u, 0x0000u);
    put_be32(0x5004u, 0x7140u);
    hdr[2] = agent_lo + 0x08u;      /* ORB_POINTER */
    st     = run_at_req_block(hc, 0x4240u, hdr, 0x5000u, 8);
    CHECK((st & 0x1Fu) == FW_ACK_PENDING);
    CHECK(get_be32(0x7180u) == 7u);
    CHECK(get_be32(0x7184u) == 512u);

    /* 4. Issue WRITE(10) LBA 0 (512B) then READ(10) LBA 0 via unrestricted scatter-gather page table. */
    for (int i = 0; i < 512; i++)
        test_ram[0x8000u + i] = (uint8_t) (i ^ 0x5Au);

    put_be32(0x7200u, 0x80000000u);
    put_be32(0x7208u, 0x00000000u);
    put_be32(0x720Cu, 0x8000u);
    put_be32(0x7210u, (1u << 31) | (0u << 27) | 512u); /* dir=0 (write) */
    memset(test_ram + 0x7214u, 0, 12);
    test_ram[0x7214u] = 0x2A;       /* WRITE(10) */
    test_ram[0x721Cu] = 1;          /* CDB[8] = 1 block */

    put_be32(0x5000u, 0x0000u);
    put_be32(0x5004u, 0x7200u);
    st = run_at_req_block(hc, 0x4300u, hdr, 0x5000u, 8);
    CHECK((st & 0x1Fu) == FW_ACK_PENDING);

    /* Scatter-gather page table at 0x9000 splitting 512B into two 256B chunks. */
    put_be32(0x9000u, (256u << 16) | 0u);
    put_be32(0x9004u, 0x9100u);
    put_be32(0x9008u, (256u << 16) | 0u);
    put_be32(0x900Cu, 0x9300u);

    put_be32(0x7300u, 0x80000000u);
    put_be32(0x7308u, 0x00000000u);
    put_be32(0x730Cu, 0x9000u);
    put_be32(0x7310u, (1u << 31) | (1u << 27) | (1u << 19) | 2u); /* pt_present=1, 2 entries */
    memset(test_ram + 0x7314u, 0, 12);
    test_ram[0x7314u] = 0x28;       /* READ(10) */
    test_ram[0x731Cu] = 1;          /* CDB[8] = 1 block */

    put_be32(0x5000u, 0x0000u);
    put_be32(0x5004u, 0x7300u);
    st = run_at_req_block(hc, 0x4400u, hdr, 0x5000u, 8);
    CHECK((st & 0x1Fu) == FW_ACK_PENDING);
    CHECK(memcmp(test_ram + 0x9100u, test_ram + 0x8000u, 256) == 0);
    CHECK(memcmp(test_ram + 0x9300u, test_ram + 0x8100u, 256) == 0);

    /* 5. Unsupported command returns CHECK CONDITION sense status block. */
    memset(test_ram + status_fifo, 0x00, 32);
    put_be32(0x7400u, 0x80000000u);
    put_be32(0x7410u, 0u); /* notify=0 — CHECK CONDITION must still post status! */
    memset(test_ram + 0x7414u, 0, 12);
    test_ram[0x7414u] = 0xFF;
    put_be32(0x5000u, 0x0000u);
    put_be32(0x5004u, 0x7400u);
    st = run_at_req_block(hc, 0x4500u, hdr, 0x5000u, 8);
    CHECK((st & 0x1Fu) == FW_ACK_PENDING);
    CHECK((test_ram[status_fifo] & 0x08u) != 0);       /* dead=1 */
    CHECK(test_ram[status_fifo + 8] == SCSI_STATUS_CHECK_CONDITION);
    CHECK(test_ram[status_fifo + 9] == 0x05);          /* ILLEGAL REQUEST */
    CHECK(test_ram[status_fifo + 10] == 0x20);         /* INVALID COMMAND OPERATION CODE */
    CHECK(test_ram[status_fifo + 11] == 0x00);         /* ASCQ */
    CHECK(get_be32(status_fifo + 4u) == 0x7400u);

    /* Reset Fetch Agent (AGENT_RESET) after dead state. */
    hdr[0] = (2u << 16) | (3u << 10) | (FW_TCODE_WRITEQ << 4);
    hdr[2] = agent_lo + 0x04u;
    hdr[3] = 0;
    st     = run_at_req_imm(hc, 0x4540u, hdr, 4);
    CHECK((st & 0x1Fu) == FW_ACK_PENDING);
    hdr[0] = (2u << 16) | (2u << 10) | (FW_TCODE_WRITEB << 4);
    hdr[3] = (8u << 16);

    /* 6. Bus reset + RECONNECT (function = 3, login_id = 0).
       Use a distinct status_FIFO (NCITS 325-1998 Table 15) to verify RECONNECT
       status is delivered to the management ORB's status_FIFO, not the login's. */
    uint32_t mgt_status_fifo = 0x6300u;
    fw_ohci_process_bus_reset(hc);
    fw_ohci_writel(FW_REG_INT_EVENT_CLEAR, FW_INT_BUS_RESET, hc);
    fw_ohci_writel(FW_REG_ASYNC_REQ_FILT_HI_S, (1u << 31), hc);
    fw_ohci_writel(FW_REG_PHYS_REQ_FILT_HI_S, (1u << 31), hc);
    memset(test_ram + status_fifo, 0xAA, 32);
    memset(test_ram + mgt_status_fifo, 0xAA, 32);
    put_be32(0x6010u, (1u << 31) | (3u << 16) | 0u); /* notify, RECONNECT, login_id = 0 */
    put_be32(0x6018u, 0x0000u);
    put_be32(0x601Cu, mgt_status_fifo);
    put_be32(0x5000u, 0x0000u);
    put_be32(0x5004u, 0x6000u);
    hdr[2] = 0xF0010000u;
    st     = run_at_req_block(hc, 0x4580u, hdr, 0x5000u, 8);
    CHECK((st & 0x1Fu) == FW_ACK_PENDING);
    CHECK((test_ram[mgt_status_fifo] & 0x30u) == 0x00u);
    CHECK(get_be32(mgt_status_fifo + 4u) == 0x6000u);
    CHECK(test_ram[status_fifo] == 0xAAu);

    /* 7. LOGOUT (function = 7, login_id = 0) with its own status_FIFO. */
    memset(test_ram + status_fifo, 0xAA, 32);
    memset(test_ram + mgt_status_fifo, 0xAA, 32);
    put_be32(0x6010u, (1u << 31) | (7u << 16) | 0u); /* notify, LOGOUT, login_id = 0 */
    put_be32(0x601Cu, mgt_status_fifo);
    put_be32(0x5000u, 0x0000u);
    put_be32(0x5004u, 0x6000u);
    hdr[2] = 0xF0010000u;
    st     = run_at_req_block(hc, 0x4600u, hdr, 0x5000u, 8);
    CHECK((st & 0x1Fu) == FW_ACK_PENDING);
    CHECK((test_ram[mgt_status_fifo] & 0x30u) == 0x00u);
    CHECK(get_be32(mgt_status_fifo + 4u) == 0x6000u);
    CHECK(test_ram[status_fifo] == 0xAAu);

    firewire_sbp2_device.close(sbp2_priv);
    fw_ohci_destroy(hc);
    printf("PASS: test_sbp2_end_to_end\n");
}

static void
test_multi_controller_isolation(void)
{
    memset(test_ram, 0, sizeof(test_ram));
    fw_ohci_t *hc1 = fw_ohci_create(0x00010000u, 0x00080028u, 0x08002801u, 0x00122200u, 2);
    fw_ohci_t *hc2 = fw_ohci_create(0x00010010u, 0x00080028u, 0x08002802u, 0x00122600u, 3);
    CHECK(hc1 != NULL && hc2 != NULL);

    fw_ohci_set_bus_master(hc1, 1);
    fw_ohci_set_bus_master(hc2, 1);
    fw_ohci_writel(FW_REG_HC_CONTROL_SET, FW_HC_LPS | FW_HC_LINK_ENABLE, hc1);
    fw_ohci_writel(FW_REG_HC_CONTROL_SET, FW_HC_LPS | FW_HC_LINK_ENABLE, hc2);

    /* Attach SBP-2 bridge: should attach only to primary controller hc1. */
    void *sbp2_priv = firewire_sbp2_device.init(&firewire_sbp2_device);
    CHECK(sbp2_priv != NULL);

    fw_ohci_process_bus_reset(hc1);
    fw_ohci_process_bus_reset(hc2);

    /* hc1 sees 1 attached device (local PHY ID = 1); hc2 sees 0 (local PHY ID = 0). */
    CHECK((fw_ohci_readl(FW_REG_NODE_ID, hc1) & FW_NODE_ID_NUM_MASK) == 1u);
    CHECK((fw_ohci_readl(FW_REG_NODE_ID, hc2) & FW_NODE_ID_NUM_MASK) == 0u);

    /* Port 0 on hc1 reports connected (0xAE); port 0 on hc2 reports disconnected (0xA0). */
    fw_ohci_writel(FW_REG_PHY_CONTROL, FW_PHY_WR_REG | (7u << FW_PHY_REG_ADDR_SHIFT) | 0u, hc1);
    fw_ohci_writel(FW_REG_PHY_CONTROL, FW_PHY_RD_REG | (8u << FW_PHY_REG_ADDR_SHIFT), hc1);
    CHECK(((fw_ohci_readl(FW_REG_PHY_CONTROL, hc1) >> FW_PHY_RD_DATA_SHIFT) & 0xFFu) == 0xAEu);

    fw_ohci_writel(FW_REG_PHY_CONTROL, FW_PHY_WR_REG | (7u << FW_PHY_REG_ADDR_SHIFT) | 0u, hc2);
    fw_ohci_writel(FW_REG_PHY_CONTROL, FW_PHY_RD_REG | (8u << FW_PHY_REG_ADDR_SHIFT), hc2);
    CHECK(((fw_ohci_readl(FW_REG_PHY_CONTROL, hc2) >> FW_PHY_RD_DATA_SHIFT) & 0xFFu) == 0xA0u);

    firewire_sbp2_device.close(sbp2_priv);
    fw_ohci_destroy(hc2);
    fw_ohci_destroy(hc1);
    printf("PASS: test_multi_controller_isolation\n");
}

static void
test_pci_cards(void)
{
    const device_t *cards[3] = {
        &fw_ti_tsb12lv22_onboard_device,
        &fw_ti_tsb12lv26_device,
        &fw_via_vt6306_device
    };
    const uint16_t exp_vid[3] = { 0x104C, 0x104C, 0x1106 };
    const uint16_t exp_did[3] = { 0x8009, 0x8020, 0x3044 };

    for (int i = 0; i < 3; i++) {
        void *p = cards[i]->init(cards[i]);
        assert(p != NULL);
        uint16_t vid = (uint16_t) test_pci_read_fn(0, 0x00, 1, test_pci_priv) |
                       ((uint16_t) test_pci_read_fn(0, 0x01, 1, test_pci_priv) << 8);
        uint16_t did = (uint16_t) test_pci_read_fn(0, 0x02, 1, test_pci_priv) |
                       ((uint16_t) test_pci_read_fn(0, 0x03, 1, test_pci_priv) << 8);
        assert(vid == exp_vid[i]);
        assert(did == exp_did[i]);
        /* Class code 0C:00:10 (Serial Bus / IEEE 1394 / OHCI). */
        assert(test_pci_read_fn(0, 0x09, 1, test_pci_priv) == 0x10);
        assert(test_pci_read_fn(0, 0x0A, 1, test_pci_priv) == 0x00);
        assert(test_pci_read_fn(0, 0x0B, 1, test_pci_priv) == 0x0C);

        /* BAR0 sizing: 2 KB (0xFFFFF800). */
        test_pci_write_fn(0, 0x10, 1, 0xFF, test_pci_priv);
        test_pci_write_fn(0, 0x11, 1, 0xFF, test_pci_priv);
        test_pci_write_fn(0, 0x12, 1, 0xFF, test_pci_priv);
        test_pci_write_fn(0, 0x13, 1, 0xFF, test_pci_priv);
        assert(test_pci_read_fn(0, 0x10, 1, test_pci_priv) == 0x00);
        assert(test_pci_read_fn(0, 0x11, 1, test_pci_priv) == 0xF8);
        assert(test_pci_read_fn(0, 0x12, 1, test_pci_priv) == 0xFF);
        assert(test_pci_read_fn(0, 0x13, 1, test_pci_priv) == 0xFF);

        cards[i]->close(p);
    }

    assert(firewire_card_get_ndev() == 3);
    assert(firewire_card_get_from_internal_name("ti_tsb12lv26") == 1);
    assert(firewire_card_get_from_internal_name("via_vt6306") == 2);
    assert(firewire_msd_get_ndev() == 2);
    assert(firewire_msd_get_from_internal_name("firewire_sbp2") == 1);

    printf("PASS: test_pci_cards\n");
}

/* Regression test for AR bufferFill exact-fill recycling: when the current
   descriptor fills to resCount == 0 and the guest IRQ handler immediately
   recycles it (clearing branchAddress to 0 and appending it to the tail), the
   controller must already have advanced CommandPtr to the next descriptor. */
static fw_ohci_t *ar_recycle_hc   = NULL;
static int        ar_recycle_hits = 0;

static void
ar_recycle_irq_cb(UNUSED(void *priv), int level)
{
    if (!level || ar_recycle_hc == NULL)
        return;

    /* Descriptor 0 (0x1000) just filled to resCount == 0: simulate ohci1394.sys
       moving D0 to the tail behind D1 (0x1010) and clearing D0.branchAddress. */
    if ((get_u32(0x1000u + 0x0Cu) & 0xFFFFu) == 0u) {
        ar_recycle_hits++;
        put_u32(0x1000u + 0x08u, 0u);
        put_u32(0x1000u + 0x0Cu, 28u);
        put_u32(0x1010u + 0x08u, 0x1000u | 1u);
    }
    fw_ohci_writel(FW_REG_INT_EVENT_CLEAR, FW_INT_RQ_PKT | FW_INT_ARRQ, ar_recycle_hc);
}

static void
test_ar_exact_fill_recycle(void)
{
    memset(test_ram, 0, sizeof(test_ram));
    fw_ohci_t *hc = fw_ohci_create(0x00010010u, 0x00080028u, 0x08002802u, 0x00122605u, 3);
    CHECK(hc != NULL);

    ar_recycle_hc   = hc;
    ar_recycle_hits = 0;
    fw_ohci_set_bus_master(hc, 1);
    fw_ohci_set_irq_handler(hc, ar_recycle_irq_cb, NULL);
    fw_ohci_writel(FW_REG_HC_CONTROL_SET, FW_HC_LPS | FW_HC_LINK_ENABLE, hc);
    fw_ohci_process_bus_reset(hc);
    fw_ohci_writel(FW_REG_INT_EVENT_CLEAR, FW_INT_BUS_RESET, hc);
    fw_ohci_writel(FW_REG_ASYNC_REQ_FILT_HI_S, (1u << 31), hc);
    fw_ohci_writel(FW_REG_PHYS_REQ_FILT_HI_S, (1u << 31), hc);
    fw_ohci_writel(FW_REG_PHYS_UPPER_BOUND, 0x00000010u, hc);

    /* Two 28-byte AR descriptors: D0 (0x1000 -> buf 0x2000) -> D1 (0x1010 -> buf 0x2100). */
    put_u32(0x1000u + 0x00u, (2u << 28) | (1u << 27) | (3u << 18) | 28u);
    put_u32(0x1000u + 0x04u, 0x2000u);
    put_u32(0x1000u + 0x08u, 0x1010u | 1u);
    put_u32(0x1000u + 0x0Cu, 28u);

    put_u32(0x1010u + 0x00u, (2u << 28) | (1u << 27) | (3u << 18) | 28u);
    put_u32(0x1010u + 0x04u, 0x2100u);
    put_u32(0x1010u + 0x08u, 0u);
    put_u32(0x1010u + 0x0Cu, 28u);

    fw_ohci_writel(FW_REG_AR_REQ_BASE + FW_CTX_COMMAND_PTR, 0x1000u | 1u, hc);
    fw_ohci_writel(FW_REG_AR_REQ_BASE + FW_CTX_CTRL_SET, FW_CTX_RUN, hc);
    fw_ohci_writel(FW_REG_INT_MASK_SET, FW_INT_RQ_PKT | FW_INT_ARRQ | FW_INT_MASTER_ENABLE, hc);

    /* An 8-byte block write produces a 24-byte AR packet + 4-byte trailer = 28 bytes exact. */
    uint8_t status1[8] = { 0x01, 0x00, 0x00, 0x00, 0x11, 0x22, 0x33, 0x44 };
    uint8_t status2[8] = { 0x01, 0x00, 0x00, 0x00, 0x55, 0x66, 0x77, 0x88 };
    CHECK(fw_host_write(hc, 0xFFC0u, 0x000300000020ULL, status1, 8) == FW_RCODE_COMPLETE);
    CHECK(ar_recycle_hits == 1);
    CHECK((fw_ohci_readl(FW_REG_AR_REQ_BASE + FW_CTX_COMMAND_PTR, hc) & ~0xFu) == 0x1010u);

    /* Second packet must land in D1 (0x2100) rather than failing with FW_RCODE_CONFLICT. */
    CHECK(fw_host_write(hc, 0xFFC0u, 0x000300000020ULL, status2, 8) == FW_RCODE_COMPLETE);
    CHECK(memcmp(test_ram + 0x2010u, status1, 8) == 0);
    CHECK(memcmp(test_ram + 0x2110u, status2, 8) == 0);

    ar_recycle_hc = NULL;
    fw_ohci_destroy(hc);
    printf("PASS: test_ar_exact_fill_recycle\n");
}

int
main(void)
{
    test_ohci_registers_and_irqs();
    test_autonomous_csrs();
    test_phy_and_self_id_bus_reset();
    test_at_ar_loopback_and_phys_dma();
    test_ar_exact_fill_recycle();
    test_sbp2_end_to_end();
    test_multi_controller_isolation();
    test_pci_cards();
    printf("All FireWire tests passed!\n");
    return 0;
}
