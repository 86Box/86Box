#ifndef EMU_CDROM_PHILIPS_H
#define EMU_CDROM_PHILIPS_H
extern const device_t philips_cm250_device;
extern void *cm_init_embedded(uint16_t base, int irq, const device_t *owner, int owner_instance);
extern void  cm_embedded_close(void *priv);
#endif
