/* Exercise real backend dispatch without opening the test host's devices. */
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/sound.h>
#include <86box/thread.h>

void test_capture(void);

int  sound_input_enabled;
int  sb_input_rate;
char sound_input_dev_name[512];
char sound_output_device[512];

static int mutexes[2];
static int mutex_count;

mutex_t *
thread_create_mutex(void)
{
    assert(mutex_count < 2);
    return &mutexes[mutex_count++];
}

int
thread_wait_mutex(mutex_t *mutex)
{
    int *held = mutex;
    assert(!*held);
    *held = 1;
    return 1;
}

int
thread_release_mutex(mutex_t *mutex)
{
    int *held = mutex;
    assert(*held);
    *held = 0;
    return 1;
}

void sound_source_reopen_all(void) {}
void sound_source_close_all(void) {}

static const char *names[SOUND_PLAYBACK_COUNT];

const char *
sound_playback_get_device(int route)
{
    assert(route >= 0 && route < SOUND_PLAYBACK_COUNT);
    return names[route] ? names[route] : "";
}

typedef struct {
    int opens, closes, voices, samples;
} device_t;

static device_t primary, alternate, system_default;
static int missing, no_default;

static void *
open_output(const char *name)
{
    device_t *dev;
    if (!strcmp(name, "A"))
        dev = &primary;
    else if (!strcmp(name, "B"))
        dev = &alternate;
    else if (!*name && !no_default)
        dev = &system_default;
    else {
        missing++;
        return NULL;
    }
    assert(dev->opens == dev->closes);
    dev->opens++;
    return dev;
}

static void
close_output(void *device)
{
    device_t *dev = device;
    assert(dev->opens == dev->closes + 1 && !dev->voices);
    dev->closes++;
}

static void *
open_voice(void *device, int rate, int size)
{
    device_t *dev = device;
    assert(rate == SOUND_FREQ && size == 2);
    dev->voices++;
    return dev;
}

static void
close_voice(void *device, void *voice)
{
    device_t *dev = device;
    assert(voice == device && dev->voices > 0);
    dev->voices--;
}

static void
submit(void *device, void *voice, const void *buf, int size, int gain)
{
    device_t *dev = device;
    assert(device == voice && dev->voices > 0 && size == 2 && !gain);
    dev->samples += *(const int16_t *) buf;
}

const sound_backend_t sound_backend_xaudio2 = {
    .internal_name = "xaudio2",
    .init          = open_output,
    .close         = close_output,
    .init_source   = open_voice,
    .close_source  = close_voice,
    .give_buffer   = submit
};

static void
test_playback(void)
{
    const int16_t one[2] = { 1, 0 }, ten[2] = { 10, 0 };
    const int backend = sound_backend_get_from_internal_name("xaudio2");
    sound_backend_current = backend;
    strcpy(sound_output_device, "A");
    names[0] = "A";
    names[SOUND_PLAYBACK_SPEAKER] = "B";
    names[SOUND_PLAYBACK_FDD] = "B";
    names[SOUND_PLAYBACK_CD] = "unplugged";
    sound_backend_init();
    assert(!primary.opens && !alternate.opens);
    void *card = sound_backend_init_source(SOUND_FREQ, 2, 0);
    void *speaker = sound_backend_init_source(SOUND_FREQ, 2, SOUND_PLAYBACK_SPEAKER);
    void *drive = sound_backend_init_source(SOUND_FREQ, 2, SOUND_PLAYBACK_FDD);
    void *cd = sound_backend_init_source(SOUND_FREQ, 2, SOUND_PLAYBACK_CD);
    assert(primary.voices == 2 && alternate.voices == 2 && missing == 1);
    sound_backend_give_buffer(card, one, 2, 0);
    sound_backend_give_buffer(speaker, ten, 2, 0);
    sound_backend_give_buffer(cd, one, 2, 0);
    sound_backend_give_buffer(drive, ten, 2, 0);
    assert(primary.samples == 2 && alternate.samples == 20);
    /* A device rate change or a pending UI edit must not switch outputs. */
    sound_backend_close_source(cd);
    names[SOUND_PLAYBACK_CD] = "B";
    cd = sound_backend_init_source(SOUND_FREQ, 2, SOUND_PLAYBACK_CD);
    assert(primary.voices == 2 && missing == 1);
    sound_backend_current = 0;
    sound_backend_close_source(card);
    sound_backend_close_source(cd);
    sound_backend_close_source(drive);
    sound_backend_close_source(speaker);
    sound_backend_close();
    assert(primary.closes == 1 && alternate.closes == 1);

    sound_backend_current = backend;
    strcpy(sound_output_device, "missing");
    sound_backend_init();
    card = sound_backend_init_source(SOUND_FREQ, 2, 1);
    assert(system_default.voices == 1);
    sound_backend_close_source(card);
    sound_backend_close();
    no_default = 1;
    sound_backend_init();
    assert(!sound_backend_init_source(SOUND_FREQ, 2, 1));
    cd = sound_backend_init_source(SOUND_FREQ, 2, SOUND_PLAYBACK_CD);
    assert(alternate.voices == 1);
    sound_backend_close_source(cd);
    sound_backend_close();
    sound_backend_current = 0;
    sound_backend_init();
    assert(!sound_backend_init_source(SOUND_FREQ, 2, 0));
    sound_backend_close();
}

int
main(void)
{
    test_playback();
    test_capture();
    assert(!mutexes[0] && !mutexes[1]);
    return 0;
}
