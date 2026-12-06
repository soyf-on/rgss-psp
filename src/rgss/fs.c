// Minimal file system primitives behind File/Dir in ruby/file.rb (mruby-io
// isn't built: it doesn't support the PSP). Paths are relative to the game
// folder.
#include "rgss.h"

#include <mruby/array.h>
#include <mruby/string.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

// Non-ASCII bytes in file names written as %XX (uppercase hex), e.g.
// "ダンジョンA1" -> "%E3%83%80...A1". The PSP's file API can't open names with
// Japanese characters, so tools/psp_install.py stores such files under this
// encoding; lookups fall back to it.
static int encode_path(const char *path, char *out, size_t outsize) {
    size_t o = 0;
    int changed = 0;
    for (const unsigned char *p = (const unsigned char *)path; *p; p++) {
        if (*p >= 0x80) {
            if (o + 4 > outsize) return 0;
            o += (size_t)snprintf(out + o, outsize - o, "%%%02X", *p);
            changed = 1;
        } else {
            if (o + 2 > outsize) return 0;
            out[o++] = (char)*p;
        }
    }
    out[o] = '\0';
    return changed;
}

static const char *find_case_insensitive(const char *path, char *buf, size_t bufsize);

static const char *find_path_uncached(const char *path, char *buf, size_t bufsize);

// Game asset lookups (Audio/, Graphics/) are remembered, found or not: the
// files don't change during play, and on the PSP each lookup costs memory
// stick accesses -- a name in a different case meant reading the whole
// folder, ~160 ms for Audio/SE, on every Audio.se_play.
#define PATH_CACHE 512
static struct { char *key, *val; } path_cache[PATH_CACHE]; // val NULL = not found
static unsigned path_hash(const char *s) {
    unsigned h = 2166136261u;
    while (*s) h = (h ^ (unsigned char)*s++) * 16777619u;
    return h;
}

// Asset folders' file lists, read once each: looking a name up in memory
// (exact, %XX-encoded, or another case) instead of asking the memory stick
// -- every image is asked for without its extension first, and that miss
// used to read the whole folder looking for another case.
#define DIR_INDEX 48
static struct { char *dir; char **names; int n; } dir_index[DIR_INDEX];
static int dir_index_n;

static int dir_lookup(const char *path, char *buf, size_t bufsize, const char **result) {
    const char *slash = strrchr(path, '/');
    if (!slash || slash == path) return 0;
    size_t dlen = (size_t)(slash - path);
    char dir[512];
    if (dlen >= sizeof dir) return 0;
    memcpy(dir, path, dlen);
    dir[dlen] = '\0';
    int k = -1;
    for (int i = 0; i < dir_index_n; i++)
        if (!strcmp(dir_index[i].dir, dir)) { k = i; break; }
    if (k < 0) {
        if (dir_index_n >= DIR_INDEX) return 0;
        DIR *d = opendir(dir);
        if (!d) return 0; // (a folder in another case, or missing: the slow way)
        int cap = 64, n = 0;
        char **names = malloc(cap * sizeof *names);
        struct dirent *e;
        while (names && (e = readdir(d))) {
            if (e->d_name[0] == '.') continue;
            if (n == cap) {
                char **m = realloc(names, (cap *= 2) * sizeof *names);
                if (!m) break;
                names = m;
            }
            names[n++] = strdup(e->d_name);
        }
        closedir(d);
        if (!names) return 0;
        k = dir_index_n++;
        dir_index[k].dir = strdup(dir);
        dir_index[k].names = names;
        dir_index[k].n = n;
    }
    const char *name = slash + 1;
    char enc[512];
    int has_enc = encode_path(name, enc, sizeof enc);
    const char *match = NULL;
    for (int i = 0; i < dir_index[k].n && !match; i++) // exact
        if (!strcmp(dir_index[k].names[i], name) || (has_enc && !strcmp(dir_index[k].names[i], enc)))
            match = dir_index[k].names[i];
    for (int i = 0; i < dir_index[k].n && !match; i++) // another case
        if (!strcasecmp(dir_index[k].names[i], name) || (has_enc && !strcasecmp(dir_index[k].names[i], enc)))
            match = dir_index[k].names[i];
    if (!match) { *result = NULL; return 1; }
    if (!strcmp(match, name)) { *result = path; return 1; }
    if (dlen + 1 + strlen(match) + 1 > bufsize) return 0;
    snprintf(buf, bufsize, "%s/%s", dir, match);
    *result = buf;
    return 1;
}

const char *rgss_find_path(const char *path, char *buf, size_t bufsize) {
    if (strncasecmp(path, "Audio/", 6) != 0 && strncasecmp(path, "Graphics/", 9) != 0)
        return find_path_uncached(path, buf, bufsize);
    unsigned h = path_hash(path) % PATH_CACHE;
    for (unsigned i = 0; i < PATH_CACHE; i++) {
        unsigned k = (h + i) % PATH_CACHE;
        if (!path_cache[k].key) break;
        if (!strcmp(path_cache[k].key, path)) {
            const char *v = path_cache[k].val;
            if (!v) return NULL;
            if (!strcmp(v, path)) return path;
            if (strlen(v) >= bufsize) return NULL;
            strcpy(buf, v);
            return buf;
        }
    }
    const char *r;
    if (!dir_lookup(path, buf, bufsize, &r)) r = find_path_uncached(path, buf, bufsize);
    for (unsigned i = 0; i < PATH_CACHE / 2; i++) { // (stops caching when half full)
        unsigned k = (h + i) % PATH_CACHE;
        if (path_cache[k].key) continue;
        path_cache[k].key = strdup(path);
        path_cache[k].val = r ? strdup(r) : NULL;
        break;
    }
    return r;
}

static const char *find_path_uncached(const char *path, char *buf, size_t bufsize) {
    struct stat st;
    if (stat(path, &st) == 0) return path;
    char enc[512];
    if (encode_path(path, enc, sizeof enc)) {
        if (stat(enc, &st) == 0 && strlen(enc) < bufsize) {
            strcpy(buf, enc);
            return buf;
        }
        return find_case_insensitive(enc, buf, bufsize);
    }
    return find_case_insensitive(path, buf, bufsize);
}

// Rebuilds `path` component by component, matching names ignoring case.
static const char *find_case_insensitive(const char *path, char *buf, size_t bufsize) {
    size_t len = strlen(path);
    if (len + 1 > bufsize) return NULL;
    char *work = malloc(len + 1);
    if (!work) return NULL;
    memcpy(work, path, len + 1);
    buf[0] = '\0';
    size_t out = 0;
    char *comp = work;
    if (*comp == '/') { buf[out++] = '/'; buf[out] = '\0'; comp++; }
    const char *result = buf;
    while (comp && *comp) {
        char *slash = strchr(comp, '/');
        if (slash) *slash = '\0';
        DIR *d = opendir(out ? buf : ".");
        const char *match = NULL;
        struct dirent *e;
        if (d) {
            while ((e = readdir(d)))
                if (!strcasecmp(e->d_name, comp)) { match = e->d_name; break; }
        }
        if (!match || out + strlen(match) + 2 > bufsize) {
            if (d) closedir(d);
            result = NULL;
            break;
        }
        out += (size_t)snprintf(buf + out, bufsize - out, "%s%s", match, slash ? "/" : "");
        closedir(d);
        comp = slash ? slash + 1 : NULL;
    }
    free(work);
    if (result) printf("[fs] %s matched as %s (different case: slow to look up)\n", path, result);
    return result;
}

#define FIND(path)                                                             \
    char found_buf_[512];                                                      \
    const char *found_ = rgss_find_path(path, found_buf_, sizeof found_buf_);  \
    if (found_) path = (char *)found_

// __fs_read(path) -> String, or nil if it can't be opened
static mrb_value fs_read(mrb_state *mrb, mrb_value self) {
    char *path;
    mrb_get_args(mrb, "z", &path);
    FIND(path);
    FILE *f = fopen(path, "rb");
    if (!f) return mrb_nil_value();
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    mrb_value s = mrb_str_new(mrb, NULL, n > 0 ? (size_t)n : 0);
    size_t got = n > 0 ? fread(RSTRING_PTR(s), 1, (size_t)n, f) : 0;
    fclose(f);
    if ((long)got != (n > 0 ? n : 0)) mrb_raisef(mrb, E_RUNTIME_ERROR, "can't read %s", path);
    return s;
}

// __fs_write(path, data, append) -> true/false
static mrb_value fs_write(mrb_state *mrb, mrb_value self) {
    char *path;
    mrb_value data;
    mrb_bool append;
    mrb_get_args(mrb, "zSb", &path, &data, &append);
    FILE *f = fopen(path, append ? "ab" : "wb");
    if (!f) return mrb_false_value();
    size_t ok = fwrite(RSTRING_PTR(data), 1, (size_t)RSTRING_LEN(data), f);
    return mrb_bool_value(fclose(f) == 0 && ok == (size_t)RSTRING_LEN(data));
}

// __fs_stat(path) -> [is_dir, size, mtime] or nil
static mrb_value fs_stat(mrb_state *mrb, mrb_value self) {
    char *path;
    mrb_get_args(mrb, "z", &path);
    FIND(path);
    struct stat st;
    if (stat(path, &st) != 0) return mrb_nil_value();
    mrb_value v[3] = { mrb_bool_value(S_ISDIR(st.st_mode)), mrb_int_value(mrb, (mrb_int)st.st_size),
                       mrb_int_value(mrb, (mrb_int)st.st_mtime) };
    return mrb_ary_new_from_values(mrb, 3, v);
}

static mrb_value fs_delete(mrb_state *mrb, mrb_value self) {
    char *path;
    mrb_get_args(mrb, "z", &path);
    FIND(path);
    return mrb_bool_value(remove(path) == 0);
}

static mrb_value fs_mkdir(mrb_state *mrb, mrb_value self) {
    char *path;
    mrb_get_args(mrb, "z", &path);
    return mrb_bool_value(mkdir(path, 0777) == 0);
}

// __fs_list(dir) -> Array of names (without "." and ".."), or nil
static mrb_value fs_list(mrb_state *mrb, mrb_value self) {
    char *path;
    mrb_get_args(mrb, "z", &path);
    FIND(path);
    DIR *d = opendir(path);
    if (!d) return mrb_nil_value();
    mrb_value a = mrb_ary_new(mrb);
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' && (!e->d_name[1] || (e->d_name[1] == '.' && !e->d_name[2]))) continue;
        mrb_ary_push(mrb, a, mrb_str_new_cstr(mrb, e->d_name));
    }
    closedir(d);
    return a;
}

void rgss_init_fs(mrb_state *mrb) {
    struct RClass *k = mrb->kernel_module;
    mrb_define_method(mrb, k, "__fs_read", fs_read, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, k, "__fs_write", fs_write, MRB_ARGS_REQ(3));
    mrb_define_method(mrb, k, "__fs_stat", fs_stat, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, k, "__fs_delete", fs_delete, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, k, "__fs_mkdir", fs_mkdir, MRB_ARGS_REQ(1));
    mrb_define_method(mrb, k, "__fs_list", fs_list, MRB_ARGS_REQ(1));
}
