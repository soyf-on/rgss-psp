// Pieces the boot code (ruby/boot.rb) needs from C: zlib inflate for the
// compressed scripts, and running a script's source at the top level.
#include "rgss.h"
#include <stdio.h>
#include <string.h>
#include <mruby/proc.h>
#include <mruby/irep.h>
#include <mruby/dump.h>

#include <mruby/compile.h>
#include <mruby/array.h>
#include <mruby/string.h>
#include <mruby/variable.h>
#include <stdlib.h>
#include <zlib.h>

// Zlib::Inflate.inflate(data) -> String
static mrb_value zlib_inflate(mrb_state *mrb, mrb_value self) {
    mrb_value src;
    mrb_get_args(mrb, "S", &src);
    z_stream zs = { 0 };
    if (inflateInit(&zs) != Z_OK) mrb_raise(mrb, E_RUNTIME_ERROR, "zlib init failed");
    zs.next_in = (Bytef *)RSTRING_PTR(src);
    zs.avail_in = (uInt)RSTRING_LEN(src);
    mrb_value out = mrb_str_new_capa(mrb, RSTRING_LEN(src) * 4 + 64);
    char buf[16384];
    int rc;
    do {
        zs.next_out = (Bytef *)buf;
        zs.avail_out = sizeof buf;
        rc = inflate(&zs, Z_NO_FLUSH);
        if (rc != Z_OK && rc != Z_STREAM_END) {
            inflateEnd(&zs);
            mrb_raisef(mrb, E_RUNTIME_ERROR, "zlib inflate failed (%d)", rc);
        }
        mrb_str_cat(mrb, out, buf, sizeof buf - zs.avail_out);
    } while (rc != Z_STREAM_END);
    inflateEnd(&zs);
    return out;
}

// --- Compiled scripts cache --------------------------------------------------
// Parsing the game's ~160 scripts took ~8 s at every start on the PSP. Their
// compiled bytecode is kept in rgss_scripts.cache in the game folder, keyed by
// the script text and this engine build: later starts skip the parser. Every
// start (the first too) runs the scripts from their bytecode, so both run the
// same code. Scripts the parser rejects go the normal way (same errors).
#define CACHE_FILE "rgss_scripts.cache"
static const char cache_salt[] = "rgss-psp " __DATE__ " " __TIME__;
static uint8_t *cache_buf; // the file as read
static size_t cache_size;
static int cache_loaded;
typedef struct { uint64_t key; const uint8_t *bin; size_t len; uint8_t *own; } CacheEntry;
static CacheEntry *entries; // this start's scripts, in order (for writing the file)
static int nentries, centries, cache_dirty;

static uint64_t fnv64(uint64_t h, const void *p, size_t n) {
    const uint8_t *b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

static uint32_t rd32le(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static void cache_load(void) {
    cache_loaded = 1;
    FILE *f = fopen(CACHE_FILE, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n > 16 && (cache_buf = malloc((size_t)n)) && fread(cache_buf, 1, (size_t)n, f) == (size_t)n &&
        !memcmp(cache_buf, "RGSC", 4))
        cache_size = (size_t)n;
    else { free(cache_buf); cache_buf = NULL; }
    fclose(f);
}

// The cached bytecode for key, or NULL.
static const uint8_t *cache_find(uint64_t key, size_t *len) {
    if (!cache_loaded) cache_load();
    for (size_t p = 8; cache_buf && p + 12 <= cache_size;) { // entries: u64 key, u32 length, bytes
        uint64_t k = (uint64_t)rd32le(cache_buf + p) | (uint64_t)rd32le(cache_buf + p + 4) << 32;
        uint32_t n = rd32le(cache_buf + p + 8);
        if (p + 12 + n > cache_size) break;
        if (k == key) { *len = n; return cache_buf + p + 12; }
        p += 12 + n;
    }
    return NULL;
}

static void cache_note(uint64_t key, const uint8_t *bin, size_t len, uint8_t *own) {
    if (nentries == centries) {
        int c = centries ? centries * 2 : 256;
        CacheEntry *e = realloc(entries, (size_t)c * sizeof *e);
        if (!e) { free(own); return; }
        entries = e;
        centries = c;
    }
    entries[nentries++] = (CacheEntry){ key, bin, len, own };
}

// __rgss_script_cache_save: writes the cache if this start compiled anything.
static mrb_value script_cache_save(mrb_state *mrb, mrb_value self) {
    if (cache_dirty) {
        FILE *f = fopen(CACHE_FILE ".tmp", "wb");
        int ok = f != NULL;
        if (ok) {
            uint8_t h[8] = { 'R', 'G', 'S', 'C', 1, 0, 0, 0 };
            ok = fwrite(h, 1, 8, f) == 8;
            for (int i = 0; ok && i < nentries; i++) {
                uint8_t e[12];
                for (int b = 0; b < 8; b++) e[b] = (uint8_t)(entries[i].key >> (8 * b));
                for (int b = 0; b < 4; b++) e[8 + b] = (uint8_t)(entries[i].len >> (8 * b));
                ok = fwrite(e, 1, 12, f) == 12 && fwrite(entries[i].bin, 1, entries[i].len, f) == entries[i].len;
            }
            ok = fclose(f) == 0 && ok;
        }
        if (ok) { remove(CACHE_FILE); ok = rename(CACHE_FILE ".tmp", CACHE_FILE) == 0; }
        printf("[boot] compiled scripts %s (%d)\n", ok ? "cached" : "not cached", nentries);
    }
    for (int i = 0; i < nentries; i++) mrb_free(mrb, entries[i].own);
    free(entries);
    entries = NULL;
    nentries = centries = 0;
    free(cache_buf); // (no longer needed: everything has been loaded)
    cache_buf = NULL;
    cache_size = 0;
    return mrb_nil_value();
}

int mrb_dump_irep(mrb_state *mrb, const mrb_irep *irep, uint8_t flags, uint8_t **bin, size_t *bin_size);

// Runs compiled script bytecode at the top level, the way mrb_load_exec runs
// freshly compiled code (Object as the target class).
static void run_bytecode(mrb_state *mrb, const uint8_t *bin, size_t len, mrbc_context *cx) {
    cx->no_exec = TRUE;
    mrb_value pv = mrb_load_irep_buf_cxt(mrb, bin, len, cx);
    if (mrb->exc || !mrb_proc_p(pv)) return;
    struct RProc *proc = mrb_proc_ptr(pv);
    MRB_PROC_SET_TARGET_CLASS(proc, mrb->object_class);
    if (mrb->c->ci) mrb_vm_ci_target_class_set(mrb->c->ci, mrb->object_class);
    mrb_top_run(mrb, proc, mrb_top_self(mrb), 0);
}

// __rgss_eval_script(code, name): compiles and runs code at the top level, so
// its classes, methods and constants are global like in RGSS. Errors are
// re-raised with the script's name as the file name.
static mrb_value eval_script(mrb_state *mrb, mrb_value self) {
    mrb_value code;
    char *name;
    mrb_get_args(mrb, "Sz", &code, &name);
    mrbc_context *cx = mrbc_context_new(mrb);
    mrbc_filename(mrb, cx, name);
    uint64_t key = fnv64(fnv64(fnv64(14695981039346656037ull, cache_salt, sizeof cache_salt), name, strlen(name) + 1),
                         RSTRING_PTR(code), (size_t)RSTRING_LEN(code));
    size_t len;
    const uint8_t *bin = cache_find(key, &len);
    if (bin) {
        cache_note(key, bin, len, NULL);
        run_bytecode(mrb, bin, len, cx);
    } else {
        struct mrb_parser_state *ps = mrb_parse_nstring(mrb, RSTRING_PTR(code), (size_t)RSTRING_LEN(code), cx);
        struct RProc *proc = ps && ps->nerr == 0 ? mrb_generate_code(mrb, ps) : NULL;
        uint8_t *dump = NULL;
        size_t dlen = 0;
        if (proc && mrb_dump_irep(mrb, proc->body.irep, MRB_DUMP_DEBUG_INFO, &dump, &dlen) == MRB_DUMP_OK) {
            if (ps) mrb_parser_free(ps);
            cache_note(key, dump, dlen, dump);
            cache_dirty = 1;
            run_bytecode(mrb, dump, dlen, cx);
        } else { // (a syntax error, or no bytecode: the normal way, with its errors)
            if (ps) mrb_parser_free(ps);
            mrb_load_nstring_cxt(mrb, RSTRING_PTR(code), RSTRING_LEN(code), cx);
        }
    }
    mrbc_context_free(mrb, cx);
    if (mrb->exc) {
        mrb_value exc = mrb_obj_value(mrb->exc);
        mrb->exc = NULL;
        mrb_exc_raise(mrb, exc);
    }
    return mrb_nil_value();
}

// __rgss_lines_present(code, lines) -> indices of the strings in `lines` that
// are a whole line of code (a trailing \r ignored). The speedups check this
// for each one's first line before searching the script for its full text:
// searching every script for every speedup took ~6 s at a PSP start.
static mrb_value lines_present(mrb_state *mrb, mrb_value self) {
    mrb_value code, lines;
    mrb_get_args(mrb, "SA", &code, &lines);
    const char *src = RSTRING_PTR(code);
    mrb_int len = RSTRING_LEN(code);
    // hash table of the code's lines (start, length)
    int nlines = 1;
    for (mrb_int i = 0; i < len; i++) if (src[i] == '\n') nlines++;
    int cap = 1;
    while (cap < nlines * 2) cap <<= 1;
    struct { const char *p; int n; } *tab = calloc((size_t)cap, sizeof *tab);
    mrb_value out = mrb_ary_new(mrb);
    if (!tab) { // (no memory: say every one may be there)
        for (mrb_int k = 0; k < RARRAY_LEN(lines); k++) mrb_ary_push(mrb, out, mrb_int_value(mrb, k));
        return out;
    }
    for (mrb_int i = 0; i < len;) {
        mrb_int j = i;
        while (j < len && src[j] != '\n') j++;
        int n = (int)(j - i);
        if (n > 0 && src[i + n - 1] == '\r') n--;
        uint32_t h = 2166136261u;
        for (int k = 0; k < n; k++) h = (h ^ (unsigned char)src[i + k]) * 16777619u;
        for (uint32_t slot = h & (cap - 1);; slot = (slot + 1) & (cap - 1)) {
            if (!tab[slot].p) { tab[slot].p = src + i; tab[slot].n = n; break; }
            if (tab[slot].n == n && !memcmp(tab[slot].p, src + i, (size_t)n)) break;
        }
        i = j + 1;
    }
    for (mrb_int k = 0; k < RARRAY_LEN(lines); k++) {
        mrb_value l = RARRAY_PTR(lines)[k];
        if (!mrb_string_p(l)) continue;
        const char *q = RSTRING_PTR(l);
        int n = (int)RSTRING_LEN(l);
        uint32_t h = 2166136261u;
        for (int x = 0; x < n; x++) h = (h ^ (unsigned char)q[x]) * 16777619u;
        for (uint32_t slot = h & (cap - 1); tab[slot].p; slot = (slot + 1) & (cap - 1))
            if (tab[slot].n == n && !memcmp(tab[slot].p, q, (size_t)n)) { mrb_ary_push(mrb, out, mrb_int_value(mrb, k)); break; }
    }
    free(tab);
    return out;
}

// Scene_Base#update_all_windows does, every frame: for each instance variable
// name, get its value and call update on it if it's a Window. This is the
// same loop in C (ruby/speedups.rb installs it if the game's method is the
// default one).
static int collect_iv_name(mrb_state *mrb, mrb_sym sym, mrb_value v, void *p) {
    (void)v;
    mrb_ary_push(mrb, *(mrb_value *)p, mrb_symbol_value(sym));
    return 0;
}

static mrb_value update_all_windows(mrb_state *mrb, mrb_value self) {
    mrb_value names = mrb_ary_new(mrb);
    mrb_iv_foreach(mrb, self, collect_iv_name, &names);
    struct RClass *window = mrb_class_get(mrb, "Window");
    mrb_sym update = mrb_intern_lit(mrb, "update");
    int ai = mrb_gc_arena_save(mrb);
    for (mrb_int i = 0; i < RARRAY_LEN(names); i++) {
        mrb_value v = mrb_iv_get(mrb, self, mrb_symbol(RARRAY_PTR(names)[i]));
        if (mrb_obj_is_kind_of(mrb, v, window)) mrb_funcall_argv(mrb, v, update, 0, NULL);
        mrb_gc_arena_restore(mrb, ai);
    }
    return mrb_nil_value();
}

// Desktop testing: RGSS_NO_SPEEDUPS=1 turns ruby/speedups.rb off (to check
// the replacements change nothing).
static mrb_value speedups_off(mrb_state *mrb, mrb_value self) {
#ifdef PSP
    return mrb_false_value();
#else
    return mrb_bool_value(getenv("RGSS_NO_SPEEDUPS") != NULL);
#endif
}

void rgss_init_script(mrb_state *mrb) {
    mrb_define_method(mrb, mrb->kernel_module, "__rgss_speedups_off?", speedups_off, MRB_ARGS_NONE());
    mrb_define_method(mrb, mrb->kernel_module, "__rgss_update_all_windows", update_all_windows, MRB_ARGS_NONE());
    struct RClass *zlib = mrb_define_module(mrb, "Zlib");
    struct RClass *inflate = mrb_define_class_under(mrb, zlib, "Inflate", mrb->object_class);
    mrb_define_class_method(mrb, inflate, "inflate", zlib_inflate, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, mrb->kernel_module, "__rgss_eval_script", eval_script, MRB_ARGS_REQ(2));
    mrb_define_method(mrb, mrb->kernel_module, "__rgss_script_cache_save", script_cache_save, MRB_ARGS_NONE());
    mrb_define_method(mrb, mrb->kernel_module, "__rgss_lines_present", lines_present, MRB_ARGS_REQ(2));
}
