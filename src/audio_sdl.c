// Desktop audio (see platform.h): SDL2 output, MP3 streams decoded with
// libmpg123 (gapless trimming off, so sample positions match the PSP's
// decoder), plus the shared mixer (audio_mix.c).
#include "audio_mix.h"
#include "platform.h"

#include <SDL.h>
#include <mpg123.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    mpg123_handle *mh;
    long pos, loop_start, loop_end;
    int vol;                      // 0-256, what the game asked for
    int fade_total, fade_left;    // fading out (then stop), in frames
    int in_total, in_left;        // fading in after a pause
    int paused;
} Stream;

static Stream streams[2];
static SDL_AudioDeviceID dev;

void plat_audio_lock(void) { if (dev) SDL_LockAudioDevice(dev); }
void plat_audio_unlock(void) { if (dev) SDL_UnlockAudioDevice(dev); }

static void close_stream(Stream *s) {
    if (s->mh) {
        mpg123_close(s->mh);
        mpg123_delete(s->mh);
    }
    memset(s, 0, sizeof *s);
}

// Decodes and adds `frames` frames of stream s to out.
static void render_stream(Stream *s, int16_t *out, int frames) {
    static int16_t tmp[2 * 4096];
    int done_frames = 0;
    while (done_frames < frames && s->mh) {
        int want = frames - done_frames;
        if (want > 4096) want = 4096;
        if (s->loop_end >= 0 && s->pos + want > s->loop_end) want = (int)(s->loop_end - s->pos);
        size_t got = 0;
        int rc = want > 0 ? mpg123_read(s->mh, (unsigned char *)tmp, (size_t)want * 4, &got) : MPG123_DONE;
        int n = (int)(got / 4);
        for (int i = 0; i < n; i++) {
            int v = s->vol;
            if (s->fade_total) {
                v = v * s->fade_left / s->fade_total;
                if (s->fade_left > 0) s->fade_left--;
            }
            if (s->in_total) {
                v = v * (s->in_total - s->in_left) / s->in_total;
                if (--s->in_left <= 0) s->in_total = 0;
            }
            int k = 2 * (done_frames + i);
            int l = out[k] + ((tmp[2 * i] * v) >> 8), r = out[k + 1] + ((tmp[2 * i + 1] * v) >> 8);
            out[k] = (int16_t)(l < -32768 ? -32768 : l > 32767 ? 32767 : l);
            out[k + 1] = (int16_t)(r < -32768 ? -32768 : r > 32767 ? 32767 : r);
        }
        done_frames += n;
        s->pos += n;
        if (s->fade_total && s->fade_left <= 0) {
            close_stream(s);
            return;
        }
        if (n == 0 && rc == MPG123_NEW_FORMAT) continue; // (format notice, no samples yet)
        int at_end = (s->loop_end >= 0 && s->pos >= s->loop_end) || rc == MPG123_DONE || (n == 0 && rc != MPG123_OK);
        if (at_end) { // loop
            long to = s->loop_start >= 0 ? s->loop_start : 0;
            if (mpg123_seek(s->mh, to, SEEK_SET) < 0) {
                close_stream(s);
                return;
            }
            s->pos = to;
        }
    }
}

static void callback(void *userdata, Uint8 *buf, int len) {
    (void)userdata;
    memset(buf, 0, (size_t)len);
    int frames = len / 4;
    for (int i = 0; i < 2; i++)
        if (streams[i].mh && !streams[i].paused) render_stream(&streams[i], (int16_t *)buf, frames);
    mix_render((int16_t *)buf, frames);
}

int plat_audio_init(void) {
    mix_init();
    if (getenv("RGSS_SHOT")) return 0; // screenshot test runs: silent and deterministic
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) return 0;
    if (mpg123_init() != MPG123_OK) return 0;
    SDL_AudioSpec want = { 0 }, have;
    want.freq = MIX_RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    want.callback = callback;
    dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (!dev) {
        fprintf(stderr, "audio: %s\n", SDL_GetError());
        return 0;
    }
    SDL_PauseAudioDevice(dev, 0);
    return 1;
}

void plat_stream_play(int ch, const char *path, int volume, long start, long loop_start, long loop_end) {
    if (!dev) return;
    mpg123_handle *mh = mpg123_new(NULL, NULL);
    if (!mh) return;
    mpg123_param(mh, MPG123_REMOVE_FLAGS, MPG123_GAPLESS, 0);
    mpg123_format_none(mh);
    mpg123_format(mh, MIX_RATE, MPG123_STEREO, MPG123_ENC_SIGNED_16);
    if (mpg123_open(mh, path) != MPG123_OK) {
        mpg123_delete(mh);
        return;
    }
    if (start > 0) mpg123_seek(mh, start, SEEK_SET);
    plat_audio_lock();
    Stream *s = &streams[ch];
    int was_paused = s->paused;
    close_stream(s);
    s->mh = mh;
    s->pos = start > 0 ? start : 0;
    s->loop_start = loop_start;
    s->loop_end = loop_end;
    s->vol = volume * 256 / 100;
    s->paused = was_paused && ch == PLAT_STREAM_BGM; // still waiting for an ME to end
    plat_audio_unlock();
}

void plat_stream_stop(int ch) {
    plat_audio_lock();
    close_stream(&streams[ch]);
    plat_audio_unlock();
}

void plat_stream_fade(int ch, int ms) {
    plat_audio_lock();
    Stream *s = &streams[ch];
    if (s->mh) {
        s->fade_total = s->fade_left = ms * (MIX_RATE / 1000);
        if (s->fade_total <= 0) close_stream(s);
    }
    plat_audio_unlock();
}

void plat_stream_volume(int ch, int volume) {
    plat_audio_lock();
    streams[ch].vol = volume * 256 / 100;
    plat_audio_unlock();
}

void plat_stream_pause(int ch, int paused, int fade_in_ms) {
    plat_audio_lock();
    Stream *s = &streams[ch];
    if (!paused && s->paused) s->in_total = s->in_left = fade_in_ms * (MIX_RATE / 1000);
    s->paused = paused;
    plat_audio_unlock();
}

long plat_stream_pos(int ch) { return streams[ch].mh ? streams[ch].pos : 0; }
int plat_stream_playing(int ch) { return streams[ch].mh != NULL; }
