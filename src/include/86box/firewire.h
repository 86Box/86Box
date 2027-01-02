/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for IEEE 1394 (FireWire) Open Host Controller
 *          Interface (OHCI) 1.1 host controllers and devices.
 *
 *          Written from:
 *          - 1394 Open Host Controller Interface Specification, Release 1.1,
 *            January 6, 2000 ("OHCI 1.1").
 *          - IEEE Std 1394-1995 / IEEE Std 1394a-2000.
 *          - ANSI NCITS 325-1998, Serial Bus Protocol 2 (SBP-2).
 *
 * Authors: Cacodemon345
 *
 *          Copyright 2027 Cacodemon345.
 */
#ifndef EMU_FIREWIRE_H
#define EMU_FIREWIRE_H

#ifdef __cplusplus
extern "C" {
#endif

#define FW_OHCI_MMIO_SIZE       0x800
#define FW_MAX_DEVICES          16
#define FW_MAX_PORTS            3
#define FW_ISO_CTX_COUNT        8

/* IEEE 1394 asynchronous & PHY transaction codes (OHCI 1.1 Table 3-5). */
#define FW_TCODE_WRITEQ         0x0
#define FW_TCODE_WRITEB         0x1
#define FW_TCODE_WRITERESP      0x2
#define FW_TCODE_READQ          0x4
#define FW_TCODE_READB          0x5
#define FW_TCODE_READQRESP      0x6
#define FW_TCODE_READBRESP      0x7
#define FW_TCODE_CYCLESTART     0x8
#define FW_TCODE_LOCK           0x9
#define FW_TCODE_STREAM         0xA
#define FW_TCODE_LOCKRESP       0xB
#define FW_TCODE_PHY            0xE

/* IEEE 1394 response codes. */
#define FW_RCODE_COMPLETE       0x0
#define FW_RCODE_CONFLICT       0x4
#define FW_RCODE_DATA_ERROR     0x5
#define FW_RCODE_TYPE_ERROR     0x6
#define FW_RCODE_ADDRESS_ERROR  0x7

/* OHCI 1.1 event and acknowledge codes (Table 3-2). */
#define FW_EVT_NO_STATUS        0x00
#define FW_EVT_LONG_PACKET      0x02
#define FW_EVT_MISSING_ACK      0x03
#define FW_EVT_UNDERRUN         0x04
#define FW_EVT_OVERRUN          0x05
#define FW_EVT_DESC_READ        0x06
#define FW_EVT_DATA_READ        0x07
#define FW_EVT_DATA_WRITE       0x08
#define FW_EVT_BUS_RESET        0x09
#define FW_EVT_TIMEOUT          0x0A
#define FW_EVT_TCODE_ERR        0x0B
#define FW_EVT_UNKNOWN          0x0E
#define FW_EVT_FLUSHED          0x0F
#define FW_ACK_COMPLETE         0x11
#define FW_ACK_PENDING          0x12
#define FW_ACK_BUSY_X           0x14
#define FW_ACK_BUSY_A           0x15
#define FW_ACK_BUSY_B           0x16
#define FW_ACK_TARDY            0x1B
#define FW_ACK_DATA_ERROR       0x1D
#define FW_ACK_TYPE_ERROR       0x1E

/* IEEE 1394 extended tcodes for lock transactions. */
#define FW_EXT_TCODE_MASK_SWAP     0x0001
#define FW_EXT_TCODE_COMPARE_SWAP  0x0002
#define FW_EXT_TCODE_FETCH_ADD     0x0003
#define FW_EXT_TCODE_LITTLE_ADD    0x0004
#define FW_EXT_TCODE_BOUNDED_ADD   0x0005
#define FW_EXT_TCODE_WRAP_ADD      0x0006

/* OHCI 1.1 register offsets (Table 4-3). */
#define FW_REG_VERSION              0x000
#define FW_REG_GUID_ROM             0x004
#define FW_REG_AT_RETRIES           0x008
#define FW_REG_CSR_DATA             0x00C
#define FW_REG_CSR_COMPARE_DATA     0x010
#define FW_REG_CSR_CONTROL          0x014
#define FW_REG_CONFIG_ROM_HDR       0x018
#define FW_REG_BUS_ID               0x01C
#define FW_REG_BUS_OPTIONS          0x020
#define FW_REG_GUID_HI              0x024
#define FW_REG_GUID_LO              0x028
#define FW_REG_CONFIG_ROM_MAP       0x034
#define FW_REG_POSTED_WRITE_LO      0x038
#define FW_REG_POSTED_WRITE_HI      0x03C
#define FW_REG_VENDOR_ID            0x040
#define FW_REG_HC_CONTROL_SET       0x050
#define FW_REG_HC_CONTROL_CLEAR     0x054
#define FW_REG_SELF_ID_BUFFER       0x064
#define FW_REG_SELF_ID_COUNT        0x068
#define FW_REG_IR_MULTICHAN_HI_SET  0x070
#define FW_REG_IR_MULTICHAN_HI_CLR  0x074
#define FW_REG_IR_MULTICHAN_LO_SET  0x078
#define FW_REG_IR_MULTICHAN_LO_CLR  0x07C
#define FW_REG_INT_EVENT_SET        0x080
#define FW_REG_INT_EVENT_CLEAR      0x084
#define FW_REG_INT_MASK_SET         0x088
#define FW_REG_INT_MASK_CLEAR       0x08C
#define FW_REG_ISO_XMIT_EVENT_SET   0x090
#define FW_REG_ISO_XMIT_EVENT_CLR   0x094
#define FW_REG_ISO_XMIT_MASK_SET    0x098
#define FW_REG_ISO_XMIT_MASK_CLR    0x09C
#define FW_REG_ISO_RECV_EVENT_SET   0x0A0
#define FW_REG_ISO_RECV_EVENT_CLR   0x0A4
#define FW_REG_ISO_RECV_MASK_SET    0x0A8
#define FW_REG_ISO_RECV_MASK_CLR    0x0AC
#define FW_REG_INIT_BW_AVAIL        0x0B0
#define FW_REG_INIT_CH_AVAIL_HI     0x0B4
#define FW_REG_INIT_CH_AVAIL_LO     0x0B8
#define FW_REG_FAIRNESS_CONTROL     0x0DC
#define FW_REG_LINK_CONTROL_SET     0x0E0
#define FW_REG_LINK_CONTROL_CLEAR   0x0E4
#define FW_REG_NODE_ID              0x0E8
#define FW_REG_PHY_CONTROL          0x0EC
#define FW_REG_CYCLE_TIMER          0x0F0
#define FW_REG_ASYNC_REQ_FILT_HI_S  0x100
#define FW_REG_ASYNC_REQ_FILT_HI_C  0x104
#define FW_REG_ASYNC_REQ_FILT_LO_S  0x108
#define FW_REG_ASYNC_REQ_FILT_LO_C  0x10C
#define FW_REG_PHYS_REQ_FILT_HI_S   0x110
#define FW_REG_PHYS_REQ_FILT_HI_C   0x114
#define FW_REG_PHYS_REQ_FILT_LO_S   0x118
#define FW_REG_PHYS_REQ_FILT_LO_C   0x11C
#define FW_REG_PHYS_UPPER_BOUND     0x120

/* Asynchronous DMA context register base offsets. */
#define FW_REG_AT_REQ_BASE          0x180
#define FW_REG_AT_RESP_BASE         0x1A0
#define FW_REG_AR_REQ_BASE          0x1C0
#define FW_REG_AR_RESP_BASE         0x1E0

/* Isochronous DMA context register spaces. */
#define FW_REG_IT_BASE              0x200
#define FW_REG_IT_STRIDE            0x10
#define FW_REG_IR_BASE              0x400
#define FW_REG_IR_STRIDE            0x20

/* Per-context register offsets. */
#define FW_CTX_CTRL_SET             0x00
#define FW_CTX_CTRL_CLEAR           0x04
#define FW_CTX_COMMAND_PTR          0x0C
#define FW_CTX_MATCH                0x10

/* HCControl register bits (OHCI 1.1 Figure 5-14). */
#define FW_HC_BIB_IMAGE_VALID       (1u << 31)
#define FW_HC_NO_BYTE_SWAP_DATA     (1u << 30)
#define FW_HC_ACK_TARDY_ENABLE      (1u << 29)
#define FW_HC_PROGRAM_PHY_ENABLE    (1u << 23)
#define FW_HC_APHY_ENHANCE_ENABLE   (1u << 22)
#define FW_HC_LPS                   (1u << 19)
#define FW_HC_POSTED_WRITE_ENABLE   (1u << 18)
#define FW_HC_LINK_ENABLE           (1u << 17)
#define FW_HC_SOFT_RESET            (1u << 16)

/* LinkControl register bits (OHCI 1.1 Figure 5-19). */
#define FW_LINK_CYCLE_SOURCE        (1u << 22)
#define FW_LINK_CYCLE_MASTER        (1u << 21)
#define FW_LINK_CYCLE_TIMER_EN      (1u << 20)
#define FW_LINK_RCV_PHY_PKT         (1u << 10)
#define FW_LINK_RCV_SELF_ID         (1u << 9)
#define FW_LINK_TAG1_SYNC_LOCK      (1u << 6)

/* NodeID register bits (OHCI 1.1 Figure 5-20). */
#define FW_NODE_ID_VALID            (1u << 31)
#define FW_NODE_ID_ROOT             (1u << 30)
#define FW_NODE_ID_CPS              (1u << 27)
#define FW_NODE_ID_BUS_SHIFT        6
#define FW_NODE_ID_BUS_MASK         0x03FFu
#define FW_NODE_ID_NUM_MASK         0x003Fu

/* PhyControl register bits (OHCI 1.1 Figure 5-21). */
#define FW_PHY_RD_DONE              (1u << 31)
#define FW_PHY_RD_ADDR_SHIFT        24
#define FW_PHY_RD_DATA_SHIFT        16
#define FW_PHY_RD_REG               (1u << 15)
#define FW_PHY_WR_REG               (1u << 14)
#define FW_PHY_REG_ADDR_SHIFT       8
#define FW_PHY_WR_DATA_MASK         0xFFu

/* SelfIDCount register bits (OHCI 1.1 Figure 11-2). */
#define FW_SELF_ID_ERROR            (1u << 31)
#define FW_SELF_ID_GEN_SHIFT        16
#define FW_SELF_ID_GEN_MASK         0xFFu
#define FW_SELF_ID_SIZE_SHIFT       2
#define FW_SELF_ID_SIZE_MASK        0x01FFu

/* CSRControl register bits (OHCI 1.1 Figure 5-6). */
#define FW_CSR_DONE                 (1u << 31)
#define FW_CSR_SEL_MASK             0x03u

/* GUID_ROM register bits (OHCI 1.1 Figure 5-2). */
#define FW_GUID_ROM_ADDR_RESET      (1u << 31)
#define FW_GUID_ROM_RD_START        (1u << 25)
#define FW_GUID_ROM_RD_DATA_SHIFT   16

/* IntEvent / IntMask bits (OHCI 1.1 Tables 6-1 and 6-2). */
#define FW_INT_REQ_TX_COMPLETE      (1u << 0)
#define FW_INT_RESP_TX_COMPLETE     (1u << 1)
#define FW_INT_ARRQ                 (1u << 2)
#define FW_INT_ARRS                 (1u << 3)
#define FW_INT_RQ_PKT               (1u << 4)
#define FW_INT_RS_PKT               (1u << 5)
#define FW_INT_ISOCH_TX             (1u << 6)
#define FW_INT_ISOCH_RX             (1u << 7)
#define FW_INT_POSTED_WRITE_ERR     (1u << 8)
#define FW_INT_LOCK_RESP_ERR        (1u << 9)
#define FW_INT_SELF_ID_COMPLETE2    (1u << 15)
#define FW_INT_SELF_ID_COMPLETE     (1u << 16)
#define FW_INT_BUS_RESET            (1u << 17)
#define FW_INT_REG_ACCESS_FAIL      (1u << 18)
#define FW_INT_PHY                  (1u << 19)
#define FW_INT_CYCLE_SYNCH          (1u << 20)
#define FW_INT_CYCLE_64_SECONDS     (1u << 21)
#define FW_INT_CYCLE_LOST           (1u << 22)
#define FW_INT_CYCLE_INCONSISTENT   (1u << 23)
#define FW_INT_UNRECOVERABLE_ERR    (1u << 24)
#define FW_INT_CYCLE_TOO_LONG       (1u << 25)
#define FW_INT_PHY_REG_RCVD         (1u << 26)
#define FW_INT_ACK_TARDY            (1u << 27)
#define FW_INT_SOFT_INTERRUPT       (1u << 29)
#define FW_INT_VENDOR_SPECIFIC      (1u << 30)
#define FW_INT_MASTER_ENABLE        (1u << 31)

#define FW_INT_WRITABLE_MASK        0x6FFF83FFu
#define FW_INT_EVENT_WRITABLE_MASK  0x6FFF833Fu /* excludes read-only isochTx/isochRx (bits 6..7) */
#define FW_INT_MASK_WRITABLE_MASK   0xEFFF83FFu /* includes isochTx/isochRx + masterIntEnable (bit 31) */

/* ContextControl register bits (OHCI 1.1 Figure 3-1). */
#define FW_CTX_RUN                  (1u << 15)
#define FW_CTX_WAKE                 (1u << 12)
#define FW_CTX_DEAD                 (1u << 11)
#define FW_CTX_ACTIVE               (1u << 10)
#define FW_CTX_SPD_SHIFT            5
#define FW_CTX_SPD_MASK             0x07u
#define FW_CTX_EVENT_MASK           0x1Fu

/* IEEE 1394 CSR offsets. */
#define FW_CSR_BASE                 0xFFFFF0000000ULL
#define FW_CSR_BUS_MANAGER_ID       0xFFFFF000021CULL
#define FW_CSR_BANDWIDTH_AVAILABLE  0xFFFFF0000220ULL
#define FW_CSR_CHANNELS_AVAIL_HI    0xFFFFF0000224ULL
#define FW_CSR_CHANNELS_AVAIL_LO    0xFFFFF0000228ULL
#define FW_CSR_CONFIG_ROM_BASE      0xFFFFF0000400ULL
#define FW_CSR_CONFIG_ROM_END       0xFFFFF0000800ULL

typedef struct fw_ohci_t fw_ohci_t;
typedef struct fw_dev_t  fw_dev_t;

typedef struct fw_dev_ops_t {
    void (*reset)(fw_dev_t *dev);
    void (*bus_reset)(fw_dev_t *dev, uint8_t generation, uint16_t host_node_id, uint16_t dev_node_id);
    int  (*read_quadlet)(fw_dev_t *dev, uint16_t src_id, uint64_t offset, uint32_t *value);
    int  (*read_block)(fw_dev_t *dev, uint16_t src_id, uint64_t offset, uint8_t *buf, uint16_t len);
    int  (*write_quadlet)(fw_dev_t *dev, uint16_t src_id, uint64_t offset, uint32_t value);
    int  (*write_block)(fw_dev_t *dev, uint16_t src_id, uint64_t offset, const uint8_t *buf, uint16_t len);
    int  (*lock)(fw_dev_t *dev, uint16_t src_id, uint64_t offset, uint16_t ext_tcode,
                 const uint8_t *arg, uint16_t arg_len, uint8_t *old_val, uint16_t *resp_len);
} fw_dev_ops_t;

struct fw_dev_t {
    const char         *name;
    const fw_dev_ops_t *ops;
    void               *priv;
    fw_ohci_t          *hc;
    uint8_t             phy_id;
    uint8_t             speed;    /* 0=S100, 1=S200, 2=S400 */
    uint8_t             attached;
};

/* OHCI controller lifecycle and PCI hooks. */
extern fw_ohci_t *fw_ohci_create(uint32_t version, uint32_t vendor_id,
                                 uint32_t guid_hi, uint32_t guid_lo, uint8_t num_ports);
extern void       fw_ohci_destroy(fw_ohci_t *hc);
extern void       fw_ohci_hard_reset(fw_ohci_t *hc);
extern void       fw_ohci_soft_reset(fw_ohci_t *hc);
extern void       fw_ohci_set_irq_handler(fw_ohci_t *hc, void (*fn)(void *priv, int level), void *priv);
extern void       fw_ohci_update_mem_mapping(fw_ohci_t *hc, uint32_t base, int enable);
extern void       fw_ohci_set_bus_master(fw_ohci_t *hc, int enable);
extern void       fw_ohci_set_global_swap(fw_ohci_t *hc, int swap);
extern void       fw_ohci_set_phy_vendor(fw_ohci_t *hc, uint32_t oui, uint32_t product_id);
extern void       fw_ohci_trigger_bus_reset(fw_ohci_t *hc);
extern void       fw_ohci_process_bus_reset(fw_ohci_t *hc);

extern uint32_t   fw_ohci_readl(uint32_t addr, void *priv);
extern void       fw_ohci_writel(uint32_t addr, uint32_t val, void *priv);

/* Pluggable FireWire device API. */
extern int        fw_dev_register(fw_dev_t *dev);
extern void       fw_dev_unregister(fw_dev_t *dev);

/* Host memory / CSR access initiated by remote FireWire devices. */
extern int        fw_host_read(fw_ohci_t *hc, uint16_t src_id, uint64_t offset, uint8_t *buf, uint16_t len);
extern int        fw_host_write(fw_ohci_t *hc, uint16_t src_id, uint64_t offset, const uint8_t *buf, uint16_t len);

/* IEEE 1212 Config ROM CRC-16 (ITU-T polynomial 0x1021). */
extern uint16_t   fw_crc16(const uint32_t *quads, int count);

/* PCI FireWire host controller card registry. */
extern int             firewire_card_type;
extern int             firewire_card_pending;
extern int             firewire_card_get_ndev(void);
extern const device_t *firewire_card_get_device(int card);
extern const char     *firewire_card_get_internal_name(int card);
extern int             firewire_card_get_from_internal_name(const char *s);
extern int             firewire_card_has_bus(int mch);
extern int             firewire_has_bus(int mch);
extern void            firewire_card_reset(void);

/* FireWire Mass Storage (SBP-2) registry. */
extern int             firewire_msd_type;
extern int             firewire_msd_get_ndev(void);
extern const device_t *firewire_msd_get_device(int msd);
extern const char     *firewire_msd_get_internal_name(int msd);
extern int             firewire_msd_get_from_internal_name(const char *s);
extern void            firewire_msd_hard_reset(void);

/* FireWire Windows Kernel Debugger (1394 KD -> WinDbg pipe) registry. */
typedef struct fw_kd_t fw_kd_t;

typedef struct fw_kd_transport_ops_t {
    int    (*poll_connect)(void *ctx); /* returns 1 if connected, 0 if not */
    size_t (*read)(void *ctx, uint8_t *buf, size_t len);
    size_t (*write)(void *ctx, const uint8_t *buf, size_t len);
    void   (*disconnect)(void *ctx);
    void   (*close)(void *ctx);
} fw_kd_transport_ops_t;

extern int             firewire_kd_type;
extern int             firewire_kd_get_ndev(void);
extern const device_t *firewire_kd_get_device(int kd);
extern const char     *firewire_kd_get_internal_name(int kd);
extern int             firewire_kd_get_from_internal_name(const char *s);
extern void            firewire_kd_hard_reset(void);

extern const device_t  fw_ti_tsb12lv22_onboard_device;
extern const device_t  fw_ti_tsb12lv26_device;
extern const device_t  fw_via_vt6306_device;
extern const device_t  firewire_sbp2_device;
extern const device_t  firewire_kd_device;

/* Helpers for unit testing and synchronous stepping. */
extern void            fw_kd_set_transport(fw_kd_t *kd, const fw_kd_transport_ops_t *ops, void *ctx);
extern void            fw_kd_poll_now(fw_kd_t *kd);

#ifdef __cplusplus
}
#endif

#endif /* EMU_FIREWIRE_H */
