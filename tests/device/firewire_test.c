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
#include <86box/plat.h>
#include <86box/plat_unused.h>
#ifdef _WIN32
#    define WIN32_LEAN_AND_MEAN
#    include <windows.h>
#endif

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

static const char *test_cfg_path      = "";
static int         test_cfg_mode      = 1;
static int         test_cfg_channel   = 0;
static int         test_cfg_reconnect = 1;
static uint32_t    test_ticks         = 1000;

const char *
device_get_config_string(const char *s)
{
    if (!strcmp(s, "path"))
        return test_cfg_path;
    return "";
}

int
device_get_config_int(const char *s)
{
    if (!strcmp(s, "mode"))
        return test_cfg_mode;
    if (!strcmp(s, "channel"))
        return test_cfg_channel;
    if (!strcmp(s, "reconnect"))
        return test_cfg_reconnect;
    return 0;
}

uint32_t
plat_get_ticks(void)
{
    return test_ticks;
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

/* --- KD1394 protocol & Win32 named pipe tests --- */

typedef struct kd_ring_t {
    uint8_t  data[16384];
    uint32_t head;
    uint32_t tail;
} kd_ring_t;

static void
kd_ring_reset(kd_ring_t *r)
{
    r->head = 0;
    r->tail = 0;
}

static uint32_t
kd_ring_avail(const kd_ring_t *r)
{
    return r->head - r->tail;
}

static size_t
kd_ring_push(kd_ring_t *r, const uint8_t *buf, size_t len)
{
    for (size_t i = 0; i < len; i++)
        r->data[r->head++ % sizeof(r->data)] = buf[i];
    return len;
}

static size_t
kd_ring_pop(kd_ring_t *r, uint8_t *buf, size_t len)
{
    size_t avail = kd_ring_avail(r);
    if (len > avail)
        len = avail;
    for (size_t i = 0; i < len; i++)
        buf[i] = r->data[r->tail++ % sizeof(r->data)];
    return len;
}

typedef struct kd_mock_transport_t {
    int       connected;
    kd_ring_t to_dev;   /* WinDbg -> firewire_kd */
    kd_ring_t from_dev; /* firewire_kd -> WinDbg */
} kd_mock_transport_t;

static int
mock_poll_connect(void *ctx)
{
    return ((kd_mock_transport_t *) ctx)->connected;
}

static size_t
mock_read(void *ctx, uint8_t *buf, size_t len)
{
    kd_mock_transport_t *m = (kd_mock_transport_t *) ctx;
    if (!m->connected)
        return 0;
    return kd_ring_pop(&m->to_dev, buf, len);
}

static size_t
mock_write(void *ctx, const uint8_t *buf, size_t len)
{
    kd_mock_transport_t *m = (kd_mock_transport_t *) ctx;
    if (!m->connected)
        return 0;
    return kd_ring_push(&m->from_dev, buf, len);
}

static void
mock_disconnect(void *ctx)
{
    ((kd_mock_transport_t *) ctx)->connected = 0;
}

static const fw_kd_transport_ops_t mock_kd_ops = {
    .poll_connect = mock_poll_connect,
    .read         = mock_read,
    .write        = mock_write,
    .disconnect   = mock_disconnect,
    .close        = NULL
};

static uint32_t
test_kd_checksum(const uint8_t *data, uint32_t len)
{
    uint32_t s = 0;
    for (uint32_t i = 0; i < len; i++)
        s += data[i];
    return s;
}

static void
kd_write_hdr(uint8_t *dst, uint32_t leader, uint16_t type, uint16_t count, uint32_t id, uint32_t csum)
{
    memcpy(dst + 0, &leader, 4);
    memcpy(dst + 4, &type, 2);
    memcpy(dst + 6, &count, 2);
    memcpy(dst + 8, &id, 4);
    memcpy(dst + 12, &csum, 4);
}

static void
kd_push_ctrl(kd_mock_transport_t *m, uint16_t type, uint32_t id)
{
    uint8_t raw[16];
    kd_write_hdr(raw, 0x69696969u, type, 0, id, 0);
    kd_ring_push(&m->to_dev, raw, 16);
}

static void
kd_push_data(kd_mock_transport_t *m, uint16_t type, uint32_t id, const uint8_t *payload, uint16_t len, uint32_t csum_xor)
{
    uint8_t raw[16];
    kd_write_hdr(raw, 0x30303030u, type, len, id, test_kd_checksum(payload, len) ^ csum_xor);
    kd_ring_push(&m->to_dev, raw, 16);
    if (len > 0) {
        kd_ring_push(&m->to_dev, payload, len);
        uint8_t tr = 0xAAu;
        kd_ring_push(&m->to_dev, &tr, 1);
    }
}

static void
kd_setup_guest_rom_and_cfg(uint32_t rom_addr, uint32_t crom_entry, uint32_t cfg_addr,
                           uint32_t channel, uint32_t send_addr, uint32_t recv_addr)
{
    put_be32(rom_addr + 0x04u, 0x31333934u); /* "1394" */
    put_be32(rom_addr + 0x14u, (5u << 16));  /* root dir len = 5 */
    put_be32(rom_addr + 0x28u, crom_entry);  /* quadlet 10 */

    put_u32(cfg_addr + 0x00u, 0xBABABABAu);  /* Tag */
    put_u32(cfg_addr + 0x04u, 0x00000001u);  /* Major=1, Minor=0 */
    put_u32(cfg_addr + 0x08u, channel);      /* Id */
    put_u32(cfg_addr + 0x0Cu, 1u);           /* BusPresent */
    put_u32(cfg_addr + 0x10u, send_addr);    /* SendPacketAddressLowPart */
    put_u32(cfg_addr + 0x14u, 0u);           /* SendPacketAddressHighPart */
    put_u32(cfg_addr + 0x18u, recv_addr);    /* ReceivePacketAddressLowPart */
    put_u32(cfg_addr + 0x1Cu, 0u);           /* ReceivePacketAddressHighPart */
}

static void
kd_guest_post_send(uint32_t send_addr, uint32_t leader, uint16_t type, uint32_t id,
                   const uint8_t *payload, uint16_t len)
{
    uint8_t hdr[16];
    kd_write_hdr(hdr, leader, type, len, id, (leader == 0x30303030u) ? test_kd_checksum(payload, len) : 0u);
    memcpy(test_ram + send_addr + 0x04u, hdr, 16);
    put_u32(send_addr + 0x14u, len);
    if (len > 0)
        memcpy(test_ram + send_addr + 0x18u, payload, len);
    put_u32(send_addr + 0x00u, 0x00000103u); /* STATUS_PENDING */
}

static void
test_kd1394_discovery_and_protocol(void)
{
    const uint32_t rom_addr  = 0x002000u;
    const uint32_t cfg_xp    = 0x004000u;
    const uint32_t send_addr = 0x006000u;
    const uint32_t recv_addr = 0x008000u;
    const uint32_t cfg_pfn   = 0x010000u; /* PFN 0x10 -> 0x10000 */

    CHECK(firewire_kd_get_ndev() == 2);
    CHECK(firewire_kd_get_from_internal_name("firewire_kd") == 1);

    memset(test_ram, 0, sizeof(test_ram));
    test_ticks         = 1000;
    test_cfg_path      = "";
    test_cfg_mode      = 1;
    test_cfg_channel   = 0;
    test_cfg_reconnect = 1;

    fw_ohci_t *hc = fw_ohci_create(0x00010010u, 0x00080028u, 0x08002802u, 0x00122609u, 3);
    CHECK(hc != NULL);
    fw_ohci_set_bus_master(hc, 1);
    fw_ohci_writel(FW_REG_HC_CONTROL_SET, FW_HC_LPS | FW_HC_LINK_ENABLE, hc);
    fw_ohci_writel(FW_REG_ASYNC_REQ_FILT_HI_S, (1u << 31), hc);
    fw_ohci_writel(FW_REG_PHYS_REQ_FILT_HI_S, (1u << 31), hc);
    fw_ohci_writel(FW_REG_PHYS_UPPER_BOUND, 0x00000020u, hc);

    /* XP/2003 raw 24-bit Config ROM pointer at quadlet 10. */
    kd_setup_guest_rom_and_cfg(rom_addr, 0x1E000000u | cfg_xp, cfg_xp, 7, send_addr, recv_addr);
    fw_ohci_writel(FW_REG_CONFIG_ROM_MAP, rom_addr, hc);

    fw_kd_t *kd = (fw_kd_t *) firewire_kd_device.init(&firewire_kd_device);
    CHECK(kd != NULL);

    kd_mock_transport_t mock;
    memset(&mock, 0, sizeof(mock));
    mock.connected = 1;
    fw_kd_set_transport(kd, &mock_kd_ops, &mock);

    fw_ohci_process_bus_reset(hc);
    fw_ohci_writel(FW_REG_INT_EVENT_CLEAR, FW_INT_BUS_RESET, hc);

    /* Verify remote KD node Config ROM is readable from host via AT/AR loopback. */
    uint8_t rom_quad[4];
    put_u32(0x1000u, (1u << 28) | (2u << 24) | (3u << 18) | 12u);
    put_u32(0x1004u, 0u);
    put_u32(0x1008u, 0u);
    put_u32(0x100Cu, 0u);
    put_u32(0x1010u, (0x01u << 10) | (FW_TCODE_READQ << 4));
    put_u32(0x1014u, (0xFFC0u << 16) | 0xFFFFu);
    put_u32(0x1018u, 0xF0000404u);
    put_u32(0x101Cu, 0u);
    put_u32(0x1200u, (2u << 28) | (1u << 27) | (3u << 18) | 256u);
    put_u32(0x1204u, 0x1400u);
    put_u32(0x1208u, 0u);
    put_u32(0x120Cu, 256u);
    fw_ohci_writel(FW_REG_AR_RESP_BASE + FW_CTX_COMMAND_PTR, 0x1200u | 1u, hc);
    fw_ohci_writel(FW_REG_AR_RESP_BASE + FW_CTX_CTRL_SET, FW_CTX_RUN, hc);
    fw_ohci_writel(FW_REG_AT_REQ_BASE + FW_CTX_COMMAND_PTR, 0x1000u | 2u, hc);
    fw_ohci_writel(FW_REG_AT_REQ_BASE + FW_CTX_CTRL_SET, FW_CTX_RUN, hc);
    memcpy(rom_quad, test_ram + 0x140Cu, 4);
    CHECK(get_be32(0x140Cu) == 0x31333934u);
    (void) rom_quad;

    /* 1. Guest -> WinDbg data packet + resend + timeout + ACK toggle. */
    const uint8_t tx1[] = "HelloKD!";
    const uint8_t tx2[] = "Second!";
    /* Guest uses a monotonic counter (e.g. 2048 == 0x800); must not trigger SYNC_PACKET_ID. */
    kd_guest_post_send(send_addr, 0x30303030u, 3, 0x00000800u, tx1, 8);
    fw_kd_poll_now(kd);
    CHECK(get_u32(send_addr + 0x00u) == 0x00000000u); /* STATUS_SUCCESS */
    CHECK(kd_ring_avail(&mock.from_dev) == 16 + 8 + 1);

    uint8_t out[128];
    kd_ring_pop(&mock.from_dev, out, 25);
    uint32_t out_leader = 0, out_id = 0;
    memcpy(&out_leader, out + 0, 4);
    memcpy(&out_id, out + 8, 4);
    CHECK(out_leader == 0x30303030u);
    CHECK(out_id == 0x80800000u);
    CHECK(memcmp(out + 16, tx1, 8) == 0);
    CHECK(out[24] == 0xAAu);

    /* Second guest packet must wait while waiting_for_ack == 1. */
    kd_guest_post_send(send_addr, 0x30303030u, 3, 0x88888000u, tx2, 7);
    fw_kd_poll_now(kd);
    CHECK(get_u32(send_addr + 0x00u) == 0x00000103u);
    CHECK(kd_ring_avail(&mock.from_dev) == 0);

    /* WinDbg sends RESEND -> retransmits tx1. */
    kd_push_ctrl(&mock, 5, 0);
    fw_kd_poll_now(kd);
    CHECK(kd_ring_avail(&mock.from_dev) == 25);
    kd_ring_pop(&mock.from_dev, out, 25);
    CHECK(memcmp(out + 16, tx1, 8) == 0);

    /* Timeout -> retransmits tx1. */
    test_ticks += 600;
    fw_kd_poll_now(kd);
    CHECK(kd_ring_avail(&mock.from_dev) == 25);
    kd_ring_pop(&mock.from_dev, out, 25);
    CHECK(memcmp(out + 16, tx1, 8) == 0);

    /* ACK clears waiting_for_ack and toggles next_tx_id to 0x80800001 for tx2. */
    kd_push_ctrl(&mock, 4, 0x80800000u);
    fw_kd_poll_now(kd);
    CHECK(get_u32(send_addr + 0x00u) == 0x00000000u);
    CHECK(kd_ring_avail(&mock.from_dev) == 16 + 7 + 1);
    kd_ring_pop(&mock.from_dev, out, 24);
    memcpy(&out_id, out + 8, 4);
    CHECK(out_id == 0x80800001u);
    CHECK(memcmp(out + 16, tx2, 7) == 0);
    kd_push_ctrl(&mock, 4, 0x80800001u);
    fw_kd_poll_now(kd);

    /* 2. Guest -> WinDbg RESET control packet (no 0xAA, no waiting_for_ack). */
    kd_guest_post_send(send_addr, 0x69696969u, 6, 0, NULL, 0);
    fw_kd_poll_now(kd);
    CHECK(get_u32(send_addr + 0x00u) == 0x00000000u);
    CHECK(kd_ring_avail(&mock.from_dev) == 16);
    kd_ring_pop(&mock.from_dev, out, 16);
    uint16_t out_type = 0;
    memcpy(&out_leader, out + 0, 4);
    memcpy(&out_type, out + 4, 2);
    CHECK(out_leader == 0x69696969u && out_type == 6);

    /* 3. WinDbg -> Guest: garbage + bad checksum (RESEND) + valid packet (ACK + deliver) + dup + backpressure. */
    const uint8_t rx1[] = "FromWinDbg";
    const uint8_t rx2[] = "QueuedNext";
    const uint8_t noise[] = { 0xFF, 0x00, 0x30, 0x30, 0x11 };
    kd_ring_push(&mock.to_dev, noise, sizeof(noise));
    kd_push_data(&mock, 2, 0x80800000u, rx1, 10, 0x1234u); /* bad checksum */
    fw_kd_poll_now(kd);
    CHECK(kd_ring_avail(&mock.from_dev) == 16);
    kd_ring_pop(&mock.from_dev, out, 16);
    memcpy(&out_type, out + 4, 2);
    CHECK(out_type == 5); /* KD_PKT_RESEND */
    CHECK(get_u32(recv_addr + 0x00u) == 0x00000000u);

    /* Valid packet delivered immediately when guest recv buffer is free. */
    kd_push_data(&mock, 2, 0x80800000u, rx1, 10, 0);
    fw_kd_poll_now(kd);
    CHECK(get_u32(recv_addr + 0x00u) == 0x00000103u);
    CHECK(get_u32(recv_addr + 0x04u) == 26u);
    CHECK(memcmp(test_ram + recv_addr + 0x18u, rx1, 10) == 0);
    CHECK(kd_ring_avail(&mock.from_dev) == 16); /* ACK for rx1 */
    kd_ring_pop(&mock.from_dev, out, 16);
    memcpy(&out_type, out + 4, 2);
    memcpy(&out_id, out + 8, 4);
    CHECK(out_type == 4 && out_id == 0x80800000u);

    /* Duplicate + next packet queued behind backpressure while guest recv is PENDING. */
    kd_push_data(&mock, 2, 0x80800000u, rx1, 10, 0); /* duplicate */
    kd_push_data(&mock, 2, 0x80800001u, rx2, 10, 0); /* queued until guest clears */
    fw_kd_poll_now(kd);
    /* Guest buffer still holds rx1 (not overwritten). */
    CHECK(get_u32(recv_addr + 0x00u) == 0x00000103u);
    CHECK(memcmp(test_ram + recv_addr + 0x18u, rx1, 10) == 0);
    /* Duplicate ACKed (0x80800000), rx2 buffered in rx_deliver_buf and ACKed (0x80800001). */
    CHECK(kd_ring_avail(&mock.from_dev) == 32);
    kd_ring_pop(&mock.from_dev, out, 16);
    memcpy(&out_type, out + 4, 2);
    memcpy(&out_id, out + 8, 4);
    CHECK(out_type == 4 && out_id == 0x80800000u);
    kd_ring_pop(&mock.from_dev, out, 16);
    memcpy(&out_type, out + 4, 2);
    memcpy(&out_id, out + 8, 4);
    CHECK(out_type == 4 && out_id == 0x80800001u);

    /* Guest clears recv -> buffered rx2 delivered immediately. */
    put_u32(recv_addr + 0x00u, 0u);
    fw_kd_poll_now(kd);
    CHECK(get_u32(recv_addr + 0x00u) == 0x00000103u);
    CHECK(get_u32(recv_addr + 0x04u) == 26u);
    CHECK(memcmp(test_ram + recv_addr + 0x18u, rx2, 10) == 0);
    CHECK(kd_ring_avail(&mock.from_dev) == 0);

    /* 4. WinDbg -> Guest BREAKIN (0x62). */
    put_u32(recv_addr + 0x00u, 0u);
    uint8_t brk = 0x62u;
    kd_ring_push(&mock.to_dev, &brk, 1);
    fw_kd_poll_now(kd);
    CHECK(get_u32(recv_addr + 0x00u) == 0x00000103u);
    CHECK(get_u32(recv_addr + 0x04u) == 1u);
    CHECK(test_ram[recv_addr + 0x08u] == 0x62u);

    /* 5. WinDbg -> Guest RESET reflects RESET (6) to pipe and delivers synthetic RESEND (5) to guest. */
    put_u32(recv_addr + 0x00u, 0u);
    kd_push_ctrl(&mock, 6, 0);
    fw_kd_poll_now(kd);
    CHECK(kd_ring_avail(&mock.from_dev) == 16);
    kd_ring_pop(&mock.from_dev, out, 16);
    memcpy(&out_type, out + 4, 2);
    CHECK(out_type == 6);
    CHECK(get_u32(recv_addr + 0x00u) == 0x00000103u);
    CHECK(get_u32(recv_addr + 0x04u) == 16u);
    CHECK(get_u32(recv_addr + 0x08u) == 0x69696969u);
    CHECK((get_u32(recv_addr + 0x0Cu) & 0xFFFFu) == 5u);

    /* Unconsumed synthetic RESEND must be overwritten by a subsequent 0x62 break-in. */
    kd_ring_push(&mock.to_dev, &brk, 1);
    fw_kd_poll_now(kd);
    CHECK(get_u32(recv_addr + 0x00u) == 0x00000103u);
    CHECK(get_u32(recv_addr + 0x04u) == 1u);
    CHECK(test_ram[recv_addr + 0x08u] == 0x62u);

    /* 6. Disconnect mid-waiting_for_ack and reconnect cleanly. */
    put_u32(recv_addr + 0x00u, 0u);
    kd_guest_post_send(send_addr, 0x30303030u, 3, 0, tx1, 8);
    fw_kd_poll_now(kd);
    kd_ring_reset(&mock.from_dev);
    mock.connected = 0;
    fw_kd_poll_now(kd);
    mock.connected = 1;
    fw_kd_poll_now(kd);
    kd_guest_post_send(send_addr, 0x30303030u, 3, 0, tx2, 7);
    fw_kd_poll_now(kd);
    CHECK(kd_ring_avail(&mock.from_dev) == 24);
    kd_ring_pop(&mock.from_dev, out, 24);
    memcpy(&out_id, out + 8, 4);
    CHECK(out_id == 0x80800000u); /* reset back to initial ID */

    firewire_kd_device.close(kd);

    /* 7. Vista/7 PFN-shifted Config ROM entry + channel filter check. */
    memset(test_ram, 0, sizeof(test_ram));
    kd_setup_guest_rom_and_cfg(rom_addr, 0x1E000010u, cfg_pfn, 12, send_addr, recv_addr);
    fw_ohci_writel(FW_REG_CONFIG_ROM_MAP, rom_addr, hc);

    /* Mismatched channel (5 != 12) must not attach. */
    test_cfg_channel = 5;
    kd = (fw_kd_t *) firewire_kd_device.init(&firewire_kd_device);
    kd_ring_reset(&mock.to_dev);
    kd_ring_reset(&mock.from_dev);
    mock.connected = 1;
    fw_kd_set_transport(kd, &mock_kd_ops, &mock);
    fw_ohci_process_bus_reset(hc);
    kd_guest_post_send(send_addr, 0x30303030u, 3, 0, tx1, 8);
    fw_kd_poll_now(kd);
    CHECK(get_u32(send_addr + 0x00u) == 0x00000103u); /* still pending */
    firewire_kd_device.close(kd);

    /* Matching channel (12 == 12) attaches via PFN shift and forwards packet. */
    test_cfg_channel = 12;
    kd = (fw_kd_t *) firewire_kd_device.init(&firewire_kd_device);
    fw_kd_set_transport(kd, &mock_kd_ops, &mock);
    fw_ohci_process_bus_reset(hc);
    fw_kd_poll_now(kd);
    CHECK(get_u32(send_addr + 0x00u) == 0x00000000u);
    CHECK(kd_ring_avail(&mock.from_dev) == 25);
    firewire_kd_device.close(kd);

    fw_ohci_destroy(hc);
    printf("PASS: test_kd1394_discovery_and_protocol\n");
}

#ifdef _WIN32
static void
test_kd1394_win32_named_pipe(void)
{
    char pipe_short[64];
    char pipe_full[96];
    snprintf(pipe_short, sizeof(pipe_short), "86BoxKD1394Test_%lu", (unsigned long) GetCurrentProcessId());
    snprintf(pipe_full, sizeof(pipe_full), "\\\\.\\pipe\\%s", pipe_short);

    const uint32_t rom_addr  = 0x002000u;
    const uint32_t cfg_addr  = 0x004000u;
    const uint32_t send_addr = 0x006000u;
    const uint32_t recv_addr = 0x008000u;

    memset(test_ram, 0, sizeof(test_ram));
    test_ticks         = 1000;
    test_cfg_path      = pipe_short;
    test_cfg_mode      = 1; /* Server */
    test_cfg_channel   = 0;
    test_cfg_reconnect = 1;

    fw_ohci_t *hc = fw_ohci_create(0x00010010u, 0x00080028u, 0x08002802u, 0x0012260Au, 3);
    CHECK(hc != NULL);
    fw_ohci_set_bus_master(hc, 1);
    fw_ohci_writel(FW_REG_HC_CONTROL_SET, FW_HC_LPS | FW_HC_LINK_ENABLE, hc);
    fw_ohci_writel(FW_REG_ASYNC_REQ_FILT_HI_S, (1u << 31), hc);
    fw_ohci_writel(FW_REG_PHYS_REQ_FILT_HI_S, (1u << 31), hc);
    fw_ohci_writel(FW_REG_PHYS_UPPER_BOUND, 0x00000020u, hc);

    kd_setup_guest_rom_and_cfg(rom_addr, 0x1E000000u | cfg_addr, cfg_addr, 1, send_addr, recv_addr);
    fw_ohci_writel(FW_REG_CONFIG_ROM_MAP, rom_addr, hc);

    fw_kd_t *kd = (fw_kd_t *) firewire_kd_device.init(&firewire_kd_device);
    CHECK(kd != NULL);
    fw_ohci_process_bus_reset(hc);
    fw_kd_poll_now(kd); /* creates server pipe */

    /* First client connection: exchange packet + ACK over real Win32 named pipe. */
    HANDLE cli = CreateFileA(pipe_full, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(cli != INVALID_HANDLE_VALUE);
    const uint8_t msg1[] = "Pipe1!";
    kd_guest_post_send(send_addr, 0x30303030u, 3, 0, msg1, 6);
    fw_kd_poll_now(kd);

    uint8_t buf[64];
    DWORD   got = 0, wr = 0;
    CHECK(ReadFile(cli, buf, 23, &got, NULL) && got == 23);
    CHECK(memcmp(buf + 16, msg1, 6) == 0 && buf[22] == 0xAAu);

    uint8_t ack[16];
    kd_write_hdr(ack, 0x69696969u, 4, 0, 0x80800000u, 0);
    CHECK(WriteFile(cli, ack, 16, &wr, NULL) && wr == 16);
    fw_kd_poll_now(kd);

    /* Disconnect first client and reconnect a second client. */
    CloseHandle(cli);
    fw_kd_poll_now(kd);

    cli = CreateFileA(pipe_full, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(cli != INVALID_HANDLE_VALUE);
    const uint8_t msg2[] = "Pipe2!";
    kd_guest_post_send(send_addr, 0x30303030u, 3, 0, msg2, 6);
    fw_kd_poll_now(kd);
    CHECK(ReadFile(cli, buf, 23, &got, NULL) && got == 23);
    CHECK(memcmp(buf + 16, msg2, 6) == 0 && buf[22] == 0xAAu);
    CloseHandle(cli);

    firewire_kd_device.close(kd);
    fw_ohci_destroy(hc);
    printf("PASS: test_kd1394_win32_named_pipe\n");
}
#endif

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
    test_kd1394_discovery_and_protocol();
#ifdef _WIN32
    test_kd1394_win32_named_pipe();
#endif
    printf("All FireWire tests passed!\n");
    return 0;
}
