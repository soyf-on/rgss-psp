// Software mixer: sound effects and the ME stream (see audio_mix.h).
#include "audio_mix.h"
#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_VOICES 12

typedef struct {
    MixSound *s;
    uint64_t pos;  // position in source frames, 16.16 fixed point (64-bit: sounds over
                   // 65535 frames -- 3 s at 22 kHz -- wrapped around and never ended)
    uint32_t step; // source frames per output frame, 16.16
    int vol;       // 0-256
} Voice;

static Voice voices[MAX_VOICES];

// The ME: a WAV file read a block at a time.
static struct {
    FILE *f;
    long data_start, frames, read; // in source frames
    int channels, rate;
    uint32_t pos, step;            // 16.16 within buf
    int16_t buf[2 * 4096 + 2];     // source frames (+1 for interpolation)
    int buf_frames;                // frames in buf
    long buf_first;                // index of buf[0] in the file
    int vol;                       // 0-256
    int fade_total, fade_left;     // output frames
} me;

void mix_init(void) {
    memset(voices, 0, sizeof voices);
    memset(&me, 0, sizeof me);
}

static int clamp16(int v) { return v < -32768 ? -32768 : v > 32767 ? 32767 : v; }

static uint32_t step_for(int rate, int pitch) {
    if (pitch < 50) pitch = 50;
    if (pitch > 150) pitch = 150;
    return (uint32_t)(((uint64_t)rate * pitch << 16) / (100u * MIX_RATE));
}

volatile unsigned mix_stat_se; // sound effects started (diagnostics)

void mix_se_play(MixSound *s, int volume, int pitch) {
    if (!s || s->frames <= 0) return;
    mix_stat_se++;
    plat_audio_lock();
    // A free voice, or else the one that has played longest.
    int best = 0;
    for (int i = 0; i < MAX_VOICES; i++) {
        if (!voices[i].s) { best = i; break; }
        if (voices[i].pos > voices[best].pos) best = i;
    }
    if (voices[best].s) voices[best].s->refs--;
    s->refs++;
    voices[best] = (Voice){ s, 0, step_for(s->rate, pitch), volume * 256 / 100 };
    plat_audio_unlock();
}

void mix_se_stop(void) {
    plat_audio_lock();
    for (int i = 0; i < MAX_VOICES; i++)
        if (voices[i].s) { voices[i].s->refs--; voices[i].s = NULL; }
    plat_audio_unlock();
}

// --- WAV files ---------------------------------------------------------------

// Finds the fmt and data chunks; returns 0 if it isn't a 16-bit PCM WAV.
static int wav_header(FILE *f, int *channels, int *rate, long *data_start, long *frames) {
    unsigned char h[12];
    if (fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) return 0;
    int have_fmt = 0, bits = 0;
    for (;;) {
        unsigned char c[8];
        if (fread(c, 1, 8, f) != 8) return 0;
        long size = c[4] | c[5] << 8 | c[6] << 16 | (long)c[7] << 24;
        if (!memcmp(c, "fmt ", 4)) {
            unsigned char fmt[16];
            if (size < 16 || fread(fmt, 1, 16, f) != 16) return 0;
            *channels = fmt[2] | fmt[3] << 8;
            *rate = fmt[4] | fmt[5] << 8 | fmt[6] << 16 | fmt[7] << 24;
            bits = fmt[14] | fmt[15] << 8;
            have_fmt = (fmt[0] | fmt[1] << 8) == 1; // PCM
            fseek(f, size - 16 + (size & 1), SEEK_CUR);
        } else if (!memcmp(c, "data", 4)) {
            if (!have_fmt || bits != 16 || *channels < 1 || *channels > 2 || *rate <= 0) return 0;
            *data_start = ftell(f);
            *frames = size / (2 * *channels);
            return 1;
        } else {
            fseek(f, size + (size & 1), SEEK_CUR);
        }
    }
}

MixSound *mix_load_wav(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    int ch, rate;
    long start, frames;
    MixSound *s = NULL;
    if (wav_header(f, &ch, &rate, &start, &frames) && frames > 0) {
        s = calloc(1, sizeof *s);
        if (s) s->pcm = malloc((size_t)frames * ch * 2);
        if (s && s->pcm) {
            s->frames = (int)fread(s->pcm, (size_t)ch * 2, (size_t)frames, f);
            s->channels = ch;
            s->rate = rate;
        } else if (s) {
            free(s);
            s = NULL;
        }
    }
    fclose(f);
    return s;
}

void mix_free_sound(MixSound *s) {
    if (!s) return;
    free(s->pcm);
    free(s);
}

// --- ME ----------------------------------------------------------------------

int mix_me_play(const char *path, int volume, int pitch) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    int ch, rate;
    long start, frames;
    if (!wav_header(f, &ch, &rate, &start, &frames)) {
        fclose(f);
        return 0;
    }
    plat_audio_lock();
    FILE *old = me.f;
    me.f = f;
    me.channels = ch;
    me.rate = rate;
    me.data_start = start;
    me.frames = frames;
    me.read = 0;
    me.buf_frames = 0;
    me.buf_first = 0;
    me.pos = 0;
    me.step = step_for(rate, pitch);
    me.vol = volume * 256 / 100;
    me.fade_total = me.fade_left = 0;
    plat_audio_unlock();
    if (old) fclose(old);
    return 1;
}

void mix_me_stop(void) {
    plat_audio_lock();
    FILE *old = me.f;
    me.f = NULL;
    plat_audio_unlock();
    if (old) fclose(old);
}

void mix_me_fade(int ms) {
    plat_audio_lock();
    if (me.f) {
        me.fade_total = me.fade_left = ms * (MIX_RATE / 1000);
        if (me.fade_total <= 0) me.fade_total = me.fade_left = 1;
    }
    plat_audio_unlock();
}

int mix_me_playing(void) { return me.f != NULL; }

// Refills me.buf starting at source frame `first`; returns frames available.
static int me_fill(long first) {
    long n = me.frames - first;
    if (n <= 0) return 0;
    if (n > 4096 + 1) n = 4096 + 1;
    fseek(me.f, me.data_start + first * 2 * me.channels, SEEK_SET);
    int got = (int)fread(me.buf, (size_t)2 * me.channels, (size_t)n, me.f);
    me.buf_first = first;
    me.buf_frames = got > 0 ? got : 0;
    return me.buf_frames;
}

// --- Rendering -----------------------------------------------------------------

// Sample `frame` (16.16 position) of a buffer, interpolated, as left/right.
static inline void sample_at(const int16_t *pcm, int channels, int frames, uint64_t pos, int *l, int *r) {
    int i = (int)(pos >> 16);
    int frac = (int)((pos >> 4) & 0xFFF);
    int j = i + 1 < frames ? i + 1 : i;
    if (channels == 1) {
        int a = pcm[i], b = pcm[j];
        *l = *r = a + (((b - a) * frac) >> 12);
    } else {
        int a = pcm[2 * i], b = pcm[2 * j];
        *l = a + (((b - a) * frac) >> 12);
        a = pcm[2 * i + 1]; b = pcm[2 * j + 1];
        *r = a + (((b - a) * frac) >> 12);
    }
}

void mix_render(int16_t *out, int frames) {
    plat_audio_lock();
    for (int v = 0; v < MAX_VOICES; v++) {
        Voice *vc = &voices[v];
        if (!vc->s) continue;
        MixSound *s = vc->s;
        for (int i = 0; i < frames; i++) {
            if ((int)(vc->pos >> 16) >= s->frames) {
                s->refs--;
                vc->s = NULL;
                break;
            }
            int l, r;
            sample_at(s->pcm, s->channels, s->frames, vc->pos, &l, &r);
            out[2 * i] = (int16_t)clamp16(out[2 * i] + ((l * vc->vol) >> 8));
            out[2 * i + 1] = (int16_t)clamp16(out[2 * i + 1] + ((r * vc->vol) >> 8));
            vc->pos += vc->step;
        }
    }
    if (me.f) {
        for (int i = 0; i < frames; i++) {
            long abs_frame = me.buf_first + (long)(me.pos >> 16);
            if (abs_frame >= me.frames) {
                fclose(me.f);
                me.f = NULL;
                break;
            }
            if ((int)(me.pos >> 16) + 1 >= me.buf_frames && abs_frame + 1 < me.frames) { // need the next block
                uint32_t frac = me.pos & 0xFFFF;
                if (!me_fill(abs_frame)) {
                    fclose(me.f);
                    me.f = NULL;
                    break;
                }
                me.pos = frac;
            }
            int l, r;
            sample_at(me.buf, me.channels, me.buf_frames, me.pos, &l, &r);
            int vol = me.vol;
            if (me.fade_total) {
                vol = vol * me.fade_left / me.fade_total;
                if (--me.fade_left <= 0) {
                    fclose(me.f);
                    me.f = NULL;
                    break;
                }
            }
            out[2 * i] = (int16_t)clamp16(out[2 * i] + ((l * vol) >> 8));
            out[2 * i + 1] = (int16_t)clamp16(out[2 * i + 1] + ((r * vol) >> 8));
            me.pos += me.step;
        }
    }
    plat_audio_unlock();
}
