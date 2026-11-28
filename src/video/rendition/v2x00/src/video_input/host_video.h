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
struct _device_;
extern const struct _device_ verite_v2200_research_device;
extern const struct _device_ verite_hercules_thriller3d_device;

rdv_host_video *rdv_host_video_open(const char *ffmpeg, const char *source, bool network, bool pal);
void rdv_host_video_close(rdv_host_video *video);
bool rdv_host_video_has_signal(rdv_host_video *video);
/* Call on the emulation thread. The pointer stays valid through the odd field. */
const uint8_t *rdv_host_video_frame(rdv_host_video *video, bool odd);
/* The caller must have parked the CPU before replacing the host source. */
bool rdv86_has_video_input(const struct _device_ *device);
void rdv86_video_input_apply(const struct _device_ *device, int instance, int mode, const char *source,
                             const char *ffmpeg, bool pal);

#ifdef __cplusplus
}
#endif

#endif
