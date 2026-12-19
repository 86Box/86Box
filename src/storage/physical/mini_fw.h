/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_MINI_FW_H
#define PS_MINI_FW_H
#include "drive_fw_io.h"
struct mini_fw;
struct mini_fw *mini_fw_create(const char *profile, const unsigned char *rom, unsigned size);
struct mini_fw *mini_fw_clone(const struct mini_fw *f);
void mini_fw_destroy(struct mini_fw *f);
void mini_fw_reset(struct mini_fw *f);
void mini_fw_tick(struct mini_fw *f, struct drive_fw_io *io);
double mini_fw_rpm_factor(const struct mini_fw *f);
#endif
