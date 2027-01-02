/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          FireWire Windows Kernel Debugger (kd1394.dll) host bridge.
 *          Discovers DEBUG_1394_CONFIG in the guest's IEEE 1212 Config ROM
 *          over OHCI physical DMA and translates the shared-memory send and
 *          receive packet buffers to/from the serial KD (kdcom) wire protocol
 *          over a Windows named pipe (or POSIX FIFO/PTY), allowing WinDbg/KD
 *          to attach with:
 *
 *            windbg -k com:pipe,port=\\.\pipe\1394KDPipe,resets=0,reconnect
 *            kd     -k com:pipe,port=\\.\pipe\1394KDPipe,resets=0,reconnect
 *
 *          All guest memory accesses run on the emulation thread via a
 *          pc_timer_t and fw_host_read()/fw_host_write().
 *
 * Authors: Cacodemon345
 *
 *          Copyright 2027 Cacodemon345.
 */
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#ifdef _WIN32
#    define WIN32_LEAN_AND_MEAN
#    include <windows.h>
#else
#    include <errno.h>
#    include <fcntl.h>
#    include <sys/stat.h>
#    include <unistd.h>
#endif
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/firewire.h>
#include <86box/plat.h>
#include <86box/plat_unused.h>
#include <86box/timer.h>

/* 1394 KD shared-memory protocol constants. */
#define KD1394_MAJOR_VERSION    1u
#define KD1394_MINOR_VERSION    0u
#define KD1394_CONFIG_TAG       0xBABABABAu
#define KD1394_MAX_PACKET_SIZE  4000u
#define KD1394_STATUS_SUCCESS   0x00000000u
#define KD1394_STATUS_PENDING   0x00000103u
#define KD1394_CROM_KEY         0x1Eu

/* DEBUG_1394_CONFIG offsets (32 bytes, little-endian). */
#define KD1394_CFG_SIZE         32u
#define KD1394_CFG_TAG          0x00u
#define KD1394_CFG_MAJOR        0x04u
#define KD1394_CFG_MINOR        0x06u
#define KD1394_CFG_ID           0x08u
#define KD1394_CFG_BUS_PRESENT  0x0Cu
#define KD1394_CFG_SEND_LO      0x10u
#define KD1394_CFG_SEND_HI      0x14u
#define KD1394_CFG_RECV_LO      0x18u
#define KD1394_CFG_RECV_HI      0x1Cu

/* DEBUG_1394_SEND_PACKET offsets (little-endian). */
#define KD1394_SEND_STATUS      0x0000u
#define KD1394_SEND_HEADER      0x0004u
#define KD1394_SEND_LENGTH      0x0014u
#define KD1394_SEND_PACKET      0x0018u

/* DEBUG_1394_RECEIVE_PACKET offsets (little-endian). */
#define KD1394_RECV_STATUS      0x0000u
#define KD1394_RECV_LENGTH      0x0004u
#define KD1394_RECV_PACKET      0x0008u

/* Serial KD (kdcom) wire protocol constants. */
#define KD_HEADER_SIZE          16u
#define KD_FRAME_MAX_SIZE       (KD_HEADER_SIZE + KD1394_MAX_PACKET_SIZE + 1u)
#define KD_INITIAL_PACKET_ID    0x80800000u
#define KD_SYNC_PACKET_ID       0x00000800u
#define KD_PACKET_LEADER        0x30303030u
#define KD_CONTROL_LEADER       0x69696969u
#define KD_PACKET_LEADER_BYTE   0x30u
#define KD_CONTROL_LEADER_BYTE  0x69u
#define KD_BREAKIN_BYTE         0x62u
#define KD_TRAILING_BYTE        0xAAu

#define KD_PKT_ACKNOWLEDGE      4u
#define KD_PKT_RESEND           5u
#define KD_PKT_RESET            6u
#define KD_PKT_MAX              12u

#define KD_PIPE_TX_BUF_SIZE     8192u
#define KD_PIPE_RX_CHUNK        2048u
#define KD_PIPE_RX_BUDGET       (64u * 1024u)
#define KD_ACK_TIMEOUT_MS       500u
#define KD_MAX_TX_RETRIES       5u
#define KD_RECONNECT_MS         500u

#define KD_POLL_ACTIVE_US       250.0
#define KD_POLL_IDLE_US         5000.0

#define KD_ROM_QUADS            64

enum {
    FW_KD_PIPE_AUTO   = 0,
    FW_KD_PIPE_SERVER = 1,
    FW_KD_PIPE_CLIENT = 2
};

enum {
    RX_HUNT_LEADER = 0,
    RX_HEADER,
    RX_PAYLOAD,
    RX_TRAILER
};

typedef struct kd_packet_hdr_t {
    uint32_t packet_leader;
    uint16_t packet_type;
    uint16_t byte_count;
    uint32_t packet_id;
    uint32_t checksum;
} kd_packet_hdr_t;

typedef struct fw_kd_pipe_ctx_t {
    int      mode;
    int      reconnect;
    uint32_t last_connect_attempt;
#ifdef _WIN32
    char   path[257];
    HANDLE handle;
    int    server;
    int    connected;
#else
    char  *path_in;
    char  *path_out;
    size_t path_len;
    int    fd_in;
    int    fd_out;
    int    direction;
#endif
} fw_kd_pipe_ctx_t;

struct fw_kd_t {
    fw_dev_t fw;
    uint32_t rom[KD_ROM_QUADS];
    int      rom_quads;

    uint16_t host_node_id;
    uint16_t dev_node_id;
    uint8_t  generation;

    int      channel;
    uint8_t  need_probe;
    uint8_t  target_attached;
    uint64_t config_addr;
    uint64_t send_addr;
    uint64_t recv_addr;

    const fw_kd_transport_ops_t *transport;
    void                        *transport_ctx;
    int                          owns_transport;
    fw_kd_pipe_ctx_t             pipe;
    uint8_t                      was_connected;

    /* Serial KD sequencing and ACK state. */
    uint32_t next_tx_id;
    uint32_t expected_rx_id;
    uint8_t  waiting_for_ack;
    uint8_t  last_tx_valid;
    uint8_t  tx_retries;
    uint32_t ack_sent_ticks;
    uint32_t last_tx_len;
    uint8_t  last_tx_buf[KD_FRAME_MAX_SIZE];

    /* Serial KD inbound parser state. */
    uint8_t  rx_state;
    uint8_t  rx_leader_byte;
    uint8_t  rx_leader_cnt;
    uint32_t rx_pos;
    uint32_t rx_expected_end;
    uint8_t  rx_buf[KD_HEADER_SIZE + KD1394_MAX_PACKET_SIZE];

    /* Pending delivery to guest DEBUG_1394_RECEIVE_PACKET. */
    uint8_t  breakin_pending;
    uint8_t  rx_ready;
    uint8_t  rx_deliver_is_synth_resend;
    uint8_t  guest_has_synth_resend;
    uint32_t rx_deliver_len;
    uint8_t  rx_deliver_buf[KD_HEADER_SIZE + KD1394_MAX_PACKET_SIZE];

    /* Non-blocking inbound pipe staging buffer (preserves bytes across backpressure). */
    uint32_t pipe_rx_pos;
    uint32_t pipe_rx_len;
    uint8_t  pipe_rx_buf[KD_PIPE_RX_CHUNK];

    /* Non-blocking outbound pipe drain buffer. */
    uint32_t pipe_tx_pos;
    uint32_t pipe_tx_len;
    uint8_t  pipe_tx_buf[KD_PIPE_TX_BUF_SIZE];

    pc_timer_t poll_timer;
    uint8_t    closing;
};

static inline uint16_t
kd_get_le16(const uint8_t *p)
{
    return (uint16_t) p[0] | ((uint16_t) p[1] << 8);
}

static inline uint32_t
kd_get_le32(const uint8_t *p)
{
    return (uint32_t) p[0] |
           ((uint32_t) p[1] << 8) |
           ((uint32_t) p[2] << 16) |
           ((uint32_t) p[3] << 24);
}

static inline void
kd_put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t) v;
    p[1] = (uint8_t) (v >> 8);
}

static inline void
kd_put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t) v;
    p[1] = (uint8_t) (v >> 8);
    p[2] = (uint8_t) (v >> 16);
    p[3] = (uint8_t) (v >> 24);
}

static inline uint32_t
kd_get_be32(const uint8_t *p)
{
    return ((uint32_t) p[0] << 24) |
           ((uint32_t) p[1] << 16) |
           ((uint32_t) p[2] << 8) |
           (uint32_t) p[3];
}

static inline void
kd_put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t) (v >> 24);
    p[1] = (uint8_t) (v >> 16);
    p[2] = (uint8_t) (v >> 8);
    p[3] = (uint8_t) v;
}

static void
kd_unpack_header(const uint8_t *src, kd_packet_hdr_t *hdr)
{
    hdr->packet_leader = kd_get_le32(src + 0);
    hdr->packet_type   = kd_get_le16(src + 4);
    hdr->byte_count    = kd_get_le16(src + 6);
    hdr->packet_id     = kd_get_le32(src + 8);
    hdr->checksum      = kd_get_le32(src + 12);
}

static void
kd_pack_header(uint8_t *dst, const kd_packet_hdr_t *hdr)
{
    kd_put_le32(dst + 0, hdr->packet_leader);
    kd_put_le16(dst + 4, hdr->packet_type);
    kd_put_le16(dst + 6, hdr->byte_count);
    kd_put_le32(dst + 8, hdr->packet_id);
    kd_put_le32(dst + 12, hdr->checksum);
}

static uint32_t
kd_checksum(const uint8_t *data, uint32_t len)
{
    uint32_t sum = 0;

    for (uint32_t i = 0; i < len; i++)
        sum += data[i];

    return sum;
}

static int
kd_write_text_leaf(uint32_t *dst, const char *text)
{
    int      slen  = (int) strlen(text);
    int      quads = (slen + 3) / 4;
    uint8_t *bytes;

    dst[1] = 0x00000000u; /* minimal ASCII */
    dst[2] = 0x00000000u; /* language ID: English */
    bytes  = (uint8_t *) calloc((size_t) quads * 4u, 1);
    if (bytes == NULL)
        return 0;
    memcpy(bytes, text, (size_t) slen);
    for (int i = 0; i < quads; i++)
        dst[3 + i] = kd_get_be32(bytes + i * 4);
    free(bytes);

    int      body_quads = 2 + quads;
    uint16_t crc        = fw_crc16(&dst[1], body_quads);
    dst[0]              = ((uint32_t) body_quads << 16) | crc;
    return 1 + body_quads;
}

static void
kd_build_config_rom(fw_kd_t *dev)
{
    memset(dev->rom, 0, sizeof(dev->rom));

    /* Bus Info Block (quadlets 1..4). */
    dev->rom[1] = 0x31333934u; /* "1394" */
    dev->rom[2] = 0x00FF8202u; /* cyc_clk_acc=FF, max_rec=8 (512B), max_rom=2, spd=S400 */
    dev->rom[3] = 0x00086B00u; /* GUID Hi */
    dev->rom[4] = 0x4B443133u; /* GUID Lo ("KD13") */
    dev->rom[0] = (0x04u << 24) | (0x04u << 16) | fw_crc16(&dev->rom[1], 4);

    /* Root Directory (4 entries). */
    int root_idx        = 5;
    int pos             = root_idx + 1 + 4;
    int vendor_leaf_idx = pos;
    pos                += kd_write_text_leaf(&dev->rom[vendor_leaf_idx], "86Box");
    int model_leaf_idx  = pos;
    pos                += kd_write_text_leaf(&dev->rom[model_leaf_idx], "86Box 1394 KD Host");

    dev->rom[root_idx + 1] = (0x03u << 24) | 0x00086Bu; /* Vendor ID */
    dev->rom[root_idx + 2] = (0x81u << 24) | (uint32_t) (vendor_leaf_idx - (root_idx + 2));
    dev->rom[root_idx + 3] = (0x0Cu << 24) | 0x0083C0u; /* Node Capabilities */
    dev->rom[root_idx + 4] = (0x81u << 24) | (uint32_t) (model_leaf_idx - (root_idx + 4));
    dev->rom[root_idx]     = (0x04u << 16) | fw_crc16(&dev->rom[root_idx + 1], 4);

    dev->rom_quads = pos;
}

static void
kd_reset_serial_state(fw_kd_t *dev)
{
    dev->next_tx_id      = KD_INITIAL_PACKET_ID;
    dev->expected_rx_id  = KD_INITIAL_PACKET_ID;
    dev->waiting_for_ack = 0;
    dev->last_tx_valid   = 0;
    dev->tx_retries      = 0;
    dev->ack_sent_ticks  = 0;
    dev->last_tx_len     = 0;

    dev->rx_state        = RX_HUNT_LEADER;
    dev->rx_leader_byte  = 0;
    dev->rx_leader_cnt   = 0;
    dev->rx_pos          = 0;
    dev->rx_expected_end = 0;

    dev->breakin_pending            = 0;
    dev->rx_ready                   = 0;
    dev->rx_deliver_is_synth_resend = 0;
    dev->guest_has_synth_resend     = 0;
    dev->rx_deliver_len             = 0;

    dev->pipe_rx_pos     = 0;
    dev->pipe_rx_len     = 0;

    dev->pipe_tx_pos     = 0;
    dev->pipe_tx_len     = 0;
}

/* fw_dev_ops_t callbacks. */
static void
fw_kd_dev_reset(fw_dev_t *fdev)
{
    fw_kd_t *dev = (fw_kd_t *) fdev->priv;

    dev->host_node_id    = 0;
    dev->dev_node_id     = 0;
    dev->generation      = 0;
    dev->need_probe      = 0;
    dev->target_attached = 0;
    dev->config_addr     = 0;
    dev->send_addr       = 0;
    dev->recv_addr       = 0;
    kd_reset_serial_state(dev);
}

static void
fw_kd_dev_bus_reset(fw_dev_t *fdev, uint8_t generation, uint16_t host_node_id, uint16_t dev_node_id)
{
    fw_kd_t *dev = (fw_kd_t *) fdev->priv;

    dev->generation   = generation;
    dev->host_node_id = host_node_id;
    dev->dev_node_id  = dev_node_id;
    dev->need_probe   = 1;
}

static int
fw_kd_dev_read_quadlet(fw_dev_t *fdev, UNUSED(uint16_t src_id), uint64_t offset, uint32_t *value)
{
    fw_kd_t *dev = (fw_kd_t *) fdev->priv;

    if (offset >= FW_CSR_CONFIG_ROM_BASE && offset < FW_CSR_CONFIG_ROM_END) {
        uint32_t idx = (uint32_t) ((offset - FW_CSR_CONFIG_ROM_BASE) >> 2);
        *value       = (idx < (uint32_t) dev->rom_quads) ? dev->rom[idx] : 0u;
        return FW_RCODE_COMPLETE;
    }

    return FW_RCODE_ADDRESS_ERROR;
}

static int
fw_kd_dev_read_block(fw_dev_t *fdev, uint16_t src_id, uint64_t offset, uint8_t *buf, uint16_t len)
{
    fw_kd_t *dev = (fw_kd_t *) fdev->priv;

    if (len == 4) {
        uint32_t q  = 0;
        int      rc = fw_kd_dev_read_quadlet(fdev, src_id, offset, &q);
        kd_put_be32(buf, q);
        return rc;
    }

    if (offset >= FW_CSR_CONFIG_ROM_BASE && offset + len <= FW_CSR_CONFIG_ROM_END) {
        for (uint16_t i = 0; i < len; i += 4) {
            uint32_t idx = (uint32_t) ((offset + i - FW_CSR_CONFIG_ROM_BASE) >> 2);
            uint32_t q   = (idx < (uint32_t) dev->rom_quads) ? dev->rom[idx] : 0u;
            uint8_t  qb[4];
            kd_put_be32(qb, q);
            uint16_t n = (uint16_t) ((len - i < 4) ? (len - i) : 4);
            memcpy(buf + i, qb, n);
        }
        return FW_RCODE_COMPLETE;
    }

    return FW_RCODE_ADDRESS_ERROR;
}

static const fw_dev_ops_t fw_kd_ops = {
    .reset         = fw_kd_dev_reset,
    .bus_reset     = fw_kd_dev_bus_reset,
    .read_quadlet  = fw_kd_dev_read_quadlet,
    .read_block    = fw_kd_dev_read_block,
    .write_quadlet = NULL,
    .write_block   = NULL,
    .lock          = NULL
};

/* Host pipe transport implementation. */
static void
fw_kd_pipe_disconnect(void *ctx)
{
    fw_kd_pipe_ctx_t *p = (fw_kd_pipe_ctx_t *) ctx;

#ifdef _WIN32
    if (p->handle != INVALID_HANDLE_VALUE) {
        if (p->server && p->reconnect) {
            DisconnectNamedPipe(p->handle);
            p->connected = 0;
            ConnectNamedPipe(p->handle, NULL);
        } else {
            CloseHandle(p->handle);
            p->handle    = INVALID_HANDLE_VALUE;
            p->connected = 0;
        }
    } else {
        p->connected = 0;
    }
#else
    if (p->fd_in == p->fd_out && p->fd_in >= 0) {
        close(p->fd_in);
        p->fd_in  = -1;
        p->fd_out = -1;
    } else {
        if (p->fd_in >= 0) {
            close(p->fd_in);
            p->fd_in = -1;
        }
        if (p->fd_out >= 0) {
            close(p->fd_out);
            p->fd_out = -1;
        }
    }
#endif
}

static void
fw_kd_pipe_close(void *ctx)
{
    fw_kd_pipe_ctx_t *p = (fw_kd_pipe_ctx_t *) ctx;

#ifdef _WIN32
    if (p->handle != INVALID_HANDLE_VALUE) {
        if (p->server)
            DisconnectNamedPipe(p->handle);
        CloseHandle(p->handle);
        p->handle = INVALID_HANDLE_VALUE;
    }
    p->connected = 0;
#else
    fw_kd_pipe_disconnect(ctx);
    free(p->path_in);
    free(p->path_out);
    p->path_in  = NULL;
    p->path_out = NULL;
#endif
}

static int
fw_kd_pipe_poll_connect(void *ctx)
{
    fw_kd_pipe_ctx_t *p = (fw_kd_pipe_ctx_t *) ctx;

#ifdef _WIN32
    if (!p->path[0])
        return 0;

    if (p->handle != INVALID_HANDLE_VALUE) {
        if (p->server && !p->connected) {
            if (ConnectNamedPipe(p->handle, NULL)) {
                p->connected = 1;
            } else {
                DWORD err = GetLastError();
                if (err == ERROR_PIPE_CONNECTED)
                    p->connected = 1;
                else if (err != ERROR_PIPE_LISTENING) {
                    CloseHandle(p->handle);
                    p->handle    = INVALID_HANDLE_VALUE;
                    p->connected = 0;
                }
            }
        }
        if (p->connected) {
            DWORD avail = 0;
            if (!PeekNamedPipe(p->handle, NULL, 0, NULL, &avail, NULL)) {
                DWORD err = GetLastError();
                if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED ||
                    err == ERROR_NO_DATA || err == ERROR_BAD_PIPE) {
                    fw_kd_pipe_disconnect(ctx);
                    return 0;
                }
            }
            return 1;
        }
        return 0;
    }

    uint32_t now = plat_get_ticks();
    if (p->last_connect_attempt != 0 && (now - p->last_connect_attempt) < KD_RECONNECT_MS)
        return 0;
    p->last_connect_attempt = now ? now : 1u;

    if (p->mode != FW_KD_PIPE_CLIENT) {
        HANDLE h = CreateNamedPipeA(p->path,
                                    PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                    PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_NOWAIT,
                                    1, 65536, 65536, NMPWAIT_USE_DEFAULT_WAIT, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            p->handle    = h;
            p->server    = 1;
            p->connected = 0;
            if (ConnectNamedPipe(h, NULL) || GetLastError() == ERROR_PIPE_CONNECTED) {
                p->connected = 1;
                return 1;
            }
            return 0;
        }
        if (p->mode == FW_KD_PIPE_SERVER)
            return 0;
    }

    HANDLE h = CreateFileA(p->path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD mode = PIPE_READMODE_BYTE | PIPE_NOWAIT;
        SetNamedPipeHandleState(h, &mode, NULL, NULL);
        p->handle    = h;
        p->server    = 0;
        p->connected = 1;
        return 1;
    }
    return 0;
#else
    if (!(p->path_in && p->path_in[0]) && !(p->path_out && p->path_out[0]))
        return 0;

    if (p->fd_in >= 0 && p->fd_out >= 0)
        return 1;

    uint32_t now = plat_get_ticks();
    if (p->last_connect_attempt != 0 && (now - p->last_connect_attempt) < KD_RECONNECT_MS)
        return 0;
    p->last_connect_attempt = now ? now : 1u;

    /* Try opening as a PTY / character device first unless strictly Server. */
    if (p->mode != FW_KD_PIPE_SERVER && p->fd_in < 0 && p->fd_out < 0 && p->path_out != NULL) {
        char prev                 = p->path_out[p->path_len];
        p->path_out[p->path_len]  = '\0';
        struct stat st;
        if (!stat(p->path_out, &st) && S_ISCHR(st.st_mode)) {
            int fd = open(p->path_out, O_RDWR | O_NONBLOCK);
            p->path_out[p->path_len] = prev;
            if (fd >= 0) {
                p->fd_in  = fd;
                p->fd_out = fd;
                return 1;
            }
        } else {
            p->path_out[p->path_len] = prev;
        }
    }

    int out_test_fd = -1;
    if (p->mode == FW_KD_PIPE_SERVER) {
        p->direction = 0;
    } else if (p->mode == FW_KD_PIPE_CLIENT) {
        p->direction = 1;
    } else if (p->fd_in < 0 && p->fd_out < 0) {
        out_test_fd  = open(p->path_in, O_WRONLY | O_NONBLOCK);
        p->direction = (out_test_fd >= 0);
    }

    for (int i = 0; i <= 1; i++) {
        int        *target = (i == 0) ? &p->fd_out : &p->fd_in;
        const char *path   = ((i ^ p->direction) == 0) ? p->path_out : p->path_in;
        if (*target >= 0 || path == NULL)
            continue;

        if (i == 0 && out_test_fd >= 0) {
            *target     = out_test_fd;
            out_test_fd = -1;
        } else {
            mkfifo(path, 0666);
            *target = open(path, ((i == 0) ? O_WRONLY : O_RDONLY) | O_NONBLOCK);
        }
    }
    if (out_test_fd >= 0)
        close(out_test_fd);

    return (p->fd_in >= 0 && p->fd_out >= 0);
#endif
}

static size_t
fw_kd_pipe_read(void *ctx, uint8_t *buf, size_t len)
{
    fw_kd_pipe_ctx_t *p = (fw_kd_pipe_ctx_t *) ctx;

#ifdef _WIN32
    if (p->handle == INVALID_HANDLE_VALUE || !p->connected)
        return 0;

    DWORD avail = 0;
    if (!PeekNamedPipe(p->handle, NULL, 0, NULL, &avail, NULL)) {
        DWORD err = GetLastError();
        if (err != ERROR_BAD_PIPE && err != ERROR_PIPE_LISTENING)
            fw_kd_pipe_disconnect(ctx);
        return 0;
    }
    if (avail == 0)
        return 0;

    DWORD to_read = (DWORD) ((len < avail) ? len : avail);
    DWORD got     = 0;
    if (!ReadFile(p->handle, buf, to_read, &got, NULL)) {
        DWORD err = GetLastError();
        if (err != ERROR_NO_DATA && err != ERROR_BAD_PIPE)
            fw_kd_pipe_disconnect(ctx);
        return 0;
    }
    return (size_t) got;
#else
    if (p->fd_in < 0)
        return 0;

    ssize_t n = read(p->fd_in, buf, len);
    if (n < 0) {
        if (errno != EAGAIN && errno != EWOULDBLOCK)
            fw_kd_pipe_disconnect(ctx);
        return 0;
    }
    if (n == 0) {
        fw_kd_pipe_disconnect(ctx);
        return 0;
    }
    return (size_t) n;
#endif
}

static size_t
fw_kd_pipe_write(void *ctx, const uint8_t *buf, size_t len)
{
    fw_kd_pipe_ctx_t *p = (fw_kd_pipe_ctx_t *) ctx;

#ifdef _WIN32
    if (p->handle == INVALID_HANDLE_VALUE || !p->connected)
        return 0;

    DWORD written = 0;
    if (!WriteFile(p->handle, buf, (DWORD) len, &written, NULL)) {
        DWORD err = GetLastError();
        if (err != ERROR_PIPE_LISTENING && err != ERROR_NO_DATA)
            fw_kd_pipe_disconnect(ctx);
        return 0;
    }
    return (size_t) written;
#else
    if (p->fd_out < 0)
        return 0;

    ssize_t n = write(p->fd_out, buf, len);
    if (n < 0) {
        if (errno != EAGAIN && errno != EWOULDBLOCK)
            fw_kd_pipe_disconnect(ctx);
        return 0;
    }
    return (size_t) n;
#endif
}

static const fw_kd_transport_ops_t fw_kd_pipe_ops = {
    .poll_connect = fw_kd_pipe_poll_connect,
    .read         = fw_kd_pipe_read,
    .write        = fw_kd_pipe_write,
    .disconnect   = fw_kd_pipe_disconnect,
    .close        = fw_kd_pipe_close
};

/* Outbound pipe drain buffer helpers. */
static void
fw_kd_pipe_drain(fw_kd_t *dev)
{
    if (dev->transport == NULL || dev->transport->write == NULL)
        return;

    while (dev->pipe_tx_pos < dev->pipe_tx_len) {
        uint32_t rem = dev->pipe_tx_len - dev->pipe_tx_pos;
        size_t   n   = dev->transport->write(dev->transport_ctx,
                                             dev->pipe_tx_buf + dev->pipe_tx_pos, rem);
        if (n == 0)
            break;
        dev->pipe_tx_pos += (uint32_t) n;
    }

    if (dev->pipe_tx_pos >= dev->pipe_tx_len) {
        dev->pipe_tx_pos = 0;
        dev->pipe_tx_len = 0;
    }
}

static void
fw_kd_pipe_send(fw_kd_t *dev, const uint8_t *data, uint32_t len)
{
    if (len == 0 || dev->transport == NULL || dev->transport->write == NULL)
        return;

    fw_kd_pipe_drain(dev);

    uint32_t sent = 0;
    if (dev->pipe_tx_len == 0) {
        size_t n = dev->transport->write(dev->transport_ctx, data, len);
        sent     = (uint32_t) n;
        if (sent >= len)
            return;
    }

    uint32_t rem = len - sent;
    if (dev->pipe_tx_pos > 0) {
        uint32_t pending = dev->pipe_tx_len - dev->pipe_tx_pos;
        memmove(dev->pipe_tx_buf, dev->pipe_tx_buf + dev->pipe_tx_pos, pending);
        dev->pipe_tx_pos = 0;
        dev->pipe_tx_len = pending;
    }
    if (dev->pipe_tx_len + rem <= KD_PIPE_TX_BUF_SIZE) {
        memcpy(dev->pipe_tx_buf + dev->pipe_tx_len, data + sent, rem);
        dev->pipe_tx_len += rem;
    }
}

static void
fw_kd_send_control(fw_kd_t *dev, uint16_t type, uint32_t packet_id)
{
    kd_packet_hdr_t hdr;
    uint8_t         raw[KD_HEADER_SIZE];

    hdr.packet_leader = KD_CONTROL_LEADER;
    hdr.packet_type   = type;
    hdr.byte_count    = 0;
    hdr.packet_id     = packet_id;
    hdr.checksum      = 0;

    kd_pack_header(raw, &hdr);
    fw_kd_pipe_send(dev, raw, KD_HEADER_SIZE);
}

/* Guest physical memory access helpers. */
static int
fw_kd_read_u32(fw_kd_t *dev, uint64_t addr, uint32_t *out)
{
    uint8_t b[4];
    int     rc = fw_host_read(dev->fw.hc, dev->dev_node_id, addr, b, 4);

    if (rc != FW_RCODE_COMPLETE)
        return rc;
    *out = kd_get_le32(b);
    return FW_RCODE_COMPLETE;
}

static int
fw_kd_write_u32(fw_kd_t *dev, uint64_t addr, uint32_t val)
{
    uint8_t b[4];

    kd_put_le32(b, val);
    return fw_host_write(dev->fw.hc, dev->dev_node_id, addr, b, 4);
}

static int
fw_kd_read_rom_quad(fw_kd_t *dev, uint32_t index, uint32_t *out)
{
    uint8_t b[4];
    int     rc = fw_host_read(dev->fw.hc, dev->dev_node_id,
                              FW_CSR_CONFIG_ROM_BASE + (uint64_t) index * 4u, b, 4);

    if (rc != FW_RCODE_COMPLETE)
        return rc;
    *out = kd_get_be32(b);
    return FW_RCODE_COMPLETE;
}

static void
fw_kd_drop_target(fw_kd_t *dev)
{
    dev->target_attached = 0;
    dev->need_probe      = 1;
}

static int
fw_kd_try_config_addr(fw_kd_t *dev, uint64_t cand)
{
    uint8_t  raw[KD1394_CFG_SIZE];
    int      rc;

    if (cand == 0 || cand >= 0x100000000ULL)
        return 0;

    rc = fw_host_read(dev->fw.hc, dev->dev_node_id, cand, raw, KD1394_CFG_SIZE);
    if (rc != FW_RCODE_COMPLETE)
        return 0;

    uint32_t tag      = kd_get_le32(raw + KD1394_CFG_TAG);
    uint16_t major    = kd_get_le16(raw + KD1394_CFG_MAJOR);
    uint16_t minor    = kd_get_le16(raw + KD1394_CFG_MINOR);
    uint32_t id       = kd_get_le32(raw + KD1394_CFG_ID);
    uint64_t send_ptr = (uint64_t) kd_get_le32(raw + KD1394_CFG_SEND_LO) |
                        ((uint64_t) kd_get_le32(raw + KD1394_CFG_SEND_HI) << 32);
    uint64_t recv_ptr = (uint64_t) kd_get_le32(raw + KD1394_CFG_RECV_LO) |
                        ((uint64_t) kd_get_le32(raw + KD1394_CFG_RECV_HI) << 32);

    if (tag != KD1394_CONFIG_TAG ||
        major != KD1394_MAJOR_VERSION ||
        minor != KD1394_MINOR_VERSION)
        return 0;

    if (send_ptr == 0 || recv_ptr == 0 ||
        send_ptr >= 0x100000000ULL || recv_ptr >= 0x100000000ULL)
        return 0;

    if (dev->channel != 0 && id != (uint32_t) dev->channel)
        return 0;

    if (!dev->target_attached ||
        dev->config_addr != cand ||
        dev->send_addr != send_ptr ||
        dev->recv_addr != recv_ptr) {
        dev->config_addr     = cand;
        dev->send_addr       = send_ptr;
        dev->recv_addr       = recv_ptr;
        dev->target_attached = 1;
        kd_reset_serial_state(dev);
    }
    dev->need_probe = 0;
    return 1;
}

static int
fw_kd_try_crom_entry(fw_kd_t *dev, uint32_t entry)
{
    if ((entry >> 24) != KD1394_CROM_KEY)
        return 0;

    uint32_t raw24 = entry & 0x00FFFFFFu;
    if (raw24 == 0)
        return 0;

    /* Windows XP / Server 2003: raw 24-bit physical byte address. */
    if (fw_kd_try_config_addr(dev, (uint64_t) raw24))
        return 1;

    /* Windows Vista / 7 / 8 / x64: 4 KB page frame number. */
    if (fw_kd_try_config_addr(dev, ((uint64_t) raw24) << 12))
        return 1;

    return 0;
}

static void
fw_kd_probe_target(fw_kd_t *dev)
{
    uint32_t bus_id = 0;
    uint32_t root_hdr = 0;

    if (dev->fw.hc == NULL)
        return;

    if (fw_kd_read_rom_quad(dev, 1, &bus_id) != FW_RCODE_COMPLETE || bus_id != 0x31333934u)
        return;

    uint32_t root_len = 0;
    if (fw_kd_read_rom_quad(dev, 5, &root_hdr) == FW_RCODE_COMPLETE)
        root_len = (root_hdr >> 16) & 0xFFFFu;

    uint32_t scan_end = 6u + root_len;
    if (scan_end < 32u)
        scan_end = 32u;
    if (scan_end > 256u)
        scan_end = 256u;

    for (uint32_t idx = 6u; idx < scan_end; idx++) {
        uint32_t q = 0;
        if (fw_kd_read_rom_quad(dev, idx, &q) != FW_RCODE_COMPLETE)
            continue;

        if (fw_kd_try_crom_entry(dev, q))
            return;

        /* Follow Unit Directory pointer if present. */
        if ((q >> 24) == 0xD1u) {
            uint32_t rel = q & 0x00FFFFFFu;
            uint32_t u_idx = idx + rel;
            if (u_idx >= 6u && u_idx < 255u) {
                uint32_t u_hdr = 0;
                if (fw_kd_read_rom_quad(dev, u_idx, &u_hdr) == FW_RCODE_COMPLETE) {
                    uint32_t u_len = (u_hdr >> 16) & 0xFFFFu;
                    if (u_len > 64u)
                        u_len = 64u;
                    for (uint32_t j = 1u; j <= u_len && (u_idx + j) < 256u; j++) {
                        uint32_t uq = 0;
                        if (fw_kd_read_rom_quad(dev, u_idx + j, &uq) == FW_RCODE_COMPLETE &&
                            fw_kd_try_crom_entry(dev, uq))
                            return;
                    }
                }
            }
        }
    }
}

/* Flush pending break-in byte or decoded KD packet into guest ReceivePacket. */
static int
fw_kd_flush_rx_to_guest(fw_kd_t *dev)
{
    uint32_t status = 0;

    if (!dev->breakin_pending && !dev->rx_ready)
        return 1;

    if (fw_kd_read_u32(dev, dev->recv_addr + KD1394_RECV_STATUS, &status) != FW_RCODE_COMPLETE) {
        fw_kd_drop_target(dev);
        return 0;
    }
    if (status != KD1394_STATUS_PENDING)
        dev->guest_has_synth_resend = 0;
    else if (!(dev->breakin_pending && dev->guest_has_synth_resend))
        return 0;

    const uint8_t *payload = NULL;
    uint32_t       len     = 0;
    uint8_t        breakin = KD_BREAKIN_BYTE;

    if (dev->breakin_pending) {
        payload = &breakin;
        len     = 1u;
    } else {
        payload = dev->rx_deliver_buf;
        len     = dev->rx_deliver_len;
    }

    if (fw_host_write(dev->fw.hc, dev->dev_node_id, dev->recv_addr + KD1394_RECV_PACKET,
                      payload, (uint16_t) len) != FW_RCODE_COMPLETE ||
        fw_kd_write_u32(dev, dev->recv_addr + KD1394_RECV_LENGTH, len) != FW_RCODE_COMPLETE ||
        fw_kd_write_u32(dev, dev->recv_addr + KD1394_RECV_STATUS, KD1394_STATUS_PENDING) != FW_RCODE_COMPLETE) {
        fw_kd_drop_target(dev);
        return 0;
    }

    if (dev->breakin_pending) {
        dev->breakin_pending        = 0;
        dev->guest_has_synth_resend = 0;
    } else {
        dev->rx_ready                   = 0;
        dev->guest_has_synth_resend     = dev->rx_deliver_is_synth_resend;
        dev->rx_deliver_is_synth_resend = 0;
    }

    return 1;
}

static void
fw_kd_handle_rx_data(fw_kd_t *dev, const kd_packet_hdr_t *hdr)
{
    uint32_t id_base = hdr->packet_id & ~KD_SYNC_PACKET_ID;
    uint32_t total   = KD_HEADER_SIZE + (uint32_t) hdr->byte_count;

    if (dev->waiting_for_ack) {
        if (id_base == (dev->expected_rx_id ^ 1u))
            fw_kd_send_control(dev, KD_PKT_ACKNOWLEDGE, hdr->packet_id);
        else
            fw_kd_send_control(dev, KD_PKT_RESEND, 0u);
        return;
    }

    if (hdr->packet_id & KD_SYNC_PACKET_ID)
        dev->expected_rx_id = id_base;

    if (id_base != KD_INITIAL_PACKET_ID && id_base != (KD_INITIAL_PACKET_ID ^ 1u)) {
        fw_kd_send_control(dev, KD_PKT_RESEND, 0u);
        return;
    }

    fw_kd_send_control(dev, KD_PKT_ACKNOWLEDGE, hdr->packet_id);

    if (id_base == dev->expected_rx_id) {
        memcpy(dev->rx_deliver_buf, dev->rx_buf, total);
        dev->rx_deliver_len             = total;
        dev->rx_ready                   = 1;
        dev->rx_deliver_is_synth_resend = 0;
        dev->expected_rx_id            ^= 1u;
        fw_kd_flush_rx_to_guest(dev);
    }
}

static void
fw_kd_feed_rx_byte(fw_kd_t *dev, uint8_t b)
{
    switch (dev->rx_state) {
        case RX_HUNT_LEADER:
            if (dev->rx_leader_cnt == 0 && b == KD_BREAKIN_BYTE) {
                dev->breakin_pending = 1;
                fw_kd_flush_rx_to_guest(dev);
                return;
            }
            if (b == KD_PACKET_LEADER_BYTE || b == KD_CONTROL_LEADER_BYTE) {
                if (dev->rx_leader_cnt == 0 || dev->rx_leader_byte == b) {
                    dev->rx_leader_byte = b;
                    dev->rx_buf[dev->rx_leader_cnt++] = b;
                    if (dev->rx_leader_cnt == 4u) {
                        dev->rx_pos        = 4u;
                        dev->rx_leader_cnt = 0;
                        dev->rx_state      = RX_HEADER;
                    }
                } else {
                    dev->rx_leader_byte = b;
                    dev->rx_buf[0]      = b;
                    dev->rx_leader_cnt  = 1u;
                }
            } else {
                dev->rx_leader_cnt = 0;
            }
            break;

        case RX_HEADER:
            dev->rx_buf[dev->rx_pos++] = b;
            if (dev->rx_pos < KD_HEADER_SIZE)
                break;
            {
                kd_packet_hdr_t hdr;
                kd_unpack_header(dev->rx_buf, &hdr);

                if ((hdr.packet_leader != KD_PACKET_LEADER && hdr.packet_leader != KD_CONTROL_LEADER) ||
                    hdr.packet_type == 0 || hdr.packet_type >= KD_PKT_MAX ||
                    hdr.byte_count > KD1394_MAX_PACKET_SIZE) {
                    dev->rx_state      = RX_HUNT_LEADER;
                    dev->rx_leader_cnt = 0;
                    break;
                }

                if (hdr.packet_leader == KD_CONTROL_LEADER) {
                    if (hdr.packet_type == KD_PKT_ACKNOWLEDGE) {
                        if (dev->waiting_for_ack &&
                            (hdr.packet_id & ~KD_SYNC_PACKET_ID) == (dev->next_tx_id & ~KD_SYNC_PACKET_ID)) {
                            dev->next_tx_id      = (dev->next_tx_id & ~KD_SYNC_PACKET_ID) ^ 1u;
                            dev->waiting_for_ack = 0;
                            dev->last_tx_valid   = 0;
                            dev->tx_retries      = 0;
                        }
                    } else if (hdr.packet_type == KD_PKT_RESET) {
                        fw_kd_send_control(dev, KD_PKT_RESET, 0u);
                        dev->next_tx_id      = KD_INITIAL_PACKET_ID;
                        dev->expected_rx_id  = KD_INITIAL_PACKET_ID;
                        dev->waiting_for_ack = 0;
                        dev->last_tx_valid   = 0;
                        dev->tx_retries      = 0;

                        /* kd1394.dll only accepts KD_PKT_RESEND (5) for CONTROL_PACKET_LEADER. */
                        kd_packet_hdr_t resend_hdr;
                        resend_hdr.packet_leader = KD_CONTROL_LEADER;
                        resend_hdr.packet_type   = KD_PKT_RESEND;
                        resend_hdr.byte_count    = 0;
                        resend_hdr.packet_id     = 0;
                        resend_hdr.checksum      = 0;
                        kd_pack_header(dev->rx_deliver_buf, &resend_hdr);
                        dev->rx_deliver_len             = KD_HEADER_SIZE;
                        dev->rx_ready                   = 1;
                        dev->rx_deliver_is_synth_resend = 1;
                        fw_kd_flush_rx_to_guest(dev);
                    } else if (hdr.packet_type == KD_PKT_RESEND) {
                        if (dev->waiting_for_ack && dev->last_tx_valid) {
                            fw_kd_pipe_send(dev, dev->last_tx_buf, dev->last_tx_len);
                            dev->ack_sent_ticks = plat_get_ticks();
                        }
                    }
                    dev->rx_state      = RX_HUNT_LEADER;
                    dev->rx_leader_cnt = 0;
                } else {
                    if (hdr.byte_count == 0) {
                        fw_kd_handle_rx_data(dev, &hdr);
                        dev->rx_state      = RX_HUNT_LEADER;
                        dev->rx_leader_cnt = 0;
                    } else {
                        dev->rx_expected_end = KD_HEADER_SIZE + (uint32_t) hdr.byte_count;
                        dev->rx_state        = RX_PAYLOAD;
                    }
                }
            }
            break;

        case RX_PAYLOAD:
            dev->rx_buf[dev->rx_pos++] = b;
            if (dev->rx_pos >= dev->rx_expected_end)
                dev->rx_state = RX_TRAILER;
            break;

        case RX_TRAILER: {
            kd_packet_hdr_t hdr;
            kd_unpack_header(dev->rx_buf, &hdr);

            if (b != KD_TRAILING_BYTE ||
                kd_checksum(dev->rx_buf + KD_HEADER_SIZE, hdr.byte_count) != hdr.checksum) {
                fw_kd_send_control(dev, KD_PKT_RESEND, 0u);
            } else {
                fw_kd_handle_rx_data(dev, &hdr);
            }
            dev->rx_state      = RX_HUNT_LEADER;
            dev->rx_leader_cnt = 0;
            break;
        }

        default:
            dev->rx_state      = RX_HUNT_LEADER;
            dev->rx_leader_cnt = 0;
            break;
    }
}

static void
fw_kd_pump_rx(fw_kd_t *dev)
{
    if (!fw_kd_flush_rx_to_guest(dev) && dev->rx_ready)
        return;

    uint32_t total_read = 0;
    while (!dev->rx_ready && !dev->breakin_pending && dev->target_attached) {
        if (dev->pipe_rx_pos >= dev->pipe_rx_len) {
            if (total_read >= KD_PIPE_RX_BUDGET)
                break;
            size_t n = dev->transport->read(dev->transport_ctx, dev->pipe_rx_buf, sizeof(dev->pipe_rx_buf));
            if (n == 0)
                break;
            dev->pipe_rx_pos = 0;
            dev->pipe_rx_len = (uint32_t) n;
            total_read      += (uint32_t) n;
        }

        while (dev->pipe_rx_pos < dev->pipe_rx_len && !dev->rx_ready && !dev->breakin_pending && dev->target_attached)
            fw_kd_feed_rx_byte(dev, dev->pipe_rx_buf[dev->pipe_rx_pos++]);
    }
}

static void
fw_kd_pump_tx(fw_kd_t *dev)
{
    if (!dev->target_attached)
        return;

    if (dev->waiting_for_ack) {
        uint32_t now = plat_get_ticks();
        if ((now - dev->ack_sent_ticks) >= KD_ACK_TIMEOUT_MS) {
            if (dev->last_tx_valid && dev->tx_retries < KD_MAX_TX_RETRIES) {
                fw_kd_pipe_send(dev, dev->last_tx_buf, dev->last_tx_len);
                dev->tx_retries++;
                dev->ack_sent_ticks = now;
            } else {
                dev->waiting_for_ack = 0;
                dev->last_tx_valid   = 0;
                dev->tx_retries      = 0;
            }
        }
        return;
    }

    uint32_t status = 0;
    if (fw_kd_read_u32(dev, dev->send_addr + KD1394_SEND_STATUS, &status) != FW_RCODE_COMPLETE) {
        fw_kd_drop_target(dev);
        return;
    }
    if (status != KD1394_STATUS_PENDING)
        return;

    uint8_t         hdr_raw[KD_HEADER_SIZE];
    kd_packet_hdr_t hdr;
    if (fw_host_read(dev->fw.hc, dev->dev_node_id, dev->send_addr + KD1394_SEND_HEADER,
                     hdr_raw, KD_HEADER_SIZE) != FW_RCODE_COMPLETE) {
        fw_kd_drop_target(dev);
        return;
    }
    kd_unpack_header(hdr_raw, &hdr);

    if (hdr.packet_leader == KD_CONTROL_LEADER) {
        fw_kd_pipe_send(dev, hdr_raw, KD_HEADER_SIZE);
        if (hdr.packet_type == KD_PKT_RESET) {
            dev->next_tx_id      = KD_INITIAL_PACKET_ID;
            dev->expected_rx_id  = KD_INITIAL_PACKET_ID;
            dev->waiting_for_ack = 0;
            dev->last_tx_valid   = 0;
            dev->tx_retries      = 0;
        }
        if (fw_kd_write_u32(dev, dev->send_addr + KD1394_SEND_STATUS, KD1394_STATUS_SUCCESS) != FW_RCODE_COMPLETE)
            fw_kd_drop_target(dev);
        return;
    }

    if (hdr.packet_leader == KD_PACKET_LEADER) {
        uint16_t plen = (hdr.byte_count <= KD1394_MAX_PACKET_SIZE)
                            ? hdr.byte_count
                            : (uint16_t) KD1394_MAX_PACKET_SIZE;
        /* kd1394.dll writes a monotonic counter into PacketId; always rewrite to serial ID. */
        hdr.packet_id = dev->next_tx_id;
        kd_pack_header(dev->last_tx_buf, &hdr);

        if (plen > 0) {
            if (fw_host_read(dev->fw.hc, dev->dev_node_id, dev->send_addr + KD1394_SEND_PACKET,
                             dev->last_tx_buf + KD_HEADER_SIZE, plen) != FW_RCODE_COMPLETE) {
                fw_kd_drop_target(dev);
                return;
            }
            dev->last_tx_buf[KD_HEADER_SIZE + plen] = KD_TRAILING_BYTE;
            dev->last_tx_len                        = KD_HEADER_SIZE + (uint32_t) plen + 1u;
        } else {
            dev->last_tx_len = KD_HEADER_SIZE;
        }

        fw_kd_pipe_send(dev, dev->last_tx_buf, dev->last_tx_len);
        dev->last_tx_valid   = 1;
        dev->waiting_for_ack = 1;
        dev->tx_retries      = 0;
        dev->ack_sent_ticks  = plat_get_ticks();

        if (fw_kd_write_u32(dev, dev->send_addr + KD1394_SEND_STATUS, KD1394_STATUS_SUCCESS) != FW_RCODE_COMPLETE)
            fw_kd_drop_target(dev);
        return;
    }

    /* Unknown/corrupt leader: release guest buffer cleanly. */
    if (fw_kd_write_u32(dev, dev->send_addr + KD1394_SEND_STATUS, KD1394_STATUS_SUCCESS) != FW_RCODE_COMPLETE)
        fw_kd_drop_target(dev);
}

void
fw_kd_set_transport(fw_kd_t *kd, const fw_kd_transport_ops_t *ops, void *ctx)
{
    if (kd == NULL)
        return;

    if (kd->owns_transport && kd->transport != NULL && kd->transport->close != NULL)
        kd->transport->close(kd->transport_ctx);

    kd->transport      = ops;
    kd->transport_ctx  = ctx;
    kd->owns_transport = 0;
    kd->was_connected  = 0;
    kd_reset_serial_state(kd);
}

void
fw_kd_poll_now(fw_kd_t *kd)
{
    if (kd == NULL || kd->closing)
        return;

    if (kd->fw.hc != NULL && (!kd->target_attached || kd->need_probe))
        fw_kd_probe_target(kd);

    int connected = 0;
    if (kd->transport != NULL && kd->transport->poll_connect != NULL)
        connected = kd->transport->poll_connect(kd->transport_ctx);

    if (!connected) {
        if (kd->was_connected)
            kd_reset_serial_state(kd);
        kd->was_connected = 0;
        return;
    }
    kd->was_connected = 1;

    fw_kd_pipe_drain(kd);

    if (!kd->target_attached)
        return;

    fw_kd_pump_rx(kd);
    if (kd->target_attached && kd->was_connected)
        fw_kd_pump_tx(kd);

    fw_kd_pipe_drain(kd);
}

static void
fw_kd_poll_timer_cb(void *priv)
{
    fw_kd_t *dev = (fw_kd_t *) priv;

    if (dev == NULL || dev->closing)
        return;

    fw_kd_poll_now(dev);
    timer_on_auto(&dev->poll_timer,
                  (dev->target_attached && dev->was_connected) ? KD_POLL_ACTIVE_US : KD_POLL_IDLE_US);
}

static void
fw_kd_init_pipe_paths(fw_kd_pipe_ctx_t *p, const char *path)
{
    if (path == NULL)
        path = "";

#ifdef _WIN32
    p->handle    = INVALID_HANDLE_VALUE;
    p->server    = 0;
    p->connected = 0;
    p->path[0]   = '\0';

    while (path[0] == '\\' || path[0] == '/')
        path++;
    if (path[0]) {
        snprintf(p->path, sizeof(p->path),
                 !_strnicmp(path, ".\\pipe\\", 7) ? "\\\\%s" : "\\\\.\\pipe\\%s", path);
        for (int i = 10; p->path[i]; i++) {
            if (p->path[i] == '/')
                p->path[i] = '\\';
        }
    }
#else
    p->fd_in     = -1;
    p->fd_out    = -1;
    p->direction = 0;
    p->path_len  = strlen(path);
    if (p->path_len > 0) {
        size_t len  = p->path_len + 4;
        p->path_in  = (char *) calloc(1, len);
        p->path_out = (char *) calloc(1, len + 1);
        snprintf(p->path_in, len, "%s.in", path);
        snprintf(p->path_out, len + 1, "%s.out", path);
    }
#endif
}

static void *
fw_kd_init(UNUSED(const device_t *info))
{
    fw_kd_t *dev = (fw_kd_t *) calloc(1, sizeof(fw_kd_t));
    if (dev == NULL)
        return NULL;

    const char *path = device_get_config_string("path");
    if (path == NULL || !path[0])
#ifdef _WIN32
        path = "1394KDPipe";
#else
        path = "/tmp/1394kd";
#endif

    dev->pipe.mode      = device_get_config_int("mode");
    dev->pipe.reconnect = !!device_get_config_int("reconnect");
    dev->channel        = device_get_config_int("channel");
    if (dev->channel < 0)
        dev->channel = 0;
    if (dev->channel > 62)
        dev->channel = 62;

    fw_kd_init_pipe_paths(&dev->pipe, path);
    dev->transport      = &fw_kd_pipe_ops;
    dev->transport_ctx  = &dev->pipe;
    dev->owns_transport = 1;

    kd_reset_serial_state(dev);
    kd_build_config_rom(dev);

    dev->fw.name  = "86Box 1394 KD Host";
    dev->fw.ops   = &fw_kd_ops;
    dev->fw.priv  = dev;
    dev->fw.speed = 2; /* S400 */

    fw_dev_register(&dev->fw);

    timer_add(&dev->poll_timer, fw_kd_poll_timer_cb, dev, 0);
    timer_on_auto(&dev->poll_timer, KD_POLL_IDLE_US);

    return dev;
}

static void
fw_kd_close(void *priv)
{
    fw_kd_t *dev = (fw_kd_t *) priv;
    if (dev == NULL)
        return;

    dev->closing = 1;
    timer_disable(&dev->poll_timer);
    fw_dev_unregister(&dev->fw);

    if (dev->owns_transport && dev->transport != NULL && dev->transport->close != NULL)
        dev->transport->close(dev->transport_ctx);

    free(dev);
}

// clang-format off
static const device_config_t fw_kd_config[] = {
    {
        .name           = "path",
        .description    = "Pipe path",
#ifdef _WIN32
        .type           = CONFIG_STRING,
        .default_string = "1394KDPipe",
        .default_int    = 0,
        .file_filter    = NULL,
#else
        .type           = CONFIG_FNAME,
        .default_string = "/tmp/1394kd",
        .default_int    = 1,
        .file_filter    = "FIFO / terminal (*.*)|*.*",
#endif
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name         = "mode",
        .description  = "Mode",
        .type         = CONFIG_SELECTION,
        .default_int  = FW_KD_PIPE_SERVER,
        .selection    = {
            { .description = "Auto",   .value = FW_KD_PIPE_AUTO   },
            { .description = "Server", .value = FW_KD_PIPE_SERVER },
            { .description = "Client", .value = FW_KD_PIPE_CLIENT },
            { NULL                                                }
        }
    },
    {
        .name        = "channel",
        .description = "1394 channel (0 = any)",
        .type        = CONFIG_SPINNER,
        .default_int = 0,
        .spinner     = { .min = 0, .max = 62, .step = 1 }
    },
    {
        .name           = "reconnect",
        .description    = "Reconnect automatically",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t firewire_kd_device = {
    .name          = "Windows Kernel Debugger (WinDbg Pipe)",
    .short_name    = "1394 Kernel Debugger",
    .internal_name = "firewire_kd",
    .flags         = 0,
    .local         = 0,
    .init          = fw_kd_init,
    .close         = fw_kd_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = fw_kd_config
};

/* FireWire 1394 KD registry (mirrors firewire_msd_*). */
int firewire_kd_type = 0;

static const device_t *const firewire_kd_devices[] = {
    &device_none,
    &firewire_kd_device,
    NULL
};

int
firewire_kd_get_ndev(void)
{
    return (int) (sizeof(firewire_kd_devices) / sizeof(firewire_kd_devices[0])) - 1;
}

const device_t *
firewire_kd_get_device(int kd)
{
    return firewire_kd_devices[kd];
}

const char *
firewire_kd_get_internal_name(int kd)
{
    return device_get_internal_name(firewire_kd_devices[kd]);
}

int
firewire_kd_get_from_internal_name(const char *s)
{
    for (int c = 0; firewire_kd_devices[c] != NULL; c++) {
        if (!strcmp(firewire_kd_devices[c]->internal_name, s))
            return c;
    }
    return 0;
}

void
firewire_kd_hard_reset(void)
{
    if (firewire_kd_type > 0 && firewire_kd_type < firewire_kd_get_ndev())
        device_add(firewire_kd_devices[firewire_kd_type]);
}
