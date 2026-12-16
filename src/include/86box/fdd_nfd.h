/*
 * 86Box T98-Next NFD (revision 0 and 1) sector-image support.
 */
#ifndef EMU_FDD_NFD_H
#define EMU_FDD_NFD_H

#ifdef __cplusplus
extern "C" {
#endif

void nfd_load(void *priv, char *fn);
void nfd_close(void *priv);

#ifdef __cplusplus
}
#endif

#endif /* EMU_FDD_NFD_H */
