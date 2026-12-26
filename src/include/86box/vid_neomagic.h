/* Host controls for the optional NeoMagic DSTN display. */
#ifndef EMU_VID_NEOMAGIC_H
#define EMU_VID_NEOMAGIC_H

struct monitor_t;

/* Returns zero when this monitor has no simulated panel. */
int neomagic_dstn_get(const struct monitor_t *monitor, int *brightness, int *contrast);
void neomagic_dstn_set(const struct monitor_t *monitor, int brightness, int contrast, int save);

#endif
