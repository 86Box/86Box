#ifndef EMU_SOUND_MIDI_H
#define EMU_SOUND_MIDI_H

#include <86box/timer.h>

#define MIDI_BYTE_US 320 /* 8N1 at 31,250 baud */
#define SYSEX_SIZE 8192

#define RENDER_RATE                100

extern uint8_t MIDI_InSysexBuf[SYSEX_SIZE];
extern uint8_t MIDI_evt_len[256];

extern int midi_output_device_current;
extern int midi_input_device_current;

extern void (*input_msg)(void *priv, uint8_t *msg, uint32_t len);
extern int (*input_sysex)(void *priv, uint8_t *buf, uint32_t len, int abort);
extern void *midi_in_p;

extern int midi_out_device_available(int card);
extern int midi_in_device_available(int card);
#ifdef EMU_DEVICE_H
const device_t *midi_out_device_getdevice(int card);
const device_t *midi_in_device_getdevice(int card);
#endif
extern int         midi_out_device_has_config(int card);
extern int         midi_in_device_has_config(int card);
extern const char *midi_out_device_get_internal_name(int card);
extern const char *midi_in_device_get_internal_name(int card);
extern int         midi_out_device_get_from_internal_name(char *s);
extern int         midi_in_device_get_from_internal_name(char *s);
extern void        midi_out_device_init(void);
extern void        midi_in_device_init(void);
extern void        midi_config_changed(void);

typedef struct midi_device_t {
    void (*play_sysex)(uint8_t *sysex, unsigned int len);
    void (*play_msg)(uint8_t *msg);
    void (*poll)(void);
    void (*reset)(void);
    int (*write)(uint8_t val);
    int pace_sysex;  /* Enforce spacing between SysEx packets on a host port. */
    int port_select; /* Pass Roland 0xF5 <port> messages to play_msg(). */
} midi_device_t;

typedef struct midi_in_handler_t {
    uint8_t *buf;
    uint32_t len;

    void (*msg)(void *priv, uint8_t *msg, uint32_t len);
    int (*sysex)(void *priv, uint8_t *buffer, uint32_t len, int abort);
    int (*remain)(void *priv);
    uint32_t mask;
    struct midi_in_handler_t *priv;
    struct midi_in_handler_t *prev;
    struct midi_in_handler_t *next;
} midi_in_handler_t;

typedef struct midi_t {
    unsigned int   generation;
    uint8_t        midi_rt_buf[8];
    uint8_t        midi_cmd_buf[8];
    uint8_t        midi_status;
    uint8_t        midi_sysex_data[SYSEX_SIZE];
    int            midi_cmd_pos;
    int            midi_cmd_len;
    int            midi_cmd_r;
    int            midi_realtime;
    int            thruchan;
    int            midi_clockout;
    unsigned int   midi_sysex_start;
    unsigned int   midi_sysex_delay;
    unsigned int   midi_pos;
    midi_device_t *m_out_device;
    midi_device_t *m_in_device;
} midi_t;

extern midi_t *midi_out;
extern midi_t *midi_in;

extern void midi_out_init(midi_device_t *device);
extern void midi_in_init(midi_device_t *device, midi_t **mididev);
extern void midi_out_close(void);
extern void midi_in_close(void);
extern void midi_raw_out_rt_byte(uint8_t val);
extern void midi_raw_out_thru_rt_byte(uint8_t val);
extern void midi_raw_out_byte(uint8_t val);
extern void midi_stream_write(midi_t *stream, uint8_t val);

/* One serial transmitter per port. Count includes the byte on the wire.
   The device supplies storage for ports with larger FIFOs. */
typedef struct midi_tx_t {
    pc_timer_t   timer;
    midi_t       stream;
    uint8_t      data[17];
    uint8_t     *fifo;
    unsigned int size;
    unsigned int head;
    unsigned int count;
    void       (*complete)(void *priv);
    void        *priv;
} midi_tx_t;

extern void midi_tx_init(midi_tx_t *tx, uint8_t *fifo, unsigned int size, void (*complete)(void *), void *priv);
extern void midi_tx_reset(midi_tx_t *tx);
extern void midi_tx_write(midi_tx_t *tx, uint8_t val);

static __inline int
midi_tx_ready(const midi_tx_t *tx)
{
    return tx->count < tx->size;
}

extern void midi_clear_buffer(void);
extern void midi_poll(void);
extern void midi_reset(void);

enum {
    MIDI_CMD_GM_ON = 0,
    MIDI_CMD_GS_RESET,
    MIDI_CMD_XG_ON,
    MIDI_CMD_MT32_RESET,
    MIDI_CMD_ALL_NOTES_OFF
};

extern int  midi_out_device_is_open(void);
extern void midi_out_send_command(int cmd);

extern void midi_in_mpu_handler(int set,
                                void (*msg)(void *, uint8_t *, uint32_t),
                                int (*sysex)(void *, uint8_t *, uint32_t, int),
                                int (*remain)(void *), void *priv);
extern void midi_in_handler(int set,
                            void (*msg)(void *priv, uint8_t *msg, uint32_t len),
                            int (*sysex)(void *priv, uint8_t *buffer, uint32_t len, int abort),
                            int (*remain)(void *priv),
                            void *priv);
extern void midi_in_handlers_clear(void);
extern void midi_in_msg(uint8_t *msg, uint32_t len);
extern void midi_in_sysex(uint8_t *buffer, uint32_t len);

#if 0
#    ifdef _WIN32
#        define SYSTEM_MIDI_NAME          "Windows MIDI"
#        define SYSTEM_MIDI_INTERNAL_NAME "windows_midi"
#    else
#        define SYSTEM_MIDI_NAME          "System MIDI"
#        define SYSTEM_MIDI_INTERNAL_NAME "system_midi"
#    endif
#else
#    define SYSTEM_MIDI_NAME          "System MIDI"
#    define SYSTEM_MIDI_INTERNAL_NAME "system_midi"
#endif

#define MIDI_INPUT_NAME          "MIDI Input Device"
#define MIDI_INPUT_INTERNAL_NAME "midi_in"

#ifdef EMU_DEVICE_H
extern const device_t rtmidi_output_device;
extern const device_t rtmidi_input_device;
extern const device_t opl4_midi_device;
#    ifdef USE_FLUIDSYNTH
extern const device_t fluidsynth_device;
#    endif /* USE_FLUIDSYNTH */
#    ifdef USE_MUNT
extern const device_t mt32_old_device;
extern const device_t mt32_new_device;
extern const device_t cm32l_device;
extern const device_t cm32ln_device;
#    endif /* USE_MUNT */
#    ifdef USE_SOUNDCANVAS
extern const device_t soundcanvas_device;
extern const device_t emu88_device;
#    endif /* USE_SOUNDCANVAS */
#endif

#endif /*EMU_SOUND_MIDI_H*/
