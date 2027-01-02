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
 *          Copyright 2008-2018 Sarah Walker.
 *          Copyright 2016-2025 Miran Grca.
 *          Copyright 2024-2026 Jasmine Iwanek.
 */
#ifndef EMU_SOUND_H
#define EMU_SOUND_H

#include <86box/timer.h>

#define SOUND_CARD_MAX 4 /* currently we support up to 4 sound cards and a standalone MPU401 */
/* The first four playback routes are the sound card slots. Keep the order
   stable, since the connection masks are stored in the VM configuration. */
enum {
    SOUND_PLAYBACK_SPEAKER = SOUND_CARD_MAX,
    SOUND_PLAYBACK_CD,
    SOUND_PLAYBACK_FDD,
    SOUND_PLAYBACK_HDD,
    SOUND_PLAYBACK_MIDI,
    SOUND_PLAYBACK_OTHER,
    SOUND_PLAYBACK_COUNT
};
/* An empty device name follows Preferences. A zero-length override inherits
   the parent card's entire output list. */
#define SOUND_ROUTE_OUTPUTS 8
typedef struct sound_output_list_t {
    int  count;
    char names[SOUND_ROUTE_OUTPUTS][512];
} sound_output_list_t;

#define SOUND_PLAYBACK_ALL ((1u << SOUND_PLAYBACK_COUNT) - 1u)

typedef struct _sound_backend_ {
    const char *name;
    const char *internal_name;

    /* Output. Sizes are in values (2 per stereo frame). */
    void        (*give_buffer)(void *priv, void *src, const void *buf, int size, int gain);
    void *      (*init_source)(void *priv, int sample_rate, int buffer_size);
    void        (*close_source)(void *priv, void *src);
    /* Optional: a source at another rate that continues where old ends; old is
       no longer fed, plays what it has queued and is then closed. */
    void *      (*replace_source)(void *priv, void *old, int sample_rate, int buffer_size);
    const char *(*get_output_devices)(void);
    void       *(*init)(const char *device_name);
    void        (*close)(void *priv);

    /* Input. Captured data is always interleaved 16-bit stereo. */
    const char *(*get_input_devices)(void);
    void *      (*init_input)(void *priv, int sample_rate, const char *device_name);
    void        (*close_input)(void *priv, void *in);
    void        (*start_input)(void *priv, void *in);
    void        (*stop_input)(void *priv, void *in);
    int         (*get_input_rate)(void *priv, void *in);
    void        (*get_input_data)(void *priv, void *in, int16_t *buf, size_t *len);

    /* Probes which of the candidate rates a device supports; returns count. */
    int         (*get_device_supported_rates)(const char *device_name, int *rates_out, int max);

    /* The resamplers the backend offers, as a list of NUL-terminated names
       ended by an empty one, from lowest to highest quality; NULL if it can
       not choose. Sets *default_index to the one it uses unless told
       otherwise, -1 if unknown. */
    const char *(*get_resamplers)(int *default_index);
} sound_backend_t;

extern const sound_backend_t sound_backend_audio4;
extern const sound_backend_t sound_backend_openal;
extern const sound_backend_t sound_backend_xaudio2;
extern const sound_backend_t sound_backend_sndio;

extern int                   sound_backend_current;

extern int                   sound_backend_get_count(void);
extern const char *          sound_backend_get_name(int backend);
extern const char *          sound_backend_get_internal_name(int backend);
extern int                   sound_backend_get_from_internal_name(const char *s);
extern int                   sound_backend_get_default(void);
extern const char *          sound_backend_get_output_devices_of(int backend);
extern const char *          sound_backend_get_input_devices_of(int backend);
extern int                   sound_backend_get_supported_rates_of(int backend, const char *device_name,
                                                                  int *rates_out, int max_rates);
extern const char *          sound_backend_get_resamplers_of(int backend, int *default_index);

extern void                  sound_backend_give_buffer(void *src, const void *buf,
                                                       int size, int gain);
extern void                  sound_backend_close_source(void *src);
extern void *                sound_backend_init_source(int sample_rate, int buffer_size, int route);
extern void *                sound_backend_init_source_for(int sample_rate, int buffer_size, int route, const sound_output_list_t *outputs);
extern void *                sound_backend_replace_source(void *old, int sample_rate, int buffer_size, int route);
extern void *                sound_backend_replace_source_for(void *old, int sample_rate, int buffer_size, int route, const sound_output_list_t *outputs);
extern void                  sound_backend_close(void);
extern void                  sound_backend_init(void);

extern void *                sound_backend_input_preview_open(const char *name);
extern void                  sound_backend_input_preview_close(void *preview);
extern size_t                sound_backend_input_preview_read(void *preview, int16_t *buf, size_t frames);
extern void                  sound_backend_input_close(void);
extern int                   sound_backend_input_get_rate(void);
/* One block per poll, or NULL to retire a slot with no consumers. */
extern size_t                sound_backend_input_read(int slot, int16_t *buf);

/* Sources owned by sound cards: each has its own clock and timer. get_buffer
   is called once per block, when the clock reaches the block's length. */
extern void *          sound_source_add(int sample_rate, int frames,
                                        void (*get_buffer)(int32_t *buffer, uint16_t len, void *priv),
                                        void *priv);
extern void *          sound_source_add_stream(uint8_t stream,
                                               void (*get_buffer)(int32_t *buffer, uint16_t len, void *priv),
                                               void *priv);
extern const int *     sound_source_get_pos_ptr(void *src);
extern double          sound_source_get_phase(void *src);
extern void            sound_source_set_rate(void *src, double rate);
extern void            sound_source_set_rate_by_clock(const int *clock, double rate);
extern int             sound_source_get_rate(void *src);
extern int             sound_source_class_pending(uint8_t stream);
extern void            sound_source_speed_changed(void);
extern uint64_t        sound_source_offset_delay(pc_timer_t *timer, uint64_t latch);
extern uint64_t        sound_source_phase_delay(void *src, pc_timer_t *timer, uint64_t latch);

/* The position of a card-owned source's clock, or fallback (a shared clock)
   for a card that has none. */
#define SOUND_CLOCK(clk, fallback) (((clk) != NULL) ? *(clk) : (fallback))
extern void            sound_source_remove(void *src);
extern int             sound_source_get_count(void);
extern int             sound_source_get_card_count(void);
extern void            sound_source_set_label(void *src, const char *what);
extern const char *    sound_source_get_label(int n);
extern const char *    sound_source_get_key(int n);
extern const char *    sound_source_get_what(int n);
extern int             sound_source_get_playback_route(int n);
extern int             sound_source_get_muted(int n);
extern void            sound_source_set_muted(int n, int muted);
extern const sound_output_list_t *sound_source_get_outputs(int n);
extern void            sound_source_set_outputs(int n, const sound_output_list_t *outputs);
extern int             sound_source_get_gain(int n);
extern void            sound_source_set_gain(int n, int gain);
extern void            sound_source_save_gains(void);
extern void            sound_source_save_routes(void);
extern unsigned        sound_playback_get_routes(void);
extern void            sound_playback_set_routes(unsigned routes);
/* Empty names follow the output chosen in Preferences. */
extern const sound_output_list_t *sound_playback_get_outputs(int route);
extern void            sound_playback_set_outputs(int route, const sound_output_list_t *outputs);
extern void            sound_playback_apply(void);
extern int             sound_stream_extra_count(void);
extern const char *    sound_stream_extra_label(int n);
extern int             sound_stream_extra_get_gain(int n);
extern void            sound_stream_extra_set_gain(int n, int gain);
extern void            sound_stream_extra_save_gains(void);
extern void            sound_source_remove_all(void);

extern void            sound_source_close_all(void);
extern void            sound_source_reopen_all(void);

extern int  sound_gain;
extern int  cms_legacy; /* (C) use the legacy C/MS (SAA1099) core instead of SAASound */
extern char sound_output_device[512]; /* selected audio output device name, empty = system default */
extern char sound_resampler[128];     /* selected backend resampler name, empty = backend default */

enum {
    I_NORMAL = 0,
    I_MUSIC,
    I_WT,
    I_CD,
    I_FDD,
    I_HDD,
    I_YM2151,
    I_MIDI,
    I_MAX
};

#define FREQ_44100  44100
#define FREQ_48000  48000
#define FREQ_49716  49716
#define FREQ_55930  55930
#define FREQ_88200  88200
#define FREQ_96000  96000

#define SOUND_FREQ   FREQ_48000
#define SOUNDBUFLEN  (SOUND_FREQ / 50)
#define SOUND_MIN_RATE 4000

#define MUSIC_FREQ   FREQ_49716
#define MUSICBUFLEN  (MUSIC_FREQ / 36)

#define YM2151_FREQ  FREQ_55930
#define YM2151BUFLEN (YM2151_FREQ / 70)

#define CD_FREQ      FREQ_44100
#define CD_BUFLEN    588

#define WT_FREQ      FREQ_44100
#define WTBUFLEN     (WT_FREQ / 45)

enum {
    SOUND_NONE = 0,
    SOUND_INTERNAL
};

extern int ppispeakon;

extern int midi_freq;
extern int midi_buf_size;

extern int sound_pos_global;
extern int music_pos_global;
extern int ym2151_pos_global;
extern int wavetable_pos_global;

extern int sound_card_current[SOUND_CARD_MAX];


extern void sound_in_add_handler(void (*put_buffer)(int16_t *buffer,
                                                     int len, void *priv),
                                 void *priv);
extern void sound_in_remove_handler(void (*put_buffer)(int16_t *buffer,
                                                        int len, void *priv),
                                    void *priv);

/* For cards that tell their inputs apart: host is the host's input (the
   microphone), line the devices cabled to the line in (sound_in_add_source),
   both interleaved stereo at the capture rate. Plain handlers get the two
   mixed. */
extern void sound_in_add_split_handler(void (*put_split)(int16_t *host, int16_t *line,
                                                         int len, void *priv),
                                       void *priv);
extern void sound_in_remove_split_handler(void (*put_split)(int16_t *host, int16_t *line,
                                                            int len, void *priv),
                                          void *priv);

struct pc_timer_t;
extern uint64_t sound_poll_offset_delay(struct pc_timer_t *timer, uint64_t latch);

/* A device cabled to the sound cards' line in (a TV card's audio out, say).
   mix() adds `frames` stereo frames at `rate` Hz into buffer, saturating;
   it is called whenever a card is taking input. Cards with an input
   selector hear these on Line In only; see sound_in_add_split_handler. */
extern void sound_in_add_source(void (*mix)(int16_t *buffer, int frames, int rate, void *priv),
                                void *priv);
extern void sound_in_remove_source(void (*mix)(int16_t *buffer, int frames, int rate, void *priv),
                                   void *priv);
/* A silent source still occupies the line-in jack. */
extern int sound_in_line_connected(void);
/* While a mix() runs: when its first frame is heard, in emulated microseconds
   from now. The line in is taken in emulated time, one block of the poll
   period at a time, and played by the monitors at the time it is meant for,
   so this is only the place of the block within the poll. */
extern int64_t sound_in_line_lead_us(void);

/* A card's output mixer playing its line in (the devices above): an output
   stream of the card's, labelled Line In. gain() gives the line's left and
   right gains into the output (1.0 is full scale) once per block; mutes and
   output switches make it 0. Record paths are separate and unaffected. */
extern void *sound_line_monitor_add(void (*gain)(void *priv, double *l, double *r), void *priv);
extern void  sound_line_monitor_remove(void *mon);

extern void sound_in_start_input(void);
extern void sound_in_stop_input(void);
extern void sound_in_set_test_tone(double hz, double dbfs); /* automation "audio tone" */
extern size_t sound_in_preview_read(void *preview, int16_t *buffer, size_t frames);




extern void sound_set_cd_audio_filter(void (*filter)(int     channel,
                                                     double *buffer, void *priv),
                                      void *priv);
extern void sound_set_pc_speaker_filter(void (*filter)(int     channel,
                                                       double *buffer, void *priv),
                                        void *priv);
extern void sound_set_midi_filter(void (*filter)(int     channel,
                                                 double *buffer, void *priv),
                                  void *priv);

extern void (*filter_pc_speaker)(int channel, double *buffer, void *priv);
extern void *filter_pc_speaker_p;

extern void (*filter_midi)(int channel, double *buffer, void *priv);
extern void *filter_midi_p;

extern int sound_card_available(int card);
#ifdef EMU_DEVICE_H
extern const device_t *sound_card_getdevice(int card);
#endif
extern int         sound_card_has_config(int card);
extern int         sound_card_has_input(int card);
extern const char *sound_card_get_internal_name(int card);
extern int         sound_card_get_from_internal_name(const char *s);
extern void        sound_card_init(void);

extern void sound_speed_changed(void);

extern void sound_init(void);
extern void sound_reset(void);

extern void sound_card_reset(void);

extern void sound_recalc_timers(void);
extern void sound_close(void);

extern void sound_cd_thread_end(void);
extern void sound_cd_thread_reset(void);

extern void sound_fdd_thread_init(void);
extern void sound_fdd_thread_end(void);

extern void sound_hdd_thread_init(void);
extern void sound_hdd_thread_end(void);

extern void        sound_output_init(void);
extern int         sound_output_is_open(void);
extern void        sound_output_close(void);
extern void        al_set_midi(int freq, int buf_size);
extern void        sound_reopen_input(void);
extern void        sound_reopen_output(void);

extern unsigned long long src_freqs[I_MAX];

/* Hands a block to the host backend, and first to the automation socket's
   audio capture when it is built in. size counts values (2 per frame). */
extern void        sound_give(const void *buf, const uint8_t src, const int size);
extern int         sound_pending_frames(const uint8_t src);
extern int         sound_stream_rate(const uint8_t src);

#define givealbuffer(b)         sound_give(b, I_NORMAL, (sound_sample_rate / 50) << 1)
#define givealbuffer_music(b)   sound_give(b, I_MUSIC, MUSICBUFLEN << 1)
#define givealbuffer_ym2151(b)  sound_give(b, I_YM2151, YM2151BUFLEN << 1)
#define givealbuffer_wt(b)      sound_give(b, I_WT, WTBUFLEN << 1)
#define givealbuffer_cd(b)      sound_give(b, I_CD, CD_BUFLEN << 1)
#define givealbuffer_fdd(b, s)  sound_give(b, I_FDD, s)
#define givealbuffer_hdd(b, s)  sound_give(b, I_HDD, s)
#define givealbuffer_midi(b, s) sound_give(b, I_MIDI, s)

#define sb_vibra16c_onboard_relocate_base sb_vibra16s_onboard_relocate_base
#define sb_vibra16cl_onboard_relocate_base sb_vibra16s_onboard_relocate_base
#define sb_vibra16xv_onboard_relocate_base sb_vibra16s_onboard_relocate_base
extern void sb_vibra16s_onboard_relocate_base(uint16_t new_addr, void *priv);

#ifdef EMU_DEVICE_H
/* AdLib and AdLib Gold */
extern const device_t adlib_device;
extern const device_t adlib_mca_device;
extern const device_t adgold_device;

/* Analog Devices AD1816 */
extern const device_t ad1816_device;

/* Aztech Sound Galaxy 16 */
extern const device_t azt2316a_device;
extern const device_t azt1605_device;
extern const device_t aztpr16_device;
extern const device_t azt2316r_device;
extern const device_t azt2320_device;

/* C-Media CMI8x38 */
extern const device_t cmi8338_device;
extern const device_t cmi8338_onboard_device;
extern const device_t cmi8738_device;
extern const device_t cmi8738_onboard_device;
extern const device_t cmi8738_6ch_onboard_device;

/* Covox ISA */
extern const device_t voicemasterkey_device;
extern const device_t soundmaster_device;
extern const device_t soundmasterplus_device;
extern const device_t isadacr0_device;
extern const device_t isadacr1_device;

/* Creative Labs Game Blaster */
extern const device_t cms_device;

/* Creative Labs Sound Blaster */
extern const device_t sb_1_device;
extern const device_t sb_15_device;
extern const device_t sb_mcv_device;
extern const device_t sb_2_device;
extern const device_t sb_pro_v1_device;
extern const device_t sb_pro_v2_device;
extern const device_t sb_pro_mcv_device;
extern const device_t sb_pro_compat_device;
extern const device_t sb_16_device;
extern const device_t sb_16_scsi2_device;
extern const device_t sb_vibra16c_onboard_device;
extern const device_t sb_vibra16c_device;
extern const device_t sb_vibra16cl_onboard_device;
extern const device_t sb_vibra16cl_device;
extern const device_t sb_vibra16s_onboard_device;
extern const device_t sb_vibra16s_device;
extern const device_t sb_vibra16xv_onboard_device;
extern const device_t sb_vibra16xv_device;
extern const device_t sb_16_pnp_device;
extern const device_t sb_16_pnp_ide_device;
extern const device_t sb_16_compat_device;
extern const device_t sb_16_compat_nompu_device;
extern const device_t sb_16_reply_mca_device;
extern const device_t sb_goldfinch_device;
extern const device_t sb_32_pnp_device;
extern const device_t sb_awe32_device;
extern const device_t sb_awe32_pnp_device;
extern const device_t sb_awe32_ide_pnp_device;
extern const device_t sb_awe64_value_device;
extern const device_t sb_awe64_device;
extern const device_t sb_awe64_ide_device;
extern const device_t sb_awe64_gold_device;
extern const device_t sb_awe64d_device;

/* Crystal CS423x */
extern const device_t cs4232_device;
extern const device_t cs4232_onboard_device;
extern const device_t cs4235_device;
extern const device_t cs4235_onboard_device;
extern const device_t cs4236_onboard_device;
extern const device_t cs4236b_device;
extern const device_t cs4236b_onboard_device;
extern const device_t cs4237b_device;
extern const device_t cs4238b_device;

/* ESS Technology */
extern const device_t ess_488_device;
extern const device_t ess_1488_device;
extern const device_t ess_688_device;
extern const device_t ess_ess0100_pnp_device;
extern const device_t ess_ess0968_pnp_688_device;
extern const device_t ess_1688_device;
extern const device_t ess_1688_compaq_device;
extern const device_t ess_ess0102_pnp_device;
extern const device_t ess_ess0968_pnp_device;
extern const device_t ess_soundpiper_16_mca_device;
extern const device_t ess_soundpiper_32_mca_device;
extern const device_t ess_chipchat_16_mca_device;
extern const device_t ess_1788_device;
extern const device_t ess_1888_device;
extern const device_t ess_1888_compaq_device;
extern const device_t ess_1887_device;
extern const device_t ess_1868_device;
extern const device_t ess_1869_device;
extern const device_t ess_1869_onboard_device;
extern const device_t ess_solo1_device;
extern const device_t ess_solo1_onboard_device;

/* Yamaha DS-XG */
extern const device_t ymf724_device;
extern const device_t ymf724f_device;
extern const device_t ymf740_device;
extern const device_t ymf740c_device;
extern const device_t ymf744_device;
extern const device_t ymf754_device;
extern const device_t ymf_waveforce192xg_device;
extern const device_t ymf_aw744l2_device;
extern const device_t ymf_aw744pro2_device;
extern const device_t ymf_se440bx2_device;

/* Ensoniq AudioPCI */
extern const device_t es1370_device;
/* Aureal Vortex 2 */
extern const device_t vortex2_device;

extern const device_t es1371_device;
extern const device_t es1371_onboard_device;
extern const device_t es1373_device;
extern const device_t es1373_onboard_device;
extern const device_t ct5880_device;
extern const device_t ct5880_onboard_device;

/* Ensoniq Soundscape */
extern const device_t sscape_device;

/* Gravis UltraSound family */
extern const device_t gus_device;
extern const device_t gus_v34_device;
extern const device_t gus_v37_device;
extern const device_t gus_max_device;
extern const device_t gus_ace_device;
extern const device_t gus_extreme_device;
extern const device_t gus_vipermax_device;
extern const device_t gus_pnp_device;
extern const device_t gus_pnp_new_device;
extern const device_t gus_pnp_nocd_device;
extern const device_t gus_pnp_compaq_device;

/* IBM M-ACPA/A (Audio Capture & Playback Adapter) */
extern const device_t acpa_mca_device;

/* IBM PS/2 Speech Adapter */
extern const device_t ibm_speech_device;

/* IBM Music Feature Card */
extern const device_t imfc_device;
extern const device_t imfc_hle_device;

/* IBM PS/1 Audio Card */
extern const device_t ps1snd_device;
extern const device_t ps1midi_device;

/* Innovation SSI-2001 */
extern const device_t ssi2001_device;
extern const device_t entertainer_device;

/* Mindscape Music Board */
extern const device_t mmb_device;

/* Media Vision */
extern const device_t thunderboard_device;
extern const device_t jazz16_device;
extern const device_t soundman_wave_device;

/* Oak Technology OTI-601 */
extern const device_t mozart_device;

/* OPTi 82c93x */
extern const device_t acermagic_s20_device;
extern const device_t mirosound_pcm10_device;
extern const device_t opti_82c930_device;
extern const device_t opti_82c931_device;

/* PC Speaker */
extern const device_t speaker_device;
extern const device_t speaker_pc98_device;
extern const device_t speaker_mindset_device;

/* PC-98 C-BUS sound boards. */
extern const device_t sb_16_ct2720_device;
extern const device_t pc98_14_device;
extern const device_t pc98_26k_device;
extern const device_t pc98_26k_internal_device;
extern void pc98_26k_set_internal_irq(int level);
extern void pc98_26k_set_internal_bios(int enable);
extern const device_t pc98_86_device;
extern const device_t pc98_118_device;
extern const device_t pc98_86_internal_device;
extern void pc98_86_set_internal_enabled(int enable);
extern const device_t pc98_pcm_internal_device; /* PC-9801BX4/PC-9821Xe10 built-in CS4231 */
extern int            pc98_pcm_internal_claims_port(uint16_t port);
extern const device_t pc98_speakboard_device;
extern const device_t pc98_sparkboard_device;

/* PC-98 C-BUS sound boards. */
extern const device_t pc98_26k_device;
extern const device_t pc98_86_device;
extern const device_t pc98_speakboard_device;
extern const device_t pc98_sparkboard_device;

/* Pro Audio Spectrum, Plus, 16, and 16D */
extern const device_t pas_device;
extern const device_t pasplus_device;
extern const device_t pas16_device;
extern const device_t pas16d_device;

/* Rainbow Arts PC-Soundman */
extern const device_t soundman_device;

/* Tandy PSSJ */
extern const device_t pssj_device;
extern const device_t pssj_isa_device;
extern const device_t pssj_1e0_device;
extern void           pssj_connect_speaker(void *priv);

/* Tandy PSG */
extern const device_t tndy_device;

/* Tandy Sensation */
#define SENSATION_TANDY_VIS 0x01 /* VIS wiring: VIS DAC on IRQ 7 */

extern const device_t sensationaud_device;

/* TexElec SAAYM */
extern const device_t saaym_device;

/* Windows Sound System */
extern const device_t wss_device;
extern const device_t ncr_business_audio_device;

/* Yamaha YMF-7xx */
extern const device_t ymf701_device;
extern const device_t ymf715_onboard_device;
extern const device_t ymf718_device;
extern const device_t ymf719_device;

#ifdef USE_LIBSERIALPORT
/* External Audio device OPL2Board (Host Connected hardware)*/
extern const device_t opl2board_device;
#endif 

#endif

#endif /*EMU_SOUND_H*/
