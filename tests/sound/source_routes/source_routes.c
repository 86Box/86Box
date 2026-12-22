/* SPDX-License-Identifier: GPL-2.0-or-later
 * Run the actual source creation, block and rate-change paths with a
 * recording backend. No host audio device or ROMs are required. */
#include "../../../src/sound/snd_source.c"

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "%d: %s\n", __LINE__, #expr); return 1; } } while (0)

static device_context_t owner;
static const device_t card = { .internal_name = "test_card" };
const device_t speaker_device = { .internal_name = "speaker" };
const device_t speaker_pc98_device = { .internal_name = "speaker_pc98" };
int machine;
int sound_card_current[SOUND_CARD_MAX] = { SOUND_INTERNAL, 2, 2, 2 };
int sound_sample_rate = SOUND_FREQ;
uint64_t tsc, TIMER_USEC = 1ULL << 32;
int timer_cb_active;
uint128_t timer_cb_ts;

const device_context_t *device_context_get_owner(void) { return &owner; }
const device_t *device_get_current(void) { return owner.dev; }
int device_get_instance(void) { return owner.instance; }
const device_t *machine_get_snd_device(int m) { return &card; }
const device_t *sound_card_getdevice(int n) { return &card; }
const char *device_get_internal_name(const device_t *dev) { return dev->internal_name; }
void device_get_name(const device_t *dev, int bus, char *name) { strcpy(name, dev->internal_name); }
run_mode_t runctl_mode(void) { return RUN_MODE_REALTIME; }
void timer_enable(pc_timer_t *timer) {}
void timer_disable(pc_timer_t *timer) {}
void timer_add(pc_timer_t *timer, void (*callback)(void *), void *priv, int start) {}
ini_t config_get_ini(void) { return NULL; }
ini_section_t ini_find_section(ini_t ini, const char *name) { return NULL; }
ini_section_t ini_find_or_create_section(ini_t ini, const char *name) { return NULL; }
int ini_section_get_int(ini_section_t section, const char *name, int def) { return def; }
void ini_section_set_int(ini_section_t section, const char *name, int value) {}
void ini_section_delete_var(ini_section_t section, const char *name) {}
char *ini_section_get_string(ini_section_t section, const char *name, char *def) { return def; }
void ini_section_set_string(ini_section_t section, const char *name, const char *value) {}
int sound_stream_rate(uint8_t stream) { return SOUND_FREQ; }
int sound_stream_extra_count(void) { return 0; }
const char *sound_stream_extra_label(int n) { return ""; }
int sound_stream_extra_get_gain(int n) { return 0; }
void sound_stream_extra_set_gain(int n, int gain) {}
void sound_stream_extra_save_gains(void) {}
#ifdef USE_AUTOMATION
void automation_audio(int src, const void *buf, int size) {}
#endif

static int samples[SOUND_PLAYBACK_COUNT];
static int opens, closes;

void *
sound_backend_init_source_for(int rate, int size, int route, const sound_output_list_t *outputs)
{
    ++opens;
    return &samples[route];
}

void
sound_backend_give_buffer(void *source, const void *buf, int size, int gain)
{
    *(int *) source = ((const int16_t *) buf)[0];
}

void
sound_backend_close_source(void *source)
{
    if (source)
        ++closes;
}

void *
sound_backend_replace_source_for(void *source, int rate, int size, int route, const sound_output_list_t *outputs)
{
    sound_backend_close_source(source);
    return sound_backend_init_source_for(rate, size, route, outputs);
}

static void
render(int32_t *buffer, uint16_t len, void *priv)
{
    buffer[0] = 1234;
}

#ifdef PHYSICAL_STORAGE
int storage_physics_coasting(void) { return 0; }

void
storage_physics_mix(int32_t *buffer, uint16_t len, void *priv)
{
    render(buffer, len, priv);
}
#endif

static sound_source_t *
add(const device_t *dev, int instance)
{
    owner.dev = dev;
    owner.instance = instance;
    return sound_source_add(SOUND_FREQ, SOUNDBUFLEN, render, NULL);
}

int
main(void)
{
    CHECK(sound_playback_get_routes() == SOUND_PLAYBACK_ALL);
    sound_output_list_t devices = { 2, { "Headphones", "Speakers" } };
    sound_playback_set_outputs(SOUND_PLAYBACK_SPEAKER, &devices);
    CHECK(sound_playback_get_outputs(SOUND_PLAYBACK_SPEAKER)->count == 2);
    CHECK(!strcmp(sound_playback_get_outputs(SOUND_PLAYBACK_SPEAKER)->names[1], "Speakers"));
    CHECK(!sound_playback_get_outputs(0)->count);
    CHECK(!sound_playback_get_outputs(SOUND_PLAYBACK_COUNT));

    sound_source_t *speaker = add(&speaker_device, 0);
    sound_source_t *other = add(NULL, 0);
#ifdef PHYSICAL_STORAGE
    sound_source_t *mechanics = sound_source_add(48000, 960, storage_physics_mix, NULL);
    CHECK(mechanics->src == &samples[SOUND_PLAYBACK_HDD]);
    sound_playback_set_routes(1u << SOUND_PLAYBACK_HDD);
    sound_source_block(mechanics, 960, 0);
    CHECK(samples[SOUND_PLAYBACK_HDD] == 1234);
    sound_playback_set_routes(SOUND_PLAYBACK_ALL & ~(1u << SOUND_PLAYBACK_HDD));
    sound_source_block(mechanics, 960, 0);
    CHECK(samples[SOUND_PLAYBACK_HDD] == 0);
#endif
    sound_source_t *onboard = add(&card, 0);
    sound_source_t *slot4 = add(&card, 4);
    CHECK(speaker->src == &samples[SOUND_PLAYBACK_SPEAKER]);
    CHECK(other->src == &samples[SOUND_PLAYBACK_OTHER]);
    CHECK(onboard->src == &samples[0]);
    CHECK(slot4->src == &samples[3]);
    CHECK(add(&speaker_pc98_device, 0)->src == speaker->src);

    sound_playback_set_routes(SOUND_PLAYBACK_ALL & ~(1u << SOUND_PLAYBACK_SPEAKER));
    sound_source_block(speaker, speaker->buffer_size, 0);
    sound_source_block(other, other->buffer_size, 0);
    sound_source_block(slot4, slot4->buffer_size, 0);
    CHECK(samples[SOUND_PLAYBACK_SPEAKER] == 0);
    CHECK(samples[SOUND_PLAYBACK_OTHER] == 1234 && samples[3] == 1234);

    sound_source_set_rate(slot4, 22050);
    sound_source_apply_rate(slot4);
    sound_source_apply_rate(slot4);
    CHECK(slot4->sample_rate == 22050 && slot4->src == &samples[3]);
    sound_source_close_all();
    CHECK(opens == closes);
    sound_source_reopen_all();
    sound_playback_set_routes(~0u);
    CHECK(sound_playback_get_routes() == SOUND_PLAYBACK_ALL);
    sound_source_block(speaker, speaker->buffer_size, 0);
    CHECK(samples[SOUND_PLAYBACK_SPEAKER] == 1234);
    sound_source_remove_all();
    CHECK(opens == closes);
    return 0;
}
