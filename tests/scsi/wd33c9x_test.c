/*
 * Independent WD33C93 register, FIFO, command-timing and bus-protocol tests.
 * The controller implementation is compiled into this translation unit so
 * the tests can also inspect the documented internal FIFO/counter invariants.
 * The SCSI bus and target device are the real shared 86Box implementation.
 */
/* These are the test binary's logging symbols, not optimized-out callers. */
#define PCLOG_IMPLEMENTATION
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <86box/hdc_ide.h>
#include "../../src/scsi/scsi_wd33c9x.c"

void pclog_ex(const char *fmt, va_list ap) { (void) fmt; (void) ap; }

static unsigned checks, failures;
#define CHECK(expr) do { checks++; if (!(expr)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); failures++; } } while (0)

static wd33c9x_t wd;
static scsi_common_t target_sc;
static scsi_device_t *target_dev;
static ide_tf_t target_tf;
static uint8_t disk_mem[1024];
static uint8_t last_cdb[16];
static unsigned command_calls, stop_calls, command_bytes;
static int irq_level, irq_rises;
static int dma_ready;
static uint8_t dma_to_host[1024], dma_from_host[1024];
static unsigned dma_written, dma_read_pos, dma_limit;

/* Record the requested delay and let the test expire the timer explicitly. */
void timer_add(pc_timer_t *timer, void (*callback)(void *), void *priv, int start_timer) {
    timer->callback = callback;
    timer->priv     = priv;
    timer->flags    = start_timer ? TIMER_ENABLED : 0;
}

void timer_on_auto(pc_timer_t *timer, double period) {
    timer->period = period;
    timer->flags |= TIMER_ENABLED;
}

void timer_stop(pc_timer_t *timer) {
    timer->flags &= ~TIMER_ENABLED;
}

static void test_irq(void *priv, int state) {
    (void) priv;
    if (state && !irq_level) irq_rises++;
    irq_level = state;
}
static int test_dma_enabled(void *priv) { (void) priv; return dma_ready; }
static int test_dma_write(void *priv, uint8_t val) {
    (void) priv;
    if (!dma_ready || dma_written >= sizeof(dma_to_host)) return -1;
    dma_to_host[dma_written++] = val;
    return 0;
}
static int test_dma_read(void *priv, uint8_t *val) {
    (void) priv;
    if (!dma_ready || dma_read_pos >= dma_limit || dma_read_pos >= sizeof(dma_from_host)) return -1;
    *val = dma_from_host[dma_read_pos++];
    return 0;
}
double scsi_bus_get_speed(uint8_t bus) { (void) bus; return 10000000.0; }
static void test_bus_timer(void *priv, double period) { (void) priv; (void) period; }

static void fake_command(scsi_common_t *sc, const uint8_t *cdb) {
    uint16_t blocks = (uint16_t) ((cdb[7] << 8) | cdb[8]);
    command_calls++;
    memcpy(last_cdb, cdb, sizeof(last_cdb));
    command_bytes = blocks * 512u;
    sc->temp_buffer = disk_mem;
    target_dev->buffer_length = command_bytes;
    memset(disk_mem, 0, sizeof(disk_mem));
    if (cdb[0] == 0x28) {
        for (unsigned i = 0; i < command_bytes; i++) disk_mem[i] = (uint8_t) (i * 73u + 19u);
        target_dev->phase = SCSI_PHASE_DATA_IN;
    } else if (cdb[0] == 0x2a) {
        target_dev->phase = SCSI_PHASE_DATA_OUT;
    } else {
        target_dev->buffer_length = 0;
        target_dev->phase = SCSI_PHASE_STATUS;
    }
}
static void fake_stop(scsi_common_t *sc) { (void) sc; stop_calls++; }

static void fixture_reset_variant(uint32_t clock, wd33c9x_variant_t variant) {
    scsi_device_init();
    memset(&target_sc, 0, sizeof(target_sc));
    memset(&target_tf, 0, sizeof(target_tf));
    memset(disk_mem, 0, sizeof(disk_mem));
    memset(last_cdb, 0, sizeof(last_cdb));
    memset(dma_to_host, 0, sizeof(dma_to_host));
    command_calls = stop_calls = command_bytes = 0;
    irq_level = irq_rises = 0;
    dma_ready = 1;
    dma_written = dma_read_pos = dma_limit = 0;
    target_sc.tf = &target_tf;
    target_sc.temp_buffer = disk_mem;
    target_sc.id = 3;
    target_dev = &scsi_devices[0][3];
    target_dev->type = SCSI_FIXED_DISK;
    target_dev->sc = &target_sc;
    target_dev->lun_mask = 1;
    target_dev->command = fake_command;
    target_dev->command_stop = fake_stop;
    memset(&wd, 0, sizeof(wd));
    wd33c9x_init_variant(&wd, variant, clock);
    wd.iface = WD33C9X_IFACE_DIRECT;
    wd.priv = &wd;
    wd.irq_ena = test_irq;
    wd.dma_enabled = test_dma_enabled;
    wd.dma_write = test_dma_write;
    wd.dma_read = test_dma_read;
    wd.scsibus.bus_device = 0;
    wd.scsibus.timer = test_bus_timer;
    wd.scsibus.speed = 1.0;
    wd.scsibus.divider = 1.0;
    wd.scsibus.multi = 1.0;
    wd33c9x_reset(&wd);
    CHECK(irq_level == 1);
    CHECK(wd33c9x_reg_read(&wd, WD33C9X_SCSI_STATUS) == WD33C9X_CSR_RESET);
    CHECK(irq_level == 0);
    CHECK((wd.regs[WD33C9X_AUX_STATUS] & WD33C9X_ASR_INT) == 0);
}

static void fixture_reset(uint32_t clock) {
    fixture_reset_variant(clock, WD33C9X_VARIANT_B);
}

static uint8_t rd(uint8_t reg) { return wd33c9x_reg_read(&wd, reg); }
static void wr(uint8_t reg, uint8_t val) { wd33c9x_reg_write(&wd, reg, val); }

static void program_cdb(uint8_t opcode, uint16_t blocks) {
    for (unsigned i = 0; i < 16; i++) wr(WD33C9X_CDB1 + i, 0);
    wr(WD33C9X_CDB1, opcode);
    wr(WD33C9X_CDB1 + 7, (uint8_t) (blocks >> 8));
    wr(WD33C9X_CDB1 + 8, (uint8_t) blocks);
    uint32_t count = blocks * 512u;
    wr(WD33C9X_TRANSFER_COUNT_MSB, (uint8_t) (count >> 16));
    wr(WD33C9X_TRANSFER_COUNT_MID, (uint8_t) (count >> 8));
    wr(WD33C9X_TRANSFER_COUNT_LSB, (uint8_t) count);
}
static void start_sat(uint8_t control, uint8_t dest) {
    wr(WD33C9X_DEST_ID, dest);
    wr(WD33C9X_TARGET_LUN, 0);
    wr(WD33C9X_CONTROL, control);
    wr(WD33C9X_COMMAND, WD33C9X_CMD_SELECT_ATN_TRANSFER);
}
static void test_registers_reset(void) {
    fixture_reset(20000000);
    CHECK(wd.clock_hz == 20000000 && wd.revision == WD33C9X_MODEL_MICROCODE_REVISION);
    CHECK(wd33c9x_wire_fault(&wd, WD33C9X_FAULT_PROTOCOL) == 0);
    CHECK(wd.state == WD33C9X_STATE_IDLE);
    CHECK(wd.fs_divisor == 2); /* MR selects divide-by-two */
    wr(WD33C9X_QUEUE_TAG, 0x5a); CHECK(rd(WD33C9X_QUEUE_TAG) == 0x5a);
    CHECK(wd33c9x_tag_matches(&wd, 0x5a)); CHECK(!wd33c9x_tag_matches(&wd, 0x5b));
    wr(WD33C9X_OWN_ID, 0x2a); CHECK(rd(WD33C9X_OWN_ID) == 0x00); /* not latched yet */
    wr(WD33C9X_QUEUE_TAG, 0xa7); CHECK(wd.regs[WD33C9X_QUEUE_TAG] == 0xa7);
    wr(WD33C9X_AUX_STATUS, 0xff); CHECK((rd(WD33C9X_AUX_STATUS) & (WD33C9X_ASR_FFE | WD33C9X_ASR_DBR)) == 0);
    wr(WD33C9X_COMMAND, WD33C9X_CMD_RESET);
    CHECK(wd.own_id == 0x2a && wd.really_advanced && wd.fs_divisor == 2);
    CHECK(wd33c9x_reg_read(&wd, WD33C9X_CDB1) == WD33C9X_MODEL_MICROCODE_REVISION);
    CHECK(wd33c9x_reg_read(&wd, WD33C9X_SCSI_STATUS) == WD33C9X_CSR_RESET_EAF);
    CHECK(wd.regs[WD33C9X_QUEUE_TAG] == 0xa7 && wd.regs[WD33C9X_DEST_ID] == 0); /* 1Ah is not in reset 01h..16h */
    CHECK(wd.regs[WD33C9X_SOURCE_ID] == 0); /* Section 3.2.2: reset clears CDB and through Source ID */

    const uint8_t cfgs[] = { 0x02, 0x0a, 0x22, 0x2a, 0xe3, 0xcb };
    for (unsigned i = 0; i < sizeof(cfgs); i++) {
        fixture_reset(20000000);
        wr(WD33C9X_OWN_ID, cfgs[i]);
        wr(WD33C9X_COMMAND, WD33C9X_CMD_RESET);
        int raf = (cfgs[i] & WD33C9X_OWN_ID_RAF) != 0;
        int eaf = (cfgs[i] & WD33C9X_OWN_ID_EAF) != 0;
        CHECK(wd.really_advanced == raf);
        CHECK(wd.own_id == cfgs[i]);
        CHECK(wd33c9x_really_advanced(&wd) == raf);
        CHECK(wd33c9x_reg_read(&wd, WD33C9X_CDB1) == (raf ? WD33C9X_MODEL_MICROCODE_REVISION : 0));
        CHECK(wd33c9x_reg_read(&wd, WD33C9X_SCSI_STATUS) == ((raf || eaf) ? WD33C9X_CSR_RESET_EAF : WD33C9X_CSR_RESET));
        unsigned fs = (cfgs[i] & WD33C9X_OWN_ID_FS) >> 6;
        CHECK(wd.fs_divisor == (fs < 3 ? fs + 2 : 0));
    }
}

static void test_timing_ff(void) {
    fixture_reset(20000000);
    CHECK(wd33c9x_sync_active(&wd) == 0);
    CHECK(wd33c9x_transfer_period_cycles(&wd) == 8);
    /* Asynchronous transfers use the divisor, and FSS has no effect. */
    wr(WD33C9X_SYNC_TRANSFER, 0x20);
    CHECK(wd33c9x_transfer_cycle_ps(&wd) == 50000); /* MR/FS=00 divide by two: div2 / (2*20MHz) */
    CHECK(wd33c9x_transfer_rate_kbps(&wd) == 10000);
    wr(WD33C9X_SYNC_TRANSFER, 0xa0);
    CHECK(!wd33c9x_fast_sync_active(&wd));
    CHECK(wd33c9x_transfer_cycle_ps(&wd) == 50000);
    CHECK(wd33c9x_transfer_rate_kbps(&wd) == 10000);
    /* 16..20 MHz synchronous timing uses the doubled internal clock formula,
       independent of the asynchronous FS divider. In async mode FSS is ignored. */
    wr(WD33C9X_OWN_ID, 0x00); wr(WD33C9X_COMMAND, WD33C9X_CMD_RESET);
    (void) rd(WD33C9X_SCSI_STATUS);
    CHECK(wd.fs_divisor == 2 && wd33c9x_transfer_cycle_ps(&wd) == 50000);
    wr(WD33C9X_SYNC_TRANSFER, 0x20); CHECK(wd33c9x_transfer_cycle_ps(&wd) == 50000); /* async, div2 */
    const unsigned cycles[] = { 8, 8, 2, 3, 4, 5, 6, 7 };
    for (unsigned tp = 0; tp < 8; tp++) {
        wr(WD33C9X_SYNC_TRANSFER, (uint8_t) (0x03 | (tp << 4)));
        CHECK(wd33c9x_transfer_period_cycles(&wd) == cycles[tp]);
        CHECK(wd33c9x_transfer_cycle_ps(&wd) == 100000);
    }
    /* FS=10 => /4, input 20 MHz, transfer period 2. */
    wr(WD33C9X_OWN_ID, 0x80); wr(WD33C9X_COMMAND, WD33C9X_CMD_RESET);
    (void) rd(WD33C9X_SCSI_STATUS);
    CHECK(wd.fs_divisor == 4);
    wr(WD33C9X_SYNC_TRANSFER, 0x22); /* async? TP=2, offset=2 => sync */
    CHECK(wd33c9x_sync_active(&wd)); CHECK(!wd33c9x_fast_sync_active(&wd));
    CHECK(wd33c9x_transfer_cycle_ps(&wd) == 100000); /* 2/(20MHz*1) */
    CHECK(wd33c9x_transfer_byte_ps(&wd) == 200000);
    CHECK(wd33c9x_transfer_rate_kbps(&wd) == 5000);
    wr(WD33C9X_SYNC_TRANSFER, 0xa2); /* FSS, still offset 2 */
    CHECK(wd33c9x_sync_active(&wd)); CHECK(wd33c9x_fast_sync_active(&wd));
    CHECK(wd33c9x_transfer_cycle_ps(&wd) == 50000);
    CHECK(wd33c9x_transfer_byte_ps(&wd) == 100000);
    CHECK(wd33c9x_transfer_rate_kbps(&wd) == 10000);
    /* Offset zero stays async even with TP=2 and FSS set. */
    wr(WD33C9X_SYNC_TRANSFER, 0xa0);
    CHECK(!wd33c9x_sync_active(&wd)); CHECK(!wd33c9x_fast_sync_active(&wd));
    CHECK(wd33c9x_transfer_cycle_ps(&wd) == 100000);
    CHECK(wd33c9x_transfer_rate_kbps(&wd) == 5000); /* TP=2? async TP bits 2 cycles */
    wr(WD33C9X_SYNC_TRANSFER, 0x20); CHECK(wd33c9x_transfer_cycle_ps(&wd) == 100000);
    const uint8_t bad_offsets[] = { 0x2d, 0x2e, 0x2f };
    for (unsigned i = 0; i < sizeof(bad_offsets); i++) {
        wr(WD33C9X_SYNC_TRANSFER, bad_offsets[i]);
        CHECK(!wd33c9x_sync_active(&wd)); CHECK(!wd33c9x_fast_sync_active(&wd));
    }
    /* FSS requires input 16..20 MHz and the FS divide-by-four selection. */
    wr(WD33C9X_OWN_ID, 0xc0); wr(WD33C9X_COMMAND, WD33C9X_CMD_RESET); (void) rd(WD33C9X_SCSI_STATUS);
    wr(WD33C9X_SYNC_TRANSFER, 0xa2); CHECK(!wd33c9x_fast_sync_active(&wd));
    fixture_reset(16000000);
    wr(WD33C9X_OWN_ID, 0x80); wr(WD33C9X_COMMAND, WD33C9X_CMD_RESET); (void) rd(WD33C9X_SCSI_STATUS);
    wr(WD33C9X_SYNC_TRANSFER, 0x22); CHECK(wd33c9x_transfer_cycle_ps(&wd) == 125000);
    wr(WD33C9X_SYNC_TRANSFER, 0xa2); CHECK(wd33c9x_fast_sync_active(&wd)); CHECK(wd33c9x_transfer_cycle_ps(&wd) == 62500);
    CHECK(wd33c9x_transfer_rate_kbps(&wd) == 8000);
    fixture_reset(10000000);
    wr(WD33C9X_OWN_ID, 0x00); wr(WD33C9X_COMMAND, WD33C9X_CMD_RESET); (void) rd(WD33C9X_SCSI_STATUS);
    wr(WD33C9X_SYNC_TRANSFER, 0x22); CHECK(wd33c9x_transfer_cycle_ps(&wd) == 100000);
    wr(WD33C9X_SYNC_TRANSFER, 0xa2); CHECK(!wd33c9x_fast_sync_active(&wd)); CHECK(wd33c9x_transfer_cycle_ps(&wd) == 100000);
    fixture_reset(20000000);
    wr(WD33C9X_OWN_ID, 0x00); wr(WD33C9X_COMMAND, WD33C9X_CMD_RESET); (void) rd(WD33C9X_SCSI_STATUS);
    CHECK(wd.fs_divisor == 2); wr(WD33C9X_SYNC_TRANSFER, 0xa2);
    CHECK(wd33c9x_sync_active(&wd) && !wd33c9x_fast_sync_active(&wd));
    CHECK(wd33c9x_transfer_cycle_ps(&wd) == 100000); /* FSS ignored without /4 */
    CHECK(wd33c9x_transfer_rate_kbps(&wd) == 5000);
    fixture_reset(20000000);
    wr(WD33C9X_OWN_ID, 0xc0); wr(WD33C9X_COMMAND, WD33C9X_CMD_RESET); (void) rd(WD33C9X_SCSI_STATUS);
    wr(WD33C9X_SYNC_TRANSFER, 0x22); CHECK(wd33c9x_transfer_cycle_ps(&wd) == 0);
    wr(WD33C9X_SYNC_TRANSFER, 0x01); CHECK(wd.fs_divisor == 0 && wd33c9x_transfer_period_cycles(&wd) == 8);
}

static void test_dma_modes(void) {
    fixture_reset(20000000);
    const uint8_t modes[] = { 0x00, 0x20, 0x40, 0x60, 0x80, 0xa0, 0xc0, 0xe0 };
    for (unsigned i = 0; i < sizeof(modes); i++) {
        wr(WD33C9X_CONTROL, modes[i]);
        int expected = (modes[i] == 0x20 || modes[i] == 0x80);
        CHECK(wd33c9x_use_dma(&wd) == expected);
        CHECK(rd(WD33C9X_CONTROL) == modes[i]); /* the host can still read back reserved bits */
        CHECK(wd.tx_mode == (expected ? WD33C9X_TX_DMA_IN : WD33C9X_TX_PIO));
    }
    wr(WD33C9X_CONTROL, 0x28); CHECK(wd33c9x_use_dma(&wd) == 1);
    wr(WD33C9X_CONTROL, 0x80); dma_ready = 0; CHECK(wd33c9x_use_dma(&wd) == 0);
    dma_ready = 1; CHECK(wd33c9x_use_dma(&wd) == 1);
    /* Single-byte mode inhibits the count and moves one byte if command issued directly. */
    wr(WD33C9X_TRANSFER_COUNT_MSB, 0x01); wr(WD33C9X_TRANSFER_COUNT_MID, 0x23); wr(WD33C9X_TRANSFER_COUNT_LSB, 0x45);
    wd.regs[WD33C9X_COMMAND] = WD33C9X_CMD_SBT | WD33C9X_CMD_TRANSFER_INFO;
    wd33c9x_load_count(&wd); CHECK(wd.xfer_count == 1);
    CHECK(wd33c9x_use_dma(&wd) == 0);
    wr(WD33C9X_COMMAND, WD33C9X_CMD_SBT | 0x21);
    CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_INVALID_COMMAND);
    CHECK(wd.regs[WD33C9X_COMMAND] == (WD33C9X_CMD_SBT | 0x21));
}

static void test_set_idi(void) {
    fixture_reset(20000000);
    wr(WD33C9X_CONTROL, WD33C9X_CONTROL_DM_BURST | WD33C9X_CONTROL_IDI);
    wr(WD33C9X_COMMAND, WD33C9X_CMD_SET_IDI);
    CHECK(rd(WD33C9X_CONTROL) == (WD33C9X_CONTROL_DM_BURST | WD33C9X_CONTROL_IDI));
    CHECK(wd33c9x_use_dma(&wd)); /* arming the next interrupt does not change the transfer mode */
    CHECK(wd.regs[WD33C9X_AUX_STATUS] == 0 && irq_level == 0);
    /* SBT is ignored by this Level I command just like any other command opcode. */
    wr(WD33C9X_CONTROL, 0);
    wr(WD33C9X_COMMAND, WD33C9X_CMD_SBT | WD33C9X_CMD_SET_IDI);
    CHECK((rd(WD33C9X_CONTROL) & WD33C9X_CONTROL_IDI) != 0);
    CHECK(wd.regs[WD33C9X_AUX_STATUS] == 0 && irq_level == 0);
    /* Reset completion status remains untouched until read. */
    fixture_reset(20000000);
    wd33c9x_reset(&wd);
    CHECK(irq_level == 1);
    wr(WD33C9X_COMMAND, WD33C9X_CMD_SET_IDI);
    CHECK(irq_level == 1 && wd.regs[WD33C9X_SCSI_STATUS] == WD33C9X_CSR_RESET);
    CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_RESET && irq_level == 0);
}

static void test_identify_tags(void) {
    fixture_reset(20000000);
    wr(WD33C9X_TARGET_LUN, 0x05); CHECK(wd33c9x_expected_identify(&wd) == 0x85);
    wr(WD33C9X_SOURCE_ID, WD33C9X_SRC_ER); CHECK(wd33c9x_expected_identify(&wd) == 0xc5);
    wr(WD33C9X_TARGET_LUN, 0x45); CHECK(wd33c9x_expected_identify(&wd) == 0x85);
    wr(WD33C9X_TARGET_LUN, 0x25); CHECK(wd33c9x_expected_identify(&wd) == 0xe5);
    wr(WD33C9X_SOURCE_ID, 0); CHECK(wd33c9x_expected_identify(&wd) == 0xa5);
    wr(WD33C9X_TARGET_LUN, 0x05); wr(WD33C9X_SOURCE_ID, WD33C9X_SRC_ER | 0x04); CHECK(wd33c9x_expected_identify(&wd) == 0xc5);
    wr(WD33C9X_SOURCE_ID, 0); CHECK(wd33c9x_expected_identify(&wd) == 0x85);
    wr(WD33C9X_TARGET_LUN, 0x25); wr(WD33C9X_SOURCE_ID, WD33C9X_SRC_ER); CHECK(wd33c9x_expected_identify(&wd) == 0xe5);
    const uint8_t tags[] = { 0, WD33C9X_MSG_SIMPLE_QUEUE_TAG, WD33C9X_MSG_HEAD_QUEUE_TAG, WD33C9X_MSG_ORDERED_QUEUE_TAG };
    for (unsigned tg = 0; tg < 4; tg++) {
        wr(WD33C9X_DEST_ID, (uint8_t) (0x03 | (tg << 3)));
        CHECK(wd33c9x_queue_tag_message(&wd) == tags[tg]);
    }
}

static void test_fifo_status(void) {
    fixture_reset(20000000);
    /* Incoming direction: DBR on any byte, FFE only when all 12 slots are full. */
    wd.state = WD33C9X_STATE_TRANSFER; wd.xfer_phase = SCSI_PHASE_DATA_IN;
    for (unsigned i = 0; i < WD33C9X_FIFO_SIZE; i++) {
        if (i == 0) CHECK((rd(WD33C9X_AUX_STATUS) & (WD33C9X_ASR_DBR | WD33C9X_ASR_FFE)) == 0);
        wd33c9x_fifo_push(&wd, (uint8_t) (0xa0 + i)); wd33c9x_update_fifo_status(&wd);
        CHECK(rd(WD33C9X_AUX_STATUS) & WD33C9X_ASR_DBR);
        CHECK(((rd(WD33C9X_AUX_STATUS) & WD33C9X_ASR_FFE) != 0) == (i == WD33C9X_FIFO_SIZE - 1));
    }
    CHECK(wd33c9x_fifo_pop(&wd) == 0xa0); wd33c9x_update_fifo_status(&wd);
    CHECK(rd(WD33C9X_AUX_STATUS) & WD33C9X_ASR_DBR); CHECK(!(rd(WD33C9X_AUX_STATUS) & WD33C9X_ASR_FFE));
    while (wd.fifo_cnt) { (void) wd33c9x_fifo_pop(&wd); wd33c9x_update_fifo_status(&wd); }
    CHECK((rd(WD33C9X_AUX_STATUS) & (WD33C9X_ASR_DBR | WD33C9X_ASR_FFE)) == 0);
    /* Outgoing direction: FFE means room, DBR means room, both drop only when full. */
    wd.xfer_phase = SCSI_PHASE_DATA_OUT; wd.bus = 0;
    wd33c9x_update_fifo_status(&wd);
    CHECK((rd(WD33C9X_AUX_STATUS) & (WD33C9X_ASR_DBR | WD33C9X_ASR_FFE)) == (WD33C9X_ASR_DBR | WD33C9X_ASR_FFE));
    for (unsigned i = 0; i < WD33C9X_FIFO_SIZE - 1; i++) wd33c9x_fifo_push(&wd, (uint8_t) i);
    wd33c9x_update_fifo_status(&wd);
    CHECK((rd(WD33C9X_AUX_STATUS) & (WD33C9X_ASR_DBR | WD33C9X_ASR_FFE)) == WD33C9X_ASR_DBR);
    wd33c9x_fifo_push(&wd, 11); wd33c9x_update_fifo_status(&wd);
    CHECK((rd(WD33C9X_AUX_STATUS) & (WD33C9X_ASR_DBR | WD33C9X_ASR_FFE)) == 0);
    /* Clearing DBR alone must not hide the stale full/empty bit. */
    wd.xfer_phase = SCSI_PHASE_COMMAND; wd33c9x_update_fifo_status(&wd);
    CHECK((rd(WD33C9X_AUX_STATUS) & (WD33C9X_ASR_DBR | WD33C9X_ASR_FFE)) == 0);
    fixture_reset(20000000);
}

static void test_dma_read_write(void) {
    fixture_reset(20000000);
    program_cdb(0x28, 1);
    start_sat(0x28, 0x03); /* EDI + burst; upper burst bits must not be decoded as reserved */
    CHECK(command_calls == 1 && command_bytes == 512);
    CHECK(last_cdb[0] == 0x28 && last_cdb[7] == 0 && last_cdb[8] == 1);
    CHECK(dma_written == 512);
    for (unsigned i = 0; i < 512; i++) CHECK(dma_to_host[i] == (uint8_t) (i * 73u + 19u));
    CHECK(irq_level == 1 && irq_rises == 2); /* hardware reset then command completion */
    CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_SELECT_TRANSFER_SUCCESS);
    CHECK(wd.status == 0 && wd.xfer_count == 0);
    CHECK(!(rd(WD33C9X_AUX_STATUS) & (WD33C9X_ASR_DBR | WD33C9X_ASR_FFE)));
    CHECK(rd(WD33C9X_TARGET_LUN) == 0);

    fixture_reset(20000000);
    for (unsigned i = 0; i < 512; i++) dma_from_host[i] = (uint8_t) (0x5b ^ (i * 29u + i / 7u));
    dma_limit = 512;
    program_cdb(0x2a, 1);
    wr(WD33C9X_CONTROL, WD33C9X_CONTROL_DM_SINGLE);
    wr(WD33C9X_DEST_ID, 0x03); wr(WD33C9X_TARGET_LUN, 0);
    wr(WD33C9X_COMMAND, WD33C9X_CMD_SELECT_ATN_TRANSFER);
    CHECK(command_calls == 1 && last_cdb[0] == 0x2a && last_cdb[8] == 1);
    CHECK(dma_read_pos == 512);
    for (unsigned i = 0; i < 512; i++) CHECK(disk_mem[i] == dma_from_host[i]);
    CHECK(irq_level == 1); CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_SELECT_TRANSFER_SUCCESS);
    CHECK(wd.xfer_count == 0);
}

static void test_selection_timeout(void) {
    const uint8_t busy = WD33C9X_ASR_BSY | WD33C9X_ASR_CIP;
    pc_timer_t *timer = &wd.timeout_timer;

    fixture_reset(20000000);
    wr(WD33C9X_DEST_ID, 4); /* Only ID 3 is present. */
    wr(WD33C9X_TIMEOUT, 0x10);
    wr(WD33C9X_COMMAND, WD33C9X_CMD_SELECT);
    CHECK(timer_is_enabled(timer) && timer->period == 64000.0);
    CHECK((rd(WD33C9X_AUX_STATUS) & busy) == busy);
    CHECK(!irq_level);
    CHECK(timer->callback != NULL);
    if (timer_is_enabled(timer) && timer->callback) {
        timer_stop(timer);
        timer->callback(timer->priv);
    }
    CHECK((rd(WD33C9X_AUX_STATUS) & busy) == 0);
    CHECK(irq_level);
    CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_SELECTION_TIMEOUT);
    CHECK(!irq_level);

    wr(WD33C9X_TIMEOUT, 0x3f);
    start_sat(0, 4);
    CHECK(timer_is_enabled(timer) && timer->period == 252000.0);
    wd33c9x_reset(&wd);
    CHECK(!timer_is_enabled(timer));
    CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_RESET);
    CHECK(!irq_level);

    wr(WD33C9X_TIMEOUT, 0);
    wr(WD33C9X_DEST_ID, 4);
    wr(WD33C9X_COMMAND, WD33C9X_CMD_SELECT);
    CHECK(!timer_is_enabled(timer));
    CHECK((rd(WD33C9X_AUX_STATUS) & busy) == busy);
    CHECK(!irq_level);
}

static void test_select_only_service_status(void) {
    fixture_reset(20000000);
    wr(WD33C9X_DEST_ID, 0x03);
    wr(WD33C9X_COMMAND, WD33C9X_CMD_SELECT);
    CHECK(wd.scsibus.bus_out & BUS_REQ);
    /* Select itself succeeds with 11h.  With REQ still asserted the idle
       initiator reports 1000 1MCI: service base 88h OR the phase code. */
    CHECK(irq_level == 1);
    CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_SELECT_SUCCESS);
    CHECK(irq_level == 1);
    CHECK(rd(WD33C9X_SCSI_STATUS) == (WD33C9X_CSR_SERVICE_REQUIRED | WD33C9X_MCI_COMMAND));
    CHECK(irq_level == 0);
}

static void test_pio_read_write(void) {
    fixture_reset(20000000);
    /* Polled command leaves the data phase serviced by TransferInfo. */
    program_cdb(0x28, 1);
    start_sat(WD33C9X_CONTROL_DM_POLL, 0x03);
    CHECK(command_calls == 1 && dma_written == 0);
    CHECK(irq_level == 1); CHECK(rd(WD33C9X_SCSI_STATUS) == (WD33C9X_CSR_TRANSFER_SUCCESS | WD33C9X_MCI_DATA_IN));
    CHECK(wd.state == WD33C9X_STATE_IDLE);
    wr(WD33C9X_COMMAND, WD33C9X_CMD_TRANSFER_INFO);
    CHECK(wd.state == WD33C9X_STATE_TRANSFER && wd.fifo_cnt == 12 && wd.xfer_count == 500);
    CHECK((rd(WD33C9X_AUX_STATUS) & (WD33C9X_ASR_DBR | WD33C9X_ASR_FFE)) == (WD33C9X_ASR_DBR | WD33C9X_ASR_FFE));
    unsigned no_dbr = 0, bad_data = 0, bad_ffe = 0;
    for (unsigned i = 0; i < 512; i++) {
        uint8_t asr = rd(WD33C9X_AUX_STATUS);
        if (!(asr & WD33C9X_ASR_DBR)) { no_dbr++; continue; }
        uint8_t val = rd(WD33C9X_DATA);
        if (val != (uint8_t) (i * 73u + 19u)) bad_data++;
        /* Full indicator is only meaningful for a nonempty FIFO; above 12 bytes the stream alternates. */
        if (i < 12 && !(asr & WD33C9X_ASR_FFE)) bad_ffe++;
    }
    CHECK(no_dbr == 0); CHECK(bad_data == 0); CHECK(bad_ffe == 0);
    CHECK(irq_level == 1); CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_SELECT_TRANSFER_SUCCESS);
    CHECK(wd.state == WD33C9X_STATE_IDLE && wd.fifo_cnt == 0 && wd.xfer_count == 0);
    CHECK(!(rd(WD33C9X_AUX_STATUS) & (WD33C9X_ASR_DBR | WD33C9X_ASR_FFE | WD33C9X_ASR_CIP | WD33C9X_ASR_BSY)));
    CHECK(rd(WD33C9X_TARGET_LUN) == 0);

    fixture_reset(20000000);
    program_cdb(0x2a, 1);
    start_sat(WD33C9X_CONTROL_DM_POLL, 0x03);
    CHECK(command_calls == 1 && irq_level == 1);
    CHECK(rd(WD33C9X_SCSI_STATUS) == (WD33C9X_CSR_TRANSFER_SUCCESS | WD33C9X_MCI_DATA_OUT));
    wr(WD33C9X_COMMAND, WD33C9X_CMD_TRANSFER_INFO);
    CHECK(wd.state == WD33C9X_STATE_TRANSFER && wd.fifo_cnt == 0);
    CHECK((rd(WD33C9X_AUX_STATUS) & (WD33C9X_ASR_DBR | WD33C9X_ASR_FFE)) == (WD33C9X_ASR_DBR | WD33C9X_ASR_FFE));
    unsigned write_no_room = 0;
    for (unsigned i = 0; i < 512; i++) {
        uint8_t asr = rd(WD33C9X_AUX_STATUS);
        if ((asr & (WD33C9X_ASR_DBR | WD33C9X_ASR_FFE)) != (WD33C9X_ASR_DBR | WD33C9X_ASR_FFE)) write_no_room++;
        wr(WD33C9X_DATA, (uint8_t) (0x5b ^ (i * 29u + i / 7u)));
    }
    CHECK(write_no_room == 0); CHECK(dma_read_pos == 0);
    for (unsigned i = 0; i < 512; i++) CHECK(disk_mem[i] == (uint8_t) (0x5b ^ (i * 29u + i / 7u)));
    CHECK(irq_level == 1); CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_SELECT_TRANSFER_SUCCESS);
    CHECK(wd.xfer_count == 0 && wd.fifo_cnt == 0);
}

static void test_queue_tag_transactions(void) {
    const uint8_t tag_ids[] = { 0x31, 0x72, 0xfe, 0x00 };
    for (unsigned tg = 1; tg <= 3; tg++) {
        fixture_reset(20000000);
        wr(WD33C9X_QUEUE_TAG, tag_ids[tg]); CHECK(rd(WD33C9X_QUEUE_TAG) == tag_ids[tg]);
        program_cdb(0x28, 1);
        dma_ready = 1;
        start_sat(0x20 | WD33C9X_CONTROL_EDI | WD33C9X_OWN_ID_EAF, (uint8_t) (0x03 | (tg << 3)));
        CHECK(command_calls == 1 && command_bytes == 512);
        CHECK(dma_written == 512);
        CHECK(wd.scsibus.msgout_expected == 0); /* temporary override consumed at message end */
        CHECK(wd.scsibus.msgout[0] == 0x80);
        CHECK(wd.scsibus.msgout[1] == (uint8_t) (0x1f + tg)); /* 20,21,22 */
        CHECK(wd.scsibus.msgout[2] == tag_ids[tg]);
        for (unsigned i = 0; i < 512; i++) CHECK(dma_to_host[i] == (uint8_t) (i * 73u + 19u));
        CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_SELECT_TRANSFER_SUCCESS);
        CHECK(wd.regs[WD33C9X_COMMAND_PHASE] == WD33C9X_PHASE_COMMAND_COMPLETE);
    }
    /* No tag selected: exactly one Identify byte and no invented queue tag. */
    fixture_reset(20000000);
    program_cdb(0x28, 0); /* zero blocks: no data, still a real command CDB */
    /* Use a small READ10 whose transfer count is zero so it finishes without data. */
    wr(WD33C9X_DEST_ID, 0x03); wr(WD33C9X_TARGET_LUN, 0); wr(WD33C9X_CONTROL, 0);
    wr(WD33C9X_COMMAND, WD33C9X_CMD_SELECT_ATN_TRANSFER);
    /* Read10 with zero transfer length is 256 blocks by SCSI definition; our fake reports 0. */
    CHECK(wd.scsibus.msgout_expected == 0 && wd.scsibus.msgout[0] == 0x80 && wd.scsibus.msgout[1] == 0);
}

static void test_fault_and_invalid(void) {
    fixture_reset(20000000);
    /* A-compatible mode: a protocol event is ignored, including all state. */
    program_cdb(0x28, 1); start_sat(0x00, 0x03); (void) rd(WD33C9X_SCSI_STATUS);
    wr(WD33C9X_COMMAND, WD33C9X_CMD_TRANSFER_INFO);
    CHECK(wd.state == WD33C9X_STATE_TRANSFER && wd.fifo_cnt == 12);
    uint8_t old_asr = wd.regs[WD33C9X_AUX_STATUS]; uint32_t old_count = wd.xfer_count;
    CHECK(wd33c9x_wire_fault(&wd, WD33C9X_FAULT_PROTOCOL) == 0);
    CHECK(wd.state == WD33C9X_STATE_TRANSFER && wd.xfer_count == old_count);
    CHECK(wd.regs[WD33C9X_AUX_STATUS] == old_asr && wd.fifo_cnt == 12 && irq_level == 0);
    CHECK(wd33c9x_wire_fault(&wd, 99) == 0);
    /* RAF only: protocol error terminates active read, preserving the bytes not taken over SCSI. */
    fixture_reset(20000000);
    wr(WD33C9X_OWN_ID, WD33C9X_OWN_ID_RAF | 0x03); wr(WD33C9X_COMMAND, WD33C9X_CMD_RESET); (void) rd(WD33C9X_SCSI_STATUS);
    CHECK(wd.really_advanced);
    program_cdb(0x28, 1); start_sat(0x00, 0x03); (void) rd(WD33C9X_SCSI_STATUS);
    wr(WD33C9X_COMMAND, WD33C9X_CMD_TRANSFER_INFO);
    CHECK(wd.state == WD33C9X_STATE_TRANSFER && wd.fifo_cnt == 12 && wd.xfer_count == 500);
    CHECK(wd33c9x_wire_fault(&wd, WD33C9X_FAULT_PROTOCOL) == 1);
    CHECK(wd.state == WD33C9X_STATE_IDLE && wd.xfer_count == 500);
    CHECK(wd.fifo_cnt == 0 && wd.level2 == 0 && wd.ack_held == 0);
    CHECK(!(wd.regs[WD33C9X_AUX_STATUS] & (WD33C9X_ASR_CIP | WD33C9X_ASR_BSY | WD33C9X_ASR_DBR | WD33C9X_ASR_FFE)));
    CHECK(irq_level == 1); CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_PROTOCOL_ERROR);
    CHECK(irq_level == 0);
    CHECK(wd33c9x_wire_fault(&wd, WD33C9X_FAULT_PROTOCOL) == 0);
    CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_PROTOCOL_ERROR);
    /* Removed Transfer Pad (0x21), and target-only commands, fail as invalid on this model. */
    fixture_reset(20000000);
    wr(WD33C9X_COMMAND, 0x21);
    CHECK(irq_level == 1); CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_INVALID_COMMAND);
    wr(WD33C9X_COMMAND, WD33C9X_CMD_SBT | 0x21);
    CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_INVALID_COMMAND);
    CHECK(wd.state == WD33C9X_STATE_IDLE);
}

static void test_hard_reset_preservation(void) {
    uint8_t saved[15];
    fixture_reset(20000000);
    /* MR preserves registers 01h..15h, Source ID bits 0..3 and Command. */
    for (unsigned i = 1; i <= 15; i++) {
        wr((uint8_t) i, (uint8_t) (0x31 + i * 7));
        saved[i - 1] = wd.regs[i];
    }
    wr(WD33C9X_SOURCE_ID, 0xf5);
    wr(WD33C9X_QUEUE_TAG, 0xa7);
    wd.regs[WD33C9X_COMMAND] = 0x95;
    wd.regs[WD33C9X_DATA] = 0x5a;
    wd.regs[WD33C9X_OWN_ID] = 0x89;
    wd.xfer_count = 0x123456;
    wd33c9x_reset(&wd);
    for (unsigned i = 1; i <= 15; i++) CHECK(wd.regs[i] == saved[i - 1]);
    CHECK(wd.regs[WD33C9X_COMMAND] == 0x95);
    CHECK(wd.regs[WD33C9X_QUEUE_TAG] == 0 && wd.regs[WD33C9X_DATA] == 0);
    CHECK(wd.own_id == 0 && wd.cdbsize == 0 && wd.really_advanced == 0);
    CHECK(wd.fs_divisor == 2 && rd(WD33C9X_OWN_ID) == 0);
    CHECK(wd.xfer_count == 0 && wd.fifo_cnt == 0 && wd.level2 == 0 && wd.state == WD33C9X_STATE_IDLE);
    CHECK(irq_level == 1 && irq_rises == 2); /* reset raised INT again */
    CHECK(rd(WD33C9X_AUX_STATUS) == WD33C9X_ASR_INT);
    CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_RESET);
    CHECK(irq_level == 0 && rd(WD33C9X_AUX_STATUS) == 0);
}

static void test_indirect_port_and_queued_status(void) {
    fixture_reset(20000000);
    wd.iface = WD33C9X_IFACE_INDIRECT;
    /* Write address 0 then data port: configuration is stored, latched read is old ID. */
    wd33c9x_port_write(&wd, 0, WD33C9X_OWN_ID);
    wd33c9x_port_write(&wd, 1, 0x23);
    CHECK(wd.cdbsize == 0x23 && wd.own_id == 0);
    wd33c9x_port_write(&wd, 0, WD33C9X_OWN_ID); /* data write advanced addr to 1 */
    CHECK(wd33c9x_port_read(&wd, 1) == 0x00 && wd.addr == WD33C9X_CONTROL);
    /* Queue Tag is really read/write through the indirect pair and address increments. */
    wd33c9x_port_write(&wd, 0, WD33C9X_QUEUE_TAG);
    wd33c9x_port_write(&wd, 1, 0x77); CHECK(wd.addr == 0x1b);
    wd33c9x_port_write(&wd, 0, WD33C9X_QUEUE_TAG);
    CHECK(wd33c9x_port_read(&wd, 1) == 0x77 && wd.addr == 0x1b);
    /* A data port read does not increment the indirect address; ASR at offset 0 neither. */
    wd.state = WD33C9X_STATE_TRANSFER; wd.xfer_phase = SCSI_PHASE_DATA_IN;
    wd33c9x_fifo_push(&wd, 0x52); wd33c9x_update_fifo_status(&wd);
    wd.addr = WD33C9X_DATA;
    CHECK((wd33c9x_port_read(&wd, 0) & WD33C9X_ASR_DBR) != 0 && wd.addr == WD33C9X_DATA);
    CHECK(wd33c9x_port_read(&wd, 1) == 0x52 && wd.addr == WD33C9X_DATA && wd.fifo_cnt == 0);
    /* Completion events use the control queue, not the last written value. */
    fixture_reset(20000000);
    wr(WD33C9X_OWN_ID, 0x2b); /* EAF + RAF + ID 3, latched by soft reset */
    wr(WD33C9X_COMMAND, WD33C9X_CMD_RESET);
    wr(WD33C9X_COMMAND, 0x21);
    CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_RESET_EAF);
    CHECK(irq_level == 1); /* second (invalid-command) status was queued while INT high */
    CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_INVALID_COMMAND);
    CHECK(irq_level == 0);
}

static void test_legacy_a_mode(void) {
    fixture_reset_variant(20000000, WD33C9X_VARIANT_A);
    CHECK(wd.variant == WD33C9X_VARIANT_A);
    CHECK(wd33c9x_really_advanced(&wd) == 0);
    CHECK(wd33c9x_wire_fault(&wd, WD33C9X_FAULT_PROTOCOL) == 0);
    CHECK(!wd33c9x_fast_sync_active(&wd));
    wr(WD33C9X_SYNC_TRANSFER, 0xa2);
    CHECK(!wd33c9x_fast_sync_active(&wd));

    /* A reads the live CDBSIZE and treats Queue Tag as read-only. */
    wr(WD33C9X_OWN_ID, 0x23);
    CHECK(rd(WD33C9X_OWN_ID) == 0x23);
    wr(WD33C9X_QUEUE_TAG, 0x77);
    CHECK(rd(WD33C9X_QUEUE_TAG) == 0x00);

    /* A identify masks DOK/TRN away and sends no queue-tag messages. */
    wr(WD33C9X_TARGET_LUN, 0x45);
    wr(WD33C9X_SOURCE_ID, 0);
    CHECK(wd33c9x_expected_identify(&wd) == 0x85);
    wr(WD33C9X_SOURCE_ID, WD33C9X_SRC_ER);
    CHECK(wd33c9x_expected_identify(&wd) == 0xc5);
    wr(WD33C9X_DEST_ID, 0x1b);
    CHECK(wd33c9x_queue_tag_message(&wd) == 0);

    /* Soft reset ignores RAF/revision and latches only the own ID bits. */
    wr(WD33C9X_OWN_ID, WD33C9X_OWN_ID_EAF | WD33C9X_OWN_ID_RAF | 0x02);
    wr(WD33C9X_COMMAND, WD33C9X_CMD_RESET);
    CHECK(wd.own_id == 0x02 && wd.really_advanced == 0);
    CHECK(rd(WD33C9X_OWN_ID) == (WD33C9X_OWN_ID_EAF | WD33C9X_OWN_ID_RAF | 0x02));
    CHECK(rd(WD33C9X_CDB1) == 0x00);
    CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_RESET_EAF);

    /* A maps CDB groups 2 and 4 like the legacy core. */
    CHECK(wd.regs[WD33C9X_CDB1] == 0);
    wd.regs[WD33C9X_CDB1] = 0x20; CHECK(wd33c9x_cdb_length(&wd) == 10);
    wd.regs[WD33C9X_CDB1] = 0x40; CHECK(wd33c9x_cdb_length(&wd) == 10);
    wd.regs[WD33C9X_CDB1] = 0x80; CHECK(wd33c9x_cdb_length(&wd) == 12);
    wd.regs[WD33C9X_CDB1] = 0xa0; CHECK(wd33c9x_cdb_length(&wd) == 12);

    /* A hardware reset clears every register. */
    for (unsigned i = 1; i <= 15; i++)
        wr((uint8_t) i, (uint8_t) (0x50 + i));
    wd33c9x_reset(&wd);
    CHECK(wd.regs[WD33C9X_CONTROL] == 0 && wd.regs[WD33C9X_CDB1] == 0);
    CHECK(wd.regs[WD33C9X_TARGET_LUN] == 0 && wd.own_id == 0 && wd.cdbsize == 0);
    CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_RESET);

    /* A selects time out immediately instead of arming the B timer. */
    fixture_reset_variant(20000000, WD33C9X_VARIANT_A);
    wr(WD33C9X_DEST_ID, 4);
    wr(WD33C9X_COMMAND, WD33C9X_CMD_SELECT);
    CHECK(irq_level == 1 && !timer_is_enabled(&wd.timeout_timer));
    CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_SELECTION_TIMEOUT);
    CHECK(irq_level == 0);

    /* A presents the next CSR immediately while INT is still high. */
    fixture_reset_variant(20000000, WD33C9X_VARIANT_A);
    wr(WD33C9X_OWN_ID, WD33C9X_OWN_ID_EAF);
    wr(WD33C9X_COMMAND, WD33C9X_CMD_RESET);
    wr(WD33C9X_COMMAND, 0x7f);
    CHECK(wd.regs[WD33C9X_SCSI_STATUS] == WD33C9X_CSR_INVALID_COMMAND);
    CHECK(irq_level == 1);
    CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_INVALID_COMMAND);
    CHECK(irq_level == 0);

    /* A ABORT returns 28h and any non-zero DM field selects DMA. */
    fixture_reset_variant(20000000, WD33C9X_VARIANT_A);
    wr(WD33C9X_COMMAND, WD33C9X_CMD_ABORT);
    CHECK(rd(WD33C9X_SCSI_STATUS) == WD33C9X_CSR_LEGACY_ABORT);
    wr(WD33C9X_CONTROL, 0x40);
    CHECK(wd.tx_mode == WD33C9X_TX_DMA_IN && wd33c9x_use_dma(&wd));
    wr(WD33C9X_CONTROL, 0x00);
    CHECK(wd.tx_mode == WD33C9X_TX_PIO && !wd33c9x_use_dma(&wd));

    /* A FIFO status only reports DBR, never the B FFE bit. */
    fixture_reset_variant(20000000, WD33C9X_VARIANT_A);
    program_cdb(0x28, 1);
    start_sat(WD33C9X_CONTROL_DM_POLL, 0x03);
    CHECK(rd(WD33C9X_SCSI_STATUS) == (WD33C9X_CSR_TRANSFER_SUCCESS | WD33C9X_MCI_DATA_IN));
    wr(WD33C9X_COMMAND, WD33C9X_CMD_TRANSFER_INFO);
    CHECK(wd.state == WD33C9X_STATE_TRANSFER && wd.fifo_cnt == 12);
    CHECK((rd(WD33C9X_AUX_STATUS) & (WD33C9X_ASR_DBR | WD33C9X_ASR_FFE)) == WD33C9X_ASR_DBR);
    (void) rd(WD33C9X_DATA);
    CHECK((rd(WD33C9X_AUX_STATUS) & WD33C9X_ASR_FFE) == 0);

    /* A Transfer Pad (0x21) drains Data In without touching host DMA. */
    fixture_reset_variant(20000000, WD33C9X_VARIANT_A);
    program_cdb(0x28, 1);
    start_sat(WD33C9X_CONTROL_DM_POLL, 0x03);
    (void) rd(WD33C9X_SCSI_STATUS);
    wr(WD33C9X_TRANSFER_COUNT_MSB, 0);
    wr(WD33C9X_TRANSFER_COUNT_MID, 0);
    wr(WD33C9X_TRANSFER_COUNT_LSB, 8);
    wr(WD33C9X_COMMAND, WD33C9X_CMD_TRANSFER_PAD);
    CHECK(dma_written == 0);
    CHECK(rd(WD33C9X_SCSI_STATUS) == (WD33C9X_CSR_UNEXPECTED_PHASE | WD33C9X_MCI_DATA_IN));
}

int main(void) {
    test_registers_reset();
    test_timing_ff();
    test_dma_modes();
    test_set_idi();
    test_identify_tags();
    test_fifo_status();
    test_dma_read_write();
    test_selection_timeout();
    test_select_only_service_status();
    test_pio_read_write();
    test_queue_tag_transactions();
    test_fault_and_invalid();
    test_hard_reset_preservation();
    test_indirect_port_and_queued_status();
    test_legacy_a_mode();
    printf("WD33C9X: %u checks, %u failures\n", checks, failures);
    return failures != 0;
}
