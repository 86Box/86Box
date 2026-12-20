#ifndef SOUND_RESID_H
#define SOUND_RESID_H

#ifdef __cplusplus
extern "C" {
#endif
/* The first two values are the original hexadecimal sid_config settings.
   Sample codes identify measured combined waveforms in WaveformCalculator.cpp. */
enum {
    SID_6581_R4_AR = 0,
    SID_8580_R5_1088,
    SID_6581_R2_4383,
    SID_6581_R2_0384,
    SID_6581_R3_0486,
    SID_8580_R5_4887,
    SID_8580_R5_1489,
    SID_PROFILE_COUNT
};
static inline int
sid_is_8580(int type)
{
    return type == SID_8580_R5_1088 || type == SID_8580_R5_4887 || type == SID_8580_R5_1489;
}

void   *sid_init(int type, double curve);
void    sid_set_6581_options(void *priv, int capacitance_pf, int strong_ps);
void    sid_close(void *priv);
void    sid_reset(void *priv);
uint8_t sid_read(uint16_t addr, void *priv);
void    sid_write(uint16_t addr, uint8_t val, void *priv);
void    sid_fillbuf(int16_t *buf, int len, void *priv);
#ifdef __cplusplus
}
#endif

#endif /*SOUND_RESID_H*/
