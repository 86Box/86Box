/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef EMU_INPUT_ROUTING_H
#define EMU_INPUT_ROUTING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { INPUT_ROUTE_VIDEO, INPUT_ROUTE_AUDIO, INPUT_ROUTE_MIDI, INPUT_ROUTE_COUNT };
enum { ROUTE_VIDEO_OUTPUT = INPUT_ROUTE_COUNT, ROUTE_FILE_VIDEO, ROUTE_FILE_AUDIO, ROUTE_FILE_MIDI, ROUTE_GRAPH_COUNT };
enum { INPUT_ROUTE_KEY_SIZE = 128, INPUT_ROUTE_LIMIT = 48 };
/* Slot zero follows Sound settings. Other slots are unique named devices. */
enum { INPUT_ROUTE_HOSTS = 8 };

struct _device_;

void input_route_key(char *key, size_t size, const struct _device_ *dev, int instance,
                     const char *port);
void input_route_owner_key(char *key, size_t size, const char *port);
void input_route_current_key(char *key, size_t size, const char *port);
const char *input_route_graph(int domain);
void input_route_set_graph(int domain, const char *encoded);
void input_route_load(void *ini);
void input_route_save(void *ini);

typedef struct input_audio_route_t {
    float host[INPUT_ROUTE_HOSTS];
    float video;
} input_audio_route_t;

void input_route_compile(int domain);
void input_route_set_host(int slot, const char *name);
const char *input_route_host(int slot);
bool input_route_map_active(int domain);
void input_route_add_audio(const char *key, input_audio_route_t gain);
void input_route_add_midi(const char *key, uint32_t mask);
input_audio_route_t input_route_audio(const char *key);
uint32_t input_route_midi(const char *key);

static inline uint32_t
input_route_midi_status_mask(uint8_t status)
{
    return status < 0xf0 ? 1u << (status & 0x0f) : 0x10000;
}

void input_route_monitor_midi_enable(bool enabled);
bool input_route_monitor_midi_message(uint8_t status);
uint32_t input_route_monitor_midi_read(void);

#endif
