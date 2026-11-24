/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-000, RDV-EVID-216: host decoder interface for decoded VIn fields.
 */
#ifndef RDV2X_HOST_VIDEO_H
#define RDV2X_HOST_VIDEO_H

#include <stdbool.h>
#include <stdint.h>

#define RDV_VIDEO_INPUT_WIDTH 640u
#define RDV_VIDEO_INPUT_NTSC_HEIGHT 480u
#define RDV_VIDEO_INPUT_PAL_HEIGHT 576u

#ifdef __cplusplus
extern "C" {
#endif

typedef struct rdv_host_video rdv_host_video;

rdv_host_video *rdv_host_video_open(const char *ffmpeg, const char *source, bool network, bool pal);
void rdv_host_video_close(rdv_host_video *video);
bool rdv_host_video_has_signal(rdv_host_video *video);
/* Call on the emulation thread. The pointer stays valid through the odd field. */
const uint8_t *rdv_host_video_frame(rdv_host_video *video, bool odd);

#ifdef __cplusplus
}
#endif

#endif
