/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Sound emulation core.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Jasmine Iwanek, <jriwanek@gmail.com>
 *
 *          Copyright 2008-2020 Sarah Walker.
 *          Copyright 2016-2025 Miran Grca.
 *          Copyright 2024-2026 Jasmine Iwanek.
 */
#include <math.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H

#include <86box/86box.h>
#include <86box/cdrom.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/midi.h>
#include <86box/plat.h>
#include <86box/thread.h>
#include <86box/snd_ac97.h>
#include <86box/timer.h>
#include <86box/snd_mpu401.h>
#include <86box/sound.h>
#include <86box/fdd_audio.h>
#include <86box/hdd_audio.h>
#include <86box/mem.h>
#include <86box/usb.h>
#include <86box/automation.h>
#include <86box/video_record.h>
#include <86box/runctl.h>
#include <86box/ini.h>
#include <86box/config.h>

typedef struct {
    const device_t *device;
} SOUND_CARD;

typedef struct {
    void (*put_buffer)(int16_t *buffer, int len, void *priv);
    void (*put_split)(int16_t *host, int16_t *line, int len, void *priv);
    void *priv;
} sound_in_handler_t;

typedef struct {
    void (*mix)(int16_t *buffer, int frames, int rate, void *priv);
    void *priv;
} sound_in_source_t;

int  sound_card_current[SOUND_CARD_MAX] = { 0, 0, 0, 0 };
/* No longer advanced: the sources of the cards carry their own clocks.
   Only kept as the fallback of components without one. */
int  sound_pos_global                   = 0;
static int sound_buf_len                = SOUNDBUFLEN;
int  music_pos_global                   = 0;
int  ym2151_pos_global                  = 0;
int  wavetable_pos_global               = 0;
int  sound_gain                         = 0;
int  cms_legacy                         = 0;
char sound_output_device[512]           = { 0 };
char sound_resampler[128]               = { 0 };

static void sound_stream_load_gains(void);
static void *sound_streams[I_MAX]                = { NULL };
static unsigned long long sound_stream_buf_sizes[I_MAX] = {
    0, (MUSICBUFLEN << 1), (WTBUFLEN << 1),     (CD_BUFLEN << 1),
    0, 0,                  (YM2151BUFLEN << 1), 0
};
static int   sound_output_initialized            = 0;
static int   sound_output_atexit_registered      = 0;

int  midi_freq                          = 44100;
int  midi_buf_size                      = 4410;

unsigned long long src_freqs[I_MAX] = {
    0, MUSIC_FREQ, WT_FREQ, CD_FREQ, 0, 0, YM2151_FREQ, 0
};

#define NUM_SOUND_HANDLERS 16
#define NUM_MUSIC_HANDLERS 16
#define NUM_YM2151_HANDLERS 16
#define NUM_WAVETABLE_HANDLERS 16
#define NUM_SOUND_IN_HANDLERS 16
#define NUM_SOUND_IN_SOURCES  4
#define SNDIN_REOPEN_TICKS 10
#define SNDIN_WEDGED_TICKS 500
#define SNDIN_HEALTHY_TICKS 250
#define SNDIN_MAX_WEDGE_ATTEMPTS 3

static sound_in_handler_t sound_in_handlers[NUM_SOUND_IN_HANDLERS] = { 0 };
static sound_in_source_t  sound_in_sources[NUM_SOUND_IN_SOURCES]   = { 0 };
static uint8_t            sound_in_sources_num                     = 0;

static double     cd_audio_volume_lut[256] = { 0.0 };

static thread_t  *sound_cd_thread_h = NULL;
static event_t   *sound_cd_event = NULL;
static event_t   *sound_cd_start_event = NULL;
static uint8_t    sound_in_handlers_num = 0;
static uint8_t    sound_in_started_input = 0;
static pc_timer_t cd_poll_timer = { 0 };
static uint64_t   cd_poll_latch = 0ULL;
static pc_timer_t sound_in_poll_timer = { 0 };
static uint64_t   sound_in_poll_latch = 0ULL;
static pc_timer_t midi_poll_timer = { 0 };
static uint64_t   midi_poll_latch = 0ULL;

static int16_t      cd_buffer[CDROM_NUM][CD_BUFLEN * 2];
static int16_t      cd_out_buffer_int16[CD_BUFLEN * 2];
static volatile int cdaudioon        = 0;
static int          cd_thread_enable = 0;

/* One CD audio block is one sector, so that cd_poll() advances the play
   position a sector at a time on emulated time. */
#if (CD_BUFLEN * 4) != RAW_SECTOR_SIZE
#    error CD_BUFLEN must be one CD sector
#endif

/* What each drive plays in one block, from cd_poll() to the CD thread. */
typedef struct cd_tick_t {
    int32_t  lba[CDROM_NUM];
    uint32_t gen[CDROM_NUM];
    uint8_t  muted; /* Emulated while running fast, so not for the host. */
} cd_tick_t;

#define CD_TICKS 128 /* About 1.7 s of blocks the CD thread may fall behind. */
static cd_tick_t        cd_ticks[CD_TICKS];
static atomic_uint      cd_tick_head = 0; /* Written by cd_poll(). */
static atomic_uint      cd_tick_tail = 0; /* Written by the CD thread. */

static void sound_give_block(const void *buf, uint8_t src, int size, int to_host);

static int sound_in_empty_reads = 0;
static int sound_in_reopen_ticks = 0;
static int sound_in_had_data = 0;
static int sound_in_recover_attempts = 0;
static int sound_in_good_ticks = 0;
static int sound_in_wedge_attempts = 0;
/* The host's input as it comes in, taken from here in emulated time. */
#define SOUND_IN_FIFO_FRAMES (SOUNDBUFLEN * 4)
static int16_t      sound_in_fifo[SOUND_IN_FIFO_FRAMES * 2];
static size_t       sound_in_fifo_len = 0;
static uint32_t     sound_in_want_rem = 0; /* rate % 50 carried between polls */
static int64_t      sound_in_lead_us  = 0; /* see sound_in_line_lead_us() */
static int16_t      sound_input_buffer[SOUNDBUFLEN * 2];      /* the host's input */
static int16_t      sound_input_line_buffer[SOUNDBUFLEN * 2]; /* the cabled devices */
static int16_t      sound_input_mix_buffer[SOUNDBUFLEN * 2];  /* both, for one-input cards */
/* The line in as the cards' output mixers hear it: what the cabled devices
   gave, kept for the monitors (sound_line_monitor_add) to play at their own
   rate. Pulled once, with the record path's line in, so that the devices are
   only asked for their audio once. */
#define LINE_RING_FRAMES 16384
static int16_t      sound_line_ring[LINE_RING_FRAMES * 2];
static uint64_t     sound_line_wr           = 0; /* frames written */
static int          sound_line_rate         = 0; /* the rate of those frames */
static uint32_t     sound_line_epoch        = 0; /* bumped when the rate changes */
static int          sound_line_monitors_num = 0;
/* Ring frame anchor_wr is meant to be heard at emulated time anchor_ts (32.32
   timer units); the frames after it follow at sound_line_rate. */
static uint64_t     sound_line_anchor_wr = 0;
static uint128_t    sound_line_anchor_ts = 0;

typedef struct sound_line_monitor_t {
    void *src;
    void (*gain)(void *priv, double *l, double *r);
    void *priv;

    uint64_t pos;  /* the next ring frame */
    uint32_t epoch;
    uint32_t frac; /* 16.16, between prev and the frame at pos */
    int16_t  prev[2];
    int      joined;
} sound_line_monitor_t;

static double       sound_in_tone_hz    = 0.0; /* test tone instead of the host's input */
static double       sound_in_tone_phase = 0.0;
static double       sound_in_tone_amp   = 16384.0;

static thread_t     *sound_fdd_thread_h = NULL;
static event_t      *sound_fdd_event = NULL;
static event_t      *sound_fdd_start_event = NULL;
static volatile int fddaudioon = 0;

static thread_t     *sound_hdd_thread_h = NULL;
static event_t      *sound_hdd_event = NULL;
static event_t      *sound_hdd_start_event = NULL;
static volatile int hddaudioon = 0;

static void (*filter_cd_audio)(int channel, double *buffer, void *priv) = NULL;
static void *filter_cd_audio_p                                          = NULL;

void (*filter_pc_speaker)(int channel, double *buffer, void *priv) = NULL;
void *filter_pc_speaker_p                                          = NULL;

void (*filter_midi)(int channel, double *buffer, void *priv) = NULL;
void *filter_midi_p                                          = NULL;

static const SOUND_CARD sound_cards[] = {
    // clang-format off
    { &device_none                  },
    { &device_internal              },
    /* ISA */
    { &adgold_device                },
    { &soundmaster_device           },
    { &cms_device                   },
    { &ess_488_device               },
    { &ess_1488_device              },
    { &imfc_device                  },
    { &imfc_hle_device              },
    { &ibm_speech_device            },
    { &ssi2001_device               },
    { &thunderboard_device          },
    { &mmb_device                   },
#ifdef USE_LIBSERIALPORT /*The following devices required LIBSERIALPORT*/
    { &opl2board_device             },
#endif
    { &pas_device                   },
    { &sb_1_device                  },
    { &sb_15_device                 },
    { &sb_2_device                  },
    { &sb_pro_v1_device             },
    { &sb_pro_v2_device             },
    { &entertainer_device           },
    { &pssj_isa_device              },
    { &saaym_device                 },
    { &tndy_device                  },
    /* ISA/Sidecar */
    { &adlib_device                 },
    { &soundmasterplus_device       },
    { &voicemasterkey_device        },
    { &isadacr0_device              },
    { &isadacr1_device              },
    { &soundman_device              },
    /* ISA16 */
    { &acermagic_s20_device         },
    { &ad1816_device                },
    { &aztpr16_device               },
    { &azt1605_device               },
    { &azt2316a_device              },
    { &azt2316r_device              },
    { &gus_pnp_compaq_device        },
    { &sb_goldfinch_device          },
    { &cs4232_device                },
    { &cs4235_device                },
    { &cs4236b_device               },
    { &sscape_device                },
    { &ess_688_device               },
    { &ess_ess0100_pnp_device       },
    { &ess_ess0968_pnp_688_device   },
    { &ess_1688_device              },
    { &ess_ess0102_pnp_device       },
    { &ess_ess0968_pnp_device       },
    { &ess_1788_device              },
    { &ess_1868_device              },
    { &ess_1869_device              },
    { &gus_device                   },
    { &gus_v34_device               },
    { &gus_v37_device               },
    { &gus_max_device               },
    { &gus_ace_device               },
    { &gus_extreme_device           },
    { &gus_pnp_device               },
    { &gus_pnp_new_device           },
    { &gus_pnp_nocd_device          },
    { &azt2320_device               },
    { &pasplus_device               },
    { &pas16_device                 },
    { &pas16d_device                },
    { &jazz16_device                },
    { &soundman_wave_device         },
    { &mirosound_pcm10_device       },
    { &mozart_device                },
    { &opti_82c930_device           },
    { &opti_82c931_device           },
    { &sb_16_device                 },
    { &sb_16_scsi2_device           },
    { &sb_16_pnp_device             },
    { &sb_16_pnp_ide_device         },
    { &sb_32_pnp_device             },
    { &sb_awe32_device              },
    { &sb_awe32_pnp_device          },
    { &sb_awe32_ide_pnp_device      },
    { &sb_awe64_value_device        },
    { &sb_awe64_device              },
    { &sb_awe64_ide_device          },
    { &sb_awe64_gold_device         },
    { &sb_vibra16c_device           },
    { &sb_vibra16cl_device          },
    { &sb_vibra16s_device           },
    { &sb_vibra16xv_device          },
    { &gus_vipermax_device          },
    { &wss_device                   },
    { &ymf701_device                },
    { &ymf718_device                },
    { &ymf719_device                },
    /* C-BUS */
    { &sb_16_ct2720_device           },
    { &pc98_14_device               },
    { &pc98_26k_device              },
    { &pc98_86_device               },
    { &pc98_118_device              },
    { &pc98_speakboard_device       },
    { &pc98_sparkboard_device       },
    /* MCA */
    { &adlib_mca_device             },
    { &ess_chipchat_16_mca_device   },
    { &acpa_mca_device              },
    { &ncr_business_audio_device    },
    { &sb_mcv_device                },
    { &sb_pro_mcv_device            },
    { &sb_16_reply_mca_device       },
    { &ess_soundpiper_16_mca_device },
    { &ess_soundpiper_32_mca_device },
    /* PCI */
    { &ymf_aw744pro2_device         },
    { &ymf_aw744l2_device           },
    { &vortex2_device               },
    { &cmi8338_device               },
    { &cmi8738_device               },
    { &es1370_device                },
    { &es1371_device                },
    { &ess_solo1_device             },
    { &ess_maestro2e_device         },
    { &mx400_device                 },
    { &sb_awe64d_device             },
    { &es1373_device                },
    { &ct5880_device                },
    { &ymf_waveforce192xg_device    },
    { &ymf724_device                },
    { &ymf724f_device               },
    { &ymf740_device                },
    { &ymf740c_device               },
    { &ymf744_device                },
    { &ymf754_device                },
    /* AC97 */
    { &ad1881_device                },
    { &cs4297a_device               },
#ifdef USE_SOFTMODEM
    { &si3036_device                },
#endif
    /* USB */
    { &usb_speaker_device           },
    { NULL                          }
    // clang-format on
};

#ifdef ENABLE_SOUND_LOG
int sound_do_log = ENABLE_SOUND_LOG;

static void
sound_log(const char *fmt, ...)
{
    va_list ap;

    if (sound_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define sound_log(fmt, ...)
#endif

int
sound_card_available(int card)
{
    if (sound_cards[card].device)
        return device_available(sound_cards[card].device);

    return 1;
}

const device_t *
sound_card_getdevice(int card)
{
    return sound_cards[card].device;
}

int
sound_card_has_config(int card)
{
    if (sound_cards[card].device == NULL)
        return 0;
    return device_has_config(sound_cards[card].device) ? 1 : 0;
}

int
sound_card_has_input(int card)
{
    if (sound_cards[card].device == NULL)
        return 0;
    return (sound_cards[card].device->flags & DEVICE_AUDIO_IN) ? 1 : 0;
}

const char *
sound_card_get_internal_name(int card)
{
    return device_get_internal_name(sound_cards[card].device);
}

int
sound_card_get_from_internal_name(const char *s)
{
    int c = 0;

    while (sound_cards[c].device != NULL) {
        if (!strcmp(sound_cards[c].device->internal_name, s))
            return c;
        c++;
    }

    return 0;
}

void
sound_card_init(void)
{
    for (uint8_t i = 0; i < SOUND_CARD_MAX; i++)
        if ((sound_card_current[i] > SOUND_INTERNAL) && (sound_cards[sound_card_current[i]].device))
            device_add_inst(sound_cards[sound_card_current[i]].device, i + 1);
}

static void
sound_cd_clean_buffers(void)
{
    memset(cd_out_buffer_int16, 0, (CD_BUFLEN * 2) * sizeof(int16_t));
}

static void
sound_cd_thread(UNUSED(void *param))
{
    int16_t  temp_buffer[2];
    int      channel_select[2];
    double   audio_vol_ll;
    double   audio_vol_rr;
    double   audio_vol_lr;
    double   audio_vol_rl;
    double   cd_buffer_temp[2] = { 0.0, 0.0 };

    thread_set_event(sound_cd_start_event);

    while (cdaudioon) {
        /* One block for each sector cd_poll() handed over, so the stream
           keeps to emulated time even when wake-ups merge. */
        const unsigned tail = atomic_load_explicit(&cd_tick_tail, memory_order_relaxed);

        if (tail == atomic_load_explicit(&cd_tick_head, memory_order_acquire)) {
            thread_wait_event(sound_cd_event, -1);
            thread_reset_event(sound_cd_event);
            continue;
        }

        const cd_tick_t *tick = &cd_ticks[tail % CD_TICKS];

        sound_cd_clean_buffers();

        temp_buffer[0] = temp_buffer[1] = 0;

        for (uint8_t i = 0; i < CDROM_NUM; i++) {
            /* Just in case the thread is in a loop when it gets terminated. */
            if (!cdaudioon)
                break;

            if ((cdrom[i].bus_type == CDROM_BUS_DISABLED) || (tick->lba[i] < 0))
                continue;
            const int ret = cdrom_audio_render(&(cdrom[i]), tick->lba[i], tick->gen[i],
                                               cd_buffer[i]);

            if (ret) {
                if (cdrom[i].get_volume) {
                    audio_vol_ll = cd_audio_volume_lut[cdrom[i].get_volume(cdrom[i].priv, 0)];
                    audio_vol_rr = cd_audio_volume_lut[cdrom[i].get_volume(cdrom[i].priv, 1)];
                    audio_vol_lr = cd_audio_volume_lut[cdrom[i].get_volume(cdrom[i].priv, 2)];
                    audio_vol_rl = cd_audio_volume_lut[cdrom[i].get_volume(cdrom[i].priv, 3)];
                } else {
                    audio_vol_ll = cd_audio_volume_lut[255];
                    audio_vol_rr = cd_audio_volume_lut[255];
                    audio_vol_lr = cd_audio_volume_lut[255];
                    audio_vol_rl = cd_audio_volume_lut[255];
                }

                if (cdrom[i].get_channel) {
                    channel_select[0] = (int) cdrom[i].get_channel(cdrom[i].priv, 0);
                    channel_select[1] = (int) cdrom[i].get_channel(cdrom[i].priv, 1);
                } else {
                    channel_select[0] = 1;
                    channel_select[1] = 2;
                }

                // uint16_t *cddab = (uint16_t *) cdrom[i].raw_buffer;
                for (int c = 0; c < CD_BUFLEN * 2; c += 2) {
                    /* Apply ATAPI channel select */
                    cd_buffer_temp[0] = cd_buffer_temp[1] = 0.0;

                    if (((audio_vol_ll + audio_vol_lr) != 0.0) && (channel_select[0] != 0)) {
                        /* Multiply Port 0 by the volumes in the process */
                        if (channel_select[0] & 1)
                            /* Channel 0 => Port 0 */
                            cd_buffer_temp[0] += ((double) cd_buffer[i][c]) * audio_vol_ll;
                        if (channel_select[0] & 2)
                            /* Channel 1 => Port 0 */
                            cd_buffer_temp[0] += ((double) cd_buffer[i][c + 1]) * audio_vol_lr;
                    }

                    if (((audio_vol_rl + audio_vol_rr) != 0.0) && (channel_select[1] != 0)) {
                        /* Multiply Port 1 by the volumes in the process */
                        if (channel_select[1] & 1)
                            /* Channel 0 => Port 1 */
                            cd_buffer_temp[1] += ((double) cd_buffer[i][c]) * audio_vol_rl;
                        if (channel_select[1] & 2)
                            /* Channel 1 => Port 1 */
                            cd_buffer_temp[1] += ((double) cd_buffer[i][c + 1]) * audio_vol_rr;
                    }

                    /* Apply sound card CD volume and filters */
                    if (filter_cd_audio != NULL) {
                        filter_cd_audio(0, &(cd_buffer_temp[0]),
                                        filter_cd_audio_p);
                        filter_cd_audio(1, &(cd_buffer_temp[1]),
                                        filter_cd_audio_p);
                    }

                    if (cd_buffer_temp[0] > 32767.0)
                        temp_buffer[0] = 32767;
                    else if (cd_buffer_temp[0] < -32768.0)
                        temp_buffer[0] = -32768;
                    else
                        temp_buffer[0] = (int16_t) trunc(cd_buffer_temp[0]);

                    if (cd_buffer_temp[1] > 32767.0)
                        temp_buffer[1] = 32767;
                    else if (cd_buffer_temp[1] < -32768.0)
                        temp_buffer[1] = -32768;
                    else
                        temp_buffer[1] = (int16_t) trunc(cd_buffer_temp[1]);

                    cd_out_buffer_int16[c]     = (int16_t) (cd_out_buffer_int16[c] + temp_buffer[0]);
                    cd_out_buffer_int16[c + 1] = (int16_t) (cd_out_buffer_int16[c + 1] + temp_buffer[1]);
                }
            }
        }

        sound_give_block(cd_out_buffer_int16, I_CD, CD_BUFLEN << 1, !tick->muted);
        atomic_store_explicit(&cd_tick_tail, tail + 1, memory_order_release);
    }
}

void
sound_init(void)
{
    int available_cdrom_drives = 0;

    for (uint16_t i = 0; i < 256; i++) {
        double di = (double) i;

        if (di >= 255.0)
            di = 1.0;
        else if (di > 0.0)
            di = (48.0 + (20.0 * log(di / 256.0))) / 48.0;
        else
            di = 0.0;

        cd_audio_volume_lut[i] = di;
    }

    for (uint8_t i = 0; i < CDROM_NUM; i++) {
        if (cdrom[i].bus_type != CDROM_BUS_DISABLED)
            available_cdrom_drives++;
    }

    if (available_cdrom_drives) {
        cdaudioon = 1;

        sound_cd_start_event = thread_create_event();

        sound_cd_event    = thread_create_event();
        sound_cd_thread_h = thread_create(sound_cd_thread, NULL);

        sound_log("Waiting for CD start event...\n");
        thread_wait_event(sound_cd_start_event, -1);
        thread_reset_event(sound_cd_start_event);
        sound_log("Done!\n");
    } else
        cdaudioon = 0;

    cd_thread_enable = available_cdrom_drives ? 1 : 0;
}

void
al_set_midi(const int freq, const int buf_size)
{
    midi_freq     = freq;
    midi_buf_size = buf_size;
}

/* Opens the backend and one source per stream. */

void
sound_output_init(void)
{
    int init_midi = 0;

    if (sound_output_initialized)
        return;

    sound_backend_init();

    if (!sound_output_atexit_registered) {
        atexit(sound_output_close);
        sound_output_atexit_registered = 1;
    }

    const char *mdn = midi_out_device_get_internal_name(midi_output_device_current);
    if ((strcmp(mdn, "none") != 0) && (strcmp(mdn, SYSTEM_MIDI_INTERNAL_NAME) != 0))
        init_midi = 1; /* If the device is neither none, nor system MIDI, initialize the
                          MIDI buffer and source, otherwise, do not. */

    const int pcm_buf_len = sound_sample_rate / 50;

    sound_stream_buf_sizes[I_NORMAL] = sound_stream_buf_sizes[I_FDD] = sound_stream_buf_sizes[I_HDD] = (pcm_buf_len << 1);
    src_freqs[I_NORMAL] = src_freqs[I_FDD] = src_freqs[I_HDD] = sound_sample_rate;

    if (init_midi) {
        sound_stream_buf_sizes[I_MIDI] = midi_buf_size;
        src_freqs[I_MIDI]              = midi_freq;
    }

    /* Streams: 0=main, 1=music, 2=wt, 3=cd, 4=fdd, 5=hdd, 6=ym2151, 7=midi (optional) */
    const int streams = I_MIDI + !!init_midi;

    for (int i = 0; i < streams; i++) {
        /* Cards' streams get their sources from the cards. */
        if ((i == I_NORMAL) || (i == I_MUSIC) || (i == I_WT) || (i == I_YM2151))
            continue;

        sound_streams[i] = sound_backend_init_source((int) src_freqs[i], (int) sound_stream_buf_sizes[i]);
    }


    sound_stream_load_gains();

    sound_output_initialized = 1;
}

void
sound_output_close(void)
{
    if (!sound_output_initialized)
        return;


    for (int i = 0; i < I_MAX; i++) {
        void *src = sound_streams[i];

        sound_streams[i] = NULL;
        if (src != NULL)
            sound_backend_close_source(src);
    }

    sound_backend_close();

    sound_output_initialized = 0;
}

/* Streams that are fed directly rather than by a card's source have their own
   gain, which is listed after the sources' in the sound gain dialog. */
static const struct {
    uint8_t     stream;
    const char *key;
    const char *label;
} sound_extra_streams[] = {
    { I_CD,   "stream_cd",   "CD audio"          },
    { I_FDD,  "stream_fdd",  "Floppy drive audio" },
    { I_HDD,  "stream_hdd",  "Hard disk audio"    },
    { I_MIDI, "stream_midi", "MIDI"               }
};

#define SOUND_EXTRA_COUNT ((int) (sizeof(sound_extra_streams) / sizeof(sound_extra_streams[0])))

static int      sound_stream_gain[I_MAX];
static int16_t *sound_stream_scratch[I_MAX];
static int      sound_stream_scratch_len[I_MAX];

static int
sound_extra_nth(int n)
{
    for (int i = 0; i < SOUND_EXTRA_COUNT; i++) {
        if (sound_streams[sound_extra_streams[i].stream] == NULL)
            continue;
        if (n-- == 0)
            return i;
    }

    return -1;
}

int
sound_stream_extra_count(void)
{
    int n = 0;

    for (int i = 0; i < SOUND_EXTRA_COUNT; i++)
        n += (sound_streams[sound_extra_streams[i].stream] != NULL);

    return n;
}

const char *
sound_stream_extra_label(const int n)
{
    const int i = sound_extra_nth(n);

    return (i >= 0) ? sound_extra_streams[i].label : "";
}

int
sound_stream_extra_get_gain(const int n)
{
    const int i = sound_extra_nth(n);

    return (i >= 0) ? sound_stream_gain[sound_extra_streams[i].stream] : 0;
}

void
sound_stream_extra_set_gain(const int n, const int gain)
{
    const int i = sound_extra_nth(n);

    if (i >= 0)
        sound_stream_gain[sound_extra_streams[i].stream] = gain;
}

void
sound_stream_extra_save_gains(void)
{
    for (int i = 0; i < SOUND_EXTRA_COUNT; i++) {
        const int gain = sound_stream_gain[sound_extra_streams[i].stream];

        if (gain != 0)
            config_set_int("Sound gains", (char *) sound_extra_streams[i].key, gain);
        else
            config_delete_var("Sound gains", (char *) sound_extra_streams[i].key);
    }
}

static void
sound_stream_load_gains(void)
{
    for (int i = 0; i < SOUND_EXTRA_COUNT; i++)
        sound_stream_gain[sound_extra_streams[i].stream] = config_get_int("Sound gains", (char *) sound_extra_streams[i].key, 0);
}

static void
sound_give_block(const void *buf, const uint8_t src, const int size, const int to_host)
{
    automation_audio(src, buf, size);

    if ((src < I_MAX) && (sound_streams[src] != NULL) && to_host) {
        const int gain = sound_stream_gain[src];

        if (gain != 0) {
            /* Each of these streams is fed from a single thread. */
            if (sound_stream_scratch_len[src] < size) {
                free(sound_stream_scratch[src]);
                sound_stream_scratch[src]     = (int16_t *) malloc(size * sizeof(int16_t));
                sound_stream_scratch_len[src] = (sound_stream_scratch[src] != NULL) ? size : 0;
            }

            if (sound_stream_scratch[src] != NULL) {
                const double   factor = pow(10.0, (double) gain / 20.0);
                const int16_t *in     = (const int16_t *) buf;

                for (int c = 0; c < size; c++) {
                    double v = (double) in[c] * factor;

                    sound_stream_scratch[src][c] = (int16_t) ((v > 32767.0) ? 32767.0 : ((v < -32768.0) ? -32768.0 : v));
                }

                sound_backend_give_buffer(sound_streams[src], sound_stream_scratch[src], size, 0);
                return;
            }
        }

        sound_backend_give_buffer(sound_streams[src], buf, size, 0);
    }
}

void
sound_give(const void *buf, const uint8_t src, const int size)
{
    sound_give_block(buf, src, size, runctl_mode() != RUN_MODE_FAST);
}

/* Frames a stream has ticked since its last block: the start of its next
   block that is already in the past. 0 for streams fed by their own threads. */
int
sound_pending_frames(const uint8_t src)
{
    return sound_source_class_pending(src);
}

/* The sample rate a stream is generated at. */
int
sound_stream_rate(const uint8_t src)
{
    switch (src) {
        case I_NORMAL:
        case I_FDD:
        case I_HDD:
            return sound_sample_rate;
        case I_MIDI:
            return src_freqs[I_MIDI] ? (int) src_freqs[I_MIDI] : midi_freq;
        default:
            return (int) src_freqs[src];
    }
}

void
sound_in_add_handler(void (*put_buffer)(int16_t *buffer, int len, void *priv), void *priv)
{
    if (sound_in_handlers_num >= NUM_SOUND_IN_HANDLERS) {
        sound_log("sound_in_add_handler: handler table full, dropping registration\n");
        return;
    }

    sound_in_handlers[sound_in_handlers_num].put_buffer = put_buffer;
    sound_in_handlers[sound_in_handlers_num].put_split  = NULL;
    sound_in_handlers[sound_in_handlers_num].priv        = priv;
    sound_in_handlers_num++;
}

void
sound_in_add_split_handler(void (*put_split)(int16_t *host, int16_t *line, int len, void *priv), void *priv)
{
    if (sound_in_handlers_num >= NUM_SOUND_IN_HANDLERS) {
        sound_log("sound_in_add_split_handler: handler table full, dropping registration\n");
        return;
    }

    sound_in_handlers[sound_in_handlers_num].put_buffer = NULL;
    sound_in_handlers[sound_in_handlers_num].put_split  = put_split;
    sound_in_handlers[sound_in_handlers_num].priv        = priv;
    sound_in_handlers_num++;
}

void
sound_in_remove_handler(void (*put_buffer)(int16_t *buffer, int len, void *priv), void *priv)
{
    for (uint8_t c = 0; c < sound_in_handlers_num; c++) {
        if ((sound_in_handlers[c].put_split == NULL) && (sound_in_handlers[c].put_buffer == put_buffer)
            && (sound_in_handlers[c].priv == priv)) {
            for (uint8_t i = c; i + 1 < sound_in_handlers_num; i++)
                sound_in_handlers[i] = sound_in_handlers[i + 1];
            sound_in_handlers_num--;
            memset(&sound_in_handlers[sound_in_handlers_num], 0,
                   sizeof(sound_in_handlers[sound_in_handlers_num]));
            return;
        }
    }
}

void
sound_in_remove_split_handler(void (*put_split)(int16_t *host, int16_t *line, int len, void *priv), void *priv)
{
    for (uint8_t c = 0; c < sound_in_handlers_num; c++) {
        if ((sound_in_handlers[c].put_split == put_split) && (sound_in_handlers[c].priv == priv)) {
            for (uint8_t i = c; (i + 1) < sound_in_handlers_num; i++)
                sound_in_handlers[i] = sound_in_handlers[i + 1];
            sound_in_handlers_num--;
            memset(&sound_in_handlers[sound_in_handlers_num], 0, sizeof(sound_in_handlers[sound_in_handlers_num]));
            return;
        }
    }
}

void
sound_in_add_source(void (*mix)(int16_t *buffer, int frames, int rate, void *priv), void *priv)
{
    if (!mix || (sound_in_sources_num >= NUM_SOUND_IN_SOURCES)) {
        sound_log("sound_in_add_source: source table full, dropping registration\n");
        return;
    }

    sound_in_sources[sound_in_sources_num].mix  = mix;
    sound_in_sources[sound_in_sources_num].priv = priv;
    sound_in_sources_num++;
}

void
sound_in_remove_source(void (*mix)(int16_t *buffer, int frames, int rate, void *priv), void *priv)
{
    for (uint8_t c = 0; c < sound_in_sources_num; c++) {
        if ((sound_in_sources[c].mix == mix) && (sound_in_sources[c].priv == priv)) {
            for (uint8_t i = c; (i + 1) < sound_in_sources_num; i++)
                sound_in_sources[i] = sound_in_sources[i + 1];
            sound_in_sources_num--;
            memset(&sound_in_sources[sound_in_sources_num], 0, sizeof(sound_in_sources[sound_in_sources_num]));
            return;
        }
    }
}

int
sound_in_line_connected(void)
{
    return sound_in_sources_num != 0;
}

/* frames of the line in at rate, meant to be heard from emulated time ts on */
static void
sound_line_push(const int16_t *buf, const size_t frames, const int rate, const uint128_t ts)
{
    if (rate != sound_line_rate) {
        sound_line_rate = rate;
        sound_line_epoch++;
    }
    sound_line_anchor_wr = sound_line_wr;
    sound_line_anchor_ts = ts;

    for (size_t f = 0; f < frames; f++) {
        const size_t i = (size_t) (sound_line_wr % LINE_RING_FRAMES);

        sound_line_ring[i * 2]     = buf[f * 2];
        sound_line_ring[i * 2 + 1] = buf[f * 2 + 1];
        sound_line_wr++;
    }
}

/* A monitor's block: the line in at the source's rate, through the card's
   line volume. The block is the output of the last block period, so it plays
   the ring frames meant for that period: the line in is heard when it is
   meant to be, with no delay of its own. Small errors are taken out by
   reading up to 0.5 % more or fewer frames; large ones by joining again. */
static void
sound_line_monitor_get_buffer(int32_t *buffer, const uint16_t len, void *priv)
{
    sound_line_monitor_t *mon  = (sound_line_monitor_t *) priv;
    const int             rate = sound_source_get_rate(mon->src);
    double                gl   = 0.0;
    double                gr   = 0.0;

    if (!sound_in_sources_num || (sound_line_rate <= 0) || (rate <= 0) || !len || !TIMER_USEC) {
        mon->joined = 0;
        return;
    }

    const uint32_t step = (uint32_t) (((uint64_t) sound_line_rate << 16) / (uint64_t) rate);

    /* The ring frame meant for the start of this block (16.16): the block
       ends now. */
    const double  since_us = (double) (int128_t) (timer_get_now_u64() - sound_line_anchor_ts) / (double) TIMER_USEC -
                             ((double) len * 1000000.0 / (double) rate);
    const int64_t target   = (int64_t) sound_line_anchor_wr * 65536 +
                           (int64_t) (since_us * (double) sound_line_rate * 65536.0 / 1000000.0);
    /* where the monitor is: frame pos - 1 (prev) plus frac */
    int64_t       err      = (((int64_t) mon->pos - 1) * 65536 + mon->frac) - target;
    const int64_t hard     = (int64_t) (sound_line_rate / 100) * 65536; /* 10 ms */

    if (!mon->joined || (mon->epoch != sound_line_epoch) || (err > hard) || (err < -hard)) {
        if (target < 65536) {
            mon->joined = 0;
            return;
        }
        mon->pos     = (uint64_t) (target >> 16) + 1;
        mon->frac    = (uint32_t) (target & 0xffff);
        const int16_t *p = &sound_line_ring[((mon->pos - 1) % LINE_RING_FRAMES) * 2];
        mon->prev[0] = p[0];
        mon->prev[1] = p[1];
        mon->epoch   = sound_line_epoch;
        mon->joined  = 1;
        err          = 0;
    }

    /* the nudge: at most 0.5 % of the block, nothing within a frame */
    int64_t       fix   = -err;
    const int64_t limit = ((int64_t) step * len) / 200;
    if ((err < 65536) && (err > -65536))
        fix = 0;
    else if (fix > limit)
        fix = limit;
    else if (fix < -limit)
        fix = -limit;
    const uint32_t nstep  = (uint32_t) ((int64_t) step + fix / len);
    uint64_t       needed = ((uint64_t) mon->frac + ((uint64_t) nstep * len)) >> 16;

    if ((mon->pos + needed) > sound_line_wr) {
        /* not there yet (it should be): play what is, a little late */
        if (sound_line_wr < (mon->pos + 1)) {
            mon->joined = 0;
            return;
        }
        needed = sound_line_wr - mon->pos;
    }
    if ((sound_line_wr - mon->pos) >= LINE_RING_FRAMES) {
        mon->joined = 0;
        return;
    }

    mon->gain(mon->priv, &gl, &gr);

    /* Linear interpolation; frame 0 is the last one of the previous block. */
    uint32_t pos = mon->frac;
    for (uint16_t f = 0; f < len; f++) {
        pos += nstep;

        uint64_t idx = pos >> 16;
        if (idx > needed)
            idx = needed;

        const uint32_t frac = idx ? (pos & 0xffff) : 0;
        const int16_t *a    = (idx > 1) ? &sound_line_ring[((mon->pos + idx - 2) % LINE_RING_FRAMES) * 2] : mon->prev;
        const int16_t *b    = idx ? &sound_line_ring[((mon->pos + idx - 1) % LINE_RING_FRAMES) * 2] : mon->prev;
        const double l = a[0] + ((double) (b[0] - a[0]) * frac) / 65536.0;
        const double r = a[1] + ((double) (b[1] - a[1]) * frac) / 65536.0;

        buffer[f * 2] += (int32_t) (l * gl);
        buffer[f * 2 + 1] += (int32_t) (r * gr);
    }

    if (needed) {
        const int16_t *last = &sound_line_ring[((mon->pos + needed - 1) % LINE_RING_FRAMES) * 2];

        mon->prev[0] = last[0];
        mon->prev[1] = last[1];
    }
    if (pos < (uint32_t) (needed << 16))
        mon->frac = 0;
    else if ((pos - (uint32_t) (needed << 16)) > 0xffff)
        mon->frac = 0xffff;
    else
        mon->frac = pos - (uint32_t) (needed << 16);
    mon->pos += needed;
}

void *
sound_line_monitor_add(void (*gain)(void *priv, double *l, double *r), void *priv)
{
    sound_line_monitor_t *mon = (sound_line_monitor_t *) calloc(1, sizeof(sound_line_monitor_t));

    if ((mon == NULL) || (gain == NULL)) {
        free(mon);
        return NULL;
    }

    mon->gain = gain;
    mon->priv = priv;
    mon->src  = sound_source_add_stream(I_NORMAL, sound_line_monitor_get_buffer, mon);
    if (mon->src == NULL) {
        free(mon);
        return NULL;
    }
    sound_source_set_label(mon->src, "Line In");
    sound_line_monitors_num++;

    return mon;
}

void
sound_line_monitor_remove(void *priv)
{
    sound_line_monitor_t *mon = (sound_line_monitor_t *) priv;

    if (mon == NULL)
        return;

    sound_source_remove(mon->src);
    if (sound_line_monitors_num > 0)
        sound_line_monitors_num--;
    free(mon);
}

void
sound_in_start_input(void)
{
    const uint8_t old = sound_in_started_input;

    if (!old)
        sound_backend_input_open();

    sound_in_started_input++;
    if (!old && sound_backend_input_available())
        sound_backend_input_start();
}


static int
sound_capture_suspend(void)
{
    const int was_capturing = (sound_in_started_input > 0);

    if (sound_backend_input_available())
        sound_backend_input_stop();
    sound_backend_input_close();

    return was_capturing;
}

static void
sound_capture_resume(const int was_capturing)
{
    if (was_capturing && sound_input_enabled) {
        sound_in_had_data = 0;
        sound_backend_input_open();
        if (sound_backend_input_available())
            sound_backend_input_start();
        else
            /* recovery retry on next tick */
            sound_in_reopen_ticks = SNDIN_REOPEN_TICKS;
    }
}

void
sound_reopen_input(void)
{
    /* sound_backend_input_open()/sound_backend_input_close() mutex-guarded in sound_poll()*/
    sound_capture_resume(sound_capture_suspend());
}

int
sound_output_is_open(void)
{
    return sound_output_initialized;
}

void
sound_reopen_output(void)
{
    const int was_capturing = sound_capture_suspend();

    sound_output_close();
    sound_output_init();

    sound_capture_resume(was_capturing);
}

/* replace the host's input with a sine of the given frequency and
   level (dB below full scale, both channels); 0 Hz gives the host's input
   back. */
void
sound_in_set_test_tone(double hz, double dbfs)
{
    sound_in_tone_hz    = (isfinite(hz) && (hz > 0.0)) ? hz : 0.0;
    sound_in_tone_amp   = 32767.0 * pow(10.0, ((dbfs < 0.0) ? dbfs : 0.0) / 20.0);
    sound_in_tone_phase = 0.0;
}

void
sound_in_stop_input(void)
{
    const uint8_t old = sound_in_started_input;

    if (sound_in_started_input)
        sound_in_started_input--;
    if (old && !sound_in_started_input && sound_backend_input_available())
        sound_backend_input_stop();
}

void
sound_set_cd_audio_filter(void (*filter)(int channel, double *buffer, void *priv), void *priv)
{
    if ((filter_cd_audio == NULL) || (filter == NULL)) {
        filter_cd_audio   = filter;
        filter_cd_audio_p = priv;
    }
}

void
sound_set_pc_speaker_filter(void (*filter)(int channel, double *buffer, void *priv), void *priv)
{
    if ((filter_pc_speaker == NULL) || (filter == NULL)) {
        filter_pc_speaker   = filter;
        filter_pc_speaker_p = priv;
    }
}

void
sound_set_midi_filter(void (*filter)(int channel, double *buffer, void *priv), void *priv)
{
    if ((filter_midi == NULL) || (filter == NULL)) {
        filter_midi   = filter;
        filter_midi_p = priv;
    }
}

void
cd_poll(UNUSED(void *priv))
{
    timer_advance_u64(&cd_poll_timer, cd_poll_latch * CD_BUFLEN);

    const unsigned head = atomic_load_explicit(&cd_tick_head, memory_order_relaxed);
    cd_tick_t      tick;

    tick.muted = (runctl_mode() == RUN_MODE_FAST);

    for (uint8_t i = 0; i < CDROM_NUM; i++) {
        tick.gen[i] = 0;
        tick.lba[i] = (cdrom[i].bus_type == CDROM_BUS_DISABLED) ? -1 :
                      cdrom_audio_advance(&(cdrom[i]), &tick.gen[i]);
    }

    /* The position has moved on either way; if the CD thread is that far
       behind, this block is lost rather than the emulation held up. */
    if ((head - atomic_load_explicit(&cd_tick_tail, memory_order_acquire)) < CD_TICKS) {
        cd_ticks[head % CD_TICKS] = tick;
        atomic_store_explicit(&cd_tick_head, head + 1, memory_order_release);
    }

    thread_set_event(sound_cd_event);
}

void
midi_poll_ex(UNUSED(void *priv))
{
    timer_advance_u64(&midi_poll_timer, midi_poll_latch * 480);

    midi_poll();
}

/* Delay from a timer's current timestamp to a tick halfway between two sound
   poll ticks, between half and one and a half output samples away. Timers due
   on the same integer timestamp swap order every time they are re-armed, so a
   timer running at the output rate in step with the sound poll timer makes its
   card write two samples, then none. Returns latch if there is no such source. */
uint64_t
sound_poll_offset_delay(pc_timer_t *timer, uint64_t latch)
{
    return sound_source_offset_delay(timer, latch);
}

void
sound_in_poll(UNUSED(void *priv))
{
    timer_advance_u64(&sound_in_poll_timer, sound_in_poll_latch * (uint64_t) sound_buf_len);

    {
        if (sound_in_started_input) {
            size_t in_len = (size_t) SOUNDBUFLEN;

            /* recover a failed device capture */
            if (sound_input_enabled) {
                const int dead = !sound_backend_input_available();
                const int wedged = !dead && sound_in_had_data
                                && (sound_in_wedge_attempts < SNDIN_MAX_WEDGE_ATTEMPTS)
                                && (sound_in_empty_reads >= SNDIN_WEDGED_TICKS);

                if (dead || wedged) {
                    const int shift = (sound_in_recover_attempts < 6) ? sound_in_recover_attempts : 6;
                    const int wait  = SNDIN_REOPEN_TICKS << shift;

                    if (++sound_in_reopen_ticks >= wait) {
                        sound_in_reopen_ticks = 0;
                        sound_in_empty_reads  = 0;
                        sound_in_had_data     = 0;
                        sound_in_good_ticks   = 0;
                        sound_in_recover_attempts++;

                        if (wedged) {
                            sound_in_wedge_attempts++;
                            sound_backend_input_stop();
                            sound_backend_input_close();
                        }

                        sound_backend_input_open();
                        if (sound_backend_input_available())
                            sound_backend_input_start();
                    }
                } else {
                    sound_in_reopen_ticks = 0;
                }
            }

            /* use SOUND_FREQ when device not open */
            const int cap_rate  = sound_backend_input_get_rate();
            const int fill_rate = (cap_rate > 0) ? cap_rate : SOUND_FREQ;

            /* The input is taken in emulated time: one poll period's worth at
               the capture rate, however much the host's device has given. */
            sound_in_want_rem += (uint32_t) fill_rate;
            const size_t want = sound_in_want_rem / 50;
            sound_in_want_rem %= 50;

            sound_backend_input_get_data(sound_input_buffer, &in_len);

            if (in_len == 0) {
                sound_in_empty_reads++;
                sound_in_good_ticks = 0;
            } else {
                sound_in_empty_reads = 0;
                sound_in_had_data    = 1;

                /* sustained delivery clears the backoff */
                if (++sound_in_good_ticks >= SNDIN_HEALTHY_TICKS) {
                    sound_in_recover_attempts = 0;
                    sound_in_wedge_attempts   = 0;
                    sound_in_good_ticks       = 0;
                }
            }

            /* What the host gave goes through a small FIFO: short of it is
               silence, more than a few polls of it is dropped, oldest first. */
            if (in_len > SOUND_IN_FIFO_FRAMES)
                in_len = SOUND_IN_FIFO_FRAMES;
            if ((sound_in_fifo_len + in_len) > SOUND_IN_FIFO_FRAMES) {
                const size_t drop = sound_in_fifo_len + in_len - SOUND_IN_FIFO_FRAMES;

                memmove(sound_in_fifo, &sound_in_fifo[drop * 2], (sound_in_fifo_len - drop) * 2 * sizeof(int16_t));
                sound_in_fifo_len -= drop;
            }
            memcpy(&sound_in_fifo[sound_in_fifo_len * 2], sound_input_buffer, in_len * 2 * sizeof(int16_t));
            sound_in_fifo_len += in_len;

            const uint128_t now = timer_get_now_u64();

            /* In blocks the cards can take (more than one when the capture
               rate is above SOUND_FREQ). */
            for (size_t done = 0; done < want;) {
                const size_t n    = ((want - done) > (size_t) SOUNDBUFLEN) ? (size_t) SOUNDBUFLEN : (want - done);
                const size_t have = (sound_in_fifo_len < n) ? sound_in_fifo_len : n;

                memcpy(sound_input_buffer, sound_in_fifo, have * 2 * sizeof(int16_t));
                memset(&sound_input_buffer[have * 2], 0x00, (n - have) * 2 * sizeof(int16_t));
                sound_in_fifo_len -= have;
                memmove(sound_in_fifo, &sound_in_fifo[have * 2], sound_in_fifo_len * 2 * sizeof(int16_t));

                /* a test tone in place of the host's input (automation's
                   "audio tone"), at the rate the cards take the input at. */
                if (sound_in_tone_hz > 0.0) {
                    const double step = (2.0 * M_PI) * (fmod(sound_in_tone_hz, fill_rate) / fill_rate);

                    for (size_t f = 0; f < n; f++) {
                        const int16_t v = (int16_t) (sound_in_tone_amp * sin(sound_in_tone_phase));

                        sound_input_buffer[f * 2]     = v;
                        sound_input_buffer[f * 2 + 1] = v;
                        sound_in_tone_phase += step;
                        if (sound_in_tone_phase >= (2.0 * M_PI))
                            sound_in_tone_phase -= 2.0 * M_PI;
                    }
                }

                /* Devices cabled to the line in mix on a bus of their own.
                   Cards that tell their inputs apart take the host's input
                   (the microphone) and that line in separately; the others
                   have one input and take both mixed into it. */
                const int64_t   lead = (int64_t) (((uint64_t) done * 1000000) / (uint64_t) fill_rate);
                const uint128_t at   = now + (((uint128_t) done * 1000000 * TIMER_USEC) / (uint64_t) fill_rate);

                memset(sound_input_line_buffer, 0x00, n * 2 * sizeof(int16_t));
                if (sound_in_sources_num > 0) {
                    sound_in_lead_us = lead;
                    for (uint8_t c = 0; c < sound_in_sources_num; c++)
                        sound_in_sources[c].mix(sound_input_line_buffer, (int) n, fill_rate, sound_in_sources[c].priv);
                    sound_in_lead_us = 0;
                    if (sound_line_monitors_num > 0)
                        sound_line_push(sound_input_line_buffer, n, fill_rate, at);
                }
                for (size_t c = 0; c < (n * 2); c++) {
                    const int v = sound_input_buffer[c] + sound_input_line_buffer[c];

                    sound_input_mix_buffer[c] = (int16_t) ((v < -32768) ? -32768 : ((v > 32767) ? 32767 : v));
                }

                for (uint8_t c = 0; c < sound_in_handlers_num; c++) {
                    if (sound_in_handlers[c].put_split != NULL)
                        sound_in_handlers[c].put_split(sound_input_buffer, sound_input_line_buffer, (int) n, sound_in_handlers[c].priv);
                    else if (sound_in_handlers[c].put_buffer != NULL)
                        sound_in_handlers[c].put_buffer(sound_input_mix_buffer, (int) n, sound_in_handlers[c].priv);
                }
                done += n;
            }
        } else if ((sound_in_sources_num > 0) && (sound_line_monitors_num > 0)) {
            /* Nothing is taking input, but a mixer plays the line in. */
            const size_t want = (size_t) SOUNDBUFLEN;

            sound_in_fifo_len = 0;
            memset(sound_input_line_buffer, 0x00, want * 2 * sizeof(int16_t));
            for (uint8_t c = 0; c < sound_in_sources_num; c++)
                sound_in_sources[c].mix(sound_input_line_buffer, (int) want, SOUND_FREQ, sound_in_sources[c].priv);
            sound_line_push(sound_input_line_buffer, want, SOUND_FREQ, timer_get_now_u64());
        } else
            sound_in_fifo_len = 0;
    }
}

int64_t
sound_in_line_lead_us(void)
{
    return sound_in_lead_us;
}

void
sound_speed_changed(void)
{
    sound_buf_len = sound_sample_rate / 50;

    cd_poll_latch = (uint64_t) ((double) TIMER_USEC * (1000000.0 / (double) FREQ_44100));

    midi_poll_latch = (uint64_t) ((double) TIMER_USEC * (1000000.0 / (double) FREQ_48000));

    sound_in_poll_latch = (uint64_t) ((double) TIMER_USEC * (1000000.0 / (double) sound_sample_rate));

    sound_source_speed_changed();
}

void
sound_reset(void)
{
    sound_source_remove_all();





    midi_out_device_init();
    midi_in_device_init();

    sound_output_init();

    memset(&midi_poll_timer, 0x00, sizeof(pc_timer_t));
    timer_add(&midi_poll_timer, midi_poll_ex, NULL, 1);

    memset(&sound_in_poll_timer, 0x00, sizeof(pc_timer_t));
    timer_add(&sound_in_poll_timer, sound_in_poll, NULL, 1);
    sound_in_handlers_num = 0;
    sound_in_started_input = 0;
    memset(sound_in_handlers, 0x00, NUM_SOUND_IN_HANDLERS * sizeof(sound_in_handler_t));
    sound_backend_input_close();

    ac97_codec_reset_controllers();

    filter_cd_audio   = NULL;
    filter_cd_audio_p = NULL;

    filter_pc_speaker   = NULL;
    filter_pc_speaker_p = NULL;

    filter_midi   = NULL;
    filter_midi_p = NULL;

    /* Reset the MPU-401 already loaded flag and the chain of input/output handlers. */
    midi_in_handlers_clear();
}

void
sound_card_reset(void)
{
    if (strcmp(machine_get_internal_name(), "mindset") == 0)
        device_add(&speaker_mindset_device);
    else
        device_add(IS_ARCH(machine, MACHINE_PC98) ? &speaker_pc98_device : &speaker_device);

    sound_card_init();

    if (mpu401_standalone_enable)
        mpu401_device_add();
}

void
sound_cd_thread_end(void)
{
    if (cdaudioon) {
        cdaudioon = 0;

        sound_log("Waiting for CD Audio thread to terminate...\n");
        thread_set_event(sound_cd_event);
        thread_wait(sound_cd_thread_h);
        sound_log("CD Audio thread terminated...\n");

        if (sound_cd_event) {
            thread_destroy_event(sound_cd_event);
            sound_cd_event = NULL;
        }

        sound_cd_thread_h = NULL;

        /* Nothing queued survives the thread. */
        atomic_store(&cd_tick_head, 0);
        atomic_store(&cd_tick_tail, 0);

        if (sound_cd_start_event) {
            thread_destroy_event(sound_cd_start_event);
            sound_cd_event = NULL;
        }
    }
}

void
sound_cd_thread_reset(void)
{
    int available_cdrom_drives = 0;

    if (cd_poll_timer.callback != NULL)
        timer_stop(&cd_poll_timer);

    for (uint8_t i = 0; i < CDROM_NUM; i++) {
        cdrom_stop(&(cdrom[i]));

        if (cdrom[i].bus_type != CDROM_BUS_DISABLED)
            available_cdrom_drives++;
    }

    if (available_cdrom_drives && !cd_thread_enable) {
        cdaudioon = 1;

        sound_cd_start_event = thread_create_event();

        sound_cd_event    = thread_create_event();
        sound_cd_thread_h = thread_create(sound_cd_thread, NULL);

        thread_wait_event(sound_cd_start_event, -1);
        thread_reset_event(sound_cd_start_event);
    } else if (!available_cdrom_drives && cd_thread_enable)
        sound_cd_thread_end();

    cd_thread_enable = available_cdrom_drives ? 1 : 0;

    if (cd_thread_enable) {
        memset(&cd_poll_timer, 0x00, sizeof(pc_timer_t));
        timer_add(&cd_poll_timer, cd_poll, NULL, 1);
    }
}

static void
sound_fdd_thread(UNUSED(void *param))
{
    thread_set_event(sound_fdd_start_event);
    uint32_t start_time      = plat_get_ticks();
    uint64_t frames_rendered = 0;

    while (fddaudioon) {
        if (dopause) {
            thread_wait_event(sound_fdd_event, 50);
            thread_reset_event(sound_fdd_event);
            start_time      = plat_get_ticks();
            frames_rendered = 0;
            continue;
        }

        static int16_t fdd_buffer[SOUNDBUFLEN * 2];
        memset(fdd_buffer, 0, sizeof(fdd_buffer));
        fdd_audio_callback(fdd_buffer, SOUNDBUFLEN * 2);
        givealbuffer_fdd(fdd_buffer, SOUNDBUFLEN * 2);

        frames_rendered += SOUNDBUFLEN;
        uint32_t target_ms = start_time + (uint32_t) ((frames_rendered * 1000ULL) / sound_sample_rate);
        uint32_t now       = plat_get_ticks();
        int      wait_ms   = (int) (target_ms - now);

        if (wait_ms > 0) {
            thread_wait_event(sound_fdd_event, wait_ms);
            thread_reset_event(sound_fdd_event);
        } else if (wait_ms < -100) {
            start_time      = plat_get_ticks();
            frames_rendered = 0;
        }

        if (!fddaudioon)
            break;
    }
}

void
sound_fdd_thread_init(void)
{
    if (!fddaudioon) {
        fddaudioon = 1;

        sound_fdd_start_event = thread_create_event();
        sound_fdd_event = thread_create_event();
        sound_fdd_thread_h = thread_create(sound_fdd_thread, NULL);

        thread_wait_event(sound_fdd_start_event, -1);
        thread_reset_event(sound_fdd_start_event);
    }
}

void
sound_fdd_thread_end(void)
{
    if (fddaudioon) {
        fddaudioon = 0;

        thread_set_event(sound_fdd_event);
        thread_wait(sound_fdd_thread_h);

        if (sound_fdd_event) {
            thread_destroy_event(sound_fdd_event);
            sound_fdd_event = NULL;
        }

        sound_fdd_thread_h = NULL;

        if (sound_fdd_start_event) {
            thread_destroy_event(sound_fdd_start_event);
            sound_fdd_start_event = NULL;
        }
    }
}

static void
sound_hdd_thread(UNUSED(void *param))
{
    thread_set_event(sound_hdd_start_event);
    uint32_t start_time      = plat_get_ticks();
    uint64_t frames_rendered = 0;

    while (hddaudioon) {
        if (dopause) {
            thread_wait_event(sound_hdd_event, 50);
            thread_reset_event(sound_hdd_event);
            start_time      = plat_get_ticks();
            frames_rendered = 0;
            continue;
        }

        static int16_t hdd_buffer[SOUNDBUFLEN * 2];
        memset(hdd_buffer, 0, sizeof(hdd_buffer));
        hdd_audio_callback(hdd_buffer, SOUNDBUFLEN * 2);
        givealbuffer_hdd(hdd_buffer, SOUNDBUFLEN * 2);

        frames_rendered += SOUNDBUFLEN;
        uint32_t target_ms = start_time + (uint32_t) ((frames_rendered * 1000ULL) / sound_sample_rate);
        uint32_t now       = plat_get_ticks();
        int      wait_ms   = (int) (target_ms - now);

        if (wait_ms > 0) {
            thread_wait_event(sound_hdd_event, wait_ms);
            thread_reset_event(sound_hdd_event);
        } else if (wait_ms < -100) {
            start_time      = plat_get_ticks();
            frames_rendered = 0;
        }

        if (!hddaudioon)
            break;
    }
}

void
sound_hdd_thread_init(void)
{
    if (!hddaudioon) {
        hddaudioon = 1;
        sound_hdd_start_event = thread_create_event();
        sound_hdd_event = thread_create_event();
        sound_hdd_thread_h = thread_create(sound_hdd_thread, NULL);

        thread_wait_event(sound_hdd_start_event, -1);
        thread_reset_event(sound_hdd_start_event);
    }
}

void
sound_hdd_thread_end(void)
{
    if (hddaudioon) {
        hddaudioon = 0;
        thread_set_event(sound_hdd_event);
        thread_wait(sound_hdd_thread_h);

        if (sound_hdd_event) {
            thread_destroy_event(sound_hdd_event);
            sound_hdd_event = NULL;
        }

        sound_hdd_thread_h = NULL;
        if (sound_hdd_start_event) {
            thread_destroy_event(sound_hdd_start_event);
            sound_hdd_start_event = NULL;
        }
    }
}

void
sound_recalc_timers(void)
{
}

void
sound_close(void)
{
    timer_disable(&cd_poll_timer);

    timer_disable(&midi_poll_timer);

    timer_disable(&sound_in_poll_timer);
    sound_source_remove_all();
    sound_in_handlers_num = 0;
    sound_in_started_input = 0;
    memset(sound_in_handlers, 0x00, NUM_SOUND_IN_HANDLERS * sizeof(sound_in_handler_t));

    filter_cd_audio   = NULL;
    filter_cd_audio_p = NULL;

    filter_pc_speaker   = NULL;
    filter_pc_speaker_p = NULL;

    filter_midi   = NULL;
    filter_midi_p = NULL;
}
