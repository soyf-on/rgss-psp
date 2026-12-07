// PSP implementation of platform.h, drawing with the GU.
//
// Output written with printf goes to rgss_log.txt in the game folder.
//
// Developer option: a file rgss_shot.txt in the game folder listing frame
// numbers makes those frames get saved as rgss_shot_<frame>.png, with memory
// use printed to the log.
#include "platform.h"

#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <pspctrl.h>
#include <psppower.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <unistd.h>
#include <pspiofilemgr.h>
#include <string.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../vendor/stb/stb_image_write.h"

PSP_MODULE_INFO("RGSS PSP", PSP_MODULE_USER, 0, 1);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);
PSP_HEAP_SIZE_KB(-1024); // give the heap all free RAM except 1 MB

#define BUF_W 512 // the PSP framebuffer is 512 pixels wide in memory

// GPU command list for one frame (commands + vertices). Draws are skipped
// rather than overflowing it (see list_room).
#define GU_LIST_BYTES (1024 * 1024)
static unsigned int __attribute__((aligned(16))) gu_list[GU_LIST_BYTES / 4];

// Frames are pipelined: plat_end_frame hands the list to the GPU and returns;
// the GPU draws while the game's scripts compute the next frame, and
// plat_begin_frame waits for it (finish_previous) and shows the result.
static int gpu_pending;
static int in_frame;             // between plat_begin_frame and plat_end_frame
int plat_deterministic;
static void free_deferred(void); // see plat_tex_destroy
static void arena_init(void);    // big-texture region (see tex_alloc)
static int in_arena(const void *p);
static unsigned long last_swap_us;
unsigned long plat_wait_us; // time spent waiting for the GPU / display (stats)
volatile int plat_waiting;
volatile const char *plat_stage = "boot"; // what the main thread is doing (watchdog)
volatile unsigned plat_frames;

int plat_game_w = 544, plat_game_h = 416; // RGSS3's default

void plat_set_game_size(int w, int h) {
    plat_game_w = w;
    plat_game_h = h;
}

static float tf_scale = 1, tf_x = 0, tf_y = 0; // see plat_set_transform
unsigned plat_draw_count;

void plat_set_transform(float scale, float off_x, float off_y) {
    tf_scale = scale;
    tf_x = off_x;
    tf_y = off_y;
}
static volatile int running = 1;
static unsigned buttons;
static int stick_y;
static void *draw_buf; // VRAM offset of the buffer being drawn this frame
static void *disp_buf; // VRAM offset of the buffer on screen (last finished frame)
#define MAX_SHOTS 16
static long shot_frames[MAX_SHOTS], frame_no;
static int nshots;

typedef struct { unsigned int color; short x, y, z; } ColorVertex;
typedef struct { float u, v; float x, y, z; } TexVertex;

struct PlatTexture {
    struct PlatTexture *prev, *next; // live textures (for compaction)
    int w, h, stride;
    uint32_t *px;     // 32-bit pixels, or NULL for a 16-bit texture
    uint16_t *px16;   // 16-bit (5551) pixels
    int dirty;
    unsigned long version; // bumped by plat_tex_dirty (global order)
    int swz;               // pixels in the GE's swizzled layout (see "Swizzling")
    int vram;              // offset of its copy in VRAM, 0 = none (see "VRAM copies")
    unsigned drawn_frame;  // last frame it was drawn
    int want_swz;          // queued for swizzling at the next frame start
    unsigned cpu_frame;    // last frame the CPU touched the pixels
};

static volatile int exited;

// HOME -> "Yes": ask the game loop to stop; if it doesn't within 3 s (stuck
// somewhere), exit anyway so the PSP never hangs on "Please wait".
static int exit_callback(int arg1, int arg2, void *common) {
    running = 0;
    for (int i = 0; i < 150 && !exited; i++) sceKernelDelayThread(20000);
    if (!exited) sceKernelExitGame();
    return 0;
}

static int callback_thread(SceSize args, void *argp) {
    int cb = sceKernelCreateCallback("Exit Callback", exit_callback, NULL);
    sceKernelRegisterExitCallback(cb);
    sceKernelSleepThreadCB();
    return 0;
}

// The GU wants 0xAABBGGRR.
static unsigned argb_to_abgr(unsigned c) {
    return (c & 0xFF00FF00) | ((c & 0xFF) << 16) | ((c >> 16) & 0xFF);
}

unsigned long plat_time_us(void) { return sceKernelGetSystemTimeLow(); }

// The log is written from the main thread and the watchdog thread; reopening
// it from both at once corrupted it and crashed the PSP, so saving and
// multi-line reports take this lock.
static SceUID log_sema = -1;

void plat_log_lock(void) {
    if (log_sema < 0) log_sema = sceKernelCreateSema("log", 0, 1, 1, NULL);
    if (log_sema >= 0) sceKernelWaitSema(log_sema, 1, NULL);
}

void plat_log_unlock(void) {
    if (log_sema >= 0) sceKernelSignalSema(log_sema, 1);
}

// The log: stdout/stderr are a custom stream whose every write opens the
// file, appends and closes it. FAT only records a file's size on close, so
// nothing is lost if the game crashes; and reopening stdout instead
// (freopen) leaked a file handle on the PSP each time until no file could be
// opened at all.
static char log_path[300];

// Writes go to a buffer that a low-priority thread appends to the file:
// opening, writing and closing a file on the memory stick for each line took
// tens of ms each, in the middle of frames (the log's every-5-seconds report
// was a regular hitch). plat_log_commit writes everything out at once.
#define LOG_BUF (32 * 1024)
static char log_buf[LOG_BUF];
static volatile int log_len;
static SceUID log_buf_lock = -1, log_wake = -1;

static void log_append_file(const char *buf, int n) {
    SceUID fd = sceIoOpen(log_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    if (fd >= 0) {
        sceIoWrite(fd, buf, n);
        sceIoClose(fd);
    }
}

// Writes out what's buffered (any thread).
static void log_drain(void) {
    static char out[LOG_BUF];
    if (log_buf_lock < 0) return;
    sceKernelWaitSema(log_buf_lock, 1, NULL);
    int n = log_len;
    memcpy(out, log_buf, (size_t)n);
    log_len = 0;
    sceKernelSignalSema(log_buf_lock, 1);
    if (n > 0) log_append_file(out, n);
}

static int log_thread(SceSize args, void *argp) {
    for (;;) {
        sceKernelWaitSema(log_wake, 1, NULL);
        log_drain();
    }
    return 0;
}

static int log_write(void *cookie, const char *buf, int n) {
    (void)cookie;
    if (log_buf_lock < 0) { // (before the thread exists)
        log_append_file(buf, n);
        return n;
    }
    for (int done = 0; done < n;) {
        sceKernelWaitSema(log_buf_lock, 1, NULL);
        int room = LOG_BUF - log_len, k = n - done < room ? n - done : room;
        memcpy(log_buf + log_len, buf + done, (size_t)k);
        log_len += k;
        sceKernelSignalSema(log_buf_lock, 1);
        done += k;
        if (done < n) log_drain(); // (full: write out here)
    }
    sceKernelSignalSema(log_wake, 1);
    return n;
}

static void log_open(void) {
    char cwd[256];
    if (!getcwd(cwd, sizeof cwd)) cwd[0] = '\0';
    snprintf(log_path, sizeof log_path, "%s/rgss_log.txt", cwd);
    SceUID fd = sceIoOpen(log_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777); // start empty
    if (fd >= 0) sceIoClose(fd);
    log_buf_lock = sceKernelCreateSema("logbuf", 0, 1, 1, NULL);
    log_wake = sceKernelCreateSema("logwake", 0, 0, 1, NULL);
    SceUID th = sceKernelCreateThread("logwrite", log_thread, 0x30, 0x1000, PSP_THREAD_ATTR_USER, NULL);
    if (th >= 0) sceKernelStartThread(th, 0, NULL);
    FILE *f = funopen(NULL, NULL, log_write, NULL, NULL);
    if (f) {
        setvbuf(f, NULL, _IOLBF, 0);
        stdout = f;
        stderr = f;
    }
}

static void log_commit_locked(void) { fflush(stdout); log_drain(); }

void plat_log_commit(void) {
    plat_log_lock();
    log_commit_locked();
    plat_log_unlock();
}

int plat_trace;

void plat_trace_line(const char *fmt, ...) {
    if (!plat_trace) return;
    plat_log_lock();
    va_list ap;
    va_start(ap, fmt);
    printf("[trace] ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    log_commit_locked();
    plat_log_unlock();
}

void plat_report_memory(void) {
    struct mallinfo mi = mallinfo();
    printf("[memory] heap used %d KB, free in heap %d KB, kernel max free block %d KB\n",
           mi.uordblks / 1024, mi.fordblks / 1024, (int)(sceKernelMaxFreeMemSize() / 1024));
    extern volatile unsigned audio_stat_open[2], audio_stat_seek[2], audio_stat_empty[2], audio_stat_late[2];
    extern volatile unsigned mix_stat_se;
    printf("[audio] bgm open %u seek %u empty %u late %u | bgs open %u seek %u empty %u late %u | se %u\n",
           audio_stat_open[0], audio_stat_seek[0], audio_stat_empty[0], audio_stat_late[0], audio_stat_open[1],
           audio_stat_seek[1], audio_stat_empty[1], audio_stat_late[1], mix_stat_se);
}

static void gpu_signal(int id); // (GPU timing markers, below)

int plat_init(void) {
    // Log file next to the EBOOT; stderr shares the same stream (opening the
    // file twice made the two overwrite each other), flushed line by line so
    // a crash doesn't lose the last messages.
    log_open();
    log_sema = sceKernelCreateSema("log", 0, 1, 1, NULL);
    int thid = sceKernelCreateThread("cb", callback_thread, 0x11, 0xFA0, 0, 0);
    if (thid >= 0) sceKernelStartThread(thid, 0, 0);

    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);

    // Homebrew starts at 222 MHz; the PSP can do 333 (CPU, RAM bus 166).
    int clk = scePowerSetClockFrequency(333, 333, 166);
    printf("cpu %d MHz, bus %d MHz (set: %d)\n", scePowerGetCpuClockFrequency(),
           scePowerGetBusClockFrequency(), clk);

    // VRAM layout: two 32-bit colour buffers (draw + display), no depth buffer.
    void *fbp0 = (void *)0;
    void *fbp1 = (void *)(BUF_W * PLAT_SCREEN_H * 4);

    sceGuInit();
    sceGuSetCallback(GU_CALLBACK_SIGNAL, gpu_signal);
    sceGuStart(GU_DIRECT, gu_list);
    sceGuDrawBuffer(GU_PSM_8888, fbp0, BUF_W);
    sceGuDispBuffer(PLAT_SCREEN_W, PLAT_SCREEN_H, fbp1, BUF_W);
    sceGuOffset(2048 - PLAT_SCREEN_W / 2, 2048 - PLAT_SCREEN_H / 2);
    sceGuViewport(2048, 2048, PLAT_SCREEN_W, PLAT_SCREEN_H);
    sceGuScissor(0, 0, PLAT_SCREEN_W, PLAT_SCREEN_H);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);
    draw_buf = fbp0;
    disp_buf = fbp1;

    // Developer option: rgss_memlimit.txt holding a number of KB to set aside
    // (never freed), to make the emulator's 52 MB act like a real PSP's ~38.
    FILE *mf = fopen("rgss_memlimit.txt", "r");
    if (mf) {
        int kb = 0;
        if (fscanf(mf, "%d", &kb) == 1 && kb > 0) {
            char *block = malloc((size_t)kb * 1024);
            if (block) memset(block, 1, (size_t)kb * 1024); // really use it
            printf("[memory] set aside %d KB for testing (%s)\n", kb, block ? "ok" : "failed");
        }
        fclose(mf);
    }

    arena_init();

    FILE *tf = fopen("rgss_trace.txt", "r");
    if (tf) {
        plat_trace = 1;
        fclose(tf);
    }

    FILE *f = fopen("rgss_shot.txt", "r");
    if (f) {
        while (nshots < MAX_SHOTS && fscanf(f, "%ld", &shot_frames[nshots]) == 1) nshots++;
        fclose(f);
    }
    return 0;
}

void plat_shutdown(void) {
    sceGuSync(0, 0);
    free_deferred();
    fflush(stdout);
    exited = 1;
    sceGuSync(0, 0);
    sceGuTerm();
    sceKernelExitGame();
}

int plat_running(void) { return running; }

void plat_poll(void) {
    // The PSP's own bit layout differs from ours, so translate.
    static const struct { unsigned psp, plat; } map[] = {
        { PSP_CTRL_SELECT, PLAT_BTN_SELECT },     { PSP_CTRL_START, PLAT_BTN_START },
        { PSP_CTRL_UP, PLAT_BTN_UP },             { PSP_CTRL_RIGHT, PLAT_BTN_RIGHT },
        { PSP_CTRL_DOWN, PLAT_BTN_DOWN },         { PSP_CTRL_LEFT, PLAT_BTN_LEFT },
        { PSP_CTRL_LTRIGGER, PLAT_BTN_LTRIGGER }, { PSP_CTRL_RTRIGGER, PLAT_BTN_RTRIGGER },
        { PSP_CTRL_TRIANGLE, PLAT_BTN_TRIANGLE }, { PSP_CTRL_CIRCLE, PLAT_BTN_CIRCLE },
        { PSP_CTRL_CROSS, PLAT_BTN_CROSS },       { PSP_CTRL_SQUARE, PLAT_BTN_SQUARE },
    };
    SceCtrlData pad;
    sceCtrlPeekBufferPositive(&pad, 1); // Peek: Read would block until the next vblank
    buttons = 0;
    for (unsigned i = 0; i < sizeof map / sizeof map[0]; i++)
        if (pad.Buttons & map[i].psp) buttons |= map[i].plat;
    // The nub rests near 128 but not exactly (and drifts on worn PSPs): a
    // dead zone, then the rest of the range stretched back to 0..127.
    int y = (int)pad.Ly - 128, dead = 40;
    stick_y = y > dead ? (y - dead) * 127 / (127 - dead) : y < -dead ? (y + dead) * 127 / (128 - dead) : 0;
    if (stick_y > 127) stick_y = 127;
    if (stick_y < -127) stick_y = -127;
}

unsigned plat_buttons(void) { return buttons; }
int plat_stick_y(void) { return stick_y; }

static void save_shot(void);
void plat_report_memory(void);

// Waits for the GPU to finish the previous frame and shows it.
static void finish_previous(void) {
    if (!gpu_pending) return;
    unsigned long t0 = plat_time_us();
    plat_waiting = 1;
    plat_stage = "waiting for GPU (sceGuSync)";
    sceGuSync(0, 0);
    plat_stage = "waiting for vsync";
    for (int i = 0; i < nshots; i++)
        if (shot_frames[i] == frame_no) save_shot();
    // Hold at most 60 fps; when we're already late, show the frame right away
    // (the swap itself happens at the next vblank without blocking).
    if (plat_time_us() - last_swap_us < 16000) sceDisplayWaitVblankStart();
    disp_buf = draw_buf;
    draw_buf = sceGuSwapBuffers();
    last_swap_us = plat_time_us();
    plat_wait_us += last_swap_us - t0;
    plat_waiting = 0;
    gpu_pending = 0;
    free_deferred(); // the GPU is done with everything from earlier frames
}

static int list_room(int bytes);
static volatile unsigned long gpu_marks[256];
static void gpu_signal(int id) { gpu_marks[id & 255] = sceKernelGetSystemTimeLow(); }
void plat_gpu_mark(int id) {
    if (in_frame && list_room(64)) sceGuSignal(GU_SIGNAL_NOWAIT, id & 255);
}
unsigned long plat_gpu_mark_time(int id) { return gpu_marks[id & 255]; }

static void swz_run_queue(void);
static void vram_run(void);

void plat_begin_frame(unsigned clear_argb) {
    finish_previous();
    swz_run_queue(); // (the GE is idle until sceGuStart below)
    vram_run();
    in_frame = 1;
    plat_stage = "drawing";
    scePowerTick(PSP_POWER_TICK_ALL); // the game is running: no auto-sleep
    sceGuStart(GU_DIRECT, gu_list);
    sceGuClearColor(argb_to_abgr(clear_argb));
    sceGuClear(GU_COLOR_BUFFER_BIT);
    sceGuDisable(GU_TEXTURE_2D);
}

static void save_shot(void) {
    // VRAM through the uncached mirror, so we see what the GPU wrote.
    const uint32_t *vram = (const uint32_t *)(0x44000000 + (uintptr_t)draw_buf);
    static uint32_t px[PLAT_SCREEN_W * PLAT_SCREEN_H];
    for (int y = 0; y < PLAT_SCREEN_H; y++)
        for (int x = 0; x < PLAT_SCREEN_W; x++)
            px[y * PLAT_SCREEN_W + x] = vram[y * BUF_W + x] | 0xFF000000;
    char name[64];
    snprintf(name, sizeof name, "rgss_shot_%ld.png", frame_no);
    stbi_write_png(name, PLAT_SCREEN_W, PLAT_SCREEN_H, 4, px, PLAT_SCREEN_W * 4);
    struct mallinfo mi = mallinfo();
    printf("rgss_shot: frame %ld saved; heap used %d KB, free %d KB (largest kernel block %d KB)\n",
           frame_no, mi.uordblks / 1024, mi.fordblks / 1024, (int)(sceKernelMaxFreeMemSize() / 1024));
}

void plat_end_frame(void) {
    sceGuFinish(); // the GPU starts drawing; we return to the game
    in_frame = 0;
    gpu_pending = 1;
    frame_no++;
    plat_frames++;
    plat_stage = "running game scripts";
}

// True if the command list has room for `bytes` more (plus a safety margin).
static int list_room(int bytes) {
    return sceGuCheckList() + bytes + 4096 < GU_LIST_BYTES;
}

void plat_snapshot(uint32_t *dst, int dst_stride) { // the device screen
    finish_previous(); // make sure the last frame is complete and shown
    // Through the uncached VRAM mirror, so we read what the GPU wrote.
    const uint32_t *vram = (const uint32_t *)(0x44000000 + (uintptr_t)disp_buf);
    for (int y = 0; y < PLAT_SCREEN_H; y++)
        for (int x = 0; x < PLAT_SCREEN_W; x++)
            dst[y * dst_stride + x] = vram[y * BUF_W + x] | 0xFF000000;
}

void plat_fill_rect(int x, int y, int w, int h, unsigned argb) {
    if (!list_room(64)) return;
    ColorVertex *v = sceGuGetMemory(2 * sizeof(ColorVertex));
    unsigned col = argb_to_abgr(argb);
    int x0 = (int)(x * tf_scale + tf_x), y0 = (int)(y * tf_scale + tf_y);
    int x1 = (int)((x + w) * tf_scale + tf_x + 0.5f), y1 = (int)((y + h) * tf_scale + tf_y + 0.5f);
    v[0] = (ColorVertex){ col, x0, y0, 0 };
    v[1] = (ColorVertex){ col, x1, y1, 0 };
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, v);
}

void plat_clip(int x, int y, int w, int h) {
    int x1 = (int)((x + w) * tf_scale + tf_x + 0.5f), y1 = (int)((y + h) * tf_scale + tf_y + 0.5f);
    x = (int)(x * tf_scale + tf_x + 0.5f);
    y = (int)(y * tf_scale + tf_y + 0.5f);
    w = x1 - x;
    h = y1 - y;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > PLAT_SCREEN_W) w = PLAT_SCREEN_W - x;
    if (y + h > PLAT_SCREEN_H) h = PLAT_SCREEN_H - y;
    if (w <= 0 || h <= 0) { x = y = 0; w = h = 0; }
    sceGuScissor(x, y, w, h);
}

void plat_clip_reset(void) {
    sceGuScissor(0, 0, PLAT_SCREEN_W, PLAT_SCREEN_H);
}

static int tex_bytes(PlatTexture *t) { return t->stride * t->h * (t->px ? 4 : 2); }
static void *tex_mem(PlatTexture *t) { return t->px ? (void *)t->px : (void *)t->px16; }

// --- Texture memory --------------------------------------------------------
// Big images need one unbroken block (a 960x1152 animation sheet: 4.4 MB).
// After a while the heap can have plenty free but only in smaller pieces.
// Then, between frames, texture pixels are moved down into free space below
// them, which merges the free pieces higher up, and the allocation is tried
// again. (Textures are only reached through their PlatTexture, so moving
// their pixels is safe once the GPU has finished with them.)
static PlatTexture *live_textures;

static void tex_link(PlatTexture *t) {
    t->prev = NULL;
    t->next = live_textures;
    if (live_textures) live_textures->prev = t;
    live_textures = t;
}

static void tex_unlink(PlatTexture *t) {
    if (t->prev) t->prev->next = t->next;
    else if (live_textures == t) live_textures = t->next;
    if (t->next) t->next->prev = t->prev;
    t->prev = t->next = NULL;
}

static size_t tex_size(PlatTexture *t) { return (size_t)t->stride * t->h * (t->px ? 4 : 2); }

static int by_address_desc(const void *a, const void *b) {
    uintptr_t x = (uintptr_t)tex_mem(*(PlatTexture *const *)a), y = (uintptr_t)tex_mem(*(PlatTexture *const *)b);
    return x < y ? 1 : x > y ? -1 : 0;
}

static int compact_textures(void) {
    if (in_frame) return 0; // the frame being built points at the current addresses
    if (gpu_pending) sceGuSync(0, 0);
    free_deferred();
    static PlatTexture *list[2048];
    int n = 0;
    for (PlatTexture *t = live_textures; t && n < 2048; t = t->next) list[n++] = t;
    qsort(list, n, sizeof *list, by_address_desc); // highest first: frees the top of the heap
    int moved = 0;
    for (int i = 0; i < n; i++) {
        PlatTexture *t = list[i];
        void *old = tex_mem(t);
        if (in_arena(old)) continue; // the region has its own compaction
        size_t size = tex_size(t);
        void *q = memalign(16, size);
        if (!q) continue;
        if ((uintptr_t)q < (uintptr_t)old) {
            memcpy(q, old, size);
            free(old);
            if (t->px) t->px = q; else t->px16 = q;
            t->dirty = 1; // written back from the CPU cache before the GPU reads it
            moved++;
        } else {
            free(q);
        }
    }
    struct mallinfo mi = mallinfo();
    printf("[memory] compacted: moved %d of %d textures, free in heap %d KB\n", moved, n, mi.fordblks / 1024);
    return moved;
}

// --- Big-texture region ----------------------------------------------------
// Moving textures around in the shared heap isn't always enough: the Ruby
// side's objects sit between them too. So big textures (from ARENA_MIN up)
// get a region of their own, reserved at startup, where nothing else lives:
// when it has enough room but not in one piece, its textures are slid down
// to close the gaps. If it's full, the shared heap is used as before.
#define ARENA_BYTES (14 * 1024 * 1024)
#define ARENA_MIN (256 * 1024)
#define ARENA_MAX_BLOCKS 512
typedef struct { uint8_t *p; size_t size; PlatTexture *owner; } ArenaBlock;
static uint8_t *arena;
static size_t arena_size;
static ArenaBlock blocks[ARENA_MAX_BLOCKS]; // in address order
static int nblocks;

static void arena_init(void) {
    for (size_t size = ARENA_BYTES; size >= 4 * 1024 * 1024 && !arena; size -= 2 * 1024 * 1024) {
        arena = memalign(64, size);
        if (arena) arena_size = size;
    }
    printf("[memory] big-texture region: %u KB\n", (unsigned)(arena_size / 1024));
}

static int in_arena(const void *p) {
    return arena && (const uint8_t *)p >= arena && (const uint8_t *)p < arena + arena_size;
}

static void arena_move(ArenaBlock *b, uint8_t *to) {
    if (b->p == to) return;
    memmove(to, b->p, b->size);
    PlatTexture *t = b->owner;
    if (t) {
        if ((uint8_t *)t->px == b->p) t->px = (uint32_t *)to;
        else if ((uint8_t *)t->px16 == b->p) t->px16 = (uint16_t *)to;
        t->dirty = 1; // written back from the CPU cache before the GPU reads it
    }
    b->p = to;
}

// Slides textures together until there's a gap of `need` bytes, from the
// region's start (down) or its end (up), whichever moves fewer bytes: sliding
// everything moved up to 14 MB (~140 ms on a PSP) for one new image.
static void arena_make_room(size_t need) {
    long cost_down = -1, cost_up = -1;
    int stop_down = -1, stop_up = -1;
    { // simulate: down from the start
        uint8_t *cursor = arena;
        long moved = 0;
        for (int i = 0; i < nblocks; i++) {
            if (blocks[i].p != cursor) moved += (long)blocks[i].size;
            cursor += blocks[i].size;
            uint8_t *next = i + 1 < nblocks ? blocks[i + 1].p : arena + arena_size;
            if ((size_t)(next - cursor) >= need) { cost_down = moved; stop_down = i; break; }
        }
    }
    { // simulate: up from the end
        uint8_t *cursor = arena + arena_size;
        long moved = 0;
        for (int i = nblocks - 1; i >= 0; i--) {
            cursor -= blocks[i].size;
            if (blocks[i].p != cursor) moved += (long)blocks[i].size;
            uint8_t *prev = i > 0 ? blocks[i - 1].p + blocks[i - 1].size : arena;
            if ((size_t)(cursor - prev) >= need) { cost_up = moved; stop_up = i; break; }
        }
    }
    if (cost_down >= 0 && (cost_up < 0 || cost_down <= cost_up)) {
        uint8_t *cursor = arena;
        for (int i = 0; i <= stop_down; i++) { arena_move(&blocks[i], cursor); cursor += blocks[i].size; }
    } else if (cost_up >= 0) {
        uint8_t *cursor = arena + arena_size;
        for (int i = nblocks - 1; i >= stop_up; i--) { cursor -= blocks[i].size; arena_move(&blocks[i], cursor); }
    }
}

static void *arena_alloc(size_t size, PlatTexture *owner) {
    if (!arena || nblocks >= ARENA_MAX_BLOCKS) return NULL;
    size = (size + 63) & ~(size_t)63;
    for (int attempt = 0; attempt < 2; attempt++) {
        uint8_t *end = arena;
        size_t used = 0;
        for (int i = 0; i <= nblocks; i++) {
            uint8_t *next = i < nblocks ? blocks[i].p : arena + arena_size;
            if ((size_t)(next - end) >= size) { // a gap that fits
                memmove(&blocks[i + 1], &blocks[i], (size_t)(nblocks - i) * sizeof *blocks);
                blocks[i] = (ArenaBlock){ end, size, owner };
                nblocks++;
                return end;
            }
            if (i < nblocks) { end = blocks[i].p + blocks[i].size; used += blocks[i].size; }
        }
        // Enough room in total but not in one piece: close the gaps (only
        // between frames, once the GPU is done with the textures).
        if (attempt || arena_size - used < size || in_frame) return NULL;
        if (gpu_pending) sceGuSync(0, 0);
        free_deferred();
        arena_make_room(size);
        printf("[memory] big-texture region compacted\n");
    }
    return NULL;
}

void plat_sleep_us(unsigned long us) { sceKernelDelayThread((SceUInt)us); }

long plat_reserved_free(void) {
    long used = 0;
    for (int i = 0; i < nblocks; i++) used += (long)blocks[i].size;
    return arena ? (long)arena_size - used : 0;
}

void *plat_temp_alloc(size_t size) {
    void *p = malloc(size);
    if (!p && size >= ARENA_MIN && !in_frame) p = arena_alloc(size, NULL); // (no owner: nothing points at it)
    return p;
}

static void arena_free(void *p);
void plat_temp_free(void *p) {
    if (!p) return;
    if (in_arena(p)) arena_free(p);
    else free(p);
}

static void arena_free(void *p) {
    for (int i = 0; i < nblocks; i++)
        if (blocks[i].p == p) {
            memmove(&blocks[i], &blocks[i + 1], (size_t)(nblocks - i - 1) * sizeof *blocks);
            nblocks--;
            return;
        }
}

// The owner no longer uses this block (it's waiting to be freed).
static void arena_disown(void *p) {
    for (int i = 0; i < nblocks; i++)
        if (blocks[i].p == p) blocks[i].owner = NULL;
}

static void tex_free(void *p) {
    if (!p) return;
    if (in_arena(p)) arena_free(p);
    else free(p);
}

// Texture pixel memory: big ones in the region, others (or when it's full)
// in the heap, compacting if needed.
int (*plat_reserve_pressure)(void);
int plat_tex_in_reserve(PlatTexture *t) { return in_arena(tex_mem(t)); }

static void *tex_alloc(size_t size, PlatTexture *owner) {
    void *p = size >= ARENA_MIN ? arena_alloc(size, owner) : NULL;
    // full: drop kept (disposed) images there first, rather than use the heap
    while (!p && size >= ARENA_MIN && !in_frame && plat_reserve_pressure && plat_reserve_pressure()) {
        if (gpu_pending) sceGuSync(0, 0);
        free_deferred();
        p = arena_alloc(size, owner);
    }
    if (!p) p = memalign(16, size);
    for (int pass = 0; !p && pass < 3 && compact_textures() > 0; pass++) p = memalign(16, size);
    return p;
}

// --- Swizzling ----------------------------------------------------------------
// The GE reads textures several times faster in its "swizzled" layout (blocks
// of 16 bytes x 8 rows stored one after the other) than in plain rows, and on
// the PSP drawing time is mostly texture reading (a full-screen layer cost
// ~4.5 ms). Textures the CPU hasn't touched for a while are swizzled in place
// at the start of a frame (the GE is idle then); any CPU access swaps them
// back first (plat_tex_pixels*). Needs a height that's a multiple of 8.
#define SWZ_IDLE_FRAMES 30
#define SWZ_QUEUE 32
static PlatTexture *swz_queue[SWZ_QUEUE];
static int swz_queued;

static void swizzle(PlatTexture *t, int to) {
    int rb = t->stride * (t->px ? 4 : 2); // bytes per row (a multiple of 16)
    uint8_t *mem = tex_mem(t);
    uint8_t *tmp = malloc((size_t)rb * 8);
    if (!tmp) return;
    int blocks = rb / 16;
    for (int r = 0; r < t->h / 8; r++) {
        uint8_t *row = mem + (size_t)r * rb * 8;
        memcpy(tmp, row, (size_t)rb * 8);
        for (int b = 0; b < blocks; b++)
            for (int j = 0; j < 8; j++) {
                if (to) memcpy(row + (b * 8 + j) * 16, tmp + j * rb + b * 16, 16);
                else memcpy(row + j * rb + b * 16, tmp + (b * 8 + j) * 16, 16);
            }
    }
    free(tmp);
    t->swz = to;
    t->dirty = 1; // (written through the cache: push to RAM before the GE reads it)
}

static void swz_unqueue(PlatTexture *t) {
    if (!t->want_swz) return;
    for (int i = 0; i < swz_queued; i++)
        if (swz_queue[i] == t) { swz_queue[i] = swz_queue[--swz_queued]; break; }
    t->want_swz = 0;
}

// Drawn and idle: worth swizzling (done at the next frame start).
static void swz_consider(PlatTexture *t) {
    if (t->swz || t->want_swz || (t->h & 7) || swz_queued >= SWZ_QUEUE) return;
    if (plat_frames - t->cpu_frame < SWZ_IDLE_FRAMES) return;
    t->want_swz = 1;
    swz_queue[swz_queued++] = t;
}

static void swz_run_queue(void) { // (GE idle)
    long budget = 2 * 1024 * 1024; // bytes per frame (~a few ms of copying)
    while (swz_queued > 0 && budget > 0) {
        PlatTexture *t = swz_queue[--swz_queued];
        t->want_swz = 0;
        if (t->swz || plat_frames - t->cpu_frame < SWZ_IDLE_FRAMES) continue;
        swizzle(t, 1);
        budget -= tex_bytes(t);
    }
}

// --- VRAM copies -------------------------------------------------------------
// The GE reads VRAM over its own bus, much faster than main RAM (which the CPU
// is using at the same time). The ~960 KB of VRAM after the two framebuffers
// holds copies of swizzled textures drawn in the last frame, made at frame
// start (GE idle); ones not drawn for a while make room. Any CPU access drops
// the copy (cpu_access), so it never goes stale.
#define VRAM_FIRST (2 * BUF_W * PLAT_SCREEN_H * 4)
#define VRAM_END (2 * 1024 * 1024)
#define VRAM_SLOTS 48
#define VRAM_IDLE 30
static struct { int off, size; PlatTexture *t; } vslots[VRAM_SLOTS];
static int nvslots;
static PlatTexture *vram_want[32];
static int nvram_want;

static void vram_drop(PlatTexture *t) {
    if (!t->vram) return;
    for (int i = 0; i < nvslots; i++)
        if (vslots[i].t == t) { vslots[i] = vslots[--nvslots]; break; }
    t->vram = 0;
}

static int vram_alloc(int size) { // first fit between the used blocks; 0 = no room
    size = (size + 63) & ~63;
    int at = VRAM_FIRST;
    for (;;) {
        int clash = -1;
        for (int i = 0; i < nvslots; i++)
            if (at < vslots[i].off + vslots[i].size && vslots[i].off < at + size) { clash = i; break; }
        if (clash < 0) return at + size <= VRAM_END ? at : 0;
        at = (vslots[clash].off + vslots[clash].size + 63) & ~63;
        if (at + size > VRAM_END) return 0;
    }
}

static void vram_note_drawn(PlatTexture *t) {
    t->drawn_frame = plat_frames;
    if (!t->vram && t->swz && nvram_want < 32 && tex_bytes(t) <= VRAM_END - VRAM_FIRST) {
        for (int i = 0; i < nvram_want; i++) if (vram_want[i] == t) return;
        vram_want[nvram_want++] = t;
    }
}

static void vram_run(void) { // (GE idle)
    long budget = 1024 * 1024; // bytes copied per frame
    for (int w = 0; w < nvram_want && budget > 0; w++) {
        PlatTexture *t = vram_want[w];
        if (!t || t->vram || !t->swz) continue;
        int size = tex_bytes(t), at = vram_alloc(size);
        while (!at) { // make room: the longest-undrawn idle copy goes
            int victim = -1;
            for (int i = 0; i < nvslots; i++)
                if (plat_frames - vslots[i].t->drawn_frame > VRAM_IDLE &&
                    (victim < 0 || vslots[i].t->drawn_frame < vslots[victim].t->drawn_frame)) victim = i;
            if (victim < 0) break;
            vram_drop(vslots[victim].t);
            at = vram_alloc(size);
        }
        if (!at || nvslots >= VRAM_SLOTS) continue;
        memcpy((void *)(0x44000000 + at), tex_mem(t), (size_t)size); // (uncached mirror: straight to VRAM)
        vslots[nvslots].off = at;
        vslots[nvslots].size = (size + 63) & ~63;
        vslots[nvslots].t = t;
        nvslots++;
        t->vram = at;
        budget -= size;
    }
    nvram_want = 0;
    sceGuTexFlush(); // (the GE's texture cache may hold the RAM copies' lines)
}

// Where the GE should read a texture from.
static const void *tex_gpu(PlatTexture *t) { return t->vram ? (const void *)(0x04000000 + t->vram) : tex_mem(t); }

// Before the CPU reads or writes the pixels.
static void cpu_access(PlatTexture *t) {
    t->cpu_frame = plat_frames;
    vram_drop(t);
    swz_unqueue(t);
    if (t->swz) {
        if (gpu_pending && !in_frame) sceGuSync(0, 0); // (the last frame may still be reading it)
        swizzle(t, 0);
    }
}

static int next_uncleared;
void plat_tex_next_uncleared(void) { next_uncleared = 1; }

PlatTexture *plat_tex_create16(int w, int h) {
    int uncleared = next_uncleared;
    next_uncleared = 0;
    PlatTexture *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    t->w = w;
    t->h = h;
    t->stride = (w + 15) & ~15;
    size_t size = (size_t)t->stride * h * 2;
    t->px16 = tex_alloc(size, t);
    if (!t->px16) {
        free(t);
        return NULL;
    }
    if (!uncleared) memset(t->px16, 0, size);
    t->dirty = 1;
    tex_link(t);
    return t;
}

int plat_tex_is16(PlatTexture *t) { return t->px == NULL; }

uint16_t *plat_tex_pixels16(PlatTexture *t, int *stride) {
    cpu_access(t);
    if (stride) *stride = t->stride;
    return t->px16;
}

PlatTexture *plat_tex_create(int w, int h) {
    int uncleared = next_uncleared;
    next_uncleared = 0;
    PlatTexture *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    t->w = w;
    t->h = h;
    t->stride = (w + 15) & ~15; // GU buffer widths must be a multiple of a few pixels
    size_t size = (size_t)t->stride * h * 4;
    t->px = tex_alloc(size, t);
    if (!t->px) {
        free(t);
        return NULL;
    }
    if (!uncleared) memset(t->px, 0, size);
    t->dirty = 1;
    t->version = 0;
    tex_link(t);
    return t;
}

// The GPU may still read a texture from the frame being built or drawn, and
// waiting for it (sceGuSync) mid-frame would deadlock. So textures are freed
// later, once the GPU has finished (free_deferred), not immediately.
typedef struct Deferred { struct Deferred *next; void *px; PlatTexture *t; } Deferred;
static Deferred *deferred_list;

static void free_deferred(void) {
    while (deferred_list) {
        Deferred *d = deferred_list;
        deferred_list = d->next;
        tex_free(d->px);
        free(d->t); // NULL for a converted texture's old 16-bit pixels
        free(d);
    }
}

void plat_tex_destroy(PlatTexture *t) {
    if (!t) return;
    swz_unqueue(t);
    vram_drop(t);
    for (int i = 0; i < nvram_want; i++) if (vram_want[i] == t) vram_want[i] = NULL;
    tex_unlink(t);
    Deferred *d = malloc(sizeof *d);
    if (!d) { // can't queue it: only safe to free right away between frames
        if (!in_frame) { sceGuSync(0, 0); tex_free(tex_mem(t)); free(t); }
        return;
    }
    if (in_arena(tex_mem(t))) arena_disown(tex_mem(t));
    *d = (Deferred){ deferred_list, tex_mem(t), t };
    deferred_list = d;
}

void plat_collect(void) {
    if (in_frame) return; // can't wait for the GPU while building a frame
    if (gpu_pending) sceGuSync(0, 0);
    free_deferred();
}

uint32_t *plat_tex_pixels(PlatTexture *t, int *stride) {
    cpu_access(t);
    if (!t->px) { // 16-bit: convert to 32-bit for CPU drawing
        uint32_t *px = tex_alloc((size_t)t->stride * t->h * 4, t);
        if (px) {
            if (in_arena(t->px16)) arena_disown(t->px16);
            for (long i = 0; i < (long)t->stride * t->h; i++) px[i] = plat_px_from16(t->px16[i]);
            Deferred *d = malloc(sizeof *d); // the GPU may still read the old pixels
            if (d) {
                *d = (Deferred){ deferred_list, t->px16, NULL };
                deferred_list = d;
            }
            t->px = px;
            t->px16 = NULL;
            t->dirty = 1;
        }
    }
    if (stride) *stride = t->stride;
    return t->px;
}

static unsigned long tex_clock;

void plat_tex_dirty(PlatTexture *t) {
    t->cpu_frame = plat_frames;
    t->dirty = 1;
    t->version = ++tex_clock;
}

int plat_tex_is_dirty_since(PlatTexture *t, PlatTexture *since) { return t->version > since->version; }

static void set_blend(int blend) {
    switch (blend) {
    case PLAT_BLEND_ADD: // dst + src*a
        sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_FIX, 0, 0xFFFFFFFF);
        break;
    case PLAT_BLEND_SUB: // dst - src*a
        sceGuBlendFunc(GU_REVERSE_SUBTRACT, GU_SRC_ALPHA, GU_FIX, 0, 0xFFFFFFFF);
        break;
    default:
        sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    }
}

// The GU can only sample textures up to 512x512, and is fastest with narrow
// draws, so the source is drawn in slices of at most 64x512 pixels. Each slice
// points the GU at the slice's own corner of the pixel buffer.
#define SLICE_W 64
#define SLICE_H 512

void plat_draw_tex(PlatTexture *t, const PlatDraw *d) {
    if (d->sw <= 0 || d->sh <= 0 || d->alpha == 0) return;
    int slices = ((d->sw + SLICE_W - 1) / SLICE_W) * ((d->sh + SLICE_H - 1) / SLICE_H);
    if (!list_room(256 + slices * 64)) return;
    plat_draw_count++;
    if (t->dirty) {
        // Pixels were written through the CPU cache; push them to RAM where the GPU reads.
        sceKernelDcacheWritebackRange(tex_mem(t), tex_bytes(t));
        sceGuTexFlush();
        t->dirty = 0;
    }

    swz_consider(t);
    vram_note_drawn(t);
    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexMode(t->px ? GU_PSM_8888 : GU_PSM_5551, 0, 0, t->swz);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuColor(((unsigned)d->alpha << 24) | 0xFFFFFF);
    set_blend(d->blend);

    // Destination through the transform; smooth filtering when not 1:1.
    float ddx = d->dx * tf_scale + tf_x, ddy = d->dy * tf_scale + tf_y;
    float ddw = d->dw * tf_scale, ddh = d->dh * tf_scale;
    int one_to_one = ddw == d->sw && ddh == d->sh;
    sceGuTexFilter(one_to_one ? GU_NEAREST : GU_LINEAR, one_to_one ? GU_NEAREST : GU_LINEAR);

    float scale_x = ddw / d->sw, scale_y = ddh / d->sh;
    // A tint is a second pass in the tint colour (texture "blend" mode with
    // both colours set to it gives that colour, with the texture's alpha
    // times the tint strength): the image blended towards the colour.
    int tint_a = (int)(d->tint >> 24) * d->alpha / 255;
    int passes = tint_a > 0 && d->blend == PLAT_BLEND_NORMAL && list_room(256 + slices * 128) ? 2 : 1;
    for (int pass = 0; pass < passes; pass++) {
    if (pass == 1) {
        unsigned c = argb_to_abgr(d->tint) & 0xFFFFFF;
        sceGuTexFunc(GU_TFX_BLEND, GU_TCC_RGBA);
        sceGuTexEnvColor(c);
        sceGuColor(((unsigned)tint_a << 24) | c);
    }
    // (swizzled: a slice starts on a multiple of 8 rows, so up to 7 rows more)
    int slice_h = t->swz ? SLICE_H - 8 : SLICE_H;
    for (int y0 = 0; y0 < d->sh; y0 += slice_h) {
        int sh = d->sh - y0 < slice_h ? d->sh - y0 : slice_h;
        float dy0 = ddy + y0 * scale_y, dy1 = dy0 + sh * scale_y;
        for (int x0 = 0; x0 < d->sw; x0 += SLICE_W) {
            int sw = d->sw - x0 < SLICE_W ? d->sw - x0 : SLICE_W;
            int tx = d->sx + x0, ty = d->sy + y0;
            // Texture addresses must be 16-byte aligned (4 pixels at 32-bit, 8 at 16-bit);
            // swizzled ones must also start a block row (8 rows).
            int bx = t->px ? tx & ~3 : tx & ~7;
            int by = t->swz ? ty & ~7 : ty;
            int bpp = t->px ? 4 : 2;
            const uint8_t *mem = tex_gpu(t);
            const void *base = t->swz ? (const void *)(mem + (size_t)by * t->stride * bpp + (size_t)(bx * bpp / 16) * 128)
                                      : (const void *)(mem + ((size_t)by * t->stride + bx) * bpp);
            sceGuTexImage(0, 128, SLICE_H, t->stride, base);
            float vo = (float)(ty - by);

            float u0 = (float)(tx - bx), u1 = u0 + sw;
            float dx0, dx1;
            if (!d->mirror) {
                dx0 = ddx + x0 * scale_x;
                dx1 = dx0 + sw * scale_x;
            } else {
                // Slices run right-to-left on screen and sample backwards.
                dx1 = ddx + ddw - x0 * scale_x;
                dx0 = dx1 - sw * scale_x;
                float tmp = u0; u0 = u1; u1 = tmp;
            }

            TexVertex *v = sceGuGetMemory(2 * sizeof(TexVertex));
            v[0] = (TexVertex){ u0, vo, dx0, dy0, 0 };
            v[1] = (TexVertex){ u1, vo + sh, dx1, dy1, 0 };
            sceGuDrawArray(GU_SPRITES, GU_TEXTURE_32BITF | GU_VERTEX_32BITF | GU_TRANSFORM_2D,
                           2, 0, v);
        }
    }
    }

    sceGuDisable(GU_TEXTURE_2D);
    set_blend(PLAT_BLEND_NORMAL);
}

void plat_draw_batch(PlatTexture *t, const PlatQuad *q, int n, unsigned char alpha, unsigned char blend, int ox, int oy) {
    if (n <= 0 || alpha == 0) return;
    if (!list_room(256 + n * 48)) return;
    plat_draw_count++;
    if (t->w > 512 || t->h > 512 || tf_scale != 1.0f) { // not bindable / scaled: fall back
        for (int i = 0; i < n; i++) {
            PlatDraw d = { q[i].sx, q[i].sy, q[i].w, q[i].h, q[i].dx + ox, q[i].dy + oy, q[i].w, q[i].h, alpha, blend, 0 };
            plat_draw_tex(t, &d);
        }
        return;
    }
    if (t->dirty) {
        sceKernelDcacheWritebackRange(tex_mem(t), tex_bytes(t));
        sceGuTexFlush();
        t->dirty = 0;
    }
    sceGuEnable(GU_TEXTURE_2D);
    swz_consider(t);
    vram_note_drawn(t);
    sceGuTexMode(t->px ? GU_PSM_8888 : GU_PSM_5551, 0, 0, t->swz);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexFilter(GU_NEAREST, GU_NEAREST);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuTexImage(0, 512, 512, t->stride, tex_gpu(t));
    sceGuColor(((unsigned)alpha << 24) | 0xFFFFFF);
    set_blend(blend);
    // One GU_SPRITES draw per chunk of quads (2 vertices each).
    const int chunk = 256;
    for (int base = 0; base < n; base += chunk) {
        int m = n - base < chunk ? n - base : chunk;
        TexVertex *v = sceGuGetMemory(2 * m * sizeof(TexVertex));
        for (int i = 0; i < m; i++) {
            const PlatQuad *p = &q[base + i];
            float x = p->dx + ox + tf_x, y = p->dy + oy + tf_y;
            v[2 * i] = (TexVertex){ p->sx, p->sy, x, y, 0 };
            v[2 * i + 1] = (TexVertex){ p->sx + p->w, p->sy + p->h, x + p->w, y + p->h, 0 };
        }
        sceGuDrawArray(GU_SPRITES, GU_TEXTURE_32BITF | GU_VERTEX_32BITF | GU_TRANSFORM_2D, 2 * m, 0, v);
    }
    sceGuDisable(GU_TEXTURE_2D);
    set_blend(PLAT_BLEND_NORMAL);
}
