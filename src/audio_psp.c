// PSP audio (see platform.h): BGM and BGS are MP3s decoded by the Media
// Engine (sceMp3, one handle and one output thread each); sound effects and
// the ME are mixed in software (audio_mix.c) on a third thread.
#include "audio_mix.h"
#include "platform.h"

#include <pspaudio.h>
#include <pspkernel.h>
#include <pspmp3.h>
#include <psputility.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define MP3_FRAME 1152
// Output blocks: 4 MP3 frames (~104 ms) for the BGM/BGS channels, ~46 ms for
// the effects mixer. A block is all the audio hardware holds ahead, so the
// threads must never take longer than that between two blocks; memory stick
// reads (while the game loads images) could, and the gaps crackled.
#define OUT_BLOCK (4 * MP3_FRAME)
#define MIX_BLOCK 2048
// Output volume of each hardware channel (0x8000 = full). The PSP adds the
// BGM, BGS and effects channels together; at full volume loud, bass-heavy
// music plus ambience went past the limit and crackled. ~-3 dB each.
#define OUT_VOL 0x5A00

typedef struct {
    // set by the game thread (under the stream's lock)
    volatile int cmd;            // CMD_*
    char path[512];
    long start, loop_start, loop_end;
    volatile int vol;            // 0-256
    volatile int paused;
    volatile int fade_total, fade_left; // fade out then stop (frames)
    volatile int in_total, in_left;     // fade in after pause (frames)
    // owned by the stream thread
    int handle;                  // sceMp3 handle, -1 = none
    SceUID fd;
    long pos;                    // samples decoded so far (decoder output position)
    int skip;                    // samples to drop after a seek inside a frame
    int errors;                  // decode errors in a row
    int fed_eof;                 // the whole file has been given to the decoder
    long size;                   // file size
    volatile int active;
    SceUID sema;                 // wakes the thread for commands
    int channel;                 // sceAudio channel
    unsigned char mp3buf[16 * 1024] __attribute__((aligned(64)));
    short pcmbuf[MP3_FRAME * 2 * 2] __attribute__((aligned(64)));
    short outbuf[OUT_BLOCK * 2] __attribute__((aligned(64)));
    int outn;                    // samples waiting in outbuf
} Stream;

enum { CMD_NONE, CMD_PLAY, CMD_STOP };

static Stream streams[2];
// diagnostics, reported with the memory line: opens, loop/seek jumps, empty decodes, underruns
volatile unsigned audio_stat_open[2], audio_stat_seek[2], audio_stat_empty[2], audio_stat_late[2];
static SceUID mix_lock_sema;
static int audio_ok;

void plat_audio_lock(void) { if (audio_ok) sceKernelWaitSema(mix_lock_sema, 1, NULL); }
void plat_audio_unlock(void) { if (audio_ok) sceKernelSignalSema(mix_lock_sema, 1); }

static void stream_close(Stream *s) {
    if (s->handle >= 0) {
        sceMp3ReleaseMp3Handle(s->handle);
        s->handle = -1;
    }
    if (s->fd >= 0) {
        sceIoClose(s->fd);
        s->fd = -1;
    }
    s->active = 0;
    s->outn = 0;
}

// Feeds the decoder from the file while it wants data. 0 on read error.
static int stream_feed(Stream *s) {
    while (sceMp3CheckStreamDataNeeded(s->handle) > 0) {
        SceUChar8 *dst;
        SceInt32 towrite, srcpos;
        if (sceMp3GetInfoToAddStreamData(s->handle, &dst, &towrite, &srcpos) < 0) return 0;
        sceIoLseek32(s->fd, srcpos, PSP_SEEK_SET);
        int n = sceIoRead(s->fd, dst, towrite);
        if (n < 0) return 0;
        sceMp3NotifyAddStreamData(s->handle, n);
        if (n == 0 || srcpos + n >= s->size) s->fed_eof = 1;
        if (n == 0) break;
    }
    return 1;
}

// Moves the decoder to sample `pos` (whole frames, then drops the rest).
static void stream_seek(Stream *s, long pos) {
    if (pos < 0) pos = 0;
    audio_stat_seek[s - streams]++;
    int frame = (int)(pos / MP3_FRAME);
    sceMp3ResetPlayPositionByFrame(s->handle, frame);
    s->fed_eof = 0;
    stream_feed(s);
    s->pos = (long)frame * MP3_FRAME;
    s->skip = (int)(pos - s->pos);
}

static int stream_open(Stream *s) {
    stream_close(s);
    audio_stat_open[s - streams]++;
    s->fd = sceIoOpen(s->path, PSP_O_RDONLY, 0777);
    if (s->fd < 0) return 0;
    SceMp3InitArg arg;
    memset(&arg, 0, sizeof arg);
    arg.mp3StreamStart = 0;
    s->size = sceIoLseek32(s->fd, 0, PSP_SEEK_END);
    s->fed_eof = 0;
    arg.mp3StreamEnd = s->size;
    arg.mp3Buf = s->mp3buf;
    arg.mp3BufSize = sizeof s->mp3buf;
    arg.pcmBuf = (SceUChar8 *)s->pcmbuf;
    arg.pcmBufSize = sizeof s->pcmbuf;
    s->handle = sceMp3ReserveMp3Handle(&arg);
    if (s->handle < 0) {
        printf("[audio] no mp3 handle (%08x)\n", s->handle);
        stream_close(s);
        return 0;
    }
    if (!stream_feed(s) || sceMp3Init(s->handle) < 0) {
        printf("[audio] can't decode %s\n", s->path);
        stream_close(s);
        return 0;
    }
    sceMp3SetLoopNum(s->handle, 0);
    s->pos = 0;
    s->skip = 0;
    s->errors = 0;
    if (s->start > 0) stream_seek(s, s->start);
    s->active = 1;
    return 1;
}

static int stream_thread(SceSize args, void *argp) {
    Stream *s = *(Stream **)argp;
    for (;;) {
        int cmd = s->cmd;
        if (cmd != CMD_NONE) {
            s->cmd = CMD_NONE;
            if (cmd == CMD_STOP) stream_close(s);
            else if (cmd == CMD_PLAY) stream_open(s);
            continue;
        }
        if (!s->active || s->paused) {
            sceKernelWaitSema(s->sema, 1, NULL); // until a command
            continue;
        }
        stream_feed(s);
        short *pcm;
        int bytes = sceMp3Decode(s->handle, &pcm);
        // Nothing decoded: the end of the track only once the whole file has
        // been fed to the decoder; before that the decoder is just waiting
        // for data (or had a hiccup), so feed it and try again. (Treating
        // that as the end restarted the track every ~1 s of buffered audio.)
        if (bytes <= 0) {
            audio_stat_empty[s - streams]++;
            if (!s->fed_eof) {
                if (++s->errors > 200) {
                    printf("[audio] decoder stuck (%08x) in %s at %ld\n", bytes, s->path, s->pos);
                    stream_close(s);
                }
                continue;
            }
            bytes = 0;
        } else {
            s->errors = 0;
        }
        int n = bytes / 4;
        int at_end = n == 0;
        // the part of this frame before the loop end, after any seek skip
        int from = s->skip < n ? s->skip : n;
        s->skip -= from;
        int upto = n;
        if (s->loop_end >= 0 && s->pos + upto > s->loop_end) {
            upto = s->loop_end > s->pos ? (int)(s->loop_end - s->pos) : 0;
            at_end = 1;
        }
        // volume (with fades) into full blocks for the output channel; a
        // partial frame (at the loop point, or after a seek) is continued by
        // the next one instead of padded with silence, which clicked
        for (int i = from; i < upto; i++) {
            int v = s->vol;
            if (s->fade_total) {
                v = v * s->fade_left / s->fade_total;
                if (s->fade_left > 0) s->fade_left--;
            }
            if (s->in_total) {
                v = v * (s->in_total - s->in_left) / s->in_total;
                if (--s->in_left <= 0) s->in_total = 0;
            }
            s->outbuf[2 * s->outn] = (short)((pcm[2 * i] * v) >> 8);
            s->outbuf[2 * s->outn + 1] = (short)((pcm[2 * i + 1] * v) >> 8);
            if (++s->outn == OUT_BLOCK) {
                static unsigned last[2];
                unsigned now = sceKernelGetSystemTimeLow(), k = (unsigned)(s - streams);
                if (last[k] && now - last[k] > 125000) audio_stat_late[k]++; // (a block is 104 ms)
                sceAudioOutputBlocking(s->channel, OUT_VOL, s->outbuf);
                last[k] = sceKernelGetSystemTimeLow();
                s->outn = 0;
            }
        }
        s->pos += n;
        if (s->fade_total && s->fade_left <= 0) {
            stream_close(s);
            s->fade_total = 0;
            continue;
        }
        if (at_end) stream_seek(s, s->loop_start >= 0 ? s->loop_start : 0); // BGM/BGS loop
    }
    return 0;
}

static int mixer_thread(SceSize args, void *argp) {
    static short buf[MIX_BLOCK * 2] __attribute__((aligned(64)));
    int ch = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, MIX_BLOCK, PSP_AUDIO_FORMAT_STEREO);
    for (;;) {
        memset(buf, 0, sizeof buf);
        mix_render(buf, MIX_BLOCK);
        sceAudioOutputBlocking(ch, OUT_VOL, buf);
    }
    return 0;
}

int plat_audio_init(void) {
    mix_init();
    if (sceUtilityLoadModule(PSP_MODULE_AV_AVCODEC) < 0 || sceUtilityLoadModule(PSP_MODULE_AV_MP3) < 0) {
        printf("[audio] can't load the mp3 modules\n");
        return 0;
    }
    if (sceMp3InitResource() < 0) {
        printf("[audio] sceMp3InitResource failed\n");
        return 0;
    }
    mix_lock_sema = sceKernelCreateSema("mixlock", 0, 1, 1, NULL);
    for (int i = 0; i < 2; i++) {
        Stream *s = &streams[i];
        s->handle = -1;
        s->fd = -1;
        s->loop_end = -1;
        s->sema = sceKernelCreateSema("stream", 0, 0, 1, NULL);
        s->channel = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, OUT_BLOCK, PSP_AUDIO_FORMAT_STEREO);
        SceUID th = sceKernelCreateThread(i ? "bgs" : "bgm", stream_thread, 0x12, 0x4000, PSP_THREAD_ATTR_USER, NULL);
        Stream *arg = s;
        if (th >= 0) sceKernelStartThread(th, sizeof arg, &arg);
    }
    SceUID mt = sceKernelCreateThread("mixer", mixer_thread, 0x12, 0x4000, PSP_THREAD_ATTR_USER, NULL);
    if (mt >= 0) sceKernelStartThread(mt, 0, NULL);
    audio_ok = 1;
    printf("[audio] ready\n");
    return 1;
}

static void wake(Stream *s) { sceKernelSignalSema(s->sema, 1); }

void plat_stream_play(int ch, const char *path, int volume, long start, long loop_start, long loop_end) {
    if (!audio_ok) return;
    Stream *s = &streams[ch];
    // Absolute: threads other than the main one have no current directory
    // for sceIoOpen (newlib's fopen adds it itself).
    if (strchr(path, ':')) snprintf(s->path, sizeof s->path, "%s", path);
    else {
        char cwd[200];
        if (!getcwd(cwd, sizeof cwd)) cwd[0] = '\0';
        snprintf(s->path, sizeof s->path, "%s/%s", cwd, path);
    }
    s->start = start;
    s->loop_start = loop_start;
    s->loop_end = loop_end;
    s->vol = volume * 256 / 100;
    s->fade_total = s->fade_left = 0;
    s->cmd = CMD_PLAY;
    wake(s);
}

void plat_stream_stop(int ch) {
    if (!audio_ok) return;
    streams[ch].cmd = CMD_STOP;
    wake(&streams[ch]);
}

void plat_stream_fade(int ch, int ms) {
    if (!audio_ok) return;
    Stream *s = &streams[ch];
    int frames = ms * (MIX_RATE / 1000);
    if (frames <= 0) { plat_stream_stop(ch); return; }
    s->fade_left = frames;
    s->fade_total = frames;
}

void plat_stream_volume(int ch, int volume) { streams[ch].vol = volume * 256 / 100; }

void plat_stream_pause(int ch, int paused, int fade_in_ms) {
    if (!audio_ok) return;
    Stream *s = &streams[ch];
    if (!paused && s->paused) {
        s->in_left = fade_in_ms * (MIX_RATE / 1000);
        s->in_total = s->in_left;
    }
    s->paused = paused;
    wake(s);
}

long plat_stream_pos(int ch) { return streams[ch].active ? streams[ch].pos : 0; }
int plat_stream_playing(int ch) { return streams[ch].active || streams[ch].cmd == CMD_PLAY; }
