// Software mixer shared by the PSP and desktop builds: sound effects (kept in
// memory) and the ME (a jingle, streamed from a WAV file), mixed into 44.1 kHz
// 16-bit stereo. BGM and BGS are MP3 streams handled by the platform layer
// (the PSP decodes them on its Media Engine).
//
// All functions may be called from the game thread; mix_render runs on the
// audio thread. They lock with plat_audio_lock.
#ifndef AUDIO_MIX_H
#define AUDIO_MIX_H

#include <stdint.h>

#define MIX_RATE 44100

// A sound effect's samples. refs counts voices playing it (the cache in
// audio.c only frees sounds with refs == 0).
typedef struct {
    int16_t *pcm;
    int frames, channels, rate;
    volatile int refs;
} MixSound;

void mix_init(void);
// Adds `frames` stereo frames of mixed sound to out (which holds other audio
// already, or silence).
void mix_render(int16_t *out, int frames);

void mix_se_play(MixSound *s, int volume, int pitch); // volume 0-100, pitch 50-150 (%)
void mix_se_stop(void);

int mix_me_play(const char *path, int volume, int pitch); // 0 if the file can't be opened
void mix_me_stop(void);
void mix_me_fade(int ms);
int mix_me_playing(void);

// Reads a 16-bit PCM WAV file into a MixSound (NULL on failure).
MixSound *mix_load_wav(const char *path);
void mix_free_sound(MixSound *s);

#endif
