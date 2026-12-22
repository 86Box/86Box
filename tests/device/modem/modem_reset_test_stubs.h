/*
 * 86Box    A hypervisor and IBM PC system emulator.
 *
 *          Shared stubs for modem reset tests.
 *
 * Authors: Jasmine Iwanek, <jriwanek@gmail.com>
 *
 *          Copyright 2025-2026 Jasmine Iwanek.
 */
static int test_speaker_mode;
static int test_speaker_level;

void pclog(UNUSED(const char *format), ...) {}
void sound_in_stop_input(void) {}
void modem_sound_event(UNUSED(modem_sound_t *sound), UNUSED(int type),
                       UNUSED(const char *number), UNUSED(int arg)) {}
void modem_sound_speaker(UNUSED(modem_sound_t *sound), int mode, int level)
{
    test_speaker_mode = mode;
    test_speaker_level = level;
}
uint32_t modem_sound_busy_ms(UNUSED(modem_sound_t *sound)) { return 3000; }
static uint32_t test_line_rate    = 33600;
static uint32_t test_line_tx_rate = 33600;
uint32_t modem_sound_line_rate(UNUSED(modem_sound_t *sound), UNUSED(uint32_t baud)) { return test_line_rate; }
uint32_t modem_sound_line_tx_rate(UNUSED(modem_sound_t *sound), UNUSED(uint32_t baud)) { return test_line_tx_rate; }
static modem_sound_modulation_t test_modulation;
static int                      test_modulation_refused;
int modem_sound_set_modulation(UNUSED(modem_sound_t *sound), const modem_sound_modulation_t *modulation)
{
    if (modulation && test_modulation_refused)
        return 0;
    test_modulation = modulation ? *modulation : (modem_sound_modulation_t) { 0 };
    return 1;
}
int modem_sound_standard(UNUSED(modem_sound_t *sound), UNUSED(uint32_t baud)) { return MODEM_SOUND_STD_V90; }
void ppp_close(UNUSED(ppp_ctx_t *ctx)) {}
void slip_auth_close(UNUSED(slip_auth_ctx_t *ctx)) {}
void ppp_rx_byte(UNUSED(ppp_ctx_t *ctx), UNUSED(uint8_t byte)) { abort(); }
bool slip_auth_rx_byte(UNUSED(slip_auth_ctx_t *ctx), UNUSED(uint8_t byte)) { abort(); }
void modem_ras_rx_byte(UNUSED(modem_ras_decoder_t *decoder), UNUSED(uint8_t byte)) { abort(); }
void fatal(UNUSED(const char *format), ...) { abort(); }
void modem_ras_decoder_init(UNUSED(modem_ras_decoder_t *decoder),
                            UNUSED(modem_ras_frame_callback_t callback),
                            UNUSED(modem_ras_event_callback_t event_callback),
                            UNUSED(void *priv)) {}
void voice_silence_init(UNUSED(voice_silence_t *state), UNUSED(int sensitivity)) {}
void plat_netsocket_close(UNUSED(SOCKET socket)) {}
SOCKET plat_netsocket_accept(UNUSED(SOCKET socket)) { return (SOCKET) -1; }
SOCKET plat_netsocket_create_server(UNUSED(int type), UNUSED(unsigned short port))
{
    return (SOCKET) -1;
}
