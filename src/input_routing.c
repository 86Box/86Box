/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <wchar.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include <86box/device.h>
#include <86box/ini.h>
#include <86box/input_routing.h>

#define GRAPH_CHUNK 480
#define GRAPH_CHUNKS 1024

static const char *sections[ROUTE_GRAPH_COUNT] = {
    "Video Input Routing", "Audio Input Routing", "MIDI Input Routing", "Video Output Routing",
    "Video File Outputs", "Audio File Outputs", "MIDI File Outputs"
};

static char *graphs[ROUTE_GRAPH_COUNT];

typedef struct route_t {
    char key[INPUT_ROUTE_KEY_SIZE];
    input_audio_route_t gain;
    uint32_t mask;
} route_t;

static route_t routes[INPUT_ROUTE_COUNT][INPUT_ROUTE_LIMIT];
static unsigned route_counts[INPUT_ROUTE_COUNT];
static bool route_active[INPUT_ROUTE_COUNT];
static char host_names[INPUT_ROUTE_HOSTS][512];

static atomic_bool midi_monitor_enabled;
static atomic_uint midi_monitor_mask;

void
input_route_monitor_midi_enable(bool enabled)
{
    atomic_store(&midi_monitor_enabled, false);
    atomic_store(&midi_monitor_mask, 0);
    atomic_store(&midi_monitor_enabled, enabled);
}

bool
input_route_monitor_midi_message(uint8_t status)
{
    if (!atomic_load(&midi_monitor_enabled))
        return false;
    atomic_fetch_or(&midi_monitor_mask, input_route_midi_status_mask(status));
    return true;
}

uint32_t
input_route_monitor_midi_read(void)
{
    return atomic_exchange(&midi_monitor_mask, 0);
}

void
input_route_key(char *key, size_t size, const device_t *dev, int instance, const char *port)
{
    snprintf(key, size, "%s@%d%s", dev && dev->internal_name ? dev->internal_name : "", instance, port);
}

void
input_route_current_key(char *key, size_t size, const char *port)
{
    input_route_key(key, size, device_context_get_device(), device_get_instance(), port);
}

void
input_route_owner_key(char *key, size_t size, const char *port)
{
    const device_context_t *owner = device_context_get_owner();
    input_route_key(key, size, owner->dev, owner->instance, port);
}

const char *
input_route_graph(int domain)
{
    return graphs[domain] ? graphs[domain] : "";
}

void
input_route_set_graph(int domain, const char *encoded)
{
    const size_t size = strlen(encoded);
    char *copy = NULL;
    if (size > GRAPH_CHUNK * GRAPH_CHUNKS)
        return;
    if (size) {
        copy = malloc(size + 1);
        if (!copy)
            return;
        memcpy(copy, encoded, size + 1);
    }
    free(graphs[domain]);
    graphs[domain] = copy;
}

void
input_route_load(void *ini)
{
    for (int domain = 0; domain < ROUTE_GRAPH_COUNT; ++domain) {
        ini_section_t section = ini_find_section(ini, sections[domain]);
        const int chunks = ini_section_get_int(section, "chunks", 0);
        char *encoded = NULL;
        if (chunks > 0 && chunks <= GRAPH_CHUNKS) {
            encoded = calloc((size_t) chunks * GRAPH_CHUNK + 1, 1);
            if (encoded) {
                size_t used = 0;
                for (int i = 0; i < chunks; ++i) {
                    char key[24];
                    snprintf(key, sizeof(key), "data_%d", i);
                    const char *chunk = ini_section_get_string(section, key, NULL);
                    if (!chunk || strlen(chunk) > GRAPH_CHUNK) {
                        encoded[0] = 0;
                        break;
                    }
                    const size_t len = strlen(chunk);
                    memcpy(encoded + used, chunk, len);
                    used += len;
                }
            }
        }
        free(graphs[domain]);
        graphs[domain] = encoded;
    }
    memset(route_counts, 0, sizeof(route_counts));
    memset(route_active, 0, sizeof(route_active));
    memset(host_names, 0, sizeof(host_names));
}

void
input_route_save(void *ini)
{
    for (int domain = 0; domain < ROUTE_GRAPH_COUNT; ++domain) {
        const char *encoded = input_route_graph(domain);
        const size_t size = strlen(encoded);
        ini_section_t section = ini_find_section(ini, sections[domain]);
        if (!size && !section)
            continue;
        if (!section)
            section = ini_find_or_create_section(ini, sections[domain]);
        const int chunks = (int) ((size + GRAPH_CHUNK - 1) / GRAPH_CHUNK);
        const int previous = ini_section_get_int(section, "chunks", 0);
        for (int i = 0; i < chunks || (i < previous && i < GRAPH_CHUNKS); ++i) {
            char key[24];
            snprintf(key, sizeof(key), "data_%d", i);
            if (i < chunks) {
                char chunk[GRAPH_CHUNK + 1];
                snprintf(chunk, sizeof(chunk), "%.*s", GRAPH_CHUNK, encoded + i * GRAPH_CHUNK);
                ini_section_set_string(section, key, chunk);
            } else
                ini_section_delete_var(section, key);
        }
        if (chunks)
            ini_section_set_int(section, "chunks", chunks);
        else {
            ini_section_delete_var(section, "chunks");
            ini_delete_section_if_empty(ini, section);
        }
    }
}

void
input_route_compile(int domain)
{
    if (domain == INPUT_ROUTE_AUDIO)
        memset(host_names, 0, sizeof(host_names));
    route_counts[domain] = 0;
    route_active[domain] = *input_route_graph(domain) != 0;
}

void
input_route_set_host(int slot, const char *name)
{
    if (slot <= 0 || slot >= INPUT_ROUTE_HOSTS)
        return;
    /* Never turn an invalid name into a request for the default microphone. */
    if (!name || strlen(name) >= sizeof(host_names[slot]))
        host_names[slot][0] = 0;
    else
        strcpy(host_names[slot], name);
}

const char *
input_route_host(int slot)
{
    return slot > 0 && slot < INPUT_ROUTE_HOSTS && *host_names[slot] ? host_names[slot] : NULL;
}

bool
input_route_map_active(int domain)
{
    return route_active[domain];
}

void
input_route_add_audio(const char *key, input_audio_route_t gain)
{
    if (route_counts[INPUT_ROUTE_AUDIO] == INPUT_ROUTE_LIMIT)
        return;
    route_t *route = &routes[INPUT_ROUTE_AUDIO][route_counts[INPUT_ROUTE_AUDIO]++];
    snprintf(route->key, sizeof(route->key), "%s", key);
    route->gain = gain;
}

void
input_route_add_midi(const char *key, uint32_t mask)
{
    if (route_counts[INPUT_ROUTE_MIDI] == INPUT_ROUTE_LIMIT)
        return;
    route_t *route = &routes[INPUT_ROUTE_MIDI][route_counts[INPUT_ROUTE_MIDI]++];
    snprintf(route->key, sizeof(route->key), "%s", key);
    route->mask = mask;
}

input_audio_route_t
input_route_audio(const char *key)
{
    if (!input_route_map_active(INPUT_ROUTE_AUDIO))
        return (input_audio_route_t) { { 1 }, 1 };
    for (unsigned i = 0; i < route_counts[INPUT_ROUTE_AUDIO]; ++i) {
        const route_t *route = &routes[INPUT_ROUTE_AUDIO][i];
        if (!strcmp(route->key, key))
            return route->gain;
    }
    return (input_audio_route_t) { 0 };
}

uint32_t
input_route_midi(const char *key)
{
    if (!input_route_map_active(INPUT_ROUTE_MIDI))
        return 0x1ffff;
    for (unsigned i = 0; i < route_counts[INPUT_ROUTE_MIDI]; ++i) {
        const route_t *route = &routes[INPUT_ROUTE_MIDI][i];
        if (!strcmp(route->key, key))
            return route->mask;
    }
    return 0;
}
