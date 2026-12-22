#ifndef MINIAUDIO_IMPLEMENTATION
/* Only define if you are NOT already compiling miniaudio.c / linking libminiaudio.a */
/* #define MINIAUDIO_IMPLEMENTATION */
#endif
#include "miniaudio.h"

#ifndef _WIN32_IE
#define _WIN32_IE 0x0500
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0501
#endif

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>

#include <ctype.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _MSC_VER
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "msimg32.lib")
#endif

#define TIMER_TICK_ID 1
#define TIMER_TICK_MS 250
#define ICON_SIZE     24
#define MAX_BTN_META  32
#define MAX_ICON_CACHE 64

#define IDI_APP_ICON 101

enum {
    IDC_THEME_BTN = 1001,
    IDC_POS_SLIDER,
    IDC_PREV_BTN,
    IDC_PLAY_BTN,
    IDC_STOP_BTN,
    IDC_NEXT_BTN,
    IDC_SHUFFLE_BTN,
    IDC_LOOP_BTN,
    IDC_VOL_SLIDER,
    IDC_LISTBOX,
    IDC_ADD_BTN,
    IDC_LOAD_M3U_BTN,
    IDC_SAVE_M3U_BTN,
    IDC_UP_BTN,
    IDC_DOWN_BTN,
    IDC_REM_BTN,
    IDC_CLR_BTN
};

typedef enum {
    LOOP_OFF = 0,
    LOOP_ALL = 1,
    LOOP_ONE = 2
} LoopMode;

typedef struct {
    char* path;
    char* title;
} PlaylistItem;

typedef struct {
    int dark_mode;
} PlayerConfig;

typedef struct {
    unsigned char r, g, b, a;
} RGBA8;

typedef struct {
    int w;
    int h;
    RGBA8* px;
} PrettyCanvas;

typedef int (*InsideFn)(float x, float y, const void* ctx);

typedef struct {
    char key[64];
    HBITMAP hbm;
} IconEntry;

typedef struct {
    IconEntry entries[MAX_ICON_CACHE];
    int count;
} ButtonIconBank;

typedef struct {
    HWND btn;
    HBITMAP hbm;
    char tip[64];
} ButtonMeta;

typedef struct {
    COLORREF bg;
    COLORREF panel_bg;
    COLORREF btn_bg;
    COLORREF list_bg;
    COLORREF fg;
    COLORREF accent;
    COLORREF border;
} ThemePalette;

typedef struct AudioPlayer AudioPlayer;

typedef struct {
    AudioPlayer* player;
    int is_volume;
    int dragging;
} TrackbarSubclassData;

struct AudioPlayer {
    ma_engine engine;
    ma_sound sound;
    int engine_ready;
    int sound_loaded;
    int is_playing;
    int user_seeking;
    int shuffle_enabled;
    int dark_mode;
    LoopMode loop_mode;

    ma_uint64 cached_length_frames;
    int last_slider_pos;
    char last_time_label[64];
    double seek_cooldown_until;

    char status_file_path[MAX_PATH];
    char last_written_status[MAX_PATH];

    PlaylistItem* playlist;
    int playlist_count;
    int playlist_cap;

    int* shuffle_order;
    int shuffle_count;
    int shuffle_cap;

    int current_index;
    int shuffle_pos;
    unsigned int rng_state;

    ButtonIconBank icons;
    HWND hwnd;
    HWND title_hwnd;
    HWND theme_btn;
    HWND pos_slider;
    HWND time_hwnd;
    HWND prev_btn;
    HWND play_btn;
    HWND stop_btn;
    HWND next_btn;
    HWND shuffle_btn;
    HWND loop_btn;
    HWND vol_icon;
    HWND vol_slider;
    HWND vol_text;
    HWND list_box;

    HWND add_btn;
    HWND load_m3u_btn;
    HWND save_m3u_btn;
    HWND up_btn;
    HWND down_btn;
    HWND rem_btn;
    HWND clr_btn;

    HFONT ui_font;
    HBRUSH bg_brush;
    HBRUSH panel_brush;
    HBRUSH list_brush;

    ButtonMeta btn_meta[MAX_BTN_META];
    int btn_meta_count;
    HWND tooltip_hwnd;
};

/* --- Utility helpers --- */

static char* str_dup_c(const char* s) {
    size_t len;
    char* copy;
    if (!s) s = "";
    len = strlen(s);
    copy = (char*)malloc(len + 1);
    if (copy) {
        memcpy(copy, s, len + 1);
    }
    return copy;
}

static char* trim_cr_lf(char* s) {
    char* end;
    while (*s && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')) {
        s++;
    }
    if (*s == '\0') return s;
    end = s + strlen(s) - 1;
    while (end > s && (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n')) {
        *end = '\0';
        end--;
    }
    return s;
}

static void to_lower_ascii_inplace(char* s) {
    for (; *s; ++s) {
        if (*s >= 'A' && *s <= 'Z') {
            *s = (char)(*s - 'A' + 'a');
        }
    }
}

static void normalize_slashes_inplace(char* s) {
    for (; *s; ++s) {
        if (*s == '/') *s = '\\';
    }
}

static int is_abs_win_path(const char* p) {
    if (!p || p[0] == '\0') return 0;
    if (p[1] == ':') return 1;
    if ((p[0] == '/' && p[1] == '/') || (p[0] == '\\' && p[1] == '\\')) return 1;
    return 0;
}

static void dir_from_path(const char* path, char* out, size_t out_sz) {
    const char* last_fwd = strrchr(path, '/');
    const char* last_bck = strrchr(path, '\\');
    const char* last = last_fwd > last_bck ? last_fwd : last_bck;
    if (!last) {
        if (out_sz > 0) out[0] = '\0';
        return;
    }
    {
        size_t len = (size_t)(last - path + 1);
        if (len >= out_sz) len = out_sz - 1;
        memcpy(out, path, len);
        out[len] = '\0';
    }
}

static const char* basename_from_path(const char* path) {
    const char* last_fwd = strrchr(path, '/');
    const char* last_bck = strrchr(path, '\\');
    const char* last = last_fwd > last_bck ? last_fwd : last_bck;
    return last ? (last + 1) : path;
}

static void stem_from_path(const char* path, char* out, size_t out_sz) {
    const char* base = basename_from_path(path);
    const char* dot = strrchr(base, '.');
    size_t len;
    if (!dot || dot == base) {
        len = strlen(base);
    } else {
        len = (size_t)(dot - base);
    }
    if (len >= out_sz) len = out_sz - 1;
    memcpy(out, base, len);
    out[len] = '\0';
}

static void strip_mp3_suffix_inplace(char* s) {
    size_t len = strlen(s);
    if (len >= 4) {
        char tail[5];
        memcpy(tail, s + len - 4, 5);
        to_lower_ascii_inplace(tail);
        if (strcmp(tail, ".mp3") == 0) {
            s[len - 4] = '\0';
        }
    }
}

static void format_time(double seconds, char* buf, size_t buf_sz) {
    int total, mins, secs;
    if (seconds < 0.0) seconds = 0.0;
    total = (int)seconds;
    mins = total / 60;
    secs = total % 60;
    snprintf(buf, buf_sz, "%02d:%02d", mins, secs);
}

static void get_status_file_path(char* out, size_t out_sz) {
    char temp_dir[MAX_PATH];
    DWORD len = GetTempPathA(MAX_PATH, temp_dir);
    if (len > 0 && len < MAX_PATH) {
        size_t n = strlen(temp_dir);
        if (n > 0 && temp_dir[n - 1] != '\\' && temp_dir[n - 1] != '/' && n + 1 < MAX_PATH) {
            temp_dir[n++] = '\\';
            temp_dir[n] = '\0';
        }
        snprintf(out, out_sz, "%sbmp.txt", temp_dir);
    } else {
        snprintf(out, out_sz, "bmp.txt");
    }
}

static void get_config_file_path(char* out, size_t out_sz) {
    char profile[MAX_PATH];
    DWORD len = GetEnvironmentVariableA("USERPROFILE", profile, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        size_t n = strlen(profile);
        if (n > 0 && profile[n - 1] != '\\' && profile[n - 1] != '/' && n + 1 < MAX_PATH) {
            profile[n++] = '\\';
            profile[n] = '\0';
        }
        snprintf(out, out_sz, "%s.bmprc", profile);
        return;
    }
    {
        char drive[MAX_PATH], path[MAX_PATH];
        DWORD dlen = GetEnvironmentVariableA("HOMEDRIVE", drive, MAX_PATH);
        DWORD plen = GetEnvironmentVariableA("HOMEPATH", path, MAX_PATH);
        if (dlen > 0 && plen > 0 && dlen < MAX_PATH && plen < MAX_PATH) {
            size_t n = strlen(path);
            if (n > 0 && path[n - 1] != '\\' && path[n - 1] != '/' && n + 1 < MAX_PATH) {
                path[n++] = '\\';
                path[n] = '\0';
            }
            snprintf(out, out_sz, "%s%s.bmprc", drive, path);
            return;
        }
    }
    snprintf(out, out_sz, ".bmprc");
}

static PlayerConfig load_config(void) {
    PlayerConfig cfg;
    char cfg_path[MAX_PATH];
    FILE* fp;
    char line[512];

    cfg.dark_mode = 1;
    get_config_file_path(cfg_path, sizeof(cfg_path));
    fp = fopen(cfg_path, "r");
    if (!fp) return cfg;

    while (fgets(line, sizeof(line), fp)) {
        char* t = trim_cr_lf(line);
        char* eq;
        char* key;
        char* val;
        if (t[0] == '\0' || t[0] == '#' || t[0] == ';') continue;
        eq = strchr(t, '=');
        if (!eq) continue;
        *eq = '\0';
        key = trim_cr_lf(t);
        val = trim_cr_lf(eq + 1);
        to_lower_ascii_inplace(key);
        to_lower_ascii_inplace(val);
        if (strcmp(key, "theme") == 0 || strcmp(key, "mode") == 0) {
            if (strcmp(val, "dark") == 0 || strcmp(val, "1") == 0 || strcmp(val, "true") == 0) {
                cfg.dark_mode = 1;
            } else if (strcmp(val, "light") == 0 || strcmp(val, "0") == 0 || strcmp(val, "false") == 0) {
                cfg.dark_mode = 0;
            }
        }
    }
    fclose(fp);
    return cfg;
}

static void save_config(const PlayerConfig* cfg) {
    char cfg_path[MAX_PATH];
    FILE* fp;
    get_config_file_path(cfg_path, sizeof(cfg_path));
    fp = fopen(cfg_path, "w");
    if (!fp) return;
    fprintf(fp, "# BMP MP3 Player configuration\n");
    fprintf(fp, "theme=%s\n", cfg->dark_mode ? "dark" : "light");
    fclose(fp);
}

static unsigned int rng_next(unsigned int* state) {
    unsigned int x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static int clamp_int(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float clamp_float(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static double clamp_double(double v, double lo, double hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

/* --- 4x Supersampled In-Memory Icon Rasterizer --- */

static int canvas_init(PrettyCanvas* c, int w, int h) {
    c->w = w;
    c->h = h;
    c->px = (RGBA8*)calloc((size_t)w * (size_t)h, sizeof(RGBA8));
    return c->px != NULL;
}

static void canvas_free(PrettyCanvas* c) {
    free(c->px);
    c->px = NULL;
}

static void canvas_blend_pixel(PrettyCanvas* c, int x, int y, RGBA8 src) {
    RGBA8* dst;
    float sa, da, out_a, r, g, b;
    if (x < 0 || y < 0 || x >= c->w || y >= c->h || src.a == 0) return;
    dst = &c->px[(size_t)y * (size_t)c->w + (size_t)x];
    sa = (float)src.a / 255.0f;
    da = (float)dst->a / 255.0f;
    out_a = sa + da * (1.0f - sa);
    if (out_a <= 1e-6f) {
        dst->r = dst->g = dst->b = dst->a = 0;
        return;
    }
    r = ((float)src.r * sa + (float)dst->r * da * (1.0f - sa)) / out_a;
    g = ((float)src.g * sa + (float)dst->g * da * (1.0f - sa)) / out_a;
    b = ((float)src.b * sa + (float)dst->b * da * (1.0f - sa)) / out_a;
    dst->r = (unsigned char)r;
    dst->g = (unsigned char)g;
    dst->b = (unsigned char)b;
    dst->a = (unsigned char)clamp_float(out_a * 255.0f, 0.0f, 255.0f);
}

static void canvas_raster_ssaa(PrettyCanvas* c, float minX, float maxX, float minY, float maxY,
                               RGBA8 color, InsideFn inside, const void* ctx) {
    const int GRID = 4;
    int x0 = clamp_int((int)floorf(minX), 0, c->w - 1);
    int x1 = clamp_int((int)ceilf(maxX), 0, c->w - 1);
    int y0 = clamp_int((int)floorf(minY), 0, c->h - 1);
    int y1 = clamp_int((int)ceilf(maxY), 0, c->h - 1);
    int x, y, sx, sy;

    for (y = y0; y <= y1; ++y) {
        for (x = x0; x <= x1; ++x) {
            int hits = 0;
            for (sy = 0; sy < GRID; ++sy) {
                float py = (float)y + ((float)sy + 0.5f) / (float)GRID;
                for (sx = 0; sx < GRID; ++sx) {
                    float px = (float)x + ((float)sx + 0.5f) / (float)GRID;
                    if (inside(px, py, ctx)) hits++;
                }
            }
            if (hits > 0) {
                float alpha = (float)hits / (float)(GRID * GRID);
                RGBA8 col = color;
                col.a = (unsigned char)floorf((float)color.a * alpha + 0.5f);
                canvas_blend_pixel(c, x, y, col);
            }
        }
    }
}

typedef struct { float x, y, rw, rh, r; } RoundRectCtx;
static int inside_round_rect(float px, float py, const void* pctx) {
    const RoundRectCtx* rc = (const RoundRectCtx*)pctx;
    float cx = clamp_float(px, rc->x + rc->r, rc->x + rc->rw - rc->r);
    float cy = clamp_float(py, rc->y + rc->r, rc->y + rc->rh - rc->r);
    float dx = px - cx;
    float dy = py - cy;
    return (dx * dx + dy * dy) <= rc->r * rc->r;
}

static void canvas_fill_round_rect(PrettyCanvas* c, float x, float y, float rw, float rh, float rad, RGBA8 color) {
    RoundRectCtx ctx;
    float min_half = (rw < rh ? rw : rh) * 0.5f;
    ctx.x = x;
    ctx.y = y;
    ctx.rw = rw;
    ctx.rh = rh;
    ctx.r = rad < min_half ? rad : min_half;
    canvas_raster_ssaa(c, x, x + rw, y, y + rh, color, inside_round_rect, &ctx);
}

typedef struct { float cx, cy, r; } CircleCtx;
static int inside_circle(float px, float py, const void* pctx) {
    const CircleCtx* cc = (const CircleCtx*)pctx;
    float dx = px - cc->cx;
    float dy = py - cc->cy;
    return (dx * dx + dy * dy) <= cc->r * cc->r;
}

static void canvas_fill_circle(PrettyCanvas* c, float cx, float cy, float r, RGBA8 color) {
    CircleCtx ctx;
    ctx.cx = cx;
    ctx.cy = cy;
    ctx.r = r;
    canvas_raster_ssaa(c, cx - r - 1.0f, cx + r + 1.0f, cy - r - 1.0f, cy + r + 1.0f,
                       color, inside_circle, &ctx);
}

typedef struct { float x0, y0, x1, y1, x2, y2; } TriCtx;
static float tri_edge(float ax, float ay, float bx, float by, float px, float py) {
    return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
}
static int inside_tri(float px, float py, const void* pctx) {
    const TriCtx* t = (const TriCtx*)pctx;
    float e0 = tri_edge(t->x1, t->y1, t->x2, t->y2, px, py);
    float e1 = tri_edge(t->x2, t->y2, t->x0, t->y0, px, py);
    float e2 = tri_edge(t->x0, t->y0, t->x1, t->y1, px, py);
    return (e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0);
}

static void canvas_fill_tri(PrettyCanvas* c, float x0, float y0, float x1, float y1, float x2, float y2, RGBA8 color) {
    TriCtx ctx;
    float minX = x0 < x1 ? x0 : x1;
    float maxX = x0 > x1 ? x0 : x1;
    float minY = y0 < y1 ? y0 : y1;
    float maxY = y0 > y1 ? y0 : y1;
    if (x2 < minX) minX = x2;
    if (x2 > maxX) maxX = x2;
    if (y2 < minY) minY = y2;
    if (y2 > maxY) maxY = y2;
    ctx.x0 = x0; ctx.y0 = y0;
    ctx.x1 = x1; ctx.y1 = y1;
    ctx.x2 = x2; ctx.y2 = y2;
    canvas_raster_ssaa(c, minX, maxX, minY, maxY, color, inside_tri, &ctx);
}

typedef struct { float x0, y0, dx, dy, len2, rad; } CapsuleCtx;
static int inside_capsule(float px, float py, const void* pctx) {
    const CapsuleCtx* cap = (const CapsuleCtx*)pctx;
    float t = (cap->len2 > 1e-6f)
        ? clamp_float(((px - cap->x0) * cap->dx + (py - cap->y0) * cap->dy) / cap->len2, 0.0f, 1.0f)
        : 0.0f;
    float projX = cap->x0 + t * cap->dx;
    float projY = cap->y0 + t * cap->dy;
    float ddx = px - projX;
    float ddy = py - projY;
    return (ddx * ddx + ddy * ddy) <= cap->rad * cap->rad;
}

static void canvas_stroke_capsule(PrettyCanvas* c, float x0, float y0, float x1, float y1, float width, RGBA8 color) {
    CapsuleCtx ctx;
    float rad = width * 0.5f;
    float minX = (x0 < x1 ? x0 : x1) - rad - 1.0f;
    float maxX = (x0 > x1 ? x0 : x1) + rad + 1.0f;
    float minY = (y0 < y1 ? y0 : y1) - rad - 1.0f;
    float maxY = (y0 > y1 ? y0 : y1) + rad + 1.0f;
    ctx.x0 = x0; ctx.y0 = y0;
    ctx.dx = x1 - x0; ctx.dy = y1 - y0;
    ctx.len2 = ctx.dx * ctx.dx + ctx.dy * ctx.dy;
    ctx.rad = rad;
    canvas_raster_ssaa(c, minX, maxX, minY, maxY, color, inside_capsule, &ctx);
}

static HBITMAP canvas_to_premultiplied_hbitmap(const PrettyCanvas* c) {
    BITMAPINFO bmi;
    void* bits = NULL;
    HDC hdc;
    HBITMAP hbm;
    unsigned char* dst;
    int i, total;

    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = c->w;
    bmi.bmiHeader.biHeight = -c->h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    hdc = GetDC(NULL);
    hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, hdc);
    if (!hbm || !bits) return NULL;

    dst = (unsigned char*)bits;
    total = c->w * c->h;
    for (i = 0; i < total; ++i) {
        const RGBA8* s = &c->px[i];
        unsigned int a = s->a;
        dst[i * 4 + 0] = (unsigned char)((s->b * a + 127) / 255);
        dst[i * 4 + 1] = (unsigned char)((s->g * a + 127) / 255);
        dst[i * 4 + 2] = (unsigned char)((s->r * a + 127) / 255);
        dst[i * 4 + 3] = (unsigned char)a;
    }
    return hbm;
}

static void icon_bank_free(ButtonIconBank* bank) {
    int i;
    for (i = 0; i < bank->count; ++i) {
        if (bank->entries[i].hbm) {
            DeleteObject(bank->entries[i].hbm);
            bank->entries[i].hbm = NULL;
        }
    }
    bank->count = 0;
}

static HBITMAP icon_bank_get(ButtonIconBank* bank, const char* name, int dark, int active) {
    char key[64];
    int i;
    PrettyCanvas c;
    RGBA8 bg, fg, accent, loop_hi, danger;
    HBITMAP hbm;

    snprintf(key, sizeof(key), "%s%s%s", name, dark ? "_d" : "_l", active ? "_a" : "");
    for (i = 0; i < bank->count; ++i) {
        if (strcmp(bank->entries[i].key, key) == 0) {
            return bank->entries[i].hbm;
        }
    }

    if (dark) {
        bg.r = 52; bg.g = 52; bg.b = 60; bg.a = 255;
        fg.r = 238; fg.g = 240; fg.b = 246; fg.a = 255;
    } else {
        bg.r = 235; bg.g = 235; bg.b = 235; bg.a = 255;
        fg.r = 28; fg.g = 30; fg.b = 36; fg.a = 255;
    }
    if (active) {
        accent.r = 255; accent.g = 206; accent.b = 72; accent.a = 255;
    } else {
        accent = fg;
    }
    loop_hi.r = 86; loop_hi.g = 188; loop_hi.b = 255; loop_hi.a = 255;
    danger.r = 236; danger.g = 88; danger.b = 88; danger.a = 255;

    if (!canvas_init(&c, ICON_SIZE, ICON_SIZE)) return NULL;

    if (strcmp(name, "prev") == 0) {
        canvas_fill_round_rect(&c, 4.0f, 5.5f, 3.0f, 13.0f, 1.2f, fg);
        canvas_fill_tri(&c, 19.5f, 5.5f, 19.5f, 18.5f, 8.2f, 12.0f, fg);
    } else if (strcmp(name, "play") == 0) {
        canvas_fill_tri(&c, 7.0f, 4.8f, 7.0f, 19.2f, 19.5f, 12.0f, fg);
    } else if (strcmp(name, "pause") == 0) {
        canvas_fill_round_rect(&c, 5.5f, 5.2f, 4.5f, 13.6f, 1.5f, fg);
        canvas_fill_round_rect(&c, 14.0f, 5.2f, 4.5f, 13.6f, 1.5f, fg);
    } else if (strcmp(name, "stop") == 0) {
        canvas_fill_round_rect(&c, 5.8f, 5.8f, 12.4f, 12.4f, 2.0f, fg);
    } else if (strcmp(name, "next") == 0) {
        canvas_fill_round_rect(&c, 17.0f, 5.5f, 3.0f, 13.0f, 1.2f, fg);
        canvas_fill_tri(&c, 4.5f, 5.5f, 4.5f, 18.5f, 15.8f, 12.0f, fg);
    } else if (strcmp(name, "shuffle") == 0) {
        canvas_stroke_capsule(&c, 4.0f, 7.5f, 8.6f, 7.5f, 2.1f, accent);
        canvas_stroke_capsule(&c, 8.6f, 7.5f, 14.4f, 16.5f, 2.1f, accent);
        canvas_stroke_capsule(&c, 14.4f, 16.5f, 17.8f, 16.5f, 2.1f, accent);
        canvas_fill_tri(&c, 16.6f, 13.6f, 16.6f, 19.4f, 20.6f, 16.5f, accent);

        canvas_stroke_capsule(&c, 4.0f, 16.5f, 8.6f, 16.5f, 2.1f, accent);
        canvas_stroke_capsule(&c, 8.6f, 16.5f, 14.4f, 7.5f, 2.1f, accent);
        canvas_stroke_capsule(&c, 14.4f, 7.5f, 17.8f, 7.5f, 2.1f, accent);
        canvas_fill_tri(&c, 16.6f, 4.6f, 16.6f, 10.4f, 20.6f, 7.5f, accent);
    } else if (strcmp(name, "loop_off") == 0 || strcmp(name, "loop_all") == 0 || strcmp(name, "loop_one") == 0) {
        RGBA8 col = (strcmp(name, "loop_off") == 0) ? fg : loop_hi;
        canvas_stroke_capsule(&c, 5.5f, 7.5f, 16.8f, 7.5f, 2.1f, col);
        canvas_fill_tri(&c, 15.6f, 4.6f, 15.6f, 10.4f, 20.2f, 7.5f, col);
        canvas_stroke_capsule(&c, 18.5f, 16.5f, 7.2f, 16.5f, 2.1f, col);
        canvas_fill_tri(&c, 8.4f, 13.6f, 8.4f, 19.4f, 3.8f, 16.5f, col);
        if (strcmp(name, "loop_one") == 0) {
            canvas_fill_round_rect(&c, 10.8f, 10.2f, 2.4f, 4.2f, 1.0f, col);
        }
    } else if (strcmp(name, "theme_light") == 0) {
        RGBA8 sun = {255, 206, 72, 255};
        int k;
        canvas_fill_circle(&c, 12.0f, 12.0f, 4.4f, sun);
        for (k = 0; k < 8; ++k) {
            float ang = (float)k * 0.78539816f;
            float x0 = 12.0f + cosf(ang) * 6.8f;
            float y0 = 12.0f + sinf(ang) * 6.8f;
            float x1 = 12.0f + cosf(ang) * 9.5f;
            float y1 = 12.0f + sinf(ang) * 9.5f;
            canvas_stroke_capsule(&c, x0, y0, x1, y1, 2.0f, sun);
        }
    } else if (strcmp(name, "theme_dark") == 0) {
        canvas_fill_circle(&c, 11.4f, 12.2f, 6.6f, fg);
        canvas_fill_circle(&c, 15.2f, 9.8f, 5.4f, bg);
    } else if (strcmp(name, "vol") == 0) {
        canvas_fill_round_rect(&c, 4.5f, 9.5f, 4.2f, 5.0f, 1.2f, fg);
        canvas_fill_tri(&c, 8.0f, 9.5f, 14.0f, 5.2f, 14.0f, 18.8f, fg);
        canvas_stroke_capsule(&c, 17.0f, 8.5f, 17.0f, 15.5f, 2.0f, fg);
    } else if (strcmp(name, "add") == 0) {
        canvas_fill_round_rect(&c, 10.6f, 5.0f, 2.8f, 14.0f, 1.3f, fg);
        canvas_fill_round_rect(&c, 5.0f, 10.6f, 14.0f, 2.8f, 1.3f, fg);
    } else if (strcmp(name, "load_m3u") == 0) {
        canvas_fill_round_rect(&c, 3.5f, 6.0f, 7.5f, 3.0f, 1.2f, fg);
        canvas_fill_round_rect(&c, 3.5f, 8.2f, 17.0f, 10.8f, 2.0f, fg);
    } else if (strcmp(name, "save_m3u") == 0) {
        canvas_fill_round_rect(&c, 4.5f, 4.5f, 15.0f, 15.0f, 2.0f, fg);
        canvas_fill_round_rect(&c, 8.0f, 5.5f, 7.0f, 4.8f, 1.0f, bg);
        canvas_fill_round_rect(&c, 7.5f, 13.2f, 9.0f, 5.2f, 1.0f, bg);
    } else if (strcmp(name, "up") == 0) {
        canvas_fill_tri(&c, 12.0f, 4.5f, 6.2f, 11.8f, 17.8f, 11.8f, fg);
        canvas_fill_round_rect(&c, 9.8f, 11.2f, 4.4f, 8.2f, 1.4f, fg);
    } else if (strcmp(name, "down") == 0) {
        canvas_fill_tri(&c, 12.0f, 19.5f, 6.2f, 12.2f, 17.8f, 12.2f, fg);
        canvas_fill_round_rect(&c, 9.8f, 4.6f, 4.4f, 8.2f, 1.4f, fg);
    } else if (strcmp(name, "del") == 0) {
        canvas_stroke_capsule(&c, 6.2f, 6.2f, 17.8f, 17.8f, 2.6f, danger);
        canvas_stroke_capsule(&c, 17.8f, 6.2f, 6.2f, 17.8f, 2.6f, danger);
    } else if (strcmp(name, "clr") == 0) {
        canvas_stroke_capsule(&c, 5.5f, 6.8f, 18.5f, 6.8f, 2.2f, fg);
        canvas_fill_round_rect(&c, 9.6f, 4.2f, 4.8f, 2.4f, 1.0f, fg);
        canvas_fill_round_rect(&c, 7.2f, 8.6f, 9.6f, 10.6f, 1.6f, fg);
    }

    hbm = canvas_to_premultiplied_hbitmap(&c);
    canvas_free(&c);

    if (hbm && bank->count < MAX_ICON_CACHE) {
        snprintf(bank->entries[bank->count].key, sizeof(bank->entries[bank->count].key), "%s", key);
        bank->entries[bank->count].hbm = hbm;
        bank->count++;
    }
    return hbm;
}

static ThemePalette make_palette(int dark) {
    ThemePalette p;
    if (dark) {
        p.bg = RGB(30, 30, 34);
        p.panel_bg = RGB(44, 44, 50);
        p.btn_bg = RGB(52, 52, 60);
        p.list_bg = RGB(22, 22, 26);
        p.fg = RGB(235, 235, 240);
        p.accent = RGB(70, 130, 210);
        p.border = RGB(75, 75, 86);
    } else {
        p.bg = RGB(235, 235, 235);
        p.panel_bg = RGB(245, 245, 245);
        p.btn_bg = RGB(230, 230, 232);
        p.list_bg = RGB(255, 255, 255);
        p.fg = RGB(28, 30, 36);
        p.accent = RGB(0, 120, 215);
        p.border = RGB(185, 188, 194);
    }
    return p;
}

static BOOL CALLBACK invalidate_child_cb(HWND child, LPARAM lp) {
    (void)lp;
    InvalidateRect(child, NULL, TRUE);
    return TRUE;
}

/* --- AudioPlayer helpers --- */

static ButtonMeta* player_find_or_add_btn_meta(AudioPlayer* p, HWND btn) {
    int i;
    for (i = 0; i < p->btn_meta_count; ++i) {
        if (p->btn_meta[i].btn == btn) return &p->btn_meta[i];
    }
    if (p->btn_meta_count < MAX_BTN_META) {
        ButtonMeta* m = &p->btn_meta[p->btn_meta_count++];
        m->btn = btn;
        m->hbm = NULL;
        m->tip[0] = '\0';
        return m;
    }
    return NULL;
}

static HBITMAP player_get_btn_bitmap(AudioPlayer* p, HWND btn) {
    int i;
    for (i = 0; i < p->btn_meta_count; ++i) {
        if (p->btn_meta[i].btn == btn) return p->btn_meta[i].hbm;
    }
    return NULL;
}

static const char* player_get_btn_tip(AudioPlayer* p, HWND btn) {
    int i;
    for (i = 0; i < p->btn_meta_count; ++i) {
        if (p->btn_meta[i].btn == btn) return p->btn_meta[i].tip;
    }
    return "";
}

static void player_destroy_brushes(AudioPlayer* p) {
    if (p->bg_brush) { DeleteObject(p->bg_brush); p->bg_brush = NULL; }
    if (p->panel_brush) { DeleteObject(p->panel_brush); p->panel_brush = NULL; }
    if (p->list_brush) { DeleteObject(p->list_brush); p->list_brush = NULL; }
}

static void player_rebuild_brushes(AudioPlayer* p) {
    ThemePalette pal;
    player_destroy_brushes(p);
    pal = make_palette(p->dark_mode);
    p->bg_brush = CreateSolidBrush(pal.bg);
    p->panel_brush = CreateSolidBrush(pal.panel_bg);
    p->list_brush = CreateSolidBrush(pal.list_bg);
}

static void player_write_status_value(AudioPlayer* p, const char* value, int force) {
    FILE* fp;
    if (!force && strcmp(value, p->last_written_status) == 0) return;
    fp = fopen(p->status_file_path, "w");
    if (fp) {
        fputs(value, fp);
        fflush(fp);
        fclose(fp);
        snprintf(p->last_written_status, sizeof(p->last_written_status), "%s", value);
    }
}

static void player_sync_now_playing_file(AudioPlayer* p, int force) {
    if (p->sound_loaded && p->is_playing &&
        p->current_index >= 0 && p->current_index < p->playlist_count) {
        char stem[MAX_PATH];
        stem_from_path(p->playlist[p->current_index].path, stem, sizeof(stem));
        player_write_status_value(p, stem, force);
    } else {
        player_write_status_value(p, "Nothing", force);
    }
}

static void player_set_button_icon(AudioPlayer* p, HWND btn, const char* icon_name, const char* tip, int active) {
    HBITMAP hbm;
    ButtonMeta* m;
    if (!btn) return;
    hbm = icon_bank_get(&p->icons, icon_name, p->dark_mode, active);
    m = player_find_or_add_btn_meta(p, btn);
    if (m) {
        m->hbm = hbm;
        snprintf(m->tip, sizeof(m->tip), "%s", tip);
    }
    if (p->tooltip_hwnd) {
        TOOLINFOA ti;
        memset(&ti, 0, sizeof(ti));
        ti.cbSize = sizeof(ti);
        ti.hwnd = p->hwnd;
        ti.uId = (UINT_PTR)btn;
        ti.lpszText = (char*)tip;
        SendMessageA(p->tooltip_hwnd, TTM_UPDATETIPTEXTA, 0, (LPARAM)&ti);
    }
    InvalidateRect(btn, NULL, FALSE);
}

static void player_set_play_button_icon(AudioPlayer* p, int playing) {
    player_set_button_icon(p, p->play_btn, playing ? "pause" : "play",
                           playing ? "Pause" : "Play", 0);
}

static void player_sync_shuffle_ui(AudioPlayer* p) {
    player_set_button_icon(p, p->shuffle_btn, "shuffle",
                           p->shuffle_enabled ? "Shuffle: On" : "Shuffle: Off",
                           p->shuffle_enabled);
}

static void player_sync_loop_ui(AudioPlayer* p) {
    const char* icon_name = "loop_off";
    const char* tip = "Loop: Off";
    int active = 0;
    if (p->loop_mode == LOOP_ALL) {
        icon_name = "loop_all";
        tip = "Loop: All";
        active = 1;
    } else if (p->loop_mode == LOOP_ONE) {
        icon_name = "loop_one";
        tip = "Loop: One";
        active = 1;
    }
    player_set_button_icon(p, p->loop_btn, icon_name, tip, active);
}

static void player_apply_all_icons(AudioPlayer* p) {
    player_set_button_icon(p, p->theme_btn, p->dark_mode ? "theme_light" : "theme_dark",
                           p->dark_mode ? "Switch to Light Theme" : "Switch to Dark Theme", 0);
    player_set_button_icon(p, p->prev_btn, "prev", "Previous Track", 0);
    player_set_play_button_icon(p, p->is_playing);
    player_set_button_icon(p, p->stop_btn, "stop", "Stop", 0);
    player_set_button_icon(p, p->next_btn, "next", "Next Track", 0);
    player_set_button_icon(p, p->vol_icon, "vol", "Volume", 0);
    player_set_button_icon(p, p->add_btn, "add", "Add MP3 Files", 0);
    player_set_button_icon(p, p->load_m3u_btn, "load_m3u", "Load M3U Playlist", 0);
    player_set_button_icon(p, p->save_m3u_btn, "save_m3u", "Save M3U Playlist", 0);
    player_set_button_icon(p, p->up_btn, "up", "Move Up", 0);
    player_set_button_icon(p, p->down_btn, "down", "Move Down", 0);
    player_set_button_icon(p, p->rem_btn, "del", "Remove Selected", 0);
    player_set_button_icon(p, p->clr_btn, "clr", "Clear Playlist", 0);
    player_sync_shuffle_ui(p);
    player_sync_loop_ui(p);
}

typedef HRESULT (WINAPI *DwmSetWindowAttributeFn)(HWND, DWORD, LPCVOID, DWORD);
typedef HRESULT (WINAPI *SetWindowThemeFn)(HWND, LPCWSTR, LPCWSTR);

static void player_sync_dwm_titlebar(AudioPlayer* p) {
    HMODULE dwm;
    DwmSetWindowAttributeFn fn;
    if (!p->hwnd) return;
    dwm = LoadLibraryA("dwmapi.dll");
    if (!dwm) return;
    fn = (DwmSetWindowAttributeFn)(void*)GetProcAddress(dwm, "DwmSetWindowAttribute");
    if (fn) {
        BOOL dark = p->dark_mode ? TRUE : FALSE;
        const DWORD DWMWA_USE_IMMERSIVE_DARK_MODE_ATTR = 20;
        fn(p->hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE_ATTR, &dark, sizeof(dark));
    }
    FreeLibrary(dwm);
}

static void player_sync_listbox_scrollbar_theme(AudioPlayer* p) {
    HMODULE uxtheme;
    SetWindowThemeFn fn;
    if (!p->list_box) return;
    uxtheme = LoadLibraryA("uxtheme.dll");
    if (!uxtheme) return;
    fn = (SetWindowThemeFn)(void*)GetProcAddress(uxtheme, "SetWindowTheme");
    if (fn) {
        fn(p->list_box, p->dark_mode ? L"DarkMode_Explorer" : L"Explorer", NULL);
    }
    FreeLibrary(uxtheme);
}

static void player_apply_theme(AudioPlayer* p, int dark, int persist) {
    p->dark_mode = dark;
    player_sync_dwm_titlebar(p);
    player_sync_listbox_scrollbar_theme(p);
    if (persist) {
        PlayerConfig cfg;
        cfg.dark_mode = p->dark_mode;
        save_config(&cfg);
    }
    player_rebuild_brushes(p);
    player_apply_all_icons(p);
    if (p->hwnd) {
        InvalidateRect(p->hwnd, NULL, TRUE);
        EnumChildWindows(p->hwnd, invalidate_child_cb, 0);
    }
}

static void player_set_title_text(AudioPlayer* p, const char* text) {
    if (p->title_hwnd) SetWindowTextA(p->title_hwnd, text);
}

static void player_set_time_label_if_changed(AudioPlayer* p, const char* label) {
    if (!p->time_hwnd || strcmp(label, p->last_time_label) == 0) return;
    snprintf(p->last_time_label, sizeof(p->last_time_label), "%s", label);
    SetWindowTextA(p->time_hwnd, p->last_time_label);
}

static float player_get_volume_value(const AudioPlayer* p) {
    LRESULT pos;
    if (!p->vol_slider) return 0.8f;
    pos = SendMessageA(p->vol_slider, TBM_GETPOS, 0, 0);
    return (float)pos / 100.0f;
}

static void player_update_volume_label(AudioPlayer* p) {
    int pct;
    char buf[16];
    if (!p->vol_text) return;
    pct = (int)floorf(player_get_volume_value(p) * 100.0f + 0.5f);
    snprintf(buf, sizeof(buf), "%d%%", pct);
    SetWindowTextA(p->vol_text, buf);
}

static void player_apply_sound_looping(AudioPlayer* p) {
    if (!p->sound_loaded) return;
    ma_sound_set_looping(&p->sound, (p->loop_mode == LOOP_ONE) ? MA_TRUE : MA_FALSE);
}

static void player_cycle_loop_mode(AudioPlayer* p) {
    if (p->loop_mode == LOOP_OFF) p->loop_mode = LOOP_ALL;
    else if (p->loop_mode == LOOP_ALL) p->loop_mode = LOOP_ONE;
    else p->loop_mode = LOOP_OFF;
    player_sync_loop_ui(p);
    player_apply_sound_looping(p);
}

static void player_unload_sound(AudioPlayer* p) {
    if (p->sound_loaded) {
        ma_sound_stop(&p->sound);
        ma_sound_uninit(&p->sound);
        p->sound_loaded = 0;
    }
    p->is_playing = 0;
    p->user_seeking = 0;
    p->cached_length_frames = 0;
    p->last_slider_pos = -1;
    p->seek_cooldown_until = 0.0;
    p->last_time_label[0] = '\0';
    player_set_play_button_icon(p, 0);
    if (p->pos_slider) {
        SendMessageA(p->pos_slider, TBM_SETPOS, TRUE, 0);
        InvalidateRect(p->pos_slider, NULL, FALSE);
    }
    player_set_time_label_if_changed(p, "00:00 / 00:00");
    player_sync_now_playing_file(p, 0);
}

static void player_free_playlist(AudioPlayer* p) {
    int i;
    for (i = 0; i < p->playlist_count; ++i) {
        free(p->playlist[i].path);
        free(p->playlist[i].title);
    }
    free(p->playlist);
    p->playlist = NULL;
    p->playlist_count = 0;
    p->playlist_cap = 0;
}

static int player_push_playlist_item(AudioPlayer* p, const char* path, const char* title) {
    if (p->playlist_count >= p->playlist_cap) {
        int new_cap = p->playlist_cap == 0 ? 16 : p->playlist_cap * 2;
        PlaylistItem* np = (PlaylistItem*)realloc(p->playlist, (size_t)new_cap * sizeof(PlaylistItem));
        if (!np) return 0;
        p->playlist = np;
        p->playlist_cap = new_cap;
    }
    p->playlist[p->playlist_count].path = str_dup_c(path);
    p->playlist[p->playlist_count].title = str_dup_c(title);
    p->playlist_count++;
    return 1;
}

static void player_rebuild_shuffle_order(AudioPlayer* p, int keep_current_idx) {
    int n = p->playlist_count;
    int i;
    if (n <= 0) {
        p->shuffle_count = 0;
        p->shuffle_pos = -1;
        return;
    }
    if (n > p->shuffle_cap) {
        int* no = (int*)realloc(p->shuffle_order, (size_t)n * sizeof(int));
        if (!no) return;
        p->shuffle_order = no;
        p->shuffle_cap = n;
    }
    for (i = 0; i < n; ++i) p->shuffle_order[i] = i;
    p->shuffle_count = n;

    for (i = n - 1; i > 0; --i) {
        int j = (int)(rng_next(&p->rng_state) % (unsigned int)(i + 1));
        int tmp = p->shuffle_order[i];
        p->shuffle_order[i] = p->shuffle_order[j];
        p->shuffle_order[j] = tmp;
    }

    if (keep_current_idx >= 0 && keep_current_idx < n) {
        for (i = 0; i < n; ++i) {
            if (p->shuffle_order[i] == keep_current_idx) {
                int tmp = p->shuffle_order[0];
                p->shuffle_order[0] = p->shuffle_order[i];
                p->shuffle_order[i] = tmp;
                break;
            }
        }
    }
    p->shuffle_pos = 0;
}

static int* player_get_selected_indices(const AudioPlayer* p, int* out_count) {
    int count;
    int* arr;
    *out_count = 0;
    if (!p->list_box) return NULL;
    count = (int)SendMessageA(p->list_box, LB_GETSELCOUNT, 0, 0);
    if (count <= 0) return NULL;
    arr = (int*)malloc((size_t)count * sizeof(int));
    if (!arr) return NULL;
    SendMessageA(p->list_box, LB_GETSELITEMS, (WPARAM)count, (LPARAM)arr);
    *out_count = count;
    return arr;
}

static void player_refresh_listbox(AudioPlayer* p) {
    int prev_count = 0;
    int* prev_sel = NULL;
    int i;

    if (!p->list_box) return;
    prev_sel = player_get_selected_indices(p, &prev_count);

    SendMessageA(p->list_box, LB_RESETCONTENT, 0, 0);
    for (i = 0; i < p->playlist_count; ++i) {
        char line[512];
        const char* prefix = (i == p->current_index) ? "> " : "";
        snprintf(line, sizeof(line), "%s%d. %s", prefix, i + 1, p->playlist[i].title);
        SendMessageA(p->list_box, LB_ADDSTRING, 0, (LPARAM)line);
    }

    if (p->current_index >= 0 && p->current_index < p->playlist_count) {
        SendMessageA(p->list_box, LB_SELITEMRANGE, TRUE, MAKELPARAM(p->current_index, p->current_index));
    } else if (prev_sel) {
        for (i = 0; i < prev_count; ++i) {
            int idx = prev_sel[i];
            if (idx >= 0 && idx < p->playlist_count) {
                SendMessageA(p->list_box, LB_SELITEMRANGE, TRUE, MAKELPARAM(idx, idx));
            }
        }
    }
    free(prev_sel);
}

static void player_update_position_ui(AudioPlayer* p);

static int player_load_index(AudioPlayer* p, int idx, int start_playing) {
    const char* path;
    if (!p->engine_ready || idx < 0 || idx >= p->playlist_count) return 0;

    player_unload_sound(p);
    p->current_index = idx;

    if (p->shuffle_enabled) {
        if (p->shuffle_count != p->playlist_count) {
            player_rebuild_shuffle_order(p, p->current_index);
        } else {
            int i;
            for (i = 0; i < p->shuffle_count; ++i) {
                if (p->shuffle_order[i] == p->current_index) {
                    p->shuffle_pos = i;
                    break;
                }
            }
        }
    }

    path = p->playlist[p->current_index].path;
    if (ma_sound_init_from_file(&p->engine, path, MA_SOUND_FLAG_STREAM, NULL, NULL, &p->sound) == MA_SUCCESS) {
        p->sound_loaded = 1;
        ma_sound_set_volume(&p->sound, player_get_volume_value(p));
        player_apply_sound_looping(p);
        player_set_title_text(p, p->playlist[p->current_index].title);

        if (start_playing) {
            ma_sound_start(&p->sound);
            p->is_playing = 1;
            player_set_play_button_icon(p, 1);
        } else {
            p->is_playing = 0;
            player_set_play_button_icon(p, 0);
        }

        player_sync_now_playing_file(p, 0);
        player_refresh_listbox(p);
        player_update_position_ui(p);
        return 1;
    }

    {
        char fail_msg[512];
        snprintf(fail_msg, sizeof(fail_msg), "Failed: %s", p->playlist[p->current_index].title);
        player_set_title_text(p, fail_msg);
    }
    player_sync_now_playing_file(p, 0);
    player_refresh_listbox(p);
    return 0;
}

static void player_add_mp3_path(AudioPlayer* p, const char* raw_path) {
    char norm[MAX_PATH];
    char title[MAX_PATH];
    if (!raw_path || raw_path[0] == '\0') return;
    snprintf(norm, sizeof(norm), "%s", raw_path);
    normalize_slashes_inplace(norm);
    stem_from_path(norm, title, sizeof(title));
    player_push_playlist_item(p, norm, title);
}

static void player_remove_selected(AudioPlayer* p) {
    int sel_count = 0;
    int* selected = player_get_selected_indices(p, &sel_count);
    int removing_current = 0;
    int was_playing = p->is_playing;
    int first_removed;
    int i;

    if (!selected || sel_count <= 0) {
        free(selected);
        return;
    }

    first_removed = selected[0];
    for (i = 0; i < sel_count; ++i) {
        if (selected[i] == p->current_index) {
            removing_current = 1;
            break;
        }
    }

    for (i = sel_count - 1; i >= 0; --i) {
        int idx = selected[i];
        if (idx >= 0 && idx < p->playlist_count) {
            free(p->playlist[idx].path);
            free(p->playlist[idx].title);
            if (idx < p->playlist_count - 1) {
                memmove(&p->playlist[idx], &p->playlist[idx + 1],
                        (size_t)(p->playlist_count - idx - 1) * sizeof(PlaylistItem));
            }
            p->playlist_count--;
        }
    }

    if (p->playlist_count == 0) {
        p->current_index = -1;
        p->shuffle_count = 0;
        p->shuffle_pos = -1;
        player_unload_sound(p);
        player_set_title_text(p, "No file loaded");
    } else if (removing_current) {
        int next_idx = first_removed;
        if (next_idx >= p->playlist_count) next_idx = p->playlist_count - 1;
        p->current_index = -1;
        if (p->shuffle_enabled) player_rebuild_shuffle_order(p, -1);
        player_load_index(p, next_idx, was_playing);
    } else {
        int shift = 0;
        for (i = 0; i < sel_count; ++i) {
            if (selected[i] < p->current_index) shift++;
        }
        p->current_index -= shift;
        if (p->shuffle_enabled) player_rebuild_shuffle_order(p, p->current_index);
    }

    free(selected);
    player_refresh_listbox(p);
}

static void player_move_selected(AudioPlayer* p, int delta) {
    int n = p->playlist_count;
    int sel_count = 0;
    int* selected;
    unsigned char* is_sel;
    unsigned char* occupied;
    int* new_pos_for_old;
    PlaylistItem* next_playlist;
    int i, src, dst, changed, first_moved;

    if (delta == 0 || n <= 0) return;
    selected = player_get_selected_indices(p, &sel_count);
    if (!selected || sel_count <= 0) {
        free(selected);
        return;
    }

    is_sel = (unsigned char*)calloc((size_t)n, 1);
    occupied = (unsigned char*)calloc((size_t)n, 1);
    new_pos_for_old = (int*)malloc((size_t)n * sizeof(int));
    next_playlist = (PlaylistItem*)calloc((size_t)n, sizeof(PlaylistItem));

    if (!is_sel || !occupied || !new_pos_for_old || !next_playlist) {
        free(is_sel); free(occupied); free(new_pos_for_old); free(next_playlist); free(selected);
        return;
    }

    for (i = 0; i < n; ++i) new_pos_for_old[i] = -1;
    for (i = 0; i < sel_count; ++i) {
        if (selected[i] >= 0 && selected[i] < n) is_sel[selected[i]] = 1;
    }

    if (delta < 0) {
        i = 0;
        while (i < n) {
            int start, end, dest, k;
            if (!is_sel[i]) { i++; continue; }
            start = i;
            while (i < n && is_sel[i]) i++;
            end = i;
            dest = start - 1;
            while (dest >= 0 && occupied[dest]) dest--;
            if (dest < 0) dest = start;
            for (k = start; k < end; ++k) {
                int target = dest + (k - start);
                next_playlist[target] = p->playlist[k];
                occupied[target] = 1;
                new_pos_for_old[k] = target;
            }
        }
    } else {
        i = n - 1;
        while (i >= 0) {
            int end, start, len, anchor, dest, k;
            if (!is_sel[i]) { i--; continue; }
            end = i + 1;
            while (i >= 0 && is_sel[i]) i--;
            start = i + 1;
            len = end - start;
            anchor = end;
            while (anchor < n && occupied[anchor]) anchor++;
            dest = (anchor < n) ? (anchor - len + 1) : start;
            for (k = start; k < end; ++k) {
                int target = dest + (k - start);
                next_playlist[target] = p->playlist[k];
                occupied[target] = 1;
                new_pos_for_old[k] = target;
            }
        }
    }

    src = 0;
    for (dst = 0; dst < n; ++dst) {
        if (occupied[dst]) continue;
        while (src < n && is_sel[src]) src++;
        if (src < n) {
            next_playlist[dst] = p->playlist[src];
            new_pos_for_old[src] = dst;
            src++;
        }
    }

    changed = 0;
    for (i = 0; i < n; ++i) {
        if (new_pos_for_old[i] != i) {
            changed = 1;
            break;
        }
    }

    if (changed) {
        free(p->playlist);
        p->playlist = next_playlist;
        p->playlist_cap = n;
        next_playlist = NULL;

        if (p->current_index >= 0 && p->current_index < n) {
            p->current_index = new_pos_for_old[p->current_index];
        }
        if (p->shuffle_enabled && p->shuffle_count == n) {
            for (i = 0; i < n; ++i) {
                int idx = p->shuffle_order[i];
                if (idx >= 0 && idx < n) p->shuffle_order[i] = new_pos_for_old[idx];
            }
        }

        player_refresh_listbox(p);

        SendMessageA(p->list_box, LB_SETSEL, FALSE, -1);
        first_moved = -1;
        for (i = 0; i < sel_count; ++i) {
            int old_idx = selected[i];
            if (old_idx >= 0 && old_idx < n) {
                int moved_idx = new_pos_for_old[old_idx];
                SendMessageA(p->list_box, LB_SETSEL, TRUE, moved_idx);
                if (first_moved == -1 || moved_idx < first_moved) first_moved = moved_idx;
            }
        }
        if (first_moved >= 0) {
            SendMessageA(p->list_box, LB_SETANCHORINDEX, first_moved, 0);
        }
    }

    free(next_playlist);
    free(new_pos_for_old);
    free(occupied);
    free(is_sel);
    free(selected);
}

static void player_clear_playlist(AudioPlayer* p) {
    player_free_playlist(p);
    p->shuffle_count = 0;
    p->shuffle_pos = -1;
    p->current_index = -1;
    player_unload_sound(p);
    player_set_title_text(p, "No file loaded");
    player_refresh_listbox(p);
}

static int player_load_m3u(AudioPlayer* p, const char* m3u_path) {
    FILE* fp;
    char base_dir[MAX_PATH];
    char line[1024];
    char pending_title[512];
    PlaylistItem* loaded = NULL;
    int loaded_count = 0;
    int loaded_cap = 0;

    fp = fopen(m3u_path, "r");
    if (!fp) return 0;

    dir_from_path(m3u_path, base_dir, sizeof(base_dir));
    pending_title[0] = '\0';

    while (fgets(line, sizeof(line), fp)) {
        char* t = trim_cr_lf(line);
        char full_path[MAX_PATH * 2];
        char title[512];
        if (t[0] == '\0') continue;

        if (strncmp(t, "#EXTINF", 7) == 0) {
            char* comma = strchr(t, ',');
            if (comma) {
                snprintf(pending_title, sizeof(pending_title), "%s", trim_cr_lf(comma + 1));
            }
            continue;
        }
        if (t[0] == '#') continue;

        if (is_abs_win_path(t)) {
            snprintf(full_path, sizeof(full_path), "%s", t);
        } else {
            snprintf(full_path, sizeof(full_path), "%s%s", base_dir, t);
        }
        normalize_slashes_inplace(full_path);

        if (pending_title[0] == '\0') {
            stem_from_path(full_path, title, sizeof(title));
        } else {
            snprintf(title, sizeof(title), "%s", pending_title);
            strip_mp3_suffix_inplace(title);
            pending_title[0] = '\0';
        }

        if (loaded_count >= loaded_cap) {
            int new_cap = loaded_cap == 0 ? 16 : loaded_cap * 2;
            PlaylistItem* np = (PlaylistItem*)realloc(loaded, (size_t)new_cap * sizeof(PlaylistItem));
            if (!np) break;
            loaded = np;
            loaded_cap = new_cap;
        }
        loaded[loaded_count].path = str_dup_c(full_path);
        loaded[loaded_count].title = str_dup_c(title);
        loaded_count++;
    }
    fclose(fp);

    player_free_playlist(p);
    p->playlist = loaded;
    p->playlist_count = loaded_count;
    p->playlist_cap = loaded_cap;
    p->current_index = -1;
    player_unload_sound(p);
    if (p->shuffle_enabled) player_rebuild_shuffle_order(p, -1);
    player_refresh_listbox(p);

    if (p->playlist_count > 0) {
        player_load_index(p, 0, 0);
    } else {
        player_set_title_text(p, "Playlist is empty");
    }
    return 1;
}

static int player_save_m3u(const AudioPlayer* p, const char* m3u_path) {
    FILE* fp;
    int i;
    fp = fopen(m3u_path, "w");
    if (!fp) return 0;
    for (i = 0; i < p->playlist_count; ++i) {
        fprintf(fp, "%s\n", p->playlist[i].path);
    }
    fclose(fp);
    return 1;
}

static void player_toggle_shuffle(AudioPlayer* p) {
    p->shuffle_enabled = !p->shuffle_enabled;
    if (p->shuffle_enabled) player_rebuild_shuffle_order(p, p->current_index);
    player_sync_shuffle_ui(p);
}

static void player_stop(AudioPlayer* p) {
    if (!p->sound_loaded) return;
    ma_sound_stop(&p->sound);
    ma_sound_seek_to_pcm_frame(&p->sound, 0);
    p->is_playing = 0;
    p->last_slider_pos = 0;
    p->seek_cooldown_until = 0.0;
    player_set_play_button_icon(p, 0);
    if (p->pos_slider) {
        SendMessageA(p->pos_slider, TBM_SETPOS, TRUE, 0);
        InvalidateRect(p->pos_slider, NULL, FALSE);
    }
    player_sync_now_playing_file(p, 0);
    player_update_position_ui(p);
}

static void player_next_track(AudioPlayer* p, int manual) {
    int n = p->playlist_count;
    if (n <= 0) return;

    if (p->shuffle_enabled) {
        if (p->shuffle_count != n) player_rebuild_shuffle_order(p, p->current_index);
        p->shuffle_pos += 1;
        if (p->shuffle_pos >= n) {
            if (!manual && p->loop_mode == LOOP_OFF) {
                player_stop(p);
                return;
            }
            player_rebuild_shuffle_order(p, -1);
            p->shuffle_pos = 0;
        }
        player_load_index(p, p->shuffle_order[p->shuffle_pos], p->is_playing || manual);
    } else {
        int next_idx = p->current_index + 1;
        if (next_idx >= n) {
            if (!manual && p->loop_mode == LOOP_OFF) {
                player_stop(p);
                return;
            }
            next_idx = 0;
        }
        player_load_index(p, next_idx, p->is_playing || manual);
    }
}

static void player_prev_track(AudioPlayer* p) {
    int n = p->playlist_count;
    if (n <= 0) return;

    if (p->shuffle_enabled) {
        if (p->shuffle_count != n) player_rebuild_shuffle_order(p, p->current_index);
        p->shuffle_pos = (p->shuffle_pos - 1 + n) % n;
        player_load_index(p, p->shuffle_order[p->shuffle_pos], p->is_playing);
    } else {
        int prev_idx = (p->current_index <= 0) ? (n - 1) : (p->current_index - 1);
        player_load_index(p, prev_idx, p->is_playing);
    }
}

static void player_toggle_play(AudioPlayer* p) {
    if (!p->sound_loaded) {
        if (p->playlist_count > 0) {
            int sel_count = 0;
            int* sel = player_get_selected_indices(p, &sel_count);
            int idx = (sel && sel_count > 0) ? sel[0] : 0;
            free(sel);
            player_load_index(p, idx, 1);
        }
        return;
    }

    if (p->is_playing) {
        ma_sound_stop(&p->sound);
        p->is_playing = 0;
        player_set_play_button_icon(p, 0);
    } else {
        ma_sound_start(&p->sound);
        p->is_playing = 1;
        player_set_play_button_icon(p, 1);
    }
    player_sync_now_playing_file(p, 0);
}

static void player_set_volume(AudioPlayer* p, float vol) {
    player_update_volume_label(p);
    if (p->sound_loaded) {
        ma_sound_set_volume(&p->sound, vol);
    }
}

static void player_seek_ratio(AudioPlayer* p, double ratio) {
    ma_uint64 length_frames = 0;
    if (!p->sound_loaded) return;
    ratio = clamp_double(ratio, 0.0, 1.0);

    if (ma_sound_get_length_in_pcm_frames(&p->sound, &length_frames) == MA_SUCCESS && length_frames > 0) {
        p->cached_length_frames = length_frames;
    } else {
        length_frames = p->cached_length_frames;
    }

    if (length_frames > 0) {
        ma_uint64 target = (ma_uint64)(ratio * (double)length_frames);
        int pos;
        ma_uint32 sample_rate;
        char t1[32], t2[32], lbl[64];

        if (target >= length_frames) target = length_frames - 1;
        ma_sound_seek_to_pcm_frame(&p->sound, target);

        pos = (int)floor(ratio * 1000.0 + 0.5);
        p->last_slider_pos = pos;
        if (p->pos_slider) {
            SendMessageA(p->pos_slider, TBM_SETPOS, TRUE, pos);
            InvalidateRect(p->pos_slider, NULL, FALSE);
        }
        p->seek_cooldown_until = (double)GetTickCount() / 1000.0 + 0.40;

        sample_rate = ma_engine_get_sample_rate(&p->engine);
        if (sample_rate == 0) sample_rate = 48000;
        format_time((double)target / (double)sample_rate, t1, sizeof(t1));
        format_time((double)length_frames / (double)sample_rate, t2, sizeof(t2));
        snprintf(lbl, sizeof(lbl), "%s / %s", t1, t2);
        player_set_time_label_if_changed(p, lbl);
    }
}

static void player_update_position_ui(AudioPlayer* p) {
    ma_uint64 cursor_frames = 0;
    ma_uint64 length_frames = 0;
    ma_uint32 sample_rate;
    double cur_sec, len_sec, now_sec;
    int in_cooldown;

    if (!p->sound_loaded) {
        player_sync_now_playing_file(p, 0);
        return;
    }

    sample_rate = ma_engine_get_sample_rate(&p->engine);
    if (sample_rate == 0) sample_rate = 48000;

    ma_sound_get_cursor_in_pcm_frames(&p->sound, &cursor_frames);
    if (ma_sound_get_length_in_pcm_frames(&p->sound, &length_frames) == MA_SUCCESS && length_frames > 0) {
        p->cached_length_frames = length_frames;
    } else {
        length_frames = p->cached_length_frames;
    }

    cur_sec = (double)cursor_frames / (double)sample_rate;
    len_sec = (length_frames > 0) ? ((double)length_frames / (double)sample_rate) : 0.0;

    now_sec = (double)GetTickCount() / 1000.0;
    in_cooldown = (now_sec < p->seek_cooldown_until);

    if (!p->user_seeking && !in_cooldown && p->pos_slider && length_frames > 0) {
        double ratio = clamp_double((double)cursor_frames / (double)length_frames, 0.0, 1.0);
        int pos = (int)floor(ratio * 1000.0 + 0.5);
        if (p->last_slider_pos < 0 || abs(pos - p->last_slider_pos) >= 1) {
            p->last_slider_pos = pos;
            SendMessageA(p->pos_slider, TBM_SETPOS, TRUE, pos);
            InvalidateRect(p->pos_slider, NULL, FALSE);
        }
    }

    if (!in_cooldown) {
        char t1[32], t2[32], lbl[64];
        format_time(cur_sec, t1, sizeof(t1));
        format_time(len_sec, t2, sizeof(t2));
        snprintf(lbl, sizeof(lbl), "%s / %s", t1, t2);
        player_set_time_label_if_changed(p, lbl);
    }

    if (p->is_playing && p->loop_mode != LOOP_ONE && ma_sound_at_end(&p->sound)) {
        player_next_track(p, 0);
        return;
    }

    player_sync_now_playing_file(p, 0);
}

static void player_layout_controls(AudioPlayer* p, int W, int H) {
    const int pad = 15;
    const int gap = 5;
    int inner_w = (W - pad * 2) > 200 ? (W - pad * 2) : 200;
    const int btn_h = 32;
    int btn_w = (inner_w - gap * 6) / 7;
    int seek_y = 50;
    int time_w = 96;
    int slider_w;
    int transport_y = 80;
    int transport_total_w, x, i;
    int vol_y = 120;
    int icon_w = 32;
    int vol_txt_w = 44;
    int bottom_y, bottom_total_w, list_top, list_h;
    HWND transport_btns[6];
    HWND bottom_btns[7];

    if (btn_w < 38) btn_w = 38;

    MoveWindow(p->title_hwnd, pad, 12, (inner_w - btn_w - gap) > 120 ? (inner_w - btn_w - gap) : 120, btn_h, TRUE);
    MoveWindow(p->theme_btn, pad + inner_w - btn_w, 12, btn_w, btn_h, TRUE);

    slider_w = (inner_w - time_w - 6) > 80 ? (inner_w - time_w - 6) : 80;
    MoveWindow(p->pos_slider, pad, seek_y, slider_w, 22, TRUE);
    InvalidateRect(p->pos_slider, NULL, FALSE);
    MoveWindow(p->time_hwnd, pad + slider_w + 6, seek_y + 2, time_w, 18, TRUE);

    transport_btns[0] = p->prev_btn;
    transport_btns[1] = p->play_btn;
    transport_btns[2] = p->stop_btn;
    transport_btns[3] = p->next_btn;
    transport_btns[4] = p->shuffle_btn;
    transport_btns[5] = p->loop_btn;
    transport_total_w = 6 * btn_w + 5 * gap;
    x = pad + (inner_w - transport_total_w) / 2;
    for (i = 0; i < 6; ++i) {
        MoveWindow(transport_btns[i], x, transport_y, btn_w, btn_h, TRUE);
        x += btn_w + gap;
    }

    MoveWindow(p->vol_icon, pad, vol_y - 3, icon_w, 28, TRUE);
    MoveWindow(p->vol_slider, pad + icon_w + 4, vol_y,
               (inner_w - icon_w - vol_txt_w - 8) > 60 ? (inner_w - icon_w - vol_txt_w - 8) : 60, 22, TRUE);
    InvalidateRect(p->vol_slider, NULL, FALSE);
    MoveWindow(p->vol_text, pad + inner_w - vol_txt_w, vol_y + 2, vol_txt_w, 18, TRUE);

    bottom_y = (H - pad - btn_h) > 185 ? (H - pad - btn_h) : 185;
    bottom_btns[0] = p->add_btn;
    bottom_btns[1] = p->load_m3u_btn;
    bottom_btns[2] = p->save_m3u_btn;
    bottom_btns[3] = p->up_btn;
    bottom_btns[4] = p->down_btn;
    bottom_btns[5] = p->rem_btn;
    bottom_btns[6] = p->clr_btn;
    bottom_total_w = 7 * btn_w + 6 * gap;
    x = pad + (inner_w - bottom_total_w) / 2;
    for (i = 0; i < 7; ++i) {
        MoveWindow(bottom_btns[i], x, bottom_y, btn_w, btn_h, TRUE);
        x += btn_w + gap;
    }

    list_top = 152;
    list_h = (bottom_y - 10 - list_top) > 60 ? (bottom_y - 10 - list_top) : 60;
    MoveWindow(p->list_box, pad, list_top, inner_w, list_h, TRUE);
}

static void player_init(AudioPlayer* p) {
    memset(p, 0, sizeof(*p));
    p->dark_mode = 1;
    p->loop_mode = LOOP_OFF;
    p->current_index = -1;
    p->shuffle_pos = -1;
    p->last_slider_pos = -1;

    get_status_file_path(p->status_file_path, sizeof(p->status_file_path));
    player_write_status_value(p, "Nothing", 1);

    p->rng_state = (unsigned int)time(NULL) ^ (unsigned int)GetTickCount();
    if (p->rng_state == 0) p->rng_state = 0x12345678u;

    if (ma_engine_init(NULL, &p->engine) == MA_SUCCESS) {
        p->engine_ready = 1;
    }
}

static void player_destroy(AudioPlayer* p) {
    player_unload_sound(p);
    player_write_status_value(p, "Nothing", 1);
    if (p->engine_ready) {
        ma_engine_uninit(&p->engine);
        p->engine_ready = 0;
    }
    player_free_playlist(p);
    free(p->shuffle_order);
    p->shuffle_order = NULL;
    icon_bank_free(&p->icons);
    player_destroy_brushes(p);
    if (p->ui_font) {
        DeleteObject(p->ui_font);
        p->ui_font = NULL;
    }
}

/* --- Dialogs & Tooltips --- */

static void register_tooltip(AudioPlayer* p, HWND ctrl) {
    const char* tip;
    TOOLINFOA ti;
    if (!p->tooltip_hwnd || !ctrl) return;
    tip = player_get_btn_tip(p, ctrl);
    memset(&ti, 0, sizeof(ti));
    ti.cbSize = sizeof(ti);
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = p->hwnd;
    ti.uId = (UINT_PTR)ctrl;
    ti.lpszText = (char*)tip;
    SendMessageA(p->tooltip_hwnd, TTM_ADDTOOLA, 0, (LPARAM)&ti);
}

static void show_add_mp3_dialog(AudioPlayer* p) {
    const DWORD BUF_SIZE = 65536;
    char* buf = (char*)calloc(BUF_SIZE, 1);
    OPENFILENAMEA ofn;
    const char* ptr;
    int first_added;
    int added = 0;

    if (!buf) return;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = p->hwnd;
    ofn.lpstrFilter = "MP3 Files (*.mp3)\0*.mp3\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = BUF_SIZE;
    ofn.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    ofn.lpstrTitle = "Add MP3 Files";

    if (GetOpenFileNameA(&ofn)) {
        first_added = p->playlist_count;
        ptr = buf;
        {
            const char* first = ptr;
            ptr += strlen(first) + 1;
            if (*ptr == '\0') {
                player_add_mp3_path(p, first);
                added = 1;
            } else {
                char dir[MAX_PATH];
                size_t dn;
                snprintf(dir, sizeof(dir), "%s", first);
                dn = strlen(dir);
                if (dn > 0 && dir[dn - 1] != '\\' && dn + 1 < MAX_PATH) {
                    dir[dn++] = '\\';
                    dir[dn] = '\0';
                }
                while (*ptr != '\0') {
                    char full[MAX_PATH * 2];
                    snprintf(full, sizeof(full), "%s%s", dir, ptr);
                    player_add_mp3_path(p, full);
                    added++;
                    ptr += strlen(ptr) + 1;
                }
            }
        }
        if (added > 0) {
            if (p->shuffle_enabled) player_rebuild_shuffle_order(p, p->current_index);
            player_refresh_listbox(p);
            if (p->current_index == -1) {
                player_load_index(p, first_added, 0);
            }
        }
    }
    free(buf);
}

static void show_load_m3u_dialog(AudioPlayer* p) {
    char buf[MAX_PATH] = {0};
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = p->hwnd;
    ofn.lpstrFilter = "M3U Playlists (*.m3u;*.m3u8)\0*.m3u;*.m3u8\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    ofn.lpstrTitle = "Open M3U Playlist";

    if (GetOpenFileNameA(&ofn)) {
        player_load_m3u(p, buf);
    }
}

static void show_save_m3u_dialog(AudioPlayer* p) {
    char buf[MAX_PATH] = "playlist.m3u";
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = p->hwnd;
    ofn.lpstrFilter = "M3U Playlists (*.m3u;*.m3u8)\0*.m3u;*.m3u8\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    ofn.lpstrDefExt = "m3u";
    ofn.lpstrTitle = "Save M3U Playlist";

    if (GetSaveFileNameA(&ofn)) {
        if (!strchr(buf, '.')) {
            size_t n = strlen(buf);
            if (n + 4 < MAX_PATH) strcat(buf, ".m3u");
        }
        player_save_m3u(p, buf);
    }
}

/* --- Custom Trackbar Subclass --- */

static double trackbar_ratio_from_x(HWND hwnd, int x) {
    RECT rc;
    int w, margin_x, usable_w;
    double ratio;
    const int thumb_w = 12;
    GetClientRect(hwnd, &rc);
    w = rc.right - rc.left;
    margin_x = thumb_w / 2 + 2;
    usable_w = (w - margin_x * 2) > 1 ? (w - margin_x * 2) : 1;
    ratio = (double)(x - margin_x) / (double)usable_w;
    return clamp_double(ratio, 0.0, 1.0);
}

static void trackbar_preview_time(AudioPlayer* p, double ratio) {
    ma_uint64 length_frames;
    ma_uint32 sample_rate;
    double cur_sec, len_sec;
    char t1[32], t2[32], lbl[64];

    if (!p || !p->sound_loaded) return;
    length_frames = p->cached_length_frames;
    if (length_frames == 0) {
        ma_sound_get_length_in_pcm_frames(&p->sound, &length_frames);
    }
    if (length_frames == 0) return;
    sample_rate = ma_engine_get_sample_rate(&p->engine);
    if (sample_rate == 0) sample_rate = 48000;
    len_sec = (double)length_frames / (double)sample_rate;
    cur_sec = ratio * len_sec;
    format_time(cur_sec, t1, sizeof(t1));
    format_time(len_sec, t2, sizeof(t2));
    snprintf(lbl, sizeof(lbl), "%s / %s", t1, t2);
    player_set_time_label_if_changed(p, lbl);
}

static LRESULT CALLBACK TrackbarSubclassProc(
    HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
    UINT_PTR uIdSubclass, DWORD_PTR dwRefData)
{
    TrackbarSubclassData* data = (TrackbarSubclassData*)dwRefData;
    AudioPlayer* p = data ? data->player : NULL;

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_SIZE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_LBUTTONDOWN: {
        int x;
        double ratio;
        LONG min_val, max_val, pos;
        if (!data || !p) break;
        SetFocus(hwnd);
        SetCapture(hwnd);
        data->dragging = 1;
        if (!data->is_volume) p->user_seeking = 1;

        x = (short)LOWORD(lParam);
        ratio = trackbar_ratio_from_x(hwnd, x);
        min_val = (LONG)SendMessageA(hwnd, TBM_GETRANGEMIN, 0, 0);
        max_val = (LONG)SendMessageA(hwnd, TBM_GETRANGEMAX, 0, 0);
        pos = min_val + (LONG)floor(ratio * (double)(max_val - min_val) + 0.5);
        SendMessageA(hwnd, TBM_SETPOS, TRUE, pos);

        if (data->is_volume) {
            player_set_volume(p, (float)ratio);
        } else {
            p->last_slider_pos = (int)pos;
            p->seek_cooldown_until = (double)GetTickCount() / 1000.0 + 0.50;
            trackbar_preview_time(p, ratio);
        }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_MOUSEMOVE: {
        int x;
        double ratio;
        LONG min_val, max_val, pos;
        if (!data || !data->dragging || !p) break;
        x = (short)LOWORD(lParam);
        ratio = trackbar_ratio_from_x(hwnd, x);
        min_val = (LONG)SendMessageA(hwnd, TBM_GETRANGEMIN, 0, 0);
        max_val = (LONG)SendMessageA(hwnd, TBM_GETRANGEMAX, 0, 0);
        pos = min_val + (LONG)floor(ratio * (double)(max_val - min_val) + 0.5);
        SendMessageA(hwnd, TBM_SETPOS, TRUE, pos);

        if (data->is_volume) {
            player_set_volume(p, (float)ratio);
        } else {
            p->last_slider_pos = (int)pos;
            p->seek_cooldown_until = (double)GetTickCount() / 1000.0 + 0.50;
            trackbar_preview_time(p, ratio);
        }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED: {
        if (!data || !p) break;
        if (data->dragging) {
            LONG min_val, max_val, pos;
            double ratio;
            data->dragging = 0;
            if (GetCapture() == hwnd) ReleaseCapture();

            min_val = (LONG)SendMessageA(hwnd, TBM_GETRANGEMIN, 0, 0);
            max_val = (LONG)SendMessageA(hwnd, TBM_GETRANGEMAX, 0, 0);
            pos = (LONG)SendMessageA(hwnd, TBM_GETPOS, 0, 0);
            ratio = (max_val > min_val)
                ? (double)(pos - min_val) / (double)(max_val - min_val)
                : 0.0;

            if (data->is_volume) {
                player_set_volume(p, (float)ratio);
            } else {
                player_seek_ratio(p, ratio);
                p->user_seeking = 0;
            }
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc, mem;
        RECT rc, track_rc, fill_rc, thumb_rc;
        HBITMAP bmp;
        HGDIOBJ old_bmp, old_pen, old_br;
        ThemePalette pal;
        HBRUSH bg_br, track_br, fill_br, thumb_br;
        HPEN border_pen, thumb_pen;
        LONG min_val, max_val, pos_val;
        double ratio;
        int w, h, cy, margin_x, usable_w, track_left, track_right, thumb_cx, active;
        const int thumb_w = 12;
        const int thumb_h = 18;
        const int track_h = 5;

        if (!p) break;

        hdc = BeginPaint(hwnd, &ps);
        GetClientRect(hwnd, &rc);
        w = rc.right - rc.left;
        h = rc.bottom - rc.top;

        mem = CreateCompatibleDC(hdc);
        bmp = CreateCompatibleBitmap(hdc, w, h);
        old_bmp = SelectObject(mem, bmp);

        pal = make_palette(p->dark_mode);
        bg_br = CreateSolidBrush(pal.bg);
        FillRect(mem, &rc, bg_br);
        DeleteObject(bg_br);

        min_val = (LONG)SendMessageA(hwnd, TBM_GETRANGEMIN, 0, 0);
        max_val = (LONG)SendMessageA(hwnd, TBM_GETRANGEMAX, 0, 0);
        pos_val = (LONG)SendMessageA(hwnd, TBM_GETPOS, 0, 0);
        ratio = (max_val > min_val)
            ? (double)(pos_val - min_val) / (double)(max_val - min_val)
            : 0.0;
        ratio = clamp_double(ratio, 0.0, 1.0);

        margin_x = thumb_w / 2 + 2;
        usable_w = (w - margin_x * 2) > 1 ? (w - margin_x * 2) : 1;
        cy = h / 2;
        track_left = margin_x;
        track_right = margin_x + usable_w;
        thumb_cx = track_left + (int)floor(ratio * (double)usable_w + 0.5);

        track_rc.left = track_left;
        track_rc.top = cy - track_h / 2;
        track_rc.right = track_right;
        track_rc.bottom = cy + track_h / 2;
        track_br = CreateSolidBrush(pal.panel_bg);
        FillRect(mem, &track_rc, track_br);
        DeleteObject(track_br);

        fill_rc.left = track_left;
        fill_rc.top = cy - track_h / 2;
        fill_rc.right = thumb_cx;
        fill_rc.bottom = cy + track_h / 2;
        fill_br = CreateSolidBrush(pal.accent);
        FillRect(mem, &fill_rc, fill_br);
        DeleteObject(fill_br);

        border_pen = CreatePen(PS_SOLID, 1, pal.border);
        old_pen = SelectObject(mem, border_pen);
        old_br = SelectObject(mem, GetStockObject(NULL_BRUSH));
        Rectangle(mem, track_rc.left, track_rc.top, track_rc.right, track_rc.bottom);

        active = (data && data->dragging) || (GetFocus() == hwnd);
        thumb_rc.left = thumb_cx - thumb_w / 2;
        thumb_rc.top = cy - thumb_h / 2;
        thumb_rc.right = thumb_cx + thumb_w / 2;
        thumb_rc.bottom = cy + thumb_h / 2;
        thumb_br = CreateSolidBrush(active ? pal.accent : pal.btn_bg);
        FillRect(mem, &thumb_rc, thumb_br);
        DeleteObject(thumb_br);

        thumb_pen = CreatePen(PS_SOLID, 1, active ? pal.fg : pal.border);
        SelectObject(mem, thumb_pen);
        RoundRect(mem, thumb_rc.left, thumb_rc.top, thumb_rc.right, thumb_rc.bottom, 5, 5);

        SelectObject(mem, old_br);
        SelectObject(mem, old_pen);
        DeleteObject(border_pen);
        DeleteObject(thumb_pen);

        BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old_bmp);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, TrackbarSubclassProc, uIdSubclass);
        free(data);
        break;
    }

    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

/* --- Main Window Procedure --- */

static HWND make_btn_ctrl(AudioPlayer* p, int id, const char* text) {
    HWND h = CreateWindowExA(
        0, "BUTTON", text,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
        0, 0, 40, 32, p->hwnd, (HMENU)(INT_PTR)id,
        GetModuleHandleA(NULL), NULL);
    SendMessageA(h, WM_SETFONT, (WPARAM)p->ui_font, TRUE);
    return h;
}

static HWND make_static_ctrl(AudioPlayer* p, DWORD style, const char* text) {
    HWND h = CreateWindowExA(
        0, "STATIC", text,
        WS_CHILD | WS_VISIBLE | style,
        0, 0, 100, 20, p->hwnd, NULL,
        GetModuleHandleA(NULL), NULL);
    SendMessageA(h, WM_SETFONT, (WPARAM)p->ui_font, TRUE);
    return h;
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AudioPlayer* p = (AudioPlayer*)GetWindowLongPtrA(hwnd, GWLP_USERDATA);

    switch (msg) {
    case WM_NCCREATE: {
        CREATESTRUCTA* cs = (CREATESTRUCTA*)lParam;
        SetWindowLongPtrA(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return TRUE;
    }

    case WM_CREATE: {
        TrackbarSubclassData* pos_data;
        TrackbarSubclassData* vol_data;
        HWND tip_targets[15];
        RECT rc;
        int i;

        p = (AudioPlayer*)GetWindowLongPtrA(hwnd, GWLP_USERDATA);
        p->hwnd = hwnd;

        p->ui_font = CreateFontA(
            -14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");

        p->title_hwnd = make_static_ctrl(p, SS_LEFT | SS_CENTERIMAGE | SS_NOPREFIX, "No file loaded");
        p->theme_btn = make_btn_ctrl(p, IDC_THEME_BTN, "");

        p->pos_slider = CreateWindowExA(
            0, TRACKBAR_CLASSA, "",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS,
            0, 0, 300, 22, hwnd, (HMENU)(INT_PTR)IDC_POS_SLIDER,
            GetModuleHandleA(NULL), NULL);
        SendMessageA(p->pos_slider, TBM_SETRANGE, TRUE, MAKELPARAM(0, 1000));
        pos_data = (TrackbarSubclassData*)calloc(1, sizeof(TrackbarSubclassData));
        if (pos_data) {
            pos_data->player = p;
            pos_data->is_volume = 0;
            SetWindowSubclass(p->pos_slider, TrackbarSubclassProc, 1, (DWORD_PTR)pos_data);
        }

        p->time_hwnd = make_static_ctrl(p, SS_RIGHT | SS_CENTERIMAGE, "00:00 / 00:00");

        p->prev_btn = make_btn_ctrl(p, IDC_PREV_BTN, "");
        p->play_btn = make_btn_ctrl(p, IDC_PLAY_BTN, "");
        p->stop_btn = make_btn_ctrl(p, IDC_STOP_BTN, "");
        p->next_btn = make_btn_ctrl(p, IDC_NEXT_BTN, "");
        p->shuffle_btn = make_btn_ctrl(p, IDC_SHUFFLE_BTN, "");
        p->loop_btn = make_btn_ctrl(p, IDC_LOOP_BTN, "");

        p->vol_icon = make_static_ctrl(p, SS_CENTERIMAGE, "");
        p->vol_slider = CreateWindowExA(
            0, TRACKBAR_CLASSA, "",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS,
            0, 0, 300, 22, hwnd, (HMENU)(INT_PTR)IDC_VOL_SLIDER,
            GetModuleHandleA(NULL), NULL);
        SendMessageA(p->vol_slider, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
        SendMessageA(p->vol_slider, TBM_SETPOS, TRUE, 80);
        vol_data = (TrackbarSubclassData*)calloc(1, sizeof(TrackbarSubclassData));
        if (vol_data) {
            vol_data->player = p;
            vol_data->is_volume = 1;
            SetWindowSubclass(p->vol_slider, TrackbarSubclassProc, 2, (DWORD_PTR)vol_data);
        }
        p->vol_text = make_static_ctrl(p, SS_RIGHT | SS_CENTERIMAGE, "80%");

        p->list_box = CreateWindowExA(
            WS_EX_CLIENTEDGE, "LISTBOX", "",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP |
            LBS_EXTENDEDSEL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_HASSTRINGS | LBS_OWNERDRAWFIXED,
            0, 0, 400, 160, hwnd, (HMENU)(INT_PTR)IDC_LISTBOX,
            GetModuleHandleA(NULL), NULL);
        SendMessageA(p->list_box, WM_SETFONT, (WPARAM)p->ui_font, TRUE);
        SendMessageA(p->list_box, LB_SETITEMHEIGHT, 0, 22);

        p->add_btn = make_btn_ctrl(p, IDC_ADD_BTN, "");
        p->load_m3u_btn = make_btn_ctrl(p, IDC_LOAD_M3U_BTN, "");
        p->save_m3u_btn = make_btn_ctrl(p, IDC_SAVE_M3U_BTN, "");
        p->up_btn = make_btn_ctrl(p, IDC_UP_BTN, "");
        p->down_btn = make_btn_ctrl(p, IDC_DOWN_BTN, "");
        p->rem_btn = make_btn_ctrl(p, IDC_REM_BTN, "");
        p->clr_btn = make_btn_ctrl(p, IDC_CLR_BTN, "");

        p->tooltip_hwnd = CreateWindowExA(
            WS_EX_TOPMOST, TOOLTIPS_CLASSA, NULL,
            WS_POPUP | TTS_ALWAYSTIP,
            CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
            hwnd, NULL, GetModuleHandleA(NULL), NULL);

        player_apply_theme(p, p->dark_mode, 0);

        tip_targets[0] = p->theme_btn;
        tip_targets[1] = p->prev_btn;
        tip_targets[2] = p->play_btn;
        tip_targets[3] = p->stop_btn;
        tip_targets[4] = p->next_btn;
        tip_targets[5] = p->shuffle_btn;
        tip_targets[6] = p->loop_btn;
        tip_targets[7] = p->vol_icon;
        tip_targets[8] = p->add_btn;
        tip_targets[9] = p->load_m3u_btn;
        tip_targets[10] = p->save_m3u_btn;
        tip_targets[11] = p->up_btn;
        tip_targets[12] = p->down_btn;
        tip_targets[13] = p->rem_btn;
        tip_targets[14] = p->clr_btn;
        for (i = 0; i < 15; ++i) register_tooltip(p, tip_targets[i]);

        GetClientRect(hwnd, &rc);
        player_layout_controls(p, rc.right - rc.left, rc.bottom - rc.top);

        SetTimer(hwnd, TIMER_TICK_ID, TIMER_TICK_MS, NULL);
        return 0;
    }

    case WM_GETMINMAXINFO: {
        MINMAXINFO* mmi = (MINMAXINFO*)lParam;
        mmi->ptMinTrackSize.x = 420;
        mmi->ptMinTrackSize.y = 260;
        return 0;
    }

    case WM_SIZE:
        if (p) player_layout_controls(p, LOWORD(lParam), HIWORD(lParam));
        return 0;

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORLISTBOX: {
        HDC hdc;
        HWND ctrl;
        ThemePalette pal;
        if (!p) break;
        hdc = (HDC)wParam;
        ctrl = (HWND)lParam;
        pal = make_palette(p->dark_mode);
        SetTextColor(hdc, pal.fg);
        if (ctrl == p->list_box) {
            SetBkColor(hdc, pal.list_bg);
            return (LRESULT)p->list_brush;
        }
        if (ctrl == p->title_hwnd) {
            SetBkColor(hdc, pal.panel_bg);
            return (LRESULT)p->panel_brush;
        }
        SetBkColor(hdc, pal.bg);
        return (LRESULT)p->bg_brush;
    }

    case WM_ERASEBKGND: {
        RECT rc;
        if (!p || !p->bg_brush) break;
        GetClientRect(hwnd, &rc);
        FillRect((HDC)wParam, &rc, p->bg_brush);
        return 1;
    }

    case WM_DRAWITEM: {
        DRAWITEMSTRUCT* dis;
        ThemePalette pal;
        if (!p) break;
        dis = (DRAWITEMSTRUCT*)lParam;
        pal = make_palette(p->dark_mode);

        if (dis->CtlType == ODT_BUTTON) {
            int pressed = (dis->itemState & ODS_SELECTED) != 0;
            int focused = (dis->itemState & ODS_FOCUS) != 0;
            HBRUSH br = CreateSolidBrush(pressed ? pal.accent : pal.btn_bg);
            HPEN pen;
            HGDIOBJ old_pen, old_br;
            HBITMAP hbm;

            FillRect(dis->hDC, &dis->rcItem, br);
            DeleteObject(br);

            pen = CreatePen(PS_SOLID, 1, focused ? pal.accent : pal.border);
            old_pen = SelectObject(dis->hDC, pen);
            old_br = SelectObject(dis->hDC, GetStockObject(NULL_BRUSH));
            Rectangle(dis->hDC, dis->rcItem.left, dis->rcItem.top, dis->rcItem.right, dis->rcItem.bottom);
            SelectObject(dis->hDC, old_br);
            SelectObject(dis->hDC, old_pen);
            DeleteObject(pen);

            hbm = player_get_btn_bitmap(p, dis->hwndItem);
            if (hbm) {
                HDC mem = CreateCompatibleDC(dis->hDC);
                HGDIOBJ old_bm = SelectObject(mem, hbm);
                int w = dis->rcItem.right - dis->rcItem.left;
                int h = dis->rcItem.bottom - dis->rcItem.top;
                int x = dis->rcItem.left + (w - ICON_SIZE) / 2;
                int y = dis->rcItem.top + (h - ICON_SIZE) / 2;
                BLENDFUNCTION bf;
                bf.BlendOp = AC_SRC_OVER;
                bf.BlendFlags = 0;
                bf.SourceConstantAlpha = 255;
                bf.AlphaFormat = AC_SRC_ALPHA;
                AlphaBlend(dis->hDC, x, y, ICON_SIZE, ICON_SIZE, mem, 0, 0, ICON_SIZE, ICON_SIZE, bf);
                SelectObject(mem, old_bm);
                DeleteDC(mem);
            }
            return TRUE;
        }

        if (dis->CtlType == ODT_LISTBOX && (int)dis->itemID >= 0) {
            int idx = (int)dis->itemID;
            int selected = (dis->itemState & ODS_SELECTED) != 0;
            int current = (idx == p->current_index);
            COLORREF bg = selected ? pal.accent : (current ? pal.panel_bg : pal.list_bg);
            COLORREF fg = selected ? RGB(255, 255, 255) : pal.fg;
            HBRUSH br = CreateSolidBrush(bg);
            char text[512] = {0};
            HGDIOBJ old_font;
            RECT tr;

            FillRect(dis->hDC, &dis->rcItem, br);
            DeleteObject(br);

            SendMessageA(dis->hwndItem, LB_GETTEXT, idx, (LPARAM)text);
            old_font = p->ui_font ? SelectObject(dis->hDC, p->ui_font) : NULL;
            SetBkMode(dis->hDC, TRANSPARENT);
            SetTextColor(dis->hDC, fg);
            tr = dis->rcItem;
            tr.left += 8;
            tr.right -= 6;
            DrawTextA(dis->hDC, text, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            if (old_font) SelectObject(dis->hDC, old_font);
            return TRUE;
        }
        break;
    }

    case WM_HSCROLL: {
        HWND ctrl;
        UINT code;
        if (!p) break;
        ctrl = (HWND)lParam;
        code = LOWORD(wParam);

        if (ctrl == p->pos_slider) {
            if (!p->user_seeking && code == TB_ENDTRACK) {
                LRESULT pos = SendMessageA(p->pos_slider, TBM_GETPOS, 0, 0);
                player_seek_ratio(p, (double)pos / 1000.0);
            }
            InvalidateRect(ctrl, NULL, FALSE);
            return 0;
        }
        if (ctrl == p->vol_slider) {
            player_set_volume(p, player_get_volume_value(p));
            InvalidateRect(ctrl, NULL, FALSE);
            return 0;
        }
        break;
    }

    case WM_COMMAND: {
        int id, code;
        if (!p) break;
        id = LOWORD(wParam);
        code = HIWORD(wParam);

        if (id == IDC_LISTBOX && code == LBN_DBLCLK) {
            int idx = (int)SendMessageA(p->list_box, LB_GETCURSEL, 0, 0);
            if (idx >= 0) player_load_index(p, idx, 1);
            return 0;
        }

        switch (id) {
        case IDC_THEME_BTN:    player_apply_theme(p, !p->dark_mode, 1); break;
        case IDC_PREV_BTN:     player_prev_track(p); break;
        case IDC_PLAY_BTN:     player_toggle_play(p); break;
        case IDC_STOP_BTN:     player_stop(p); break;
        case IDC_NEXT_BTN:     player_next_track(p, 1); break;
        case IDC_SHUFFLE_BTN:  player_toggle_shuffle(p); break;
        case IDC_LOOP_BTN:     player_cycle_loop_mode(p); break;
        case IDC_ADD_BTN:      show_add_mp3_dialog(p); break;
        case IDC_LOAD_M3U_BTN: show_load_m3u_dialog(p); break;
        case IDC_SAVE_M3U_BTN: show_save_m3u_dialog(p); break;
        case IDC_UP_BTN:       player_move_selected(p, -1); break;
        case IDC_DOWN_BTN:     player_move_selected(p, 1); break;
        case IDC_REM_BTN:      player_remove_selected(p); break;
        case IDC_CLR_BTN:      player_clear_playlist(p); break;
        default: break;
        }
        return 0;
    }

    case WM_TIMER:
        if (wParam == TIMER_TICK_ID && p) {
            player_update_position_ui(p);
            return 0;
        }
        break;

    case WM_DESTROY:
        KillTimer(hwnd, TIMER_TICK_ID);
        if (p) player_write_status_value(p, "Nothing", 1);
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    INITCOMMONCONTROLSEX icc;
    PlayerConfig cfg;
    AudioPlayer player;
    WNDCLASSEXA wc;
    HWND hwnd;
    MSG msg;

    (void)hPrevInstance;
    (void)lpCmdLine;

    memset(&icc, 0, sizeof(icc));
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);

    cfg = load_config();
    player_init(&player);
    player.dark_mode = cfg.dark_mode;

    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconA(hInstance, MAKEINTRESOURCEA(IDI_APP_ICON));
    if (!wc.hIcon) wc.hIcon = LoadIconA(NULL, IDI_APPLICATION);
    wc.hIconSm = (HICON)LoadImageA(hInstance, MAKEINTRESOURCEA(IDI_APP_ICON), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
    if (!wc.hIconSm) wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    wc.lpszClassName = "BmpWin32PlayerClass";
    RegisterClassExA(&wc);

    hwnd = CreateWindowExA(
        0, wc.lpszClassName, "BMP MP3 Player",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 460, 370,
        NULL, NULL, hInstance, &player);

    if (!hwnd) {
        player_destroy(&player);
        return 1;
    }

    SendMessageA(hwnd, WM_SETICON, ICON_BIG, (LPARAM)wc.hIcon);
    SendMessageA(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)wc.hIconSm);

    SetWindowTextA(hwnd, "BMP MP3 Player");
    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_SPACE && GetFocus() != player.list_box) {
            player_toggle_play(&player);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }

    player_destroy(&player);
    return (int)msg.wParam;
}
