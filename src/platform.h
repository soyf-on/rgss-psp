// The only interface the engine core uses to talk to the hardware.
// Implemented by platform_psp.c (GU) and platform_sdl.c (desktop, SDL2).
#ifndef PLATFORM_H
#define PLATFORM_H

#define PLAT_SCREEN_W 480
#define PLAT_SCREEN_H 272

// Button bits returned by plat_buttons(). On desktop, keys are mapped to these.
enum {
    PLAT_BTN_SELECT   = 1 << 0,
    PLAT_BTN_START    = 1 << 1,
    PLAT_BTN_UP       = 1 << 2,
    PLAT_BTN_RIGHT    = 1 << 3,
    PLAT_BTN_DOWN     = 1 << 4,
    PLAT_BTN_LEFT     = 1 << 5,
    PLAT_BTN_LTRIGGER = 1 << 6,
    PLAT_BTN_RTRIGGER = 1 << 7,
    PLAT_BTN_TRIANGLE = 1 << 8,
    PLAT_BTN_CIRCLE   = 1 << 9,
    PLAT_BTN_CROSS    = 1 << 10,
    PLAT_BTN_SQUARE   = 1 << 11,
};

// Returns 0 on success.
int plat_init(void);
void plat_shutdown(void);

// 0 once the user asked to quit (HOME on PSP, closing the window on desktop).
int plat_running(void);

// Reads input; call once per frame before plat_buttons().
void plat_poll(void);
unsigned plat_buttons(void);

// Frame structure: begin (clears to colour), draw calls, end (shows the frame
// and waits for the next 1/60 s tick).
void plat_begin_frame(unsigned clear_argb);
void plat_end_frame(void);

// Colours are 0xAARRGGBB everywhere outside the platform layer.
void plat_fill_rect(int x, int y, int w, int h, unsigned argb);

#endif
