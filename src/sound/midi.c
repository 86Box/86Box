/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          MIDI device core module.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          Bit,
 *          DOSBox Team,
 *
 *          Copyright 2016-2020 Miran Grca.
 *          Copyright 2016-2020 Bit.
 *          Copyright 2008-2020 DOSBox Team.
 */
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifdef QT_RECORDING
#    include <86box/recording.h>
#endif
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/midi.h>
#include <86box/input_routing.h>
#include <86box/sound.h>
#include <86box/timer.h>
#include <86box/plat.h>

#define MIDI_SYSEX_TIMEOUT_MS 5000

/* MIDI input arrives on the host MIDI API's thread, but the handlers raise
   IRQ's and change device state, so it is queued here and delivered by a
   timer on the emulation thread. The queue has a single producer (the host
   thread) and a single consumer (the timer), so each side owns one index:
   the producer advances the tail and the consumer advances the head. Both
   count up freely and are reduced modulo the queue size, which must be a
   power of 2 for that to survive the counters wrapping around. */
#define MIDI_IN_QUEUE_SIZE 256
#define MIDI_IN_POLL_US    320.0 /* one byte at 31250 baud */
/* Polls a SysEx message may go without any handler taking a byte before the
   handlers still waiting for room are aborted: MIDI_SYSEX_TIMEOUT_MS of
   emulated time. */
#define MIDI_IN_SYSEX_STALL_POLLS ((uint32_t) (MIDI_SYSEX_TIMEOUT_MS * 1000.0 / MIDI_IN_POLL_US))

typedef struct midi_in_queue_entry_t {
    uint8_t *heap;
    uint32_t len;
    uint8_t  bytes[3];
} midi_in_queue_entry_t;

static midi_in_queue_entry_t midi_in_queue[MIDI_IN_QUEUE_SIZE];
static atomic_uint           midi_in_queue_head        = 0;
static atomic_uint           midi_in_queue_tail        = 0;
static pc_timer_t            midi_in_timer;
static int                   midi_in_sysex_active      = 0;
static uint32_t              midi_in_sysex_stall       = 0;

int        midi_output_device_current = 0;
int        midi_input_device_current  = 0;

midi_t *midi_out = NULL;
midi_t *midi_in  = NULL;

const device_t *midi_out_device = NULL;
const device_t *midi_in_device  = NULL;

midi_in_handler_t *mih_first = NULL;
midi_in_handler_t *mih_last = NULL;
midi_in_handler_t *mih_cur = NULL;

uint8_t MIDI_InSysexBuf[SYSEX_SIZE];

uint8_t MIDI_evt_len[256] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0x00 */
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0x10 */
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0x20 */
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0x30 */
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0x40 */
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0x50 */
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0x60 */
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0x70 */

    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, /* 0x80 */
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, /* 0x90 */
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, /* 0xa0 */
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, /* 0xb0 */

    2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, /* 0xc0 */
    2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, /* 0xd0 */

    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, /* 0xe0 */

    0, 2, 3, 2, 0, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 0 /* 0xf0 */
};

typedef struct
{
    const device_t *device;
} MIDI_OUT_DEVICE, MIDI_IN_DEVICE;

static const MIDI_OUT_DEVICE midi_out_devices[] = {
    // clang-format off
    { &device_none          },
#ifdef USE_FLUIDSYNTH
    { &fluidsynth_device    },
#endif /* USE_FLUIDSYNTH */
#ifdef USE_MUNT
    { &mt32_old_device      },
    { &mt32_new_device      },
    { &cm32l_device         },
    { &cm32ln_device        },
#endif /*USE_MUNT */
    { &opl4_midi_device     },
#ifdef USE_SOUNDCANVAS
    { &soundcanvas_device   },
    { &emu88_device         },
#endif /* USE_SOUNDCANVAS */
#ifdef USE_RTMIDI
    { &rtmidi_output_device },
#endif /* USE_RTMIDI */
    { NULL                  }
    // clang-format on
};

static const MIDI_IN_DEVICE midi_in_devices[] = {
    // clang-format off
    { &device_none         },
#ifdef USE_RTMIDI
    { &rtmidi_input_device },
#endif /* USE_RTMIDI */
    { NULL                 }
    // clang-format on
};

int
midi_out_device_available(int card)
{
    if (midi_out_devices[card].device)
        return device_available(midi_out_devices[card].device);

    return 1;
}

const device_t *
midi_out_device_getdevice(int card)
{
    return midi_out_devices[card].device;
}

int
midi_out_device_has_config(int card)
{
    if (!midi_out_devices[card].device)
        return 0;
    return midi_out_devices[card].device->config ? 1 : 0;
}

const char *
midi_out_device_get_internal_name(int card)
{
    return device_get_internal_name(midi_out_devices[card].device);
}

int
midi_out_device_get_from_internal_name(char *s)
{
    int c = 0;

    while (midi_out_devices[c].device != NULL) {
        if (!strcmp(midi_out_devices[c].device->internal_name, s))
            return c;
        c++;
    }

    return 0;
}

void
midi_out_device_init(void)
{
    if ((midi_output_device_current > 0) && midi_out_devices[midi_output_device_current].device) {
        midi_out_device = midi_out_devices[midi_output_device_current].device;
        device_add(midi_out_device);
    }
}

static unsigned int midi_out_generation;
#define MIDI_OUT_QUEUE_SIZE 1024

/* Space successive host SysEx packets without sleeping on the emulation
   thread. Short messages only queue to preserve order behind unsent SysEx. */
typedef struct midi_out_entry_t {
    uint8_t      msg[8];
    uint8_t     *sysex;
    unsigned int len;
    double       pace_us;
} midi_out_entry_t;

static midi_out_entry_t midi_out_queue[MIDI_OUT_QUEUE_SIZE];
static unsigned int     midi_out_queue_head = 0;
static unsigned int     midi_out_queue_count = 0;
static pc_timer_t       midi_out_timer;

static void
midi_out_dispatch(midi_out_entry_t *e)
{
    if (e->sysex) {
        if (midi_out->m_out_device->play_sysex)
            midi_out->m_out_device->play_sysex(e->sysex, e->len);
        free(e->sysex);
        e->sysex = NULL;
    } else if (midi_out->m_out_device->play_msg)
        midi_out->m_out_device->play_msg(e->msg);
}

static void
midi_out_timer_poll(void *priv)
{
    midi_out_entry_t *e;

    if (!midi_out || !midi_out->m_out_device || !midi_out_queue_count) {
        timer_disable(&midi_out_timer);
        return;
    }

    /* Release one SysEx and the short messages that follow it. */
    do {
        e = &midi_out_queue[midi_out_queue_head];
        midi_out_queue_head = (midi_out_queue_head + 1) % MIDI_OUT_QUEUE_SIZE;
        midi_out_queue_count--;
        midi_out_dispatch(e);
        if (e->pace_us > 0.0)
            timer_on_auto(&midi_out_timer, e->pace_us);
    } while (midi_out_queue_count && !midi_out_queue[midi_out_queue_head].sysex);
}

static void
midi_out_submit(uint8_t *msg, unsigned int msg_len, uint8_t *sysex, unsigned int sysex_len, double pace_us)
{
    midi_out_entry_t  tmp = { 0 };
    midi_device_t    *dev = midi_out->m_out_device;

    /* The transmitting port has already clocked these bytes. Only queue
       short messages to preserve order behind pending host SysEx. */
    if (!sysex && !midi_out_queue_count) {
        if (dev->play_msg)
            dev->play_msg(msg);
        return;
    }
    if (sysex && !midi_out_queue_count && !timer_is_enabled(&midi_out_timer)) {
        if (dev->play_sysex)
            dev->play_sysex(sysex, sysex_len);
        if (dev->pace_sysex)
            timer_on_auto(&midi_out_timer, pace_us);
        return;
    }

    /* A writer ignoring busy must not force earlier packets out ahead of
       their deadlines. Drop the incoming message whole on overrun. */
    if (midi_out_queue_count == MIDI_OUT_QUEUE_SIZE) {
        pclog("MIDI: output queue overrun\n");
        return;
    }

    if (sysex) {
        tmp.sysex = (uint8_t *) malloc(sysex_len);
        if (!tmp.sysex)
            return;
        memcpy(tmp.sysex, sysex, sysex_len);
        tmp.len = sysex_len;
    } else {
        memcpy(tmp.msg, msg, msg_len);
        tmp.len = msg_len;
    }
    tmp.pace_us = pace_us;

    midi_out_queue[(midi_out_queue_head + midi_out_queue_count) % MIDI_OUT_QUEUE_SIZE] = tmp;
    midi_out_queue_count++;
}

static void
midi_out_queue_clear(void)
{
    timer_stop(&midi_out_timer);
    while (midi_out_queue_count) {
        free(midi_out_queue[midi_out_queue_head].sysex);
        midi_out_queue[midi_out_queue_head].sysex = NULL;
        midi_out_queue_head = (midi_out_queue_head + 1) % MIDI_OUT_QUEUE_SIZE;
        midi_out_queue_count--;
    }
}

void
midi_out_init(midi_device_t *device)
{
    midi_out = (midi_t *) calloc(1, sizeof(midi_t));

    midi_out->m_out_device = device;

    midi_out_generation++;
    midi_out_queue_head  = 0;
    midi_out_queue_count = 0;
    timer_add(&midi_out_timer, midi_out_timer_poll, NULL, 0);
}

static void midi_in_poll(void *priv);

void
midi_in_init(midi_device_t *device, midi_t **mididev)
{
    *mididev = (midi_t *) calloc(1, sizeof(midi_t));

    (*mididev)->m_in_device = device;

    /* Do not reset the queue here: the host MIDI API may already be
       delivering input. */
    timer_add(&midi_in_timer, midi_in_poll, NULL, 0);
    timer_on_auto(&midi_in_timer, MIDI_IN_POLL_US);
}

/* Only called once the MIDI input device is closed, so nothing is producing. */
static void
midi_in_queue_clear(void)
{
    unsigned int head = atomic_load_explicit(&midi_in_queue_head, memory_order_relaxed);
    unsigned int tail = atomic_load_explicit(&midi_in_queue_tail, memory_order_acquire);

    for (; head != tail; head++) {
        midi_in_queue_entry_t *entry = &midi_in_queue[head % MIDI_IN_QUEUE_SIZE];
        if (entry->len > sizeof(entry->bytes))
            free(entry->heap);
    }
    atomic_store_explicit(&midi_in_queue_head, head, memory_order_release);
    midi_in_sysex_active = 0;
}

void
midi_out_close(void)
{
    midi_out_queue_clear();

    if (midi_out && midi_out->m_out_device) {
        free(midi_out->m_out_device);
        midi_out->m_out_device = NULL;
    }

    if (midi_out) {
        free(midi_out);
        midi_out = NULL;
    }
}

void
midi_in_close(void)
{
    timer_disable(&midi_in_timer);
    midi_in_queue_clear();

    if (midi_in && midi_in->m_in_device) {
        free(midi_in->m_in_device);
        midi_in->m_in_device = NULL;
    }

    if (midi_in) {
        free(midi_in);
        midi_in = NULL;
    }
}

void
midi_poll(void)
{
    if (midi_out && midi_out->m_out_device && midi_out->m_out_device->poll)
        midi_out->m_out_device->poll();
}

void
play_msg(uint8_t *msg)
{
    if (midi_out->m_out_device->play_msg)
        midi_out->m_out_device->play_msg(msg);
}

void
play_sysex(uint8_t *sysex, unsigned int len)
{
    if (midi_out->m_out_device->play_sysex)
        midi_out->m_out_device->play_sysex(sysex, len);
}

int
midi_in_device_available(int card)
{
    if (midi_in_devices[card].device)
        return device_available(midi_in_devices[card].device);

    return 1;
}

const device_t *
midi_in_device_getdevice(int card)
{
    return midi_in_devices[card].device;
}

int
midi_in_device_has_config(int card)
{
    if (!midi_in_devices[card].device)
        return 0;
    return midi_in_devices[card].device->config ? 1 : 0;
}

const char *
midi_in_device_get_internal_name(int card)
{
    return device_get_internal_name(midi_in_devices[card].device);
}

int
midi_in_device_get_from_internal_name(char *s)
{
    int c = 0;

    while (midi_in_devices[c].device != NULL) {
        if (!strcmp(midi_in_devices[c].device->internal_name, s))
            return c;
        c++;
    }

    return 0;
}

void
midi_in_device_init(void)
{
    if ((midi_input_device_current > 0) && midi_in_devices[midi_input_device_current].device) {
        midi_in_device = midi_in_devices[midi_input_device_current].device;
        device_add(midi_in_device);
    }
}

void
midi_config_changed(void)
{
    if (midi_out_device) {
        device_close(midi_out_device);
        midi_out_device = NULL;
    }

    midi_out_close();

    if (midi_in_device) {
        device_close(midi_in_device);
        midi_in_device = NULL;
    }

    midi_in_close();

    sound_output_close();

    /* The new device sets the MIDI stream's sample rate and buffer size
       (al_set_midi) when it opens, so open it before the output. */
    midi_out_device_init();
    midi_in_device_init();

    sound_output_init();
}

void
midi_raw_out_rt_byte(uint8_t val)
{
    if (!midi_in)
        return;

    if (!midi_in->midi_realtime)
        return;

    if (!midi_in->midi_clockout && (val == 0xf8))
        return;

    if (!midi_out || !midi_out->m_out_device)
        return;

    midi_out->midi_rt_buf[0] = val;
    play_msg(midi_out->midi_rt_buf);
}

void
midi_raw_out_thru_rt_byte(uint8_t val)
{
    if (midi_in && midi_in->thruchan)
        midi_raw_out_rt_byte(val);
}

void
midi_stream_write(midi_t *stream, uint8_t val)
{
#ifdef QT_RECORDING
    recording_midi(stream, val);
#endif
    double pace_us;

    if (!midi_out || !midi_out->m_out_device)
        return;

    /* A live output change invalidates partial messages on every port. */
    if (stream->generation != midi_out_generation) {
        stream->midi_status  = 0;
        stream->midi_pos     = 0;
        stream->midi_cmd_pos = 0;
        stream->midi_cmd_len = 0;
        stream->generation   = midi_out_generation;
    }

    if (midi_out->m_out_device->write && midi_out->m_out_device->write(val))
        return;

    /* Test for a realtime MIDI message */
    if (val >= 0xf8) {
        stream->midi_rt_buf[0] = val;
        midi_out_submit(stream->midi_rt_buf, 1, NULL, 0, 0.0);
        if (val == 0xff)
            midi_reset();
        return;
    }

    /* Test for a active sysex transfer */
    if (stream->midi_status == 0xf0) {
        if (!(val & 0x80)) {
            if (stream->midi_pos < (SYSEX_SIZE - 1))
                stream->midi_sysex_data[stream->midi_pos++] = val;
            return;
        } else {
            stream->midi_sysex_data[stream->midi_pos++] = 0xf7;

            if ((stream->midi_sysex_start) && (stream->midi_pos >= 4) && (stream->midi_pos <= 9) && (stream->midi_sysex_data[1] == 0x41) && (stream->midi_sysex_data[3] == 0x16)) {
                /* pclog("MIDI: Skipping invalid MT-32 SysEx MIDI message\n"); */
            } else {
                if (stream->midi_sysex_start) {
                    if (stream->midi_sysex_data[5] == 0x7f)
                        stream->midi_sysex_delay = 290; /* All parameters reset */
                    else if ((stream->midi_sysex_data[5] == 0x10) && (stream->midi_sysex_data[6] == 0x00) && (stream->midi_sysex_data[7] == 0x04))
                        stream->midi_sysex_delay = 145; /* Viking Child */
                    else if ((stream->midi_sysex_data[5] == 0x10) && (stream->midi_sysex_data[6] == 0x00) && (stream->midi_sysex_data[7] == 0x01))
                        stream->midi_sysex_delay = 30; /* Dark Sun 1 */
                    else
                        stream->midi_sysex_delay = (unsigned int) (((double) (stream->midi_pos) * 1.25) / 3.125) + 2;

                    stream->midi_sysex_start = plat_get_ticks();
                }

                /* Pace SysEx to the 31.25 kbaud MIDI rate (10 bits per byte),
                   with a 40 ms minimum gap between Roland DT1 messages. */
                pace_us = stream->midi_pos * MIDI_BYTE_US;
                if ((stream->midi_pos > 4) && (stream->midi_sysex_data[1] == 0x41) && (stream->midi_sysex_data[4] == 0x12) && (pace_us < 40000.0))
                    pace_us = 40000.0;
                if (stream->midi_sysex_start && ((stream->midi_sysex_delay * 1000.0) > pace_us))
                    pace_us = stream->midi_sysex_delay * 1000.0;
                midi_out_submit(NULL, 0, stream->midi_sysex_data, stream->midi_pos, pace_us);
            }
        }
    }

    if (val & 0x80) {
        stream->midi_status  = val;
        stream->midi_cmd_pos = 0;
        if ((val == 0xf5) && midi_out->m_out_device->port_select)
            stream->midi_cmd_len = 2;
        else
            stream->midi_cmd_len = MIDI_evt_len[val];
        if (stream->midi_status == 0xf0) {
            stream->midi_sysex_data[0] = 0xf0;
            stream->midi_pos           = 1;
        }
    }

    if (stream->midi_cmd_len) {
        stream->midi_cmd_buf[stream->midi_cmd_pos++] = val;
        if (stream->midi_cmd_pos >= stream->midi_cmd_len) {
            midi_out_submit(stream->midi_cmd_buf, stream->midi_cmd_len, NULL, 0, 0.0);
            if (stream->midi_status == 0xf5) {
                /* System Common messages have no running status. */
                stream->midi_status  = 0;
                stream->midi_cmd_pos = 0;
                stream->midi_cmd_len = 0;
            } else
                stream->midi_cmd_pos = 1;
        }
    }
}

void
midi_raw_out_byte(uint8_t val)
{
    midi_stream_write(midi_out, val);
}

/* 8N1 at 31,250 baud. Advance from the previous deadline so a late CPU
   timeslice does not add a little latency to every byte of a transfer. */
static void
midi_tx_tick(void *priv)
{
    midi_tx_t *tx = priv;
    uint8_t    val = tx->fifo[tx->head];

    tx->head = (tx->head + 1) % tx->size;
    if (--tx->count)
        timer_advance_u64(&tx->timer, MIDI_BYTE_US * TIMER_USEC);

    if (tx->stream.generation == midi_out_generation)
        midi_stream_write(&tx->stream, val);
    if (tx->complete)
        tx->complete(tx->priv);
}

void
midi_tx_reset(midi_tx_t *tx)
{
    timer_disable(&tx->timer);
    tx->head = tx->count = 0;
    memset(&tx->stream, 0, sizeof(tx->stream));
    tx->stream.generation = midi_out_generation;
}

void
midi_tx_init(midi_tx_t *tx, uint8_t *fifo, unsigned int size, void (*complete)(void *), void *priv)
{
    if (!size || (!fifo && (size > sizeof(tx->data))))
        fatal("Invalid MIDI transmitter size");

    tx->fifo     = fifo ? fifo : tx->data;
    tx->size     = size;
    tx->complete = complete;
    tx->priv     = priv;
    timer_add(&tx->timer, midi_tx_tick, tx, 0);
    midi_tx_reset(tx);
}

void
midi_tx_write(midi_tx_t *tx, uint8_t val)
{
    if (tx->stream.generation != midi_out_generation)
        midi_tx_reset(tx);
    if (!midi_tx_ready(tx))
        return;

    tx->fifo[(tx->head + tx->count) % tx->size] = val;
    if (++tx->count == 1)
        timer_set_delay_u64(&tx->timer, MIDI_BYTE_US * TIMER_USEC);
}

void
midi_clear_buffer(void)
{
    if (!midi_out)
        return;

    midi_out->midi_pos     = 0;
    midi_out->midi_status  = 0x00;
    midi_out->midi_cmd_pos = 0;
    midi_out->midi_cmd_len = 0;
}

static void
midi_in_handler_port(const char *port, int set,
                void (*msg)(void *priv, uint8_t *msg, uint32_t len),
                int (*sysex)(void *priv, uint8_t *buffer, uint32_t len, int abort),
                int (*remain)(void *priv),
                void *priv)
{
    midi_in_handler_t *temp = NULL;
    midi_in_handler_t *next;

    if (set) {
        /* Add MIDI IN handler. */
        if ((mih_first == NULL) && (mih_last != NULL))
            fatal("Last MIDI IN handler present with no first MIDI IN handler\n");

        if ((mih_first != NULL) && (mih_last == NULL))
            fatal("First MIDI IN handler present with no last MIDI IN handler\n");

        temp = (midi_in_handler_t *) calloc(1, sizeof(midi_in_handler_t));
        if (!temp)
            return;
        char key[INPUT_ROUTE_KEY_SIZE];
        input_route_owner_key(key, sizeof(key), port);
        temp->mask = input_route_midi(key);
        /* Some cards use receive_input to gate their sole MPU or the MIDI
           block inside an attached compatibility device. */
        const device_context_t *owner = device_context_get_owner();
        if (!temp->mask && !strcmp(port, "/mpu") && owner->dev && owner->dev->config) {
            bool direct = false;
            bool separate_mpu = false;
            for (const device_config_t *cfg = owner->dev->config; cfg->type != CONFIG_END; ++cfg) {
                if (!cfg->name)
                    continue;
                direct |= !strcmp(cfg->name, "receive_input");
                separate_mpu |= !strcmp(cfg->name, "receive_input401");
            }
            if (direct && !separate_mpu) {
                input_route_owner_key(key, sizeof(key), "/midi");
                temp->mask = input_route_midi(key);
            }
        }
        temp->msg    = msg;
        temp->sysex  = sysex;
        temp->remain = remain;
        temp->priv   = priv;

        if (mih_last == NULL)
            mih_first = mih_last = temp;
        else {
            temp->prev = mih_last;
            mih_last->next = temp;
            mih_last   = temp;
        }
    } else if ((mih_first != NULL) && (mih_last != NULL)) {
        temp = mih_first;

        while (1) {
            if (temp == NULL)
                break;

            next = temp->next;
            if ((temp->msg == msg) && (temp->sysex == sysex) && (temp->remain == remain) && (temp->priv == priv)) {
                if (temp->prev != NULL)
                    temp->prev->next = temp->next;
                else
                    mih_first = temp->next;

                if (temp->next != NULL)
                    temp->next->prev = temp->prev;
                else
                    mih_last = temp->prev;

                free(temp);
            }
            temp = next;
        }
    }
}

void
midi_in_handler(int set, void (*msg)(void *, uint8_t *, uint32_t),
                int (*sysex)(void *, uint8_t *, uint32_t, int),
                int (*remain)(void *), void *priv)
{
    midi_in_handler_port("/midi", set, msg, sysex, remain, priv);
}

void
midi_in_mpu_handler(int set, void (*msg)(void *, uint8_t *, uint32_t),
                    int (*sysex)(void *, uint8_t *, uint32_t, int),
                    int (*remain)(void *), void *priv)
{
    midi_in_handler_port("/mpu", set, msg, sysex, remain, priv);
}

void
midi_in_handlers_clear(void)
{
    midi_in_handler_t *temp = mih_first;
    midi_in_handler_t *next;

    while (1) {
        if (temp == NULL)
            break;

        next = temp->next;
        free(temp);

        temp = next;

        if (next == NULL)
            break;
    }

    mih_first = mih_last = NULL;
}

/* Called on the host MIDI API's thread. */
static void
midi_in_queue_add(uint8_t *data, uint32_t len)
{
    unsigned int tail;

    if ((data == NULL) || (len == 0))
        return;

    if (input_route_monitor_midi_message(data[0]))
        return;
    tail = atomic_load_explicit(&midi_in_queue_tail, memory_order_relaxed);

    /* Wait for the emulation thread to make room, giving up after a while
       so a paused or stuck guest cannot hang the host MIDI API's thread.
       Acquire pairs with the release in midi_in_poll(), so the consumer is
       done with the entry before it is reused. */
    if ((tail - atomic_load_explicit(&midi_in_queue_head, memory_order_acquire)) >= MIDI_IN_QUEUE_SIZE) {
        const uint32_t start_time = plat_get_ticks();
        do {
            if ((plat_get_ticks() - start_time) > MIDI_SYSEX_TIMEOUT_MS)
                return;
            plat_delay_ms(1); /* msec */
        } while ((tail - atomic_load_explicit(&midi_in_queue_head, memory_order_acquire)) >= MIDI_IN_QUEUE_SIZE);
    }

    midi_in_queue_entry_t *entry = &midi_in_queue[tail % MIDI_IN_QUEUE_SIZE];

    uint8_t *storage = entry->bytes;
    if (len > sizeof(entry->bytes)) {
        storage = malloc(len);
        if (!storage)
            return;
        entry->heap = storage;
    }
    memcpy(storage, data, len);
    entry->len = len;

    /* Release publishes the entry's contents together with the new tail. */
    atomic_store_explicit(&midi_in_queue_tail, tail + 1, memory_order_release);
}

void
midi_in_msg(uint8_t *msg, uint32_t len)
{
    midi_in_queue_add(msg, len);
}

static int
midi_in_handlers_have_room(uint32_t channel, uint32_t len)
{
    for (midi_in_handler_t *temp = mih_first; temp != NULL; temp = temp->next) {
        if ((temp->mask & channel) && temp->msg && temp->remain && (temp->remain(temp->priv) < (len + 1)))
            return 0;
    }

    return 1;
}

static void
midi_in_deliver_msg(uint8_t *msg, uint32_t len, uint32_t channel)
{
    for (midi_in_handler_t *temp = mih_first; temp != NULL; temp = temp->next) {
        if ((temp->mask & channel) && temp->msg)
            temp->msg(temp->priv, msg, len);
    }
}

static void
midi_start_sysex(uint8_t *buffer, uint32_t len)
{
    for (midi_in_handler_t *temp = mih_first; temp != NULL; temp = temp->next) {
        temp->buf = buffer;
        temp->len = (temp->mask & 0x10000) ? len : 0;
    }
}

/* Offer each handler that hasn't taken the whole message yet its next byte,
   one byte per poll as it would arrive on the wire. A handler returns how
   many of the bytes it was given it didn't take, as there was no room for
   them. Sets *progress if any handler took its byte.
   Returns:
    0 = All handlers have taken the whole message;
    1 = There are still handlers to go. */
static int
midi_do_sysex(int *progress)
{
    int pending = 0;

    for (midi_in_handler_t *temp = mih_first; temp != NULL; temp = temp->next) {
        if (temp->len == 0)
            continue;

        if (!temp->sysex || !temp->sysex(temp->priv, temp->buf, 1, 0)) {
            temp->buf++;
            temp->len--;
            *progress = 1;
        }

        if (temp->len > 0)
            pending = 1;
        else
            temp->buf = NULL;
    }

    return pending;
}

void
midi_in_sysex(uint8_t *buffer, uint32_t len)
{
    midi_in_queue_add(buffer, len);
}

/* Returns 1 once the SysEx message has been delivered or abandoned. */
static int
midi_in_deliver_sysex(uint8_t *buffer, uint32_t len)
{
    int progress = 0;

    if (!midi_in_sysex_active) {
        midi_start_sysex(buffer, len);
        midi_in_sysex_active = 1;
        midi_in_sysex_stall  = 0;
    }

    if (midi_do_sysex(&progress)) {
        /* A long message takes a while at wire speed, so only give up once
           no handler has taken a byte for a while, not after a fixed time
           from the start. */
        if (progress)
            midi_in_sysex_stall = 0;
        if (++midi_in_sysex_stall <= MIDI_IN_SYSEX_STALL_POLLS)
            return 0; /* try again on the next poll */

        /* Abort the handlers that are still waiting for room. */
        for (midi_in_handler_t *temp = mih_first; temp != NULL; temp = temp->next) {
            if (temp->len == 0)
                continue;
            if (temp->sysex)
                temp->sysex(temp->priv, NULL, 0, 1); /* Call with abort=1 */
            temp->buf = NULL;
            temp->len = 0;
        }
    }

    midi_in_sysex_active = 0;
    return 1;
}

static void
midi_in_poll(UNUSED(void *priv))
{
    unsigned int head  = atomic_load_explicit(&midi_in_queue_head, memory_order_relaxed);
    uint32_t     bytes = 1;

    /* Acquire pairs with the release in midi_in_queue_add(), so the entry's
       contents are visible before it is read. */
    if (head != atomic_load_explicit(&midi_in_queue_tail, memory_order_acquire)) {
        midi_in_queue_entry_t *entry = &midi_in_queue[head % MIDI_IN_QUEUE_SIZE];
        const bool allocated = entry->len > sizeof(entry->bytes);
        uint8_t *data = allocated ? entry->heap : entry->bytes;

        if (data[0] == 0xf0) {
            if (!midi_in_deliver_sysex(data, entry->len))
                goto next;
        } else {
            const uint32_t channel = input_route_midi_status_mask(data[0]);
            if (!midi_in_handlers_have_room(channel, entry->len))
                goto next;
            midi_in_deliver_msg(data, entry->len, channel);
            /* Hold the next message back for as long as this one takes on
               the wire. The host MIDI API hands over a chord or a burst all
               at once, and handing it to the device as fast as it arrives
               lets the device's queue fill faster than any real MIDI port
               could. A handler that services one byte per interrupt and
               re-enables interrupts before returning then nests once per
               queued byte, which overflowed MIDIMAN's MIDI TOOLS viewer's
               stack on IRQ 2. */
            bytes = entry->len;
        }

        if (allocated)
            free(data);
        atomic_store_explicit(&midi_in_queue_head, head + 1, memory_order_release);
    }

next:
    timer_advance_u64(&midi_in_timer, (uint64_t) (bytes * MIDI_IN_POLL_US * TIMER_USEC));
}

void
midi_reset(void)
{
    if (midi_out && midi_out->m_out_device && midi_out->m_out_device->reset)
        midi_out->m_out_device->reset();
}

/* Whether an output device is open: the configured one can fail to open,
   for example when its ROMs or its plugin are missing. */
int
midi_out_device_is_open(void)
{
    return midi_out && midi_out->m_out_device;
}

/* Reset messages a sequencer would send down the MIDI cable. A module only
   acts on those for its own family and ignores the others. */
static const uint8_t midi_reset_gm[]   = { 0xf0, 0x7e, 0x7f, 0x09, 0x01, 0xf7 };                               /* GM System On */
static const uint8_t midi_reset_gs[]   = { 0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7f, 0x00, 0x41, 0xf7 }; /* GS Reset */
static const uint8_t midi_reset_xg[]   = { 0xf0, 0x43, 0x10, 0x4c, 0x00, 0x00, 0x7e, 0x00, 0xf7 };             /* XG System On */
static const uint8_t midi_reset_mt32[] = { 0xf0, 0x41, 0x10, 0x16, 0x12, 0x7f, 0x00, 0x00, 0x00, 0x01, 0xf7 }; /* All parameters reset */

static void
midi_out_send_sysex(const uint8_t *sysex, unsigned int len)
{
    uint8_t buf[16];

    if (midi_out->m_out_device->play_sysex && (len <= sizeof(buf))) {
        memcpy(buf, sysex, len);
        midi_out->m_out_device->play_sysex(buf, len);
    }
}

/* Sends a command (a reset or All notes off) to the MIDI output device, from
   outside the guest. The messages go straight to the device, past the parser that assembles the
   guest's bytes, so a message the guest is in the middle of sending is
   neither cut nor mixed with them. The caller must have the emulation paused,
   as the device takes its messages from one thread at a time. */
void
midi_out_send_command(int cmd)
{
    uint8_t msg[4] = { 0 };

    if (!midi_out || !midi_out->m_out_device)
        return;

    switch (cmd) {
        case MIDI_CMD_GM_ON:
            midi_out_send_sysex(midi_reset_gm, sizeof(midi_reset_gm));
            break;
        case MIDI_CMD_GS_RESET:
            midi_out_send_sysex(midi_reset_gs, sizeof(midi_reset_gs));
            break;
        case MIDI_CMD_XG_ON:
            midi_out_send_sysex(midi_reset_xg, sizeof(midi_reset_xg));
            break;
        case MIDI_CMD_MT32_RESET:
            midi_out_send_sysex(midi_reset_mt32, sizeof(midi_reset_mt32));
            break;
        case MIDI_CMD_ALL_NOTES_OFF:
            if (!midi_out->m_out_device->play_msg)
                break;
            /* Sustain off, All Sound Off, Reset All Controllers and All Notes
               Off on every channel, as a sequencer's panic button does. */
            for (uint8_t chan = 0; chan < 16; chan++) {
                static const uint8_t controllers[] = { 0x40, 0x78, 0x79, 0x7b };

                for (uint8_t i = 0; i < sizeof(controllers); i++) {
                    msg[0] = 0xb0 | chan;
                    msg[1] = controllers[i];
                    msg[2] = 0x00;
                    midi_out->m_out_device->play_msg(msg);
                }
            }
            break;
        default:
            break;
    }
}
