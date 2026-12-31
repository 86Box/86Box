/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM PC
 *          systems and compatibles from 1981 through recent system designs.
 *
 *          Shared WD33C93 controller model.  Register names and behaviour
 *          follow the Western Digital WD33C93/33C93A/33C93B manuals; the
 *          A-compatible variant preserves the legacy WD33C93A behavior.
 *
 * Authors: WNT50, <wnt2195@gmail.com>
 *
 *          Copyright 2026 WNT50.
 */
#ifndef EMU_SCSI_WD33C9X_H
#define EMU_SCSI_WD33C9X_H

#include <stdint.h>
#include <86box/scsi_device.h>
#include <86box/timer.h>

/* Indirect register addresses. */
enum {
    WD33C9X_OWN_ID             = 0x00, /* read: latched ID; write: configuration */
    WD33C9X_CONTROL            = 0x01,
    WD33C9X_TIMEOUT            = 0x02,
    WD33C9X_CDB1               = 0x03,
    WD33C9X_CDB2               = 0x04,
    WD33C9X_CDB3               = 0x05,
    WD33C9X_CDB4               = 0x06,
    WD33C9X_CDB5               = 0x07,
    WD33C9X_CDB6               = 0x08,
    WD33C9X_CDB7               = 0x09,
    WD33C9X_CDB8               = 0x0a,
    WD33C9X_CDB9               = 0x0b,
    WD33C9X_CDB10              = 0x0c,
    WD33C9X_CDB11              = 0x0d,
    WD33C9X_CDB12              = 0x0e,
    WD33C9X_TARGET_LUN         = 0x0f,
    WD33C9X_COMMAND_PHASE      = 0x10,
    WD33C9X_SYNC_TRANSFER      = 0x11,
    WD33C9X_TRANSFER_COUNT_MSB = 0x12,
    WD33C9X_TRANSFER_COUNT_MID = 0x13,
    WD33C9X_TRANSFER_COUNT_LSB = 0x14,
    WD33C9X_DEST_ID            = 0x15,
    WD33C9X_SOURCE_ID          = 0x16,
    WD33C9X_SCSI_STATUS        = 0x17, /* CSR */
    WD33C9X_COMMAND            = 0x18,
    WD33C9X_DATA               = 0x19,
    WD33C9X_QUEUE_TAG          = 0x1a, /* B: read/write, second tag byte */
    WD33C9X_AUX_STATUS         = 0x1f, /* ASR */
    WD33C9X_REG_COUNT          = 0x20
};

/* Own ID register (written through address 0). */
#define WD33C9X_OWN_ID_MASK       0x07
#define WD33C9X_OWN_ID_EAF        0x08 /* Enable Advanced Features (A and B) */
#define WD33C9X_OWN_ID_EHP        0x10 /* Enable Host Parity checking */
#define WD33C9X_OWN_ID_RAF        0x20 /* Really Advanced Features (B only) */
#define WD33C9X_OWN_ID_FS         0xc0 /* Input clock / divisor selection */
#define WD33C9X_OWN_ID_CDB_SIZE   0x0f /* EAF unknown-group length; also EAF bit on write */

/* Control register.  DM bits are 7:5; encodings other than these are reserved. */
#define WD33C9X_CONTROL_HSP        0x01
#define WD33C9X_CONTROL_HA         0x02
#define WD33C9X_CONTROL_IDI        0x04
#define WD33C9X_CONTROL_EDI        0x08
#define WD33C9X_CONTROL_HHP        0x10
#define WD33C9X_CONTROL_DM         0xe0
#define WD33C9X_CONTROL_DM_POLL    0x00 /* 000: polled PIO */
#define WD33C9X_CONTROL_DM_BURST   0x20 /* 001: burst / demand-mode DMA */
#define WD33C9X_CONTROL_DM_BUS     0x40 /* 010: WD-bus direct buffer access */
#define WD33C9X_CONTROL_DM_SINGLE  0x80 /* 100: single-byte DMA */

/* Target LUN / identification. */
#define WD33C9X_LUN_MASK   0x07
#define WD33C9X_LUN_TRN    0x20 /* Target Routine / LUNTAR Identify */
#define WD33C9X_LUN_DOK    0x40 /* Disconnect OK; affects ER Identify */
#define WD33C9X_LUN_TLV    0x80 /* Target LUN Valid / received Identify valid */

/* Destination ID. */
#define WD33C9X_DEST_MASK  0x07
#define WD33C9X_DEST_TG    0x18 /* 01 simple, 10 head, 11 ordered */
#define WD33C9X_DEST_TG_SHIFT 3
#define WD33C9X_DEST_DF    0x20
#define WD33C9X_DEST_DPD   0x40
#define WD33C9X_DEST_SCC   0x80

/* Source ID. */
#define WD33C9X_SRC_MASK   0x07
#define WD33C9X_SRC_SIV    0x08
#define WD33C9X_SRC_DSP    0x20
#define WD33C9X_SRC_ES     0x40
#define WD33C9X_SRC_ER     0x80

/* Synchronous Transfer register 0x11. */
#define WD33C9X_SYNC_OFFSET_MASK 0x0f
#define WD33C9X_SYNC_TP_MASK     0x70
#define WD33C9X_SYNC_TP_SHIFT    4
#define WD33C9X_SYNC_FSS         0x80

/* Queue-tag messages and the second byte held in register 0x1a. */
#define WD33C9X_MSG_SIMPLE_QUEUE_TAG  0x20
#define WD33C9X_MSG_HEAD_QUEUE_TAG    0x21
#define WD33C9X_MSG_ORDERED_QUEUE_TAG 0x22

/* Auxiliary Status Register. */
#define WD33C9X_ASR_DBR   0x01 /* Data Buffer Ready (direction dependent) */
#define WD33C9X_ASR_PE    0x02 /* incoming SCSI parity error */
#define WD33C9X_ASR_FFE   0x04 /* FIFO full (read) / empty (write), with DBR */
#define WD33C9X_ASR_CIP   0x10
#define WD33C9X_ASR_BSY   0x20
#define WD33C9X_ASR_LCI   0x40 /* output only; writes ignored */
#define WD33C9X_ASR_INT   0x80 /* output only; writes ignored */

/* SCSI Status Register (CSR) values. Completion/phase and service-required
   codes carry the MCI phase in bits 2:0; 0x80..0x87 are distinct events. */
#define WD33C9X_CSR_RESET                   0x00
#define WD33C9X_CSR_RESET_EAF               0x01
#define WD33C9X_CSR_RESELECT_SUCCESS        0x10
#define WD33C9X_CSR_SELECT_SUCCESS          0x11
#define WD33C9X_CSR_COMMAND_SUCCESS         0x13
#define WD33C9X_CSR_COMMAND_SUCCESS_ATN     0x14
#define WD33C9X_CSR_TRANSLATE_SUCCESS       0x15
#define WD33C9X_CSR_SELECT_TRANSFER_SUCCESS 0x16
#define WD33C9X_CSR_TRANSFER_SUCCESS        0x18 /* base; OR phase code */
#define WD33C9X_CSR_TI_MSGIN_PAUSED         0x20
#define WD33C9X_CSR_SAVE_DATA_POINTER       0x21
#define WD33C9X_CSR_ABORTED_SELECT          0x22
#define WD33C9X_CSR_ABORTED_COMMAND         0x23
#define WD33C9X_CSR_ABORTED_ATN             0x24
#define WD33C9X_CSR_PROTOCOL_ERROR          0x25 /* B RAF data integrity check */
#define WD33C9X_CSR_TAG_MISMATCH            0x26
#define WD33C9X_CSR_RESELECTION_MISMATCH    0x27
#define WD33C9X_CSR_LEGACY_ABORT            0x28 /* A-compatible mode ABORT result */
#define WD33C9X_CSR_INVALID_COMMAND         0x40
#define WD33C9X_CSR_UNEXPECTED_DISCONNECT   0x41
#define WD33C9X_CSR_SELECTION_TIMEOUT       0x42
#define WD33C9X_CSR_PARITY_ERROR            0x43
#define WD33C9X_CSR_PARITY_ERROR_ATN        0x44
#define WD33C9X_CSR_TRANSLATE_ERROR         0x45
#define WD33C9X_CSR_WRONG_BUS_ID            0x46
#define WD33C9X_CSR_STATUS_PARITY_ERROR     0x47
#define WD33C9X_CSR_UNEXPECTED_PHASE        0x48 /* base; OR phase code */
#define WD33C9X_CSR_RESELECTED              0x80 /* non-advanced reselect */
#define WD33C9X_CSR_ADVANCED_RESELECTED     0x81
#define WD33C9X_CSR_DISCONNECT              0x85 /* proper disconnect / RAF glitch */
#define WD33C9X_CSR_WFSR_UNKNOWN_GROUP      0x87
#define WD33C9X_CSR_SERVICE_REQUIRED        0x88 /* base; OR MCI phase code (88h..8Fh) */

/* MCI phase codes (low three bits of 0x18 / 0x48 / 0x80 related CSRs). */
#define WD33C9X_CSR_MCI_MASK      0x07
#define WD33C9X_MCI_DATA_OUT      0x00
#define WD33C9X_MCI_DATA_IN       0x01
#define WD33C9X_MCI_COMMAND       0x02
#define WD33C9X_MCI_STATUS        0x03
#define WD33C9X_MCI_INFO_OUT      0x04
#define WD33C9X_MCI_INFO_IN       0x05
#define WD33C9X_MCI_MESSAGE_OUT   0x06
#define WD33C9X_MCI_MESSAGE_IN    0x07

/* Command register; bit 7 is Single Byte Transfer. Transfer Pad (0x21) was
   withdrawn on the WD33C93B but remains available in A-compatible mode. */
#define WD33C9X_CMD_MASK                    0x7f
#define WD33C9X_CMD_RESET                   0x00
#define WD33C9X_CMD_ABORT                   0x01
#define WD33C9X_CMD_ASSERT_ATN              0x02
#define WD33C9X_CMD_NEGATE_ACK              0x03
#define WD33C9X_CMD_DISCONNECT              0x04
#define WD33C9X_CMD_RESELECT                0x05
#define WD33C9X_CMD_SELECT_ATN              0x06
#define WD33C9X_CMD_SELECT                  0x07
#define WD33C9X_CMD_SELECT_ATN_TRANSFER     0x08
#define WD33C9X_CMD_SELECT_TRANSFER         0x09
#define WD33C9X_CMD_RESELECT_RECEIVE        0x0a
#define WD33C9X_CMD_RESELECT_SEND           0x0b
#define WD33C9X_CMD_WAIT_SELECT_RECEIVE     0x0c
#define WD33C9X_CMD_SEND_STATUS_COMPLETE    0x0d
#define WD33C9X_CMD_SEND_DISCONNECT         0x0e
#define WD33C9X_CMD_SET_IDI                 0x0f
#define WD33C9X_CMD_RECEIVE_COMMAND         0x10
#define WD33C9X_CMD_RECEIVE_DATA            0x11
#define WD33C9X_CMD_RECEIVE_MESSAGE_OUT     0x12
#define WD33C9X_CMD_RECEIVE_UNSPEC_INFO_OUT 0x13
#define WD33C9X_CMD_SEND_STATUS             0x14
#define WD33C9X_CMD_SEND_DATA               0x15
#define WD33C9X_CMD_SEND_MESSAGE_IN         0x16
#define WD33C9X_CMD_SEND_UNSPEC_INFO_IN     0x17
#define WD33C9X_CMD_TRANSLATE_ADDRESS       0x18
#define WD33C9X_CMD_TRANSFER_INFO           0x20
#define WD33C9X_CMD_TRANSFER_PAD            0x21 /* A-compatible mode only */
#define WD33C9X_CMD_SBT                     0x80

/* Command Phase register. */
#define WD33C9X_PHASE_ZERO                    0x00
#define WD33C9X_PHASE_SELECTED                0x10
#define WD33C9X_PHASE_IDENTIFY                0x20
#define WD33C9X_PHASE_TAG_SENT                0x21
#define WD33C9X_PHASE_TAG_ID_SENT             0x22
#define WD33C9X_PHASE_CDB_BYTES_0             0x30
#define WD33C9X_PHASE_CDB_BYTES_12            0x3c
#define WD33C9X_PHASE_SAVE_DATA_POINTERS      0x41
#define WD33C9X_PHASE_DISCONNECT              0x42
#define WD33C9X_PHASE_DISCONNECTED            0x43
#define WD33C9X_PHASE_RESELECTED              0x44
#define WD33C9X_PHASE_IDENTIFY_RECV           0x45
#define WD33C9X_PHASE_TRANSFER_COUNT          0x46
#define WD33C9X_PHASE_RECEIVE_STATUS          0x47
#define WD33C9X_PHASE_STATUS_RECEIVED         0x50
#define WD33C9X_PHASE_COMMAND_COMPLETE        0x60
#define WD33C9X_PHASE_RESELECT_TAG_EXPECTED   0x70
#define WD33C9X_PHASE_RESELECT_TAG_FIRST      0x71

enum { WD33C9X_IFACE_DIRECT = 0, WD33C9X_IFACE_INDIRECT, WD33C9X_IFACE_INDIRECT_SEPARATE };
enum { WD33C9X_TX_PIO = 0, WD33C9X_TX_DMA_IN, WD33C9X_TX_DMA_OUT };
enum { WD33C9X_STATE_IDLE = 0, WD33C9X_STATE_TRANSFER, WD33C9X_STATE_FINISHED };

#define WD33C9X_CSR_SIZE  8
#define WD33C9X_FIFO_SIZE 12
/* The manual does not publish the revision number. This is a model constant,
   not a value read from silicon. It is software-visible in latched RAF mode. */
#define WD33C9X_MODEL_MICROCODE_REVISION 0x01

typedef enum {
    WD33C9X_VARIANT_A = 0, /* legacy WD33C93A-compatible behavior */
    WD33C9X_VARIANT_B      /* full WD33C93B model */
} wd33c9x_variant_t;

typedef struct wd33c9x_t {
    uint8_t regs[WD33C9X_REG_COUNT];
    uint8_t addr;
    uint8_t iface;

    uint8_t cdbsize;          /* configuration written to address 0 */
    uint8_t own_id;           /* configuration latched by soft RESET */

    uint8_t fifo[12];
    uint8_t fifo_r, fifo_w, fifo_cnt;
    uint8_t csr_queue[8];
    uint8_t csr_r, csr_w, csr_cnt;

    uint8_t cmd, state, tx_mode, status, level2, ack_held;
    uint8_t own_id_valid, xfer_phase;
    uint32_t xfer_count, data_pos;
    uint8_t bus;

    /* Set by a board whose software depends on the data sheet's
       Select-And-Transfer: polled data goes through the data register, a
       target that ends early gives an unexpected phase interrupt, the
       command can be resumed after one, and a disconnect interrupt follows
       the end of the command. */
    uint8_t full_select;

    /* B-specific latched configuration and clock. */
    uint32_t clock_hz;
    uint8_t revision;
    uint8_t fs_divisor;      /* 2,3,4; zero for the undefined FS=11 encoding */
    uint8_t really_advanced; /* RAF was latched by the last soft reset */
    wd33c9x_variant_t variant;

    /* SELECT timeout timer, armed from Timeout Period Register 02h. */
    pc_timer_t timeout_timer;
    uint8_t    timeout_pending;

    void *priv;
    void (*irq_ena)(void *priv, int state);
    int (*dma_enabled)(void *priv);
    int (*dma_read)(void *priv, uint8_t *val);
    int (*dma_write)(void *priv, uint8_t val);

    /* Transfer pacing. The board's timer grants a burst of bytes once the time
       they take has passed, and the chip moves only granted bytes, so a register
       access cannot make a transfer run ahead of time. */
    double   pace_byte_us;  /* time per byte; 0 = no pacing */
    double   pace_burst_us; /* length of a burst */
    double   pace_start_us; /* least time before the first burst */
    uint32_t pace_granted;  /* bytes the chip may still move */
    uint8_t  pace_started;  /* the target's own delay has been counted */

    scsi_bus_t scsibus;
} wd33c9x_t;

/* Deterministic bus-fault injection. A protocol violation is reported as
   CSR 0x25 only in latched RAF mode; A-compatible mode ignores it. */
enum {
    WD33C9X_FAULT_PROTOCOL = 1 /* REQ/ACK-quality fault during active data */
};
int wd33c9x_wire_fault(wd33c9x_t *wd, unsigned int fault);

/* Board interface. wd33c9x_init establishes the cold state; the caller then
   installs callbacks. wd33c9x_reset is the software-visible power-on reset. */
void    wd33c9x_init(wd33c9x_t *wd, uint32_t clock_hz);
void    wd33c9x_init_variant(wd33c9x_t *wd, wd33c9x_variant_t variant, uint32_t clock_hz);
void    wd33c9x_set_clock_hz(wd33c9x_t *wd, uint32_t clock_hz);
uint8_t wd33c9x_port_read(wd33c9x_t *wd, uint16_t off);
void    wd33c9x_port_write(wd33c9x_t *wd, uint16_t off, uint8_t val);
void    wd33c9x_service_dma(wd33c9x_t *wd);
void    wd33c9x_reset(wd33c9x_t *wd);
void    wd33c9x_shutdown(wd33c9x_t *wd);

/* B extras exposed as pure queries for the board, diagnostics and tests. */
int      wd33c9x_really_advanced(const wd33c9x_t *wd);
int      wd33c9x_sync_active(const wd33c9x_t *wd);
int      wd33c9x_fast_sync_active(const wd33c9x_t *wd);
uint64_t wd33c9x_transfer_cycle_ps(const wd33c9x_t *wd);
uint32_t wd33c9x_transfer_period_cycles(const wd33c9x_t *wd);
uint64_t wd33c9x_transfer_byte_ps(const wd33c9x_t *wd);
uint32_t wd33c9x_transfer_rate_kbps(const wd33c9x_t *wd);
uint8_t  wd33c9x_queue_tag_message(const wd33c9x_t *wd);
int      wd33c9x_tag_matches(const wd33c9x_t *wd, uint8_t tag);
uint8_t  wd33c9x_expected_identify(const wd33c9x_t *wd);

/* For the board: set the pacing up, get the time in microseconds until the first
   or the next burst, and grant that burst. */
void   wd33c9x_pace_init(wd33c9x_t *wd, double byte_us, double burst_us, double start_us);
double wd33c9x_pace_start(wd33c9x_t *wd);
double wd33c9x_pace_next(wd33c9x_t *wd);
void   wd33c9x_pace_grant(wd33c9x_t *wd);

#endif /* EMU_SCSI_WD33C9X_H */
