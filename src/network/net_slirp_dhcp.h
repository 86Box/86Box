#ifndef NETWORK_NET_SLIRP_DHCP_H
#define NETWORK_NET_SLIRP_DHCP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool net_slirp_dhcp_add_wins_options(uint8_t *frame, size_t *frame_length, size_t frame_capacity,
                                    uint32_t wins_server_ip);
bool net_slirp_dhcp_prepare_bootp_request(uint8_t *frame, size_t *frame_length, size_t frame_capacity);

/* libslirp tells DHCP clients apart by MAC address alone, while the Windows Remote Access server
   leases addresses for its callers with the network card's MAC and its own client identifiers.
   Each of them gets an alias MAC, only seen by libslirp, so that it also gets its own address. */
bool net_slirp_dhcp_alias_ras_client(uint8_t *frame, size_t frame_length, uint8_t alias[6], uint8_t mac[6]);
bool net_slirp_dhcp_restore_ras_client(uint8_t *frame, size_t frame_length, const uint8_t alias[6],
                                       const uint8_t mac[6]);

#endif
