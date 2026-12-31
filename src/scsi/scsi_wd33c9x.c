/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Register/protocol model of the Western Digital WD33C93 SCSI
 *          controller. The B variant implements the RAF, queue-tag and
 *          fault facilities from the manual; the A variant preserves
 *          the legacy WD33C93A behavior.
 *
 * Authors: Tyson Smith, <tyfighter@gmail.com>
 *          WNT50, <wnt2195@gmail.com>
 *
 *          Copyright 2018-2026 Tyson Smith.
 *          Copyright 2026 WNT50.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdarg.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/scsi_wd33c9x.h>

#ifdef ENABLE_WD33C9X_LOG
int wd33c9x_do_log = ENABLE_WD33C9X_LOG;

static void
wd33c9x_log(const char *fmt, ...)
{
    va_list ap;

    if (wd33c9x_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define wd33c9x_log(fmt, ...)
#endif

static void
wd33c9x_set_irq(wd33c9x_t *wd, int state)
{
    wd33c9x_log("[WD33C9X] IRQ %s\n", state ? "assert" : "deassert");

    if (wd->irq_ena != NULL)
        wd->irq_ena(wd->priv, state);
}

static void
wd33c9x_fifo_reset(wd33c9x_t *wd)
{
    memset(wd->fifo, 0x00, sizeof(wd->fifo));
    wd->fifo_r   = 0;
    wd->fifo_w   = 0;
    wd->fifo_cnt = 0;
}

static int
wd33c9x_fifo_empty(const wd33c9x_t *wd)
{
    return (wd->fifo_cnt == 0);
}

static int
wd33c9x_fifo_full(const wd33c9x_t *wd)
{
    return (wd->fifo_cnt >= WD33C9X_FIFO_SIZE);
}

static void
wd33c9x_fifo_push(wd33c9x_t *wd, uint8_t val)
{
    if (wd33c9x_fifo_full(wd))
        return;

    wd->fifo[wd->fifo_w] = val;
    wd->fifo_w            = (wd->fifo_w + 1) % WD33C9X_FIFO_SIZE;
    wd->fifo_cnt++;
}

static uint8_t
wd33c9x_fifo_pop(wd33c9x_t *wd)
{
    uint8_t ret;

    if (wd33c9x_fifo_empty(wd))
        return 0x00;

    ret         = wd->fifo[wd->fifo_r];
    wd->fifo_r  = (wd->fifo_r + 1) % WD33C9X_FIFO_SIZE;
    wd->fifo_cnt--;

    return ret;
}

static void
wd33c9x_csr_reset(wd33c9x_t *wd)
{
    memset(wd->csr_queue, 0x00, sizeof(wd->csr_queue));
    wd->csr_r   = 0;
    wd->csr_w   = 0;
    wd->csr_cnt = 0;
}

static int
wd33c9x_csr_empty(const wd33c9x_t *wd)
{
    return (wd->csr_cnt == 0);
}

static int
wd33c9x_csr_full(const wd33c9x_t *wd)
{
    return (wd->csr_cnt >= WD33C9X_CSR_SIZE);
}

static void
wd33c9x_csr_push(wd33c9x_t *wd, uint8_t status)
{
    uint8_t last;

    if (wd33c9x_csr_full(wd))
        return;

    /* Drop a status that would duplicate the one already at the tail. */
    if (wd->csr_cnt > 0) {
        last = wd->csr_queue[(wd->csr_w + WD33C9X_CSR_SIZE - 1) % WD33C9X_CSR_SIZE];
        if (last == status)
            return;
    }

    wd->csr_queue[wd->csr_w] = status;
    wd->csr_w                 = (wd->csr_w + 1) % WD33C9X_CSR_SIZE;
    wd->csr_cnt++;

    wd33c9x_log("[WD33C9X] CSR queue <- %02X (%d pending)\n", status, wd->csr_cnt);
}

static uint8_t
wd33c9x_csr_pop(wd33c9x_t *wd)
{
    uint8_t ret;

    if (wd33c9x_csr_empty(wd))
        return 0x00;

    ret         = wd->csr_queue[wd->csr_r];
    wd->csr_r   = (wd->csr_r + 1) % WD33C9X_CSR_SIZE;
    wd->csr_cnt--;

    return ret;
}

/* Present a queued reason only when the INT latch is free.  The visible
   CSR is the contents of the initial interrupt latch: a later event must
   not replace it before the host has read it.  reg_read(CSR) releases
   the latch and presents the next reason, if any. */
static void
wd33c9x_update_irq(wd33c9x_t *wd)
{
    if (wd->variant == WD33C9X_VARIANT_A) {
        if (wd->regs[WD33C9X_AUX_STATUS] & WD33C9X_ASR_INT) {
            wd->regs[WD33C9X_AUX_STATUS] &= ~WD33C9X_ASR_INT;
            wd33c9x_set_irq(wd, 0);
        }
    } else if (wd->regs[WD33C9X_AUX_STATUS] & WD33C9X_ASR_INT)
        return;

    if (!wd33c9x_csr_empty(wd)) {
        wd->regs[WD33C9X_SCSI_STATUS] = wd33c9x_csr_pop(wd);
        wd->regs[WD33C9X_AUX_STATUS] |= WD33C9X_ASR_INT;
        wd33c9x_set_irq(wd, 1);
    }
}

static void
wd33c9x_decrement_count(wd33c9x_t *wd)
{
    if (wd->xfer_count == 0)
        return;

    wd->xfer_count--;

    /* The counter is visible to the host: drivers read the three registers
       back after an interrupt to work out how many bytes actually moved. */
    wd->regs[WD33C9X_TRANSFER_COUNT_MSB] = (wd->xfer_count >> 16) & 0xff;
    wd->regs[WD33C9X_TRANSFER_COUNT_MID] = (wd->xfer_count >> 8) & 0xff;
    wd->regs[WD33C9X_TRANSFER_COUNT_LSB] = wd->xfer_count & 0xff;
}

static void wd33c9x_finish(wd33c9x_t *wd);
static void wd33c9x_transfer_done(wd33c9x_t *wd);
static void wd33c9x_fill_fifo(wd33c9x_t *wd);
static void wd33c9x_flush_out(wd33c9x_t *wd);
static void wd33c9x_dma_in(wd33c9x_t *wd);
static void wd33c9x_dma_out(wd33c9x_t *wd);
static void wd33c9x_run(wd33c9x_t *wd, uint8_t cc);
static void wd33c9x_release_bus(wd33c9x_t *wd);

static int
wd33c9x_use_dma(const wd33c9x_t *wd)
{
    if (wd->regs[WD33C9X_COMMAND] & WD33C9X_CMD_SBT)
        return 0;
    if (wd->variant == WD33C9X_VARIANT_A) {
        if (!(wd->regs[WD33C9X_CONTROL] & WD33C9X_CONTROL_DM))
            return 0;
    } else {
        /* Only 001 (burst), 010 (WD-bus) and 100 (single-byte) are DM modes.
           WD-bus needs a board-owned direct buffer master which the PC-98
           adapter does not expose to this core; it stays off the host DMA path. */
        switch (wd->regs[WD33C9X_CONTROL] & WD33C9X_CONTROL_DM) {
            case WD33C9X_CONTROL_DM_BURST:
            case WD33C9X_CONTROL_DM_SINGLE:
                break;
            default:
                return 0;
        }
    }
    if (wd->dma_enabled && !wd->dma_enabled(wd->priv))
        return 0;
    return 1;
}

static void
wd33c9x_set_tx(wd33c9x_t *wd, uint8_t mode)
{
    wd->tx_mode         = mode;
    wd->scsibus.tx_mode = mode;
}

static void
wd33c9x_load_count(wd33c9x_t *wd)
{
    wd->pace_granted = 0;
    wd->pace_started = 0;

    if (wd->regs[WD33C9X_COMMAND] & WD33C9X_CMD_SBT) {
        wd->xfer_count = 1;
        return;
    }

    wd->xfer_count = ((uint32_t) wd->regs[WD33C9X_TRANSFER_COUNT_MSB] << 16) |
                     ((uint32_t) wd->regs[WD33C9X_TRANSFER_COUNT_MID] << 8) |
                     (uint32_t) wd->regs[WD33C9X_TRANSFER_COUNT_LSB];
}

/* --- WD33C93 facilities ------------------------------------------------ */

int
wd33c9x_really_advanced(const wd33c9x_t *wd)
{
    return wd ? wd->really_advanced != 0 : 0;
}

int
wd33c9x_sync_active(const wd33c9x_t *wd)
{
    const unsigned offset = wd ? (wd->regs[WD33C9X_SYNC_TRANSFER] & WD33C9X_SYNC_OFFSET_MASK) : 0;
    return (offset >= 1) && (offset <= 12);
}

int
wd33c9x_fast_sync_active(const wd33c9x_t *wd)
{
    if (!wd33c9x_sync_active(wd) || (wd->variant == WD33C9X_VARIANT_A))
        return 0;
    if ((wd->regs[WD33C9X_SYNC_TRANSFER] & WD33C9X_SYNC_FSS) == 0)
        return 0;
    return (wd->clock_hz >= 16000000u) && (wd->clock_hz <= 20000000u) && (wd->fs_divisor == 4);
}

uint32_t
wd33c9x_transfer_period_cycles(const wd33c9x_t *wd)
{
    const unsigned tp = wd ? ((wd->regs[WD33C9X_SYNC_TRANSFER] & WD33C9X_SYNC_TP_MASK) >> WD33C9X_SYNC_TP_SHIFT) : 0;

    /* 000 and 001 both select eight cycles; 010..111 select 2..7. */
    return (tp >= 2) ? tp : 8;
}

uint64_t
wd33c9x_transfer_cycle_ps(const wd33c9x_t *wd)
{
    uint64_t denominator;

    if (!wd || !wd->clock_hz || !wd->fs_divisor)
        return 0;

    if ((wd->clock_hz >= 16000000u) && wd33c9x_sync_active(wd)) {
        /* FSS only doubles the clock with FS=10 (divide by four). */
        const uint64_t scale = wd33c9x_fast_sync_active(wd) ? 2 : 1;
        denominator = (uint64_t) wd->clock_hz * scale;
        return 2000000000000ull / denominator;
    }

    denominator = 2ull * (uint64_t) wd->clock_hz;
    return ((uint64_t) wd->fs_divisor * 1000000000000ull) / denominator;
}

uint64_t
wd33c9x_transfer_byte_ps(const wd33c9x_t *wd)
{
    return wd33c9x_transfer_cycle_ps(wd) * wd33c9x_transfer_period_cycles(wd);
}

uint32_t
wd33c9x_transfer_rate_kbps(const wd33c9x_t *wd)
{
    const uint64_t byte_ps = wd33c9x_transfer_byte_ps(wd);
    return byte_ps ? (uint32_t) (1000000000ull / byte_ps) : 0; /* decimal kB/s */
}

uint8_t
wd33c9x_expected_identify(const wd33c9x_t *wd)
{
    uint8_t value;
    const uint8_t target_lun = wd->regs[WD33C9X_TARGET_LUN];
    const uint8_t source_id  = wd->regs[WD33C9X_SOURCE_ID];

    /* The A-compatible variant masks Target LUN to its ID bits and sets the
       ER bit directly, without the B-only TRN/DOK pass-through. */
    if (wd->variant == WD33C9X_VARIANT_A) {
        value = 0x80 | (target_lun & WD33C9X_LUN_MASK);
        if (source_id & WD33C9X_SRC_ER)
            value |= 0x40;
        return value;
    }

    /* Manual 4.6.1: the automatic Identify is the Target LUN register
       exclusive-ORed with 80h when ER is reset or with C0h when ER is set.
       Thus ER=1 supplies C0h: with Target LUN bit 6 (DOK) also set,
       Exclusive-OR clears that bit again, allowing reselect without enabling
       disconnect. TRN (bit 5, target routine) passes through unchanged. */
    value = target_lun;
    value ^= (source_id & WD33C9X_SRC_ER) ? 0xc0 : 0x80;
    return value;
}

uint8_t
wd33c9x_queue_tag_message(const wd33c9x_t *wd)
{
    if (wd->variant == WD33C9X_VARIANT_A)
        return 0;

    switch ((wd->regs[WD33C9X_DEST_ID] & WD33C9X_DEST_TG) >> WD33C9X_DEST_TG_SHIFT) {
        case 1: return WD33C9X_MSG_SIMPLE_QUEUE_TAG;
        case 2: return WD33C9X_MSG_HEAD_QUEUE_TAG;
        case 3: return WD33C9X_MSG_ORDERED_QUEUE_TAG;
        default: return 0;
    }
}

int
wd33c9x_tag_matches(const wd33c9x_t *wd, uint8_t tag)
{
    return wd && (wd->regs[WD33C9X_QUEUE_TAG] == tag);
}

/* DBR is valid in both directions. On B it is accompanied by FFE, whose
   meaning follows the data direction: read -> FIFO full, write -> FIFO empty.
   This is independent of the board-level DMA capture FIFO in scsi_iodata_sc98.c. */
static void
wd33c9x_update_fifo_status(wd33c9x_t *wd)
{
    uint8_t status = (uint8_t) (wd->regs[WD33C9X_AUX_STATUS] & ~(WD33C9X_ASR_DBR | WD33C9X_ASR_FFE));
    uint8_t phase  = wd->xfer_phase;

    if ((wd->state == WD33C9X_STATE_TRANSFER) && wd->scsibus.bus_out)
        phase = (uint8_t) (wd->scsibus.bus_out & SCSI_PHASE_MESSAGE_IN);

    if ((phase == SCSI_PHASE_DATA_OUT) || (phase == SCSI_PHASE_COMMAND) || (phase == SCSI_PHASE_MESSAGE_OUT)) {
        if (wd->fifo_cnt < WD33C9X_FIFO_SIZE) {
            status |= WD33C9X_ASR_DBR;
            if (wd->fifo_cnt == 0)
                status |= WD33C9X_ASR_FFE;
        }
    } else {
        if (wd->fifo_cnt > 0)
            status |= WD33C9X_ASR_DBR;
        if (wd->fifo_cnt >= WD33C9X_FIFO_SIZE)
            status |= WD33C9X_ASR_FFE;
    }
    wd->regs[WD33C9X_AUX_STATUS] = status;
}

/* Retire a completed Level II command and release its interrupt. */
static void
wd33c9x_step(wd33c9x_t *wd)
{
    switch (wd->state) {
        case WD33C9X_STATE_FINISHED:
            wd->state                = WD33C9X_STATE_IDLE;
            wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_CIP | WD33C9X_ASR_BSY);
            wd33c9x_update_irq(wd);
            break;

        default:
            break;
    }
}

static int
wd33c9x_pump(wd33c9x_t *wd, int count)
{
    int bus = wd->scsibus.bus_out;
    int i;

    for (i = 0; i < count; i++)
        bus = scsi_bus_read(&wd->scsibus);

    return bus;
}

static int
wd33c9x_wait_req(wd33c9x_t *wd, int count)
{
    int bus = wd->scsibus.bus_out;
    int i;

    for (i = 0; i < count; i++) {
        if (bus & BUS_REQ)
            break;
        bus = scsi_bus_read(&wd->scsibus);
    }

    return bus;
}

/* One ACK pulse. The engine latches the bus on the rising edge,
   and the clear_req handling re-asserts REQ for the next byte. */
static void
wd33c9x_ack_pulse(wd33c9x_t *wd, uint8_t data)
{
    scsi_bus_update(&wd->scsibus, BUS_SETDATA(data) | BUS_ACK);
    scsi_bus_update(&wd->scsibus, BUS_SETDATA(data));

    if (wd->scsibus.data_wait & 1) {
        wd->scsibus.clear_req  = 3;
        wd->scsibus.data_wait &= ~1;
    }
}

static uint8_t
wd33c9x_cdb_length(wd33c9x_t *wd)
{
    const uint8_t group = wd->regs[WD33C9X_CDB1] >> 5;

    if (wd->variant == WD33C9X_VARIANT_A) {
        if ((group >= 6) &&
            (wd->regs[WD33C9X_OWN_ID] & WD33C9X_OWN_ID_EAF) &&
            (wd->cdbsize & WD33C9X_OWN_ID_CDB_SIZE)) {
            const uint8_t len = wd->cdbsize & WD33C9X_OWN_ID_CDB_SIZE;
            return (len > 12) ? 12 : len;
        }
        switch (group) {
            case 1:
            case 2:
                return 10;
            case 4:
            case 5:
                return 12;
            default:
                return 6;
        }
    }

    /* Standard SCSI groups known to the controller: 0=6, 1=10, 5=12.
       Other values are "unknown" in the B manual. Normal mode assumes six;
       with EAF latched, CDBSIZE supplies their length (the chip has twelve
       CDB registers, so a larger programmed value is bounded here). */
    if (group == 1)
        return 10;
    if (group == 5)
        return 12;
    if ((group != 0) && (wd->own_id & WD33C9X_OWN_ID_EAF)) {
        const uint8_t len = wd->cdbsize & WD33C9X_OWN_ID_CDB_SIZE;
        if (len)
            return (len > 12) ? 12 : len;
    }
    return 6;
}

static int
wd33c9x_select(wd33c9x_t *wd, uint8_t cc)
{
    uint8_t dest = wd->regs[WD33C9X_DEST_ID] & WD33C9X_DEST_MASK;
    int     bus;

    wd33c9x_log("[WD33C9X] select id=%d cmd=%02X\n", dest, cc);

    if (wd->own_id_valid && (dest == wd->own_id)) {
        wd33c9x_log("[WD33C9X] select: target %d matches own_id\n", dest);
        return 0;
    }

    /* A previous command can leave engine parked mid-phase (for example
       a message or status byte that was never delivered). Release the bus,
       if the engine did not come back to idle, force it there: otherwise the
       new selection is ignored and the stale phase is mistaken for an answer
       from the target. */
    scsi_bus_update(&wd->scsibus, 0);
    (void) wd33c9x_pump(wd, 64);

    if (wd->scsibus.state != STATE_IDLE) {
        scsi_bus_update(&wd->scsibus, BUS_ARB);
        wd->scsibus.bus_out = 0;
    }

    wd->regs[WD33C9X_AUX_STATUS] |= WD33C9X_ASR_BSY;

    /* Only the target ID goes into the data lines: the engine picks the
       lowest set bit as the target, so the initiator ID must not be here. */
    scsi_bus_update(&wd->scsibus,
                    BUS_SEL | BUS_SETDATA(1 << dest) |
                        (((cc == WD33C9X_CMD_SELECT_ATN_TRANSFER) ||
                          (cc == WD33C9X_CMD_SELECT_ATN)) ? BUS_ATN : 0));
    bus = scsi_bus_read(&wd->scsibus);

    if (!(bus & BUS_BSY)) {
        wd33c9x_log("[WD33C9X] select: no BSY (bus %04X)\n", bus);
        return 0;
    }

    /* Both Select-with-ATN commands leave ATN asserted after SEL is
       released: the data sheet has the chip negate ATN only once the
       Identify message has gone out. The engine needs a few bus cycles
       before it raises REQ for that message. */
    scsi_bus_update(&wd->scsibus,
                    ((cc == WD33C9X_CMD_SELECT_ATN) ||
                     (cc == WD33C9X_CMD_SELECT_ATN_TRANSFER)) ? BUS_ATN : 0);
    bus = scsi_bus_read(&wd->scsibus);

    if ((cc == WD33C9X_CMD_SELECT_ATN) || (cc == WD33C9X_CMD_SELECT_ATN_TRANSFER))
        bus = wd33c9x_wait_req(wd, 8);

    wd33c9x_log("[WD33C9X] select: bus %04X\n", bus);

    return (bus & BUS_REQ) ? 1 : 0;
}

/* SAT-with-ATN sends Identify itself. With a non-zero Destination TG field,
   B follows it with the queue-tag message type and the Queue Tag register.
   The optional expected length tells the shared bus engine not to end the
   message-out phase after the one-byte Identify. */
static int
wd33c9x_send_identify(wd33c9x_t *wd)
{
    uint8_t identify;
    uint8_t tag_message;
    int     bus;

    bus = wd33c9x_wait_req(wd, 8);

    if ((bus & SCSI_PHASE_MESSAGE_IN) != SCSI_PHASE_MESSAGE_OUT)
        return 0;

    identify    = wd33c9x_expected_identify(wd);
    tag_message = wd33c9x_queue_tag_message(wd);

    wd33c9x_log("[WD33C9X] identify %02X, tag type %02X, tag %02X\n",
                identify, tag_message, wd->regs[WD33C9X_QUEUE_TAG]);

    wd->scsibus.msgout_expected = tag_message ? 3 : 0;
    wd33c9x_ack_pulse(wd, identify);
    bus = wd33c9x_pump(wd, 8);
    wd->regs[WD33C9X_COMMAND_PHASE] = WD33C9X_PHASE_IDENTIFY;

    if (!tag_message)
        return 1;

    /* These two writes only happen while the target keeps ATN and requests
       additional message bytes. The tag bytes are wire data, not part of CDB. */
    if (!(wd33c9x_wait_req(wd, 16) & BUS_REQ) ||
        ((wd->scsibus.bus_out & SCSI_PHASE_MESSAGE_IN) != SCSI_PHASE_MESSAGE_OUT))
        return 0;
    wd33c9x_ack_pulse(wd, tag_message);
    bus = wd33c9x_pump(wd, 8);
    wd->regs[WD33C9X_COMMAND_PHASE] = WD33C9X_PHASE_TAG_SENT;

    if (!(wd33c9x_wait_req(wd, 16) & BUS_REQ) ||
        ((wd->scsibus.bus_out & SCSI_PHASE_MESSAGE_IN) != SCSI_PHASE_MESSAGE_OUT))
        return 0;
    wd33c9x_ack_pulse(wd, wd->regs[WD33C9X_QUEUE_TAG]);
    bus = wd33c9x_pump(wd, 8);
    (void) bus;
    wd->regs[WD33C9X_COMMAND_PHASE] = WD33C9X_PHASE_TAG_ID_SENT;

    return 1;
}

static int
wd33c9x_send_cdb(wd33c9x_t *wd)
{
    uint8_t len = wd33c9x_cdb_length(wd);
    uint8_t i;
    int     bus;

    wd33c9x_log("[WD33C9X] cdb %02X %02X %02X %02X %02X %02X %02X %02X "
                "%02X %02X (%d bytes), count %06X\n",
                wd->regs[WD33C9X_CDB1], wd->regs[WD33C9X_CDB1 + 1], wd->regs[WD33C9X_CDB1 + 2],
                wd->regs[WD33C9X_CDB1 + 3], wd->regs[WD33C9X_CDB1 + 4], wd->regs[WD33C9X_CDB1 + 5],
                wd->regs[WD33C9X_CDB1 + 6], wd->regs[WD33C9X_CDB1 + 7], wd->regs[WD33C9X_CDB1 + 8],
                wd->regs[WD33C9X_CDB1 + 9], len, wd->xfer_count);

    for (i = 0; i < len; i++) {
        bus = wd33c9x_wait_req(wd, 8);
        if (!(bus & BUS_REQ))
            return 0;

        wd33c9x_ack_pulse(wd, wd->regs[WD33C9X_CDB1 + i]);
        bus = wd33c9x_pump(wd, 4);
    }

    wd->regs[WD33C9X_COMMAND_PHASE] = WD33C9X_PHASE_CDB_BYTES_0 + (len - 1);

    return 1;
}

static void
wd33c9x_dma_drain(wd33c9x_t *wd)
{
    uint8_t val;

    if ((wd->tx_mode == WD33C9X_TX_PIO) || (wd->dma_write == NULL))
        return;

    while (!wd33c9x_fifo_empty(wd)) {
        val = wd->fifo[wd->fifo_r];
        if (wd->dma_write(wd->priv, val) != 0)
            break;
        (void) wd33c9x_fifo_pop(wd);
    }
}

static void
wd33c9x_fill_fifo(wd33c9x_t *wd)
{
    int bus;
    int guard = WD33C9X_FIFO_SIZE + 4;

    if (wd->state != WD33C9X_STATE_TRANSFER)
        return;

    bus = wd->scsibus.bus_out;

    while ((guard-- > 0) && !wd33c9x_fifo_full(wd)) {
        if ((bus & SCSI_PHASE_MESSAGE_IN) != SCSI_PHASE_DATA_IN)
            break;
        if (wd->xfer_count == 0)
            break;

        wd33c9x_fifo_push(wd, BUS_GETDATA(bus));
        wd->data_pos++;
        wd33c9x_decrement_count(wd);

        wd33c9x_ack_pulse(wd, BUS_GETDATA(bus));
        bus = wd33c9x_wait_req(wd, 16);
    }

    wd33c9x_dma_drain(wd);

    /* Once the target has left the data phase, a byte that the DMA channel
       refused can never be delivered, so drop it and end the command rather
       than leaving CIP set forever. PIO keeps the FIFO for the host to read. */
    if (wd33c9x_use_dma(wd) &&
        ((bus & SCSI_PHASE_MESSAGE_IN) != SCSI_PHASE_DATA_IN))
        wd33c9x_fifo_reset(wd);

    if (wd->variant == WD33C9X_VARIANT_A) {
        if (!wd33c9x_fifo_empty(wd))
            wd->regs[WD33C9X_AUX_STATUS] |= WD33C9X_ASR_DBR;
        else if (((bus & SCSI_PHASE_MESSAGE_IN) != SCSI_PHASE_DATA_IN) ||
                 (wd->xfer_count == 0))
            wd33c9x_transfer_done(wd);
    } else {
        wd33c9x_update_fifo_status(wd);
        if (wd33c9x_fifo_empty(wd) &&
            (((bus & SCSI_PHASE_MESSAGE_IN) != SCSI_PHASE_DATA_IN) ||
             (wd->xfer_count == 0)))
            wd33c9x_transfer_done(wd);
    }
}

static void
wd33c9x_flush_out(wd33c9x_t *wd)
{
    int bus;
    int guard = WD33C9X_FIFO_SIZE + 4;

    if (wd->state != WD33C9X_STATE_TRANSFER)
        return;

    bus = wd33c9x_wait_req(wd, 16);

    while ((guard-- > 0) && !wd33c9x_fifo_empty(wd)) {
        if ((bus & SCSI_PHASE_MESSAGE_IN) != SCSI_PHASE_DATA_OUT)
            break;

        wd33c9x_ack_pulse(wd, wd33c9x_fifo_pop(wd));
        bus = wd33c9x_wait_req(wd, 16);
    }

    if ((bus & SCSI_PHASE_MESSAGE_IN) != SCSI_PHASE_DATA_OUT) {
        wd33c9x_fifo_reset(wd);
        wd33c9x_transfer_done(wd);
    } else if (wd33c9x_fifo_empty(wd)) {
        if (wd->variant == WD33C9X_VARIANT_A) {
            if (wd->xfer_count == 0)
                wd33c9x_transfer_done(wd);
            else if (!wd33c9x_use_dma(wd))
                wd->regs[WD33C9X_AUX_STATUS] |= WD33C9X_ASR_DBR;
        } else {
            wd33c9x_update_fifo_status(wd);
            if (wd->xfer_count == 0)
                wd33c9x_transfer_done(wd);
        }
    } else if (wd->variant != WD33C9X_VARIANT_A) {
        wd33c9x_update_fifo_status(wd);
    }
}

static int
wd33c9x_pace_ready(const wd33c9x_t *wd)
{
    return (wd->pace_byte_us <= 0.0) || (wd->pace_granted > 0);
}

static uint32_t
wd33c9x_pace_burst(const wd33c9x_t *wd)
{
    uint32_t burst = (wd->pace_byte_us > 0.0) ? (uint32_t) (wd->pace_burst_us / wd->pace_byte_us) : wd->xfer_count;

    if (burst > wd->xfer_count)
        burst = wd->xfer_count;
    return burst ? burst : 1;
}

/* The target reports its delay through scsi_bus_t.period; the time per byte is
   counted here instead, so leave it out of the period. */
void
wd33c9x_pace_init(wd33c9x_t *wd, double byte_us, double burst_us, double start_us)
{
    wd->pace_byte_us    = byte_us;
    wd->pace_burst_us   = burst_us;
    wd->pace_start_us   = start_us;
    wd->pace_granted    = 0;
    wd->pace_started    = 0;
    wd->scsibus.speed   = 0.0;
    wd->scsibus.divider = 1.0;
    wd->scsibus.multi   = 1.0;
}

double
wd33c9x_pace_next(wd33c9x_t *wd)
{
    double delay = wd33c9x_pace_burst(wd) * wd->pace_byte_us;

    if (!wd->pace_started) {
        /* A hard disk's delay includes the time all the data takes on the SCSI
           bus. That time is already counted per byte, so take it out. */
        const double bytes_per_second = scsi_bus_get_speed(wd->scsibus.bus_device);
        const double bus_us           = (bytes_per_second > 0.0) ? (wd->xfer_count * 1000000.0 / bytes_per_second) : 0.0;

        wd->pace_started = 1;
        if (wd->scsibus.period > bus_us)
            delay += wd->scsibus.period - bus_us;
        wd->scsibus.period = 0.0;
    }
    return delay;
}

double
wd33c9x_pace_start(wd33c9x_t *wd)
{
    const double delay = wd33c9x_pace_next(wd);

    return (delay > wd->pace_start_us) ? delay : wd->pace_start_us;
}

void
wd33c9x_pace_grant(wd33c9x_t *wd)
{
    wd->pace_granted = wd33c9x_pace_burst(wd);
}

/* Feed the DMA channel one byte at a time: the byte is only acknowledged
   once the channel has taken it, so bytes are never pulled off from the bus
   and then dropped because the host had not programmed the channel yet. */
static void
wd33c9x_dma_in(wd33c9x_t *wd)
{
    uint32_t start = wd->xfer_count;
    int      bus   = wd->scsibus.bus_out;

    if (!wd33c9x_use_dma(wd) || (wd->dma_write == NULL))
        return;

    while ((wd->state == WD33C9X_STATE_TRANSFER) && (wd->xfer_count > 0)) {
        bus = wd33c9x_wait_req(wd, 16);

        if (!(bus & BUS_REQ))
            break;

        if ((bus & SCSI_PHASE_MESSAGE_IN) != SCSI_PHASE_DATA_IN)
            break;

        if (!wd33c9x_pace_ready(wd))
            break; /* These bytes have not crossed the bus yet. */

        if (wd->dma_write(wd->priv, BUS_GETDATA(bus)) != 0)
            break; /* Not ready: leave the byte on the bus and retry later. */

        if (wd->pace_granted > 0)
            wd->pace_granted--;
        wd33c9x_decrement_count(wd);
        wd33c9x_ack_pulse(wd, BUS_GETDATA(bus));
    }

    if (start != wd->xfer_count) {
        wd33c9x_log("[WD33C9X] dma in: %u of %u bytes moved\n",
                    (unsigned) (start - wd->xfer_count), (unsigned) start);
    }

    if ((wd->state == WD33C9X_STATE_TRANSFER) &&
        (((bus & SCSI_PHASE_MESSAGE_IN) != SCSI_PHASE_DATA_IN) ||
         (wd->xfer_count == 0)))
        wd33c9x_transfer_done(wd);
}

static void
wd33c9x_dma_out(wd33c9x_t *wd)
{
    uint32_t start = wd->xfer_count;
    int      bus   = wd->scsibus.bus_out;
    uint8_t  val;

    if (!wd33c9x_use_dma(wd) || (wd->dma_read == NULL))
        return;

    while ((wd->state == WD33C9X_STATE_TRANSFER) && (wd->xfer_count > 0)) {
        bus = wd33c9x_wait_req(wd, 16);

        if (!(bus & BUS_REQ))
            break;

        if ((bus & SCSI_PHASE_MESSAGE_IN) != SCSI_PHASE_DATA_OUT)
            break;

        if (!wd33c9x_pace_ready(wd))
            break;

        if (wd->dma_read(wd->priv, &val) != 0)
            break;

        if (wd->pace_granted > 0)
            wd->pace_granted--;
        wd33c9x_decrement_count(wd);
        wd33c9x_ack_pulse(wd, val);
    }

    if (start != wd->xfer_count) {
        wd33c9x_log("[WD33C9X] dma out: %u of %u bytes moved\n",
                    (unsigned) (start - wd->xfer_count), (unsigned) start);
    }

    if ((wd->state == WD33C9X_STATE_TRANSFER) &&
        (((bus & SCSI_PHASE_MESSAGE_IN) != SCSI_PHASE_DATA_OUT) ||
         (wd->xfer_count == 0)))
        wd33c9x_transfer_done(wd);
}

static void
wd33c9x_finish(wd33c9x_t *wd)
{
    int bus;

    wd33c9x_fifo_reset(wd);
    wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_DBR | WD33C9X_ASR_FFE);

    bus = wd33c9x_wait_req(wd, 8);

    if ((bus & SCSI_PHASE_MESSAGE_IN) == SCSI_PHASE_STATUS) {
        wd->regs[WD33C9X_COMMAND_PHASE] = WD33C9X_PHASE_RECEIVE_STATUS;
        wd->status                 = BUS_GETDATA(bus);

        /* The Target LUN register holds the status byte received by
           a Select-And-Transfer command; drivers read it back to
           find out how the target ended the request. */
        wd->regs[WD33C9X_TARGET_LUN] = wd->status;

        wd33c9x_ack_pulse(wd, 0x00);
        bus = wd33c9x_pump(wd, 8);

        if ((bus & SCSI_PHASE_MESSAGE_IN) == SCSI_PHASE_MESSAGE_IN) {
            wd33c9x_ack_pulse(wd, 0x00);
            bus = wd33c9x_pump(wd, 8);
        }
    }

    wd->regs[WD33C9X_COMMAND_PHASE] = WD33C9X_PHASE_COMMAND_COMPLETE;
    wd->state                  = WD33C9X_STATE_FINISHED;

    wd33c9x_log("[WD33C9X] finish, status %02X\n", wd->status);

    wd33c9x_csr_push(wd, WD33C9X_CSR_SELECT_TRANSFER_SUCCESS);
    /* EDI folds the disconnect into the completion interrupt. */
    if (wd->full_select && !(wd->regs[WD33C9X_CONTROL] & WD33C9X_CONTROL_EDI))
        wd33c9x_csr_push(wd, WD33C9X_CSR_DISCONNECT);
    wd33c9x_step(wd);
}

/* MCI (Message/phase Code Information) as reported in bits 2-0 of a
   successful-completion CSR: the SCSI phase the target is asking for. */
static uint8_t
wd33c9x_mci(int bus)
{
    switch (bus & SCSI_PHASE_MESSAGE_IN) {
        case SCSI_PHASE_DATA_IN:
            return 0x01;
        case SCSI_PHASE_COMMAND:
            return 0x02;
        case SCSI_PHASE_STATUS:
            return 0x03;
        case SCSI_PHASE_MESSAGE_OUT:
            return 0x06;
        case SCSI_PHASE_MESSAGE_IN:
            return 0x07;
        default:
            return 0x00; /* Data Out. */
    }
}

/* The target ended the command with bytes still to go. The chip stops and
   stays connected; the host fetches the status and message itself. */
static int
wd33c9x_ended_early(wd33c9x_t *wd, int bus)
{
    if (!wd->full_select || !wd->level2 || (wd->xfer_count == 0) ||
        ((bus & SCSI_PHASE_MESSAGE_IN) != SCSI_PHASE_STATUS))
        return 0;

    wd33c9x_fifo_reset(wd);
    wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_BSY | WD33C9X_ASR_CIP | WD33C9X_ASR_DBR);
    wd->level2 = 0;
    wd->state  = WD33C9X_STATE_IDLE;
    wd33c9x_csr_push(wd, WD33C9X_CSR_UNEXPECTED_PHASE | wd33c9x_mci(bus));
    wd33c9x_update_irq(wd);

    return 1;
}

static void
wd33c9x_transfer_done(wd33c9x_t *wd)
{
    int     bus;
    uint8_t phase;

    (void) wd33c9x_pump(wd, 4);
    bus   = wd33c9x_wait_req(wd, 16);
    phase = (uint8_t) (bus & SCSI_PHASE_MESSAGE_IN);

    if (wd33c9x_ended_early(wd, bus))
        return;

    if (wd->level2) {
        if ((wd->xfer_count == 0) &&
            ((phase == SCSI_PHASE_DATA_IN) || (phase == SCSI_PHASE_DATA_OUT))) {
            wd33c9x_fifo_reset(wd);
            wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_BSY | WD33C9X_ASR_CIP | WD33C9X_ASR_DBR | WD33C9X_ASR_FFE);
            wd->state                  = WD33C9X_STATE_IDLE;
            wd->regs[WD33C9X_COMMAND_PHASE] = WD33C9X_PHASE_TRANSFER_COUNT;
            wd33c9x_csr_push(wd, WD33C9X_CSR_UNEXPECTED_PHASE | wd33c9x_mci(bus));
            wd33c9x_update_irq(wd);
            return;
        }
        wd33c9x_finish(wd);
        return;
    }

    wd33c9x_fifo_reset(wd);
    wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_BSY | WD33C9X_ASR_CIP | WD33C9X_ASR_DBR | WD33C9X_ASR_FFE);
    wd->state = WD33C9X_STATE_IDLE;

    wd33c9x_csr_push(wd, WD33C9X_CSR_TRANSFER_SUCCESS | wd33c9x_mci(bus));
    wd33c9x_update_irq(wd);
}

/* A Select-And-Transfer command ends at the first phase boundary: the new
   phase goes out in the CSR and the host is expected to move the bytes with
   a later Transfer Info command. Ending the command clears CIP, which is
   what the driver polls for before it will service the data phase. */
static void
wd33c9x_pause(wd33c9x_t *wd, int bus)
{
    uint8_t mci = wd33c9x_mci(bus);

    wd->state = WD33C9X_STATE_IDLE;
    wd->regs[WD33C9X_AUX_STATUS] &= ~WD33C9X_ASR_CIP;

    wd33c9x_log("[WD33C9X] paused, phase %02X, CSR %02X\n",
                bus & SCSI_PHASE_MESSAGE_IN, WD33C9X_CSR_TRANSFER_SUCCESS | mci);

    wd33c9x_csr_push(wd, WD33C9X_CSR_TRANSFER_SUCCESS | mci);
    wd33c9x_update_irq(wd);
}

/*
 * Selection timeout.  The register is the Timeout Period Register 02h:
 *   register = Tper * Ficlk / 80
 * with Tper in ms and Ficlk the undivided CLK input in MHz.  A zero value
 * disables the timeout.  Real PC-9801-92 measurements on PROBE92 v3 match
 * this equation at 20 MHz: registers 10h/20h/3Fh/80h wait 64/128/252/512 ms.
 */
static void
wd33c9x_selection_timeout_cb(void *priv)
{
    wd33c9x_t *wd = (wd33c9x_t *) priv;

    if (!wd->timeout_pending)
        return;
    wd->timeout_pending = 0;
    wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_BSY | WD33C9X_ASR_CIP);
    wd33c9x_release_bus(wd);
    wd33c9x_csr_push(wd, WD33C9X_CSR_SELECTION_TIMEOUT);
    wd33c9x_update_irq(wd);
    wd->state = WD33C9X_STATE_IDLE;
}

static void
wd33c9x_select_timeout_start(wd33c9x_t *wd)
{
    const uint8_t timeout = wd->regs[WD33C9X_TIMEOUT];
    double        clk_mhz;
    double        timeout_us;

    wd->timeout_pending = 1;
    if (timeout == 0)
        return;

    clk_mhz    = (double) (wd->clock_hz ? wd->clock_hz : 20000000u) / 1000000.0;
    timeout_us = (double) timeout * 80.0 * 1000.0 / clk_mhz;
    timer_on_auto(&wd->timeout_timer, timeout_us);
}

/* Select commands without a transfer end as soon as the target answers:
   the chip reports "select completed" and leaves the bus connected, and
   the host drives the next phase with a Transfer Information command. */
static void
wd33c9x_select_only(wd33c9x_t *wd, uint8_t cc)
{
    wd33c9x_fifo_reset(wd);
    wd->regs[WD33C9X_AUX_STATUS] |= WD33C9X_ASR_CIP | WD33C9X_ASR_BSY;

    if (!wd33c9x_select(wd, cc)) {
        if (wd->variant == WD33C9X_VARIANT_A) {
            wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_BSY | WD33C9X_ASR_CIP);
            wd33c9x_csr_push(wd, WD33C9X_CSR_SELECTION_TIMEOUT);
            wd33c9x_update_irq(wd);
            wd->state = WD33C9X_STATE_IDLE;
        } else
            wd33c9x_select_timeout_start(wd);
        return;
    }

    wd->level2   = 0;
    wd->ack_held = 0;
    wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_BSY | WD33C9X_ASR_CIP);
    wd->state                  = WD33C9X_STATE_IDLE;
    wd->regs[WD33C9X_COMMAND_PHASE] = WD33C9X_PHASE_SELECTED;

    wd33c9x_csr_push(wd, WD33C9X_CSR_SELECT_SUCCESS);
    if (wd->scsibus.bus_out & BUS_REQ)
        wd33c9x_csr_push(wd, WD33C9X_CSR_SERVICE_REQUIRED | wd33c9x_mci(wd->scsibus.bus_out));
    wd33c9x_update_irq(wd);
}

/* Select-And-Transfer issued while connected resumes the command at the point
   the host left in the Command Phase register. Returns 1 when that point is
   in or after the status phase, so no data can follow. */
static int
wd33c9x_resume(wd33c9x_t *wd, uint8_t phase)
{
    if (wd->ack_held && (phase != WD33C9X_PHASE_TRANSFER_COUNT)) {
        wd->ack_held = 0;
        wd33c9x_ack_pulse(wd, 0x00);
        (void) wd33c9x_pump(wd, 16);
    }

    if (phase < WD33C9X_PHASE_STATUS_RECEIVED)
        return 0;

    if ((phase == WD33C9X_PHASE_STATUS_RECEIVED) &&
        ((wd33c9x_wait_req(wd, 16) & SCSI_PHASE_MESSAGE_IN) == SCSI_PHASE_MESSAGE_IN)) {
        wd33c9x_ack_pulse(wd, 0x00);
        (void) wd33c9x_pump(wd, 8);
    }

    wd->state = WD33C9X_STATE_TRANSFER;
    wd33c9x_finish(wd);

    return 1;
}

static void
wd33c9x_run(wd33c9x_t *wd, uint8_t cc)
{
    int       bus;
    const int resume      = wd->full_select && (wd->scsibus.bus_out & BUS_BSY) &&
                            (wd->regs[WD33C9X_COMMAND_PHASE] >= WD33C9X_PHASE_SAVE_DATA_POINTERS);
    const int resume_data = (wd->scsibus.bus_out & BUS_BSY) &&
                            ((wd->regs[WD33C9X_COMMAND_PHASE] == WD33C9X_PHASE_IDENTIFY_RECV) ||
                             (wd->regs[WD33C9X_COMMAND_PHASE] == WD33C9X_PHASE_TRANSFER_COUNT));

    wd->level2 = 1;
    if (!resume)
        wd->ack_held = 0;
    wd33c9x_fifo_reset(wd);
    wd33c9x_load_count(wd);
    wd->regs[WD33C9X_AUX_STATUS] |= WD33C9X_ASR_CIP | WD33C9X_ASR_BSY;

    if (resume) {
        if (wd33c9x_resume(wd, wd->regs[WD33C9X_COMMAND_PHASE]))
            return;
    } else if (!resume_data) {
        if (!wd33c9x_select(wd, cc)) {
            if (wd->variant == WD33C9X_VARIANT_A) {
                wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_BSY | WD33C9X_ASR_CIP);
                wd33c9x_csr_push(wd, WD33C9X_CSR_SELECTION_TIMEOUT);
                wd33c9x_update_irq(wd);
                wd->state = WD33C9X_STATE_IDLE;
            } else
                wd33c9x_select_timeout_start(wd);
            return;
        }

        wd->regs[WD33C9X_COMMAND_PHASE] = WD33C9X_PHASE_SELECTED;

        if ((cc == WD33C9X_CMD_SELECT_ATN_TRANSFER) && !wd33c9x_send_identify(wd)) {
            wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_BSY | WD33C9X_ASR_CIP);
            wd33c9x_csr_push(wd, WD33C9X_CSR_UNEXPECTED_PHASE);
            wd33c9x_update_irq(wd);
            wd->state = WD33C9X_STATE_IDLE;
            return;
        }

        if (!wd33c9x_send_cdb(wd)) {
            wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_BSY | WD33C9X_ASR_CIP);
            wd33c9x_csr_push(wd, WD33C9X_CSR_UNEXPECTED_PHASE);
            wd33c9x_update_irq(wd);
            wd->state = WD33C9X_STATE_IDLE;
            return;
        }

        /* Enter the data (or status) phase selected by the target. */
        (void) wd33c9x_pump(wd, 4);
    }

    bus = wd33c9x_wait_req(wd, 8);

    switch (bus & SCSI_PHASE_MESSAGE_IN) {
        case SCSI_PHASE_DATA_IN:
            if (wd->full_select && !(wd->regs[WD33C9X_CONTROL] & WD33C9X_CONTROL_DM)) {
                wd->state = WD33C9X_STATE_TRANSFER;
                wd33c9x_set_tx(wd, WD33C9X_TX_PIO);
                wd33c9x_fill_fifo(wd);
            } else if (!(wd->regs[WD33C9X_CONTROL] & WD33C9X_CONTROL_DM)) {
                wd33c9x_pause(wd, bus);
            } else if (wd->xfer_count == 0) {
                wd->state = WD33C9X_STATE_TRANSFER;
                wd33c9x_transfer_done(wd);
            } else {
                /* The host programs the DMA channel after this command
                   returns and then starts it with base+4/base+5, so
                   only set the phase up here. */
                wd->state = WD33C9X_STATE_TRANSFER;
                wd33c9x_set_tx(wd, DMA_IN_TX_BUS);
                if (wd->dma_enabled && wd->dma_enabled(wd->priv))
                    wd33c9x_dma_in(wd);
            }
            break;

        case SCSI_PHASE_DATA_OUT:
            if (wd->full_select && !(wd->regs[WD33C9X_CONTROL] & WD33C9X_CONTROL_DM)) {
                wd->state = WD33C9X_STATE_TRANSFER;
                wd33c9x_set_tx(wd, WD33C9X_TX_PIO);
                if (wd->xfer_count == 0)
                    wd33c9x_transfer_done(wd);
                else
                    wd->regs[WD33C9X_AUX_STATUS] |= WD33C9X_ASR_DBR;
            } else if (!(wd->regs[WD33C9X_CONTROL] & WD33C9X_CONTROL_DM)) {
                wd33c9x_pause(wd, bus);
            } else if (wd->xfer_count == 0) {
                wd->state = WD33C9X_STATE_TRANSFER;
                wd33c9x_transfer_done(wd);
            } else {
                wd->state = WD33C9X_STATE_TRANSFER;
                wd33c9x_set_tx(wd, DMA_OUT_TX_BUS);
                if (wd->dma_enabled && wd->dma_enabled(wd->priv))
                    wd33c9x_dma_out(wd);
            }
            break;

        default:
            if (wd33c9x_ended_early(wd, bus))
                break;
            wd->state = WD33C9X_STATE_TRANSFER;
            wd33c9x_finish(wd);
            break;
    }
}

/* Legacy A-compatible Transfer Pad (0x21): move the count across the current
   phase without host DMA or the data register. */
static void
wd33c9x_transfer_pad(wd33c9x_t *wd)
{
    int     bus;
    uint8_t phase;
    uint8_t pad;

    wd33c9x_fifo_reset(wd);
    wd33c9x_load_count(wd);
    if (wd->level2)
        wd->regs[WD33C9X_AUX_STATUS] |= WD33C9X_ASR_CIP;
    else
        wd->regs[WD33C9X_AUX_STATUS] = (wd->regs[WD33C9X_AUX_STATUS] & ~WD33C9X_ASR_CIP) | WD33C9X_ASR_BSY;

    wd->regs[WD33C9X_AUX_STATUS] &= ~WD33C9X_ASR_DBR;
    wd->state = WD33C9X_STATE_TRANSFER;
    wd33c9x_set_tx(wd, WD33C9X_TX_PIO);

    bus   = wd33c9x_wait_req(wd, 16);
    phase = (uint8_t) (bus & SCSI_PHASE_MESSAGE_IN);
    pad   = ((phase == SCSI_PHASE_DATA_OUT) || (phase == SCSI_PHASE_COMMAND) ||
             (phase == SCSI_PHASE_MESSAGE_OUT))
                ? wd->regs[WD33C9X_DATA]
                : 0x00;

    while ((wd->xfer_count > 0) && (bus & BUS_REQ) &&
           ((bus & SCSI_PHASE_MESSAGE_IN) == phase)) {
        wd33c9x_decrement_count(wd);
        wd33c9x_ack_pulse(wd, pad);
        bus = wd33c9x_wait_req(wd, 16);
    }

    wd33c9x_transfer_done(wd);
}

/* Transfer Information continues the phase the target is currently asking
   for, using the transfer counter as the byte limit. The host programs
   the counter and, in DMA mode, the DMA channel before issuing it. */
static void
wd33c9x_transfer_info(wd33c9x_t *wd)
{
    int bus;

    wd33c9x_fifo_reset(wd);
    wd33c9x_load_count(wd);
    if (wd->level2)
        wd->regs[WD33C9X_AUX_STATUS] |= WD33C9X_ASR_CIP;
    else
        wd->regs[WD33C9X_AUX_STATUS] = (wd->regs[WD33C9X_AUX_STATUS] & ~WD33C9X_ASR_CIP) | WD33C9X_ASR_BSY;

    /* DBR and FFE are reset whenever a Transfer Info command is issued. */
    wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_DBR | WD33C9X_ASR_FFE);

    if (wd->xfer_count == 0) {
        wd->state = WD33C9X_STATE_TRANSFER;
        wd33c9x_transfer_done(wd);
        return;
    }

    bus            = wd33c9x_wait_req(wd, 16);
    wd->xfer_phase = (uint8_t) (bus & SCSI_PHASE_MESSAGE_IN);

    wd33c9x_log("[WD33C9X] transfer info, phase %02X, count %06X, %s\n",
                wd->xfer_phase, wd->xfer_count,
                wd33c9x_use_dma(wd) ? "DMA" : "PIO");

    switch (wd->xfer_phase) {
        case SCSI_PHASE_COMMAND:
        case SCSI_PHASE_MESSAGE_OUT:
            /* Command / Message-out bytes move through the DATA register:
               raise DBR and let the host write each byte out. */
            wd->state = WD33C9X_STATE_TRANSFER;
            wd33c9x_set_tx(wd, WD33C9X_TX_PIO);
            wd->regs[WD33C9X_AUX_STATUS] |= WD33C9X_ASR_DBR;
            break;

        case SCSI_PHASE_DATA_IN:
            wd->state = WD33C9X_STATE_TRANSFER;
            if (!wd33c9x_use_dma(wd)) {
                wd33c9x_set_tx(wd, WD33C9X_TX_PIO);
                wd33c9x_fill_fifo(wd);
            } else {
                wd33c9x_set_tx(wd, DMA_IN_TX_BUS);
                wd33c9x_dma_in(wd);
            }
            break;

        case SCSI_PHASE_DATA_OUT:
            wd->state = WD33C9X_STATE_TRANSFER;
            if (!wd33c9x_use_dma(wd)) {
                wd33c9x_set_tx(wd, WD33C9X_TX_PIO);
                wd->regs[WD33C9X_AUX_STATUS] |= WD33C9X_ASR_DBR;
            } else {
                wd33c9x_set_tx(wd, DMA_OUT_TX_BUS);
                wd33c9x_dma_out(wd);
            }
            break;

        case SCSI_PHASE_STATUS:
        case SCSI_PHASE_MESSAGE_IN:
            if (!wd->level2) {
                wd33c9x_fifo_reset(wd);
                wd33c9x_fifo_push(wd, BUS_GETDATA(bus));
                wd->state = WD33C9X_STATE_TRANSFER;
                wd33c9x_set_tx(wd, WD33C9X_TX_PIO);
                wd->regs[WD33C9X_AUX_STATUS] |= WD33C9X_ASR_DBR;
                break;
            }
            /* fallthrough */

        default:
            wd->state = WD33C9X_STATE_TRANSFER;
            wd33c9x_finish(wd);
            break;
    }

    if ((wd->state == WD33C9X_STATE_TRANSFER) && (wd->tx_mode == WD33C9X_TX_PIO) &&
        (wd->variant != WD33C9X_VARIANT_A))
        wd33c9x_update_fifo_status(wd);
}

static void
wd33c9x_release_bus(wd33c9x_t *wd)
{
    scsi_bus_t *bus = &wd->scsibus;

    if (bus->target_id < SCSI_ID_MAX) {
        scsi_device_t *target = &scsi_devices[bus->bus_device][bus->target_id];

        if (scsi_device_present(target)) {
            /* An incomplete Data Out must discard its staging buffer. */
            if (bus->command_issued && !bus->wait_complete &&
                (bus->state == STATE_DATAIN || bus->state == STATE_DATAOUT))
                scsi_device_command_stop(target);
            scsi_device_identify(target, SCSI_LUN_USE_CDB);
        }
    } else
        bus->target_id = 0;

    /* BUS_ARB returns the shared bus engine to idle and cancels pending REQ. */
    scsi_bus_update(bus, BUS_ARB);
    bus->bus_in         = 0;
    bus->bus_out        = 0;
    bus->bus_phase      = BUS_IDLE;
    bus->data_wait      = 0;
    bus->command_issued = 0;
}

int
wd33c9x_wire_fault(wd33c9x_t *wd, unsigned int fault)
{
    uint8_t phase;

    if (!wd || (fault != WD33C9X_FAULT_PROTOCOL) || !wd->really_advanced)
        return 0;
    if (wd->state != WD33C9X_STATE_TRANSFER || !wd->scsibus.bus_out)
        return 0;

    /* RAF extends the halt/abort checks to the entire transfer rather than
       only synchronous 4096-byte boundaries. This deterministic entry point
       models a detected REQ/ACK integrity violation; ordinary transfers
       never call it and therefore cannot invent a noise event. */
    phase = (uint8_t) (wd->scsibus.bus_out & SCSI_PHASE_MESSAGE_IN);
    if ((phase != SCSI_PHASE_DATA_IN) && (phase != SCSI_PHASE_DATA_OUT))
        return 0;

    wd->xfer_phase = phase;
    wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_BSY | WD33C9X_ASR_CIP |
                                       WD33C9X_ASR_DBR | WD33C9X_ASR_FFE);
    wd33c9x_fifo_reset(wd);
    wd33c9x_set_tx(wd, WD33C9X_TX_PIO);
    wd->level2   = 0;
    wd->ack_held = 0;
    wd->state    = WD33C9X_STATE_IDLE;
    /* Stop decrementing here: the counter retains the bytes not yet accepted
       across the SCSI bus, including an undrained internal FIFO. */
    wd33c9x_release_bus(wd);
    wd33c9x_csr_push(wd, WD33C9X_CSR_PROTOCOL_ERROR);
    wd33c9x_update_irq(wd);
    return 1;
}

static void
wd33c9x_start_command(wd33c9x_t *wd)
{
    uint8_t cc = wd->regs[WD33C9X_COMMAND] & WD33C9X_CMD_MASK;

    wd33c9x_log("[WD33C9X] command %02X\n", cc);

    /* A new command cancels a selection that is still waiting for its timeout. */
    timer_stop(&wd->timeout_timer);
    wd->timeout_pending = 0;
    wd->cmd = cc;

    switch (cc) {
        case WD33C9X_CMD_RESET: {
            const uint8_t config = wd->cdbsize;
            const uint8_t fs     = (config & WD33C9X_OWN_ID_FS) >> 6;

            if (wd->variant == WD33C9X_VARIANT_A) {
                wd->regs[WD33C9X_OWN_ID] = config;
                memset(&wd->regs[WD33C9X_CONTROL], 0x00, WD33C9X_SOURCE_ID - WD33C9X_CONTROL + 1);
                wd->regs[WD33C9X_COMMAND] = 0x00;
                wd->regs[WD33C9X_AUX_STATUS] &= ~WD33C9X_ASR_DBR;
                wd->own_id = wd->regs[WD33C9X_OWN_ID] & WD33C9X_OWN_ID_MASK;
                wd->really_advanced = 0;
                wd->fs_divisor = 2;
                wd->level2     = 0;
                wd->ack_held   = 0;
                wd->xfer_count = 0;
                wd->xfer_phase = 0;
                wd->data_pos   = 0;
                wd33c9x_set_tx(wd, WD33C9X_TX_PIO);
                wd33c9x_fifo_reset(wd);
                wd33c9x_csr_reset(wd);
                wd33c9x_release_bus(wd);
                wd33c9x_update_irq(wd);
                wd->state = WD33C9X_STATE_FINISHED;
                wd33c9x_csr_push(wd, (wd->regs[WD33C9X_OWN_ID] & WD33C9X_OWN_ID_EAF) ?
                                         WD33C9X_CSR_RESET_EAF : WD33C9X_CSR_RESET);
                wd33c9x_step(wd);
                break;
            }

            /* A soft reset latches OwnID. EAF enables the advanced feature
               set (also present on the A); RAF independently enables the
               B-only really-advanced behavior (revision and new interrupts). */
            wd->own_id = config;
            wd->really_advanced = (config & WD33C9X_OWN_ID_RAF) ? 1 : 0;
            wd->fs_divisor = (fs < 3) ? (uint8_t) (fs + 2) : 0;

            wd->regs[WD33C9X_OWN_ID] = config;
            memset(&wd->regs[WD33C9X_CONTROL], 0x00, WD33C9X_SOURCE_ID - WD33C9X_CONTROL + 1);
            wd->regs[WD33C9X_AUX_STATUS] = 0x00;
            wd->regs[WD33C9X_COMMAND]     = 0x00;
            wd->level2               = 0;
            wd->ack_held             = 0;
            wd->xfer_count           = 0;
            wd->xfer_phase           = 0xff;
            wd->data_pos             = 0;
            wd33c9x_set_tx(wd, WD33C9X_TX_PIO);
            wd33c9x_fifo_reset(wd);
            wd33c9x_csr_reset(wd);
            wd33c9x_release_bus(wd);
            wd33c9x_update_irq(wd);
            wd->state = WD33C9X_STATE_FINISHED;
            wd33c9x_csr_push(wd, ((config & WD33C9X_OWN_ID_EAF) || wd->really_advanced) ?
                                     WD33C9X_CSR_RESET_EAF : WD33C9X_CSR_RESET);
            /* Register 0x03 is CDB1 in normal operation. In B RAF mode the
               reset completion exposes the microcode revision there. */
            if (wd->really_advanced)
                wd->regs[WD33C9X_CDB1] = wd->revision;
            wd33c9x_step(wd);
            break;
        }

        case WD33C9X_CMD_SET_IDI:
            /* Level I: arm an Intermediate Disconnect Interrupt for the
               next operation without disturbing the current transfer. */
            wd->regs[WD33C9X_CONTROL] |= WD33C9X_CONTROL_IDI;
            break;

        case WD33C9X_CMD_ABORT:
            wd33c9x_fifo_reset(wd);
            wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_BSY | WD33C9X_ASR_CIP | WD33C9X_ASR_DBR | WD33C9X_ASR_FFE);
            wd->state    = WD33C9X_STATE_IDLE;
            wd->ack_held = 0;
            if (wd->variant == WD33C9X_VARIANT_A) {
                wd33c9x_csr_push(wd, WD33C9X_CSR_LEGACY_ABORT);
            } else {
                wd->level2 = 0;
                wd33c9x_csr_push(wd, WD33C9X_CSR_ABORTED_COMMAND);
            }
            wd33c9x_update_irq(wd);
            break;

        case WD33C9X_CMD_ASSERT_ATN:
            scsi_bus_update(&wd->scsibus, BUS_ATN);
            break;

        case WD33C9X_CMD_NEGATE_ACK:
            if (wd->ack_held) {
                wd->ack_held = 0;
                wd33c9x_ack_pulse(wd, 0x00);
                (void) wd33c9x_pump(wd, 16);
                if (!(wd->scsibus.bus_out & BUS_BSY)) {
                    wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_BSY | WD33C9X_ASR_CIP | WD33C9X_ASR_DBR | WD33C9X_ASR_FFE);
                    wd->state                  = WD33C9X_STATE_IDLE;
                    wd->regs[WD33C9X_COMMAND_PHASE] = WD33C9X_PHASE_COMMAND_COMPLETE;
                    wd33c9x_csr_push(wd, WD33C9X_CSR_DISCONNECT);
                } else {
                    wd33c9x_csr_push(wd, WD33C9X_CSR_TRANSFER_SUCCESS | wd33c9x_mci(wd->scsibus.bus_out));
                }
                wd33c9x_update_irq(wd);
            } else if (wd->scsibus.bus_out & BUS_BSY) {
                wd33c9x_csr_push(wd, WD33C9X_CSR_TRANSFER_SUCCESS | wd33c9x_mci(wd->scsibus.bus_out));
                wd33c9x_update_irq(wd);
            } else {
                wd33c9x_csr_push(wd, WD33C9X_CSR_INVALID_COMMAND);
                wd33c9x_update_irq(wd);
            }
            break;

        case WD33C9X_CMD_SELECT_ATN_TRANSFER:
        case WD33C9X_CMD_SELECT_TRANSFER:
            wd33c9x_run(wd, cc);
            break;

        case WD33C9X_CMD_SELECT_ATN:
        case WD33C9X_CMD_SELECT:
            wd33c9x_select_only(wd, cc);
            break;

        case WD33C9X_CMD_TRANSFER_PAD:
            if (wd->variant == WD33C9X_VARIANT_A) {
                wd33c9x_transfer_pad(wd);
                break;
            }
            wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_CIP | WD33C9X_ASR_BSY);
            wd33c9x_log("[WD33C9X] command %02X is not implemented\n", cc);
            wd33c9x_csr_push(wd, WD33C9X_CSR_INVALID_COMMAND);
            wd33c9x_update_irq(wd);
            break;

        case WD33C9X_CMD_SEND_STATUS:
        case WD33C9X_CMD_SEND_MESSAGE_IN:
            /* Target commands in the data sheet, but the SST BIOS fetches the
               status and message bytes with them as an initiator. */
            if (!wd->full_select || !(wd->scsibus.bus_out & BUS_BSY)) {
                wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_CIP | WD33C9X_ASR_BSY);
                wd33c9x_csr_push(wd, WD33C9X_CSR_INVALID_COMMAND);
                wd33c9x_update_irq(wd);
                break;
            }
            /* fallthrough */

        case WD33C9X_CMD_TRANSFER_INFO:
            wd33c9x_transfer_info(wd);
            break;

        case WD33C9X_CMD_DISCONNECT:
            /* Level I command: release the bus. It does not complete with
               an interrupt unless the host asked for one. */
            wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_BSY | WD33C9X_ASR_CIP | WD33C9X_ASR_DBR | WD33C9X_ASR_FFE);
            wd33c9x_fifo_reset(wd);
            wd33c9x_release_bus(wd);
            wd->state    = WD33C9X_STATE_IDLE;
            wd->ack_held = 0;
            wd->level2   = 0;
            break;

        default:
            wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_CIP | WD33C9X_ASR_BSY);
            wd33c9x_log("[WD33C9X] command %02X is not implemented\n", cc);
            wd33c9x_csr_push(wd, WD33C9X_CSR_INVALID_COMMAND);
            wd33c9x_update_irq(wd);
            break;
    }
}

static uint8_t
wd33c9x_reg_read(wd33c9x_t *wd, uint8_t reg)
{
    uint8_t ret = 0x00;

    reg &= (WD33C9X_REG_COUNT - 1);

    switch (reg) {
        case WD33C9X_OWN_ID:
            ret = (wd->variant == WD33C9X_VARIANT_A) ? wd->cdbsize : wd->own_id;
            break;

        case WD33C9X_QUEUE_TAG:
            ret = wd->regs[WD33C9X_QUEUE_TAG];
            break;

        case WD33C9X_DATA:
            if (wd->regs[WD33C9X_AUX_STATUS] & WD33C9X_ASR_DBR) {
                ret = wd33c9x_fifo_pop(wd);
                if (wd->variant == WD33C9X_VARIANT_A) {
                    if (wd33c9x_fifo_empty(wd))
                        wd->regs[WD33C9X_AUX_STATUS] &= ~WD33C9X_ASR_DBR;
                } else
                    wd33c9x_update_fifo_status(wd);
                if (!wd->level2 && (wd->xfer_phase == SCSI_PHASE_STATUS)) {
                    wd33c9x_decrement_count(wd);
                    wd33c9x_ack_pulse(wd, 0x00);
                    wd33c9x_transfer_done(wd);
                } else if (!wd->level2 && (wd->xfer_phase == SCSI_PHASE_MESSAGE_IN)) {
                    wd33c9x_decrement_count(wd);
                    wd->ack_held = 1;
                    wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_BSY | WD33C9X_ASR_CIP | WD33C9X_ASR_DBR);
                    wd->state = WD33C9X_STATE_IDLE;
                    wd33c9x_csr_push(wd, WD33C9X_CSR_TI_MSGIN_PAUSED);
                    wd33c9x_update_irq(wd);
                } else {
                    wd33c9x_fill_fifo(wd);
                }
            }
            /* The data register does not advance the indirect address. */
            return ret;

        case WD33C9X_SCSI_STATUS:
            ret = wd->regs[WD33C9X_SCSI_STATUS];
            if (wd->variant == WD33C9X_VARIANT_A)
                wd33c9x_update_irq(wd);
            else if (wd->regs[WD33C9X_AUX_STATUS] & WD33C9X_ASR_INT) {
                wd->regs[WD33C9X_AUX_STATUS] &= ~WD33C9X_ASR_INT;
                wd33c9x_set_irq(wd, 0);
                wd33c9x_update_irq(wd);
            }
            break;

        default:
            ret = wd->regs[reg];
            break;
    }

    /* Command, data and auxiliary status do not advance the address. */
    if ((reg != WD33C9X_COMMAND) && (reg != WD33C9X_AUX_STATUS))
        wd->addr = (reg + 1) & (WD33C9X_REG_COUNT - 1);

    return ret;
}

static void
wd33c9x_reg_write(wd33c9x_t *wd, uint8_t reg, uint8_t val)
{
    reg &= (WD33C9X_REG_COUNT - 1);

    switch (reg) {
        case WD33C9X_SCSI_STATUS:
        case 0x1b:
        case 0x1c:
        case 0x1d:
        case 0x1e:
        case WD33C9X_AUX_STATUS:
            /* Read-only registers. */
            return;

        case WD33C9X_COMMAND:
            wd->regs[WD33C9X_COMMAND] = val;
            wd33c9x_start_command(wd);
            return;

        case WD33C9X_QUEUE_TAG:
            if (wd->variant == WD33C9X_VARIANT_A)
                return;
            wd->regs[WD33C9X_QUEUE_TAG] = val;
            break;

        case WD33C9X_DATA:
            wd->regs[WD33C9X_DATA] = val;
            if (!(wd->regs[WD33C9X_AUX_STATUS] & WD33C9X_ASR_DBR))
                return;

            /* Command and Message-out bytes go straight onto the bus; when
               the target switches phase or the count reaches 0, complete. */
            if ((wd->state == WD33C9X_STATE_TRANSFER) &&
                (((wd->scsibus.bus_out & SCSI_PHASE_MESSAGE_IN) == SCSI_PHASE_COMMAND) ||
                 ((wd->scsibus.bus_out & SCSI_PHASE_MESSAGE_IN) == SCSI_PHASE_MESSAGE_OUT))) {
                const int expected_phase = wd->scsibus.bus_out & SCSI_PHASE_MESSAGE_IN;
                int       bus;
                wd->regs[WD33C9X_AUX_STATUS] &= ~WD33C9X_ASR_DBR;
                wd33c9x_log("[WD33C9X] %s out %02X\n",
                            (expected_phase == SCSI_PHASE_COMMAND) ? "cmd" : "message", val);
                wd33c9x_ack_pulse(wd, val);
                wd33c9x_decrement_count(wd);
                (void) wd33c9x_pump(wd, 4);
                bus = wd33c9x_wait_req(wd, 16);
                if (!wd->level2 &&
                    ((bus & SCSI_PHASE_MESSAGE_IN) == expected_phase) &&
                    (wd->xfer_count > 0)) {
                    wd->regs[WD33C9X_AUX_STATUS] |= WD33C9X_ASR_DBR;
                } else if (!wd->level2) {
                    wd33c9x_transfer_done(wd);
                }
                return;
            }

            wd->regs[WD33C9X_AUX_STATUS] &= ~(WD33C9X_ASR_DBR | WD33C9X_ASR_FFE);
            wd33c9x_fifo_push(wd, val);
            wd33c9x_decrement_count(wd);
            wd33c9x_flush_out(wd);
            if (wd->variant != WD33C9X_VARIANT_A && (wd->state == WD33C9X_STATE_TRANSFER))
                wd33c9x_update_fifo_status(wd);
            return;

        case WD33C9X_CONTROL:
            wd->regs[WD33C9X_CONTROL] = val;
            if (wd->variant == WD33C9X_VARIANT_A) {
                wd33c9x_set_tx(wd, (val & WD33C9X_CONTROL_DM) ? WD33C9X_TX_DMA_IN : WD33C9X_TX_PIO);
            } else {
                /* Burst (001) and single-byte (100) use the host DMA channel.
                   WD-bus mastering (010) has no board buffer implementation and
                   reserved encodings are not DMA. Keep those off the host-DMA
                   path; the register still reads back what the host wrote. */
                const uint8_t dm = val & WD33C9X_CONTROL_DM;
                wd33c9x_set_tx(wd, ((dm == WD33C9X_CONTROL_DM_BURST) ||
                                     (dm == WD33C9X_CONTROL_DM_SINGLE))
                                        ? WD33C9X_TX_DMA_IN
                                        : WD33C9X_TX_PIO);
            }
            break;

        case WD33C9X_OWN_ID:
            wd->cdbsize = val;
            break;

        default:
            wd->regs[reg] = val;
            break;
    }

    wd->addr = (reg + 1) & (WD33C9X_REG_COUNT - 1);
}

void
wd33c9x_set_clock_hz(wd33c9x_t *wd, uint32_t clock_hz)
{
    if (wd)
        wd->clock_hz = clock_hz ? clock_hz : 20000000u;
}

void
wd33c9x_init(wd33c9x_t *wd, uint32_t clock_hz)
{
    wd33c9x_init_variant(wd, WD33C9X_VARIANT_B, clock_hz);
}

void
wd33c9x_init_variant(wd33c9x_t *wd, wd33c9x_variant_t variant, uint32_t clock_hz)
{
    if (!wd)
        return;
    /* Preserve nothing: callers install board callbacks after initialization. */
    memset(wd, 0, sizeof(*wd));
    wd->iface = WD33C9X_IFACE_DIRECT;
    wd->variant = variant;
    wd->clock_hz = clock_hz ? clock_hz : 20000000u;
    wd->revision = WD33C9X_MODEL_MICROCODE_REVISION;
    wd->state = WD33C9X_STATE_IDLE;
    wd->xfer_phase = (variant == WD33C9X_VARIANT_A) ? 0x00 : 0xff;
    timer_add(&wd->timeout_timer, wd33c9x_selection_timeout_cb, wd, 0);
}

void
wd33c9x_shutdown(wd33c9x_t *wd)
{
    if (!wd)
        return;
    timer_stop(&wd->timeout_timer);
    wd->timeout_pending = 0;
}

void
wd33c9x_reset(wd33c9x_t *wd)
{
    timer_stop(&wd->timeout_timer);
    wd->timeout_pending = 0;

    if (wd->variant == WD33C9X_VARIANT_A) {
        memset(wd->regs, 0x00, sizeof(wd->regs));
        wd->state      = WD33C9X_STATE_IDLE;
        wd->addr       = 0x00;
        wd->cmd        = 0x00;
        wd->own_id     = 0x00;
        wd->cdbsize    = 0x00;
        wd->really_advanced = 0;
        wd->fs_divisor = 2;
        wd->xfer_count = 0;
        wd->data_pos   = 0;
        wd->status     = 0;
        wd->level2     = 0;
        wd->ack_held   = 0;
        wd33c9x_set_tx(wd, WD33C9X_TX_PIO);
        wd33c9x_fifo_reset(wd);
        wd33c9x_csr_reset(wd);
        scsi_bus_update(&wd->scsibus, BUS_ARB);
        wd->scsibus.bus_out = 0;
        wd33c9x_set_irq(wd, 0);
        wd->state = WD33C9X_STATE_FINISHED;
        wd33c9x_csr_push(wd, WD33C9X_CSR_RESET);
        wd33c9x_step(wd);
        return;
    }

    /* MR resets the bus, FIFO and operating mode, but preserves the host
       accessible registers 01h..15h, Source ID bits 0..3 and Command.
       In particular, a reset must not erase the host's CDB, transfer count,
       synchronous settings or target LUN. */
    const uint8_t source = wd->regs[WD33C9X_SOURCE_ID] & 0x0f;
    const uint8_t saved_command = wd->regs[WD33C9X_COMMAND];

    /* CONTROL through DEST_ID stay in regs[] untouched. */
    memset(&wd->regs[WD33C9X_SCSI_STATUS], 0x00,
           WD33C9X_REG_COUNT - WD33C9X_SCSI_STATUS);
    /* DATA and Queue Tag are not in the preserved register list. */
    wd->regs[WD33C9X_SOURCE_ID] = source;
    wd->regs[WD33C9X_COMMAND] = saved_command;
    wd->regs[WD33C9X_OWN_ID] = 0;
    wd->regs[WD33C9X_AUX_STATUS] = 0;
    wd->addr = 0;
    wd->cmd = 0;
    wd->own_id = 0;
    wd->cdbsize = 0;
    wd->really_advanced = 0;
    wd->fs_divisor = 2; /* MR selects the divide-by-two clock path. */
    wd->xfer_count = 0;
    wd->data_pos = 0;
    wd->status = 0;
    wd->level2 = 0;
    wd->ack_held = 0;
    wd->own_id_valid = 0;
    wd->xfer_phase = 0xff;
    wd->state = WD33C9X_STATE_IDLE;
    wd->scsibus.msgout_expected = 0;
    wd33c9x_set_tx(wd, WD33C9X_TX_PIO);
    wd33c9x_fifo_reset(wd);
    wd33c9x_csr_reset(wd);
    scsi_bus_update(&wd->scsibus, BUS_ARB);
    wd->scsibus.bus_out = 0;
    wd33c9x_set_irq(wd, 0);

    /* Reset completes with CSR=00, INT asserted and no internal operation. */
    wd->state = WD33C9X_STATE_FINISHED;
    wd33c9x_csr_push(wd, WD33C9X_CSR_RESET);
    wd33c9x_step(wd);
}

/* The DMA channel is programmed by the host and may not be ready at the
   instant the command is issued, so a FIFO that cannot be drained is not an
   error: keep the bytes and try again on the next register access, which is
   what the host does while it polls the ASR. */
void
wd33c9x_service_dma(wd33c9x_t *wd)
{
    if (wd->state != WD33C9X_STATE_TRANSFER)
        return;

    if (wd->tx_mode == WD33C9X_TX_PIO)
        return;

    switch (wd->scsibus.bus_out & SCSI_PHASE_MESSAGE_IN) {
        case SCSI_PHASE_DATA_IN:
            wd33c9x_dma_in(wd);
            break;

        case SCSI_PHASE_DATA_OUT:
            wd33c9x_dma_out(wd);
            break;

        default:
            break;
    }
}

uint8_t
wd33c9x_port_read(wd33c9x_t *wd, uint16_t off)
{
    /* The host polls the status register while a command runs, so use each
       access as an extra chance to feed the DMA channel: the timer alone
       can be stopped by the bus engine going idle. */
    wd33c9x_service_dma(wd);

    switch (wd->iface) {
        case WD33C9X_IFACE_DIRECT:
            return wd33c9x_reg_read(wd, (uint8_t) off);

        case WD33C9X_IFACE_INDIRECT:
        case WD33C9X_IFACE_INDIRECT_SEPARATE:
        default:
            if (off == 0)
                return wd->regs[WD33C9X_AUX_STATUS];
            return wd33c9x_reg_read(wd, wd->addr);
    }
}

void
wd33c9x_port_write(wd33c9x_t *wd, uint16_t off, uint8_t val)
{
    switch (wd->iface) {
        case WD33C9X_IFACE_DIRECT:
            wd33c9x_reg_write(wd, (uint8_t) off, val);
            break;

        case WD33C9X_IFACE_INDIRECT:
        case WD33C9X_IFACE_INDIRECT_SEPARATE:
        default:
            if (off == 0)
                wd->addr = val & (WD33C9X_REG_COUNT - 1);
            else
                wd33c9x_reg_write(wd, wd->addr, val);
            break;
    }
}
