// PSP implementation of platform.h, drawing with the GU.
#include "platform.h"

#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <pspctrl.h>

PSP_MODULE_INFO("RGSS PSP", PSP_MODULE_USER, 0, 1);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);
PSP_HEAP_SIZE_KB(-1024); // give the heap all free RAM except 1 MB

#define BUF_W 512 // the PSP framebuffer is 512 pixels wide in memory

static unsigned int __attribute__((aligned(16))) gu_list[0x10000];
static volatile int running = 1;
static unsigned buttons;

typedef struct { unsigned int color; short x, y, z; } ColorVertex;

static int exit_callback(int arg1, int arg2, void *common) {
    running = 0;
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

int plat_init(void) {
    int thid = sceKernelCreateThread("cb", callback_thread, 0x11, 0xFA0, 0, 0);
    if (thid >= 0) sceKernelStartThread(thid, 0, 0);

    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);

    // VRAM layout: two 32-bit colour buffers (draw + display), no depth buffer.
    void *fbp0 = (void *)0;
    void *fbp1 = (void *)(BUF_W * PLAT_SCREEN_H * 4);

    sceGuInit();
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
    return 0;
}

void plat_shutdown(void) {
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
    sceCtrlReadBufferPositive(&pad, 1);
    buttons = 0;
    for (unsigned i = 0; i < sizeof map / sizeof map[0]; i++)
        if (pad.Buttons & map[i].psp) buttons |= map[i].plat;
}

unsigned plat_buttons(void) { return buttons; }

void plat_begin_frame(unsigned clear_argb) {
    sceGuStart(GU_DIRECT, gu_list);
    sceGuClearColor(argb_to_abgr(clear_argb));
    sceGuClear(GU_COLOR_BUFFER_BIT);
    sceGuDisable(GU_TEXTURE_2D);
}

void plat_end_frame(void) {
    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuSwapBuffers();
}

void plat_fill_rect(int x, int y, int w, int h, unsigned argb) {
    ColorVertex *v = sceGuGetMemory(2 * sizeof(ColorVertex));
    unsigned col = argb_to_abgr(argb);
    v[0] = (ColorVertex){ col, x, y, 0 };
    v[1] = (ColorVertex){ col, x + w, y + h, 0 };
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, v);
}
