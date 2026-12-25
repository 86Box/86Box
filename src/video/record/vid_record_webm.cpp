/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Video recording: WebM files with VP8 or VP9 video (libvpx) and
 *          Opus sound, written by libwebm.
 */
#include "vid_record_internal.hpp"

#ifdef USE_WEBM
#    include <algorithm>
#    include <cstdio>
#    include <deque>
#    include <thread>

#    include <opus.h>
#    include <vpx/vp8cx.h>
#    include <vpx/vpx_encoder.h>

#    include <mkvmuxer/mkvmuxer.h>
#    include <mkvmuxer/mkvwriter.h>

#    include <86box/plat.h>

namespace vidrec {
namespace {

constexpr uint64_t NS_PER_US = 1000;
constexpr uint64_t NS_PER_MS = 1000000;

class WebmSink final : public Sink {
public:
    ~WebmSink() override
    {
        if (codecOpen)
            vpx_codec_destroy(&codec);
        if (opus)
            opus_encoder_destroy(opus);
        if (image)
            vpx_img_free(image);
        if (file)
            std::fclose(file);
    }

    bool open(const video_record_params_t &params, const int w, const int h) override
    {
        bt709      = useBt709(h);
        vp9        = (params.codec == VIDEO_RECORD_VP9);
        fullChroma = vp9 && params.full_chroma;
        keyframeUs = static_cast<uint64_t>(std::max(params.keyframe_seconds, 1)) * 1000000;

        if (!openVideo(params, w, h) || (params.audio && !openAudio(params)))
            return false;

        file = plat_fopen(params.path, "wb");
        if (!file)
            return fail(VIDEO_RECORD_ERROR_FILE, params.path);
        writer = std::make_unique<mkvmuxer::MkvWriter>(file);

        if (!segment.Init(writer.get()))
            return writeError();
        segment.set_mode(mkvmuxer::Segment::kFile);
        segment.OutputCues(true);
        segment.GetSegmentInfo()->set_timecode_scale(NS_PER_MS);
        segment.GetSegmentInfo()->set_writing_app("86Box");

        videoTrack  = segment.AddVideoTrack(w, h, 1);
        auto *track = static_cast<mkvmuxer::VideoTrack *>(segment.GetTrackByNumber(videoTrack));
        if (!videoTrack || !track)
            return writeError();
        track->set_codec_id(vp9 ? mkvmuxer::Tracks::kVp9CodecId : mkvmuxer::Tracks::kVp8CodecId);
        if (params.constant_fps > 0.0)
            track->set_default_duration(static_cast<uint64_t>(1000000000.0 / params.constant_fps));

        mkvmuxer::Colour colour;
        colour.set_range(mkvmuxer::Colour::kBroadcastRange);
        colour.set_matrix_coefficients(bt709 ? mkvmuxer::Colour::kBt709 : mkvmuxer::Colour::kSmpte170MMc);
        colour.set_transfer_characteristics(bt709 ? mkvmuxer::Colour::kIturBt709Tc : mkvmuxer::Colour::kSmpte170MTc);
        colour.set_primaries(bt709 ? mkvmuxer::Colour::kIturBt709P : mkvmuxer::Colour::kSmpte170MP);
        track->SetColour(colour);

        if (opus && !addAudioTrack())
            return writeError();

        segment.CuesTrack(videoTrack);
        return true;
    }

    bool video(const Picture &canvas, const uint64_t pts, const uint64_t duration) override
    {
        uint8_t *const planes[3]  = { image->planes[0], image->planes[1], image->planes[2] };
        const int      strides[3] = { image->stride[0], image->stride[1], image->stride[2] };
        const bool     key        = !haveKey || (pts >= (lastKey + keyframeUs));

        toYuv(canvas, bt709, fullChroma, planes, strides);

        if (vpx_codec_encode(&codec, image, static_cast<vpx_codec_pts_t>(pts), static_cast<unsigned long>(duration),
                             key ? VPX_EFLAG_FORCE_KF : 0, deadline) != VPX_CODEC_OK)
            return codecError();
        return takePackets();
    }

    bool audio(const int16_t *buf, const uint64_t first) override
    {
        uint8_t         data[4000];
        const opus_int32 size = opus_encode(opus, buf, AUDIO_FRAMES, data, sizeof(data));

        if (size < 0)
            return fail(VIDEO_RECORD_ERROR_AUDIO_ENCODER, opus_strerror(size));

        /* The decoder's output runs behind by the track's codec delay, which
           players take off the timestamps again. */
        sound.push_back({ std::vector<uint8_t>(data, data + size), (first * 1000000) / AUDIO_RATE, true });
        soundEnd = first + AUDIO_FRAMES;
        return true;
    }

    /* The muxer wants the packets of both tracks in order of time. */
    bool advance(const uint64_t videoUs, const uint64_t audioUs) override
    {
        while (!pictures.empty() || !sound.empty()) {
            const bool     fromVideo = !pictures.empty() && (sound.empty() || (pictures.front().us <= sound.front().us));
            const uint64_t us        = fromVideo ? pictures.front().us : sound.front().us;

            if (fromVideo ? (sound.empty() && (us > audioUs)) : (pictures.empty() && (us > videoUs)))
                break;

            std::deque<Packet> &from   = fromVideo ? pictures : sound;
            const Packet       &packet = from.front();
            /* Rounded rather than cut off to the file's milliseconds. */
            const uint64_t      ns     = std::max(((packet.us * NS_PER_US + (NS_PER_MS / 2)) / NS_PER_MS) * NS_PER_MS, lastNs);

            if (!segment.AddFrame(packet.data.data(), packet.data.size(), fromVideo ? videoTrack : audioTrack, ns, packet.key))
                return writeError();
            lastNs = ns;
            from.pop_front();
        }
        return true;
    }

    bool finish(const uint64_t endUs) override
    {
        if (vpx_codec_encode(&codec, nullptr, 0, 1, 0, deadline) != VPX_CODEC_OK)
            return codecError();
        if (!takePackets())
            return false;

        if (opus) {
            /* Push out what the encoder still holds back. */
            const std::vector<int16_t> silence(AUDIO_FRAMES * 2, 0);

            if (!audio(silence.data(), soundEnd))
                return false;
        }
        if (!advance(UINT64_MAX, UINT64_MAX))
            return false;

        segment.set_duration(static_cast<double>(std::max(endUs * NS_PER_US, lastNs)) / NS_PER_MS);
        if (!segment.Finalize())
            return writeError();

        FILE *f = file;
        file    = nullptr;
        return !std::fclose(f) || writeError();
    }

private:
    struct Packet {
        std::vector<uint8_t> data;
        uint64_t             us;
        bool                 key;
    };

    bool codecError()
    {
        const char *text = vpx_codec_error_detail(&codec);

        return fail(VIDEO_RECORD_ERROR_VIDEO_ENCODER, text ? text : vpx_codec_error(&codec));
    }

    bool writeError()
    {
        return fail(VIDEO_RECORD_ERROR_FILE, "");
    }

    bool openVideo(const video_record_params_t &params, const int w, const int h)
    {
        vpx_codec_iface_t    *iface = vp9 ? vpx_codec_vp9_cx() : vpx_codec_vp8_cx();
        vpx_codec_enc_cfg_t   cfg;
        const int             quantizer = std::min(std::max(params.quantizer, 0), 63);
        const int             hardware  = static_cast<int>(std::thread::hardware_concurrency());
        /* Leave some for the emulator. */
        const int             threads   = (params.threads > 0) ? params.threads : std::min(std::max(hardware / 2, 1), 8);
        const vpx_codec_err_t err       = vpx_codec_enc_config_default(iface, &cfg, 0);

        if (err != VPX_CODEC_OK)
            return fail(VIDEO_RECORD_ERROR_VIDEO_ENCODER, vpx_codec_err_to_string(err));

        cfg.g_w               = static_cast<unsigned>(w);
        cfg.g_h               = static_cast<unsigned>(h);
        cfg.g_timebase.num    = 1;
        cfg.g_timebase.den    = 1000000;
        cfg.g_threads         = static_cast<unsigned>(std::min(threads, 64));
        cfg.g_profile         = fullChroma ? 1 : 0;
        cfg.g_pass            = VPX_RC_ONE_PASS;
        cfg.g_lag_in_frames   = 0;
        cfg.rc_dropframe_thresh = 0;
        /* Keyframes are asked for by time: with a variable rate, a number of
           frames says nothing. */
        cfg.kf_mode     = VPX_KF_AUTO;
        cfg.kf_min_dist = 0;
        cfg.kf_max_dist = 100000;
        if (params.bitrate > 0) {
            cfg.rc_end_usage      = VPX_VBR;
            cfg.rc_target_bitrate = static_cast<unsigned>(params.bitrate);
        } else if (vp9)
            cfg.rc_end_usage = VPX_Q;
        else {
            /* VP8 has no such mode that keeps to the quality when it runs in
               real time, but it can be left no choice. */
            cfg.rc_end_usage      = VPX_VBR;
            cfg.rc_target_bitrate = 1000000;
            cfg.rc_min_quantizer  = static_cast<unsigned>(quantizer);
            cfg.rc_max_quantizer  = static_cast<unsigned>(quantizer);
        }

        if (vpx_codec_enc_init(&codec, iface, &cfg, 0) != VPX_CODEC_OK)
            return codecError();
        codecOpen = true;

        /* The slow end of the scale looks harder for savings, without regard
           to the time it takes. */
        const int speed = std::min(std::max(params.speed, 0), 9);
        deadline        = (speed < 4) ? VPX_DL_GOOD_QUALITY : VPX_DL_REALTIME;

        if (vp9) {
            vpx_codec_control(&codec, VP8E_SET_CPUUSED, speed);
            vpx_codec_control(&codec, VP9E_SET_ROW_MT, 1);
            vpx_codec_control(&codec, VP9E_SET_TILE_COLUMNS, 6);
            vpx_codec_control(&codec, VP9E_SET_COLOR_SPACE, bt709 ? VPX_CS_BT_709 : VPX_CS_SMPTE_170);
            vpx_codec_control(&codec, VP9E_SET_COLOR_RANGE, VPX_CR_STUDIO_RANGE);
            if (params.bitrate <= 0)
                vpx_codec_control(&codec, VP8E_SET_CQ_LEVEL, quantizer);
        } else {
            int tokens = 0;

            while ((tokens < 3) && ((2 << tokens) <= threads))
                tokens++;
            vpx_codec_control(&codec, VP8E_SET_CPUUSED, (speed < 4) ? speed : -std::min((speed - 3) * 3, 16));
            vpx_codec_control(&codec, VP8E_SET_TOKEN_PARTITIONS, tokens);
            /* Text and flat colours outlast their change: don't wait to clean them up. */
            vpx_codec_control(&codec, VP8E_SET_STATIC_THRESHOLD, 0);
        }

        image = vpx_img_alloc(nullptr, fullChroma ? VPX_IMG_FMT_I444 : VPX_IMG_FMT_I420, static_cast<unsigned>(w),
                              static_cast<unsigned>(h), 32);
        if (!image)
            return fail(VIDEO_RECORD_ERROR_VIDEO_ENCODER, "");
        image->cs    = bt709 ? VPX_CS_BT_709 : VPX_CS_SMPTE_170;
        image->range = VPX_CR_STUDIO_RANGE;
        return true;
    }

    bool openAudio(const video_record_params_t &params)
    {
        int err = OPUS_OK;

        opus = opus_encoder_create(AUDIO_RATE, 2, OPUS_APPLICATION_AUDIO, &err);
        if (!opus || (err != OPUS_OK))
            return fail(VIDEO_RECORD_ERROR_AUDIO_ENCODER, opus_strerror(err));
        opus_encoder_ctl(opus, OPUS_SET_BITRATE(std::min(std::max(params.audio_bitrate, 16), 510) * 1000));
        opus_encoder_ctl(opus, OPUS_GET_LOOKAHEAD(&lookahead));
        return true;
    }

    bool addAudioTrack()
    {
        /* RFC 7845, section 5.1. */
        const uint8_t head[19] = {
            'O', 'p', 'u', 's', 'H', 'e', 'a', 'd', 1, 2,
            static_cast<uint8_t>(lookahead & 0xff), static_cast<uint8_t>((lookahead >> 8) & 0xff),
            static_cast<uint8_t>(AUDIO_RATE & 0xff), static_cast<uint8_t>((AUDIO_RATE >> 8) & 0xff), 0, 0,
            0, 0, 0
        };

        audioTrack  = segment.AddAudioTrack(AUDIO_RATE, 2, 2);
        auto *track = static_cast<mkvmuxer::AudioTrack *>(segment.GetTrackByNumber(audioTrack));
        if (!audioTrack || !track)
            return false;
        track->set_codec_id(mkvmuxer::Tracks::kOpusCodecId);
        track->set_codec_delay((static_cast<uint64_t>(lookahead) * 1000000000) / AUDIO_RATE);
        track->set_seek_pre_roll(80 * NS_PER_MS);
        return track->SetCodecPrivate(head, sizeof(head));
    }

    bool takePackets()
    {
        vpx_codec_iter_t           iter = nullptr;
        const vpx_codec_cx_pkt_t *pkt;

        while ((pkt = vpx_codec_get_cx_data(&codec, &iter)) != nullptr) {
            if (pkt->kind != VPX_CODEC_CX_FRAME_PKT)
                continue;

            const auto    *data = static_cast<const uint8_t *>(pkt->data.frame.buf);
            const uint64_t us   = static_cast<uint64_t>(pkt->data.frame.pts);
            const bool     key  = (pkt->data.frame.flags & VPX_FRAME_IS_KEY) != 0;

            if (key) {
                haveKey = true;
                lastKey = us;
            }
            pictures.push_back({ std::vector<uint8_t>(data, data + pkt->data.frame.sz), us, key });
        }
        return true;
    }

    bool                                  vp9        = false;
    bool                                  bt709      = false;
    bool                                  fullChroma = false;
    vpx_codec_ctx_t                       codec {};
    bool                                  codecOpen = false;
    unsigned long                         deadline  = VPX_DL_REALTIME;
    vpx_image_t                          *image     = nullptr;
    uint64_t                              keyframeUs = 0;
    uint64_t                              lastKey    = 0;
    bool                                  haveKey    = false;
    OpusEncoder                          *opus       = nullptr;
    opus_int32                            lookahead  = 0;
    uint64_t                              soundEnd   = 0;
    std::deque<Packet>                    pictures;
    std::deque<Packet>                    sound;
    FILE                                 *file = nullptr;
    std::unique_ptr<mkvmuxer::MkvWriter>  writer;
    mkvmuxer::Segment                     segment;
    uint64_t                              videoTrack = 0;
    uint64_t                              audioTrack = 0;
    uint64_t                              lastNs     = 0;
};

}

std::unique_ptr<Sink>
createWebmSink()
{
    return std::make_unique<WebmSink>();
}

}

int
video_record_has_webm(void)
{
    return 1;
}

#else

namespace vidrec {

std::unique_ptr<Sink>
createWebmSink()
{
    return nullptr;
}

}

int
video_record_has_webm(void)
{
    return 0;
}

#endif
