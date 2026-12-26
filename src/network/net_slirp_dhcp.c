#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "net_slirp_dhcp.h"

#define ETHERNET_HEADER_LENGTH 14
#define IPV4_MIN_HEADER_LENGTH 20
#define UDP_HEADER_LENGTH 8
#define BOOTP_FIXED_LENGTH 236
#define DHCP_COOKIE_LENGTH 4
#define DHCP_OPTIONS_OFFSET (BOOTP_FIXED_LENGTH + DHCP_COOKIE_LENGTH)

#define ETHERTYPE_IPV4 0x0800
#define IP_PROTOCOL_UDP 17
#define DHCP_SERVER_PORT 67
#define DHCP_CLIENT_PORT 68
#define DHCP_BOOTREQUEST 1
#define DHCP_BOOTREPLY 2
#define BOOTP_CHADDR_OFFSET 28
#define DHCP_OPTION_PAD 0
#define DHCP_OPTION_END 255
#define DHCP_OPTION_MESSAGE_TYPE 53
#define DHCP_OPTION_WINS 44
#define DHCP_OPTION_NODE_TYPE 46
#define DHCP_OPTION_CLIENT_ID 61
#define DHCP_OFFER 2
#define DHCP_ACK 5
#define DHCP_H_NODE 8

static uint16_t
dhcp_get_be16(const uint8_t *data)
{
    return (uint16_t) (((uint16_t) data[0] << 8) | data[1]);
}

static void
dhcp_put_be16(uint8_t *data, uint16_t value)
{
    data[0] = (uint8_t) (value >> 8);
    data[1] = (uint8_t) value;
}

static uint32_t
dhcp_pseudo_header_sum(const uint8_t *ip, uint16_t udp_length)
{
    return dhcp_get_be16(ip + 12) + dhcp_get_be16(ip + 14) + dhcp_get_be16(ip + 16)
         + dhcp_get_be16(ip + 18) + IP_PROTOCOL_UDP + udp_length;
}

static uint16_t
dhcp_checksum(uint32_t sum, const uint8_t *data, size_t length)
{
    for (size_t i = 0; i + 1 < length; i += 2)
        sum += dhcp_get_be16(data + i);
    if (length & 1)
        sum += (uint32_t) data[length - 1] << 8;
    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t) ~sum;
}

static void
dhcp_update_checksums(uint8_t *ip, size_t ip_header_length, uint8_t *udp, uint16_t udp_length,
                     uint16_t old_udp_checksum)
{
    dhcp_put_be16(ip + 10, 0);
    dhcp_put_be16(ip + 10, dhcp_checksum(0, ip, ip_header_length));

    if (old_udp_checksum) {
        dhcp_put_be16(udp + 6, 0);
        uint16_t checksum = dhcp_checksum(dhcp_pseudo_header_sum(ip, udp_length), udp, udp_length);
        dhcp_put_be16(udp + 6, checksum ? checksum : 0xFFFF);
    }
}

bool
net_slirp_dhcp_add_wins_options(uint8_t *frame, size_t *frame_length, size_t frame_capacity,
                                uint32_t wins_server_ip)
{
    uint8_t *ip;
    uint8_t *udp;
    uint8_t *bootp;
    uint8_t *options;
    size_t   ip_header_length;
    size_t   ip_length;
    size_t   udp_length;
    size_t   options_length;
    size_t   end_offset = 0;
    size_t   append_length;
    uint16_t old_udp_checksum;
    bool     has_message_type = false;
    bool     has_wins = false;
    bool     has_node_type = false;
    bool     is_offer_or_ack = false;

    if (!frame || !frame_length || *frame_length > frame_capacity || *frame_length < ETHERNET_HEADER_LENGTH
        || dhcp_get_be16(frame + 12) != ETHERTYPE_IPV4)
        return false;

    ip = frame + ETHERNET_HEADER_LENGTH;
    if ((ip[0] >> 4) != 4)
        return false;
    ip_header_length = (size_t) (ip[0] & 0x0F) * 4;
    if (ip_header_length < IPV4_MIN_HEADER_LENGTH || *frame_length < ETHERNET_HEADER_LENGTH + ip_header_length
        || ip[9] != IP_PROTOCOL_UDP || (dhcp_get_be16(ip + 6) & 0x3FFF))
        return false;

    ip_length = dhcp_get_be16(ip + 2);
    if (ip_length < ip_header_length + UDP_HEADER_LENGTH + DHCP_OPTIONS_OFFSET
        || ip_length > *frame_length - ETHERNET_HEADER_LENGTH)
        return false;

    udp = ip + ip_header_length;
    udp_length = dhcp_get_be16(udp + 4);
    if (dhcp_get_be16(udp) != DHCP_SERVER_PORT || dhcp_get_be16(udp + 2) != DHCP_CLIENT_PORT
        || udp_length < UDP_HEADER_LENGTH + DHCP_OPTIONS_OFFSET || udp_length > ip_length - ip_header_length)
        return false;

    bootp = udp + UDP_HEADER_LENGTH;
    if (bootp[0] != DHCP_BOOTREPLY || memcmp(bootp + BOOTP_FIXED_LENGTH, "\x63\x82\x53\x63", DHCP_COOKIE_LENGTH))
        return false;

    options = bootp + DHCP_OPTIONS_OFFSET;
    options_length = udp_length - UDP_HEADER_LENGTH - DHCP_OPTIONS_OFFSET;
    for (size_t i = 0; i < options_length;) {
        uint8_t option = options[i];
        size_t  length;

        if (option == DHCP_OPTION_PAD) {
            i++;
            continue;
        }
        if (option == DHCP_OPTION_END) {
            end_offset = (size_t) (options + i - frame);
            break;
        }
        if (i + 2 > options_length)
            return false;
        length = options[i + 1];
        if (i + 2 + length > options_length)
            return false;

        if (option == DHCP_OPTION_MESSAGE_TYPE && length == 1) {
            has_message_type = true;
            is_offer_or_ack = options[i + 2] == DHCP_OFFER || options[i + 2] == DHCP_ACK;
        } else if (option == DHCP_OPTION_WINS && length >= 4) {
            has_wins = true;
        } else if (option == DHCP_OPTION_NODE_TYPE && length == 1) {
            has_node_type = true;
        }
        i += 2 + length;
    }
    if (!end_offset || !has_message_type || !is_offer_or_ack)
        return false;

    append_length = (has_wins ? 0 : 6) + (has_node_type ? 0 : 3);
    if (!append_length)
        return false;
    if (append_length > frame_capacity - *frame_length || ip_length > UINT16_MAX - append_length
        || udp_length > UINT16_MAX - append_length)
        return false;

    old_udp_checksum = dhcp_get_be16(udp + 6);
    memmove(frame + end_offset + append_length, frame + end_offset, *frame_length - end_offset);
    if (!has_wins) {
        frame[end_offset++] = DHCP_OPTION_WINS;
        frame[end_offset++] = 4;
        frame[end_offset++] = (uint8_t) (wins_server_ip >> 24);
        frame[end_offset++] = (uint8_t) (wins_server_ip >> 16);
        frame[end_offset++] = (uint8_t) (wins_server_ip >> 8);
        frame[end_offset++] = (uint8_t) wins_server_ip;
    }
    if (!has_node_type) {
        frame[end_offset++] = DHCP_OPTION_NODE_TYPE;
        frame[end_offset++] = 1;
        frame[end_offset++] = DHCP_H_NODE;
    }
    *frame_length += append_length;
    ip_length += append_length;
    udp_length += append_length;

    dhcp_put_be16(ip + 2, (uint16_t) ip_length);
    dhcp_put_be16(udp + 4, (uint16_t) udp_length);
    dhcp_update_checksums(ip, ip_header_length, udp, (uint16_t) udp_length, old_udp_checksum);
    return true;
}

bool
net_slirp_dhcp_prepare_bootp_request(uint8_t *frame, size_t *frame_length, size_t frame_capacity)
{
    uint8_t *ip;
    uint8_t *udp;
    uint8_t *bootp;
    size_t   ip_header_length;
    size_t   ip_length;
    size_t   udp_length;
    size_t   bootp_length;
    size_t   insert_offset;
    size_t   insert_length;
    size_t   options_length;
    size_t   option_end = 0;
    bool     has_message_type = false;
    uint16_t old_udp_checksum;

    if (!frame || !frame_length || *frame_length > frame_capacity || *frame_length < ETHERNET_HEADER_LENGTH
        || dhcp_get_be16(frame + 12) != ETHERTYPE_IPV4)
        return false;

    ip = frame + ETHERNET_HEADER_LENGTH;
    if ((ip[0] >> 4) != 4)
        return false;
    ip_header_length = (size_t) (ip[0] & 0x0F) * 4;
    if (ip_header_length < IPV4_MIN_HEADER_LENGTH || *frame_length < ETHERNET_HEADER_LENGTH + ip_header_length
        || ip[9] != IP_PROTOCOL_UDP || (dhcp_get_be16(ip + 6) & 0x3FFF))
        return false;

    ip_length = dhcp_get_be16(ip + 2);
    if (ip_length < ip_header_length + UDP_HEADER_LENGTH + BOOTP_FIXED_LENGTH
        || ip_length > *frame_length - ETHERNET_HEADER_LENGTH)
        return false;
    udp = ip + ip_header_length;
    udp_length = dhcp_get_be16(udp + 4);
    if (dhcp_get_be16(udp) != DHCP_CLIENT_PORT || dhcp_get_be16(udp + 2) != DHCP_SERVER_PORT
        || udp_length < UDP_HEADER_LENGTH + BOOTP_FIXED_LENGTH || udp_length > ip_length - ip_header_length)
        return false;

    bootp = udp + UDP_HEADER_LENGTH;
    if (bootp[0] != 1)
        return false;
    bootp_length = udp_length - UDP_HEADER_LENGTH;
    old_udp_checksum = dhcp_get_be16(udp + 6);
    if (bootp_length < DHCP_OPTIONS_OFFSET
        || memcmp(bootp + BOOTP_FIXED_LENGTH, "\x63\x82\x53\x63", DHCP_COOKIE_LENGTH)) {
        size_t new_bootp_length = bootp_length < DHCP_OPTIONS_OFFSET + 4
                                ? DHCP_OPTIONS_OFFSET + 4 : bootp_length;
        size_t extra = new_bootp_length - bootp_length;

        if (extra > frame_capacity || *frame_length > frame_capacity - extra
            || ip_length > UINT16_MAX - extra || udp_length > UINT16_MAX - extra)
            return false;
        if (extra) {
            size_t packet_end = ETHERNET_HEADER_LENGTH + ip_length;

            memmove(frame + packet_end + extra, frame + packet_end, *frame_length - packet_end);
            *frame_length += extra;
            ip_length += extra;
            udp_length += extra;
            dhcp_put_be16(ip + 2, (uint16_t) ip_length);
            dhcp_put_be16(udp + 4, (uint16_t) udp_length);
        }
        memcpy(bootp + BOOTP_FIXED_LENGTH, "\x63\x82\x53\x63", DHCP_COOKIE_LENGTH);
        bootp[DHCP_OPTIONS_OFFSET] = DHCP_OPTION_MESSAGE_TYPE;
        bootp[DHCP_OPTIONS_OFFSET + 1] = 1;
        bootp[DHCP_OPTIONS_OFFSET + 2] = 1;
        bootp[DHCP_OPTIONS_OFFSET + 3] = DHCP_OPTION_END;
        dhcp_update_checksums(ip, ip_header_length, udp, (uint16_t) udp_length, old_udp_checksum);
        return true;
    }

    options_length = bootp_length - DHCP_OPTIONS_OFFSET;
    for (size_t i = 0; i < options_length;) {
        uint8_t option = bootp[DHCP_OPTIONS_OFFSET + i];
        size_t  length;

        if (option == DHCP_OPTION_PAD) {
            i++;
            continue;
        }
        if (option == DHCP_OPTION_END) {
            option_end = DHCP_OPTIONS_OFFSET + i;
            break;
        }
        if (i + 2 > options_length)
            return false;
        length = bootp[DHCP_OPTIONS_OFFSET + i + 1];
        if (i + 2 + length > options_length)
            return false;
        if (option == DHCP_OPTION_MESSAGE_TYPE && length == 1)
            has_message_type = true;
        i += 2 + length;
    }
    if (has_message_type)
        return false;

    insert_offset = option_end ? (size_t) (bootp + option_end - frame)
                               : (size_t) (bootp + bootp_length - frame);
    insert_length = option_end ? 3 : 4;
    if (*frame_length > frame_capacity - insert_length || ip_length > UINT16_MAX - insert_length
        || udp_length > UINT16_MAX - insert_length)
        return false;
    memmove(frame + insert_offset + insert_length, frame + insert_offset, *frame_length - insert_offset);
    frame[insert_offset++] = DHCP_OPTION_MESSAGE_TYPE;
    frame[insert_offset++] = 1;
    frame[insert_offset++] = 1;
    if (!option_end)
        frame[insert_offset] = DHCP_OPTION_END;
    *frame_length += insert_length;
    ip_length += insert_length;
    udp_length += insert_length;
    dhcp_put_be16(ip + 2, (uint16_t) ip_length);
    dhcp_put_be16(udp + 4, (uint16_t) udp_length);
    dhcp_update_checksums(ip, ip_header_length, udp, (uint16_t) udp_length, old_udp_checksum);
    return true;
}

/* Find the BOOTP message in a DHCP request or reply frame. */
static uint8_t *
dhcp_find_bootp(uint8_t *frame, size_t frame_length, uint8_t op, size_t *bootp_length)
{
    uint8_t *ip = frame + ETHERNET_HEADER_LENGTH;
    uint8_t *udp;
    size_t   ip_header_length;
    size_t   udp_length;

    if (frame_length < ETHERNET_HEADER_LENGTH + IPV4_MIN_HEADER_LENGTH
        || dhcp_get_be16(frame + 12) != ETHERTYPE_IPV4 || (ip[0] >> 4) != 4)
        return NULL;
    ip_header_length = (size_t) (ip[0] & 0x0F) * 4;
    if (ip_header_length < IPV4_MIN_HEADER_LENGTH || ip[9] != IP_PROTOCOL_UDP || (dhcp_get_be16(ip + 6) & 0x3FFF)
        || frame_length < ETHERNET_HEADER_LENGTH + ip_header_length + UDP_HEADER_LENGTH + DHCP_OPTIONS_OFFSET)
        return NULL;

    udp        = ip + ip_header_length;
    udp_length = dhcp_get_be16(udp + 4);
    if (dhcp_get_be16(udp) != ((op == DHCP_BOOTREQUEST) ? DHCP_CLIENT_PORT : DHCP_SERVER_PORT)
        || dhcp_get_be16(udp + 2) != ((op == DHCP_BOOTREQUEST) ? DHCP_SERVER_PORT : DHCP_CLIENT_PORT)
        || udp_length < UDP_HEADER_LENGTH + DHCP_OPTIONS_OFFSET
        || udp_length > frame_length - ETHERNET_HEADER_LENGTH - ip_header_length
        || udp[UDP_HEADER_LENGTH] != op
        || memcmp(udp + UDP_HEADER_LENGTH + BOOTP_FIXED_LENGTH, "\x63\x82\x53\x63", DHCP_COOKIE_LENGTH))
        return NULL;

    *bootp_length = udp_length - UDP_HEADER_LENGTH;
    return udp + UDP_HEADER_LENGTH;
}

static void
dhcp_set_chaddr(uint8_t *frame, uint8_t *bootp, size_t bootp_length, const uint8_t mac[6])
{
    uint8_t *ip  = frame + ETHERNET_HEADER_LENGTH;
    uint8_t *udp = bootp - UDP_HEADER_LENGTH;

    memcpy(bootp + BOOTP_CHADDR_OFFSET, mac, 6);
    dhcp_update_checksums(ip, (size_t) (ip[0] & 0x0F) * 4, udp, (uint16_t) (bootp_length + UDP_HEADER_LENGTH),
                          dhcp_get_be16(udp + 6));
}

bool
net_slirp_dhcp_alias_ras_client(uint8_t *frame, size_t frame_length, uint8_t alias[6], uint8_t mac[6])
{
    size_t   bootp_length;
    uint8_t *bootp = dhcp_find_bootp(frame, frame_length, DHCP_BOOTREQUEST, &bootp_length);

    if (!bootp)
        return false;

    for (size_t i = DHCP_OPTIONS_OFFSET; i < bootp_length && bootp[i] != DHCP_OPTION_END;) {
        const uint8_t *id = bootp + i + 2;
        size_t         length;

        if (bootp[i] == DHCP_OPTION_PAD) {
            i++;
            continue;
        }
        if (i + 2 > bootp_length || i + 2 + bootp[i + 1] > bootp_length)
            return false;
        length = bootp[i + 1];

        /* Hardware type, "RAS ", MAC address and index. */
        if (bootp[i] == DHCP_OPTION_CLIENT_ID && length > 5 && !memcmp(id + 1, "RAS ", 4)) {
            uint32_t hash = 2166136261U;

            /* The same identifier always gets the same alias, and with it the same address. */
            for (size_t j = 0; j < length; j++)
                hash = (hash ^ id[j]) * 16777619U;
            memcpy(mac, bootp + BOOTP_CHADDR_OFFSET, 6);
            alias[0] = 0x02; /* locally administered */
            alias[1] = 'R';
            alias[2] = (uint8_t) (hash >> 24);
            alias[3] = (uint8_t) (hash >> 16);
            alias[4] = (uint8_t) (hash >> 8);
            alias[5] = (uint8_t) hash;
            dhcp_set_chaddr(frame, bootp, bootp_length, alias);
            return true;
        }
        i += 2 + length;
    }
    return false;
}

bool
net_slirp_dhcp_restore_ras_client(uint8_t *frame, size_t frame_length, const uint8_t alias[6], const uint8_t mac[6])
{
    size_t   bootp_length;
    uint8_t *bootp;
    bool     restored = false;

    if (frame_length < ETHERNET_HEADER_LENGTH)
        return false;

    if (!memcmp(frame, alias, 6)) {
        memcpy(frame, mac, 6);
        restored = true;
    }
    bootp = dhcp_find_bootp(frame, frame_length, DHCP_BOOTREPLY, &bootp_length);
    if (bootp && !memcmp(bootp + BOOTP_CHADDR_OFFSET, alias, 6)) {
        dhcp_set_chaddr(frame, bootp, bootp_length, mac);
        restored = true;
    }
    return restored;
}
