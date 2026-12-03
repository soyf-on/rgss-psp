// Desktop implementation of platform.h using SDL2, for fast testing on a PC.
// Each frame is drawn into a 480x272 texture (the PSP screen), which is then
// shown scaled up by whole numbers in the window.
//
// Developer options (environment variables):
//   RGSS_SHOT=out.png [RGSS_SHOT_FRAME=n]  save frame n (default 120) and quit
//   RGSS_SHOT=out%d.png RGSS_SHOT_FRAME=a,b,c  save several frames, quit after the last
//   With SDL_VIDEODRIVER=offscreen nothing appears on screen.
//
// Keys: arrows = d-pad, Z = circle (confirm), X = cross (cancel), A = square, S = triangle,
//       Q/W = L/R triggers, Enter = start, Backspace = select.
#include "platform.h"

#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../vendor/stb/stb_image_write.h"

static SDL_Window *window;
static SDL_Renderer *renderer;
static int running = 1;
static unsigned buttons;
static Uint64 next_frame;
static SDL_Texture *screen; // render target: the virtual PSP screen
static SDL_BlendMode blend_add, blend_sub;
static const char *shot_path;
static long shot_frames[64], frame_no;
static int nshots;

struct PlatTexture {
    int w, h, stride;
    uint32_t *px;
    SDL_Texture *tex;
    int dirty;
};

int plat_init(void) {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_TIMER) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return -1;
    }
    window = SDL_CreateWindow("rgss-psp", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                              PLAT_SCREEN_W * 2, PLAT_SCREEN_H * 2, SDL_WINDOW_RESIZABLE);
    if (!window) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return -1;
    }
    renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
    if (!renderer) {
        fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError());
        return -1;
    }
    screen = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET,
                               PLAT_SCREEN_W, PLAT_SCREEN_H);
    if (!screen) {
        fprintf(stderr, "SDL_CreateTexture: %s\n", SDL_GetError());
        return -1;
    }
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    blend_add = SDL_ComposeCustomBlendMode(SDL_BLENDFACTOR_SRC_ALPHA, SDL_BLENDFACTOR_ONE,
                                           SDL_BLENDOPERATION_ADD, SDL_BLENDFACTOR_ZERO,
                                           SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD);
    blend_sub = SDL_ComposeCustomBlendMode(SDL_BLENDFACTOR_SRC_ALPHA, SDL_BLENDFACTOR_ONE,
                                           SDL_BLENDOPERATION_REV_SUBTRACT, SDL_BLENDFACTOR_ZERO,
                                           SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD);
    next_frame = SDL_GetPerformanceCounter();
    shot_path = getenv("RGSS_SHOT");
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
}

unsigned plat_buttons(void) { return buttons; }

void plat_begin_frame(unsigned c) {
    SDL_SetRenderTarget(renderer, screen);
    SDL_RenderSetClipRect(renderer, NULL);
    SDL_SetRenderDrawColor(renderer, (c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF, 0xFF);
    SDL_RenderClear(renderer);
}

// Reads the screen texture (the frame just drawn) into dst. Call while it's
// the render target.
static void read_screen(uint32_t *dst, int dst_stride) {
    SDL_Rect r = { 0, 0, PLAT_SCREEN_W, PLAT_SCREEN_H };
    if (SDL_RenderReadPixels(renderer, &r, SDL_PIXELFORMAT_ABGR8888, dst, dst_stride * 4) != 0)
        fprintf(stderr, "read pixels: %s\n", SDL_GetError());
}

static uint32_t last_frame[PLAT_SCREEN_W * PLAT_SCREEN_H];
static int last_frame_valid;

void plat_snapshot(uint32_t *dst, int dst_stride) {
    for (int y = 0; y < PLAT_SCREEN_H; y++)
        for (int x = 0; x < PLAT_SCREEN_W; x++)
            dst[y * dst_stride + x] = (last_frame_valid ? last_frame[y * PLAT_SCREEN_W + x] : 0) | 0xFF000000;
}

void plat_end_frame(void) {
    // Keep a copy of every frame for plat_snapshot (cheap at 480x272).
    read_screen(last_frame, PLAT_SCREEN_W);
    last_frame_valid = 1;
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

    // Show the screen texture in the window, scaled by the largest whole number.
    SDL_SetRenderTarget(renderer, NULL);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    int ww, wh;
    SDL_GetRendererOutputSize(renderer, &ww, &wh);
    int scale = ww / PLAT_SCREEN_W < wh / PLAT_SCREEN_H ? ww / PLAT_SCREEN_W : wh / PLAT_SCREEN_H;
    if (scale < 1) scale = 1;
    SDL_Rect dst = { (ww - PLAT_SCREEN_W * scale) / 2, (wh - PLAT_SCREEN_H * scale) / 2,
                     PLAT_SCREEN_W * scale, PLAT_SCREEN_H * scale };
    SDL_RenderCopy(renderer, screen, NULL, &dst);
    SDL_RenderPresent(renderer);

    // Hold a steady 60 fps regardless of the monitor's refresh rate.
    Uint64 freq = SDL_GetPerformanceFrequency();
    next_frame += freq / 60;
    Uint64 now = SDL_GetPerformanceCounter();
    if (now < next_frame)
        SDL_Delay((Uint32)((next_frame - now) * 1000 / freq));
    else if (now - next_frame > freq / 4)
        next_frame = now; // fell far behind (e.g. window dragged): don't try to catch up
}

void plat_fill_rect(int x, int y, int w, int h, unsigned c) {
    SDL_SetRenderDrawColor(renderer, (c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF, c >> 24);
    SDL_Rect r = { x, y, w, h };
    SDL_RenderFillRect(renderer, &r);
}

void plat_clip(int x, int y, int w, int h) {
    SDL_Rect r = { x, y, w < 0 ? 0 : w, h < 0 ? 0 : h };
    SDL_RenderSetClipRect(renderer, &r);
}

void plat_clip_reset(void) {
    SDL_RenderSetClipRect(renderer, NULL);
}

PlatTexture *plat_tex_create(int w, int h) {
    PlatTexture *t = malloc(sizeof *t);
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
    return t;
}

void plat_tex_destroy(PlatTexture *t) {
    if (!t) return;
    SDL_DestroyTexture(t->tex);
    free(t->px);
    free(t);
}

uint32_t *plat_tex_pixels(PlatTexture *t, int *stride) {
    if (stride) *stride = t->stride;
    return t->px;
}

void plat_tex_dirty(PlatTexture *t) { t->dirty = 1; }

void plat_draw_tex(PlatTexture *t, const PlatDraw *d) {
    if (d->sw <= 0 || d->sh <= 0 || d->alpha == 0) return;
    if (t->dirty) {
        SDL_UpdateTexture(t->tex, NULL, t->px, t->stride * 4);
        t->dirty = 0;
    }
    SDL_SetTextureAlphaMod(t->tex, d->alpha);
    SDL_SetTextureBlendMode(t->tex, d->blend == PLAT_BLEND_ADD ? blend_add
                                  : d->blend == PLAT_BLEND_SUB ? blend_sub
                                  : SDL_BLENDMODE_BLEND);
    SDL_Rect src = { d->sx, d->sy, d->sw, d->sh };
    SDL_FRect dst = { d->dx, d->dy, d->dw, d->dh };
    SDL_RenderCopyExF(renderer, t->tex, &src, &dst, 0, NULL,
                      d->mirror ? SDL_FLIP_HORIZONTAL : SDL_FLIP_NONE);
}

void plat_draw_batch(PlatTexture *t, const PlatQuad *q, int n, unsigned char alpha, unsigned char blend) {
    for (int i = 0; i < n; i++) {
        PlatDraw d = { q[i].sx, q[i].sy, q[i].w, q[i].h, q[i].dx, q[i].dy, q[i].w, q[i].h, alpha, blend, 0 };
        plat_draw_tex(t, &d);
    }
}
