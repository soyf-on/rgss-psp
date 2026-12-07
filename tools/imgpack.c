#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
// Pre-decodes a game's PNG images for the PSP build (part of the converter).
//
//   cc -O2 tools/imgpack.c -lpng -llz4 -lm -o build/imgpack
//   build/imgpack GAME_DIR          (a copy of the game, never the Steam folder)
//
// For every Graphics/**/*.png (and .jpg/.bmp) it writes <name>.rgi next to it: the pixels
// exactly as the engine's PNG loader (src/rgss/bitmap.c) would produce them
// -- 16-bit 5551 for images whose pixels are all fully opaque or fully
// transparent (except titles, parallaxes, pictures and battlebacks), else
// 32-bit RGBA -- with rows padded like the engine's textures, LZ4 compressed.
// Loading one is a read plus a fast decompress instead of PNG decoding, which
// is slow on the PSP (map changes spent seconds on it).
//
// File: "RGI1", u16 width, u16 height, u8 bytes per pixel (2 or 4), u8 0,
// u16 stride (pixels per row), u32 raw size, u32 compressed size, data.
// Unchanged images (an .rgi newer than its .png) are skipped.
#include <ctype.h>
#include <ftw.h>
#include <lz4hc.h>
#include <png.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

// JPEG/BMP: decoded the way the engine decodes them (stb_image, the same
// settings as src/rgss/bitmap.c), always 32-bit like its loader for them.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_NO_STDIO
#include "../vendor/stb/stb_image.h"

static int packed, skipped, failed;

static uint16_t px_to16(uint32_t p) { // same as plat_px_to16 (src/platform.h)
    return (uint16_t)(((p >> 3) & 0x1F) | (((p >> 11) & 0x1F) << 5) | (((p >> 19) & 0x1F) << 10) | ((p >> 31) << 15));
}

static void put16(unsigned char *p, unsigned v) { p[0] = v & 0xFF; p[1] = v >> 8; }
static void put32(unsigned char *p, unsigned long v) { put16(p, v & 0xFFFF); put16(p + 2, (v >> 16) & 0xFFFF); }

static int write_rgi(unsigned char *rgba, unsigned w, unsigned h, int allow16, const char *out_path);

static int pack_other(const char *path, const char *out_path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *file = len > 0 ? malloc((size_t)len) : NULL;
    int ok = file && fread(file, 1, (size_t)len, f) == (size_t)len;
    fclose(f);
    int w, h, comp;
    unsigned char *img = ok ? stbi_load_from_memory(file, (int)len, &w, &h, &comp, 4) : NULL;
    free(file);
    if (!img) return 0;
    unsigned char *rgba = malloc((size_t)w * h * 4); // (write_rgi frees it)
    memcpy(rgba, img, (size_t)w * h * 4);
    stbi_image_free(img);
    return write_rgi(rgba, (unsigned)w, (unsigned)h, 0, out_path);
}

static int pack(const char *png_path, const char *out_path) {
    FILE *f = fopen(png_path, "rb");
    if (!f) return 0;
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    png_infop info = png_create_info_struct(png);
    unsigned char *rgba = NULL, *raw = NULL, *comp = NULL;
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, NULL);
        fclose(f);
        free(rgba); free(raw); free(comp);
        return 0;
    }
    png_init_io(png, f);
    // the same leniency and transforms as the engine's loader
    png_set_benign_errors(png, 1);
#ifdef PNG_SET_OPTION_SUPPORTED
    png_set_option(png, PNG_SKIP_sRGB_CHECK_PROFILE, PNG_OPTION_ON);
#endif
    static const png_byte ignore_chunks[] = { 'i', 'C', 'C', 'P', 0, 's', 'R', 'G', 'B', 0, 'c', 'H', 'R', 'M', 0,
                                              'g', 'A', 'M', 'A', 0 };
    png_set_keep_unknown_chunks(png, PNG_HANDLE_CHUNK_NEVER, ignore_chunks, 4);
    png_read_info(png, info);
    png_uint_32 w = png_get_image_width(png, info), h = png_get_image_height(png, info);
    int type = png_get_color_type(png, info), depth = png_get_bit_depth(png, info);
    if (type == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
    if (type == PNG_COLOR_TYPE_GRAY && depth < 8) png_set_expand_gray_1_2_4_to_8(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
    if (depth == 16) png_set_strip_16(png);
    if (type == PNG_COLOR_TYPE_GRAY || type == PNG_COLOR_TYPE_GRAY_ALPHA) png_set_gray_to_rgb(png);
    if (!(type & PNG_COLOR_MASK_ALPHA) && !png_get_valid(png, info, PNG_INFO_tRNS))
        png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
    int interlaced = png_get_interlace_type(png, info) != PNG_INTERLACE_NONE;
    png_set_interlace_handling(png);
    png_read_update_info(png, info);
    if (w == 0 || h == 0 || w > 4096 || h > 4096) longjmp(png_jmpbuf(png), 1);
    rgba = malloc((size_t)w * h * 4);
    png_bytep *rows = malloc(sizeof(png_bytep) * h);
    for (png_uint_32 y = 0; y < h; y++) rows[y] = rgba + (size_t)y * w * 4;
    png_read_image(png, rows);
    png_read_end(png, NULL);
    free(rows);
    png_destroy_read_struct(&png, &info, NULL);
    fclose(f);

    // 16-bit like the engine: allowed folder, not interlaced, binary alpha
    char lower[1024];
    size_t n = 0;
    for (; png_path[n] && n < sizeof lower - 1; n++) lower[n] = (char)tolower((unsigned char)png_path[n]);
    lower[n] = '\0';
    int allow16 = !strstr(lower, "titles") && !strstr(lower, "parallaxes") && !strstr(lower, "pictures") &&
                  !strstr(lower, "battlebacks") && !interlaced;
    return write_rgi(rgba, w, h, allow16, out_path);
}

// The pixels (freed here) as an .rgi: 16-bit if allowed and every pixel is
// fully opaque or fully transparent, else 32-bit.
static int write_rgi(unsigned char *rgba, unsigned w, unsigned h, int allow16, const char *out_path) {
    unsigned char *raw = NULL, *comp = NULL;
    if (allow16)
        for (size_t i = 0; i < (size_t)w * h; i++) {
            unsigned a = rgba[i * 4 + 3];
            if (a != 0 && a != 255) { allow16 = 0; break; }
        }
    int bpp = allow16 ? 2 : 4;
    unsigned stride = (w + 15) & ~15u;
    size_t raw_size = (size_t)stride * h * bpp;
    raw = calloc(1, raw_size);
    for (unsigned y = 0; y < h; y++)
        for (unsigned x = 0; x < w; x++) {
            const unsigned char *s = rgba + ((size_t)y * w + x) * 4;
            unsigned char *d = raw + ((size_t)y * stride + x) * bpp;
            if (bpp == 4) memcpy(d, s, 4);
            else {
                uint32_t p = s[0] | s[1] << 8 | s[2] << 16 | (uint32_t)s[3] << 24;
                put16(d, s[3] ? px_to16(p) : 0);
            }
        }
    int cap = LZ4_compressBound((int)raw_size);
    comp = malloc((size_t)cap);
    int clen = LZ4_compress_HC((const char *)raw, (char *)comp, (int)raw_size, cap, LZ4HC_CLEVEL_DEFAULT);
    if (clen <= 0) { free(rgba); free(raw); free(comp); return 0; }
    unsigned char hdr[20];
    memcpy(hdr, "RGI1", 4);
    put16(hdr + 4, w);
    put16(hdr + 6, h);
    hdr[8] = (unsigned char)bpp;
    hdr[9] = 0;
    put16(hdr + 10, stride);
    put32(hdr + 12, raw_size);
    put32(hdr + 16, (unsigned long)clen);
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", out_path);
    FILE *o = fopen(tmp, "wb");
    int ok = o && fwrite(hdr, 1, 20, o) == 20 && fwrite(comp, 1, (size_t)clen, o) == (size_t)clen;
    if (o) fclose(o);
    if (ok) ok = rename(tmp, out_path) == 0;
    else remove(tmp);
    free(rgba); free(raw); free(comp);
    return ok;
}

static int visit(const char *path, const struct stat *st, int kind, struct FTW *ftw) {
    (void)ftw;
    if (kind != FTW_F) return 0;
    size_t len = strlen(path);
    if (len < 5) return 0;
    int png = strcasecmp(path + len - 4, ".png") == 0;
    if (!png && strcasecmp(path + len - 4, ".jpg") != 0 && strcasecmp(path + len - 4, ".bmp") != 0) return 0;
    char out[1100];
    snprintf(out, sizeof out, "%.*s.rgi", (int)(len - 4), path);
    struct stat ost;
    if (stat(out, &ost) == 0 && ost.st_mtime >= st->st_mtime) { skipped++; return 0; }
    if (png ? pack(path, out) : pack_other(path, out)) packed++;
    else { failed++; fprintf(stderr, "can't pack %s\n", path); }
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s GAME_DIR\n", argv[0]);
        return 1;
    }
    char real[4096], graphics[4200];
    if (!realpath(argv[1], real)) { perror(argv[1]); return 1; }
    if (strstr(real, "/steamapps/")) { // never write into a Steam install
        fprintf(stderr, "refusing: %s is inside a Steam library\n", real);
        return 1;
    }
    snprintf(graphics, sizeof graphics, "%s/Graphics", real);
    // FTW_PHYS: don't follow symlinks (one pointing into Steam must not be written through)
    if (nftw(graphics, visit, 16, FTW_PHYS) != 0) { perror(graphics); return 1; }
    printf("packed %d, unchanged %d, failed %d\n", packed, skipped, failed);
    return failed ? 1 : 0;
}
