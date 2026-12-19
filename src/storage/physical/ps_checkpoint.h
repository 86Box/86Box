/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_CHECKPOINT_H
#define PS_CHECKPOINT_H

typedef struct ps_checkpoint ps_checkpoint;

/* Optional helper for an already-open, writable SQLite WAL sidecar.
 * The owner retains transaction and durability policy. Notify only after
 * commit. Stop after the last notification, before closing the writer.
 * On failure or for temporary media, NULL leaves SQLite's normal WAL
 * handling in place. Both notify and stop accept NULL. */
ps_checkpoint *ps_checkpoint_start(const char *utf8path);
void ps_checkpoint_notify(ps_checkpoint *worker);
void ps_checkpoint_stop(ps_checkpoint *worker);

#endif
