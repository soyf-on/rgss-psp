// Desktop implementation of platform.h using SDL2, for fast testing on a PC.
// Each frame is drawn into a 480x272 texture (the PSP screen) through the same
// transform as the PSP build, then shown scaled up by whole numbers in the
// window.
//
// Developer options (environment variables):
//   RGSS_SHOT=out.png [RGSS_SHOT_FRAME=n]  save frame n (default 120) and quit
//   RGSS_SHOT=out%d.png RGSS_SHOT_FRAME=a,b,c  save several frames, quit after the last
//   Screenshot runs use a hidden window (GPU rendering, so blend modes are
//   exact; SDL's software renderer can't do subtractive blending).
//
// Keys: arrows = d-pad, Z = circle (confirm), X = cross (cancel), A = square, S = triangle,
//       Q/W = L/R triggers, Enter = start, Backspace = select.
#include "platform.h"

#include <SDL2/SDL.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../vendor/stb/stb_image_write.h"

static SDL_Window *window;
static SDL_Renderer *renderer;
static int running = 1;
static unsigned buttons;
static int stick_y;
static Uint64 next_frame;
static SDL_Texture *device; // render target: the PSP screen
int plat_game_w = 544, plat_game_h = 416; // RGSS3's default
int plat_screen_w = 480, plat_screen_h = 272;
static int fullres; // RGSS_FULLRES: the screen is the game's own size
static void make_device(void);
static float tf_scale = 1, tf_x = 0, tf_y = 0; // see plat_set_transform
unsigned plat_draw_count;
unsigned long plat_wait_us; // time waiting for the display (stats)
volatile int plat_waiting;

void plat_report_memory(void) {}

int plat_trace;

void plat_trace_line(const char *fmt, ...) {
    if (!plat_trace) return;
    va_list ap;
    va_start(ap, fmt);
    printf("[trace] ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    fflush(stdout);
}
void plat_log_commit(void) { fflush(stdout); }
void plat_log_lock(void) {}
void plat_log_unlock(void) {}

unsigned long plat_time_us(void) {
    return (unsigned long)(SDL_GetPerformanceCounter() * 1000000 / SDL_GetPerformanceFrequency());
}
static SDL_BlendMode blend_add, blend_sub;
static const char *shot_path;
int plat_deterministic;
long plat_reserved_free(void) { return 0; }
void *plat_temp_alloc(size_t size) { return malloc(size); }
int (*plat_reserve_pressure)(void);
int plat_tex_in_reserve(PlatTexture *t) { (void)t; return 0; }
void plat_temp_free(void *p) { free(p); }
void plat_sleep_us(unsigned long us) { SDL_Delay((Uint32)((us + 999) / 1000)); }
static long shot_frames[64], frame_no;
static int nshots;

struct PlatTexture {
    int w, h, stride;
    uint32_t *px;     // 32-bit pixels, or NULL for a 16-bit texture
    uint16_t *px16;   // 16-bit (5551) pixels
    SDL_Texture *tex;
    int dirty;
    unsigned long version; // bumped by plat_tex_dirty (global order)
};

int plat_init(void) {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_TIMER) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return -1;
    }
    Uint32 flags = getenv("RGSS_SHOT") ? SDL_WINDOW_HIDDEN : SDL_WINDOW_RESIZABLE;
    window = SDL_CreateWindow("rgss-psp", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                              PLAT_SCREEN_W * 2, PLAT_SCREEN_H * 2, flags);
    if (!window) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return -1;
    }
    // GLES2 supports the custom (subtractive) blend mode; SDL's desktop GL
    // renderer doesn't. Fall back to whatever is available.
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengles2");
    renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_TARGETTEXTURE);
    if (!renderer) {
        SDL_SetHint(SDL_HINT_RENDER_DRIVER, "");
        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_TARGETTEXTURE);
    }
    SDL_RendererInfo info;
    if (renderer && SDL_GetRendererInfo(renderer, &info) == 0 && getenv("RGSS_SHOT"))
        fprintf(stderr, "renderer: %s\n", info.name);
    if (!renderer) {
        fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError());
        return -1;
    }
    fullres = getenv("RGSS_FULLRES") != NULL;
    if (fullres) {
        plat_screen_w = plat_game_w;
        plat_screen_h = plat_game_h;
    }
    make_device();
    if (!device) {
        fprintf(stderr, "SDL_CreateTexture: %s\n", SDL_GetError());
        return -1;
    }
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    blend_add = SDL_BLENDMODE_ADD; // dst + src*a; built in, works with every renderer
    blend_sub = SDL_ComposeCustomBlendMode(SDL_BLENDFACTOR_SRC_ALPHA, SDL_BLENDFACTOR_ONE,
                                           SDL_BLENDOPERATION_REV_SUBTRACT, SDL_BLENDFACTOR_ZERO,
                                           SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD);
    next_frame = SDL_GetPerformanceCounter();
    shot_path = getenv("RGSS_SHOT");
    plat_deterministic = shot_path != NULL;
    const char *fr = getenv("RGSS_SHOT_FRAME");
    if (!fr) fr = "120";
    while (*fr && nshots < 64) {
        shot_frames[nshots++] = strtol(fr, (char **)&fr, 10);
        while (*fr == ',' || *fr == ' ') fr++;
    }
    return 0;
}

void plat_shutdown(void) {
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
}

void plat_gpu_mark(int id) { (void)id; }
unsigned long plat_gpu_mark_time(int id) { (void)id; return 0; }

int plat_running(void) { return running; }

void plat_poll(void) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_QUIT) running = 0;
        if (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_ESCAPE) running = 0;
    }

    static const struct { SDL_Scancode key; unsigned plat; } map[] = {
        { SDL_SCANCODE_UP, PLAT_BTN_UP },        { SDL_SCANCODE_DOWN, PLAT_BTN_DOWN },
        { SDL_SCANCODE_LEFT, PLAT_BTN_LEFT },    { SDL_SCANCODE_RIGHT, PLAT_BTN_RIGHT },
        { SDL_SCANCODE_Z, PLAT_BTN_CIRCLE },     { SDL_SCANCODE_X, PLAT_BTN_CROSS },
        { SDL_SCANCODE_A, PLAT_BTN_SQUARE },     { SDL_SCANCODE_S, PLAT_BTN_TRIANGLE },
        { SDL_SCANCODE_Q, PLAT_BTN_LTRIGGER },   { SDL_SCANCODE_W, PLAT_BTN_RTRIGGER },
        { SDL_SCANCODE_RETURN, PLAT_BTN_START }, { SDL_SCANCODE_BACKSPACE, PLAT_BTN_SELECT },
    };
    const Uint8 *keys = SDL_GetKeyboardState(NULL);
    buttons = 0;
    for (unsigned i = 0; i < sizeof map / sizeof map[0]; i++)
        if (keys[map[i].key]) buttons |= map[i].plat;
    stick_y = (keys[SDL_SCANCODE_K] ? 127 : 0) - (keys[SDL_SCANCODE_I] ? 127 : 0);
}

unsigned plat_buttons(void) { return buttons; }
int plat_stick_y(void) { return stick_y; }

void plat_begin_frame(unsigned c) {
    SDL_SetRenderTarget(renderer, device);
    SDL_RenderSetClipRect(renderer, NULL);
    SDL_SetRenderDrawColor(renderer, (c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF, 0xFF);
    SDL_RenderClear(renderer);
}

// (Re)creates the device texture at the current screen size.
static void make_device(void) {
    if (device) SDL_DestroyTexture(device);
    device = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET,
                               plat_screen_w, plat_screen_h);
    SDL_SetTextureScaleMode(device, SDL_ScaleModeNearest); // crisp pixels in the window
}

void plat_set_game_size(int w, int h) {
    plat_game_w = w;
    plat_game_h = h;
    if (fullres) {
        plat_screen_w = w;
        plat_screen_h = h;
        make_device();
    }
}

void plat_set_transform(float scale, float off_x, float off_y) {
    tf_scale = scale;
    tf_x = off_x;
    tf_y = off_y;
}

static uint32_t last_frame[PLAT_SCREEN_MAX_W * PLAT_SCREEN_MAX_H]; // last device frame

void plat_snapshot(uint32_t *dst, int dst_stride) {
    for (int y = 0; y < PLAT_SCREEN_H; y++)
        for (int x = 0; x < PLAT_SCREEN_W; x++)
            dst[y * dst_stride + x] = last_frame[y * PLAT_SCREEN_W + x] | 0xFF000000;
}

void plat_end_frame(void) {
    // Keep a copy of every frame for plat_snapshot (and screenshots).
    SDL_Rect all = { 0, 0, PLAT_SCREEN_W, PLAT_SCREEN_H };
    if (SDL_RenderReadPixels(renderer, &all, SDL_PIXELFORMAT_ABGR8888, last_frame, PLAT_SCREEN_W * 4) != 0)
        fprintf(stderr, "read pixels: %s\n", SDL_GetError());
    if (shot_path) {
        frame_no++;
        for (int i = 0; i < nshots; i++) {
            if (shot_frames[i] != frame_no) continue;
            char name[512];
            snprintf(name, sizeof name, shot_path, (int)frame_no); // path may contain %d
            stbi_write_png(name, PLAT_SCREEN_W, PLAT_SCREEN_H, 4, last_frame, PLAT_SCREEN_W * 4);
            if (i == nshots - 1) running = 0;
        }
    }

    // Show the device screen in the window, scaled by the largest whole number.
    SDL_SetRenderTarget(renderer, NULL);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    int ww, wh;
    SDL_GetRendererOutputSize(renderer, &ww, &wh);
    int scale = ww / PLAT_SCREEN_W < wh / PLAT_SCREEN_H ? ww / PLAT_SCREEN_W : wh / PLAT_SCREEN_H;
    if (scale < 1) scale = 1;
    SDL_Rect dst = { (ww - PLAT_SCREEN_W * scale) / 2, (wh - PLAT_SCREEN_H * scale) / 2,
                     PLAT_SCREEN_W * scale, PLAT_SCREEN_H * scale };
    SDL_RenderCopy(renderer, device, NULL, &dst);
    SDL_RenderPresent(renderer);

    if (shot_path) return; // screenshot runs go as fast as possible

    // Hold a steady 60 fps regardless of the monitor's refresh rate.
    Uint64 freq = SDL_GetPerformanceFrequency();
    next_frame += freq / 60;
    Uint64 now = SDL_GetPerformanceCounter();
    if (now < next_frame) {
        SDL_Delay((Uint32)((next_frame - now) * 1000 / freq));
        plat_wait_us += (unsigned long)((SDL_GetPerformanceCounter() - now) * 1000000 / freq);
    }
    else if (now - next_frame > freq / 4)
        next_frame = now; // fell far behind (e.g. window dragged): don't try to catch up
}

void plat_fill_rect(int x, int y, int w, int h, unsigned c) {
    SDL_SetRenderDrawColor(renderer, (c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF, c >> 24);
    SDL_FRect r = { x * tf_scale + tf_x, y * tf_scale + tf_y, w * tf_scale, h * tf_scale };
    SDL_RenderFillRectF(renderer, &r);
}

void plat_clip(int x, int y, int w, int h) {
    int x1 = (int)((x + w) * tf_scale + tf_x + 0.5f), y1 = (int)((y + h) * tf_scale + tf_y + 0.5f);
    x = (int)(x * tf_scale + tf_x + 0.5f);
    y = (int)(y * tf_scale + tf_y + 0.5f);
    w = x1 - x;
    h = y1 - y;
    SDL_Rect r = { x, y, w < 0 ? 0 : w, h < 0 ? 0 : h };
    SDL_RenderSetClipRect(renderer, &r);
}

void plat_clip_reset(void) {
    SDL_RenderSetClipRect(renderer, NULL);
}

// ABGR1555 = the PSP's 5551 layout (R in the low bits, alpha on top).
void plat_tex_next_uncleared(void) {} // (always cleared here: cheap on a PC)

PlatTexture *plat_tex_create16(int w, int h) {
    PlatTexture *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    t->w = w;
    t->h = h;
    t->stride = (w + 15) & ~15;
    t->px16 = calloc((size_t)t->stride * h, 2);
    t->tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR1555, SDL_TEXTUREACCESS_STREAMING, w, h);
    if (!t->px16 || !t->tex) {
        if (t->tex) SDL_DestroyTexture(t->tex);
        free(t->px16);
        free(t);
        return NULL;
    }
    t->dirty = 1;
    return t;
}

int plat_tex_is16(PlatTexture *t) { return t->px == NULL; }

uint16_t *plat_tex_pixels16(PlatTexture *t, int *stride) {
    if (stride) *stride = t->stride;
    return t->px16;
}

PlatTexture *plat_tex_create(int w, int h) {
    PlatTexture *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    t->w = w;
    t->h = h;
    t->stride = (w + 15) & ~15; // same layout as the PSP build
    t->px = calloc((size_t)t->stride * h, 4);
    // ABGR8888 = bytes R,G,B,A in memory, matching platform.h.
    t->tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, w, h);
    if (!t->px || !t->tex) {
        if (t->tex) SDL_DestroyTexture(t->tex);
        free(t->px);
        free(t);
        return NULL;
    }
    t->dirty = 1;
    t->version = 0;
    return t;
}

void plat_collect(void) {}

void plat_tex_destroy(PlatTexture *t) {
    if (!t) return;
    SDL_DestroyTexture(t->tex);
    free(t->px);
    free(t->px16);
    free(t);
}

uint32_t *plat_tex_pixels(PlatTexture *t, int *stride) {
    if (!t->px) { // 16-bit: convert to 32-bit for CPU drawing
        uint32_t *px = calloc((size_t)t->stride * t->h, 4);
        SDL_Texture *tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, t->w, t->h);
        if (px && tex) {
            for (long i = 0; i < (long)t->stride * t->h; i++) px[i] = plat_px_from16(t->px16[i]);
            SDL_DestroyTexture(t->tex);
            free(t->px16);
            t->px16 = NULL;
            t->px = px;
            t->tex = tex;
            t->dirty = 1;
        } else {
            free(px);
            if (tex) SDL_DestroyTexture(tex);
        }
    }
    if (stride) *stride = t->stride;
    return t->px;
}

static unsigned long tex_clock;

void plat_tex_dirty(PlatTexture *t) {
    t->dirty = 1;
    t->version = ++tex_clock;
}

int plat_tex_is_dirty_since(PlatTexture *t, PlatTexture *since) { return t->version > since->version; }

void plat_draw_tex(PlatTexture *t, const PlatDraw *d) {
    if (d->sw <= 0 || d->sh <= 0 || d->alpha == 0) return;
    plat_draw_count++;
    if (t->dirty) {
        if (t->px) SDL_UpdateTexture(t->tex, NULL, t->px, t->stride * 4);
        else SDL_UpdateTexture(t->tex, NULL, t->px16, t->stride * 2);
        t->dirty = 0;
    }
    SDL_SetTextureAlphaMod(t->tex, d->alpha);
    if (SDL_SetTextureBlendMode(t->tex, d->blend == PLAT_BLEND_ADD ? blend_add
                                      : d->blend == PLAT_BLEND_SUB ? blend_sub
                                      : SDL_BLENDMODE_BLEND) != 0) {
        static int warned;
        if (!warned++) fprintf(stderr, "blend mode %d not supported by this renderer: %s\n", d->blend, SDL_GetError());
    }
    SDL_Rect src = { d->sx, d->sy, d->sw, d->sh };
    SDL_FRect dst = { d->dx * tf_scale + tf_x, d->dy * tf_scale + tf_y, d->dw * tf_scale, d->dh * tf_scale };
    int one_to_one = dst.w == d->sw && dst.h == d->sh;
    SDL_SetTextureScaleMode(t->tex, one_to_one ? SDL_ScaleModeNearest : SDL_ScaleModeLinear);
    SDL_RenderCopyExF(renderer, t->tex, &src, &dst, 0, NULL,
                      d->mirror ? SDL_FLIP_HORIZONTAL : SDL_FLIP_NONE);
    int tint_a = (int)(d->tint >> 24) * d->alpha / 255;
    if (tint_a > 0 && d->blend == PLAT_BLEND_NORMAL) {
        // Approximation (exact for dark tints): the image multiplied by the
        // tint colour, drawn over itself at the tint strength.
        SDL_SetTextureColorMod(t->tex, (d->tint >> 16) & 0xFF, (d->tint >> 8) & 0xFF, d->tint & 0xFF);
        SDL_SetTextureAlphaMod(t->tex, (Uint8)tint_a);
        SDL_RenderCopyExF(renderer, t->tex, &src, &dst, 0, NULL, d->mirror ? SDL_FLIP_HORIZONTAL : SDL_FLIP_NONE);
        SDL_SetTextureColorMod(t->tex, 255, 255, 255);
    }
}

void plat_draw_batch(PlatTexture *t, const PlatQuad *q, int n, unsigned char alpha, unsigned char blend, int ox, int oy) {
    for (int i = 0; i < n; i++) {
        PlatDraw d = { q[i].sx, q[i].sy, q[i].w, q[i].h, q[i].dx + ox, q[i].dy + oy, q[i].w, q[i].h, alpha, blend, 0 };
        plat_draw_tex(t, &d);
    }
}
