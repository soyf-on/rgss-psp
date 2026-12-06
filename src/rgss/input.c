// Input: RGSS3's button state API (press?/trigger?/repeat?/dir4/dir8).
// RGSS buttons are symbols like :C (confirm) and :B (cancel); here each one is
// mapped to PSP buttons.
#include "rgss.h"

#include <stdio.h>
#include <string.h>

enum { K_DOWN, K_LEFT, K_RIGHT, K_UP, K_A, K_B, K_C, K_X, K_Y, K_Z, K_L, K_R,
       K_SHIFT, K_CTRL, K_ALT, K_F5, K_F6, K_F7, K_F8, K_F9, K_COUNT };

static const char *key_names[K_COUNT] = {
    "DOWN", "LEFT", "RIGHT", "UP", "A", "B", "C", "X", "Y", "Z", "L", "R",
    "SHIFT", "CTRL", "ALT", "F5", "F6", "F7", "F8", "F9",
};

// PSP buttons for each RGSS button. Circle confirms (the Japanese
// convention). TODO: option for cross-confirm.
static const unsigned key_map[K_COUNT] = {
    [K_DOWN] = PLAT_BTN_DOWN, [K_LEFT] = PLAT_BTN_LEFT,
    [K_RIGHT] = PLAT_BTN_RIGHT, [K_UP] = PLAT_BTN_UP,
    [K_A] = PLAT_BTN_SQUARE,                     // dash
    [K_B] = PLAT_BTN_CROSS | PLAT_BTN_TRIANGLE,  // cancel / menu
    [K_C] = PLAT_BTN_CIRCLE,                     // confirm
    [K_X] = PLAT_BTN_SELECT, [K_Y] = 0, [K_Z] = PLAT_BTN_START,
    [K_L] = PLAT_BTN_LTRIGGER, [K_R] = PLAT_BTN_RTRIGGER,
    [K_SHIFT] = PLAT_BTN_SQUARE,
};

static mrb_sym key_syms[K_COUNT];
static int held_frames[K_COUNT]; // 0 = not held, 1 = pressed this frame, ...
static int dir_order[4];         // frame each direction was pressed, for dir4/dir8 priority
static int tick;

// Developer option: rgss_input.txt in the game folder scripts button presses
// for automated tests, one per line: "<frame> <RGSS button> [frames held]",
// e.g. "200 C" presses confirm on the 200th Input.update; STICK_UP and
// STICK_DOWN push the analog stick all the way.
#define MAX_SCRIPTED 2048
static struct { int frame, key, len; } scripted[MAX_SCRIPTED];
static int nscripted;
enum { S_STICK_UP = K_COUNT, S_STICK_DOWN, S_COUNT };

static void load_scripted_input(void) {
    FILE *f = fopen("rgss_input.txt", "r");
    if (!f) return;
    char name[16];
    int frame, len;
    char line[64];
    while (nscripted < MAX_SCRIPTED && fgets(line, sizeof line, f)) {
        len = 3;
        if (sscanf(line, "%d %15s %d", &frame, name, &len) < 2) continue;
        for (int k = 0; k < K_COUNT; k++)
            if (!strcmp(name, key_names[k])) scripted[nscripted++] = (typeof(scripted[0])){ frame, k, len };
        if (!strcmp(name, "STICK_UP")) scripted[nscripted++] = (typeof(scripted[0])){ frame, S_STICK_UP, len };
        if (!strcmp(name, "STICK_DOWN")) scripted[nscripted++] = (typeof(scripted[0])){ frame, S_STICK_DOWN, len };
    }
    fclose(f);
}

// Repeat timing: fires on press, then after 24 frames, then every 6 frames.
#define REPEAT_DELAY 24
#define REPEAT_INTERVAL 6

static mrb_value input_update(mrb_state *mrb, mrb_value self) {
    unsigned b = plat_buttons();
    tick++;
    int forced[S_COUNT] = { 0 };
    for (int i = 0; i < nscripted; i++)
        if (tick >= scripted[i].frame && tick < scripted[i].frame + scripted[i].len) forced[scripted[i].key] = 1;
    for (int k = 0; k < K_COUNT; k++) {
        if (forced[k] || (key_map[k] && (b & key_map[k]))) {
            if (held_frames[k]++ == 0 && k <= K_UP) dir_order[k] = tick;
        } else {
            held_frames[k] = 0;
        }
    }
    int stick = plat_stick_y();
    if (forced[S_STICK_UP]) stick = -127;
    if (forced[S_STICK_DOWN]) stick = 127;
    rgss_cg_scroll(stick);
    return mrb_nil_value();
}

// Accepts :C, Input::C (also a symbol in RGSS3), or the legacy integer codes.
static int key_from_arg(mrb_state *mrb) {
    mrb_value v;
    mrb_get_args(mrb, "o", &v);
    if (mrb_symbol_p(v)) {
        mrb_sym s = mrb_symbol(v);
        for (int k = 0; k < K_COUNT; k++)
            if (key_syms[k] == s) return k;
        return -1;
    }
    if (mrb_integer_p(v)) {
        // RGSS1/2 numeric codes: 2/4/6/8 directions, 11+ buttons.
        static const int legacy[] = { [2] = K_DOWN, [4] = K_LEFT, [6] = K_RIGHT, [8] = K_UP,
                                      [11] = K_A, [12] = K_B, [13] = K_C, [14] = K_X, [15] = K_Y,
                                      [16] = K_Z, [17] = K_L, [18] = K_R };
        mrb_int i = mrb_integer(v);
        if (i >= 0 && i < (mrb_int)(sizeof legacy / sizeof legacy[0]) && (legacy[i] || i == 2))
            return legacy[i];
    }
    return -1;
}

static mrb_value input_press(mrb_state *mrb, mrb_value self) {
    int k = key_from_arg(mrb);
    return mrb_bool_value(k >= 0 && held_frames[k] > 0);
}

static mrb_value input_trigger(mrb_state *mrb, mrb_value self) {
    int k = key_from_arg(mrb);
    return mrb_bool_value(k >= 0 && held_frames[k] == 1);
}

static mrb_value input_repeat(mrb_state *mrb, mrb_value self) {
    int k = key_from_arg(mrb);
    if (k < 0) return mrb_false_value();
    int f = held_frames[k];
    return mrb_bool_value(f == 1 || (f > REPEAT_DELAY && (f - REPEAT_DELAY - 1) % REPEAT_INTERVAL == 0));
}

// Numpad-style directions: 2 down, 4 left, 6 right, 8 up, 0 none.
static mrb_value input_dir4(mrb_state *mrb, mrb_value self) {
    static const int numpad[4] = { 2, 4, 6, 8 };
    int best = -1;
    for (int k = K_DOWN; k <= K_UP; k++)
        if (held_frames[k] && (best < 0 || dir_order[k] > dir_order[best])) best = k;
    return mrb_fixnum_value(best < 0 ? 0 : numpad[best]);
}

static mrb_value input_dir8(mrb_state *mrb, mrb_value self) {
    int dx = (held_frames[K_RIGHT] > 0) - (held_frames[K_LEFT] > 0);
    int dy = (held_frames[K_DOWN] > 0) - (held_frames[K_UP] > 0);
    static const int grid[3][3] = { { 7, 8, 9 }, { 4, 0, 6 }, { 1, 2, 3 } };
    return mrb_fixnum_value(grid[dy + 1][dx + 1]);
}

void rgss_init_input(mrb_state *mrb) {
    struct RClass *m = mrb_define_module(mrb, "Input");
    for (int k = 0; k < K_COUNT; k++) {
        key_syms[k] = mrb_intern_cstr(mrb, key_names[k]);
        mrb_define_const(mrb, m, key_names[k], mrb_symbol_value(key_syms[k]));
    }
    memset(held_frames, 0, sizeof held_frames);
    load_scripted_input();
    mrb_define_module_function(mrb, m, "update", input_update, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "press?", input_press, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "trigger?", input_trigger, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "repeat?", input_repeat, MRB_ARGS_REQ(1));
    mrb_define_module_function(mrb, m, "dir4", input_dir4, MRB_ARGS_NONE());
    mrb_define_module_function(mrb, m, "dir8", input_dir8, MRB_ARGS_NONE());
}
