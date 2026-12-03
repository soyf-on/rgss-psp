// Minimal file system primitives behind File/Dir in ruby/file.rb (mruby-io
// isn't built: it doesn't support the PSP). Paths are relative to the game
// folder.
#include "rgss.h"

#include <mruby/array.h>
#include <mruby/string.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

// __fs_read(path) -> String, or nil if it can't be opened
static mrb_value fs_read(mrb_state *mrb, mrb_value self) {
    char *path;
    mrb_get_args(mrb, "z", &path);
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
    struct stat st;
    if (stat(path, &st) != 0) return mrb_nil_value();
    mrb_value v[3] = { mrb_bool_value(S_ISDIR(st.st_mode)), mrb_int_value(mrb, (mrb_int)st.st_size),
                       mrb_int_value(mrb, (mrb_int)st.st_mtime) };
    return mrb_ary_new_from_values(mrb, 3, v);
}

static mrb_value fs_delete(mrb_state *mrb, mrb_value self) {
    char *path;
    mrb_get_args(mrb, "z", &path);
    return mrb_bool_value(remove(path) == 0);
}

static mrb_value fs_mkdir(mrb_state *mrb, mrb_value self) {
    char *path;
    mrb_get_args(mrb, "z", &path);
#ifdef PSP
    return mrb_bool_value(mkdir(path, 0777) == 0);
#else
    return mrb_bool_value(mkdir(path, 0777) == 0);
#endif
}

// __fs_list(dir) -> Array of names (without "." and ".."), or nil
static mrb_value fs_list(mrb_state *mrb, mrb_value self) {
    char *path;
    mrb_get_args(mrb, "z", &path);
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
