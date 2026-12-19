/* SPDX-License-Identifier: GPL-2.0-or-later */
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/input_routing.h>
#include <86box/sound.h>

typedef struct {
    int id;
    int running;
} test_input_t;

static int opens[3];
static int live;
static int connected;
static int stalled;

const char *
input_route_host(int slot)
{
    return slot == 1 ? "USB" : slot == 2 ? "Line" : NULL;
}

static void *
open_input(void *priv, int rate, const char *name)
{
    assert(!priv && rate == FREQ_44100);
    const int id = !strcmp(name, "Mic") ? 0 : !strcmp(name, "USB") ? 1 : !strcmp(name, "Line") ? 2 : -1;
    assert(id >= 0);
    opens[id]++;
    if (id == 2 && !connected)
        return NULL;
    test_input_t *input = calloc(1, sizeof(*input));
    assert(input);
    input->id = id;
    live++;
    return input;
}

static void
start_input(void *priv, void *handle)
{
    test_input_t *input = handle;
    assert(!priv && !input->running);
    input->running = 1;
}

static void
stop_input(void *priv, void *handle)
{
    test_input_t *input = handle;
    assert(!priv && input->running);
    input->running = 0;
}

static void
close_input(void *priv, void *handle)
{
    test_input_t *input = handle;
    assert(!priv && !input->running);
    free(input);
    live--;
}

static int
input_rate(void *priv, void *handle)
{
    assert(!priv);
    return ((test_input_t *) handle)->id == 1 ? FREQ_48000 : FREQ_44100;
}

static void
read_input(void *priv, void *handle, int16_t *buf, size_t *frames)
{
    test_input_t *input = handle;
    assert(!priv && input->running);
    if (stalled && input->id == 1) {
        *frames = 0;
        return;
    }
    for (size_t i = 0; i < *frames; ++i) {
        buf[i * 2] = (int16_t) (input->id + 1);
        buf[i * 2 + 1] = (int16_t) (-input->id - 1);
    }
}

const sound_backend_t sound_backend_openal = {
    .name            = "Test capture",
    .internal_name   = "openal",
    .init_input      = open_input,
    .start_input     = start_input,
    .stop_input      = stop_input,
    .close_input     = close_input,
    .get_input_rate  = input_rate,
    .get_input_data  = read_input
};

void
test_capture(void)
{
    int16_t samples[SOUNDBUFLEN * 2];
    sound_backend_current = sound_backend_get_from_internal_name("xaudio2");
    sound_backend_init();
    strcpy(sound_input_dev_name, "Mic");
    sb_input_rate = FREQ_44100;
    sound_input_enabled = 0;
    assert(!sound_backend_input_read(1, samples));
    assert(!sound_backend_input_preview_open("USB"));
    assert(!live);

    /* A named host without a primary route must not open the primary. */
    sound_input_enabled = 1;
    assert(sound_backend_input_read(1, samples) == 882);
    assert(samples[0] == 2 && samples[1763] == -2);
    assert(live == 1 && !opens[0]);
    assert(sound_backend_input_read(0, samples) == 882);
    assert(samples[0] == 1 && samples[1763] == -1);
    assert(live == 2);

    /* Missing names stay silent and retry without restarting other inputs. */
    assert(!sound_backend_input_read(2, samples));
    assert(!sound_backend_input_read(INPUT_ROUTE_HOSTS - 1, samples));
    assert(!sound_backend_input_read(INPUT_ROUTE_HOSTS, samples));
    assert(live == 2 && opens[0] == 1 && opens[1] == 1 && opens[2] == 1);
    connected = 1;
    assert(!sound_backend_input_read(2, samples));
    for (int i = 0; i < 20; ++i)
        sound_backend_input_read(2, samples);
    assert(samples[0] == 3 && live == 3);
    assert(sound_backend_input_read(1, samples) == 882 && samples[0] == 2);
    assert(opens[0] == 1 && opens[1] == 1 && opens[2] == 2);

    stalled = 1;
    for (int i = 0; i < 500; ++i)
        assert(!sound_backend_input_read(1, samples));
    stalled = 0;
    assert(sound_backend_input_read(1, samples) == 882 && samples[0] == 2);
    assert(live == 3 && opens[0] == 1 && opens[1] == 2 && opens[2] == 2);

    void *preview = sound_backend_input_preview_open("");
    assert(preview && live == 4);
    assert(sound_backend_input_preview_read(preview, samples, 32) == 32 && samples[0] == 1);
    sound_backend_input_preview_close(preview);
    assert(live == 3);
    sound_backend_input_read(0, NULL);
    assert(live == 2);
    sound_backend_close();
    assert(!live);
}
