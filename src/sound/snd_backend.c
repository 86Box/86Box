/*
* 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Sound backend management.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2026 Miran Grca.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/sound.h>
#include <86box/thread.h>

#define BACKEND (&sound_backend_openal)

static void    *cur_backend = NULL;
static void    *cur_input   = NULL;
static mutex_t *input_mutex = NULL;

const char *
sound_backend_get_output_devices(void)
{
    if (BACKEND->get_output_devices != NULL)
        return BACKEND->get_output_devices();

    return NULL;
}

const char *
sound_backend_get_input_devices(void)
{
    if (BACKEND->get_input_devices != NULL)
        return BACKEND->get_input_devices();

    return NULL;
}

int
sound_backend_get_supported_rates(const char *device_name, int *rates_out, const int max_rates)
{
    int count = 0;

    if (BACKEND->get_device_supported_rates != NULL)
        count = BACKEND->get_device_supported_rates(device_name, rates_out, max_rates);

    if (count == 0) {
        /* The backend can not tell, so offer the usual ones. */
        if (max_rates > 0)
            rates_out[count++] = FREQ_44100;
        if (max_rates > 1)
            rates_out[count++] = FREQ_48000;
    }

    return count;
}

const char *
sound_backend_get_resamplers(int *default_index)
{
    *default_index = -1;

    if (BACKEND->get_resamplers != NULL)
        return BACKEND->get_resamplers(default_index);

    return NULL;
}

void
sound_backend_give_buffer(void *src, const void *buf, const int size, const int gain)
{
    if ((src != NULL) && (cur_backend != NULL) && (BACKEND->give_buffer != NULL))
        BACKEND->give_buffer(cur_backend, src, buf, size, gain);
}

void
sound_backend_close_source(void *src)
{
    if ((src != NULL) && (cur_backend != NULL) && (BACKEND->close_source != NULL))
        BACKEND->close_source(cur_backend, src);
}

void *
sound_backend_init_source(const int sample_rate, const int buffer_size)
{
    void *new_src = NULL;

    if ((cur_backend != NULL) && (BACKEND->init_source != NULL))
        new_src = BACKEND->init_source(cur_backend, sample_rate, buffer_size);

    return new_src;
}

/* A source at another rate that takes over from old. A backend that can lets
   old play what it still has queued first; otherwise that is dropped. */
void *
sound_backend_replace_source(void *old, const int sample_rate, const int buffer_size)
{
    if ((old != NULL) && (cur_backend != NULL) && (BACKEND->replace_source != NULL))
        return BACKEND->replace_source(cur_backend, old, sample_rate, buffer_size);

    sound_backend_close_source(old);

    return sound_backend_init_source(sample_rate, buffer_size);
}

void
sound_backend_close(void)
{
    sound_source_close_all();

    sound_backend_input_close();

    if ((cur_backend != NULL) && (BACKEND->close != NULL))
        BACKEND->close(cur_backend);

    cur_backend = NULL;
}

void
sound_backend_init(void)
{
    if (input_mutex == NULL)
        input_mutex = thread_create_mutex();

    if (BACKEND->init != NULL)
        cur_backend = BACKEND->init();

    sound_source_reopen_all();
}

/* Input. The capture handle is shared with the sound poll thread, hence the
   mutex. */
static void
sound_backend_input_lock(void)
{
    if (input_mutex != NULL)
        thread_wait_mutex(input_mutex);
}

static void
sound_backend_input_unlock(void)
{
    if (input_mutex != NULL)
        thread_release_mutex(input_mutex);
}

void
sound_backend_input_open(void)
{
    /* Opening a capture device can take a while, so do it without holding
       the lock the emulation thread needs to poll the input. */
    sound_backend_input_lock();
    void     *handle = cur_backend;
    const int need   = (cur_input == NULL) && sound_input_enabled && (handle != NULL) && (BACKEND->init_input != NULL);
    sound_backend_input_unlock();

    if (!need)
        return;

    void *in = BACKEND->init_input(handle, (sb_input_rate == FREQ_48000) ? FREQ_48000 : FREQ_44100);

    sound_backend_input_lock();
    if ((in != NULL) && (cur_input == NULL) && (cur_backend == handle)) {
        cur_input = in;
        sound_backend_input_unlock();
        return;
    }
    sound_backend_input_unlock();

    if ((in != NULL) && (BACKEND->close_input != NULL))
        BACKEND->close_input(handle, in);
}

void
sound_backend_input_close(void)
{
    sound_backend_input_lock();

    if (cur_input != NULL) {
        if (BACKEND->close_input != NULL)
            BACKEND->close_input(cur_backend, cur_input);

        cur_input = NULL;
    }

    sound_backend_input_unlock();
}

int
sound_backend_input_available(void)
{
    sound_backend_input_lock();
    const int available = (cur_input != NULL);
    sound_backend_input_unlock();

    return available;
}

void
sound_backend_input_start(void)
{
    sound_backend_input_lock();

    if ((cur_input != NULL) && (BACKEND->start_input != NULL))
        BACKEND->start_input(cur_backend, cur_input);

    sound_backend_input_unlock();
}

void
sound_backend_input_stop(void)
{
    sound_backend_input_lock();

    if ((cur_input != NULL) && (BACKEND->stop_input != NULL))
        BACKEND->stop_input(cur_backend, cur_input);

    sound_backend_input_unlock();
}

int
sound_backend_input_get_rate(void)
{
    int rate = 0;

    sound_backend_input_lock();

    if ((cur_input != NULL) && (BACKEND->get_input_rate != NULL))
        rate = BACKEND->get_input_rate(cur_backend, cur_input);

    sound_backend_input_unlock();

    return rate;
}

void
sound_backend_input_get_data(int16_t *buf, size_t *len)
{
    if ((buf == NULL) || (len == NULL))
        return;

    sound_backend_input_lock();

    if ((cur_input != NULL) && (BACKEND->get_input_data != NULL))
        BACKEND->get_input_data(cur_backend, cur_input, buf, len);
    else
        *len = 0;

    sound_backend_input_unlock();
}
