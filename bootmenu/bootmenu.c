/*
 * bootmenu.c - Native DRM/KMS (/dev/dri/card0) + /dev/fb0 fallback + touch
 * GRUB-style boot menu for Lanix Ilium Pad E7 (Rockchip RK3126C,
 * 1024x600 LVDS, gslX680 touch).
 *
 * Pure C99, zero external dependencies, statically compiled for ARMv7.
 *
 * Exit codes:
 *   10 : Main menu timeout (5 s) or display unavailable -> auto-default
 *        (init boots Linux if found, otherwise falls back to stock Android)
 *   11 : User explicitly tapped LINUX
 *   20 : User explicitly tapped ANDROID
 *   30 : Error screen (--error-no-os) completed (user tapped APAGAR AHORA
 *        or 3 s countdown expired)
 */

#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef HOST_PREVIEW
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <linux/fb.h>
#include <linux/input.h>
#endif

/* ---------------- Exit codes ---------------- */
#define EXIT_TIMEOUT_AUTO 10
#define EXIT_LINUX_TAP    11
#define EXIT_ANDROID_TAP  20
#define EXIT_POWEROFF     30

/* ---------------- Standard 8x8 ASCII bitmap font (32..126) ----------------
 * Bit 0 = leftmost pixel, Bit 7 = rightmost pixel (font8x8_basic).
 */
static const uint8_t FONT8X8[95][8] = {
    /* 32 space */ {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    /* 33 '!' */   {0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00},
    /* 34 '"' */   {0x36,0x36,0x24,0x00,0x00,0x00,0x00,0x00},
    /* 35 '#' */   {0x36,0x36,0x7F,0x36,0x7F,0x36,0x36,0x00},
    /* 36 '$' */   {0x0C,0x3E,0x03,0x1E,0x30,0x1F,0x0C,0x00},
    /* 37 '%' */   {0x00,0x63,0x33,0x18,0x0C,0x66,0x63,0x00},
    /* 38 '&' */   {0x1C,0x36,0x1C,0x6E,0x3B,0x33,0x6E,0x00},
    /* 39 ''' */   {0x0C,0x0C,0x06,0x00,0x00,0x00,0x00,0x00},
    /* 40 '(' */   {0x18,0x0C,0x06,0x06,0x06,0x0C,0x18,0x00},
    /* 41 ')' */   {0x0C,0x18,0x30,0x30,0x30,0x18,0x0C,0x00},
    /* 42 '*' */   {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00},
    /* 43 '+' */   {0x00,0x18,0x18,0x7E,0x18,0x18,0x00,0x00},
    /* 44 ',' */   {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x0C},
    /* 45 '-' */   {0x00,0x00,0x00,0x7E,0x00,0x00,0x00,0x00},
    /* 46 '.' */   {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00},
    /* 47 '/' */   {0x60,0x30,0x18,0x0C,0x06,0x03,0x01,0x00},
    /* 48 '0' */   {0x3E,0x63,0x73,0x7B,0x6F,0x67,0x3E,0x00},
    /* 49 '1' */   {0x0C,0x0E,0x0C,0x0C,0x0C,0x0C,0x3F,0x00},
    /* 50 '2' */   {0x1E,0x33,0x30,0x1C,0x06,0x33,0x3F,0x00},
    /* 51 '3' */   {0x1E,0x33,0x30,0x1C,0x30,0x33,0x1E,0x00},
    /* 52 '4' */   {0x38,0x3C,0x36,0x33,0x7F,0x30,0x78,0x00},
    /* 53 '5' */   {0x3F,0x03,0x1F,0x30,0x30,0x33,0x1E,0x00},
    /* 54 '6' */   {0x1C,0x06,0x03,0x1F,0x33,0x33,0x1E,0x00},
    /* 55 '7' */   {0x3F,0x33,0x30,0x18,0x0C,0x0C,0x0C,0x00},
    /* 56 '8' */   {0x1E,0x33,0x33,0x1E,0x33,0x33,0x1E,0x00},
    /* 57 '9' */   {0x1E,0x33,0x33,0x3E,0x30,0x18,0x0E,0x00},
    /* 58 ':' */   {0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x00},
    /* 59 ';' */   {0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x0C},
    /* 60 '<' */   {0x18,0x0C,0x06,0x03,0x06,0x0C,0x18,0x00},
    /* 61 '=' */   {0x00,0x00,0x7E,0x00,0x00,0x7E,0x00,0x00},
    /* 62 '>' */   {0x06,0x0C,0x18,0x30,0x18,0x0C,0x06,0x00},
    /* 63 '?' */   {0x1E,0x33,0x30,0x18,0x0C,0x00,0x0C,0x00},
    /* 64 '@' */   {0x3E,0x63,0x7B,0x7B,0x7B,0x03,0x1E,0x00},
    /* 65 'A' */   {0x0C,0x1E,0x33,0x33,0x3F,0x33,0x33,0x00},
    /* 66 'B' */   {0x3F,0x66,0x66,0x3E,0x66,0x66,0x3F,0x00},
    /* 67 'C' */   {0x3C,0x66,0x03,0x03,0x03,0x66,0x3C,0x00},
    /* 68 'D' */   {0x1F,0x36,0x66,0x66,0x66,0x36,0x1F,0x00},
    /* 69 'E' */   {0x7F,0x46,0x16,0x1E,0x16,0x46,0x7F,0x00},
    /* 70 'F' */   {0x7F,0x46,0x16,0x1E,0x16,0x06,0x0F,0x00},
    /* 71 'G' */   {0x3C,0x66,0x03,0x03,0x73,0x66,0x7C,0x00},
    /* 72 'H' */   {0x33,0x33,0x33,0x3F,0x33,0x33,0x33,0x00},
    /* 73 'I' */   {0x1E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00},
    /* 74 'J' */   {0x78,0x30,0x30,0x30,0x33,0x33,0x1E,0x00},
    /* 75 'K' */   {0x67,0x66,0x36,0x1E,0x36,0x66,0x67,0x00},
    /* 76 'L' */   {0x0F,0x06,0x06,0x06,0x46,0x66,0x7F,0x00},
    /* 77 'M' */   {0x63,0x77,0x7F,0x7F,0x6B,0x63,0x63,0x00},
    /* 78 'N' */   {0x63,0x67,0x6F,0x7B,0x73,0x63,0x63,0x00},
    /* 79 'O' */   {0x1C,0x36,0x63,0x63,0x63,0x36,0x1C,0x00},
    /* 80 'P' */   {0x3F,0x66,0x66,0x3E,0x06,0x06,0x0F,0x00},
    /* 81 'Q' */   {0x1E,0x33,0x33,0x33,0x3B,0x1E,0x38,0x00},
    /* 82 'R' */   {0x3F,0x66,0x66,0x3E,0x36,0x66,0x67,0x00},
    /* 83 'S' */   {0x1E,0x33,0x07,0x0E,0x38,0x33,0x1E,0x00},
    /* 84 'T' */   {0x3F,0x2D,0x0C,0x0C,0x0C,0x0C,0x1E,0x00},
    /* 85 'U' */   {0x33,0x33,0x33,0x33,0x33,0x33,0x3F,0x00},
    /* 86 'V' */   {0x33,0x33,0x33,0x33,0x33,0x1E,0x0C,0x00},
    /* 87 'W' */   {0x63,0x63,0x63,0x6B,0x7F,0x77,0x63,0x00},
    /* 88 'X' */   {0x63,0x63,0x36,0x1C,0x1C,0x36,0x63,0x00},
    /* 89 'Y' */   {0x33,0x33,0x33,0x1E,0x0C,0x0C,0x1E,0x00},
    /* 90 'Z' */   {0x7F,0x63,0x31,0x18,0x4C,0x66,0x7F,0x00},
    /* 91 '[' */   {0x1E,0x06,0x06,0x06,0x06,0x06,0x1E,0x00},
    /* 92 '\' */   {0x03,0x06,0x0C,0x18,0x30,0x60,0x40,0x00},
    /* 93 ']' */   {0x1E,0x18,0x18,0x18,0x18,0x18,0x1E,0x00},
    /* 94 '^' */   {0x08,0x1C,0x36,0x63,0x00,0x00,0x00,0x00},
    /* 95 '_' */   {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF},
    /* 96 grave */ {0x0C,0x0C,0x18,0x00,0x00,0x00,0x00,0x00},
    /* 97 'a' */   {0x00,0x00,0x1E,0x30,0x3E,0x33,0x6E,0x00},
    /* 98 'b' */   {0x07,0x06,0x06,0x3E,0x66,0x66,0x3B,0x00},
    /* 99 'c' */   {0x00,0x00,0x1E,0x33,0x03,0x33,0x1E,0x00},
    /* 100 'd' */  {0x38,0x30,0x30,0x3E,0x33,0x33,0x6E,0x00},
    /* 101 'e' */  {0x00,0x00,0x1E,0x33,0x3F,0x03,0x1E,0x00},
    /* 102 'f' */  {0x1C,0x36,0x06,0x0F,0x06,0x06,0x0F,0x00},
    /* 103 'g' */  {0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x1F},
    /* 104 'h' */  {0x07,0x06,0x36,0x6E,0x66,0x66,0x67,0x00},
    /* 105 'i' */  {0x0C,0x00,0x0E,0x0C,0x0C,0x0C,0x1E,0x00},
    /* 106 'j' */  {0x30,0x00,0x30,0x30,0x30,0x33,0x33,0x1E},
    /* 107 'k' */  {0x07,0x06,0x66,0x36,0x1E,0x36,0x67,0x00},
    /* 108 'l' */  {0x0E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00},
    /* 109 'm' */  {0x00,0x00,0x33,0x7F,0x7F,0x6B,0x63,0x00},
    /* 110 'n' */  {0x00,0x00,0x1F,0x33,0x33,0x33,0x33,0x00},
    /* 111 'o' */  {0x00,0x00,0x1E,0x33,0x33,0x33,0x1E,0x00},
    /* 112 'p' */  {0x00,0x00,0x3B,0x66,0x66,0x3E,0x06,0x0F},
    /* 113 'q' */  {0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x78},
    /* 114 'r' */  {0x00,0x00,0x3B,0x6E,0x66,0x06,0x0F,0x00},
    /* 115 's' */  {0x00,0x00,0x3E,0x03,0x1E,0x30,0x1F,0x00},
    /* 116 't' */  {0x08,0x0C,0x3E,0x0C,0x0C,0x2C,0x18,0x00},
    /* 117 'u' */  {0x00,0x00,0x33,0x33,0x33,0x33,0x6E,0x00},
    /* 118 'v' */  {0x00,0x00,0x33,0x33,0x33,0x1E,0x0C,0x00},
    /* 119 'w' */  {0x00,0x00,0x63,0x6B,0x7F,0x7F,0x36,0x00},
    /* 120 'x' */  {0x00,0x00,0x63,0x36,0x1C,0x36,0x63,0x00},
    /* 121 'y' */  {0x00,0x00,0x33,0x33,0x33,0x3E,0x30,0x1F},
    /* 122 'z' */  {0x00,0x00,0x3F,0x19,0x0C,0x26,0x3F,0x00},
    /* 123 '{' */  {0x38,0x0C,0x0C,0x07,0x0C,0x0C,0x38,0x00},
    /* 124 '|' */  {0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x00},
    /* 125 '}' */  {0x07,0x0C,0x0C,0x38,0x0C,0x0C,0x07,0x00},
    /* 126 '~' */  {0x6E,0x3B,0x00,0x00,0x00,0x00,0x00,0x00},
};

/* ---------------- Canvas / Display abstraction ---------------- */
#ifndef HOST_PREVIEW
typedef struct {
    uint32_t handle;
    uint32_t fb_id;
    uint32_t pitch;
    uint64_t size;
    uint8_t *map;
} DrmDumbBuf;
#endif

typedef struct {
    int width;
    int height;
    int bpp;          /* 16 or 32 */
    int line_length;  /* bytes per row in fb */
    int r_off, r_len;
    int g_off, g_len;
    int b_off, b_len;
    uint32_t *rgb_buf; /* 0x00RRGGBB double buffer (width * height) */
    /* fb0 backend */
    uint8_t  *fb_mem;
    size_t    fb_size;
    int       fb_fd;
#ifndef HOST_PREVIEW
    /* DRM/KMS backend */
    bool      use_drm;
    int       drm_fd;
    uint32_t  drm_conn_id;
    uint32_t  drm_crtc_id;
    struct drm_mode_modeinfo drm_mode;
    DrmDumbBuf drm_bufs[2];
    int       drm_front;
    bool      drm_setcrtc_warned;
#endif
} Canvas;

typedef struct {
    int x, y, w, h;
} Rect;

typedef struct {
    bool error_mode;
    bool linux_found;
    char linux_desc[128];
    int  timeout_sec;
} MenuConfig;

typedef struct {
    Rect btn_linux;
    Rect btn_android;
    Rect btn_poweroff;
} MenuLayout;

static bool rect_contains(Rect r, int x, int y) {
    return x >= r.x && x < (r.x + r.w) && y >= r.y && y < (r.y + r.h);
}

static MenuLayout compute_layout(int w, int h) {
    MenuLayout l;
    int margin_x = (w * 56) / 1024;
    int gap_x    = (w * 48) / 1024;
    int btn_w    = (w - 2 * margin_x - gap_x) / 2;
    int btn_y    = (h * 176) / 600;
    int btn_h    = (h * 260) / 600;

    l.btn_linux   = (Rect){ margin_x, btn_y, btn_w, btn_h };
    l.btn_android = (Rect){ margin_x + btn_w + gap_x, btn_y, btn_w, btn_h };

    int pw_w = (w * 500) / 1024;
    int pw_h = (h * 112) / 600;
    l.btn_poweroff = (Rect){ (w - pw_w) / 2, (h * 416) / 600, pw_w, pw_h };
    return l;
}

static int map_axis(int raw, int min_v, int max_v, int screen_dim) {
    if (screen_dim <= 1) return 0;
    if (max_v <= min_v) {
        if (raw < 0) return 0;
        if (raw >= screen_dim) return screen_dim - 1;
        return raw;
    }
    long long num = (long long)(raw - min_v) * (long long)(screen_dim - 1);
    long long den = (long long)(max_v - min_v);
    long long v = num / den;
    if (v < 0) v = 0;
    if (v >= screen_dim) v = screen_dim - 1;
    return (int)v;
}

/* ---------------- Drawing primitives ---------------- */
static void fill_rect(Canvas *c, int x, int y, int w, int h, uint32_t rgb) {
    if (w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > c->width ? c->width : (x + w);
    int y1 = (y + h) > c->height ? c->height : (y + h);
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *row = &c->rgb_buf[yy * c->width];
        for (int xx = x0; xx < x1; xx++) {
            row[xx] = rgb;
        }
    }
}

static void draw_rect_border(Canvas *c, int x, int y, int w, int h, int t, uint32_t rgb) {
    if (t <= 0 || w <= 0 || h <= 0) return;
    fill_rect(c, x, y, w, t, rgb);
    fill_rect(c, x, y + h - t, w, t, rgb);
    fill_rect(c, x, y, t, h, rgb);
    fill_rect(c, x + w - t, y, t, h, rgb);
}

static void draw_char(Canvas *c, int x, int y, char ch, int scale, uint32_t rgb) {
    unsigned char uc = (unsigned char)ch;
    if (uc < 32 || uc > 126) uc = '?';
    const uint8_t *glyph = FONT8X8[uc - 32];
    for (int row = 0; row < 8; row++) {
        uint8_t bits = glyph[row];
        if (!bits) continue;
        for (int col = 0; col < 8; col++) {
            if (bits & (1u << col)) {
                fill_rect(c, x + col * scale, y + row * scale, scale, scale, rgb);
            }
        }
    }
}

static int text_width(const char *s, int scale) {
    return (int)strlen(s) * 8 * scale;
}

static void draw_text(Canvas *c, int x, int y, const char *s, int scale, uint32_t rgb) {
    int cx = x;
    while (*s) {
        draw_char(c, cx, y, *s, scale, rgb);
        cx += 8 * scale;
        s++;
    }
}

static void draw_text_centered(Canvas *c, int area_x, int area_w, int y, const char *s, int scale, uint32_t rgb) {
    int tw = text_width(s, scale);
    int tx = area_x + (area_w - tw) / 2;
    draw_text(c, tx, y, s, scale, rgb);
}

static void truncate_str(const char *src, char *dst, size_t dst_sz, int max_chars) {
    if (dst_sz == 0) return;
    size_t len = strlen(src);
    if ((int)len <= max_chars && len < dst_sz) {
        memcpy(dst, src, len + 1);
        return;
    }
    int keep = max_chars;
    if ((size_t)keep >= dst_sz) keep = (int)dst_sz - 1;
    if (keep > 3) {
        memcpy(dst, src, (size_t)(keep - 3));
        memcpy(dst + keep - 3, "...", 4);
    } else if (keep > 0) {
        memcpy(dst, src, (size_t)keep);
        dst[keep] = '\0';
    } else {
        dst[0] = '\0';
    }
}

/* ---------------- Color palette ---------------- */
#define COL_BG          0x0D1117u
#define COL_HEADER      0x161B22u
#define COL_BORDER      0x30363Du
#define COL_TEXT        0xF0F6FCu
#define COL_TEXT_SUB    0xC9D1D9u
#define COL_TEXT_MUTED  0x8B949Eu

#define COL_GREEN_BG    0x122B1Eu
#define COL_GREEN_BD    0x2EA043u
#define COL_GREEN_HI    0x3FB950u

#define COL_BLUE_BG     0x13263Au
#define COL_BLUE_PRESS  0x1F4266u
#define COL_BLUE_BD     0x58A6FFu

#define COL_ANDR_BG     0x16241Bu
#define COL_ANDR_PRESS  0x244230u

#define COL_AMBER_BG    0x2B2112u
#define COL_AMBER_BD    0xD29922u
#define COL_AMBER_HI    0xF2CC60u

#define COL_ERR_BG      0x140D0Eu
#define COL_ERR_HEADER  0x281416u
#define COL_ERR_PANEL   0x1F1315u
#define COL_ERR_RED     0xF85149u
#define COL_ERR_PINK    0xFF7B72u
#define COL_ERR_BTN     0x8E1F24u
#define COL_ERR_BTN_PR  0xB62324u
#define COL_ERR_SUB     0xFFDCD7u

#define COL_TRACK       0x21262Du

/* ---------------- Screen rendering ---------------- */
static void render_main_menu(Canvas *c, const MenuConfig *cfg, const MenuLayout *l,
                             int remaining_ms, int total_ms, int pressed_btn) {
    fill_rect(c, 0, 0, c->width, c->height, COL_BG);

    /* Top header bar */
    int hdr_h = 80;
    fill_rect(c, 0, 0, c->width, hdr_h, COL_HEADER);
    fill_rect(c, 0, hdr_h, c->width, 2, COL_BORDER);
    draw_text_centered(c, 0, c->width, 28, "LANIX ILIUM PAD E7 - HYBRID BOOT v2.1", 3, COL_TEXT);

    /* Status badge */
    int badge_x = 92;
    int badge_w = c->width - 2 * badge_x;
    int badge_y = 102;
    int badge_h = 46;
    char badge_txt[96];
    if (cfg->linux_found) {
        fill_rect(c, badge_x, badge_y, badge_w, badge_h, COL_GREEN_BG);
        draw_rect_border(c, badge_x, badge_y, badge_w, badge_h, 2, COL_GREEN_BD);
        fill_rect(c, badge_x + 18, badge_y + 15, 16, 16, COL_GREEN_HI);
        char short_desc[48];
        truncate_str(cfg->linux_desc[0] ? cfg->linux_desc : "Linux (.img)", short_desc, sizeof(short_desc), 32);
        snprintf(badge_txt, sizeof(badge_txt), "LINUX DETECTADO: %s", short_desc);
        draw_text_centered(c, badge_x + 36, badge_w - 44, badge_y + 15, badge_txt, 2, COL_TEXT);
    } else {
        fill_rect(c, badge_x, badge_y, badge_w, badge_h, COL_AMBER_BG);
        draw_rect_border(c, badge_x, badge_y, badge_w, badge_h, 2, COL_AMBER_BD);
        fill_rect(c, badge_x + 18, badge_y + 15, 16, 16, COL_AMBER_HI);
        draw_text_centered(c, badge_x + 36, badge_w - 44, badge_y + 15,
                           "SIN IMAGEN LINUX EN INTERNO NI MICROSD", 2, COL_AMBER_HI);
    }

    /* Left Button: LINUX */
    {
        Rect b = l->btn_linux;
        uint32_t bg = (pressed_btn == 1) ? COL_BLUE_PRESS : COL_BLUE_BG;
        uint32_t bd = cfg->linux_found ? COL_BLUE_BD : 0x6E7681u;
        fill_rect(c, b.x, b.y, b.w, b.h, bg);
        draw_rect_border(c, b.x, b.y, b.w, b.h, 3, bd);
        fill_rect(c, b.x + 3, b.y + 3, b.w - 6, 8, bd);

        draw_text_centered(c, b.x, b.w, b.y + 32, "SISTEMA LINUX", 2, COL_TEXT_MUTED);
        draw_text_centered(c, b.x, b.w, b.y + 76, "LINUX", 4, COL_TEXT);

        if (cfg->linux_found) {
            char sub[48];
            truncate_str(cfg->linux_desc, sub, sizeof(sub), 24);
            draw_text_centered(c, b.x, b.w, b.y + 138, sub, 2, COL_TEXT_SUB);
            int pw = 216, ph = 34;
            int px = b.x + (b.w - pw) / 2;
            int py = b.y + b.h - 54;
            fill_rect(c, px, py, pw, ph, COL_GREEN_BG);
            draw_rect_border(c, px, py, pw, ph, 2, COL_GREEN_HI);
            draw_text_centered(c, px, pw, py + 9, "POR DEFECTO", 2, COL_GREEN_HI);
        } else {
            draw_text_centered(c, b.x, b.w, b.y + 134, "Interno (/sdcard/linux/)", 2, COL_TEXT_SUB);
            draw_text_centered(c, b.x, b.w, b.y + 162, "o microSD", 2, COL_TEXT_SUB);
            draw_text_centered(c, b.x, b.w, b.y + b.h - 42, "Sin imagen detectada", 2, COL_AMBER_HI);
        }
    }

    /* Right Button: ANDROID */
    {
        Rect b = l->btn_android;
        uint32_t bg = (pressed_btn == 2) ? COL_ANDR_PRESS : COL_ANDR_BG;
        uint32_t bd = cfg->linux_found ? COL_GREEN_BD : COL_AMBER_BD;
        fill_rect(c, b.x, b.y, b.w, b.h, bg);
        draw_rect_border(c, b.x, b.y, b.w, b.h, 3, bd);
        fill_rect(c, b.x + 3, b.y + 3, b.w - 6, 8, bd);

        draw_text_centered(c, b.x, b.w, b.y + 32, "SISTEMA DE FABRICA", 2, COL_TEXT_MUTED);
        draw_text_centered(c, b.x, b.w, b.y + 76, "ANDROID", 4, COL_TEXT);
        draw_text_centered(c, b.x, b.w, b.y + 138, "Arranque normal", 2, COL_TEXT_SUB);
        draw_text_centered(c, b.x, b.w, b.y + 164, "del sistema", 2, COL_TEXT_SUB);

        if (!cfg->linux_found) {
            int pw = 216, ph = 34;
            int px = b.x + (b.w - pw) / 2;
            int py = b.y + b.h - 54;
            fill_rect(c, px, py, pw, ph, COL_AMBER_BG);
            draw_rect_border(c, px, py, pw, ph, 2, COL_AMBER_HI);
            draw_text_centered(c, px, pw, py + 9, "POR DEFECTO", 2, COL_AMBER_HI);
        }
    }

    /* Footer: countdown + progress bar */
    int sec_ceil = (remaining_ms + 999) / 1000;
    if (sec_ceil < 0) sec_ceil = 0;
    char cd_txt[80];
    if (cfg->linux_found) {
        snprintf(cd_txt, sizeof(cd_txt), "Arrancando Linux en %d s...", sec_ceil);
    } else {
        snprintf(cd_txt, sizeof(cd_txt), "Sin Linux - Android en %d s...", sec_ceil);
    }
    draw_text_centered(c, 0, c->width, 466, cd_txt, 2, COL_TEXT);

    int bar_x = 112;
    int bar_w = c->width - 2 * bar_x;
    int bar_y = 502;
    int bar_h = 22;
    fill_rect(c, bar_x, bar_y, bar_w, bar_h, COL_TRACK);
    draw_rect_border(c, bar_x, bar_y, bar_w, bar_h, 2, COL_BORDER);
    if (total_ms > 0 && remaining_ms > 0) {
        int fill_w = (int)(((long long)(bar_w - 4) * remaining_ms) / total_ms);
        if (fill_w > bar_w - 4) fill_w = bar_w - 4;
        if (fill_w > 0) {
            uint32_t bar_col = cfg->linux_found ? COL_BLUE_BD : COL_AMBER_HI;
            fill_rect(c, bar_x + 2, bar_y + 2, fill_w, bar_h - 4, bar_col);
        }
    }

    draw_text_centered(c, 0, c->width, 544, "Toca una opcion para elegir", 2, COL_TEXT_MUTED);
}

static void render_error_screen(Canvas *c, const MenuLayout *l,
                                int remaining_ms, int total_ms, int pressed_btn) {
    fill_rect(c, 0, 0, c->width, c->height, COL_ERR_BG);

    /* Top header bar */
    int hdr_h = 74;
    fill_rect(c, 0, 0, c->width, hdr_h, COL_ERR_HEADER);
    fill_rect(c, 0, hdr_h, c->width, 3, COL_ERR_RED);
    draw_text_centered(c, 0, c->width, 25, "LANIX ILIUM PAD E7 - HYBRID BOOT v2.1", 3, COL_TEXT);

    /* Central warning panel */
    int px = 64, py = 96, pw = c->width - 128, ph = 476;
    fill_rect(c, px, py, pw, ph, COL_ERR_PANEL);
    draw_rect_border(c, px, py, pw, ph, 3, COL_ERR_RED);

    /* Warning icon badge [ ! ] */
    int ix = (c->width - 96) / 2, iy = 118, iw = 96, ih = 46;
    fill_rect(c, ix, iy, iw, ih, COL_AMBER_BG);
    draw_rect_border(c, ix, iy, iw, ih, 2, COL_AMBER_HI);
    draw_text_centered(c, ix, iw, iy + 11, "!", 3, COL_AMBER_HI);

    /* Title */
    draw_text_centered(c, px, pw, 184, "NO SE ENCONTRO SISTEMA OPERATIVO", 3, COL_ERR_PINK);

    /* Message */
    draw_text_centered(c, px, pw, 236, "No se encontro imagen Linux (.img)", 2, COL_TEXT);
    draw_text_centered(c, px, pw, 266, "en /sdcard/linux/ ni en microSD.", 2, COL_TEXT);

    /* Countdown */
    int sec_ceil = (remaining_ms + 999) / 1000;
    if (sec_ceil < 0) sec_ceil = 0;
    char cd_txt[64];
    snprintf(cd_txt, sizeof(cd_txt), "Apagando en %d s...", sec_ceil);
    draw_text_centered(c, px, pw, 316, cd_txt, 3, COL_AMBER_HI);

    /* Progress bar */
    int bar_x = 162, bar_w = c->width - 324, bar_y = 360, bar_h = 20;
    fill_rect(c, bar_x, bar_y, bar_w, bar_h, COL_TRACK);
    draw_rect_border(c, bar_x, bar_y, bar_w, bar_h, 2, COL_ERR_RED);
    if (total_ms > 0 && remaining_ms > 0) {
        int fill_w = (int)(((long long)(bar_w - 4) * remaining_ms) / total_ms);
        if (fill_w > bar_w - 4) fill_w = bar_w - 4;
        if (fill_w > 0) {
            fill_rect(c, bar_x + 2, bar_y + 2, fill_w, bar_h - 4, COL_ERR_RED);
        }
    }

    /* Manual poweroff button */
    Rect b = l->btn_poweroff;
    uint32_t bg = (pressed_btn == 3) ? COL_ERR_BTN_PR : COL_ERR_BTN;
    fill_rect(c, b.x, b.y, b.w, b.h, bg);
    draw_rect_border(c, b.x, b.y, b.w, b.h, 3, COL_ERR_PINK);
    draw_text_centered(c, b.x, b.w, b.y + 28, "APAGAR AHORA", 3, COL_TEXT);
    draw_text_centered(c, b.x, b.w, b.y + 72, "Toca para apagar manualmente", 2, COL_ERR_SUB);
}

/* ---------------- Pure state machine (testable on host) ---------------- */
typedef struct {
    bool down;
    bool was_down;
    int  cur_x, cur_y;
    int  press_x, press_y;
    int  pressed_btn; /* 0=none, 1=linux, 2=android, 3=poweroff */
} TouchUiState;

static int hit_test(const MenuConfig *cfg, const MenuLayout *l, int x, int y) {
    if (cfg->error_mode) {
        if (rect_contains(l->btn_poweroff, x, y)) return 3;
        return 0;
    } else {
        if (rect_contains(l->btn_linux, x, y)) return 1;
        if (rect_contains(l->btn_android, x, y)) return 2;
        return 0;
    }
}

static int ui_step_touch(TouchUiState *st, const MenuConfig *cfg, const MenuLayout *l,
                         bool touch_down, int x, int y, int elapsed_ms) {
    st->was_down = st->down;
    st->down = touch_down;
    if (touch_down) {
        st->cur_x = x;
        st->cur_y = y;
    }

    if (elapsed_ms < 200) {
        st->pressed_btn = 0;
        return 0;
    }

    if (st->down && !st->was_down) {
        st->press_x = x;
        st->press_y = y;
        st->pressed_btn = hit_test(cfg, l, x, y);
        return 0;
    }

    if (st->down && st->was_down) {
        return 0;
    }

    if (!st->down && st->was_down) {
        int rel = hit_test(cfg, l, st->cur_x, st->cur_y);
        int chosen = (rel != 0 && (st->pressed_btn == 0 || rel == st->pressed_btn)) ? rel : 0;
        st->pressed_btn = 0;
        if (chosen == 1) return EXIT_LINUX_TAP;
        if (chosen == 2) return EXIT_ANDROID_TAP;
        if (chosen == 3) return EXIT_POWEROFF;
    }
    return 0;
}

static int ui_timeout_exit(const MenuConfig *cfg) {
    return cfg->error_mode ? EXIT_POWEROFF : EXIT_TIMEOUT_AUTO;
}

#ifndef HOST_PREVIEW
/* ---------------- Backlight & FB0 unblank (enables gslX680 IRQ) ---------------- */
static void write_sysfs_str(const char *path, const char *val) {
    int fd = open(path, O_WRONLY);
    if (fd >= 0) {
        ssize_t n = write(fd, val, strlen(val));
        (void)n;
        close(fd);
    }
}

static int read_sysfs_int(const char *path, int fallback) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return fallback;
    char buf[32];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return fallback;
    buf[n] = '\0';
    return atoi(buf);
}

static void ensure_display_awake(void) {
    /*
     * CRITICAL on Rockchip RK3126C / gslX680-d708:
     * Unblanking fb0 BEFORE acquiring DRM master triggers FB_EVENT_BLANK
     * (FB_BLANK_UNBLANK) -> gsl_ts_late_resume() -> enable_irq().
     */
    write_sysfs_str("/sys/class/graphics/fb0/blank", "0");

    DIR *d = opendir("/sys/class/backlight");
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char bpath[512], mpath[512];
        snprintf(bpath, sizeof(bpath), "/sys/class/backlight/%s/brightness", de->d_name);
        snprintf(mpath, sizeof(mpath), "/sys/class/backlight/%s/max_brightness", de->d_name);
        int cur = read_sysfs_int(bpath, -1);
        int maxb = read_sysfs_int(mpath, 255);
        if (cur <= 0) {
            int target = (maxb > 0) ? (maxb / 2) : 128;
            if (target < 96 && maxb >= 96) target = 96;
            if (target > maxb && maxb > 0) target = maxb;
            char vbuf[16];
            snprintf(vbuf, sizeof(vbuf), "%d", target);
            write_sysfs_str(bpath, vbuf);
        }
    }
    closedir(d);
}

/* ---------------- Pure C99 DRM/KMS backend (/dev/dri/card0) ---------------- */
static void drm_destroy_buf(int fd, DrmDumbBuf *b) {
    if (b->map && b->map != MAP_FAILED) {
        munmap(b->map, (size_t)b->size);
    }
    b->map = NULL;
    if (b->fb_id != 0) {
        uint32_t id = b->fb_id;
        ioctl(fd, DRM_IOCTL_MODE_RMFB, &id);
        b->fb_id = 0;
    }
    if (b->handle != 0) {
        struct drm_mode_destroy_dumb dreq;
        memset(&dreq, 0, sizeof(dreq));
        dreq.handle = b->handle;
        ioctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
        b->handle = 0;
    }
}

static bool drm_create_buf(int fd, uint32_t w, uint32_t h, DrmDumbBuf *b) {
    memset(b, 0, sizeof(*b));

    struct drm_mode_create_dumb creq;
    memset(&creq, 0, sizeof(creq));
    creq.width  = w;
    creq.height = h;
    creq.bpp    = 32;
    if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq) < 0) {
        fprintf(stderr, "[bootmenu] drm CREATE_DUMB failed: %s\n", strerror(errno));
        return false;
    }
    b->handle = creq.handle;
    b->pitch  = creq.pitch;
    b->size   = creq.size;

    struct drm_mode_fb_cmd fb;
    memset(&fb, 0, sizeof(fb));
    fb.width  = w;
    fb.height = h;
    fb.pitch  = creq.pitch;
    fb.bpp    = 32;
    fb.depth  = 24;
    fb.handle = creq.handle;
    if (ioctl(fd, DRM_IOCTL_MODE_ADDFB, &fb) < 0) {
        fprintf(stderr, "[bootmenu] drm ADDFB failed: %s\n", strerror(errno));
        drm_destroy_buf(fd, b);
        return false;
    }
    b->fb_id = fb.fb_id;

    struct drm_mode_map_dumb mreq;
    memset(&mreq, 0, sizeof(mreq));
    mreq.handle = creq.handle;
    if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &mreq) < 0) {
        fprintf(stderr, "[bootmenu] drm MAP_DUMB failed: %s\n", strerror(errno));
        drm_destroy_buf(fd, b);
        return false;
    }

    b->map = mmap(NULL, (size_t)creq.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)mreq.offset);
    if (b->map == MAP_FAILED) {
        b->map = NULL;
        fprintf(stderr, "[bootmenu] drm mmap failed: %s\n", strerror(errno));
        drm_destroy_buf(fd, b);
        return false;
    }
    memset(b->map, 0, (size_t)creq.size);
    return true;
}

static uint32_t drm_find_crtc_for_encoder(int fd, uint32_t enc_id,
                                          const uint32_t *crtcs, uint32_t num_crtcs) {
    if (enc_id == 0) return 0;
    struct drm_mode_get_encoder enc;
    memset(&enc, 0, sizeof(enc));
    enc.encoder_id = enc_id;
    if (ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &enc) < 0) return 0;
    if (enc.crtc_id != 0) return enc.crtc_id;
    for (uint32_t i = 0; i < num_crtcs; i++) {
        if (enc.possible_crtcs & (1u << i)) {
            return crtcs[i];
        }
    }
    return 0;
}

static int connector_priority(uint32_t type) {
    switch (type) {
    case DRM_MODE_CONNECTOR_LVDS: return 100;
    case DRM_MODE_CONNECTOR_DSI:  return 95;
    case DRM_MODE_CONNECTOR_eDP:  return 90;
    default:                      return 50;
    }
}

static bool drm_open(Canvas *c) {
    memset(c, 0, sizeof(*c));
    c->fb_fd  = -1;
    c->drm_fd = -1;

    const char *card_path = "/dev/dri/card0";
    int fd = open(card_path, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "[bootmenu] drm open %s failed: %s\n", card_path, strerror(errno));
        return false;
    }

    if (ioctl(fd, DRM_IOCTL_SET_MASTER, 0) < 0) {
        fprintf(stderr, "[bootmenu] drm SET_MASTER note: %s\n", strerror(errno));
    }

    struct drm_mode_card_res res;
    memset(&res, 0, sizeof(res));
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) {
        fprintf(stderr, "[bootmenu] drm GETRESOURCES(1) failed: %s\n", strerror(errno));
        ioctl(fd, DRM_IOCTL_DROP_MASTER, 0);
        close(fd);
        return false;
    }

    if (res.count_connectors == 0 || res.count_crtcs == 0) {
        fprintf(stderr, "[bootmenu] drm no connectors/crtcs (conn=%u crtc=%u)\n",
                res.count_connectors, res.count_crtcs);
        ioctl(fd, DRM_IOCTL_DROP_MASTER, 0);
        close(fd);
        return false;
    }

    uint32_t *conns = calloc(res.count_connectors, sizeof(uint32_t));
    uint32_t *crtcs = calloc(res.count_crtcs, sizeof(uint32_t));
    uint32_t *encs  = res.count_encoders ? calloc(res.count_encoders, sizeof(uint32_t)) : NULL;
    uint32_t *fbs   = res.count_fbs ? calloc(res.count_fbs, sizeof(uint32_t)) : NULL;
    if (!conns || !crtcs) {
        free(conns); free(crtcs); free(encs); free(fbs);
        ioctl(fd, DRM_IOCTL_DROP_MASTER, 0);
        close(fd);
        return false;
    }

    res.connector_id_ptr = (uint64_t)(uintptr_t)conns;
    res.crtc_id_ptr      = (uint64_t)(uintptr_t)crtcs;
    res.encoder_id_ptr   = (uint64_t)(uintptr_t)encs;
    res.fb_id_ptr        = (uint64_t)(uintptr_t)fbs;

    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) {
        fprintf(stderr, "[bootmenu] drm GETRESOURCES(2) failed: %s\n", strerror(errno));
        free(conns); free(crtcs); free(encs); free(fbs);
        ioctl(fd, DRM_IOCTL_DROP_MASTER, 0);
        close(fd);
        return false;
    }

    uint32_t best_conn = 0;
    uint32_t best_crtc = 0;
    int      best_prio = -1;
    struct drm_mode_modeinfo best_mode;
    memset(&best_mode, 0, sizeof(best_mode));

    for (uint32_t i = 0; i < res.count_connectors; i++) {
        struct drm_mode_get_connector conn;
        memset(&conn, 0, sizeof(conn));
        conn.connector_id = conns[i];
        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) < 0) continue;
        if (conn.connection != 1 || conn.count_modes == 0) continue; /* 1 == DRM_MODE_CONNECTED */

        struct drm_mode_modeinfo *modes = calloc(conn.count_modes, sizeof(*modes));
        uint32_t *c_encs  = conn.count_encoders ? calloc(conn.count_encoders, sizeof(uint32_t)) : NULL;
        uint32_t *c_props = conn.count_props ? calloc(conn.count_props, sizeof(uint32_t)) : NULL;
        uint64_t *c_pvals = conn.count_props ? calloc(conn.count_props, sizeof(uint64_t)) : NULL;
        if (!modes) {
            free(c_encs); free(c_props); free(c_pvals);
            continue;
        }
        conn.modes_ptr       = (uint64_t)(uintptr_t)modes;
        conn.encoders_ptr    = (uint64_t)(uintptr_t)c_encs;
        conn.props_ptr       = (uint64_t)(uintptr_t)c_props;
        conn.prop_values_ptr = (uint64_t)(uintptr_t)c_pvals;

        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) == 0 && conn.count_modes > 0) {
            uint32_t crtc_id = drm_find_crtc_for_encoder(fd, conn.encoder_id, crtcs, res.count_crtcs);
            if (crtc_id == 0 && c_encs) {
                for (uint32_t e = 0; e < conn.count_encoders && crtc_id == 0; e++) {
                    crtc_id = drm_find_crtc_for_encoder(fd, c_encs[e], crtcs, res.count_crtcs);
                }
            }
            int prio = connector_priority(conn.connector_type);
            if (crtc_id != 0 && prio > best_prio) {
                best_prio = prio;
                best_conn = conn.connector_id;
                best_crtc = crtc_id;
                best_mode = modes[0];
                for (uint32_t m = 0; m < conn.count_modes; m++) {
                    if (modes[m].type & DRM_MODE_TYPE_PREFERRED) {
                        best_mode = modes[m];
                        break;
                    }
                }
            }
        }
        free(modes); free(c_encs); free(c_props); free(c_pvals);
    }

    free(conns); free(crtcs); free(encs); free(fbs);

    if (best_conn == 0 || best_crtc == 0 || best_mode.hdisplay == 0 || best_mode.vdisplay == 0) {
        fprintf(stderr, "[bootmenu] drm no connected connector+crtc found\n");
        ioctl(fd, DRM_IOCTL_DROP_MASTER, 0);
        close(fd);
        return false;
    }

    if (!drm_create_buf(fd, best_mode.hdisplay, best_mode.vdisplay, &c->drm_bufs[0]) ||
        !drm_create_buf(fd, best_mode.hdisplay, best_mode.vdisplay, &c->drm_bufs[1])) {
        drm_destroy_buf(fd, &c->drm_bufs[0]);
        drm_destroy_buf(fd, &c->drm_bufs[1]);
        ioctl(fd, DRM_IOCTL_DROP_MASTER, 0);
        close(fd);
        return false;
    }

    c->rgb_buf = calloc((size_t)best_mode.hdisplay * (size_t)best_mode.vdisplay, sizeof(uint32_t));
    if (!c->rgb_buf) {
        drm_destroy_buf(fd, &c->drm_bufs[0]);
        drm_destroy_buf(fd, &c->drm_bufs[1]);
        ioctl(fd, DRM_IOCTL_DROP_MASTER, 0);
        close(fd);
        return false;
    }

    c->use_drm     = true;
    c->drm_fd      = fd;
    c->drm_conn_id = best_conn;
    c->drm_crtc_id = best_crtc;
    c->drm_mode    = best_mode;
    c->drm_front   = 0;
    c->width       = (int)best_mode.hdisplay;
    c->height      = (int)best_mode.vdisplay;
    c->bpp         = 32;
    c->line_length = (int)c->drm_bufs[0].pitch;
    c->r_off = 16; c->r_len = 8;
    c->g_off = 8;  c->g_len = 8;
    c->b_off = 0;  c->b_len = 8;

    fprintf(stderr, "[bootmenu] display=drm %dx%d conn=%u crtc=%u pitch=%u\n",
            c->width, c->height, c->drm_conn_id, c->drm_crtc_id, c->drm_bufs[0].pitch);
    return true;
}

static void drm_flush(Canvas *c) {
    int idx = c->drm_front ^ 1;
    DrmDumbBuf *b = &c->drm_bufs[idx];
    for (int y = 0; y < c->height; y++) {
        const uint32_t *src = &c->rgb_buf[y * c->width];
        uint32_t *dst = (uint32_t *)(b->map + (size_t)y * (size_t)b->pitch);
        for (int x = 0; x < c->width; x++) {
            dst[x] = 0xFF000000u | (src[x] & 0x00FFFFFFu);
        }
    }

    struct drm_mode_crtc crtc;
    memset(&crtc, 0, sizeof(crtc));
    crtc.set_connectors_ptr = (uint64_t)(uintptr_t)&c->drm_conn_id;
    crtc.count_connectors   = 1;
    crtc.crtc_id            = c->drm_crtc_id;
    crtc.fb_id              = b->fb_id;
    crtc.x                  = 0;
    crtc.y                  = 0;
    crtc.mode_valid         = 1;
    crtc.mode               = c->drm_mode;

    if (ioctl(c->drm_fd, DRM_IOCTL_MODE_SETCRTC, &crtc) < 0) {
        if (!c->drm_setcrtc_warned) {
            fprintf(stderr, "[bootmenu] drm SETCRTC failed: %s\n", strerror(errno));
            c->drm_setcrtc_warned = true;
        }
    } else {
        c->drm_front = idx;
    }
}

static void drm_close(Canvas *c) {
    if (c->drm_fd >= 0) {
        ioctl(c->drm_fd, DRM_IOCTL_DROP_MASTER, 0);
        drm_destroy_buf(c->drm_fd, &c->drm_bufs[0]);
        drm_destroy_buf(c->drm_fd, &c->drm_bufs[1]);
        close(c->drm_fd);
        c->drm_fd = -1;
    }
    if (c->rgb_buf) {
        free(c->rgb_buf);
        c->rgb_buf = NULL;
    }
    c->use_drm = false;
}

/* ---------------- Fallback /dev/fb0 backend ---------------- */
static bool fb_open(Canvas *c) {
    memset(c, 0, sizeof(*c));
    c->drm_fd = -1;
    c->fb_fd  = open("/dev/fb0", O_RDWR);
    if (c->fb_fd < 0) {
        fprintf(stderr, "[bootmenu] fb0 open failed: %s\n", strerror(errno));
        return false;
    }

    struct fb_var_screeninfo vinfo;
    struct fb_fix_screeninfo finfo;
    if (ioctl(c->fb_fd, FBIOGET_VSCREENINFO, &vinfo) < 0 ||
        ioctl(c->fb_fd, FBIOGET_FSCREENINFO, &finfo) < 0) {
        fprintf(stderr, "[bootmenu] fb0 ioctl failed: %s\n", strerror(errno));
        close(c->fb_fd);
        c->fb_fd = -1;
        return false;
    }

    if (vinfo.xres == 0 || vinfo.yres == 0 ||
        (vinfo.bits_per_pixel != 16 && vinfo.bits_per_pixel != 32)) {
        close(c->fb_fd);
        c->fb_fd = -1;
        return false;
    }

    c->width       = (int)vinfo.xres;
    c->height      = (int)vinfo.yres;
    c->bpp         = (int)vinfo.bits_per_pixel;
    c->line_length = (int)finfo.line_length;
    c->r_off       = (int)vinfo.red.offset;
    c->r_len       = (int)vinfo.red.length;
    c->g_off       = (int)vinfo.green.offset;
    c->g_len       = (int)vinfo.green.length;
    c->b_off       = (int)vinfo.blue.offset;
    c->b_len       = (int)vinfo.blue.length;

    if (c->r_len == 0 && c->g_len == 0 && c->b_len == 0) {
        if (c->bpp == 16) {
            c->r_off = 11; c->r_len = 5;
            c->g_off = 5;  c->g_len = 6;
            c->b_off = 0;  c->b_len = 5;
        } else {
            c->r_off = 16; c->r_len = 8;
            c->g_off = 8;  c->g_len = 8;
            c->b_off = 0;  c->b_len = 8;
        }
    }

    size_t min_size = (size_t)c->line_length * (size_t)c->height;
    c->fb_size = finfo.smem_len >= min_size ? finfo.smem_len : min_size;
    c->fb_mem = mmap(NULL, c->fb_size, PROT_READ | PROT_WRITE, MAP_SHARED, c->fb_fd, 0);
    if (c->fb_mem == MAP_FAILED) {
        c->fb_mem = NULL;
        close(c->fb_fd);
        c->fb_fd = -1;
        return false;
    }

    c->rgb_buf = calloc((size_t)c->width * (size_t)c->height, sizeof(uint32_t));
    if (!c->rgb_buf) {
        munmap(c->fb_mem, c->fb_size);
        c->fb_mem = NULL;
        close(c->fb_fd);
        c->fb_fd = -1;
        return false;
    }

    if (vinfo.yoffset != 0 || vinfo.xoffset != 0) {
        vinfo.xoffset = 0;
        vinfo.yoffset = 0;
        ioctl(c->fb_fd, FBIOPAN_DISPLAY, &vinfo);
    }

    fprintf(stderr, "[bootmenu] display=fb0 %dx%d bpp=%d line=%d\n",
            c->width, c->height, c->bpp, c->line_length);
    return true;
}

static inline uint32_t pack_pixel(const Canvas *c, uint32_t rgb) {
    uint32_t r = (rgb >> 16) & 0xFFu;
    uint32_t g = (rgb >> 8)  & 0xFFu;
    uint32_t b = rgb & 0xFFu;
    uint32_t rv = (c->r_len < 8) ? (r >> (8 - c->r_len)) : r;
    uint32_t gv = (c->g_len < 8) ? (g >> (8 - c->g_len)) : g;
    uint32_t bv = (c->b_len < 8) ? (b >> (8 - c->b_len)) : b;
    uint32_t px = (rv << c->r_off) | (gv << c->g_off) | (bv << c->b_off);
    if (c->bpp == 32) {
        uint32_t mask = (((1u << c->r_len) - 1u) << c->r_off) |
                        (((1u << c->g_len) - 1u) << c->g_off) |
                        (((1u << c->b_len) - 1u) << c->b_off);
        px |= (~mask);
    }
    return px;
}

static void fb_flush(Canvas *c, uint8_t *row_tmp) {
    if (!c->fb_mem || !c->rgb_buf) return;
    for (int y = 0; y < c->height; y++) {
        const uint32_t *src = &c->rgb_buf[y * c->width];
        if (c->bpp == 32) {
            uint32_t *dst = (uint32_t *)row_tmp;
            for (int x = 0; x < c->width; x++) {
                dst[x] = pack_pixel(c, src[x]);
            }
            memcpy(c->fb_mem + (size_t)y * (size_t)c->line_length, row_tmp, (size_t)c->width * 4);
        } else {
            uint16_t *dst = (uint16_t *)row_tmp;
            for (int x = 0; x < c->width; x++) {
                dst[x] = (uint16_t)pack_pixel(c, src[x]);
            }
            memcpy(c->fb_mem + (size_t)y * (size_t)c->line_length, row_tmp, (size_t)c->width * 2);
        }
    }
}

static void fb_close(Canvas *c) {
    if (c->rgb_buf) { free(c->rgb_buf); c->rgb_buf = NULL; }
    if (c->fb_mem)  { munmap(c->fb_mem, c->fb_size); c->fb_mem = NULL; }
    if (c->fb_fd >= 0) { close(c->fb_fd); c->fb_fd = -1; }
}

static void display_flush(Canvas *c, uint8_t *row_tmp) {
    if (c->use_drm) {
        drm_flush(c);
    } else {
        fb_flush(c, row_tmp);
    }
}

static void display_close(Canvas *c) {
    if (c->use_drm) {
        drm_close(c);
    } else {
        fb_close(c);
    }
}

/* ---------------- Touchscreen discovery & evdev decoder ---------------- */
#define TEST_BIT(bit, arr) (((arr)[(bit) / 8] >> ((bit) % 8)) & 1)

typedef struct {
    int  fd;
    bool use_mt;
    int  min_x, max_x;
    int  min_y, max_y;
    int  cur_slot;
    bool mt_b_active;
    bool mt_a_seen_xy;
    bool down;
    int  raw_x, raw_y;
    char dev_path[512];
    char dev_name[128];
} TouchDev;

static bool strcasestr_ascii(const char *hay, const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0) return true;
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

static int score_touch_device(int fd, bool *out_use_mt, int *min_x, int *max_x,
                              int *min_y, int *max_y, char *name_out, size_t name_sz) {
    char name[128] = {0};
    ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);

    if (strcasestr_ascii(name, "sc7a20") ||
        strcasestr_ascii(name, "gsensor") ||
        strcasestr_ascii(name, "accel") ||
        strcasestr_ascii(name, "gyro")) {
        return -1;
    }

    uint8_t ev_bits[(EV_MAX + 7) / 8] = {0};
    uint8_t abs_bits[(ABS_MAX + 7) / 8] = {0};
    if (ioctl(fd, EVIOCGBIT(0, sizeof(ev_bits)), ev_bits) < 0) return -1;
    if (!TEST_BIT(EV_ABS, ev_bits)) return -1;
    if (ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(abs_bits)), abs_bits) < 0) return -1;

    bool has_mt = TEST_BIT(ABS_MT_POSITION_X, abs_bits) && TEST_BIT(ABS_MT_POSITION_Y, abs_bits);
    bool has_st = TEST_BIT(ABS_X, abs_bits) && TEST_BIT(ABS_Y, abs_bits);
    if (!has_mt && !has_st) return -1;

    struct input_absinfo ax = {0}, ay = {0};
    if (has_mt) {
        ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &ax);
        ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &ay);
        *out_use_mt = true;
    } else {
        ioctl(fd, EVIOCGABS(ABS_X), &ax);
        ioctl(fd, EVIOCGABS(ABS_Y), &ay);
        *out_use_mt = false;
    }
    *min_x = ax.minimum; *max_x = ax.maximum;
    *min_y = ay.minimum; *max_y = ay.maximum;
    snprintf(name_out, name_sz, "%s", name);

    int score = has_mt ? 50 : 20;
    if (strcasestr_ascii(name, "gsl")) score += 100;
    else if (strcasestr_ascii(name, "touch") || strcasestr_ascii(name, "ts")) score += 40;
    return score;
}

static void scan_touch_dir(const char *dirpath, TouchDev *best, int *best_score) {
    DIR *d = opendir(dirpath);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strncmp(de->d_name, "event", 5) != 0) continue;
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", dirpath, de->d_name);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        bool use_mt = false;
        int mnx = 0, mxx = 0, mny = 0, mxy = 0;
        char nm[128] = {0};
        int sc = score_touch_device(fd, &use_mt, &mnx, &mxx, &mny, &mxy, nm, sizeof(nm));
        if (sc > *best_score) {
            if (best->fd >= 0) close(best->fd);
            best->fd     = fd;
            best->use_mt = use_mt;
            best->min_x  = mnx;
            best->max_x  = mxx;
            best->min_y  = mny;
            best->max_y  = mxy;
            snprintf(best->dev_path, sizeof(best->dev_path), "%s", path);
            snprintf(best->dev_name, sizeof(best->dev_name), "%s", nm);
            *best_score  = sc;
        } else {
            close(fd);
        }
    }
    closedir(d);
}

static void touch_open(TouchDev *td) {
    memset(td, 0, sizeof(*td));
    td->fd = -1;
    int best_score = -1;
    scan_touch_dir("/dev/input", td, &best_score);
    if (td->fd < 0) {
        scan_touch_dir("/dev", td, &best_score);
    }
    if (td->fd >= 0) {
        fprintf(stderr, "[bootmenu] touch=%s name=\"%s\" mt=%d x=[%d..%d] y=[%d..%d]\n",
                td->dev_path, td->dev_name, td->use_mt ? 1 : 0,
                td->min_x, td->max_x, td->min_y, td->max_y);
    } else {
        fprintf(stderr, "[bootmenu] touch=none\n");
    }
}

static void touch_close(TouchDev *td) {
    if (td->fd >= 0) {
        close(td->fd);
        td->fd = -1;
    }
}

static bool touch_poll_events(TouchDev *td, int screen_w, int screen_h,
                              bool *out_down, int *out_x, int *out_y) {
    if (td->fd < 0) return false;
    struct input_event ev;
    bool got_syn = false;

    while (read(td->fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
        if (ev.type == EV_ABS) {
            switch (ev.code) {
            case ABS_MT_SLOT:
                td->cur_slot = ev.value;
                break;
            case ABS_MT_TRACKING_ID:
                if (td->cur_slot == 0) {
                    td->mt_b_active = true;
                    td->down = (ev.value >= 0);
                }
                break;
            case ABS_MT_POSITION_X:
                if (td->cur_slot == 0) {
                    td->raw_x = ev.value;
                    td->mt_a_seen_xy = true;
                }
                break;
            case ABS_MT_POSITION_Y:
                if (td->cur_slot == 0) {
                    td->raw_y = ev.value;
                    td->mt_a_seen_xy = true;
                }
                break;
            case ABS_X:
                if (!td->use_mt) td->raw_x = ev.value;
                break;
            case ABS_Y:
                if (!td->use_mt) td->raw_y = ev.value;
                break;
            default:
                break;
            }
        } else if (ev.type == EV_KEY && ev.code == BTN_TOUCH) {
            if (!td->mt_b_active) {
                td->down = (ev.value != 0);
            }
        } else if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
            if (td->use_mt && !td->mt_b_active) {
                td->down = td->mt_a_seen_xy;
            }
            td->mt_a_seen_xy = false;
            *out_down = td->down;
            *out_x = map_axis(td->raw_x, td->min_x, td->max_x, screen_w);
            *out_y = map_axis(td->raw_y, td->min_y, td->max_y, screen_h);
            got_syn = true;
        }
    }
    return got_syn;
}

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000LL);
}

static int run_live_menu(const MenuConfig *cfg) {
    /* Step A: unblank fb0 & wake backlight BEFORE acquiring DRM master */
    ensure_display_awake();

    /* Step B: try DRM/KMS (/dev/dri/card0) first, fall back to /dev/fb0 */
    Canvas c;
    if (!drm_open(&c)) {
        fprintf(stderr, "[bootmenu] drm unavailable, falling back to /dev/fb0\n");
        if (!fb_open(&c)) {
            int rc = ui_timeout_exit(cfg);
            fprintf(stderr, "[bootmenu] display=none exit=%d\n", rc);
            return rc;
        }
    }

    uint8_t *row_tmp = NULL;
    if (!c.use_drm) {
        row_tmp = malloc((size_t)c.width * 4);
        if (!row_tmp) {
            display_close(&c);
            return ui_timeout_exit(cfg);
        }
    }

    TouchDev td;
    touch_open(&td);

    MenuLayout layout = compute_layout(c.width, c.height);
    TouchUiState ui;
    memset(&ui, 0, sizeof(ui));

    int total_ms = cfg->timeout_sec * 1000;
    long long start_t = now_ms();
    int exit_code = 0;

    while (1) {
        long long elapsed = now_ms() - start_t;
        int rem_ms = total_ms - (int)elapsed;
        if (rem_ms <= 0) {
            exit_code = ui_timeout_exit(cfg);
            break;
        }

        if (cfg->error_mode) {
            render_error_screen(&c, &layout, rem_ms, total_ms, ui.pressed_btn);
        } else {
            render_main_menu(&c, cfg, &layout, rem_ms, total_ms, ui.pressed_btn);
        }
        display_flush(&c, row_tmp);

        struct pollfd pfd;
        int nfds = 0;
        if (td.fd >= 0) {
            pfd.fd = td.fd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            nfds = 1;
        }

        int wait_ms = rem_ms < 100 ? rem_ms : 100;
        int pr = poll(nfds ? &pfd : NULL, (nfds_t)nfds, wait_ms);
        if (pr > 0 && nfds == 1 && (pfd.revents & POLLIN)) {
            bool down = false;
            int tx = 0, ty = 0;
            if (touch_poll_events(&td, c.width, c.height, &down, &tx, &ty)) {
                int el_now = (int)(now_ms() - start_t);
                int rc = ui_step_touch(&ui, cfg, &layout, down, tx, ty, el_now);
                if (rc != 0) {
                    exit_code = rc;
                    break;
                }
            }
        }
    }

    /* Step C: release DRM master & clean up all display/input resources */
    touch_close(&td);
    free(row_tmp);
    display_close(&c);
    fprintf(stderr, "[bootmenu] exit=%d\n", exit_code);
    return exit_code;
}
#endif /* !HOST_PREVIEW */

#ifdef HOST_PREVIEW
/* ---------------- Pure-C PNG writer (uncompressed DEFLATE, zero deps) ---------------- */
static uint32_t crc32_calc(const uint8_t *buf, size_t len) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        c ^= buf[i];
        for (int k = 0; k < 8; k++) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
    }
    return c ^ 0xFFFFFFFFu;
}

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v);
}

static bool write_chunk(FILE *fp, const char type[4], const uint8_t *data, uint32_t len) {
    uint8_t hdr[8];
    put_be32(hdr, len);
    memcpy(hdr + 4, type, 4);
    if (fwrite(hdr, 1, 8, fp) != 8) return false;
    if (len > 0 && fwrite(data, 1, len, fp) != len) return false;
    uint8_t *crc_buf = malloc(4 + len);
    if (!crc_buf) return false;
    memcpy(crc_buf, type, 4);
    if (len > 0) memcpy(crc_buf + 4, data, len);
    uint32_t crc = crc32_calc(crc_buf, 4 + len);
    free(crc_buf);
    uint8_t cb[4];
    put_be32(cb, crc);
    return fwrite(cb, 1, 4, fp) == 4;
}

static bool save_png(const char *path, const Canvas *c) {
    FILE *fp = fopen(path, "wb");
    if (!fp) return false;
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (fwrite(sig, 1, 8, fp) != 8) { fclose(fp); return false; }

    uint8_t ihdr[13];
    put_be32(ihdr + 0, (uint32_t)c->width);
    put_be32(ihdr + 4, (uint32_t)c->height);
    ihdr[8] = 8;
    ihdr[9] = 2;
    ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    if (!write_chunk(fp, "IHDR", ihdr, 13)) { fclose(fp); return false; }

    size_t row_bytes = 1 + (size_t)c->width * 3;
    size_t raw_len = row_bytes * (size_t)c->height;
    uint8_t *raw = malloc(raw_len);
    if (!raw) { fclose(fp); return false; }

    uint32_t s1 = 1, s2 = 0;
    for (int y = 0; y < c->height; y++) {
        uint8_t *dst = raw + (size_t)y * row_bytes;
        dst[0] = 0;
        const uint32_t *src = &c->rgb_buf[y * c->width];
        for (int x = 0; x < c->width; x++) {
            uint32_t px = src[x];
            dst[1 + x * 3 + 0] = (uint8_t)((px >> 16) & 0xFFu);
            dst[1 + x * 3 + 1] = (uint8_t)((px >> 8) & 0xFFu);
            dst[1 + x * 3 + 2] = (uint8_t)(px & 0xFFu);
        }
        for (size_t i = 0; i < row_bytes; i++) {
            s1 = (s1 + dst[i]) % 65521u;
            s2 = (s2 + s1) % 65521u;
        }
    }
    uint32_t adler = (s2 << 16) | s1;

    size_t nblocks = (raw_len + 65534) / 65535;
    size_t zlen = 2 + raw_len + nblocks * 5 + 4;
    uint8_t *zbuf = malloc(zlen);
    if (!zbuf) { free(raw); fclose(fp); return false; }
    size_t pos = 0;
    zbuf[pos++] = 0x78;
    zbuf[pos++] = 0x01;
    size_t off = 0;
    while (off < raw_len) {
        size_t chunk = raw_len - off;
        if (chunk > 65535) chunk = 65535;
        bool last = (off + chunk == raw_len);
        zbuf[pos++] = last ? 0x01 : 0x00;
        zbuf[pos++] = (uint8_t)(chunk & 0xFFu);
        zbuf[pos++] = (uint8_t)((chunk >> 8) & 0xFFu);
        uint16_t nlen = (uint16_t)(~chunk);
        zbuf[pos++] = (uint8_t)(nlen & 0xFFu);
        zbuf[pos++] = (uint8_t)((nlen >> 8) & 0xFFu);
        memcpy(zbuf + pos, raw + off, chunk);
        pos += chunk;
        off += chunk;
    }
    put_be32(zbuf + pos, adler);
    pos += 4;
    free(raw);

    bool ok = write_chunk(fp, "IDAT", zbuf, (uint32_t)pos);
    free(zbuf);
    if (ok) ok = write_chunk(fp, "IEND", NULL, 0);
    fclose(fp);
    return ok;
}

/* ---------------- Host Unit Tests ---------------- */
static int g_fails = 0;
#define EXPECT(cond, msg) do { \
    if (!(cond)) { fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); g_fails++; } \
} while (0)

static int run_unit_tests(void) {
    EXPECT(map_axis(0, 0, 1024, 1024) == 0, "map_axis min");
    EXPECT(map_axis(1024, 0, 1024, 1024) == 1023, "map_axis max");
    EXPECT(map_axis(512, 0, 1024, 1024) == 511, "map_axis mid");
    EXPECT(map_axis(-50, 0, 4095, 1024) == 0, "map_axis clamp low");
    EXPECT(map_axis(5000, 0, 4095, 1024) == 1023, "map_axis clamp high");
    EXPECT(map_axis(300, 0, 600, 600) == 299, "map_axis y mid");
    EXPECT(map_axis(100, 100, 100, 1024) == 100, "map_axis degenerate range");

    MenuLayout l = compute_layout(1024, 600);
    EXPECT(l.btn_linux.w > 400 && l.btn_linux.h > 200, "linux button large enough");
    EXPECT(l.btn_android.w > 400 && l.btn_android.h > 200, "android button large enough");
    EXPECT(l.btn_linux.x + l.btn_linux.w < l.btn_android.x, "buttons non-overlapping");

    MenuConfig cfg_main = { .error_mode = false, .linux_found = true, .timeout_sec = 5 };
    MenuConfig cfg_err  = { .error_mode = true,  .linux_found = false, .timeout_sec = 3 };

    int lx = l.btn_linux.x + l.btn_linux.w / 2;
    int ly = l.btn_linux.y + l.btn_linux.h / 2;
    int ax = l.btn_android.x + l.btn_android.w / 2;
    int ay = l.btn_android.y + l.btn_android.h / 2;
    int px = l.btn_poweroff.x + l.btn_poweroff.w / 2;
    int py = l.btn_poweroff.y + l.btn_poweroff.h / 2;

    EXPECT(hit_test(&cfg_main, &l, lx, ly) == 1, "hit_test linux center");
    EXPECT(hit_test(&cfg_main, &l, ax, ay) == 2, "hit_test android center");
    EXPECT(hit_test(&cfg_main, &l, 512, 300) == 0, "hit_test gap between buttons");
    EXPECT(hit_test(&cfg_main, &l, 10, 10) == 0, "hit_test header");
    EXPECT(hit_test(&cfg_err,  &l, px, py) == 3, "hit_test poweroff center");
    EXPECT(hit_test(&cfg_err,  &l, 100, 100) == 0, "hit_test error outside button");

    TouchUiState st;
    memset(&st, 0, sizeof(st));
    EXPECT(ui_step_touch(&st, &cfg_main, &l, true,  lx, ly, 50) == 0, "ignore early press");
    EXPECT(ui_step_touch(&st, &cfg_main, &l, false, lx, ly, 150) == 0, "ignore early release");

    EXPECT(ui_step_touch(&st, &cfg_main, &l, true,  lx, ly, 500) == 0, "linux press down");
    EXPECT(st.pressed_btn == 1, "linux highlighted on press");
    EXPECT(ui_step_touch(&st, &cfg_main, &l, false, lx, ly, 620) == EXIT_LINUX_TAP, "linux release -> 11");

    EXPECT(ui_step_touch(&st, &cfg_main, &l, true,  ax, ay, 800) == 0, "android press down");
    EXPECT(st.pressed_btn == 2, "android highlighted on press");
    EXPECT(ui_step_touch(&st, &cfg_main, &l, false, ax, ay, 900) == EXIT_ANDROID_TAP, "android release -> 20");

    EXPECT(ui_step_touch(&st, &cfg_main, &l, true,  lx, ly, 1000) == 0, "drag start");
    EXPECT(ui_step_touch(&st, &cfg_main, &l, true,  512, 300, 1050) == 0, "drag outside");
    EXPECT(ui_step_touch(&st, &cfg_main, &l, false, 512, 300, 1100) == 0, "release outside cancels");

    memset(&st, 0, sizeof(st));
    EXPECT(ui_step_touch(&st, &cfg_err, &l, true,  px, py, 400) == 0, "poweroff press");
    EXPECT(st.pressed_btn == 3, "poweroff highlighted");
    EXPECT(ui_step_touch(&st, &cfg_err, &l, false, px, py, 500) == EXIT_POWEROFF, "poweroff release -> 30");

    EXPECT(ui_timeout_exit(&cfg_main) == EXIT_TIMEOUT_AUTO, "main timeout -> 10");
    EXPECT(ui_timeout_exit(&cfg_err)  == EXIT_POWEROFF, "error timeout -> 30");

    if (g_fails == 0) {
        printf("ALL UNIT TESTS PASSED (100%%)\n");
        return 0;
    }
    fprintf(stderr, "UNIT TESTS FAILED: %d failures\n", g_fails);
    return 1;
}
#endif /* HOST_PREVIEW */

/* ---------------- CLI parsing & main ---------------- */
int main(int argc, char **argv) {
    MenuConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.timeout_sec = -1;

#ifdef HOST_PREVIEW
    const char *render_png_path = NULL;
    bool do_tests = false;
#endif

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--linux-found") == 0 && i + 1 < argc) {
            cfg.linux_found = true;
            snprintf(cfg.linux_desc, sizeof(cfg.linux_desc), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--no-linux") == 0) {
            cfg.linux_found = false;
            cfg.linux_desc[0] = '\0';
        } else if (strcmp(argv[i], "--error-no-os") == 0) {
            cfg.error_mode = true;
        } else if (strcmp(argv[i], "--timeout") == 0 && i + 1 < argc) {
            cfg.timeout_sec = atoi(argv[++i]);
        }
#ifdef HOST_PREVIEW
        else if (strcmp(argv[i], "--render-png") == 0 && i + 1 < argc) {
            render_png_path = argv[++i];
        } else if (strcmp(argv[i], "--run-tests") == 0) {
            do_tests = true;
        }
#endif
    }

    if (cfg.timeout_sec <= 0) {
        cfg.timeout_sec = cfg.error_mode ? 3 : 5;
    }

#ifdef HOST_PREVIEW
    if (do_tests) {
        return run_unit_tests();
    }
    if (render_png_path) {
        Canvas c;
        memset(&c, 0, sizeof(c));
        c.width = 1024;
        c.height = 600;
        c.rgb_buf = calloc((size_t)c.width * (size_t)c.height, sizeof(uint32_t));
        if (!c.rgb_buf) return 1;
        MenuLayout l = compute_layout(c.width, c.height);
        int total_ms = cfg.timeout_sec * 1000;
        int rem_ms = cfg.error_mode ? 2400 : 4200;
        if (cfg.error_mode) {
            render_error_screen(&c, &l, rem_ms, total_ms, 0);
        } else {
            render_main_menu(&c, &cfg, &l, rem_ms, total_ms, 0);
        }
        bool ok = save_png(render_png_path, &c);
        free(c.rgb_buf);
        if (!ok) {
            fprintf(stderr, "Failed to save PNG: %s\n", render_png_path);
            return 1;
        }
        printf("Rendered %s (1024x600)\n", render_png_path);
        return 0;
    }
    fprintf(stderr, "Host preview build: pass --run-tests or --render-png <file>\n");
    return 1;
#else
    return run_live_menu(&cfg);
#endif
}
