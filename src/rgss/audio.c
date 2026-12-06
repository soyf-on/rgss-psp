// Audio: RGSS3's module, over the platform's MP3 streams (BGM, BGS) and the
// software mixer (ME, SE). The files are the converted ones from
// tools/convert_audio.py: Audio/BGM|BGS/<name>.mp3 (+ <name>.loop with the
// loop points), Audio/ME|SE/<name>.wav.
//
// As in RGSS3: playing the BGM/BGS that's already playing only changes its
// volume; an ME pauses the BGM, which fades back in when the ME ends.
// Not implemented: pitch for BGM/BGS (sound effects and MEs have it).
#include "rgss.h"
#include "../audio_mix.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int enabled;
static char cur_path[2][512]; // what each stream is playing ("" = nothing)
static int me_active;

// "Audio/BGM/Battle1" -> the converted file's real path, or NULL.
static const char *find_audio(const char *name, const char *ext, char *buf, size_t n) {
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s.%s", name, ext);
    const char *p = rgss_find_path(tmp, buf, n);
    if (p && p != buf) snprintf(buf, n, "%s", p);
    return p ? buf : NULL;
}

// Logs each missing file once.
static void missing(const char *name) {
    static char seen[64][96];
    static int nseen;
    for (int i = 0; i < nseen; i++)
        if (!strncmp(seen[i], name, sizeof seen[i] - 1)) return;
    if (nseen < 64) snprintf(seen[nseen++], sizeof seen[0], "%s", name);
    printf("[audio] not found: %s (convert the game's audio with tools/convert_audio.py)\n", name);
}

static void read_loop(const char *mp3_path, long *start, long *end) {
    char p[520];
    snprintf(p, sizeof p, "%.*s.loop", (int)(strlen(mp3_path) - 4), mp3_path);
    *start = -1;
    *end = -1;
    FILE *f = fopen(p, "r");
    if (!f) return;
    if (fscanf(f, "%ld %ld", start, end) != 2) *start = *end = -1;
    fclose(f);
}

static int clamp_vol(mrb_int v) { return v < 0 ? 0 : v > 100 ? 100 : (int)v; }

static mrb_value stream_play(mrb_state *mrb, int ch, const char *name, mrb_int vol, mrb_int pos) {
    if (!enabled) return mrb_nil_value();
    char path[512];
    if (!find_audio(name, "mp3", path, sizeof path)) {
        missing(name);
        return mrb_nil_value();
    }
    if (!strcmp(path, cur_path[ch]) && plat_stream_playing(ch)) { // already playing: volume only
        plat_stream_volume(ch, clamp_vol(vol));
        return mrb_nil_value();
    }
    long ls, le;
    read_loop(path, &ls, &le);
    if (getenv("RGSS_AUDIO_LOG")) printf("[audiolog] play ch%d %s vol %d pos %ld loop %ld-%ld\n", ch, path, (int)vol, (long)pos, ls, le);
    plat_stream_play(ch, path, clamp_vol(vol), pos > 0 ? (long)pos : 0, ls, le);
    snprintf(cur_path[ch], sizeof cur_path[ch], "%s", path);
    return mrb_nil_value();
}

static mrb_value audio_bgm_play(mrb_state *mrb, mrb_value self) {
    char *name;
    mrb_int vol = 100, pitch = 100, pos = 0;
    mrb_get_args(mrb, "z|iii", &name, &vol, &pitch, &pos);
    return stream_play(mrb, PLAT_STREAM_BGM, name, vol, pos);
}

static mrb_value audio_bgs_play(mrb_state *mrb, mrb_value self) {
    char *name;
    mrb_int vol = 80, pitch = 100, pos = 0;
    mrb_get_args(mrb, "z|iii", &name, &vol, &pitch, &pos);
    return stream_play(mrb, PLAT_STREAM_BGS, name, vol, pos);
}

static mrb_value stream_stop(int ch) {
    if (getenv("RGSS_AUDIO_LOG")) printf("[audiolog] stop ch%d\n", ch);
    plat_stream_stop(ch);
    cur_path[ch][0] = '\0';
    return mrb_nil_value();
}
static mrb_value audio_bgm_stop(mrb_state *mrb, mrb_value self) { return stream_stop(PLAT_STREAM_BGM); }
static mrb_value audio_bgs_stop(mrb_state *mrb, mrb_value self) { return stream_stop(PLAT_STREAM_BGS); }

static mrb_value stream_fade(mrb_state *mrb, int ch) {
    mrb_int ms;
    mrb_get_args(mrb, "i", &ms);
    plat_stream_fade(ch, (int)ms);
    cur_path[ch][0] = '\0'; // playing it again restarts it
    return mrb_nil_value();
}
static mrb_value audio_bgm_fade(mrb_state *mrb, mrb_value self) { return stream_fade(mrb, PLAT_STREAM_BGM); }
static mrb_value audio_bgs_fade(mrb_state *mrb, mrb_value self) { return stream_fade(mrb, PLAT_STREAM_BGS); }

static mrb_value audio_bgm_pos(mrb_state *mrb, mrb_value self) { return mrb_int_value(mrb, plat_stream_pos(PLAT_STREAM_BGM)); }
static mrb_value audio_bgs_pos(mrb_state *mrb, mrb_value self) { return mrb_int_value(mrb, plat_stream_pos(PLAT_STREAM_BGS)); }

static mrb_value audio_me_play(mrb_state *mrb, mrb_value self) {
    char *name;
    mrb_int vol = 100, pitch = 100;
    mrb_get_args(mrb, "z|ii", &name, &vol, &pitch);
    if (!enabled) return mrb_nil_value();
    char path[512];
    if (!find_audio(name, "wav", path, sizeof path)) {
        missing(name);
        return mrb_nil_value();
    }
    if (mix_me_play(path, clamp_vol(vol), (int)pitch)) {
        if (!me_active) plat_stream_pause(PLAT_STREAM_BGM, 1, 0);
        me_active = 1;
    }
    return mrb_nil_value();
}

static mrb_value audio_me_stop(mrb_state *mrb, mrb_value self) {
    mix_me_stop();
    return mrb_nil_value();
}

static mrb_value audio_me_fade(mrb_state *mrb, mrb_value self) {
    mrb_int ms;
    mrb_get_args(mrb, "i", &ms);
    mix_me_fade((int)ms);
    return mrb_nil_value();
}

// --- Sound effects: loaded once, kept while there's room -----------------------

#define SE_CACHE 48
#define SE_CACHE_BYTES (3 * 1024 * 1024)
static struct { char path[512]; MixSound *s; unsigned last_use; } se_cache[SE_CACHE];
static unsigned se_clock;

static long se_bytes(void) {
    long n = 0;
    for (int i = 0; i < SE_CACHE; i++)
        if (se_cache[i].s) n += (long)se_cache[i].s->frames * se_cache[i].s->channels * 2;
    return n;
}

// Frees the least recently used sound that isn't playing; 0 if none.
static int se_evict(void) {
    int best = -1;
    for (int i = 0; i < SE_CACHE; i++)
        if (se_cache[i].s && se_cache[i].s->refs == 0 && (best < 0 || se_cache[i].last_use < se_cache[best].last_use))
            best = i;
    if (best < 0) return 0;
    mix_free_sound(se_cache[best].s);
    se_cache[best].s = NULL;
    se_cache[best].path[0] = '\0';
    return 1;
}

static MixSound *se_get(const char *path) {
    se_clock++;
    for (int i = 0; i < SE_CACHE; i++)
        if (se_cache[i].s && !strcmp(se_cache[i].path, path)) {
            se_cache[i].last_use = se_clock;
            return se_cache[i].s;
        }
    MixSound *s = mix_load_wav(path);
    if (!s) return NULL;
    while (se_bytes() + (long)s->frames * s->channels * 2 > SE_CACHE_BYTES && se_evict()) {}
    int slot = -1;
    for (int i = 0; i < SE_CACHE && slot < 0; i++)
        if (!se_cache[i].s) slot = i;
    if (slot < 0 && se_evict())
        for (int i = 0; i < SE_CACHE && slot < 0; i++)
            if (!se_cache[i].s) slot = i;
    if (slot < 0) { // everything is playing: play it uncached... rare; keep it simple
        mix_free_sound(s);
        return NULL;
    }
    snprintf(se_cache[slot].path, sizeof se_cache[slot].path, "%s", path);
    se_cache[slot].s = s;
    se_cache[slot].last_use = se_clock;
    return s;
}

// Diagnostics: which sound effects the game starts, per log report ([se] lines).
#define SE_STATS 12
static struct { char name[48]; unsigned n; } se_stats[SE_STATS];
static unsigned se_other;
static void se_count(const char *name) {
    const char *base = strrchr(name, '/');
    base = base ? base + 1 : name;
    for (int i = 0; i < SE_STATS; i++) {
        if (se_stats[i].n && !strcmp(se_stats[i].name, base)) { se_stats[i].n++; return; }
        if (!se_stats[i].n) {
            snprintf(se_stats[i].name, sizeof se_stats[i].name, "%s", base);
            se_stats[i].n = 1;
            return;
        }
    }
    se_other++;
}
void rgss_audio_report(void) {
    if (!se_stats[0].n) return;
    printf("[se] started:");
    for (int i = 0; i < SE_STATS && se_stats[i].n; i++) printf(" %s x%u", se_stats[i].name, se_stats[i].n);
    if (se_other) printf(" (others x%u)", se_other);
    printf("\n");
    memset(se_stats, 0, sizeof se_stats);
    se_other = 0;
}

static mrb_value audio_se_play(mrb_state *mrb, mrb_value self) {
    char *name;
    mrb_int vol = 80, pitch = 100;
    mrb_get_args(mrb, "z|ii", &name, &vol, &pitch);
    if (!enabled) return mrb_nil_value();
    se_count(name);
    char path[512];
    if (!find_audio(name, "wav", path, sizeof path)) {
        missing(name);
        return mrb_nil_value();
    }
    MixSound *s = se_get(path);
    if (s) mix_se_play(s, clamp_vol(vol), (int)pitch);
    return mrb_nil_value();
}

static mrb_value audio_se_stop(mrb_state *mrb, mrb_value self) {
    mix_se_stop();
    return mrb_nil_value();
}

static mrb_value audio_noop(mrb_state *mrb, mrb_value self) { return mrb_nil_value(); }

// Once a frame (Graphics.update): the BGM comes back when an ME has ended.
void rgss_audio_update(void) {
    if (me_active && !mix_me_playing()) {
        me_active = 0;
        plat_stream_pause(PLAT_STREAM_BGM, 0, 700);
    }
}

void rgss_init_audio(mrb_state *mrb) {
    enabled = plat_audio_init();
    struct RClass *m = mrb_define_module(mrb, "Audio");
    mrb_define_module_function(mrb, m, "setup_midi", audio_noop, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "bgm_play", audio_bgm_play, MRB_ARGS_ARG(1, 3));
    mrb_define_module_function(mrb, m, "bgm_stop", audio_bgm_stop, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "bgm_fade", audio_bgm_fade, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "bgm_pos", audio_bgm_pos, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "bgs_play", audio_bgs_play, MRB_ARGS_ARG(1, 3));
    mrb_define_module_function(mrb, m, "bgs_stop", audio_bgs_stop, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "bgs_fade", audio_bgs_fade, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "bgs_pos", audio_bgs_pos, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "me_play", audio_me_play, MRB_ARGS_ARG(1, 2));
    mrb_define_module_function(mrb, m, "me_stop", audio_me_stop, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "me_fade", audio_me_fade, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "se_play", audio_se_play, MRB_ARGS_ARG(1, 2));
    mrb_define_module_function(mrb, m, "se_stop", audio_se_stop, MRB_ARGS_NONE());
}
