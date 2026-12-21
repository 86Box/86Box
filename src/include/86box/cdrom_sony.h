#ifndef EMU_CDROM_SONY_H
#define EMU_CDROM_SONY_H

extern const device_t sony_cdu31a_device;
extern const device_t sony_creative_device;
extern void *sony_init_embedded(uint16_t base, const device_t *owner, int owner_instance);
extern void  sony_embedded_close(void *priv);

#endif
