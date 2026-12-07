// Marshal.load / Marshal.dump in Ruby's binary format (version 4.8), which
// RPG Maker uses for its data files (.rvdata2) and save games. Written in C
// because the game loads its whole database at startup.
//
// Supported: nil, true, false, Integer (incl. bignums), Float, String,
// Symbol, Array, Hash (with default), Regexp, plain objects, Struct,
// _dump/_load and marshal_dump/marshal_load classes, extended objects,
// subclassed String/Array/Hash, Class/Module references, and shared/cyclic
// references (object links).
#include "rgss.h"

#include <mruby/array.h>
#include <mruby/class.h>
#include <mruby/error.h>
#include <mruby/gc.h>
#include <mruby/hash.h>
#include <mruby/string.h>
#include <mruby/variable.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------------------
// Loading
// ---------------------------------------------------------------------------

typedef struct {
    mrb_state *mrb;
    const unsigned char *p, *end;
    mrb_value objects;   // Array: every object in the order it appeared (for '@' links)
    mrb_sym *syms;       // symbols in the order they appeared (for ';' links)
    int nsyms, capsyms;
    int gc_was_disabled;
} Loader;

static void truncated(Loader *L) {
    mrb_state *mrb = L->mrb;
    mrb_raise(mrb, E_ARGUMENT_ERROR, "marshal data too short");
}

static int r_byte(Loader *L) {
    if (L->p >= L->end) truncated(L);
    return *L->p++;
}

// Ruby's packed integer encoding.
static long r_long(Loader *L) {
    int c = (signed char)r_byte(L);
    if (c == 0) return 0;
    if (c > 4) return c - 5;
    if (c < -4) return c + 5;
    long x;
    if (c > 0) {
        x = 0;
        for (int i = 0; i < c; i++) x |= (long)r_byte(L) << (8 * i);
    } else {
        c = -c;
        x = -1;
        for (int i = 0; i < c; i++) {
            x &= ~(0xFFL << (8 * i));
            x |= (long)r_byte(L) << (8 * i);
        }
    }
    return x;
}

static const unsigned char *r_bytes(Loader *L, long *len) {
    *len = r_long(L);
    if (*len < 0 || L->end - L->p < *len) truncated(L);
    const unsigned char *s = L->p;
    L->p += *len;
    return s;
}

static mrb_sym r_symbol(Loader *L);

static mrb_sym r_symreal(Loader *L) {
    long len;
    const unsigned char *s = r_bytes(L, &len);
    mrb_sym sym = mrb_intern(L->mrb, (const char *)s, (size_t)len);
    if (L->nsyms == L->capsyms) {
        L->capsyms = L->capsyms ? L->capsyms * 2 : 64;
        L->syms = mrb_realloc(L->mrb, L->syms, sizeof(mrb_sym) * L->capsyms);
    }
    L->syms[L->nsyms++] = sym;
    return sym;
}

static mrb_sym r_symbol(Loader *L) {
    mrb_state *mrb = L->mrb;
    int type = r_byte(L);
    switch (type) {
    case ':':
        return r_symreal(L);
    case ';': {
        long i = r_long(L);
        if (i < 0 || i >= L->nsyms) mrb_raise(mrb, E_ARGUMENT_ERROR, "bad symbol link");
        return L->syms[i];
    }
    case 'I': { // symbol with encoding ivars: keep the symbol, skip the rest
        mrb_sym sym = r_symreal(L);
        long n = r_long(L);
        while (n-- > 0) {
            r_symbol(L);
            r_byte(L); // the value is T/F (true/false) for :E
        }
        return sym;
    }
    default:
        mrb_raisef(mrb, E_ARGUMENT_ERROR, "dump format error for symbol (0x%x)", type);
    }
    return 0;
}

// "RPG::Event::Page" -> the class/module, or ArgumentError like CRuby.
static struct RClass *path_to_class(mrb_state *mrb, const char *path, size_t len) {
    struct RClass *c = mrb->object_class;
    size_t start = 0;
    while (start < len) {
        size_t end = start;
        while (end < len && !(path[end] == ':' && end + 1 < len && path[end + 1] == ':')) end++;
        mrb_sym name = mrb_intern(mrb, path + start, end - start);
        if (!mrb_const_defined_at(mrb, mrb_obj_value(c), name))
            mrb_raisef(mrb, E_ARGUMENT_ERROR, "undefined class/module %s", mrb_str_to_cstr(mrb, mrb_str_new(mrb, path, len)));
        mrb_value v = mrb_const_get(mrb, mrb_obj_value(c), name);
        if (!mrb_class_p(v) && !mrb_module_p(v))
            mrb_raisef(mrb, E_ARGUMENT_ERROR, "%s does not refer to a class/module", mrb_str_to_cstr(mrb, mrb_str_new(mrb, path, len)));
        c = mrb_class_ptr(v);
        start = end + 2;
    }
    return c;
}

static struct RClass *r_class_sym(Loader *L) {
    mrb_sym sym = r_symbol(L);
    mrb_int len;
    const char *name = mrb_sym_name_len(L->mrb, sym, &len);
    return path_to_class(L->mrb, name, (size_t)len);
}

// Registers an object for '@' links; returns its index.
static mrb_int r_entry(Loader *L, mrb_value v) {
    mrb_int i = RARRAY_LEN(L->objects);
    mrb_ary_push(L->mrb, L->objects, v);
    return i;
}

static void r_replace(Loader *L, mrb_int i, mrb_value v) { mrb_ary_set(L->mrb, L->objects, i, v); }

static mrb_value r_object(Loader *L);

// Reads `count` ivar pairs onto obj (encoding markers :E/:encoding are skipped).
static void r_ivars(Loader *L, mrb_value obj, long count) {
    mrb_state *mrb = L->mrb;
    mrb_sym E = mrb_intern_lit(mrb, "E"), enc = mrb_intern_lit(mrb, "encoding");
    for (long i = 0; i < count; i++) {
        int ai = mrb_gc_arena_save(mrb);
        mrb_sym key = r_symbol(L);
        mrb_value val = r_object(L);
        if (key != E && key != enc && !mrb_immediate_p(obj))
            mrb_iv_set(mrb, obj, key, val);
        mrb_gc_arena_restore(mrb, ai);
    }
}

// Allocates an instance without calling initialize (as Marshal does).
static mrb_value alloc_instance(mrb_state *mrb, struct RClass *c) {
    enum mrb_vtype tt = MRB_INSTANCE_TT(c);
    if (tt == MRB_TT_FALSE) tt = MRB_TT_OBJECT; // not set: plain object
    if (tt != MRB_TT_OBJECT)
        mrb_raisef(mrb, E_TYPE_ERROR, "can't load instance of %s (not a plain object)", mrb_class_name(mrb, c));
    return mrb_obj_value(mrb_obj_alloc(mrb, tt, c));
}

static mrb_value r_bignum(Loader *L) {
    mrb_state *mrb = L->mrb;
    int sign = r_byte(L);
    long shorts = r_long(L);
    long nbytes = shorts * 2;
    if (nbytes < 0 || L->end - L->p < nbytes) truncated(L);
    // Build a hex string (most significant byte first) and let Ruby parse it,
    // so values too big for Integer become bigints.
    char *hex = mrb_malloc(mrb, (size_t)nbytes * 2 + 2);
    char *h = hex;
    if (sign == '-') *h++ = '-';
    for (long i = nbytes - 1; i >= 0; i--) h += sprintf(h, "%02x", L->p[i]);
    L->p += nbytes;
    mrb_value s = mrb_str_new_cstr(mrb, hex);
    mrb_free(mrb, hex);
    return mrb_funcall(mrb, s, "to_i", 1, mrb_fixnum_value(16));
}

static mrb_value r_object(Loader *L) {
    mrb_state *mrb = L->mrb;
    int type = r_byte(L);
    switch (type) {
    case '0': return mrb_nil_value();
    case 'T': return mrb_true_value();
    case 'F': return mrb_false_value();
    case 'i': return mrb_int_value(mrb, (mrb_int)r_long(L));
    case ':': return mrb_symbol_value(r_symreal(L));
    case ';': {
        long i = r_long(L);
        if (i < 0 || i >= L->nsyms) mrb_raise(mrb, E_ARGUMENT_ERROR, "bad symbol link");
        return mrb_symbol_value(L->syms[i]);
    }
    case '@': {
        long i = r_long(L);
        if (i < 0 || i >= RARRAY_LEN(L->objects)) mrb_raise(mrb, E_ARGUMENT_ERROR, "dump format error (unlinked)");
        return mrb_ary_ref(mrb, L->objects, i);
    }
    case 'I': { // object followed by instance variables (usually a String's encoding)
        mrb_value v = r_object(L);
        r_ivars(L, v, r_long(L));
        return v;
    }
    case '"': {
        long len;
        const unsigned char *s = r_bytes(L, &len);
        mrb_value v = mrb_str_new(mrb, (const char *)s, (size_t)len);
        r_entry(L, v);
        return v;
    }
    case 'f': {
        long len;
        const unsigned char *s = r_bytes(L, &len);
        char buf[64];
        size_t n = (size_t)len < sizeof buf - 1 ? (size_t)len : sizeof buf - 1;
        memcpy(buf, s, n);
        buf[n] = '\0';
        double d;
        if (!strcmp(buf, "nan")) d = 0.0 / 0.0;
        else if (!strcmp(buf, "inf")) d = 1.0 / 0.0;
        else if (!strcmp(buf, "-inf")) d = -1.0 / 0.0;
        else d = strtod(buf, NULL);
        mrb_value v = mrb_float_value(mrb, d);
        r_entry(L, v);
        return v;
    }
    case 'l': {
        mrb_value v = r_bignum(L);
        r_entry(L, v);
        return v;
    }
    case '[': {
        long n = r_long(L);
        mrb_value a = mrb_ary_new_capa(mrb, n > 4096 ? 4096 : n);
        r_entry(L, a);
        for (long i = 0; i < n; i++) {
            int ai = mrb_gc_arena_save(mrb);
            mrb_ary_push(mrb, a, r_object(L));
            mrb_gc_arena_restore(mrb, ai);
        }
        return a;
    }
    case '{':
    case '}': {
        long n = r_long(L);
        mrb_value h = mrb_hash_new(mrb);
        r_entry(L, h);
        for (long i = 0; i < n; i++) {
            int ai = mrb_gc_arena_save(mrb);
            mrb_value k = r_object(L);
            mrb_value v = r_object(L);
            mrb_hash_set(mrb, h, k, v);
            mrb_gc_arena_restore(mrb, ai);
        }
        if (type == '}') mrb_funcall(mrb, h, "default=", 1, r_object(L));
        return h;
    }
    case 'o': {
        struct RClass *c = r_class_sym(L);
        mrb_value obj = alloc_instance(mrb, c);
        r_entry(L, obj);
        r_ivars(L, obj, r_long(L));
        return obj;
    }
    case 'u': { // class with _load: Table, Color, Tone, ...
        struct RClass *c = r_class_sym(L);
        long len;
        const unsigned char *s = r_bytes(L, &len);
        mrb_value data = mrb_str_new(mrb, (const char *)s, (size_t)len);
        mrb_value v = mrb_funcall(mrb, mrb_obj_value(c), "_load", 1, data);
        r_entry(L, v);
        return v;
    }
    case 'U': { // class with marshal_load
        struct RClass *c = r_class_sym(L);
        mrb_value obj = alloc_instance(mrb, c);
        r_entry(L, obj);
        mrb_value data = r_object(L);
        mrb_funcall(mrb, obj, "marshal_load", 1, data);
        return obj;
    }
    case 'e': { // object extended with a module
        mrb_sym sym = r_symbol(L);
        mrb_int len;
        const char *name = mrb_sym_name_len(mrb, sym, &len);
        struct RClass *m = path_to_class(mrb, name, (size_t)len);
        mrb_value obj = r_object(L);
        mrb_funcall(mrb, obj, "extend", 1, mrb_obj_value(m));
        return obj;
    }
    case 'C': { // subclass of String/Array/Hash
        struct RClass *c = r_class_sym(L);
        mrb_value v = r_object(L);
        if (!mrb_immediate_p(v)) mrb_basic_ptr(v)->c = c;
        return v;
    }
    case 'c':
    case 'm':
    case 'M': {
        long len;
        const unsigned char *s = r_bytes(L, &len);
        mrb_value v = mrb_obj_value(path_to_class(mrb, (const char *)s, (size_t)len));
        r_entry(L, v);
        return v;
    }
    case '/': {
        long len;
        const unsigned char *s = r_bytes(L, &len);
        mrb_value src = mrb_str_new(mrb, (const char *)s, (size_t)len);
        int opts = r_byte(L);
        mrb_value re = mrb_funcall(mrb, mrb_obj_value(mrb_class_get(mrb, "Regexp")), "new", 2,
                                   src, mrb_fixnum_value(opts));
        r_entry(L, re);
        return re;
    }
    case 'S': {
        struct RClass *c = r_class_sym(L);
        mrb_int idx = r_entry(L, mrb_nil_value());
        long n = r_long(L);
        mrb_value vals = mrb_ary_new_capa(mrb, n);
        for (long i = 0; i < n; i++) {
            r_symbol(L); // member name: assume the class defines members in the same order
            mrb_ary_push(mrb, vals, r_object(L));
        }
        mrb_value obj = mrb_obj_new(mrb, c, RARRAY_LEN(vals), RARRAY_PTR(vals));
        r_replace(L, idx, obj);
        return obj;
    }
    default:
        mrb_raisef(mrb, E_ARGUMENT_ERROR, "dump format error (0x%x)", type);
    }
    return mrb_nil_value();
}

// mrb_ensure passes our C state through as a cptr value.
static mrb_value load_body(mrb_state *mrb, mrb_value data) { return r_object(mrb_cptr(data)); }

static mrb_value load_cleanup(mrb_state *mrb, mrb_value data) {
    Loader *L = mrb_cptr(data);
    mrb_free(mrb, L->syms);
    L->syms = NULL;
    mrb->gc.disabled = L->gc_was_disabled;
    return mrb_nil_value();
}

// Parses one object from data; *used (if given) receives the bytes consumed.
static mrb_value marshal_load_bytes_n(mrb_state *mrb, const char *data, size_t len, size_t *used) {
    if (len < 2) mrb_raise(mrb, E_ARGUMENT_ERROR, "marshal data too short");
    if ((unsigned char)data[0] != 4 || (unsigned char)data[1] > 8)
        mrb_raisef(mrb, E_TYPE_ERROR, "incompatible marshal file format (can't be read) %d.%d",
                   (int)(unsigned char)data[0], (int)(unsigned char)data[1]);
    Loader L = { mrb, (const unsigned char *)data + 2, (const unsigned char *)data + len,
                 mrb_ary_new(mrb), NULL, 0, 0, mrb->gc.disabled };
    // Everything loaded stays reachable from the object table anyway, so pause
    // the GC: otherwise it keeps re-scanning the (large) heap while thousands
    // of objects are created (15x slower during a game's startup).
    mrb->gc.disabled = TRUE;
    // The object table (in the GC arena) keeps everything loaded so far alive.
    int ai = mrb_gc_arena_save(mrb);
    mrb_gc_protect(mrb, L.objects);
    mrb_value result = mrb_ensure(mrb, load_body, mrb_cptr_value(mrb, &L), load_cleanup, mrb_cptr_value(mrb, &L));
    mrb_gc_arena_restore(mrb, ai);
    mrb_gc_protect(mrb, result);
    if (used) *used = (size_t)(L.p - (const unsigned char *)data);
    return result;
}

static mrb_value marshal_load_bytes(mrb_state *mrb, const char *data, size_t len) {
    return marshal_load_bytes_n(mrb, data, len, NULL);
}

// Marshal.__load_at(string, offset) -> [object, bytes_used]. Lets File
// objects (ruby/file.rb) read several dumps from one file in sequence.
static mrb_value marshal_load_at(mrb_state *mrb, mrb_value self) {
    mrb_value str;
    mrb_int off;
    mrb_get_args(mrb, "Si", &str, &off);
    if (off < 0 || off > RSTRING_LEN(str)) mrb_raise(mrb, E_ARGUMENT_ERROR, "bad offset");
    size_t used;
    mrb_value obj = marshal_load_bytes_n(mrb, RSTRING_PTR(str) + off, (size_t)(RSTRING_LEN(str) - off), &used);
    mrb_value pair[2] = { obj, mrb_fixnum_value((mrb_int)used) };
    return mrb_ary_new_from_values(mrb, 2, pair);
}

// Marshal.load(string_or_io). Our File objects consume just one dump (see
// ruby/file.rb); other IO-likes are read to the end.
static mrb_value marshal_load(mrb_state *mrb, mrb_value self) {
    mrb_value src, proc;
    mrb_get_args(mrb, "o|o", &src, &proc);
    if (!mrb_string_p(src) && mrb_respond_to(mrb, src, mrb_intern_lit(mrb, "__marshal_load")))
        return mrb_funcall(mrb, src, "__marshal_load", 0);
    if (!mrb_string_p(src)) {
        if (!mrb_respond_to(mrb, src, mrb_intern_lit(mrb, "read")))
            mrb_raise(mrb, E_TYPE_ERROR, "instance of IO needed");
        src = mrb_funcall(mrb, src, "read", 0);
        if (!mrb_string_p(src)) mrb_raise(mrb, E_TYPE_ERROR, "IO#read didn't return a String");
    }
    return marshal_load_bytes(mrb, RSTRING_PTR(src), (size_t)RSTRING_LEN(src));
}

// ---------------------------------------------------------------------------
// Dumping
// ---------------------------------------------------------------------------

// Identity table: object pointer -> link index.
typedef struct { void *key; long index; } LinkSlot;

typedef struct {
    mrb_state *mrb;
    mrb_value out;        // String being built
    LinkSlot *links;
    long nlinks_cap, nlinks_used;
    long next_index;      // index the next object will get (counts floats too)
    mrb_sym *syms;
    int nsyms, capsyms;
    int depth;
} Dumper;

static void w_byte(Dumper *D, int c) {
    char ch = (char)c;
    mrb_str_cat(D->mrb, D->out, &ch, 1);
}

static void w_long(Dumper *D, long x) {
    char buf[sizeof(long) + 1];
    if (x == 0) { w_byte(D, 0); return; }
    if (x > 0 && x < 123) { w_byte(D, (int)(x + 5)); return; }
    if (x < 0 && x > -124) { w_byte(D, (int)((x - 5) & 0xFF)); return; }
    int i;
    for (i = 1; i < (int)sizeof(long) + 1; i++) {
        buf[i] = (char)(x & 0xFF);
        x >>= 8;
        if (x == 0) { buf[0] = (char)i; break; }
        if (x == -1) { buf[0] = (char)-i; break; }
    }
    mrb_str_cat(D->mrb, D->out, buf, (size_t)i + 1);
}

static void w_bytes(Dumper *D, const char *s, long len) {
    w_long(D, len);
    mrb_str_cat(D->mrb, D->out, s, (size_t)len);
}

static void w_symbol(Dumper *D, mrb_sym sym) {
    for (int i = 0; i < D->nsyms; i++)
        if (D->syms[i] == sym) {
            w_byte(D, ';');
            w_long(D, i);
            return;
        }
    if (D->nsyms == D->capsyms) {
        D->capsyms = D->capsyms ? D->capsyms * 2 : 64;
        D->syms = mrb_realloc(D->mrb, D->syms, sizeof(mrb_sym) * D->capsyms);
    }
    D->syms[D->nsyms++] = sym;
    mrb_int len;
    const char *name = mrb_sym_name_len(D->mrb, sym, &len);
    w_byte(D, ':');
    w_bytes(D, name, len);
}

static void w_class_sym(Dumper *D, struct RClass *c) {
    mrb_state *mrb = D->mrb;
    const char *name = mrb_class_name(mrb, c);
    if (!name || name[0] == '#')
        mrb_raise(mrb, E_TYPE_ERROR, "can't dump anonymous class");
    w_symbol(D, mrb_intern_cstr(mrb, name));
}

static size_t ptr_hash(void *p, size_t cap) { return (((uintptr_t)p >> 3) * 2654435761u) & (cap - 1); }

static long link_find(Dumper *D, void *key) {
    if (!D->links) return -1;
    for (size_t i = ptr_hash(key, D->nlinks_cap);; i = (i + 1) & (D->nlinks_cap - 1)) {
        if (D->links[i].key == key) return D->links[i].index;
        if (!D->links[i].key) return -1;
    }
}

static void link_add(Dumper *D, void *key) {
    if ((D->nlinks_used + 1) * 2 > D->nlinks_cap) { // keep under half full
        long old_cap = D->nlinks_cap;
        LinkSlot *old = D->links;
        D->nlinks_cap = old_cap ? old_cap * 2 : 256;
        D->links = mrb_calloc(D->mrb, (size_t)D->nlinks_cap, sizeof(LinkSlot));
        for (long i = 0; i < old_cap; i++)
            if (old[i].key) {
                size_t j = ptr_hash(old[i].key, D->nlinks_cap);
                while (D->links[j].key) j = (j + 1) & (D->nlinks_cap - 1);
                D->links[j] = old[i];
            }
        mrb_free(D->mrb, old);
    }
    size_t j = ptr_hash(key, D->nlinks_cap);
    while (D->links[j].key) j = (j + 1) & (D->nlinks_cap - 1);
    D->links[j] = (LinkSlot){ key, D->next_index++ };
    D->nlinks_used++;
}

static void w_object(Dumper *D, mrb_value v);

static void w_bignum(Dumper *D, mrb_value v) {
    mrb_state *mrb = D->mrb;
    int neg = mrb_test(mrb_funcall(mrb, v, "<", 1, mrb_fixnum_value(0)));
    mrb_value hex = mrb_funcall(mrb, mrb_funcall(mrb, v, "abs", 0), "to_s", 1, mrb_fixnum_value(16));
    const char *h = RSTRING_PTR(hex);
    long hl = RSTRING_LEN(hex);
    long nbytes = (hl + 1) / 2;
    if (nbytes % 2) nbytes++; // whole 16-bit words
    w_byte(D, 'l');
    w_byte(D, neg ? '-' : '+');
    w_long(D, nbytes / 2);
    // Little-endian bytes from the hex digits (rightmost pair first).
    for (long i = 0; i < nbytes; i++) {
        long lo = hl - 1 - i * 2, hi = lo - 1;
        int b = 0;
        if (lo >= 0) b |= (h[lo] <= '9' ? h[lo] - '0' : (h[lo] | 0x20) - 'a' + 10);
        if (hi >= 0) b |= (h[hi] <= '9' ? h[hi] - '0' : (h[hi] | 0x20) - 'a' + 10) << 4;
        w_byte(D, b);
    }
}

static void w_ivars(Dumper *D, mrb_value obj) {
    mrb_state *mrb = D->mrb;
    mrb_value names = mrb_funcall(mrb, obj, "instance_variables", 0);
    w_long(D, RARRAY_LEN(names));
    for (mrb_int i = 0; i < RARRAY_LEN(names); i++) {
        mrb_sym s = mrb_symbol(RARRAY_PTR(names)[i]);
        w_symbol(D, s);
        w_object(D, mrb_iv_get(mrb, obj, s));
    }
}

static int w_hash_pair(mrb_state *mrb, mrb_value key, mrb_value val, void *data) {
    Dumper *D = data;
    w_object(D, key);
    w_object(D, val);
    return 0;
}

// Writes 'C' + class name if v's class is a subclass of the given builtin.
static void w_uclass(Dumper *D, mrb_value v, struct RClass *builtin) {
    struct RClass *c = mrb_obj_class(D->mrb, v);
    if (c != builtin) {
        w_byte(D, 'C');
        w_class_sym(D, c);
    }
}

static void w_object(Dumper *D, mrb_value v) {
    mrb_state *mrb = D->mrb;
    if (++D->depth > 1000) mrb_raise(mrb, E_ARGUMENT_ERROR, "exceed depth limit");

    if (mrb_nil_p(v)) w_byte(D, '0');
    else if (mrb_true_p(v)) w_byte(D, 'T');
    else if (mrb_false_p(v)) w_byte(D, 'F');
    else if (mrb_integer_p(v)) {
        mrb_int i = mrb_integer(v);
        if (i >= -(1L << 30) && i < (1L << 30)) {
            w_byte(D, 'i');
            w_long(D, (long)i);
        } else {
            D->next_index++; // bignums count as objects
            w_bignum(D, v);
        }
    } else if (mrb_symbol_p(v)) {
        w_symbol(D, mrb_symbol(v));
    } else if (mrb_float_p(v)) {
        D->next_index++; // floats count as objects, but are never linked
        double d = mrb_float(v);
        char buf[40];
        if (d != d) strcpy(buf, "nan");
        else if (d == 1.0 / 0.0) strcpy(buf, "inf");
        else if (d == -1.0 / 0.0) strcpy(buf, "-inf");
        else snprintf(buf, sizeof buf, "%.17g", d);
        w_byte(D, 'f');
        w_bytes(D, buf, (long)strlen(buf));
    } else if (mrb_immediate_p(v)) {
        mrb_raisef(mrb, E_TYPE_ERROR, "can't dump %s", mrb_obj_classname(mrb, v));
    } else {
        void *key = mrb_ptr(v);
        long link = link_find(D, key);
        if (link >= 0) {
            w_byte(D, '@');
            w_long(D, link);
            D->depth--;
            return;
        }
        if (mrb_type(v) == MRB_TT_BIGINT) {
            link_add(D, key);
            w_bignum(D, v);
            D->depth--;
            return;
        }

        if (mrb_respond_to(mrb, v, mrb_intern_lit(mrb, "_dump"))) {
            mrb_value data = mrb_funcall(mrb, v, "_dump", 1, mrb_fixnum_value(-1));
            if (!mrb_string_p(data)) mrb_raise(mrb, E_TYPE_ERROR, "_dump() must return string");
            w_byte(D, 'u');
            w_class_sym(D, mrb_obj_class(mrb, v));
            w_bytes(D, RSTRING_PTR(data), RSTRING_LEN(data));
            link_add(D, key);
            D->depth--;
            return;
        }
        link_add(D, key);
        if (mrb_respond_to(mrb, v, mrb_intern_lit(mrb, "marshal_dump"))) {
            w_byte(D, 'U');
            w_class_sym(D, mrb_obj_class(mrb, v));
            w_object(D, mrb_funcall(mrb, v, "marshal_dump", 0));
            D->depth--;
            return;
        }

        switch (mrb_type(v)) {
        case MRB_TT_STRING:
            w_uclass(D, v, mrb->string_class);
            w_byte(D, '"');
            w_bytes(D, RSTRING_PTR(v), RSTRING_LEN(v));
            break;
        case MRB_TT_ARRAY:
            w_uclass(D, v, mrb->array_class);
            w_byte(D, '[');
            w_long(D, RARRAY_LEN(v));
            for (mrb_int i = 0; i < RARRAY_LEN(v); i++) w_object(D, RARRAY_PTR(v)[i]);
            break;
        case MRB_TT_HASH: {
            w_uclass(D, v, mrb->hash_class);
            mrb_value def = mrb_funcall(mrb, v, "default", 0);
            if (mrb_test(mrb_funcall(mrb, v, "default_proc", 0)))
                mrb_raise(mrb, E_TYPE_ERROR, "can't dump hash with default proc");
            w_byte(D, mrb_nil_p(def) ? '{' : '}');
            w_long(D, (long)mrb_hash_size(mrb, v));
            mrb_hash_foreach(mrb, mrb_hash_ptr(v), w_hash_pair, D);
            if (!mrb_nil_p(def)) w_object(D, def);
            break;
        }
        case MRB_TT_CLASS:
        case MRB_TT_MODULE: {
            const char *name = mrb_class_name(mrb, mrb_class_ptr(v));
            w_byte(D, mrb_type(v) == MRB_TT_CLASS ? 'c' : 'm');
            w_bytes(D, name, (long)strlen(name));
            break;
        }
        case MRB_TT_OBJECT:
            if (mrb_obj_is_kind_of(mrb, v, mrb_class_get(mrb, "Struct"))) {
                mrb_value members = mrb_funcall(mrb, v, "members", 0);
                mrb_value values = mrb_funcall(mrb, v, "to_a", 0);
                w_byte(D, 'S');
                w_class_sym(D, mrb_obj_class(mrb, v));
                w_long(D, RARRAY_LEN(members));
                for (mrb_int i = 0; i < RARRAY_LEN(members); i++) {
                    w_symbol(D, mrb_symbol(RARRAY_PTR(members)[i]));
                    w_object(D, RARRAY_PTR(values)[i]);
                }
                break;
            }
            w_byte(D, 'o');
            w_class_sym(D, mrb_obj_class(mrb, v));
            w_ivars(D, v);
            break;
        default:
            if (mrb_obj_is_kind_of(mrb, v, mrb_class_get(mrb, "Regexp"))) {
                mrb_value src = mrb_funcall(mrb, v, "source", 0);
                mrb_value opts = mrb_funcall(mrb, v, "options", 0);
                w_byte(D, '/');
                w_bytes(D, RSTRING_PTR(src), RSTRING_LEN(src));
                w_byte(D, (int)mrb_as_int(mrb, opts) & 0xFF);
                break;
            }
            mrb_raisef(mrb, E_TYPE_ERROR, "no _dump_data is defined for class %s", mrb_obj_classname(mrb, v));
        }
    }
    D->depth--;
}

typedef struct { Dumper *D; mrb_value obj; } DumpJob;

static mrb_value dump_job(mrb_state *mrb, mrb_value data) {
    DumpJob *J = mrb_cptr(data);
    w_byte(J->D, 4);
    w_byte(J->D, 8);
    w_object(J->D, J->obj);
    return J->D->out;
}

static mrb_value dump_cleanup(mrb_state *mrb, mrb_value data) {
    DumpJob *J = mrb_cptr(data);
    mrb_free(mrb, J->D->links);
    mrb_free(mrb, J->D->syms);
    return mrb_nil_value();
}

static mrb_value marshal_dump_value(mrb_state *mrb, mrb_value obj) {
    Dumper D = { mrb, mrb_str_new_capa(mrb, 256), NULL, 0, 0, 0, NULL, 0, 0, 0 };
    DumpJob J = { &D, obj };
    return mrb_ensure(mrb, dump_job, mrb_cptr_value(mrb, &J), dump_cleanup, mrb_cptr_value(mrb, &J));
}

// Marshal.dump(obj[, io]) -> String (or io after io.write)
static mrb_value marshal_dump(mrb_state *mrb, mrb_value self) {
    mrb_value obj, io = mrb_nil_value();
    mrb_get_args(mrb, "o|o", &obj, &io);
    mrb_value s = marshal_dump_value(mrb, obj);
    if (mrb_nil_p(io)) return s;
    mrb_funcall(mrb, io, "write", 1, s);
    return io;
}

// ---------------------------------------------------------------------------
// load_data / save_data (RGSS globals)
// ---------------------------------------------------------------------------

static mrb_value k_load_data(mrb_state *mrb, mrb_value self) {
    char *path;
    mrb_get_args(mrb, "z", &path);
    char real[512];
    plat_trace_line("load_data %s", path);
    const char *found = rgss_find_path(path, real, sizeof real);
    FILE *f = found ? fopen(found, "rb") : NULL;
    if (!f) {
        struct RClass *enoent = mrb_class_get_under(mrb, mrb_module_get(mrb, "Errno"), "ENOENT");
        mrb_raisef(mrb, enoent, "No such file or directory - %s", path);
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fclose(f);
    // The file in one buffer while it's parsed. When memory is short (no room
    // for it and the objects made from it, ~4x its size), unused cached images
    // are freed and memory collected first; and with the heap in too many small
    // pieces for one big buffer, it comes from the big-texture region: after
    // a few busy maps a map could otherwise fail to load ("can't read
    // Data/MapNNN.rvdata2" / NoMemoryError). Data files load during transfers
    // and scene changes, behind a fade.
    static char *pending; // (a buffer whose parse raised: freed on the next call)
    plat_temp_free(pending);
    pending = NULL;
    if (n <= 0) mrb_raisef(mrb, E_RUNTIME_ERROR, "can't read %s", path);
    void *probe = malloc((size_t)n * 4);
    if (!probe) rgss_free_memory(mrb, 1);
    free(probe);
    char *buf = plat_temp_alloc((size_t)n);
    if (!buf) {
        mrb_full_gc(mrb);
        buf = plat_temp_alloc((size_t)n);
    }
    if (!buf) mrb_raisef(mrb, E_RUNTIME_ERROR, "out of memory loading %s", path);
    f = fopen(found, "rb");
    size_t got = f ? fread(buf, 1, (size_t)n, f) : 0;
    if (f) fclose(f);
    if (got != (size_t)n) {
        plat_temp_free(buf);
        mrb_raisef(mrb, E_RUNTIME_ERROR, "can't read %s", path);
    }
    pending = buf;
    mrb_value r = marshal_load_bytes(mrb, buf, (size_t)n);
    pending = NULL;
    plat_temp_free(buf);
    return r;
}

static mrb_value k_save_data(mrb_state *mrb, mrb_value self) {
    mrb_value obj;
    char *path;
    mrb_get_args(mrb, "oz", &obj, &path);
    mrb_value s = marshal_dump_value(mrb, obj);
    FILE *f = fopen(path, "wb");
    if (!f) mrb_raisef(mrb, E_RUNTIME_ERROR, "can't write %s", path);
    size_t ok = fwrite(RSTRING_PTR(s), 1, (size_t)RSTRING_LEN(s), f);
    fclose(f);
    if (ok != (size_t)RSTRING_LEN(s)) mrb_raisef(mrb, E_RUNTIME_ERROR, "can't write %s", path);
    return mrb_nil_value();
}

void rgss_init_marshal(mrb_state *mrb) {
    struct RClass *m = mrb_define_module(mrb, "Marshal");
    mrb_define_module_function(mrb, m, "load", marshal_load, MRB_ARGS_ARG(1, 1));
    mrb_define_module_function(mrb, m, "restore", marshal_load, MRB_ARGS_ARG(1, 1));
    mrb_define_module_function(mrb, m, "dump", marshal_dump, MRB_ARGS_ARG(1, 2));
    mrb_define_module_function(mrb, m, "__load_at", marshal_load_at, MRB_ARGS_REQ(2));
    mrb_define_const(mrb, m, "MAJOR_VERSION", mrb_fixnum_value(4));
    mrb_define_const(mrb, m, "MINOR_VERSION", mrb_fixnum_value(8));
    mrb_define_method(mrb, mrb->kernel_module, "load_data", k_load_data, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, mrb->kernel_module, "save_data", k_save_data, MRB_ARGS_REQ(2));
}
