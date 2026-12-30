/*
 * VARCem   Virtual ARchaeological Computer EMulator.
 *          An emulator of (mostly) x86-based PC systems and devices,
 *          using the ISA,EISA,VLB,MCA  and PCI system buses, roughly
 *          spanning the era between 1981 and 1995.
 *
 *          Definitions for the network module.
 *
 * Authors: Fred N. van Kempen, <decwiz@yahoo.com>
 *          Marcos Alves
 *
 *          Copyright 2017-2019 Fred N. van Kempen.
 *          Copyright 2026 Marcos Alves.
 *
 *          Redistribution and  use  in source  and binary forms, with
 *          or  without modification, are permitted  provided that the
 *          following conditions are met:
 *
 *          1. Redistributions of  source  code must retain the entire
 *             above notice, this list of conditions and the following
 *             disclaimer.
 *
 *          2. Redistributions in binary form must reproduce the above
 *             copyright  notice,  this list  of  conditions  and  the
 *             following disclaimer in  the documentation and/or other
 *             materials provided with the distribution.
 *
 *          3. Neither the  name of the copyright holder nor the names
 *             of  its  contributors may be used to endorse or promote
 *             products  derived from  this  software without specific
 *             prior written permission.
 *
 * THIS SOFTWARE  IS  PROVIDED BY THE  COPYRIGHT  HOLDERS AND CONTRIBUTORS
 * "AS IS" AND  ANY EXPRESS  OR  IMPLIED  WARRANTIES,  INCLUDING, BUT  NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A
 * PARTICULAR PURPOSE  ARE  DISCLAIMED. IN  NO  EVENT  SHALL THE COPYRIGHT
 * HOLDER OR  CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL,  EXEMPLARY,  OR  CONSEQUENTIAL  DAMAGES  (INCLUDING,  BUT  NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE  GOODS OR SERVICES;  LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED  AND ON  ANY
 * THEORY OF  LIABILITY, WHETHER IN  CONTRACT, STRICT  LIABILITY, OR  TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING  IN ANY  WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */
#ifndef EMU_NETWORK_H
#define EMU_NETWORK_H
#include <stdbool.h>
#include <stdint.h>
#include <86box/thread.h>

/* Network provider types. */
#define NET_TYPE_NONE     0 /* use the null network driver */
#define NET_TYPE_SLIRP    1 /* use the SLiRP port forwarder */
#define NET_TYPE_PCAP     2 /* use the (Win)Pcap API */
#define NET_TYPE_VDE      3 /* use the VDE plug API */
#define NET_TYPE_TAP      4 /* use a linux TAP device */
#define NET_TYPE_NLSWITCH 5 /* use the local switch provider */
#define NET_TYPE_NRSWITCH 6 /* use the remote switch provider */

#define NET_MAX_FRAME  1518
/* Packets moved per transfer batch */
#define NET_QUEUE_LEN      16
/* Queue size must be a power of 2 */
#define NET_QUEUE_CAPACITY 256
#define NET_QUEUE_MASK     (NET_QUEUE_CAPACITY - 1)
#define NET_QUEUE_COUNT    4
#define NET_CARD_MAX       4
/* After the four adapters of the Network settings, a link for each of the
   four PC Card sockets (pcmcia.c's PCMCIA_SOCKETS), so a PC network card has
   its own. */
#define NET_CONF_MAX       (NET_CARD_MAX + 4)
#define NET_HOST_INTF_MAX  64

/* SLiRP port forwarding rules are stored in their own configuration file
   sections, one per (0-based) adapter slot, as "<i>_protocol" ("tcp" or
   "udp"), "<i>_external" and "<i>_internal" (host and guest ports). The
   rule list ends at the first index whose external and internal ports
   are both unset. */
#define NET_SLIRP_FWD_MAX     64
#define NET_SLIRP_FWD_SECTION "SLiRP Port Forwarding #%d"

#define NET_PERIOD_10M     0.8
#define NET_PERIOD_100M    0.08

/* Error buffers for network driver init */
#define NET_DRV_ERRBUF_SIZE 384

enum {
    NET_LINK_DOWN      = (1 << 1),
    NET_LINK_TEMP_DOWN = (1 << 2),
    NET_LINK_10_HD     = (1 << 3),
    NET_LINK_10_FD     = (1 << 4),
    NET_LINK_100_HD    = (1 << 5),
    NET_LINK_100_FD    = (1 << 6),
    NET_LINK_1000_HD   = (1 << 7),
    NET_LINK_1000_FD   = (1 << 8),
};

enum {
    NET_NONE = 0,
    NET_INTERNAL
};

enum {
    NET_QUEUE_RX       = 0,
    NET_QUEUE_TX_VM    = 1,
    NET_QUEUE_TX_HOST  = 2,
    NET_QUEUE_RX_ON_TX = 3
};

typedef struct netcard_conf_t {
    uint16_t device_num;
    int      net_type;
    char     host_dev_name[128];
    uint32_t link_state;
    char     secret[256];
    uint8_t  promisc_mode;
    char     slirp_net[16];
    uint8_t  slirp_8023_rx;
    char     slirp_tftp_path[260];
    char     slirp_bootfile[128];
    char     nrs_hostname[128];
} netcard_conf_t;

extern netcard_conf_t net_cards_conf[NET_CONF_MAX];
extern uint16_t       net_card_current;
extern int            slirp_card_num;

typedef int (*NETRXCB)(void *, uint8_t *, int);
typedef int (*NETSETLINKSTATE)(void *, uint32_t link_state);

typedef struct netpkt {
    uint8_t *data;
    int      len;
} netpkt_t;

typedef struct netqueue_t {
    netpkt_t packets[NET_QUEUE_CAPACITY];
    int      head;
    int      tail;
    uint64_t dropped_full;
} netqueue_t;

typedef struct _netcard_t netcard_t;

typedef struct netdrv_t {
    void (*notify_in)(void *priv);
    void *(*init)(const netcard_t *card, const uint8_t *mac_addr, void *priv, char *netdrv_errbuf);
    void (*close)(void *priv);
    void *priv;
} netdrv_t;

extern const netdrv_t net_pcap_drv;
extern const netdrv_t net_slirp_drv;
extern const netdrv_t net_vde_drv;
extern const netdrv_t net_tap_drv;
extern const netdrv_t net_null_drv;
extern const netdrv_t net_switch_drv;

struct _netcard_t {
    const device_t *device;
    void           *card_drv;
    struct netdrv_t host_drv;
    NETRXCB         rx;
    NETSETLINKSTATE set_link_state;
    netqueue_t      queues[NET_QUEUE_COUNT];
    netpkt_t        queued_pkt;
    mutex_t        *tx_mutex;
    mutex_t        *rx_mutex;
    int             rx_deferred_pending; /* protected by rx_mutex */
    pc_timer_t      timer;
    uint16_t        card_num;
    double          byte_period;
    uint32_t        led_timer;
    uint32_t        led_state;
    uint32_t        link_state;
    /* Effective SLIRP addresses, populated for SLIRP-backed cards. */
    uint32_t        slirp_host_ip;
    uint32_t        slirp_dhcp_ip;
    uint32_t        slirp_dns_ip;
    bool            internal_modem;
    bool            slirp_force_auto_range;
};

typedef struct {
    char device[128];
    char description[128];
} netdev_t;

typedef struct {
    int has_slirp;
    int has_pcap;
    int has_vde;
    int has_tap;
} network_devmap_t;


#define HAS_NOSLIRP_NET(x)  (x.has_pcap || x.has_vde || x.has_tap)

#ifdef __cplusplus
extern "C" {
#endif

/* Global variables. */
extern int              nic_do_log;     // config
extern network_devmap_t network_devmap;
extern int              network_ndev;   // Number of pcap devices
extern network_devmap_t network_devmap; // Bitmap of available network types
extern netdev_t         network_devs[NET_HOST_INTF_MAX];


/* Function prototypes. */
extern void       network_init(void);
extern netcard_t *network_attach(void *card_drv, uint8_t *mac, NETRXCB rx, NETSETLINKSTATE set_link_state);
extern netcard_t *network_attach_modem(void *card_drv, uint8_t *mac, NETRXCB rx);
extern void       netcard_close(netcard_t *card);
extern void       network_close(void);
extern void       network_pre_reset(void);
extern void       network_reset(void);
extern int        network_available(void);
extern void       network_tx(netcard_t *card, uint8_t *, int);

extern int net_pcap_prepare(netdev_t *);
extern int net_vde_prepare(void);
extern int net_tap_prepare(void);


extern void            network_connect(int id, int connect);
extern int             network_is_connected(int id);
extern const uint8_t  *network_get_mac(int id);
extern const char     *network_type_get_internal_name(int net_type);
extern int             network_dev_available(int);
extern int             network_dev_to_id(char *);
extern int             network_card_available(int);
extern int             network_card_has_config(int);
extern int             network_type_has_config(int);
extern const char     *network_card_get_internal_name(int);
extern int             network_card_get_from_internal_name(char *);
#ifdef EMU_DEVICE_H
extern const device_t *network_card_get_from_old_internal_name(char *s);
extern const device_t *network_card_getdevice(int);
#endif

extern int network_tx_pop(netcard_t *card, netpkt_t *out_pkt);
extern int network_tx_popv(netcard_t *card, netpkt_t *pkt_vec, int vec_size);
extern int network_rx_put(netcard_t *card, uint8_t *bufp, int len);
extern int network_rx_on_tx_popv(netcard_t *card, netpkt_t *pkt_vec, int vec_size);
extern int network_rx_on_tx_flush(netcard_t *card);
extern int network_rx_on_tx_put(netcard_t *card, uint8_t *bufp, int len);
extern int network_rx_put_pkt(netcard_t *card, netpkt_t *pkt);
extern int network_rx_on_tx_put_pkt(netcard_t *card, netpkt_t *pkt);

#ifdef EMU_DEVICE_H
/* 3Com Etherlink */
extern const device_t threec501_device;
extern const device_t threec503_device;
extern const device_t threec509b_device;
extern const device_t threec509b_onboard_device;
extern const device_t threec529_mc_device;
extern const device_t threec529_tp_device;
extern const device_t threec592_device;
extern const device_t threec597_device;
extern const device_t threec900b_device;
extern const device_t threec905_device;
extern const device_t threec905_onboard_device;
extern const device_t threec905b_device;
extern const device_t threec905b_onboard_device;

/* Dayna */
extern const device_t daynaport_device;

/* Novell NE2000 and compatibles */
extern const device_t ne1000_device;
extern const device_t ne1000_compat_device;
extern const device_t ne2000_device;
extern const device_t ne2000_compat_device;
extern const device_t ne2000_compat_8bit_device;
extern const device_t ethernext_mc_device;
extern const device_t rtl8019as_pnp_device;
extern const device_t de220p_device;
extern const device_t rtl8029as_device;
extern const device_t lgy98_device;

/* AMD LANCE */
extern const device_t ne2100_novell_device;
extern const device_t lance_vaxmate_device;

/* AMD PCnet */
extern const device_t pcnet_am79c960_device;
extern const device_t pcnet_am79c960_eb_device;
extern const device_t pcnet_am79c960_vlb_device;
extern const device_t pcnet_am79c961_device;
extern const device_t pcnet_am79c961a_device;
extern const device_t pcnet_am79c970a_device;
extern const device_t pcnet_am79c970a_onboard_device;
extern const device_t pcnet_am79c973_device;
extern const device_t pcnet_am79c970_device;
extern const device_t pcnet_am79c971_device;
extern const device_t pcnet_am79c972_device;
extern const device_t pcnet_am79c975_device;
extern const device_t pcnet_am79c973_onboard_device;
extern const device_t pcnet_am79c974_device;

/* Crystal CS8900A */
extern const device_t cs8900a_device;
extern const device_t tseth10_device;

/* LPT */
extern const device_t pe1_device;
extern const device_t pe2_device;
extern const device_t pe3_device;
extern const device_t plip_device;

/* Realtek RTL8139C+ */
extern const device_t rtl8139c_plus_device;
extern const device_t rtl8139c_plus_onboard_device;
extern const device_t rtl8139c_plus_cardbus_device;

/* Intel 8255x */
extern const device_t i82557_device;
extern const device_t i82558_device;
extern const device_t i82557b_onboard_device;
extern const device_t i82558b_onboard_device;
extern const device_t nec_pk_ug_x006_device;
extern const device_t i82559c_onboard_device;
extern const device_t i82559er_onboard_device;

/* DEC Tulip */
extern const device_t dec_tulip_device;
extern const device_t dec_tulip_21140_device;
extern const device_t dec_tulip_21040_device;

/* WD 80x3 */
extern const device_t wd8003e_device;
extern const device_t wd8003eb_device;
extern const device_t wd8013ebt_device;
extern const device_t wd8003eta_device;
extern const device_t wd8003ea_device;
extern const device_t wd8013epa_device;
extern const device_t ibm_ethernet_efd4_device;
extern const device_t ibm_ethernet_efd5_device;
extern const device_t ibm_ethernet_efe5_device;
extern const device_t ibm_lana_device;

/* National Semiconductor */
extern const device_t dp83815_device;
extern const device_t dp83815_onboard_device;

/* VIA Rhine */
extern const device_t via_vt86c100a_device;
extern const device_t via_vt6102_device;
extern const device_t via_vt6105_device;
extern const device_t via_vt6105m_device;

#endif

#ifdef __cplusplus
}
#endif

#endif /*EMU_NETWORK_H*/
