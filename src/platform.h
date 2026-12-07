// The only interface the engine core uses to talk to the hardware.
// Implemented by platform_psp.c (GU) and platform_sdl.c (desktop, SDL2).
#ifndef PLATFORM_H
#define PLATFORM_H

#include <stddef.h>
#include <stdint.h>

// The device's screen (the PSP's LCD; the desktop window imitates it). On
// desktop it can instead be the game's own size (RGSS_FULLRES=1, for
// comparing with the original), so there it's a variable.
#define PLAT_SCREEN_MAX_W 640
#define PLAT_SCREEN_MAX_H 480
#ifdef PSP
#define PLAT_SCREEN_W 480
#define PLAT_SCREEN_H 272
#else
extern int plat_screen_w, plat_screen_h;
#define PLAT_SCREEN_W plat_screen_w
#define PLAT_SCREEN_H plat_screen_h
#endif

// The game screen: what the game draws on (Graphics.width/height, e.g.
// 544x416 or 640x480). Max 640x480. Drawing goes straight to the device
// screen through a transform (see plat_set_transform), so different parts of
// the game can be shown at different scales.
#define PLAT_GAME_MAX_W 640
#define PLAT_GAME_MAX_H 480
extern int plat_game_w, plat_game_h;
void plat_set_game_size(int w, int h);

// Every drawing call's coordinates (and clip rects) are mapped to the device
// screen as device = game * scale + offset. Shrinking (scale < 1) uses smooth
// filtering.
void plat_set_transform(float scale, float off_x, float off_y);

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

// Microseconds from some fixed point (for timing).
unsigned long plat_time_us(void);
// Lets the CPU idle (other threads run) for about this long.
void plat_sleep_us(unsigned long us);
// Draw calls made so far, and microseconds spent waiting for the GPU/display
// (for performance stats; the caller resets them).
extern unsigned plat_draw_count;
extern unsigned long plat_wait_us;
// Nonzero while the main thread is blocked waiting for the GPU/display.
extern volatile int plat_waiting;

// Nonzero for test runs that must give the same result every time (desktop
// screenshot mode): no frame skipping, which depends on real time.
extern int plat_deterministic;

// Bytes of memory set aside for textures but not in use (the PSP's
// big-texture region); 0 on desktop.
long plat_reserved_free(void);
// A temporary buffer (e.g. a data file while it's parsed): from the heap, or
// when that has no piece big enough, from the big-texture region. Free it
// before the next texture is created. NULL if neither has room.
void *plat_temp_alloc(size_t size);
// Set by the engine: when a big texture doesn't fit in the big-texture region,
// called to free something kept there that isn't needed (returns 1 if it did).
extern int (*plat_reserve_pressure)(void);

void plat_temp_free(void *p);

// Prints memory use to the log (for crash reports).
void plat_report_memory(void);
// Trace mode (a file rgss_trace.txt in the game folder): every file load and
// scene change is logged and saved immediately, to find hard crashes.
extern int plat_trace;
void plat_trace_line(const char *fmt, ...);

// Makes sure everything logged so far is really saved (on the PSP a file's
// size is only updated on close, so an unclosed log loses its end).
void plat_log_commit(void);
// Serialises log writes between threads (PSP; no-ops on desktop).
void plat_log_lock(void);
void plat_log_unlock(void);

// Returns 0 on success.
int plat_init(void);
void plat_shutdown(void);

// 0 once the user asked to quit (HOME on PSP, closing the window on desktop).
int plat_running(void);
// GPU timing (diagnostics): a marker in the drawing commands; its time (us,
// when the GPU reached it) can be read once the frame has finished drawing,
// i.e. after the next plat_begin_frame. 0..255; 0 = no time (desktop).
void plat_gpu_mark(int id);
unsigned long plat_gpu_mark_time(int id);

// Reads input; call once per frame before plat_buttons().
void plat_poll(void);
unsigned plat_buttons(void);
// Analog stick, vertical: -127 (up) .. 127 (down), 0 when near the centre.
// On desktop the I / K keys stand in for it.
int plat_stick_y(void);

// Frame structure: begin (clears to colour), draw calls, end (shows the frame
// and waits for the next 1/60 s tick).
void plat_begin_frame(unsigned clear_argb);
void plat_end_frame(void);

// Copies the last finished frame (the device screen, PLAT_SCREEN_W x
// PLAT_SCREEN_H) into dst, in the texture pixel format below, alpha 255.
void plat_snapshot(uint32_t *dst, int dst_stride);

// Colours passed as `unsigned` are 0xAARRGGBB.
void plat_fill_rect(int x, int y, int w, int h, unsigned argb);

// Restricts drawing to a rectangle (for viewports), in transformed coordinates.
// plat_clip_reset() = whole device screen.
void plat_clip(int x, int y, int w, int h);
void plat_clip_reset(void);

// --- Textures -------------------------------------------------------------
// A texture is CPU-side pixel memory the GPU can draw from. Pixels are
// 32-bit with bytes in R,G,B,A order (so 0xAABBGGRR as a little-endian
// uint32), straight (not premultiplied) alpha. Rows are `stride` pixels apart.
// After changing pixels, call plat_tex_dirty() before the next draw.

typedef struct PlatTexture PlatTexture;

PlatTexture *plat_tex_create(int w, int h); // zero-filled (transparent); NULL if out of memory

// 16-bit textures (half the memory) for images whose pixels are each fully
// opaque or fully transparent: 5 bits per colour + 1 alpha bit (R in the low
// bits, alpha in the top bit; the PSP GPU's 5551 format). plat_tex_pixels on
// one converts it to 32-bit first, so CPU drawing code needn't care;
// plat_tex_pixels16 gives the raw 16-bit pixels (reading/filling only).
PlatTexture *plat_tex_create16(int w, int h);
// Whether a texture's pixels are in the big-texture region (0 on desktop).
int plat_tex_in_reserve(PlatTexture *t);
// The next plat_tex_create/create16 may skip zero-filling: the caller writes
// every pixel (including the row padding) itself before it's used.
void plat_tex_next_uncleared(void);
int plat_tex_is16(PlatTexture *t);
uint16_t *plat_tex_pixels16(PlatTexture *t, int *stride);

static inline uint16_t plat_px_to16(uint32_t p) { // from R,G,B,A bytes
    return (uint16_t)(((p >> 3) & 0x1F) | (((p >> 11) & 0x1F) << 5) | (((p >> 19) & 0x1F) << 10) |
                      ((p >> 31) << 15));
}
static inline uint32_t plat_px_from16(uint16_t v) {
    uint32_t r = v & 0x1F, g = (v >> 5) & 0x1F, b = (v >> 10) & 0x1F;
    return (r << 3 | r >> 2) | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2) << 16 | (v & 0x8000 ? 0xFF000000u : 0);
}
void plat_tex_destroy(PlatTexture *t); // may be freed later (after the GPU is done)
// Frees destroyed textures now if possible (between frames); for when memory
// is needed right away.
void plat_collect(void);
uint32_t *plat_tex_pixels(PlatTexture *t, int *stride); // 32-bit (converts 16-bit textures)
void plat_tex_dirty(PlatTexture *t);
// True if `t` was modified (plat_tex_dirty) after `since` was last modified.
// Lets caches built from a texture notice changes to it.
int plat_tex_is_dirty_since(PlatTexture *t, PlatTexture *since);

enum { PLAT_BLEND_NORMAL = 0, PLAT_BLEND_ADD = 1, PLAT_BLEND_SUB = 2 };

typedef struct {
    int sx, sy, sw, sh;     // source rectangle in texture pixels (must lie inside the texture)
    float dx, dy, dw, dh;   // destination rectangle on screen
    unsigned char alpha;    // 0-255, multiplies the texture's own alpha
    unsigned char blend;    // PLAT_BLEND_*
    unsigned char mirror;   // flip horizontally
    unsigned tint;          // 0xAARRGGBB: blend the image towards this colour by AA/255 (Sprite#color); 0 = none
} PlatDraw;

void plat_draw_tex(PlatTexture *t, const PlatDraw *d);

// Many unscaled, unmirrored copies from one texture with the same alpha and
// blend mode (tilemaps). Faster than separate plat_draw_tex calls.
typedef struct { short sx, sy, w, h, dx, dy; } PlatQuad;
// (each quad's destination shifted by ox, oy)
void plat_draw_batch(PlatTexture *t, const PlatQuad *q, int n, unsigned char alpha, unsigned char blend, int ox, int oy);

// --- Audio --------------------------------------------------------------------
// 0 if there's no audio device (then everything below does nothing).
int plat_audio_init(void);
// Guards the mixer state (audio_mix.c) against the audio thread.
void plat_audio_lock(void);
void plat_audio_unlock(void);

// MP3 streams (44.1 kHz stereo, made by tools/convert_audio.py): 0 = BGM,
// 1 = BGS. Positions are in samples of the decoder's output. They loop from
// loop_start to loop_end (-1: the end of the file).
enum { PLAT_STREAM_BGM = 0, PLAT_STREAM_BGS = 1 };
void plat_stream_play(int ch, const char *path, int volume, long start, long loop_start, long loop_end);
void plat_stream_stop(int ch);
void plat_stream_fade(int ch, int ms); // fade out, then stop
void plat_stream_volume(int ch, int volume);
// Paused streams keep their place (BGM during an ME); resuming fades in.
void plat_stream_pause(int ch, int paused, int fade_in_ms);
long plat_stream_pos(int ch);
int plat_stream_playing(int ch);

#endif
