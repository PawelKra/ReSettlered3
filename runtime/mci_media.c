/* MCI media playback powered by FFmpeg: plays Indeo 5 AVI cutscenes
 * (AVIVideo!... alias test) and mission briefing WAV voiceovers
 * (alias siedler3briefing) natively on Apple Silicon. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef HAVE_FFMPEG
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
#endif

#include "host.h"
#include "patchlist.h"
#include "rt.h"

#ifdef HAVE_FFMPEG

#define MAX_SLOTS 4
#define VQ_CAP 12
#define ARING_FRAMES (AUDIO_RATE * 2) /* 2 seconds of 48 kHz stereo float */

typedef struct {
    uint16_t *rgb565;
    int w, h;
    double pts;
} VidFrame;

typedef struct {
    bool used;
    bool is_video;
    bool playing;
    bool eof;
    char alias[64];
    uint32_t notify_hwnd;
    uint64_t start_us;

    AVFormatContext *fmt;
    int vstream, astream;
    AVCodecContext *vdec, *adec;
    struct SwsContext *sws;
    SwrContext *swr;
    AVPacket *pkt;
    AVFrame *frame;

    int out_w, out_h;
    double vtb, vfps;
    int64_t vframe_idx;

    /* Decoded RGB565 video frame queue (main thread only) */
    VidFrame vq[VQ_CAP];
    int vq_head, vq_count;

    /* Decoded 48 kHz stereo float audio ring buffer (guarded by audio_lock) */
    float *aring;
    uint32_t aring_r, aring_w; /* monotonic frame counters */
} MediaSlot;

static MediaSlot slots[MAX_SLOTS];
static int mci_vol_pct = -1;
static float mci_gain = 1.0f;

static void mci_init_volume(void)
{
    if (mci_vol_pct >= 0)
        return;
    int v = settings_get(SET_CUTSCENE_VOLUME, 100);
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    mci_vol_pct = v;
    mci_gain = (float)v / 100.0f;
}

void mci_media_set_volume(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    audio_lock();
    mci_vol_pct = percent;
    mci_gain = (float)percent / 100.0f;
    audio_unlock();
}

int mci_media_get_volume(void)
{
    mci_init_volume();
    return mci_vol_pct;
}

static MediaSlot *find_slot(const char *alias)
{
    for (int i = 0; i < MAX_SLOTS; i++)
        if (slots[i].used && !strcasecmp(slots[i].alias, alias))
            return &slots[i];
    return NULL;
}

static uint32_t aring_avail_locked(const MediaSlot *m) { return m->aring_w - m->aring_r; }
static uint32_t aring_free_locked(const MediaSlot *m) { return ARING_FRAMES - (m->aring_w - m->aring_r); }

static void aring_push_locked(MediaSlot *m, const float *samples, uint32_t nframes)
{
    uint32_t free_n = aring_free_locked(m);
    if (nframes > free_n)
        nframes = free_n;
    for (uint32_t i = 0; i < nframes; i++) {
        uint32_t idx = (m->aring_w++ % ARING_FRAMES) * 2;
        m->aring[idx] = samples[2 * i];
        m->aring[idx + 1] = samples[2 * i + 1];
    }
}

static void slot_close(MediaSlot *m)
{
    if (!m || !m->used)
        return;
    audio_lock();
    m->playing = false;
    m->aring_r = m->aring_w = 0;
    float *ring = m->aring;
    m->aring = NULL;
    audio_unlock();
    free(ring);

    for (int i = 0; i < m->vq_count; i++)
        free(m->vq[(m->vq_head + i) % VQ_CAP].rgb565);
    m->vq_head = m->vq_count = 0;

    if (m->sws) sws_freeContext(m->sws);
    if (m->swr) swr_free(&m->swr);
    if (m->vdec) avcodec_free_context(&m->vdec);
    if (m->adec) avcodec_free_context(&m->adec);
    if (m->fmt) avformat_close_input(&m->fmt);
    if (m->pkt) av_packet_free(&m->pkt);
    if (m->frame) av_frame_free(&m->frame);
    memset(m, 0, sizeof *m);
}

static bool open_decoder(AVStream *st, AVCodecContext **out)
{
    const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!codec)
        return false;
    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    if (!ctx)
        return false;
    if (avcodec_parameters_to_context(ctx, st->codecpar) < 0 || avcodec_open2(ctx, codec, NULL) < 0) {
        avcodec_free_context(&ctx);
        return false;
    }
    *out = ctx;
    return true;
}

bool mci_media_open(const char *alias, const char *guest_path, bool is_video)
{
    if (!alias || !*alias || !guest_path || !*guest_path)
        return false;
    MediaSlot *existing = find_slot(alias);
    if (existing)
        slot_close(existing);

    char host[VFS_HOST_MAX];
    if (!vfs_lookup(guest_path, host, sizeof host)) {
        rt_log("mci media: file not found: %s", guest_path);
        return false;
    }

    int idx = -1;
    for (int i = 0; i < MAX_SLOTS; i++)
        if (!slots[i].used) {
            idx = i;
            break;
        }
    if (idx < 0)
        return false;

    MediaSlot *m = &slots[idx];
    memset(m, 0, sizeof *m);
    m->used = true;
    m->is_video = is_video;
    m->vstream = m->astream = -1;
    snprintf(m->alias, sizeof m->alias, "%s", alias);

    av_log_set_level(AV_LOG_ERROR);
    if (avformat_open_input(&m->fmt, host, NULL, NULL) < 0 || avformat_find_stream_info(m->fmt, NULL) < 0) {
        rt_log("mci media: failed to open %s", host);
        slot_close(m);
        return false;
    }

    for (unsigned i = 0; i < m->fmt->nb_streams; i++) {
        enum AVMediaType t = m->fmt->streams[i]->codecpar->codec_type;
        if (is_video && t == AVMEDIA_TYPE_VIDEO && m->vstream < 0)
            m->vstream = (int)i;
        else if (t == AVMEDIA_TYPE_AUDIO && m->astream < 0)
            m->astream = (int)i;
    }

    if (m->vstream >= 0) {
        AVStream *vs = m->fmt->streams[m->vstream];
        if (!open_decoder(vs, &m->vdec)) {
            rt_log("mci media: cannot open video decoder for %s", host);
            slot_close(m);
            return false;
        }
        /* Upscale 320x240 cutscenes cleanly 2x to match the 640x480 mode S3 sets */
        m->out_w = (m->vdec->width == 320 && m->vdec->height == 240) ? 640 : m->vdec->width;
        m->out_h = (m->vdec->width == 320 && m->vdec->height == 240) ? 480 : m->vdec->height;
        m->vtb = av_q2d(vs->time_base);
        m->vfps = av_q2d(av_guess_frame_rate(m->fmt, vs, NULL));
        if (m->vfps <= 0.0)
            m->vfps = 25.0;
    }

    if (m->astream >= 0) {
        AVStream *as = m->fmt->streams[m->astream];
        if (open_decoder(as, &m->adec)) {
            AVChannelLayout out_ch = AV_CHANNEL_LAYOUT_STEREO;
            AVChannelLayout in_ch = m->adec->ch_layout;
            if (in_ch.nb_channels <= 0)
                av_channel_layout_default(&in_ch, 2);
            if (swr_alloc_set_opts2(&m->swr, &out_ch, AV_SAMPLE_FMT_FLT, AUDIO_RATE,
                                    &in_ch, m->adec->sample_fmt, m->adec->sample_rate, 0, NULL) < 0 ||
                swr_init(m->swr) < 0) {
                swr_free(&m->swr);
                avcodec_free_context(&m->adec);
                m->astream = -1;
            } else {
                float *ring = calloc((size_t)ARING_FRAMES * 2, sizeof(float));
                audio_lock();
                m->aring = ring;
                m->aring_r = m->aring_w = 0;
                audio_unlock();
            }
        } else {
            m->astream = -1;
        }
    }

    m->pkt = av_packet_alloc();
    m->frame = av_frame_alloc();
    if (!m->pkt || !m->frame || (m->vstream < 0 && m->astream < 0)) {
        slot_close(m);
        return false;
    }
    DEBUG("mci media: opened %s (%s) video=%dx%d->%dx%d audio=%d Hz",
          alias, guest_path, m->vdec ? m->vdec->width : 0, m->vdec ? m->vdec->height : 0,
          m->out_w, m->out_h, m->adec ? m->adec->sample_rate : 0);
    return true;
}

static void drain_video(MediaSlot *m)
{
    while (m->vq_count < VQ_CAP && avcodec_receive_frame(m->vdec, m->frame) == 0) {
        if (!m->sws) {
            m->sws = sws_getContext(m->frame->width, m->frame->height, (enum AVPixelFormat)m->frame->format,
                                    m->out_w, m->out_h, AV_PIX_FMT_RGB565LE, SWS_BICUBIC, NULL, NULL, NULL);
            if (!m->sws)
                break;
        }
        uint16_t *rgb = malloc((size_t)m->out_w * (size_t)m->out_h * 2);
        if (!rgb)
            break;
        uint8_t *dst[4] = {(uint8_t *)rgb, NULL, NULL, NULL};
        int dst_stride[4] = {m->out_w * 2, 0, 0, 0};
        sws_scale(m->sws, (const uint8_t *const *)m->frame->data, m->frame->linesize,
                  0, m->frame->height, dst, dst_stride);
        double pts = (m->frame->best_effort_timestamp != AV_NOPTS_VALUE)
                         ? (double)m->frame->best_effort_timestamp * m->vtb
                         : (double)m->vframe_idx / m->vfps;
        m->vframe_idx++;
        int pos = (m->vq_head + m->vq_count++) % VQ_CAP;
        m->vq[pos] = (VidFrame){rgb, m->out_w, m->out_h, pts};
    }
}

static void drain_audio(MediaSlot *m)
{
    float tmp[4096 * 2];
    while (avcodec_receive_frame(m->adec, m->frame) == 0) {
        int max_out = swr_get_out_samples(m->swr, m->frame->nb_samples);
        if (max_out <= 0)
            continue;
        float *buf = max_out <= 4096 ? tmp : malloc((size_t)max_out * 2 * sizeof(float));
        if (!buf)
            continue;
        uint8_t *out_planes[1] = {(uint8_t *)buf};
        int got = swr_convert(m->swr, out_planes, max_out,
                              (const uint8_t **)m->frame->extended_data, m->frame->nb_samples);
        if (got > 0) {
            audio_lock();
            if (m->aring)
                aring_push_locked(m, buf, (uint32_t)got);
            audio_unlock();
        }
        if (buf != tmp)
            free(buf);
    }
}

static void pump_slot(MediaSlot *m)
{
    /* Read packets until we have a few video frames queued and audio headroom */
    for (int iter = 0; iter < 16 && !m->eof; iter++) {
        bool need_v = m->vdec && m->vq_count < 4;
        uint32_t afree = 0;
        if (m->adec && m->aring) {
            audio_lock();
            afree = aring_free_locked(m);
            audio_unlock();
        }
        bool need_a = m->adec && m->aring && afree > AUDIO_RATE / 2 && (!m->vdec || m->vq_count < VQ_CAP - 1);
        if (!need_v && !need_a)
            break;
        if (m->vdec && m->vq_count >= VQ_CAP - 1)
            break;

        int r = av_read_frame(m->fmt, m->pkt);
        if (r < 0) {
            m->eof = true;
            if (m->vdec) {
                avcodec_send_packet(m->vdec, NULL);
                drain_video(m);
            }
            if (m->adec) {
                avcodec_send_packet(m->adec, NULL);
                drain_audio(m);
            }
            break;
        }
        if (m->pkt->stream_index == m->vstream && m->vdec) {
            if (avcodec_send_packet(m->vdec, m->pkt) == 0)
                drain_video(m);
        } else if (m->pkt->stream_index == m->astream && m->adec) {
            if (avcodec_send_packet(m->adec, m->pkt) == 0)
                drain_audio(m);
        }
        av_packet_unref(m->pkt);
    }
}

bool mci_media_play(const char *alias, uint32_t notify_hwnd)
{
    MediaSlot *m = find_slot(alias);
    if (!m)
        return false;
    if (m->is_video && patch_on(P_SKIP_INTRO)) {
        DEBUG("mci media: skipping %s (skip_intro=1)", alias);
        return false;
    }
    if (m->astream >= 0) {
        dsound_ensure_audio();
        mci_init_volume();
    }
    m->notify_hwnd = notify_hwnd;
    m->eof = false;
    m->vframe_idx = 0;
    /* Pre-fill first frames + initial audio before starting the clock */
    pump_slot(m);
    audio_lock();
    m->start_us = host_time_us();
    m->playing = true;
    audio_unlock();
    /* Show frame 0 immediately so the screen never flashes black */
    if (m->vdec && m->vq_count > 0) {
        VidFrame f = m->vq[m->vq_head];
        m->vq_head = (m->vq_head + 1) % VQ_CAP;
        m->vq_count--;
        video_present_host_rgb565(f.rgb565, f.w, f.h);
        free(f.rgb565);
    }
    DEBUG("mci media: playing %s (notify=0x%08x)", alias, notify_hwnd);
    return true;
}

void mci_media_stop(const char *alias)
{
    MediaSlot *m = find_slot(alias);
    if (!m)
        return;
    audio_lock();
    m->playing = false;
    m->aring_r = m->aring_w = 0;
    audio_unlock();
}

void mci_media_close(const char *alias)
{
    slot_close(find_slot(alias));
}

bool mci_media_is_playing(const char *alias)
{
    MediaSlot *m = find_slot(alias);
    return m && m->playing;
}

void mci_media_tick(void)
{
    uint64_t now = host_time_us();
    for (int i = 0; i < MAX_SLOTS; i++) {
        MediaSlot *m = &slots[i];
        if (!m->used || !m->playing)
            continue;
        pump_slot(m);
        double elapsed = (double)(now - m->start_us) / 1e6;
        VidFrame show = {0};
        while (m->vq_count > 0 && m->vq[m->vq_head].pts <= elapsed) {
            free(show.rgb565);
            show = m->vq[m->vq_head];
            m->vq_head = (m->vq_head + 1) % VQ_CAP;
            m->vq_count--;
        }
        if (show.rgb565) {
            video_present_host_rgb565(show.rgb565, show.w, show.h);
            free(show.rgb565);
        }
        uint32_t aavail = 0;
        if (m->aring) {
            audio_lock();
            aavail = aring_avail_locked(m);
            audio_unlock();
        }
        if (m->eof && m->vq_count == 0 && aavail == 0) {
            uint32_t cb = m->notify_hwnd;
            m->notify_hwnd = 0;
            audio_lock();
            m->playing = false;
            audio_unlock();
            DEBUG("mci media: %s finished", m->alias);
            if (cb)
                window_post_hwnd(cb, 0x03b9, 1, 1); /* MM_MCINOTIFY, MCI_NOTIFY_SUCCESSFUL */
        }
    }
}

void mci_media_mix(float *out, int frames)
{
    float gain = mci_gain * dsound_master_gain();
    for (int i = 0; i < MAX_SLOTS; i++) {
        MediaSlot *m = &slots[i];
        if (!m->used || !m->playing || !m->aring)
            continue;
        uint32_t avail = aring_avail_locked(m);
        uint32_t take = (uint32_t)frames < avail ? (uint32_t)frames : avail;
        for (uint32_t f = 0; f < take; f++) {
            uint32_t idx = (m->aring_r++ % ARING_FRAMES) * 2;
            out[2 * f] += m->aring[idx] * gain;
            out[2 * f + 1] += m->aring[idx + 1] * gain;
        }
    }
}

#else
bool mci_media_open(const char *alias, const char *guest_path, bool is_video)
{
    (void)alias; (void)guest_path; (void)is_video;
    return false;
}
bool mci_media_play(const char *alias, uint32_t notify_hwnd)
{
    (void)alias; (void)notify_hwnd;
    return false;
}
void mci_media_stop(const char *alias) { (void)alias; }
void mci_media_close(const char *alias) { (void)alias; }
bool mci_media_is_playing(const char *alias) { (void)alias; return false; }
void mci_media_tick(void) {}
void mci_media_mix(float *out, int frames) { (void)out; (void)frames; }
void mci_media_set_volume(int percent) { (void)percent; }
int mci_media_get_volume(void) { return 100; }
#endif
