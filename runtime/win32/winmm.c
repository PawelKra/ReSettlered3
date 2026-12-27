/* WINMM: multimedia timer, MCI AVI handling, and OGG CD-audio music
 * (MUSIC/Track02.ogg..Track14.ogg, used by S3.EXE via _INMM.dll / WINMM.dll). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef HAVE_VORBISFILE
#include <vorbis/vorbisfile.h>
#endif

#include "host.h"
#include "patchlist.h"
#include "rt.h"

static uint64_t start_us;

static void w_timeGetTime(void)
{
    if (!start_us)
        start_us = host_time_us();
    RET_STD(0, (uint32_t)((host_time_us() - start_us) / 1000));
}

/* the host timer already has millisecond resolution */
static void w_timePeriod(void) { RET_STD(1, 0); }
static void w_mixerGetNumDevs(void) { RET_STD(0, 0); }

#define MMSYSERR_NODRIVER 6
static void w_waveInOpen(void)
{
    if (ARG(0))
        WD(ARG(0), 0);
    RET_STD(6, MMSYSERR_NODRIVER);
}

static uint32_t next_timer_id = 1;

static void w_timeSetEvent(void)
{
    DEBUG("timeSetEvent(delay=%u, res=%u, proc=0x%08x, user=0x%08x, flags=0x%x)",
          ARG(0), ARG(1), ARG(2), ARG(3), ARG(4));
    RET_STD(5, next_timer_id++);
}

static void w_timeKillEvent(void)
{
    DEBUG("timeKillEvent(%u)", ARG(0));
    RET_STD(1, 0);
}

/* ---- CD Audio OGG streaming (MUSIC/Track02.ogg..Track14.ogg) ---- */

static int cd_vol_pct = -1;
static float cd_music_gain = 0.45f;

static void cd_init_volume(void)
{
    if (cd_vol_pct >= 0)
        return;
    int v = settings_get(SET_MUSIC_VOLUME, 45);
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    cd_vol_pct = v;
    cd_music_gain = (float)v / 100.0f;
}

void winmm_set_music_volume(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    audio_lock();
    cd_vol_pct = percent;
    cd_music_gain = (float)percent / 100.0f;
    audio_unlock();
}

int winmm_get_music_volume(void)
{
    cd_init_volume();
    return cd_vol_pct;
}

enum { CD_STOPPED = 0, CD_PLAYING = 1, CD_PAUSED = 2 };

static int cd_state = CD_STOPPED;
static uint32_t cd_notify_hwnd;
static bool cd_finished;
static uint32_t cd_cur_track = 2;

#ifdef HAVE_VORBISFILE
static OggVorbis_File *cd_ov;
static int cd_rate = 44100, cd_ch = 2;
static int16_t cd_pcm[4096 * 2];
static int cd_pcm_frames;
static double cd_pcm_pos;
static float cd_last_l, cd_last_r;

static void cd_close_locked(OggVorbis_File **old_out)
{
    *old_out = cd_ov;
    cd_ov = NULL;
    cd_pcm_frames = 0;
    cd_pcm_pos = 0.0;
    cd_last_l = cd_last_r = 0.0f;
}

static void cd_stop_track(bool notify_abort)
{
    OggVorbis_File *old = NULL;
    uint32_t cb = 0;
    audio_lock();
    cd_close_locked(&old);
    if (cd_state == CD_PLAYING && notify_abort)
        cb = cd_notify_hwnd;
    cd_state = CD_STOPPED;
    cd_notify_hwnd = 0;
    cd_finished = false;
    audio_unlock();
    if (old) {
        ov_clear(old);
        free(old);
    }
    if (cb)
        window_post_hwnd(cb, 0x03b9, 4, 1); /* MCI_NOTIFY_ABORTED */
}

static bool cd_start_track(uint32_t track, uint32_t notify_hwnd)
{
    if (track < 2)
        track = 2;
    char guest[64], host[VFS_HOST_MAX];
    snprintf(guest, sizeof guest, "MUSIC\\Track%02u.ogg", track);
    if (!vfs_lookup(guest, host, sizeof host)) {
        DEBUG("cd audio: %s not found", guest);
        return false;
    }
    OggVorbis_File *vf = calloc(1, sizeof *vf);
    if (!vf || ov_fopen(host, vf) != 0) {
        free(vf);
        DEBUG("cd audio: failed to open %s", host);
        return false;
    }
    vorbis_info *vi = ov_info(vf, -1);
    if (!vi || vi->rate <= 0 || (vi->channels != 1 && vi->channels != 2)) {
        ov_clear(vf);
        free(vf);
        return false;
    }
    dsound_ensure_audio();
    cd_init_volume();
    OggVorbis_File *old = NULL;
    audio_lock();
    cd_close_locked(&old);
    cd_ov = vf;
    cd_rate = (int)vi->rate;
    cd_ch = vi->channels;
    cd_cur_track = track;
    cd_notify_hwnd = notify_hwnd;
    cd_finished = false;
    cd_state = CD_PLAYING;
    audio_unlock();
    if (old) {
        ov_clear(old);
        free(old);
    }
    DEBUG("cd audio: playing %s (%d Hz, %d ch)", guest, cd_rate, cd_ch);
    return true;
}

static bool cd_refill(void)
{
    if (!cd_ov)
        return false;
    /* Keep the last decoded sample for interpolation across buffer boundaries */
    if (cd_pcm_frames > 0) {
        int last = cd_pcm_frames - 1;
        cd_last_l = (float)cd_pcm[last * cd_ch] / 32768.0f;
        cd_last_r = (float)cd_pcm[last * cd_ch + (cd_ch > 1 ? 1 : 0)] / 32768.0f;
    }
    int section = 0;
    long got = 0;
    while (got == 0) {
        long r = ov_read(cd_ov, (char *)cd_pcm, (int)(sizeof cd_pcm), 0, 2, 1, &section);
        if (r == OV_HOLE)
            continue;
        if (r <= 0)
            return false;
        got = r;
    }
    cd_pcm_frames = (int)(got / (2 * cd_ch));
    return cd_pcm_frames > 0;
}

void winmm_mix_music(float *out, int frames)
{
    if (cd_state != CD_PLAYING || !cd_ov)
        return;
    double step = (double)cd_rate / (double)AUDIO_RATE;
    for (int f = 0; f < frames; f++) {
        while ((int)cd_pcm_pos >= cd_pcm_frames) {
            cd_pcm_pos -= (double)cd_pcm_frames;
            if (!cd_refill()) {
                cd_state = CD_STOPPED;
                cd_finished = true;
                return;
            }
        }
        int i0 = (int)cd_pcm_pos;
        float t = (float)(cd_pcm_pos - (double)i0);
        float l0, r0, l1, r1;
        if (i0 < 0) {
            l0 = cd_last_l;
            r0 = cd_last_r;
        } else {
            l0 = (float)cd_pcm[i0 * cd_ch] / 32768.0f;
            r0 = (float)cd_pcm[i0 * cd_ch + (cd_ch > 1 ? 1 : 0)] / 32768.0f;
        }
        int i1 = i0 + 1 < cd_pcm_frames ? i0 + 1 : i0;
        l1 = (float)cd_pcm[i1 * cd_ch] / 32768.0f;
        r1 = (float)cd_pcm[i1 * cd_ch + (cd_ch > 1 ? 1 : 0)] / 32768.0f;
        out[2 * f] += (l0 + (l1 - l0) * t) * cd_music_gain;
        out[2 * f + 1] += (r0 + (r1 - r0) * t) * cd_music_gain;
        cd_pcm_pos += step;
    }
}
#else
static void cd_stop_track(bool notify_abort) { (void)notify_abort; cd_state = CD_STOPPED; }
static bool cd_start_track(uint32_t track, uint32_t notify_hwnd)
{
    cd_cur_track = track;
    cd_notify_hwnd = notify_hwnd;
    return false;
}
void winmm_mix_music(float *out, int frames) { (void)out; (void)frames; }
#endif

void winmm_poll(void)
{
    uint32_t cb = 0;
    audio_lock();
    if (cd_finished) {
        cd_finished = false;
        cb = cd_notify_hwnd;
        cd_notify_hwnd = 0;
    }
    audio_unlock();
    if (cb)
        window_post_hwnd(cb, 0x03b9, 1, 1); /* MM_MCINOTIFY, MCI_NOTIFY_SUCCESSFUL */
}

/* mciSendCommandA(IDDevice, uMsg, fdwCommand, dwParam) */
static void w_mciSendCommandA(void)
{
    uint32_t dev = ARG(0), msg = ARG(1), flags = ARG(2), param = ARG(3);
    DEBUG("mciSendCommandA(dev=%u, msg=0x%x, flags=0x%x, param=0x%08x)", dev, msg, flags, param);
    switch (msg) {
    case 0x0803: /* MCI_OPEN */
        if (param)
            WD(param + 4, 1); /* wDeviceID = 1 */
        break;
    case 0x0804: /* MCI_CLOSE */
        cd_stop_track(false);
        break;
    case 0x0806: /* MCI_PLAY */
        if (param) {
            uint32_t cb = (flags & 1) ? RD(param) : 0; /* MCI_NOTIFY */
            uint32_t track = (flags & 4) ? (RD(param + 4) & 0xff) : cd_cur_track; /* MCI_FROM */
            if (!cd_start_track(track, cb) && cb)
                window_post_hwnd(cb, 0x03b9, 1, 1);
        }
        break;
    case 0x0808: /* MCI_STOP */
        cd_stop_track(false);
        break;
    case 0x0809: /* MCI_PAUSE */
        audio_lock();
        if (cd_state == CD_PLAYING)
            cd_state = CD_PAUSED;
        audio_unlock();
        break;
    case 0x0855: /* MCI_RESUME */
        audio_lock();
        if (cd_state == CD_PAUSED)
            cd_state = CD_PLAYING;
        audio_unlock();
        break;
    case 0x0814: /* MCI_STATUS */
        if (param) {
            uint32_t item = RD(param + 8);
            uint32_t track = RD(param + 12);
            uint32_t val = 0;
            if (item == 0x0001) { /* MCI_STATUS_LENGTH */
                val = 4u << 8; /* ~4 minutes in MSF */
            } else if (item == 0x0003) { /* MCI_STATUS_NUMBER_OF_TRACKS */
                val = 14;
            } else if (item == 0x0004) { /* MCI_STATUS_MODE */
                audio_lock();
                int st = cd_state;
                audio_unlock();
                val = st == CD_PLAYING ? 526 : st == CD_PAUSED ? 529 : 525;
            } else if (item == 0x0006 || item == 0x0007) { /* MEDIA_PRESENT / READY */
                val = 1;
            } else if (item == 0x0008) { /* MCI_STATUS_CURRENT_TRACK */
                val = cd_cur_track;
            } else if (item == 0x4001) { /* MCI_CDA_STATUS_TYPE_TRACK */
                val = track >= 2 ? 0x4001 : 0x4002; /* AUDIO vs OTHER */
            }
            WD(param + 4, val);
        }
        break;
    default:
        break;
    }
    RET_STD(4, 0);
}

static void parse_word(const char *s, char *out, size_t n)
{
    while (*s == ' ')
        s++;
    size_t i = 0;
    while (*s && *s != ' ' && i + 1 < n)
        out[i++] = *s++;
    out[i] = 0;
}

static void w_mciSendStringA(void)
{
    const char *cmd = ARG(0) ? gstr(ARG(0)) : "";
    uint32_t ret = ARG(1), retlen = ARG(2), cb = ARG(3);
    DEBUG("mciSendStringA(\"%s\", cb=0x%08x)", cmd, cb);
    if (ret && retlen)
        WB(ret, 0);

    if (!strncasecmp(cmd, "open ", 5)) {
        const char *p = cmd + 5;
        while (*p == ' ') p++;
        bool is_video = false;
        if (!strncasecmp(p, "AVIVideo!", 9)) {
            is_video = true;
            p += 9;
        }
        const char *al = strstr(p, " alias ");
        char path[512] = {0}, alias[64] = {0};
        if (al) {
            size_t plen = (size_t)(al - p);
            if (plen >= sizeof path) plen = sizeof path - 1;
            memcpy(path, p, plen);
            path[plen] = 0;
            parse_word(al + 7, alias, sizeof alias);
        } else {
            snprintf(path, sizeof path, "%s", p);
            snprintf(alias, sizeof alias, "default");
        }
        /* Strip surrounding quotes if present */
        char *q = path;
        if (q[0] == '"') {
            q++;
            size_t l = strlen(q);
            if (l && q[l - 1] == '"') q[l - 1] = 0;
        }
        if (!mci_media_open(alias, q, is_video)) {
            RET_STD(4, 275); /* MCIERR_FILE_NOT_FOUND */
            return;
        }
    } else if (!strncasecmp(cmd, "play ", 5)) {
        char alias[64];
        parse_word(cmd + 5, alias, sizeof alias);
        uint32_t notify = strstr(cmd, "notify") ? cb : 0;
        if (!mci_media_play(alias, notify) && notify)
            window_post_hwnd(notify, 0x03b9, 1, 1); /* MM_MCINOTIFY, MCI_NOTIFY_SUCCESSFUL */
    } else if (!strncasecmp(cmd, "stop ", 5)) {
        char alias[64];
        parse_word(cmd + 5, alias, sizeof alias);
        mci_media_stop(alias);
    } else if (!strncasecmp(cmd, "close ", 6)) {
        char alias[64];
        parse_word(cmd + 6, alias, sizeof alias);
        mci_media_close(alias);
    } else if (!strncasecmp(cmd, "status ", 7)) {
        char alias[64];
        parse_word(cmd + 7, alias, sizeof alias);
        if (ret && retlen) {
            if (strstr(cmd, "mode"))
                gstrcpy(ret, mci_media_is_playing(alias) ? "playing" : "stopped");
            else if (strstr(cmd, "window handle"))
                gstrcpy(ret, "0");
        }
    }
    RET_STD(4, 0);
}

static void w_mciGetErrorStringA(void)
{
    uint32_t buf = ARG(1), len = ARG(2);
    if (buf && len) {
        const char *s = "OK";
        if (len > 2) gstrcpy(buf, s);
    }
    RET_STD(3, 1);
}

const NativeExport winmm_exports[] = {
    {"winmm", "waveInOpen", w_waveInOpen},
    {"winmm", "mixerGetNumDevs", w_mixerGetNumDevs},
    {"winmm", "timeGetTime", w_timeGetTime},
    {"winmm", "timeBeginPeriod", w_timePeriod},
    {"winmm", "timeEndPeriod", w_timePeriod},
    {"winmm", "timeSetEvent", w_timeSetEvent},
    {"winmm", "timeKillEvent", w_timeKillEvent},
    {"winmm", "mciSendCommandA", w_mciSendCommandA},
    {"winmm", "mciSendStringA", w_mciSendStringA},
    {"winmm", "mciGetErrorStringA", w_mciGetErrorStringA},
    {NULL, NULL, NULL},
};
