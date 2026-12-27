#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <malloc.h>
#include <kernel.h>
#include <gsKit.h>
#include <libjpg.h>
#include <png.h>

#include "ps2fceu.h"
#include "ps2art.h"

extern int FONT_WIDTH;
extern int FONT_HEIGHT;

#define ART_TEX_SIZE       256
#define ART_TEX_VRAM_ADDR  0x3C0000U  /* Top 256 KB of 4 MB GS VRAM (8KB aligned) */
#define ART_MAX_DIM        2048
#define ART_MAX_RAW_BYTES  (6 * 1024 * 1024)

static GSTEXTURE g_art_tex;
static int g_art_mem_init = 0;
static int g_art_vram_dirty = 1;
static int g_art_has_image = 0;
static int g_art_w = 0;
static int g_art_h = 0;
static char g_art_loaded_path[1280] = "";

static int ensure_art_buffer(void)
{
    size_t sz;
    if (g_art_mem_init)
        return 1;

    sz = (size_t)gsKit_texture_size_ee(ART_TEX_SIZE, ART_TEX_SIZE, GS_PSM_CT32);
    if (sz < (size_t)(ART_TEX_SIZE * ART_TEX_SIZE * 4))
        sz = (size_t)(ART_TEX_SIZE * ART_TEX_SIZE * 4);

    memset(&g_art_tex, 0, sizeof(g_art_tex));
    g_art_tex.Width = ART_TEX_SIZE;
    g_art_tex.Height = ART_TEX_SIZE;
    g_art_tex.PSM = GS_PSM_CT32;
    g_art_tex.Clut = NULL;
    g_art_tex.VramClut = 0;
    g_art_tex.Filter = GS_FILTER_LINEAR;
    g_art_tex.Vram = ART_TEX_VRAM_ADDR;
    g_art_tex.Mem = (u32 *)memalign(128, sz);
    if (!g_art_tex.Mem)
        return 0;

    memset(g_art_tex.Mem, 0, sz);
    g_art_mem_init = 1;
    g_art_vram_dirty = 1;
    return 1;
}

void PS2Art_MarkVramDirty(void)
{
    g_art_vram_dirty = 1;
}

void PS2Art_ClearImage(void)
{
    g_art_has_image = 0;
    g_art_w = 0;
    g_art_h = 0;
    g_art_loaded_path[0] = '\0';
}

static int str_ends_ci(const char *s, const char *suffix)
{
    size_t slen, xlen, i;
    if (!s || !suffix)
        return 0;
    slen = strlen(s);
    xlen = strlen(suffix);
    if (slen < xlen)
        return 0;
    s += (slen - xlen);
    for (i = 0; i < xlen; i++) {
        if (tolower((unsigned char)s[i]) != tolower((unsigned char)suffix[i]))
            return 0;
    }
    return 1;
}

int PS2Art_IsRomFile(const char *filename)
{
    if (!filename || !filename[0])
        return 0;
    return str_ends_ci(filename, ".nes") ||
           str_ends_ci(filename, ".zip") ||
           str_ends_ci(filename, ".fds") ||
           str_ends_ci(filename, ".unf") ||
           str_ends_ci(filename, ".unif");
}

void PS2Art_GetRomStem(const char *filename, char *stem_out, size_t stem_sz)
{
    const char *dot;
    size_t len;

    if (!stem_out || stem_sz == 0)
        return;
    stem_out[0] = '\0';
    if (!filename || !filename[0])
        return;

    dot = strrchr(filename, '.');
    if (dot && dot != filename)
        len = (size_t)(dot - filename);
    else
        len = strlen(filename);

    if (len >= stem_sz)
        len = stem_sz - 1;
    memcpy(stem_out, filename, len);
    stem_out[len] = '\0';
}

static int file_exists_readable(const char *filepath)
{
    FILE *fp = fopen(filepath, "rb");
    if (!fp)
        return 0;
    fclose(fp);
    return 1;
}

static void join_dir_path(const char *dir, const char *sub, char *out, size_t out_sz)
{
    size_t len;
    if (!dir || !dir[0]) {
        out[0] = '\0';
        return;
    }
    strncpy(out, dir, out_sz - 1);
    out[out_sz - 1] = '\0';
    len = strlen(out);
    while (len > 0 && (out[len - 1] == '/' || out[len - 1] == '\\'))
        out[--len] = '\0';
    if (sub && sub[0] && len + 1 + strlen(sub) < out_sz) {
        out[len++] = '/';
        strcpy(out + len, sub);
    }
}

int PS2Art_FindCached(const char *save_dir,
                      const char *rom_dir,
                      const char *rom_stem,
                      char *out_path,
                      size_t out_sz)
{
    char base[1024];
    char cand[1280];
    static const char *exts[2] = { "jpg", "png" };
    int i;

    if (!rom_stem || !rom_stem[0] || !out_path || out_sz == 0)
        return 0;
    out_path[0] = '\0';

    /* 1. <save_dir>/art/<stem>.jpg|.png */
    if (save_dir && save_dir[0]) {
        join_dir_path(save_dir, "art", base, sizeof(base));
        for (i = 0; i < 2; i++) {
            snprintf(cand, sizeof(cand), "%s/%s.%s", base, rom_stem, exts[i]);
            if (file_exists_readable(cand)) {
                strncpy(out_path, cand, out_sz - 1);
                out_path[out_sz - 1] = '\0';
                return 1;
            }
        }
    }

    /* 2. <rom_dir>/art/<stem>.jpg|.png */
    if (rom_dir && rom_dir[0] && strchr(rom_dir, '/')) {
        join_dir_path(rom_dir, "art", base, sizeof(base));
        for (i = 0; i < 2; i++) {
            snprintf(cand, sizeof(cand), "%s/%s.%s", base, rom_stem, exts[i]);
            if (file_exists_readable(cand)) {
                strncpy(out_path, cand, out_sz - 1);
                out_path[out_sz - 1] = '\0';
                return 1;
            }
        }

        /* 3. <rom_dir>/<stem>.jpg|.png */
        join_dir_path(rom_dir, "", base, sizeof(base));
        for (i = 0; i < 2; i++) {
            snprintf(cand, sizeof(cand), "%s/%s.%s", base, rom_stem, exts[i]);
            if (file_exists_readable(cand)) {
                strncpy(out_path, cand, out_sz - 1);
                out_path[out_sz - 1] = '\0';
                return 1;
            }
        }
    }

    return 0;
}

static void calc_fit_dims(int src_w, int src_h, int *dst_w, int *dst_h)
{
    if (src_w <= ART_TEX_SIZE && src_h <= ART_TEX_SIZE) {
        *dst_w = src_w;
        *dst_h = src_h;
        return;
    }
    if (src_w >= src_h) {
        *dst_w = ART_TEX_SIZE;
        *dst_h = (int)(((long long)src_h * ART_TEX_SIZE + (src_w / 2)) / src_w);
    }
    else {
        *dst_h = ART_TEX_SIZE;
        *dst_w = (int)(((long long)src_w * ART_TEX_SIZE + (src_h / 2)) / src_h);
    }
    if (*dst_w < 1) *dst_w = 1;
    if (*dst_h < 1) *dst_h = 1;
    if (*dst_w > ART_TEX_SIZE) *dst_w = ART_TEX_SIZE;
    if (*dst_h > ART_TEX_SIZE) *dst_h = ART_TEX_SIZE;
}

/* Blend RGB onto dark backdrop (16,16,24) and pack as GS CT32 (R|G<<8|B<<16|0x80<<24) */
static u32 pack_gs_rgba(unsigned int r, unsigned int g, unsigned int b, unsigned int a)
{
    if (a < 255) {
        r = (r * a + 16 * (255 - a)) / 255;
        g = (g * a + 16 * (255 - a)) / 255;
        b = (b * a + 24 * (255 - a)) / 255;
    }
    return (r & 0xFFU) | ((g & 0xFFU) << 8) | ((b & 0xFFU) << 16) | (0x80U << 24);
}

static int decode_jpg_to_art(const char *filepath)
{
    FILE *fp;
    jpgData *jpg;
    int bpp_bytes;
    size_t raw_size;
    unsigned char *raw;
    int dst_w, dst_h;
    int x, y;
    u32 *dst;

    fp = fopen(filepath, "rb");
    if (!fp)
        return 0;

    jpg = jpgOpenFILE(fp, JPG_NORMAL);
    if (!jpg) {
        fclose(fp);
        return 0;
    }

    bpp_bytes = jpg->bpp / 8;
    if (jpg->width <= 0 || jpg->height <= 0 ||
        jpg->width > ART_MAX_DIM || jpg->height > ART_MAX_DIM ||
        (bpp_bytes != 3 && bpp_bytes != 4)) {
        jpgClose(jpg);
        fclose(fp);
        return 0;
    }

    raw_size = (size_t)jpg->width * (size_t)jpg->height * (size_t)bpp_bytes;
    if (raw_size > ART_MAX_RAW_BYTES) {
        jpgClose(jpg);
        fclose(fp);
        return 0;
    }

    raw = (unsigned char *)malloc(raw_size);
    if (!raw) {
        jpgClose(jpg);
        fclose(fp);
        return 0;
    }

    if (jpgReadImage(jpg, raw) == -1) {
        free(raw);
        jpgClose(jpg);
        fclose(fp);
        return 0;
    }

    calc_fit_dims(jpg->width, jpg->height, &dst_w, &dst_h);
    dst = g_art_tex.Mem;
    for (y = 0; y < dst_h; y++) {
        int sy = (int)(((long long)y * jpg->height) / dst_h);
        const unsigned char *row = raw + ((size_t)sy * (size_t)jpg->width * (size_t)bpp_bytes);
        u32 *out = dst + (y * ART_TEX_SIZE);
        for (x = 0; x < dst_w; x++) {
            int sx = (int)(((long long)x * jpg->width) / dst_w);
            const unsigned char *p = row + (sx * bpp_bytes);
            out[x] = pack_gs_rgba(p[0], p[1], p[2], 255);
        }
    }

    free(raw);
    jpgClose(jpg);
    fclose(fp);

    g_art_w = dst_w;
    g_art_h = dst_h;
    return 1;
}

static int decode_png_to_art(const char *filepath)
{
    FILE *fp;
    unsigned char sig[8];
    png_structp png_ptr = NULL;
    png_infop info_ptr = NULL;
    png_uint_32 w, h;
    int bit_depth, color_type, interlace_type;
    int dst_w, dst_h;
    png_size_t rowbytes;
    int y, x;
    u32 *dst;

    fp = fopen(filepath, "rb");
    if (!fp)
        return 0;

    if (fread(sig, 1, 8, fp) != 8 || png_sig_cmp(sig, 0, 8) != 0) {
        fclose(fp);
        return 0;
    }

    png_ptr = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png_ptr) {
        fclose(fp);
        return 0;
    }

    info_ptr = png_create_info_struct(png_ptr);
    if (!info_ptr) {
        png_destroy_read_struct(&png_ptr, NULL, NULL);
        fclose(fp);
        return 0;
    }

    if (setjmp(png_jmpbuf(png_ptr))) {
        png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
        fclose(fp);
        return 0;
    }

    png_init_io(png_ptr, fp);
    png_set_sig_bytes(png_ptr, 8);
    png_read_info(png_ptr, info_ptr);

    png_get_IHDR(png_ptr, info_ptr, &w, &h, &bit_depth, &color_type, &interlace_type, NULL, NULL);
    if (w == 0 || h == 0 || w > ART_MAX_DIM || h > ART_MAX_DIM) {
        png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
        fclose(fp);
        return 0;
    }

    /* Normalize to 8-bit RGBA */
    if (bit_depth == 16)
        png_set_strip_16(png_ptr);
    if (color_type == PNG_COLOR_TYPE_PALETTE)
        png_set_palette_to_rgb(png_ptr);
    if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8)
        png_set_expand_gray_1_2_4_to_8(png_ptr);
    if (png_get_valid(png_ptr, info_ptr, PNG_INFO_tRNS))
        png_set_tRNS_to_alpha(png_ptr);
    if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA)
        png_set_gray_to_rgb(png_ptr);
    if (color_type == PNG_COLOR_TYPE_RGB ||
        color_type == PNG_COLOR_TYPE_GRAY ||
        color_type == PNG_COLOR_TYPE_PALETTE)
        png_set_filler(png_ptr, 0xFF, PNG_FILLER_AFTER);

    png_read_update_info(png_ptr, info_ptr);
    rowbytes = png_get_rowbytes(png_ptr, info_ptr);
    calc_fit_dims((int)w, (int)h, &dst_w, &dst_h);
    dst = g_art_tex.Mem;

    if (interlace_type == PNG_INTERLACE_NONE) {
        /* Stream row-by-row with tiny RAM footprint */
        unsigned char *row_buf = (unsigned char *)malloc(rowbytes);
        int next_dy = 0;
        if (!row_buf) {
            png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
            fclose(fp);
            return 0;
        }
        for (y = 0; y < (int)h; y++) {
            png_read_row(png_ptr, row_buf, NULL);
            while (next_dy < dst_h) {
                int target_sy = (int)(((long long)next_dy * (int)h) / dst_h);
                if (target_sy == y) {
                    u32 *out = dst + (next_dy * ART_TEX_SIZE);
                    for (x = 0; x < dst_w; x++) {
                        int sx = (int)(((long long)x * (int)w) / dst_w);
                        const unsigned char *p = row_buf + (sx * 4);
                        out[x] = pack_gs_rgba(p[0], p[1], p[2], p[3]);
                    }
                    next_dy++;
                }
                else {
                    break;
                }
            }
        }
        free(row_buf);
    }
    else {
        /* Interlaced fallback: cap size tightly */
        size_t total;
        unsigned char *full_buf;
        png_bytep *row_ptrs;
        if (w > 640 || h > 640) {
            png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
            fclose(fp);
            return 0;
        }
        total = rowbytes * (size_t)h;
        full_buf = (unsigned char *)malloc(total);
        row_ptrs = (png_bytep *)malloc(sizeof(png_bytep) * (size_t)h);
        if (!full_buf || !row_ptrs) {
            if (full_buf) free(full_buf);
            if (row_ptrs) free(row_ptrs);
            png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
            fclose(fp);
            return 0;
        }
        for (y = 0; y < (int)h; y++)
            row_ptrs[y] = full_buf + ((size_t)y * rowbytes);
        png_read_image(png_ptr, row_ptrs);
        for (y = 0; y < dst_h; y++) {
            int sy = (int)(((long long)y * (int)h) / dst_h);
            const unsigned char *row = row_ptrs[sy];
            u32 *out = dst + (y * ART_TEX_SIZE);
            for (x = 0; x < dst_w; x++) {
                int sx = (int)(((long long)x * (int)w) / dst_w);
                const unsigned char *p = row + (sx * 4);
                out[x] = pack_gs_rgba(p[0], p[1], p[2], p[3]);
            }
        }
        free(row_ptrs);
        free(full_buf);
    }

    png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
    fclose(fp);

    g_art_w = dst_w;
    g_art_h = dst_h;
    return 1;
}

int PS2Art_LoadImageFile(GSGLOBAL *gsGlobal, const char *filepath)
{
    int ok = 0;

    if (!filepath || !filepath[0]) {
        PS2Art_ClearImage();
        return 0;
    }

    if (g_art_has_image && strcmp(g_art_loaded_path, filepath) == 0) {
        if (g_art_vram_dirty && g_art_mem_init) {
            FlushCache(0);
            gsKit_texture_upload(gsGlobal, &g_art_tex);
            g_art_vram_dirty = 0;
        }
        return 1;
    }

    if (!ensure_art_buffer()) {
        PS2Art_ClearImage();
        return 0;
    }

    if (str_ends_ci(filepath, ".jpg") || str_ends_ci(filepath, ".jpeg"))
        ok = decode_jpg_to_art(filepath);
    else if (str_ends_ci(filepath, ".png"))
        ok = decode_png_to_art(filepath);

    if (!ok) {
        PS2Art_ClearImage();
        return 0;
    }

    strncpy(g_art_loaded_path, filepath, sizeof(g_art_loaded_path) - 1);
    g_art_loaded_path[sizeof(g_art_loaded_path) - 1] = '\0';
    g_art_has_image = 1;

    FlushCache(0);
    gsKit_texture_upload(gsGlobal, &g_art_tex);
    g_art_vram_dirty = 0;
    return 1;
}

static void draw_border_rect(GSGLOBAL *gsGlobal, int x1, int y1, int x2, int y2, int t, int z, u64 col)
{
    gsKit_prim_sprite(gsGlobal, (float)x1, (float)y1, (float)x2, (float)(y1 + t), z, col);
    gsKit_prim_sprite(gsGlobal, (float)x1, (float)y1, (float)(x1 + t), (float)y2, z, col);
    gsKit_prim_sprite(gsGlobal, (float)(x2 - t), (float)y1, (float)x2, (float)y2, z, col);
    gsKit_prim_sprite(gsGlobal, (float)x1, (float)(y2 - t), (float)x2, (float)y2, z, col);
}

static void draw_centered_clipped(const char *text, int cx, int y, int max_px, int z, u64 col)
{
    char tmp[48];
    int max_chars;
    int len;
    int w;

    if (!text || !text[0])
        return;

    max_chars = max_px / FONT_WIDTH;
    if (max_chars < 1)
        return;
    if (max_chars > (int)sizeof(tmp) - 1)
        max_chars = (int)sizeof(tmp) - 1;

    strncpy(tmp, text, (size_t)max_chars);
    tmp[max_chars] = '\0';
    len = (int)strlen(tmp);
    w = len * FONT_WIDTH;
    printXY(tmp, cx - (w / 2), y, z, col, 1, 0);
}

void PS2Art_DrawPanel(GSGLOBAL *gsGlobal,
                      int x1, int y1, int x2, int y2,
                      const char *status_text,
                      int autofetch_on,
                      u64 frame_color,
                      u64 text_color,
                      u64 highlight_color)
{
    int pw = x2 - x1;
    int ph = y2 - y1;
    int cx = x1 + (pw / 2);
    int footer_h = (ph < 180) ? 34 : 44;
    int box_x1 = x1 + 8;
    int box_y1 = y1 + 8;
    int box_x2 = x2 - 8;
    int box_y2 = y2 - footer_h;
    int box_w = box_x2 - box_x1;
    int box_h = box_y2 - box_y1;
    u64 panel_bg = GS_SETREG_RGBA(0x0C, 0x0C, 0x16, 0x00);
    u64 slot_bg  = GS_SETREG_RGBA(0x18, 0x18, 0x24, 0x00);

    if (pw < 60 || ph < 60)
        return;

    /* Outer panel frame + backdrop */
    gsKit_prim_sprite(gsGlobal, (float)x1, (float)y1, (float)x2, (float)y2, 2, panel_bg);
    draw_border_rect(gsGlobal, x1, y1, x2, y2, 2, 3, frame_color);

    /* Inner artwork viewport */
    if (box_w > 16 && box_h > 16) {
        gsKit_prim_sprite(gsGlobal, (float)box_x1, (float)box_y1, (float)box_x2, (float)box_y2, 3, slot_bg);
        draw_border_rect(gsGlobal, box_x1, box_y1, box_x2, box_y2, 1, 4, GS_SETREG_RGBA(0x60, 0x60, 0x80, 0x00));

        if (g_art_has_image && g_art_w > 0 && g_art_h > 0 && g_art_mem_init) {
            int avail_w = box_w - 4;
            int avail_h = box_h - 4;
            int draw_w = avail_w;
            int draw_h = (int)(((long long)g_art_h * avail_w) / g_art_w);
            int dx1, dy1;

            if (g_art_vram_dirty) {
                FlushCache(0);
                gsKit_texture_upload(gsGlobal, &g_art_tex);
                g_art_vram_dirty = 0;
            }

            if (draw_h > avail_h) {
                draw_h = avail_h;
                draw_w = (int)(((long long)g_art_w * avail_h) / g_art_h);
            }
            dx1 = box_x1 + ((box_w - draw_w) / 2);
            dy1 = box_y1 + ((box_h - draw_h) / 2);

            gsKit_prim_sprite_texture(gsGlobal, &g_art_tex,
                                        (float)dx1,
                                        (float)dy1,
                                        0.0f,
                                        0.0f,
                                        (float)(dx1 + draw_w),
                                        (float)(dy1 + draw_h),
                                        (float)g_art_w,
                                        (float)g_art_h,
                                        5,
                                        GS_SETREG_RGBA(0x80, 0x80, 0x80, 0x00));
        }
        else {
            draw_centered_clipped("NO ART", cx, box_y1 + (box_h / 2) - (FONT_HEIGHT / 2),
                                  box_w - 8, 5, GS_SETREG_RGBA(0x90, 0x90, 0xA8, 0x00));
        }
    }

    /* Footer: status + R1 hint */
    if (status_text && status_text[0]) {
        draw_centered_clipped(status_text, cx, box_y2 + 4, pw - 10, 5, highlight_color);
    }
    if (ph >= 180) {
        draw_centered_clipped(autofetch_on ? "SQ:Search R1:Auto" : "SQ:Search  R1:Art",
                              cx, box_y2 + 4 + FONT_HEIGHT + 2, pw - 10, 5, text_color);
    }
    else {
        draw_centered_clipped("SQ:Search R1:Art", cx, box_y2 + 4 + FONT_HEIGHT, pw - 10, 5, text_color);
    }
}
