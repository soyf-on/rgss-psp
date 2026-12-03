// Desktop implementation of platform.h using SDL2, for fast testing on a PC.
// The window shows the PSP's 480x272 screen scaled up 2x.
//
// Keys: arrows = d-pad, Z = cross, X = circle, A = square, S = triangle,
//       Q/W = L/R triggers, Enter = start, Backspace = select.
#include "platform.h"

#include <SDL2/SDL.h>
#include <stdio.h>

static SDL_Window *window;
static SDL_Renderer *renderer;
static int running = 1;
static unsigned buttons;
static Uint64 next_frame;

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
    SDL_RenderSetLogicalSize(renderer, PLAT_SCREEN_W, PLAT_SCREEN_H);
    SDL_RenderSetIntegerScale(renderer, SDL_TRUE);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    next_frame = SDL_GetPerformanceCounter();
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
        { SDL_SCANCODE_Z, PLAT_BTN_CROSS },      { SDL_SCANCODE_X, PLAT_BTN_CIRCLE },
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
    SDL_SetRenderDrawColor(renderer, (c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF, 0xFF);
    SDL_RenderClear(renderer);
}

void plat_end_frame(void) {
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
