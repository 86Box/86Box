/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef MFM_FW_H
#define MFM_FW_H
#include "drive_fw_io.h"
struct mfm_fw;
struct mfm_fw *mfm_fw_create(const char *profile, const unsigned char *rom, unsigned size);
struct mfm_fw *mfm_fw_clone(const struct mfm_fw *);
void mfm_fw_destroy(struct mfm_fw *);
void mfm_fw_reset(struct mfm_fw *);
void mfm_fw_tick(struct mfm_fw *, struct drive_fw_io *io);
#endif
