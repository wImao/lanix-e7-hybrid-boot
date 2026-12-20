/*
 * bootmenu.c - Native DRM/KMS (/dev/dri/card0) + /dev/fb0 fallback + touch
 * GRUB-style boot menu & Advanced Power Submenu for Lanix Ilium Pad E7
 * (Rockchip RK3126C, 1024x600 LVDS, gslX680-d708 touch).
 *
 * Pure C99, zero external dependencies, statically compiled for ARMv7.
 *
 * Exit codes:
 *   10 : Main menu timeout (5 s) or display unavailable -> auto-default
 *        (init boots Linux if found, otherwise falls back to stock Android)
 *   11 : User explicitly tapped LINUX
 *   20 : User explicitly tapped ANDROID
 *   30 : Power off (error screen completed or user tapped APAGAR)
 *   41 : Reboot to RECOVERY (TWRP)
 *   42 : Reboot to MODO LOADER (RKDevTool)
 *   43 : Normal reboot (REINICIAR)
 *
 * Helper syscall flags (used by rd/init after clean unmount + sync):
 *   --reboot-recovery : LINUX_REBOOT_CMD_RESTART2 "recovery"
 *   --reboot-loader   : LINUX_REBOOT_CMD_RESTART2 "loader"
 *   --reboot-normal   : LINUX_REBOOT_CMD_RESTART
 *   --poweroff        : LINUX_REBOOT_CMD_POWER_OFF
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
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

#ifndef HOST_PREVIEW
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/reboot.h>
#endif

/* ---------------- Exit codes ---------------- */
#define EXIT_TIMEOUT_AUTO    10
#define EXIT_LINUX_TAP       11
#define EXIT_ANDROID_TAP     20
#define EXIT_POWEROFF        30
#define EXIT_REBOOT_RECOVERY 41
#define EXIT_REBOOT_LOADER   42
#define EXIT_REBOOT_NORMAL   43

/* ---------------- Portable evdev constants (for host unit tests too) ---------------- */
#ifdef HOST_PREVIEW
#define EV_SYN              0x00
#define EV_KEY              0x01
#define EV_ABS              0x03
#define SYN_REPORT          0
#define SYN_MT_REPORT       2
#define BTN_TOUCH           0x14a
#define KEY_VOLUMEDOWN      114
#define KEY_VOLUMEUP        115
#define KEY_POWER           116
#define ABS_X               0x00
#define ABS_Y               0x01
#define ABS_MT_SLOT         0x2f
#define ABS_MT_TOUCH_MAJOR  0x30
#define ABS_MT_POSITION_X   0x35
#define ABS_MT_POSITION_Y   0x36
#define ABS_MT_TRACKING_ID  0x39
#define ABS_MT_PRESSURE     0x3a
#endif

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
    int bpp;
    int line_length;
    int r_off, r_len;
    int g_off, g_len;
    int b_off, b_len;
    uint32_t *rgb_buf;
    uint8_t  *fb_mem;
    size_t    fb_size;
    int       fb_fd;
#ifndef HOST_PREVIEW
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

typedef enum {
    SCREEN_MAIN = 0,
    SCREEN_ERROR_NO_OS = 1,
    SCREEN_POWER_SUBMENU = 2,
} ScreenMode;

typedef enum {
    BTN_NONE = 0,
    BTN_LINUX = 1,
    BTN_ANDROID = 2,
    BTN_ERR_POWEROFF = 3,
    BTN_CORNER_POWER = 4,
    BTN_SUB_RECOVERY = 5,
    BTN_SUB_LOADER = 6,
    BTN_SUB_REBOOT = 7,
    BTN_SUB_POWEROFF = 8,
    BTN_SUB_BACK = 9,
    BTN_BRIGHT_DOWN = 10,
    BTN_BRIGHT_UP = 11,
} ButtonId;

typedef struct {
    bool error_mode;
    bool linux_found;
    char linux_desc[128];
    int  timeout_sec;
} MenuConfig;

typedef struct {
    Rect btn_linux;
    Rect btn_android;
    Rect btn_corner_power;
    Rect btn_err_poweroff;
    Rect btn_sub_recovery;
    Rect btn_sub_loader;
    Rect btn_sub_reboot;
    Rect btn_sub_poweroff;
    Rect btn_sub_back;
    Rect btn_bright_down;
    Rect btn_bright_up;
} MenuLayout;

static bool rect_contains(Rect r, int x, int y) {
    return x >= r.x && x < (r.x + r.w) && y >= r.y && y < (r.y + r.h);
}

static int text_width(const char *s, int scale);

static MenuLayout compute_layout(int w, int h) {
    MenuLayout l;
    int margin_x = (w * 56) / 1024;
    int gap_x    = (w * 48) / 1024;
    int btn_w    = (w - 2 * margin_x - gap_x) / 2;
    int btn_y    = (h * 168) / 600;
    int btn_h    = (h * 252) / 600;

    l.btn_linux   = (Rect){ margin_x, btn_y, btn_w, btn_h };
    l.btn_android = (Rect){ margin_x + btn_w + gap_x, btn_y, btn_w, btn_h };

    /* Top-right corner power icon button (~68x52 px generous hitbox) */
    int cp_w = (w * 68) / 1024;
    int cp_h = (h * 52) / 600;
    l.btn_corner_power = (Rect){ w - cp_w - (w * 16) / 1024, (h * 14) / 600, cp_w, cp_h };

    /* Error screen poweroff button */
    int pw_w = (w * 500) / 1024;
    int pw_h = (h * 108) / 600;
    l.btn_err_poweroff = (Rect){ (w - pw_w) / 2, (h * 412) / 600, pw_w, pw_h };

    /* Power / Advanced Modes submenu (2x2 grid + wide VOLVER button) */
    int sub_y1 = (h * 108) / 600;
    int sub_h  = (h * 146) / 600;
    int sub_gap_y = (h * 24) / 600;
    int sub_y2 = sub_y1 + sub_h + sub_gap_y;
    l.btn_sub_recovery = (Rect){ margin_x, sub_y1, btn_w, sub_h };
    l.btn_sub_loader   = (Rect){ margin_x + btn_w + gap_x, sub_y1, btn_w, sub_h };
    l.btn_sub_reboot   = (Rect){ margin_x, sub_y2, btn_w, sub_h };
    l.btn_sub_poweroff = (Rect){ margin_x + btn_w + gap_x, sub_y2, btn_w, sub_h };

    int bk_w = (w * 500) / 1024;
    int bk_h = (h * 84) / 600;
    l.btn_sub_back = (Rect){ (w - bk_w) / 2, sub_y2 + sub_h + (h * 28) / 600, bk_w, bk_h };

    /* v2.5: brightness control in the header: [-] BRILLO XX% [+] (touch-friendly 56x52) */
    {
        int bb_w = (w * 56) / 1024;
        int bb_h = (h * 52) / 600;
        int bb_y = (h * 14) / 600;
        int lbl_w = (w * 124) / 1024;   /* fixed label area: "BRILLO 100%" at scale 1 */
        int gap = (w * 6) / 1024;
        int total = bb_w * 2 + lbl_w + gap * 2;
        int x0 = (w * 516) / 1024;
        int avail_end = (w * 770) / 1024;
        if (x0 + total > avail_end) x0 = avail_end - total;
        l.btn_bright_down = (Rect){ x0, bb_y, bb_w, bb_h };
        l.btn_bright_up   = (Rect){ x0 + bb_w + gap + lbl_w + gap, bb_y, bb_w, bb_h };
    }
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
static void put_px(Canvas *c, int x, int y, uint32_t rgb) {
    if ((unsigned)x < (unsigned)c->width && (unsigned)y < (unsigned)c->height) {
        c->rgb_buf[y * c->width + x] = rgb;
    }
}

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

/* Draw crisp power symbol (circle with top gap + vertical stem) */
static void draw_power_icon(Canvas *c, int cx, int cy, int r_outer, int thickness, uint32_t rgb) {
    int r_in = r_outer - thickness;
    int r_out2 = r_outer * r_outer;
    int r_in2  = r_in * r_in;
    int gap_half = thickness + 2;
    for (int dy = -r_outer; dy <= r_outer; dy++) {
        for (int dx = -r_outer; dx <= r_outer; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 <= r_out2 && d2 >= r_in2) {
                /* Leave clean gap at top center for the vertical power stem */
                if (dy < 0 && dx >= -gap_half && dx <= gap_half) continue;
                put_px(c, cx + dx, cy + dy, rgb);
            }
        }
    }
    /* Vertical stem extending from slightly above the ring to center */
    int sw = thickness;
    fill_rect(c, cx - sw / 2, cy - r_outer - 2, sw, r_outer + 3, rgb);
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

#define COL_PURP_BG     0x1E1833u
#define COL_PURP_PRESS  0x302652u
#define COL_PURP_BD     0xA371F7u

#define COL_SLATE_BG    0x1B222Cu
#define COL_SLATE_PRESS 0x2B3646u
#define COL_SLATE_BD    0x8B949Eu

#define COL_ERR_BG      0x140D0Eu
#define COL_ERR_HEADER  0x281416u
#define COL_ERR_PANEL   0x1F1315u
#define COL_ERR_RED     0xF85149u
#define COL_ERR_PINK    0xFF7B72u
#define COL_ERR_BTN     0x8E1F24u
#define COL_ERR_BTN_PR  0xB62324u
#define COL_ERR_SUB     0xFFDCD7u

#define COL_TRACK       0x21262Du

#define COL_CHG_ACCENT  0x22D3EEu
#define COL_CHG_GLOW    0x0E4A57u
#define COL_CHG_TEXT    0x67E8F9u
#define COL_BOLT        0xFFD84Du
#define COL_BOLT_EDGE   0x161B22u

/* ---------------- Screen rendering ---------------- */
typedef struct {
    bool valid;
    int  pct;      /* 0..100 */
    bool charging;
} BatteryInfo;

static uint32_t battery_gradient_color(int pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int r, g, b;
    if (pct >= 50) {
        /* 50% (#F59E0B: 245,158,11) -> 100% (#22C55E: 34,197,94) */
        int t = pct - 50;
        r = (245 * (50 - t) + 34  * t + 25) / 50;
        g = (158 * (50 - t) + 197 * t + 25) / 50;
        b = (11  * (50 - t) + 94  * t + 25) / 50;
    } else {
        /* 0% (#EF4444: 239,68,68) -> 50% (#F59E0B: 245,158,11) */
        int t = pct;
        r = (239 * (50 - t) + 245 * t + 25) / 50;
        g = (68  * (50 - t) + 158 * t + 25) / 50;
        b = (68  * (50 - t) + 11  * t + 25) / 50;
    }
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

/* ---------------- v2.5 brightness state (hardware backlight 16..128) ---------------- */
#define BL_HW_MIN      16
#define BL_HW_MAX      128
#define BL_HW_DEFAULT  64
#define BL_HW_STEP     8

static int g_brightness = BL_HW_DEFAULT;   /* current hardware backlight value */

static int brightness_clamp(int v) {
    if (v < BL_HW_MIN) return BL_HW_MIN;
    if (v > BL_HW_MAX) return BL_HW_MAX;
    return v;
}

static int brightness_percent(int hw) {
    hw = brightness_clamp(hw);
    return (hw * 100 + BL_HW_MAX / 2) / BL_HW_MAX;
}

/* Parse boot_brightness.conf contents: "NN" or "brightness=NN". Returns -1 if invalid. */
static int brightness_parse_conf(const char *txt) {
    if (!txt) return -1;
    const char *p = txt;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (!strncasecmp(p, "brightness", 10)) {
        p += 10;
        while (*p == ' ' || *p == '\t') p++;
        if (*p != '=' && *p != ':') return -1;
        p++;
    }
    while (*p == ' ' || *p == '\t') p++;
    if (*p < '0' || *p > '9') return -1;
    int v = 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10 + (*p - '0');
        if (v > 100000) v = 100000;
        p++;
    }
    return brightness_clamp(v);
}

static int brightness_load_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char buf[64] = {0};
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    if (n == 0) return -1;
    buf[n] = '\0';
    return brightness_parse_conf(buf);
}

/* Atomic save: write <path>.tmp -> fflush -> fsync -> fclose -> rename */
static bool brightness_save_file(const char *path, int hw) {
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f) return false;
    fprintf(f, "brightness=%d\n", brightness_clamp(hw));
    bool ok = (fflush(f) == 0);
    if (ok && fsync(fileno(f)) != 0) ok = false;
    if (fclose(f) != 0) ok = false;
    if (!ok) { unlink(tmp); return false; }
    if (rename(tmp, path) != 0) { unlink(tmp); return false; }
    return true;
}

static bool path_is_mounted(const char *mp) {
    FILE *f = fopen("/proc/mounts", "r");
    if (!f) return false;
    char line[1024];
    bool found = false;
    size_t ml = strlen(mp);
    while (fgets(line, sizeof(line), f)) {
        char *sp = strchr(line, ' ');
        if (!sp) continue;
        char *mnt = sp + 1;
        if (strncmp(mnt, mp, ml) == 0 && mnt[ml] == ' ') { found = true; break; }
    }
    fclose(f);
    return found;
}

/* Candidate config locations, in priority order (env overrides for host tests) */
static void brightness_conf_paths(char *primary, size_t psz, char *fallback, size_t fsz) {
    const char *e1 = getenv("LANIX_BRIGHTNESS_PRIMARY");
    const char *e2 = getenv("LANIX_BRIGHTNESS_FALLBACK");
    snprintf(primary, psz, "%s", e1 ? e1 : "/mnt_data/media/0/linux/boot_brightness.conf");
    snprintf(fallback, fsz, "%s", e2 ? e2 : "/mnt_sd/linux/boot_brightness.conf");
}

/* Load saved brightness; returns -1 when no valid saved config exists. */
static int brightness_load_saved(void) {
    char p1[512], p2[512];
    brightness_conf_paths(p1, sizeof(p1), p2, sizeof(p2));
    int v = brightness_load_file(p1);
    if (v < 0) v = brightness_load_file(p2);
    return v;
}

static bool dir_writable_or_creatable(const char *dir) {
    struct stat stt;
    if (stat(dir, &stt) == 0) return S_ISDIR(stt.st_mode) && access(dir, W_OK) == 0;
    return false;
}

static void mkdir_p_simple(const char *dir) {
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", dir);
    for (char *q = tmp + 1; *q; q++) {
        if (*q == '/') { *q = '\0'; mkdir(tmp, 0775); *q = '/'; }
    }
    mkdir(tmp, 0775);
}

/* Save to internal storage if mounted/writable, else microSD fallback. */
static bool brightness_save_persistent(int hw) {
    char p1[512], p2[512];
    brightness_conf_paths(p1, sizeof(p1), p2, sizeof(p2));
    bool env_override = getenv("LANIX_BRIGHTNESS_PRIMARY") != NULL;
    char d1[512];
    snprintf(d1, sizeof(d1), "%s", p1);
    char *sl = strrchr(d1, '/');
    if (sl) *sl = '\0';
    if (env_override || path_is_mounted("/mnt_data")) {
        if (!dir_writable_or_creatable(d1)) mkdir_p_simple(d1);
        if (dir_writable_or_creatable(d1) && brightness_save_file(p1, hw)) return true;
    }
    char d2[512];
    snprintf(d2, sizeof(d2), "%s", p2);
    sl = strrchr(d2, '/');
    if (sl) *sl = '\0';
    if (env_override || path_is_mounted("/mnt_sd")) {
        if (!dir_writable_or_creatable(d2)) mkdir_p_simple(d2);
        if (dir_writable_or_creatable(d2) && brightness_save_file(p2, hw)) return true;
    }
    return false;
}

/* ---------------- v2.5 charging detection helpers ---------------- */
static bool status_indicates_charging(const char *st) {
    if (!st) return false;
    while (*st == ' ' || *st == '\t') st++;
    /* "Not charging" must NOT count */
    if (!strncasecmp(st, "Charging", 8)) return true;
    if (!strncasecmp(st, "Full", 4)) return true;
    return false;
}

static bool online_indicates_plugged(const char *v) {
    if (!v) return false;
    while (*v == ' ' || *v == '\t') v++;
    return *v == '1';
}

static bool supply_name_is_external(const char *name, const char *type) {
    if (type && type[0]) {
        if (!strncasecmp(type, "Battery", 7)) return false;
        if (!strncasecmp(type, "USB", 3) || !strncasecmp(type, "Mains", 5) ||
            !strncasecmp(type, "USB_", 4)) return true;
    }
    if (!name) return false;
    static const char *const nd[4] = { "usb", "ac", "mains", "charger" };
    for (int i = 0; i < 4; i++) {
        size_t nl = strlen(nd[i]);
        for (const char *h = name; *h; h++) {
            if (!strncasecmp(h, nd[i], nl)) return true;
        }
    }
    return false;
}

static void fill_polygon(Canvas *c, const int *xs, const int *ys, int n, uint32_t rgb) {
    if (n < 3) return;
    int ymin = ys[0], ymax = ys[0];
    for (int i = 1; i < n; i++) {
        if (ys[i] < ymin) ymin = ys[i];
        if (ys[i] > ymax) ymax = ys[i];
    }
    for (int y = ymin; y <= ymax; y++) {
        double yc = y + 0.5;
        double xsx[16];
        int cnt = 0;
        for (int i = 0; i < n && cnt < 16; i++) {
            int j = (i + 1) % n;
            double y0 = ys[i], y1 = ys[j];
            if ((yc >= y0 && yc < y1) || (yc >= y1 && yc < y0)) {
                double t = (yc - y0) / (y1 - y0);
                xsx[cnt++] = xs[i] + t * (xs[j] - xs[i]);
            }
        }
        for (int a = 0; a < cnt; a++)
            for (int b = a + 1; b < cnt; b++)
                if (xsx[b] < xsx[a]) { double t = xsx[a]; xsx[a] = xsx[b]; xsx[b] = t; }
        for (int a = 0; a + 1 < cnt; a += 2) {
            int xa = (int)(xsx[a] + 0.5);
            int xb = (int)(xsx[a + 1] - 0.5);
            if (xb >= xa) fill_rect(c, xa, y, xb - xa + 1, 1, rgb);
        }
    }
}

/* Crisp lightning bolt centered at (cx, cy), height h (vector polygon) */
static void draw_bolt(Canvas *c, int cx, int cy, int h, uint32_t fill, uint32_t outline) {
    /* Unit bolt in [-50..50] x [-100..100] (y down) */
    static const int ux[7] = {  12, -38,  -6, -16,  38,   4,  16 };
    static const int uy[7] = { -100,  12,  12, 100, -18, -18, -100 };
    for (int pass = 0; pass < 2; pass++) {
        int xs[7], ys[7];
        int grow = (pass == 0 && outline != fill) ? 2 : 0;
        if (pass == 0 && outline == fill) continue;
        for (int i = 0; i < 7; i++) {
            int px = ux[i] * h / 200;
            int py = uy[i] * h / 200;
            if (grow) {
                px += (ux[i] > 0 ? grow : (ux[i] < 0 ? -grow : 0));
                py += (uy[i] > 0 ? grow : (uy[i] < 0 ? -grow : 0));
            }
            xs[i] = cx + px;
            ys[i] = cy + py;
        }
        fill_polygon(c, xs, ys, 7, pass == 0 ? outline : fill);
    }
}

static void draw_battery_widget(Canvas *c, int right_x, int cy, const BatteryInfo *bat) {
    if (!bat || !bat->valid) return;
    int pct = bat->pct < 0 ? 0 : (bat->pct > 100 ? 100 : bat->pct);
    uint32_t col = battery_gradient_color(pct);
    bool chg = bat->charging;

    char pct_txt[16];
    snprintf(pct_txt, sizeof(pct_txt), "%d%%", pct);

    int bolt_w = chg ? 18 : 0;          /* small bolt glyph right after "XX%" */
    int tw = text_width(pct_txt, 2);
    int tx = right_x - bolt_w - tw;
    int ty = cy - 8;
    draw_text(c, tx, ty, pct_txt, 2, chg ? COL_CHG_TEXT : col);
    if (chg) {
        draw_bolt(c, tx + tw + 9, cy, 22, COL_BOLT, COL_BOLT_EDGE);
    }

    /* Battery icon to the left of percentage text */
    int bw = 46, bh = 24;
    int nub_w = 4, nub_h = 10;
    int bx = tx - 10 - nub_w - bw;
    int by = cy - bh / 2;

    if (chg) {
        /* Charging accent: bright cyan glow + border around the battery outline */
        draw_rect_border(c, bx - 4, by - 4, bw + nub_w + 8, bh + 8, 1, COL_CHG_GLOW);
        draw_rect_border(c, bx - 3, by - 3, bw + nub_w + 6, bh + 6, 2, COL_CHG_ACCENT);
    }

    fill_rect(c, bx, by, bw, bh, COL_BG);
    draw_rect_border(c, bx, by, bw, bh, 2, chg ? COL_CHG_ACCENT : COL_TEXT_SUB);
    fill_rect(c, bx + bw, cy - nub_h / 2, nub_w, nub_h, chg ? COL_CHG_ACCENT : COL_TEXT_SUB);

    int inner_max = bw - 8;
    int fill_w = (inner_max * pct + 50) / 100;
    if (pct > 0 && fill_w < 2) fill_w = 2;
    if (fill_w > inner_max) fill_w = inner_max;
    if (fill_w > 0) {
        fill_rect(c, bx + 4, by + 4, fill_w, bh - 8, col);
    }

    /* Bold white/gold lightning bolt overlaid on the fill while charging */
    if (chg) {
        draw_bolt(c, bx + bw / 2, cy, 20, COL_BOLT, 0x0D1117u);
    }
}

static void draw_brightness_control(Canvas *c, const MenuLayout *l,
                                    ButtonId pressed_btn, ButtonId key_focus) {
    Rect dn = l->btn_bright_down, up = l->btn_bright_up;
    Rect btns[2] = { dn, up };
    ButtonId ids[2] = { BTN_BRIGHT_DOWN, BTN_BRIGHT_UP };
    for (int i = 0; i < 2; i++) {
        Rect b = btns[i];
        bool pressed = (pressed_btn == ids[i]);
        bool focus = (key_focus == ids[i]);
        fill_rect(c, b.x, b.y, b.w, b.h, pressed ? COL_BLUE_PRESS : COL_SLATE_BG);
        draw_rect_border(c, b.x, b.y, b.w, b.h, 2, (pressed || focus) ? COL_BLUE_BD : COL_SLATE_BD);
        int cx = b.x + b.w / 2, cy = b.y + b.h / 2;
        int arm = 18, th = 4;
        fill_rect(c, cx - arm / 2, cy - th / 2, arm, th, COL_TEXT);
        if (i == 1) fill_rect(c, cx - th / 2, cy - arm / 2, th, arm, COL_TEXT);
    }
    char lbl[24];
    snprintf(lbl, sizeof(lbl), "BRILLO %d%%", brightness_percent(g_brightness));
    int lx = dn.x + dn.w, lw = up.x - lx;
    draw_text_centered(c, lx, lw, dn.y + dn.h / 2 - 12, lbl, 1, COL_TEXT);
    /* thin level bar under the label */
    int bar_w = lw - 24, bar_h = 4;
    int bar_x = lx + 12, bar_y = dn.y + dn.h / 2 + 12;
    fill_rect(c, bar_x, bar_y, bar_w, bar_h, COL_TRACK);
    int fw = bar_w * (brightness_clamp(g_brightness) - BL_HW_MIN) / (BL_HW_MAX - BL_HW_MIN);
    if (fw > 0) fill_rect(c, bar_x, bar_y, fw, bar_h, COL_BLUE_BD);
}
static void draw_touch_footer(Canvas *c, const char *touch_status) {
    int fy = c->height - 28;
    fill_rect(c, 0, fy, c->width, 28, COL_HEADER);
    fill_rect(c, 0, fy, c->width, 1, COL_BORDER);
    char buf[120];
    truncate_str(touch_status && touch_status[0] ? touch_status : "Touch: buscando...",
                 buf, sizeof(buf), 110);
    draw_text_centered(c, 0, c->width, fy + 10, buf, 1, COL_TEXT_MUTED);
}

static void render_main_menu(Canvas *c, const MenuConfig *cfg, const MenuLayout *l,
                             int remaining_ms, int total_ms, bool timer_paused,
                             ButtonId pressed_btn, ButtonId key_focus,
                             const BatteryInfo *bat, const char *touch_status) {
    fill_rect(c, 0, 0, c->width, c->height, COL_BG);

    /* Top header bar */
    int hdr_h = 80;
    fill_rect(c, 0, 0, c->width, hdr_h, COL_HEADER);
    fill_rect(c, 0, hdr_h, c->width, 2, COL_BORDER);
    draw_text(c, 28, 28, "LANIX E7 - BOOT v2.5", 3, COL_TEXT);
    draw_brightness_control(c, l, pressed_btn, key_focus);
    draw_battery_widget(c, l->btn_corner_power.x - 20, hdr_h / 2, bat);

    /* Top-right corner power icon button */
    {
        Rect pb = l->btn_corner_power;
        bool active = (pressed_btn == BTN_CORNER_POWER || key_focus == BTN_CORNER_POWER);
        uint32_t bg = (pressed_btn == BTN_CORNER_POWER) ? COL_ERR_BTN_PR : (active ? 0x3D1E22u : 0x241619u);
        uint32_t bd = active ? COL_ERR_PINK : COL_ERR_RED;
        fill_rect(c, pb.x, pb.y, pb.w, pb.h, bg);
        draw_rect_border(c, pb.x, pb.y, pb.w, pb.h, 2, bd);
        draw_power_icon(c, pb.x + pb.w / 2, pb.y + pb.h / 2 + 1, 14, 3, active ? COL_TEXT : COL_ERR_PINK);
    }

    /* Status badge */
    int badge_x = 92;
    int badge_w = c->width - 2 * badge_x;
    int badge_y = 98;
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
        bool active = (pressed_btn == BTN_LINUX || key_focus == BTN_LINUX);
        uint32_t bg = (pressed_btn == BTN_LINUX) ? COL_BLUE_PRESS : COL_BLUE_BG;
        uint32_t bd = active ? COL_TEXT : (cfg->linux_found ? COL_BLUE_BD : 0x6E7681u);
        fill_rect(c, b.x, b.y, b.w, b.h, bg);
        draw_rect_border(c, b.x, b.y, b.w, b.h, active ? 4 : 3, bd);
        fill_rect(c, b.x + 3, b.y + 3, b.w - 6, 8, cfg->linux_found ? COL_BLUE_BD : 0x6E7681u);

        draw_text_centered(c, b.x, b.w, b.y + 30, "SISTEMA LINUX", 2, COL_TEXT_MUTED);
        draw_text_centered(c, b.x, b.w, b.y + 72, "LINUX", 4, COL_TEXT);

        if (cfg->linux_found) {
            char sub[48];
            truncate_str(cfg->linux_desc, sub, sizeof(sub), 24);
            draw_text_centered(c, b.x, b.w, b.y + 132, sub, 2, COL_TEXT_SUB);
            int pw = 216, ph = 34;
            int px = b.x + (b.w - pw) / 2;
            int py = b.y + b.h - 52;
            fill_rect(c, px, py, pw, ph, COL_GREEN_BG);
            draw_rect_border(c, px, py, pw, ph, 2, COL_GREEN_HI);
            draw_text_centered(c, px, pw, py + 9, "POR DEFECTO", 2, COL_GREEN_HI);
        } else {
            draw_text_centered(c, b.x, b.w, b.y + 128, "Interno (/sdcard/linux/)", 2, COL_TEXT_SUB);
            draw_text_centered(c, b.x, b.w, b.y + 156, "o microSD", 2, COL_TEXT_SUB);
            draw_text_centered(c, b.x, b.w, b.y + b.h - 40, "Sin imagen detectada", 2, COL_AMBER_HI);
        }
    }

    /* Right Button: ANDROID */
    {
        Rect b = l->btn_android;
        bool active = (pressed_btn == BTN_ANDROID || key_focus == BTN_ANDROID);
        uint32_t bg = (pressed_btn == BTN_ANDROID) ? COL_ANDR_PRESS : COL_ANDR_BG;
        uint32_t bd = active ? COL_TEXT : (cfg->linux_found ? COL_GREEN_BD : COL_AMBER_BD);
        fill_rect(c, b.x, b.y, b.w, b.h, bg);
        draw_rect_border(c, b.x, b.y, b.w, b.h, active ? 4 : 3, bd);
        fill_rect(c, b.x + 3, b.y + 3, b.w - 6, 8, cfg->linux_found ? COL_GREEN_BD : COL_AMBER_BD);

        draw_text_centered(c, b.x, b.w, b.y + 30, "SISTEMA DE FABRICA", 2, COL_TEXT_MUTED);
        draw_text_centered(c, b.x, b.w, b.y + 72, "ANDROID", 4, COL_TEXT);
        draw_text_centered(c, b.x, b.w, b.y + 132, "Arranque normal", 2, COL_TEXT_SUB);
        draw_text_centered(c, b.x, b.w, b.y + 158, "del sistema", 2, COL_TEXT_SUB);

        if (!cfg->linux_found) {
            int pw = 216, ph = 34;
            int px = b.x + (b.w - pw) / 2;
            int py = b.y + b.h - 52;
            fill_rect(c, px, py, pw, ph, COL_AMBER_BG);
            draw_rect_border(c, px, py, pw, ph, 2, COL_AMBER_HI);
            draw_text_centered(c, px, pw, py + 9, "POR DEFECTO", 2, COL_AMBER_HI);
        }
    }

    /* Countdown + progress bar */
    int sec_ceil = (remaining_ms + 999) / 1000;
    if (sec_ceil < 0) sec_ceil = 0;
    char cd_txt[80];
    if (timer_paused) {
        snprintf(cd_txt, sizeof(cd_txt), "Temporizador en pausa - elige una opcion");
    } else if (cfg->linux_found) {
        snprintf(cd_txt, sizeof(cd_txt), "Arrancando Linux en %d s...", sec_ceil);
    } else {
        snprintf(cd_txt, sizeof(cd_txt), "Sin Linux - Android en %d s...", sec_ceil);
    }
    draw_text_centered(c, 0, c->width, 448, cd_txt, 2, COL_TEXT);

    int bar_x = 112;
    int bar_w = c->width - 2 * bar_x;
    int bar_y = 482;
    int bar_h = 20;
    fill_rect(c, bar_x, bar_y, bar_w, bar_h, COL_TRACK);
    draw_rect_border(c, bar_x, bar_y, bar_w, bar_h, 2, COL_BORDER);
    if (!timer_paused && total_ms > 0 && remaining_ms > 0) {
        int fill_w = (int)(((long long)(bar_w - 4) * remaining_ms) / total_ms);
        if (fill_w > bar_w - 4) fill_w = bar_w - 4;
        if (fill_w > 0) {
            uint32_t bar_col = cfg->linux_found ? COL_BLUE_BD : COL_AMBER_HI;
            fill_rect(c, bar_x + 2, bar_y + 2, fill_w, bar_h - 4, bar_col);
        }
    }

    draw_text_centered(c, 0, c->width, 520, "Toca una opcion o el icono superior de energia", 2, COL_TEXT_MUTED);
    draw_touch_footer(c, touch_status);
}

static void draw_sub_button(Canvas *c, Rect b, const char *title, const char *sub,
                            uint32_t bg, uint32_t bg_pr, uint32_t accent,
                            bool pressed, bool focused) {
    uint32_t fill = pressed ? bg_pr : bg;
    uint32_t bd = (pressed || focused) ? COL_TEXT : accent;
    fill_rect(c, b.x, b.y, b.w, b.h, fill);
    draw_rect_border(c, b.x, b.y, b.w, b.h, (pressed || focused) ? 4 : 3, bd);
    fill_rect(c, b.x + 3, b.y + 3, 10, b.h - 6, accent);
    int tx = b.x + 18;
    int tw = b.w - 24;
    if (b.h >= 120) {
        draw_text_centered(c, tx, tw, b.y + 42, title, 3, COL_TEXT);
        draw_text_centered(c, tx, tw, b.y + 92, sub, 2, COL_TEXT_SUB);
    } else {
        draw_text_centered(c, tx, tw, b.y + 18, title, 3, COL_TEXT);
        draw_text_centered(c, tx, tw, b.y + 52, sub, 2, COL_TEXT_SUB);
    }
}

static void render_power_submenu(Canvas *c, const MenuLayout *l,
                                 ButtonId pressed_btn, ButtonId key_focus,
                                 const BatteryInfo *bat, const char *touch_status) {
    fill_rect(c, 0, 0, c->width, c->height, COL_BG);

    /* Header */
    int hdr_h = 80;
    fill_rect(c, 0, 0, c->width, hdr_h, COL_HEADER);
    fill_rect(c, 0, hdr_h, c->width, 2, COL_BLUE_BD);
    draw_power_icon(c, 48, 40, 15, 3, COL_BLUE_BD);
    draw_text(c, 80, 28, "OPCIONES DE ENERGIA", 3, COL_TEXT);
    draw_battery_widget(c, c->width - 24, hdr_h / 2, bat);

    draw_sub_button(c, l->btn_sub_recovery, "RECOVERY (TWRP)", "Entrar a TWRP Recovery",
                    COL_BLUE_BG, COL_BLUE_PRESS, COL_BLUE_BD,
                    pressed_btn == BTN_SUB_RECOVERY, key_focus == BTN_SUB_RECOVERY);

    draw_sub_button(c, l->btn_sub_loader, "MODO LOADER", "RKDevTool / Flasheo USB",
                    COL_PURP_BG, COL_PURP_PRESS, COL_PURP_BD,
                    pressed_btn == BTN_SUB_LOADER, key_focus == BTN_SUB_LOADER);

    draw_sub_button(c, l->btn_sub_reboot, "REINICIAR", "Reinicio normal",
                    COL_AMBER_BG, 0x45351Bu, COL_AMBER_HI,
                    pressed_btn == BTN_SUB_REBOOT, key_focus == BTN_SUB_REBOOT);

    draw_sub_button(c, l->btn_sub_poweroff, "APAGAR", "Apagar la tablet ahora",
                    COL_ERR_PANEL, COL_ERR_BTN_PR, COL_ERR_RED,
                    pressed_btn == BTN_SUB_POWEROFF, key_focus == BTN_SUB_POWEROFF);

    draw_sub_button(c, l->btn_sub_back, "VOLVER", "Regresar al menu principal",
                    COL_SLATE_BG, COL_SLATE_PRESS, COL_SLATE_BD,
                    pressed_btn == BTN_SUB_BACK, key_focus == BTN_SUB_BACK);

    draw_touch_footer(c, touch_status);
}

static void render_error_screen(Canvas *c, const MenuLayout *l,
                                int remaining_ms, int total_ms,
                                ButtonId pressed_btn, const char *touch_status) {
    fill_rect(c, 0, 0, c->width, c->height, COL_ERR_BG);

    int hdr_h = 74;
    fill_rect(c, 0, 0, c->width, hdr_h, COL_ERR_HEADER);
    fill_rect(c, 0, hdr_h, c->width, 3, COL_ERR_RED);
    draw_text_centered(c, 0, c->width, 25, "LANIX E7 - BOOT v2.5", 3, COL_TEXT);

    int px = 64, py = 92, pw = c->width - 128, ph = 462;
    fill_rect(c, px, py, pw, ph, COL_ERR_PANEL);
    draw_rect_border(c, px, py, pw, ph, 3, COL_ERR_RED);

    int ix = (c->width - 96) / 2, iy = 112, iw = 96, ih = 46;
    fill_rect(c, ix, iy, iw, ih, COL_AMBER_BG);
    draw_rect_border(c, ix, iy, iw, ih, 2, COL_AMBER_HI);
    draw_text_centered(c, ix, iw, iy + 11, "!", 3, COL_AMBER_HI);

    draw_text_centered(c, px, pw, 178, "NO SE ENCONTRO SISTEMA OPERATIVO", 3, COL_ERR_PINK);
    draw_text_centered(c, px, pw, 228, "No se encontro imagen Linux (.img)", 2, COL_TEXT);
    draw_text_centered(c, px, pw, 258, "en /sdcard/linux/ ni en microSD.", 2, COL_TEXT);

    int sec_ceil = (remaining_ms + 999) / 1000;
    if (sec_ceil < 0) sec_ceil = 0;
    char cd_txt[64];
    snprintf(cd_txt, sizeof(cd_txt), "Apagando en %d s...", sec_ceil);
    draw_text_centered(c, px, pw, 308, cd_txt, 3, COL_AMBER_HI);

    int bar_x = 162, bar_w = c->width - 324, bar_y = 352, bar_h = 20;
    fill_rect(c, bar_x, bar_y, bar_w, bar_h, COL_TRACK);
    draw_rect_border(c, bar_x, bar_y, bar_w, bar_h, 2, COL_ERR_RED);
    if (total_ms > 0 && remaining_ms > 0) {
        int fill_w = (int)(((long long)(bar_w - 4) * remaining_ms) / total_ms);
        if (fill_w > bar_w - 4) fill_w = bar_w - 4;
        if (fill_w > 0) {
            fill_rect(c, bar_x + 2, bar_y + 2, fill_w, bar_h - 4, COL_ERR_RED);
        }
    }

    Rect b = l->btn_err_poweroff;
    uint32_t bg = (pressed_btn == BTN_ERR_POWEROFF) ? COL_ERR_BTN_PR : COL_ERR_BTN;
    fill_rect(c, b.x, b.y, b.w, b.h, bg);
    draw_rect_border(c, b.x, b.y, b.w, b.h, 3, COL_ERR_PINK);
    draw_text_centered(c, b.x, b.w, b.y + 26, "APAGAR AHORA", 3, COL_TEXT);
    draw_text_centered(c, b.x, b.w, b.y + 68, "Toca para apagar manualmente", 2, COL_ERR_SUB);

    draw_touch_footer(c, touch_status);
}

/* ---------------- Pure Evdev Touch Decoder (MT Type A + Type B slots 0..15 + ST) ---------------- */
#define MAX_MT_SLOTS 16

typedef struct {
    bool active;
    int  x;
    int  y;
} MtSlot;

typedef struct {
    bool use_mt;
    int  min_x, max_x;
    int  min_y, max_y;
    int  cur_slot;
    bool seen_mt_slot;
    bool seen_mt_syn;
    bool seen_tracking_neg;
    bool mt_frame_has_xy;
    bool mt_frame_zero_size;
    bool has_btn_touch;
    bool btn_touch_down;
    bool down;
    int  raw_x, raw_y;
    MtSlot slots[MAX_MT_SLOTS];
} TouchDecoder;

typedef struct {
    bool down;
    int  x;
    int  y;
} TouchFrame;

static void touch_decoder_init(TouchDecoder *d, bool use_mt, int min_x, int max_x, int min_y, int max_y) {
    memset(d, 0, sizeof(*d));
    d->use_mt = use_mt;
    if (max_x <= min_x) { d->min_x = 0; d->max_x = 1023; }
    else                { d->min_x = min_x; d->max_x = max_x; }
    if (max_y <= min_y) { d->min_y = 0; d->max_y = 599; }
    else                { d->min_y = min_y; d->max_y = max_y; }
}

static bool touch_decoder_feed(TouchDecoder *d, uint16_t type, uint16_t code, int32_t value,
                               int screen_w, int screen_h, TouchFrame *out) {
    int s = (d->cur_slot >= 0 && d->cur_slot < MAX_MT_SLOTS) ? d->cur_slot : 0;

    if (type == EV_ABS) {
        switch (code) {
        case ABS_MT_SLOT:
            d->seen_mt_slot = true;
            d->cur_slot = value;
            break;
        case ABS_MT_TRACKING_ID:
            if (value < 0) {
                d->seen_tracking_neg = true;
                d->slots[s].active = false;
            } else {
                d->slots[s].active = true;
            }
            break;
        case ABS_MT_POSITION_X:
            d->slots[s].x = value;
            d->raw_x = value;
            d->mt_frame_has_xy = true;
            break;
        case ABS_MT_POSITION_Y:
            d->slots[s].y = value;
            d->raw_y = value;
            d->mt_frame_has_xy = true;
            break;
        case ABS_MT_TOUCH_MAJOR:
        case ABS_MT_PRESSURE:
            if (value == 0) {
                d->mt_frame_zero_size = true;
            }
            break;
        case ABS_X:
            if (!d->use_mt) d->raw_x = value;
            break;
        case ABS_Y:
            if (!d->use_mt) d->raw_y = value;
            break;
        default:
            break;
        }
        return false;
    }

    if (type == EV_KEY && code == BTN_TOUCH) {
        d->has_btn_touch = true;
        d->btn_touch_down = (value != 0);
        if (!d->use_mt) {
            d->down = d->btn_touch_down;
        }
        return false;
    }

    if (type == EV_SYN && code == SYN_MT_REPORT) {
        d->seen_mt_syn = true;
        return false;
    }

    if (type == EV_SYN && code == SYN_REPORT) {
        if (d->use_mt) {
            bool is_mt_b = (d->seen_mt_slot || d->seen_tracking_neg) && !d->seen_mt_syn;
            if (is_mt_b) {
                /* Pick first active slot across 0..15 (supports 1-based gslX680 slots 1..5!) */
                bool any_active = false;
                for (int i = 0; i < MAX_MT_SLOTS; i++) {
                    if (d->slots[i].active) {
                        any_active = true;
                        d->raw_x = d->slots[i].x;
                        d->raw_y = d->slots[i].y;
                        break;
                    }
                }
                d->down = any_active;
            } else {
                /* MT Type A: contact present iff X/Y arrived & touch_major/pressure != 0 */
                bool active = d->mt_frame_has_xy && !d->mt_frame_zero_size;
                if (d->has_btn_touch && !d->btn_touch_down) active = false;
                d->down = active;
            }
        }
        d->mt_frame_has_xy = false;
        d->mt_frame_zero_size = false;

        out->down = d->down;
        out->x = map_axis(d->raw_x, d->min_x, d->max_x, screen_w);
        out->y = map_axis(d->raw_y, d->min_y, d->max_y, screen_h);
        return true;
    }

    return false;
}

/* ---------------- Pure UI State Machine (testable on host) ---------------- */
typedef struct {
    ScreenMode screen;
    bool       timer_paused;
    bool       restart_timer_req;
    bool       down;
    bool       was_down;
    int        cur_x, cur_y;
    ButtonId   pressed_btn;
    ButtonId   key_focus;
} MenuUiState;

static void ui_state_init(MenuUiState *st, const MenuConfig *cfg) {
    memset(st, 0, sizeof(*st));
    st->screen = cfg->error_mode ? SCREEN_ERROR_NO_OS : SCREEN_MAIN;
    st->key_focus = BTN_NONE;
}

static ButtonId hit_test(ScreenMode screen, const MenuLayout *l, int x, int y) {
    switch (screen) {
    case SCREEN_ERROR_NO_OS:
        if (rect_contains(l->btn_err_poweroff, x, y)) return BTN_ERR_POWEROFF;
        return BTN_NONE;
    case SCREEN_POWER_SUBMENU:
        if (rect_contains(l->btn_sub_recovery, x, y)) return BTN_SUB_RECOVERY;
        if (rect_contains(l->btn_sub_loader, x, y))   return BTN_SUB_LOADER;
        if (rect_contains(l->btn_sub_reboot, x, y))   return BTN_SUB_REBOOT;
        if (rect_contains(l->btn_sub_poweroff, x, y)) return BTN_SUB_POWEROFF;
        if (rect_contains(l->btn_sub_back, x, y))     return BTN_SUB_BACK;
        return BTN_NONE;
    case SCREEN_MAIN:
    default:
        if (rect_contains(l->btn_corner_power, x, y)) return BTN_CORNER_POWER;
        if (rect_contains(l->btn_bright_down, x, y))  return BTN_BRIGHT_DOWN;
        if (rect_contains(l->btn_bright_up, x, y))    return BTN_BRIGHT_UP;
        if (rect_contains(l->btn_linux, x, y))        return BTN_LINUX;
        if (rect_contains(l->btn_android, x, y))      return BTN_ANDROID;
        return BTN_NONE;
    }
}

/* v2.5: pending brightness change requested by UI (+1 / -1 steps), consumed by live loop */
static int g_bright_delta_req = 0;

static int ui_activate_button(MenuUiState *st, ButtonId btn) {
    switch (btn) {
    case BTN_BRIGHT_DOWN:
        g_bright_delta_req -= 1;
        st->timer_paused = true;
        return 0;
    case BTN_BRIGHT_UP:
        g_bright_delta_req += 1;
        st->timer_paused = true;
        return 0;
    case BTN_LINUX:        return EXIT_LINUX_TAP;
    case BTN_ANDROID:      return EXIT_ANDROID_TAP;
    case BTN_ERR_POWEROFF: return EXIT_POWEROFF;
    case BTN_CORNER_POWER:
        st->screen = SCREEN_POWER_SUBMENU;
        st->timer_paused = true;
        st->pressed_btn = BTN_NONE;
        st->key_focus = BTN_NONE;
        return 0;
    case BTN_SUB_RECOVERY: return EXIT_REBOOT_RECOVERY;
    case BTN_SUB_LOADER:   return EXIT_REBOOT_LOADER;
    case BTN_SUB_REBOOT:   return EXIT_REBOOT_NORMAL;
    case BTN_SUB_POWEROFF: return EXIT_POWEROFF;
    case BTN_SUB_BACK:
        st->screen = SCREEN_MAIN;
        st->timer_paused = false;
        st->restart_timer_req = true;
        st->pressed_btn = BTN_NONE;
        st->key_focus = BTN_NONE;
        return 0;
    case BTN_NONE:
    default:
        return 0;
    }
}

static int ui_step_touch(MenuUiState *st, const MenuLayout *l,
                         bool touch_down, int x, int y, int elapsed_ms) {
    st->was_down = st->down;
    st->down = touch_down;
    if (touch_down) {
        st->cur_x = x;
        st->cur_y = y;
    }

    if (elapsed_ms < 150) {
        st->pressed_btn = BTN_NONE;
        return 0;
    }

    if (st->down && !st->was_down) {
        /* Pause countdown on first touch so the user isn't racing the 5 s timer */
        if (st->screen == SCREEN_MAIN) {
            st->timer_paused = true;
        }
        st->pressed_btn = hit_test(st->screen, l, x, y);
        return 0;
    }

    if (st->down && st->was_down) {
        return 0;
    }

    if (!st->down && st->was_down) {
        ButtonId rel = hit_test(st->screen, l, st->cur_x, st->cur_y);
        ButtonId chosen = (rel != BTN_NONE && (st->pressed_btn == BTN_NONE || rel == st->pressed_btn))
                          ? rel : BTN_NONE;
        st->pressed_btn = BTN_NONE;
        return ui_activate_button(st, chosen);
    }
    return 0;
}

/* Optional hardware key navigation (Vol+/Vol- cycles focus, Power activates) */
static int ui_step_key(MenuUiState *st, uint16_t code, int32_t value) {
    if (value != 1) return 0; /* act on key press */
    if (st->screen == SCREEN_ERROR_NO_OS) {
        if (code == KEY_POWER) return EXIT_POWEROFF;
        return 0;
    }
    if (st->screen == SCREEN_MAIN) {
        static const ButtonId order[] = { BTN_LINUX, BTN_ANDROID, BTN_CORNER_POWER };
        if (code == KEY_VOLUMEUP || code == KEY_VOLUMEDOWN) {
            st->timer_paused = true;
            int idx = 0;
            for (int i = 0; i < 3; i++) {
                if (st->key_focus == order[i]) {
                    idx = (code == KEY_VOLUMEDOWN) ? (i + 1) % 3 : (i + 2) % 3;
                    break;
                }
            }
            st->key_focus = order[idx];
            return 0;
        }
        if (code == KEY_POWER && st->key_focus != BTN_NONE) {
            return ui_activate_button(st, st->key_focus);
        }
        return 0;
    }
    if (st->screen == SCREEN_POWER_SUBMENU) {
        static const ButtonId order[] = {
            BTN_SUB_RECOVERY, BTN_SUB_LOADER, BTN_SUB_REBOOT, BTN_SUB_POWEROFF, BTN_SUB_BACK
        };
        if (code == KEY_VOLUMEUP || code == KEY_VOLUMEDOWN) {
            int idx = 0;
            for (int i = 0; i < 5; i++) {
                if (st->key_focus == order[i]) {
                    idx = (code == KEY_VOLUMEDOWN) ? (i + 1) % 5 : (i + 4) % 5;
                    break;
                }
            }
            st->key_focus = order[idx];
            return 0;
        }
        if (code == KEY_POWER && st->key_focus != BTN_NONE) {
            return ui_activate_button(st, st->key_focus);
        }
    }
    return 0;
}

static int ui_timeout_exit(const MenuConfig *cfg) {
    return cfg->error_mode ? EXIT_POWEROFF : EXIT_TIMEOUT_AUTO;
}

static bool read_small_file(const char *path, char *buf, size_t sz) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    ssize_t n = read(fd, buf, sz - 1);
    close(fd);
    if (n <= 0) return false;
    buf[n] = '\0';
    return true;
}

/*
 * v2.5: read battery percentage + charging state from a power_supply class dir.
 * charging = battery status "Charging"/"Full", OR any USB/AC/Mains supply online=1,
 * OR battery status "Not charging"/"Unknown" while an external supply reports online.
 */
static void read_battery_from(const char *psdir, BatteryInfo *bat) {
    memset(bat, 0, sizeof(*bat));
    DIR *d = opendir(psdir);
    if (!d) return;
    struct dirent *de;
    int best_prio = -1;
    bool ext_online = false;
    bool bat_status_charging = false;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char cpath[512], tpath[512], spath[512], opath[512];
        char tbuf[32] = {0};
        snprintf(tpath, sizeof(tpath), "%s/%s/type", psdir, de->d_name);
        read_small_file(tpath, tbuf, sizeof(tbuf));

        if (supply_name_is_external(de->d_name, tbuf)) {
            snprintf(opath, sizeof(opath), "%s/%s/online", psdir, de->d_name);
            char obuf[16] = {0};
            if (read_small_file(opath, obuf, sizeof(obuf)) && online_indicates_plugged(obuf)) {
                ext_online = true;
            }
            /* some charger supplies expose status=Charging instead of online */
            snprintf(spath, sizeof(spath), "%s/%s/status", psdir, de->d_name);
            char sbuf[32] = {0};
            if (read_small_file(spath, sbuf, sizeof(sbuf)) && status_indicates_charging(sbuf)) {
                ext_online = true;
            }
        }

        snprintf(cpath, sizeof(cpath), "%s/%s/capacity", psdir, de->d_name);
        char cbuf[16] = {0};
        if (!read_small_file(cpath, cbuf, sizeof(cbuf))) continue;
        int cap = atoi(cbuf);
        if (cap < 0 || cap > 100) continue;

        int prio = 10;
        if (tbuf[0] && strncasecmp(tbuf, "Battery", 7) == 0) prio = 100;
        if (prio > best_prio) {
            best_prio = prio;
            bat->valid = true;
            bat->pct = cap;
            bat_status_charging = false;
            snprintf(spath, sizeof(spath), "%s/%s/status", psdir, de->d_name);
            char sbuf[32] = {0};
            if (read_small_file(spath, sbuf, sizeof(sbuf))) {
                bat_status_charging = status_indicates_charging(sbuf);
            }
            /* a battery supply may itself expose online (rare) */
            snprintf(opath, sizeof(opath), "%s/%s/online", psdir, de->d_name);
            char obuf[16] = {0};
            if (!bat_status_charging && prio < 100 &&
                read_small_file(opath, obuf, sizeof(obuf)) && online_indicates_plugged(obuf)) {
                ext_online = true;
            }
        }
    }
    closedir(d);
    if (bat->valid) bat->charging = bat_status_charging || ext_online;
}

__attribute__((unused)) static void read_battery_sysfs(BatteryInfo *bat) {
    read_battery_from("/sys/class/power_supply", bat);
}



#ifndef HOST_PREVIEW
/* ---------------- Syscall reboot/poweroff helpers ---------------- */
static int do_reboot_cmd(const char *arg, unsigned int cmd) {
    sync();
    usleep(100000);
    if (arg) {
        syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2,
                LINUX_REBOOT_CMD_RESTART2, arg);
    } else {
        syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2, cmd, NULL);
    }
    return 1;
}

/* ---------------- Backlight & Forced FB_EVENT_BLANK(UNBLANK) for gslX680 ---------------- */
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
     * gsl_ts_probe() calls disable_irq() and waits for FB_EVENT_BLANK
     * (FB_BLANK_UNBLANK) -> gsl_ts_late_resume() -> enable_irq().
     * If fb0 is already unblanked (0), writing "0" alone can be a no-op!
     * Force a real BLANK (1) -> ~30 ms -> UNBLANK (0) transition via both
     * sysfs and FBIOBLANK before opening /dev/dri/card0.
     */
    /* NEVER write blank=1 (FB_BLANK_NORMAL): on gslX680-d708 it suspends
     * the touch IC permanently until reboot (same quirk as TWRP screen-off).
     * Only unblank (0), matching TWRP v4 and Linux startup. */
    write_sysfs_str("/sys/class/graphics/fb0/blank", "0\n");
    int fbfd = open("/dev/fb0", O_RDWR);
    if (fbfd >= 0) {
        ioctl(fbfd, FBIOBLANK, FB_BLANK_UNBLANK);
        close(fbfd);
    }
    fprintf(stderr, "[bootmenu] fb0 unblank (0 only, no blank=1) done\n");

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
        if (cur <= 0 && g_brightness > 0) {
            int target = g_brightness;
            if (maxb > 0 && target > maxb) target = maxb;
            char vbuf0[16];
            snprintf(vbuf0, sizeof(vbuf0), "%d", target);
            write_sysfs_str(bpath, vbuf0);
        } else if (cur <= 0) {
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
    if (b->map && b->map != MAP_FAILED) munmap(b->map, (size_t)b->size);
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
    creq.width = w; creq.height = h; creq.bpp = 32;
    if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq) < 0) {
        fprintf(stderr, "[bootmenu] drm CREATE_DUMB failed: %s\n", strerror(errno));
        return false;
    }
    b->handle = creq.handle; b->pitch = creq.pitch; b->size = creq.size;

    struct drm_mode_fb_cmd fb;
    memset(&fb, 0, sizeof(fb));
    fb.width = w; fb.height = h; fb.pitch = creq.pitch; fb.bpp = 32; fb.depth = 24; fb.handle = creq.handle;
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
        if (enc.possible_crtcs & (1u << i)) return crtcs[i];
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
    c->fb_fd = -1; c->drm_fd = -1;

    int fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "[bootmenu] drm open /dev/dri/card0 failed: %s\n", strerror(errno));
        return false;
    }

    if (ioctl(fd, DRM_IOCTL_SET_MASTER, 0) < 0) {
        fprintf(stderr, "[bootmenu] drm SET_MASTER note: %s\n", strerror(errno));
    }

    struct drm_mode_card_res res;
    memset(&res, 0, sizeof(res));
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0 ||
        res.count_connectors == 0 || res.count_crtcs == 0) {
        fprintf(stderr, "[bootmenu] drm GETRESOURCES(1) failed\n");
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
        ioctl(fd, DRM_IOCTL_DROP_MASTER, 0); close(fd);
        return false;
    }
    res.connector_id_ptr = (uint64_t)(uintptr_t)conns;
    res.crtc_id_ptr      = (uint64_t)(uintptr_t)crtcs;
    res.encoder_id_ptr   = (uint64_t)(uintptr_t)encs;
    res.fb_id_ptr        = (uint64_t)(uintptr_t)fbs;

    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) {
        free(conns); free(crtcs); free(encs); free(fbs);
        ioctl(fd, DRM_IOCTL_DROP_MASTER, 0); close(fd);
        return false;
    }

    uint32_t best_conn = 0, best_crtc = 0;
    int best_prio = -1;
    struct drm_mode_modeinfo best_mode;
    memset(&best_mode, 0, sizeof(best_mode));

    for (uint32_t i = 0; i < res.count_connectors; i++) {
        struct drm_mode_get_connector conn;
        memset(&conn, 0, sizeof(conn));
        conn.connector_id = conns[i];
        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) < 0) continue;
        if (conn.connection != 1 || conn.count_modes == 0) continue;

        struct drm_mode_modeinfo *modes = calloc(conn.count_modes, sizeof(*modes));
        uint32_t *c_encs  = conn.count_encoders ? calloc(conn.count_encoders, sizeof(uint32_t)) : NULL;
        uint32_t *c_props = conn.count_props ? calloc(conn.count_props, sizeof(uint32_t)) : NULL;
        uint64_t *c_pvals = conn.count_props ? calloc(conn.count_props, sizeof(uint64_t)) : NULL;
        if (!modes) { free(c_encs); free(c_props); free(c_pvals); continue; }
        conn.modes_ptr = (uint64_t)(uintptr_t)modes;
        conn.encoders_ptr = (uint64_t)(uintptr_t)c_encs;
        conn.props_ptr = (uint64_t)(uintptr_t)c_props;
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
                best_prio = prio; best_conn = conn.connector_id; best_crtc = crtc_id;
                best_mode = modes[0];
                for (uint32_t m = 0; m < conn.count_modes; m++) {
                    if (modes[m].type & DRM_MODE_TYPE_PREFERRED) { best_mode = modes[m]; break; }
                }
            }
        }
        free(modes); free(c_encs); free(c_props); free(c_pvals);
    }
    free(conns); free(crtcs); free(encs); free(fbs);

    if (best_conn == 0 || best_crtc == 0 || best_mode.hdisplay == 0 || best_mode.vdisplay == 0) {
        ioctl(fd, DRM_IOCTL_DROP_MASTER, 0); close(fd);
        return false;
    }

    if (!drm_create_buf(fd, best_mode.hdisplay, best_mode.vdisplay, &c->drm_bufs[0]) ||
        !drm_create_buf(fd, best_mode.hdisplay, best_mode.vdisplay, &c->drm_bufs[1])) {
        drm_destroy_buf(fd, &c->drm_bufs[0]); drm_destroy_buf(fd, &c->drm_bufs[1]);
        ioctl(fd, DRM_IOCTL_DROP_MASTER, 0); close(fd);
        return false;
    }

    c->rgb_buf = calloc((size_t)best_mode.hdisplay * (size_t)best_mode.vdisplay, sizeof(uint32_t));
    if (!c->rgb_buf) {
        drm_destroy_buf(fd, &c->drm_bufs[0]); drm_destroy_buf(fd, &c->drm_bufs[1]);
        ioctl(fd, DRM_IOCTL_DROP_MASTER, 0); close(fd);
        return false;
    }

    c->use_drm = true; c->drm_fd = fd;
    c->drm_conn_id = best_conn; c->drm_crtc_id = best_crtc; c->drm_mode = best_mode;
    c->drm_front = 0;
    c->width = (int)best_mode.hdisplay; c->height = (int)best_mode.vdisplay;
    c->bpp = 32; c->line_length = (int)c->drm_bufs[0].pitch;
    c->r_off = 16; c->r_len = 8; c->g_off = 8; c->g_len = 8; c->b_off = 0; c->b_len = 8;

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
        for (int x = 0; x < c->width; x++) dst[x] = 0xFF000000u | (src[x] & 0x00FFFFFFu);
    }

    struct drm_mode_crtc crtc;
    memset(&crtc, 0, sizeof(crtc));
    crtc.set_connectors_ptr = (uint64_t)(uintptr_t)&c->drm_conn_id;
    crtc.count_connectors   = 1;
    crtc.crtc_id            = c->drm_crtc_id;
    crtc.fb_id              = b->fb_id;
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
    if (c->rgb_buf) { free(c->rgb_buf); c->rgb_buf = NULL; }
    c->use_drm = false;
}

/* ---------------- Fallback /dev/fb0 backend ---------------- */
static bool fb_open(Canvas *c) {
    memset(c, 0, sizeof(*c));
    c->drm_fd = -1;
    c->fb_fd  = open("/dev/fb0", O_RDWR);
    if (c->fb_fd < 0) return false;

    struct fb_var_screeninfo vinfo;
    struct fb_fix_screeninfo finfo;
    if (ioctl(c->fb_fd, FBIOGET_VSCREENINFO, &vinfo) < 0 ||
        ioctl(c->fb_fd, FBIOGET_FSCREENINFO, &finfo) < 0 ||
        vinfo.xres == 0 || vinfo.yres == 0 ||
        (vinfo.bits_per_pixel != 16 && vinfo.bits_per_pixel != 32)) {
        close(c->fb_fd); c->fb_fd = -1;
        return false;
    }

    c->width = (int)vinfo.xres; c->height = (int)vinfo.yres;
    c->bpp = (int)vinfo.bits_per_pixel; c->line_length = (int)finfo.line_length;
    c->r_off = (int)vinfo.red.offset; c->r_len = (int)vinfo.red.length;
    c->g_off = (int)vinfo.green.offset; c->g_len = (int)vinfo.green.length;
    c->b_off = (int)vinfo.blue.offset; c->b_len = (int)vinfo.blue.length;
    if (c->r_len == 0 && c->g_len == 0 && c->b_len == 0) {
        if (c->bpp == 16) { c->r_off = 11; c->r_len = 5; c->g_off = 5; c->g_len = 6; c->b_off = 0; c->b_len = 5; }
        else              { c->r_off = 16; c->r_len = 8; c->g_off = 8; c->g_len = 8; c->b_off = 0; c->b_len = 8; }
    }

    size_t min_size = (size_t)c->line_length * (size_t)c->height;
    c->fb_size = finfo.smem_len >= min_size ? finfo.smem_len : min_size;
    c->fb_mem = mmap(NULL, c->fb_size, PROT_READ | PROT_WRITE, MAP_SHARED, c->fb_fd, 0);
    if (c->fb_mem == MAP_FAILED) { c->fb_mem = NULL; close(c->fb_fd); c->fb_fd = -1; return false; }

    c->rgb_buf = calloc((size_t)c->width * (size_t)c->height, sizeof(uint32_t));
    if (!c->rgb_buf) { munmap(c->fb_mem, c->fb_size); c->fb_mem = NULL; close(c->fb_fd); c->fb_fd = -1; return false; }

    if (vinfo.yoffset != 0 || vinfo.xoffset != 0) {
        vinfo.xoffset = 0; vinfo.yoffset = 0;
        ioctl(c->fb_fd, FBIOPAN_DISPLAY, &vinfo);
    }
    fprintf(stderr, "[bootmenu] display=fb0 %dx%d bpp=%d line=%d\n", c->width, c->height, c->bpp, c->line_length);
    return true;
}

static inline uint32_t pack_pixel(const Canvas *c, uint32_t rgb) {
    uint32_t r = (rgb >> 16) & 0xFFu, g = (rgb >> 8) & 0xFFu, b = rgb & 0xFFu;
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
            for (int x = 0; x < c->width; x++) dst[x] = pack_pixel(c, src[x]);
            memcpy(c->fb_mem + (size_t)y * (size_t)c->line_length, row_tmp, (size_t)c->width * 4);
        } else {
            uint16_t *dst = (uint16_t *)row_tmp;
            for (int x = 0; x < c->width; x++) dst[x] = (uint16_t)pack_pixel(c, src[x]);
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
    if (c->use_drm) drm_flush(c);
    else fb_flush(c, row_tmp);
}

static void display_close(Canvas *c) {
    if (c->use_drm) drm_close(c);
    else fb_close(c);
}

/* ---------------- Input discovery (Touch + optional HW keys + late-probe mknod) ---------------- */
#define TEST_BIT(bit, arr) (((arr)[(bit) / 8] >> ((bit) % 8)) & 1)

typedef struct {
    int  fd;
    TouchDecoder dec;
    char dev_path[512];
    char dev_name[128];
} TouchDev;

typedef struct {
    int  fds[4];
    int  count;
} KeyDevs;

static bool strcasestr_ascii(const char *hay, const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0) return true;
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nlen) return true;
    }
    return false;
}

/* Ensure /dev/input/eventN nodes exist for all /sys/class/input/eventN entries (late-probing gslX680) */
static void sync_input_nodes_from_sysfs(void) {
    mkdir("/dev/input", 0755);
    DIR *d = opendir("/sys/class/input");
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strncmp(de->d_name, "event", 5) != 0) continue;
        char dpath[512];
        snprintf(dpath, sizeof(dpath), "/dev/input/%s", de->d_name);
        struct stat st;
        if (stat(dpath, &st) == 0) continue;
        char spath[512];
        snprintf(spath, sizeof(spath), "/sys/class/input/%s/dev", de->d_name);
        FILE *fp = fopen(spath, "r");
        if (!fp) continue;
        unsigned int maj = 0, min = 0;
        if (fscanf(fp, "%u:%u", &maj, &min) == 2) {
            mknod(dpath, S_IFCHR | 0660, makedev(maj, min));
        }
        fclose(fp);
    }
    closedir(d);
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
            best->fd = fd;
            touch_decoder_init(&best->dec, use_mt, mnx, mxx, mny, mxy);
            snprintf(best->dev_path, sizeof(best->dev_path), "%s", path);
            snprintf(best->dev_name, sizeof(best->dev_name), "%s", nm);
            *best_score = sc;
        } else {
            close(fd);
        }
    }
    closedir(d);
}

static bool touch_open(TouchDev *td, bool log_none) {
    memset(td, 0, sizeof(*td));
    td->fd = -1;
    sync_input_nodes_from_sysfs();
    int best_score = -1;
    scan_touch_dir("/dev/input", td, &best_score);
    if (td->fd < 0) scan_touch_dir("/dev", td, &best_score);
    if (td->fd >= 0) {
        fprintf(stderr, "[bootmenu] touch=%s name=\"%s\" mt=%d x=[%d..%d] y=[%d..%d]\n",
                td->dev_path, td->dev_name, td->dec.use_mt ? 1 : 0,
                td->dec.min_x, td->dec.max_x, td->dec.min_y, td->dec.max_y);
        return true;
    }
    if (log_none) fprintf(stderr, "[bootmenu] touch=none (will rescan)\n");
    return false;
}

static void touch_close(TouchDev *td) {
    if (td->fd >= 0) { close(td->fd); td->fd = -1; }
}

static void keys_open(KeyDevs *kd) {
    memset(kd, 0, sizeof(*kd));
    DIR *d = opendir("/dev/input");
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && kd->count < 4) {
        if (strncmp(de->d_name, "event", 5) != 0) continue;
        char path[512];
        snprintf(path, sizeof(path), "/dev/input/%s", de->d_name);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        uint8_t ev_bits[(EV_MAX + 7) / 8] = {0};
        uint8_t key_bits[(KEY_MAX + 7) / 8] = {0};
        if (ioctl(fd, EVIOCGBIT(0, sizeof(ev_bits)), ev_bits) >= 0 &&
            TEST_BIT(EV_KEY, ev_bits) &&
            ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), key_bits) >= 0 &&
            (TEST_BIT(KEY_POWER, key_bits) || TEST_BIT(KEY_VOLUMEUP, key_bits) || TEST_BIT(KEY_VOLUMEDOWN, key_bits))) {
            kd->fds[kd->count++] = fd;
        } else {
            close(fd);
        }
    }
    closedir(d);
}

static void keys_close(KeyDevs *kd) {
    for (int i = 0; i < kd->count; i++) {
        if (kd->fds[i] >= 0) close(kd->fds[i]);
    }
    kd->count = 0;
}

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000LL);
}

static void format_touch_status(char *buf, size_t sz, const TouchDev *td,
                                uint32_t raw_ev_cnt, bool has_pt, bool down, int lx, int ly) {
    if (td->fd < 0) {
        snprintf(buf, sz, "Touch: buscando dispositivo... ev=%u", raw_ev_cnt);
    } else if (has_pt) {
        snprintf(buf, sz, "Touch: %.36s (%d..%dx%d..%d) ev=%u %s (%d,%d)",
                 td->dev_name[0] ? td->dev_name : td->dev_path,
                 td->dec.min_x, td->dec.max_x, td->dec.min_y, td->dec.max_y,
                 raw_ev_cnt, down ? "DOWN" : "UP", lx, ly);
    } else {
        snprintf(buf, sz, "Touch: %.36s (%d..%dx%d..%d) ev=%u",
                 td->dev_name[0] ? td->dev_name : td->dev_path,
                 td->dec.min_x, td->dec.max_x, td->dec.min_y, td->dec.max_y,
                 raw_ev_cnt);
    }
}

/* Write hardware brightness to every backlight device (real range 16..128) */
static void backlight_apply(int hw) {
    hw = brightness_clamp(hw);
    DIR *d = opendir("/sys/class/backlight");
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char bpath[512], mpath[512], vbuf[16];
        snprintf(bpath, sizeof(bpath), "/sys/class/backlight/%s/brightness", de->d_name);
        snprintf(mpath, sizeof(mpath), "/sys/class/backlight/%s/max_brightness", de->d_name);
        int maxb = read_sysfs_int(mpath, 255);
        int target = hw;
        if (maxb > 0 && maxb < BL_HW_MAX) target = hw * maxb / BL_HW_MAX;
        snprintf(vbuf, sizeof(vbuf), "%d", target);
        write_sysfs_str(bpath, vbuf);
    }
    closedir(d);
}

static int run_live_menu(const MenuConfig *cfg) {
    /* v2.5: saved brightness (boot_brightness.conf) wins; otherwise default 64 (=50%) */
    {
        int saved = brightness_load_saved();
        g_brightness = (saved >= 0) ? saved : BL_HW_DEFAULT;
        fprintf(stderr, "[bootmenu] brightness=%d (%s)\n", g_brightness, saved >= 0 ? "saved config" : "default");
    }
    ensure_display_awake();
    backlight_apply(g_brightness);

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
        if (!row_tmp) { display_close(&c); return ui_timeout_exit(cfg); }
    }

    TouchDev td;
    touch_open(&td, true);
    KeyDevs kd;
    keys_open(&kd);

    MenuLayout layout = compute_layout(c.width, c.height);
    MenuUiState ui;
    ui_state_init(&ui, cfg);

    int total_ms = cfg->timeout_sec * 1000;
    long long start_t = now_ms();
    long long last_rescan_t = start_t;
    long long last_bat_t = start_t - 2000;
    int exit_code = 0;

    BatteryInfo bat;
    memset(&bat, 0, sizeof(bat));

    uint32_t raw_ev_cnt = 0;
    bool has_last_pt = false;
    bool last_down = false;
    int  last_x = 0, last_y = 0;
    char touch_status[160];

    while (1) {
        long long now = now_ms();
        if (ui.restart_timer_req) {
            start_t = now;
            ui.restart_timer_req = false;
        }

        /* Late-probing gslX680 rescan every 250 ms if not found yet */
        if (td.fd < 0 && (now - last_rescan_t) >= 250) {
            last_rescan_t = now;
            touch_open(&td, false);
        }

        long long elapsed = now - start_t;
        int rem_ms = ui.timer_paused ? total_ms : (total_ms - (int)elapsed);
        if (!ui.timer_paused && rem_ms <= 0) {
            exit_code = ui_timeout_exit(cfg);
            break;
        }

        if (g_bright_delta_req != 0) {
            int nv = brightness_clamp(g_brightness + g_bright_delta_req * BL_HW_STEP);
            g_bright_delta_req = 0;
            if (nv != g_brightness) {
                g_brightness = nv;
                backlight_apply(g_brightness);
                bool saved_ok = brightness_save_persistent(g_brightness);
                fprintf(stderr, "[bootmenu] brightness -> %d (%d%%), saved=%d\n",
                        g_brightness, brightness_percent(g_brightness), saved_ok ? 1 : 0);
            }
        }

        /* v2.5: poll battery % + charging state every ~1 s so plug/unplug updates live */
        if ((now - last_bat_t) >= 1000) {
            last_bat_t = now;
            read_battery_sysfs(&bat);
        }

        format_touch_status(touch_status, sizeof(touch_status), &td, raw_ev_cnt, has_last_pt, last_down, last_x, last_y);

        if (ui.screen == SCREEN_ERROR_NO_OS) {
            render_error_screen(&c, &layout, rem_ms, total_ms, ui.pressed_btn, touch_status);
        } else if (ui.screen == SCREEN_POWER_SUBMENU) {
            render_power_submenu(&c, &layout, ui.pressed_btn, ui.key_focus, &bat, touch_status);
        } else {
            render_main_menu(&c, cfg, &layout, rem_ms, total_ms, ui.timer_paused,
                             ui.pressed_btn, ui.key_focus, &bat, touch_status);
        }
        display_flush(&c, row_tmp);

        struct pollfd pfds[5];
        int nfds = 0;
        int touch_pfd_idx = -1;
        if (td.fd >= 0) {
            touch_pfd_idx = nfds;
            pfds[nfds].fd = td.fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }
        int key_start_idx = nfds;
        for (int i = 0; i < kd.count && nfds < 5; i++) {
            pfds[nfds].fd = kd.fds[i];
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }

        int wait_ms = (!ui.timer_paused && rem_ms < 100) ? rem_ms : 100;
        int pr = poll(nfds ? pfds : NULL, (nfds_t)nfds, wait_ms);
        if (pr > 0) {
            /* Process EVERY touch SYN_REPORT frame individually (no coalescing!) */
            if (touch_pfd_idx >= 0 && (pfds[touch_pfd_idx].revents & POLLIN)) {
                struct input_event ev;
                while (read(td.fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
                    raw_ev_cnt++;
                    TouchFrame fr;
                    if (touch_decoder_feed(&td.dec, ev.type, ev.code, ev.value, c.width, c.height, &fr)) {
                        has_last_pt = true;
                        last_down = fr.down;
                        last_x = fr.x;
                        last_y = fr.y;
                        int el_now = (int)(now_ms() - start_t);
                        int rc = ui_step_touch(&ui, &layout, fr.down, fr.x, fr.y, el_now);
                        if (rc != 0) { exit_code = rc; break; }
                    }
                }
                if (exit_code != 0) break;
            }
            /* Process optional hardware keys */
            for (int i = key_start_idx; i < nfds && exit_code == 0; i++) {
                if (pfds[i].revents & POLLIN) {
                    struct input_event ev;
                    while (read(pfds[i].fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
                        if (ev.type == EV_KEY) {
                            int rc = ui_step_key(&ui, ev.code, ev.value);
                            if (rc != 0) { exit_code = rc; break; }
                        }
                    }
                }
            }
            if (exit_code != 0) break;
        }
    }

    keys_close(&kd);
    touch_close(&td);
    free(row_tmp);
    display_close(&c);
    fprintf(stderr, "[bootmenu] exit=%d raw_ev=%u bat=%d%%\n", exit_code, raw_ev_cnt, bat.valid ? bat.pct : -1);
    return exit_code;
}
#endif /* !HOST_PREVIEW */

#ifdef HOST_PREVIEW
/* ---------------- Pure-C PNG writer (uncompressed DEFLATE, zero deps) ---------------- */
static uint32_t crc32_calc(const uint8_t *buf, size_t len) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        c ^= buf[i];
        for (int k = 0; k < 8; k++) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
    }
    return c ^ 0xFFFFFFFFu;
}

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)(v);
}

static bool write_chunk(FILE *fp, const char type[4], const uint8_t *data, uint32_t len) {
    uint8_t hdr[8];
    put_be32(hdr, len); memcpy(hdr + 4, type, 4);
    if (fwrite(hdr, 1, 8, fp) != 8) return false;
    if (len > 0 && fwrite(data, 1, len, fp) != len) return false;
    uint8_t *crc_buf = malloc(4 + len);
    if (!crc_buf) return false;
    memcpy(crc_buf, type, 4);
    if (len > 0) memcpy(crc_buf + 4, data, len);
    uint32_t crc = crc32_calc(crc_buf, 4 + len);
    free(crc_buf);
    uint8_t cb[4]; put_be32(cb, crc);
    return fwrite(cb, 1, 4, fp) == 4;
}

static bool save_png(const char *path, const Canvas *c) {
    FILE *fp = fopen(path, "wb");
    if (!fp) return false;
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (fwrite(sig, 1, 8, fp) != 8) { fclose(fp); return false; }

    uint8_t ihdr[13];
    put_be32(ihdr + 0, (uint32_t)c->width); put_be32(ihdr + 4, (uint32_t)c->height);
    ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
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
    size_t pos = 0; zbuf[pos++] = 0x78; zbuf[pos++] = 0x01;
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
        pos += chunk; off += chunk;
    }
    put_be32(zbuf + pos, adler); pos += 4;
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
    /* 1. Coordinate mapping */
    EXPECT(map_axis(0, 0, 1024, 1024) == 0, "map_axis min");
    EXPECT(map_axis(1024, 0, 1024, 1024) == 1023, "map_axis max");
    EXPECT(map_axis(-50, 0, 4095, 1024) == 0, "map_axis clamp low");
    EXPECT(map_axis(5000, 0, 4095, 1024) == 1023, "map_axis clamp high");

    /* 2. MT Type A decoder (Rockchip gslX680 style: NO ABS_MT_TRACKING_ID=-1, NO BTN_TOUCH) */
    {
        TouchDecoder d;
        TouchFrame fr;
        touch_decoder_init(&d, true, 0, 1024, 0, 600);
        /* Frame 1: finger DOWN with TRACKING_ID=0, X, Y, TOUCH_MAJOR=10, SYN_MT_REPORT, SYN_REPORT */
        EXPECT(!touch_decoder_feed(&d, EV_ABS, ABS_MT_TRACKING_ID, 0, 1024, 600, &fr), "mtA tid");
        EXPECT(!touch_decoder_feed(&d, EV_ABS, ABS_MT_POSITION_X, 250, 1024, 600, &fr), "mtA x");
        EXPECT(!touch_decoder_feed(&d, EV_ABS, ABS_MT_POSITION_Y, 300, 1024, 600, &fr), "mtA y");
        EXPECT(!touch_decoder_feed(&d, EV_ABS, ABS_MT_TOUCH_MAJOR, 10, 1024, 600, &fr), "mtA major");
        EXPECT(!touch_decoder_feed(&d, EV_SYN, SYN_MT_REPORT, 0, 1024, 600, &fr), "mtA syn_mt");
        EXPECT(touch_decoder_feed(&d, EV_SYN, SYN_REPORT, 0, 1024, 600, &fr), "mtA syn down");
        EXPECT(fr.down == true, "mtA finger DOWN detected");
        EXPECT(fr.x >= 248 && fr.x <= 250 && fr.y >= 298 && fr.y <= 300, "mtA coords mapped");

        /* Frame 2: finger UP via empty SYN_MT_REPORT + SYN_REPORT (NO TRACKING_ID=-1, NO BTN_TOUCH) */
        EXPECT(!touch_decoder_feed(&d, EV_SYN, SYN_MT_REPORT, 0, 1024, 600, &fr), "mtA empty syn_mt");
        EXPECT(touch_decoder_feed(&d, EV_SYN, SYN_REPORT, 0, 1024, 600, &fr), "mtA syn up");
        EXPECT(fr.down == false, "mtA finger UP detected via empty frame");

        /* Frame 3: finger DOWN then UP via ABS_MT_TOUCH_MAJOR == 0 */
        touch_decoder_feed(&d, EV_ABS, ABS_MT_POSITION_X, 750, 1024, 600, &fr);
        touch_decoder_feed(&d, EV_ABS, ABS_MT_POSITION_Y, 300, 1024, 600, &fr);
        touch_decoder_feed(&d, EV_ABS, ABS_MT_TOUCH_MAJOR, 12, 1024, 600, &fr);
        touch_decoder_feed(&d, EV_SYN, SYN_MT_REPORT, 0, 1024, 600, &fr);
        touch_decoder_feed(&d, EV_SYN, SYN_REPORT, 0, 1024, 600, &fr);
        EXPECT(fr.down == true, "mtA second down");
        touch_decoder_feed(&d, EV_ABS, ABS_MT_POSITION_X, 750, 1024, 600, &fr);
        touch_decoder_feed(&d, EV_ABS, ABS_MT_POSITION_Y, 300, 1024, 600, &fr);
        touch_decoder_feed(&d, EV_ABS, ABS_MT_TOUCH_MAJOR, 0, 1024, 600, &fr);
        touch_decoder_feed(&d, EV_SYN, SYN_MT_REPORT, 0, 1024, 600, &fr);
        touch_decoder_feed(&d, EV_SYN, SYN_REPORT, 0, 1024, 600, &fr);
        EXPECT(fr.down == false, "mtA finger UP via TOUCH_MAJOR=0");
    }

    /* 3. MT Type B decoder (ABS_MT_SLOT + ABS_MT_TRACKING_ID >=0 / -1) */
    {
        TouchDecoder d;
        TouchFrame fr;
        touch_decoder_init(&d, true, 0, 0, 0, 0); /* also tests EVIOCGABS fallback to 0..1023 x 0..599 */
        EXPECT(d.max_x == 1023 && d.max_y == 599, "EVIOCGABS degenerate fallback");
        touch_decoder_feed(&d, EV_ABS, ABS_MT_SLOT, 0, 1024, 600, &fr);
        touch_decoder_feed(&d, EV_ABS, ABS_MT_TRACKING_ID, 42, 1024, 600, &fr);
        touch_decoder_feed(&d, EV_ABS, ABS_MT_POSITION_X, 200, 1024, 600, &fr);
        touch_decoder_feed(&d, EV_ABS, ABS_MT_POSITION_Y, 300, 1024, 600, &fr);
        EXPECT(touch_decoder_feed(&d, EV_SYN, SYN_REPORT, 0, 1024, 600, &fr), "mtB syn down");
        EXPECT(fr.down == true && fr.x == 200 && fr.y == 300, "mtB down ok");
        touch_decoder_feed(&d, EV_ABS, ABS_MT_TRACKING_ID, -1, 1024, 600, &fr);
        EXPECT(touch_decoder_feed(&d, EV_SYN, SYN_REPORT, 0, 1024, 600, &fr), "mtB syn up");
        EXPECT(fr.down == false, "mtB up ok");
    }

    /* 4. Single-touch decoder (ABS_X/Y + BTN_TOUCH) */
    {
        TouchDecoder d;
        TouchFrame fr;
        touch_decoder_init(&d, false, 0, 4095, 0, 4095);
        touch_decoder_feed(&d, EV_ABS, ABS_X, 2048, 1024, 600, &fr);
        touch_decoder_feed(&d, EV_ABS, ABS_Y, 2048, 1024, 600, &fr);
        touch_decoder_feed(&d, EV_KEY, BTN_TOUCH, 1, 1024, 600, &fr);
        EXPECT(touch_decoder_feed(&d, EV_SYN, SYN_REPORT, 0, 1024, 600, &fr), "st syn down");
        EXPECT(fr.down == true && fr.x >= 510 && fr.x <= 513, "st down ok");
        touch_decoder_feed(&d, EV_KEY, BTN_TOUCH, 0, 1024, 600, &fr);
        EXPECT(touch_decoder_feed(&d, EV_SYN, SYN_REPORT, 0, 1024, 600, &fr), "st syn up");
        EXPECT(fr.down == false, "st up ok");
    }

    /* 5. Main menu + corner power icon + Power Submenu navigation & exit codes */
    MenuLayout l = compute_layout(1024, 600);
    MenuConfig cfg_main = { .error_mode = false, .linux_found = true, .timeout_sec = 5 };
    MenuConfig cfg_err  = { .error_mode = true,  .linux_found = false, .timeout_sec = 3 };

    int lx = l.btn_linux.x + l.btn_linux.w / 2, ly = l.btn_linux.y + l.btn_linux.h / 2;
    int ax = l.btn_android.x + l.btn_android.w / 2, ay = l.btn_android.y + l.btn_android.h / 2;
    int cpx = l.btn_corner_power.x + l.btn_corner_power.w / 2, cpy = l.btn_corner_power.y + l.btn_corner_power.h / 2;
    int rx = l.btn_sub_recovery.x + l.btn_sub_recovery.w / 2, ry = l.btn_sub_recovery.y + l.btn_sub_recovery.h / 2;
    int ldx = l.btn_sub_loader.x + l.btn_sub_loader.w / 2, ldy = l.btn_sub_loader.y + l.btn_sub_loader.h / 2;
    int rbx = l.btn_sub_reboot.x + l.btn_sub_reboot.w / 2, rby = l.btn_sub_reboot.y + l.btn_sub_reboot.h / 2;
    int pox = l.btn_sub_poweroff.x + l.btn_sub_poweroff.w / 2, poy = l.btn_sub_poweroff.y + l.btn_sub_poweroff.h / 2;
    int bkx = l.btn_sub_back.x + l.btn_sub_back.w / 2, bky = l.btn_sub_back.y + l.btn_sub_back.h / 2;

    MenuUiState st;
    ui_state_init(&st, &cfg_main);
    EXPECT(ui_step_touch(&st, &l, true, lx, ly, 400) == 0 && st.timer_paused, "linux press pauses timer");
    EXPECT(ui_step_touch(&st, &l, false, lx, ly, 500) == EXIT_LINUX_TAP, "linux tap -> 11");

    ui_state_init(&st, &cfg_main);
    ui_step_touch(&st, &l, true, ax, ay, 400);
    EXPECT(ui_step_touch(&st, &l, false, ax, ay, 500) == EXIT_ANDROID_TAP, "android tap -> 20");

    /* Corner power icon -> submenu -> VOLVER returns to main & restarts timer */
    ui_state_init(&st, &cfg_main);
    ui_step_touch(&st, &l, true, cpx, cpy, 400);
    EXPECT(ui_step_touch(&st, &l, false, cpx, cpy, 500) == 0, "corner power opens submenu");
    EXPECT(st.screen == SCREEN_POWER_SUBMENU && st.timer_paused, "in power submenu, timer paused");

    ui_step_touch(&st, &l, true, bkx, bky, 600);
    EXPECT(ui_step_touch(&st, &l, false, bkx, bky, 700) == 0, "VOLVER returns to main");
    EXPECT(st.screen == SCREEN_MAIN && !st.timer_paused && st.restart_timer_req, "main restored & timer restarted");

    /* Submenu buttons -> 41, 42, 43, 30 */
    ui_state_init(&st, &cfg_main); st.screen = SCREEN_POWER_SUBMENU;
    ui_step_touch(&st, &l, true, rx, ry, 400);
    EXPECT(ui_step_touch(&st, &l, false, rx, ry, 500) == EXIT_REBOOT_RECOVERY, "RECOVERY -> 41");

    ui_state_init(&st, &cfg_main); st.screen = SCREEN_POWER_SUBMENU;
    ui_step_touch(&st, &l, true, ldx, ldy, 400);
    EXPECT(ui_step_touch(&st, &l, false, ldx, ldy, 500) == EXIT_REBOOT_LOADER, "LOADER -> 42");

    ui_state_init(&st, &cfg_main); st.screen = SCREEN_POWER_SUBMENU;
    ui_step_touch(&st, &l, true, rbx, rby, 400);
    EXPECT(ui_step_touch(&st, &l, false, rbx, rby, 500) == EXIT_REBOOT_NORMAL, "REINICIAR -> 43");

    ui_state_init(&st, &cfg_main); st.screen = SCREEN_POWER_SUBMENU;
    ui_step_touch(&st, &l, true, pox, poy, 400);
    EXPECT(ui_step_touch(&st, &l, false, pox, poy, 500) == EXIT_POWEROFF, "APAGAR -> 30");

    /* Error screen timeout & tap */
    EXPECT(ui_timeout_exit(&cfg_main) == EXIT_TIMEOUT_AUTO, "main timeout -> 10");
    EXPECT(ui_timeout_exit(&cfg_err)  == EXIT_POWEROFF, "error timeout -> 30");

    /* 6. Optional hardware key navigation */
    ui_state_init(&st, &cfg_main);
    EXPECT(ui_step_key(&st, KEY_VOLUMEDOWN, 1) == 0 && st.key_focus == BTN_LINUX, "key vol- focuses linux");
    EXPECT(ui_step_key(&st, KEY_VOLUMEDOWN, 1) == 0 && st.key_focus == BTN_ANDROID, "key vol- focuses android");
    EXPECT(ui_step_key(&st, KEY_POWER, 1) == EXIT_ANDROID_TAP, "key power activates android");

    /* 7. MT Type B on 1-based slot (slot 1..5, Rockchip gslX680-d708 style!) */
    {
        TouchDecoder d;
        TouchFrame fr;
        touch_decoder_init(&d, true, 0, 800, 0, 480);
        touch_decoder_feed(&d, EV_ABS, ABS_MT_SLOT, 1, 1024, 600, &fr);
        touch_decoder_feed(&d, EV_ABS, ABS_MT_TRACKING_ID, 1, 1024, 600, &fr);
        touch_decoder_feed(&d, EV_ABS, ABS_MT_POSITION_X, 400, 1024, 600, &fr);
        touch_decoder_feed(&d, EV_ABS, ABS_MT_POSITION_Y, 240, 1024, 600, &fr);
        EXPECT(touch_decoder_feed(&d, EV_SYN, SYN_REPORT, 0, 1024, 600, &fr), "mtB slot1 syn down");
        EXPECT(fr.down == true && fr.x >= 510 && fr.x <= 513 && fr.y >= 298 && fr.y <= 301, "mtB slot1 mapped");
        touch_decoder_feed(&d, EV_ABS, ABS_MT_SLOT, 1, 1024, 600, &fr);
        touch_decoder_feed(&d, EV_ABS, ABS_MT_TRACKING_ID, -1, 1024, 600, &fr);
        EXPECT(touch_decoder_feed(&d, EV_SYN, SYN_REPORT, 0, 1024, 600, &fr), "mtB slot1 syn up");
        EXPECT(fr.down == false, "mtB slot1 up ok");
    }

    /* 8. Battery smooth RGB gradient (100% green -> 75% blend -> 50% orange -> 25% blend -> 0% red) */
    EXPECT(battery_gradient_color(100) == 0x22C55Eu, "battery 100% = #22C55E");
    EXPECT(battery_gradient_color(50)  == 0xF59E0Bu, "battery 50% = #F59E0B");
    EXPECT(battery_gradient_color(0)   == 0xEF4444u, "battery 0% = #EF4444");
    {
        uint32_t c75 = battery_gradient_color(75);
        int r75 = (c75 >> 16) & 0xFF, g75 = (c75 >> 8) & 0xFF, b75 = c75 & 0xFF;
        EXPECT(r75 >= 138 && r75 <= 141 && g75 >= 176 && g75 <= 179 && b75 >= 51 && b75 <= 54, "battery 75% green-orange blend");
        uint32_t c25 = battery_gradient_color(25);
        int r25 = (c25 >> 16) & 0xFF, g25 = (c25 >> 8) & 0xFF, b25 = c25 & 0xFF;
        EXPECT(r25 >= 241 && r25 <= 243 && g25 >= 112 && g25 <= 114 && b25 >= 39 && b25 <= 41, "battery 25% orange-red blend");
    }

    /* 9. v2.5 charging detection helpers */
    EXPECT(status_indicates_charging("Charging\n"), "status Charging => charging");
    EXPECT(status_indicates_charging("Full\n"), "status Full => charging");
    EXPECT(!status_indicates_charging("Discharging\n"), "status Discharging => not charging");
    EXPECT(!status_indicates_charging("Not charging\n"), "status Not charging => not charging");
    EXPECT(!status_indicates_charging("Unknown\n"), "status Unknown => not charging");
    EXPECT(online_indicates_plugged("1\n"), "online 1 => plugged");
    EXPECT(!online_indicates_plugged("0\n"), "online 0 => not plugged");
    EXPECT(supply_name_is_external("usb", ""), "supply usb external");
    EXPECT(supply_name_is_external("ac", "Mains"), "supply ac external");
    EXPECT(!supply_name_is_external("battery", "Battery"), "supply battery not external");
    {
        /* Fake sysfs trees */
        const char *root = "/tmp/hb25_pstest";
        char cmd[400];
        snprintf(cmd, sizeof(cmd), "rm -rf %s && mkdir -p %s", root, root);
        EXPECT(system(cmd) == 0, "create fake power_supply root");
        struct { const char *dir, *name, *val; } files[] = {
            { "a/battery", "capacity", "75\n" }, { "a/battery", "type", "Battery\n" }, { "a/battery", "status", "Discharging\n" },
            { "a/usb", "type", "USB\n" }, { "a/usb", "online", "1\n" },
            { "b/battery", "capacity", "40\n" }, { "b/battery", "type", "Battery\n" }, { "b/battery", "status", "Charging\n" },
            { "c/battery", "capacity", "60\n" }, { "c/battery", "type", "Battery\n" }, { "c/battery", "status", "Discharging\n" },
            { "c/ac", "type", "Mains\n" }, { "c/ac", "online", "0\n" },
            { "d/rk-bat", "capacity", "100\n" }, { "d/rk-bat", "type", "Battery\n" }, { "d/rk-bat", "status", "Full\n" },
        };
        for (size_t i = 0; i < sizeof(files)/sizeof(files[0]); i++) {
            char dp[300], fp[400];
            snprintf(dp, sizeof(dp), "%s/%s", root, files[i].dir);
            snprintf(cmd, sizeof(cmd), "mkdir -p %.280s", dp);
            EXPECT(system(cmd) == 0, "mkdir fake supply");
            snprintf(fp, sizeof(fp), "%s/%s", dp, files[i].name);
            FILE *f = fopen(fp, "w");
            EXPECT(f != NULL, "write fake supply attr");
            if (f) { fputs(files[i].val, f); fclose(f); }
        }
        BatteryInfo bi;
        char dd[300];
        snprintf(dd, sizeof(dd), "%s/a", root); read_battery_from(dd, &bi);
        EXPECT(bi.valid && bi.pct == 75 && bi.charging, "usb online=1 => charging even if battery Discharging");
        snprintf(dd, sizeof(dd), "%s/b", root); read_battery_from(dd, &bi);
        EXPECT(bi.valid && bi.pct == 40 && bi.charging, "battery status Charging => charging");
        snprintf(dd, sizeof(dd), "%s/c", root); read_battery_from(dd, &bi);
        EXPECT(bi.valid && bi.pct == 60 && !bi.charging, "ac online=0 + Discharging => not charging");
        snprintf(dd, sizeof(dd), "%s/d", root); read_battery_from(dd, &bi);
        EXPECT(bi.valid && bi.pct == 100 && bi.charging, "battery status Full => charging indicator");
    }

    /* 10. v2.5 charging UI rendering: bolt + cyan accent appear only while charging */
    {
        Canvas c1, c2;
        memset(&c1, 0, sizeof(c1)); memset(&c2, 0, sizeof(c2));
        c1.width = c2.width = 1024; c1.height = c2.height = 600;
        c1.rgb_buf = calloc(1024 * 600, sizeof(uint32_t));
        c2.rgb_buf = calloc(1024 * 600, sizeof(uint32_t));
        MenuConfig cfg2; memset(&cfg2, 0, sizeof(cfg2)); cfg2.linux_found = true;
        snprintf(cfg2.linux_desc, sizeof(cfg2.linux_desc), "Interno: debian.img");
        MenuLayout l2 = compute_layout(1024, 600);
        BatteryInfo bd = { .valid = true, .pct = 75, .charging = false };
        BatteryInfo bc = { .valid = true, .pct = 75, .charging = true };
        g_brightness = 64;
        render_main_menu(&c1, &cfg2, &l2, 4200, 5000, false, BTN_NONE, BTN_NONE, &bd, "Touch: test");
        render_main_menu(&c2, &cfg2, &l2, 4200, 5000, false, BTN_NONE, BTN_NONE, &bc, "Touch: test");
        int bolt1 = 0, bolt2 = 0, cyan2 = 0, cyan1 = 0, grad2 = 0;
        uint32_t g75 = battery_gradient_color(75);
        for (int y = 0; y < 80; y++) for (int x = 700; x < 940; x++) {
            uint32_t p1 = c1.rgb_buf[y * 1024 + x], p2 = c2.rgb_buf[y * 1024 + x];
            if (p1 == COL_BOLT) bolt1++;
            if (p2 == COL_BOLT) bolt2++;
            if (p1 == COL_CHG_ACCENT) cyan1++;
            if (p2 == COL_CHG_ACCENT) cyan2++;
            if (p2 == g75) grad2++;
        }
        EXPECT(bolt1 == 0, "no lightning bolt when discharging");
        EXPECT(bolt2 > 40, "gold lightning bolt drawn when charging");
        EXPECT(cyan1 == 0 && cyan2 > 40, "cyan charging accent border only when charging");
        EXPECT(grad2 > 20, "RGB gradient fill kept while charging");
        /* header title v2.5 non-empty & brightness control visible */
        int lbl = 0;
        for (int y = 0; y < 80; y++) for (int x = l2.btn_bright_down.x; x < l2.btn_bright_up.x + l2.btn_bright_up.w; x++)
            if (c2.rgb_buf[y * 1024 + x] == COL_TEXT) lbl++;
        EXPECT(lbl > 20, "brightness label rendered in header");
        EXPECT(l2.btn_bright_down.x + l2.btn_bright_down.w < l2.btn_bright_up.x, "brightness - left of +");
        EXPECT(l2.btn_bright_up.x + l2.btn_bright_up.w < 796, "brightness control left of battery widget");
        EXPECT(l2.btn_bright_down.x > 500, "brightness control right of title");
        free(c1.rgb_buf); free(c2.rgb_buf);
    }

    /* 11. v2.5 brightness: clamp, percent, parse, atomic save/load, fallback, UI buttons pause timer */
    EXPECT(brightness_clamp(0) == 16 && brightness_clamp(5) == 16, "brightness clamp low -> 16");
    EXPECT(brightness_clamp(255) == 128 && brightness_clamp(129) == 128, "brightness clamp high -> 128");
    EXPECT(brightness_clamp(64) == 64, "brightness clamp keeps 64");
    EXPECT(brightness_percent(64) == 50 && brightness_percent(128) == 100, "brightness percent 64=50%, 128=100%");
    EXPECT(brightness_parse_conf("brightness=80\n") == 80, "parse brightness=80");
    EXPECT(brightness_parse_conf("96\n") == 96, "parse plain 96");
    EXPECT(brightness_parse_conf("brightness=999") == 128, "parse clamps high");
    EXPECT(brightness_parse_conf("brightness=1") == 16, "parse clamps low");
    EXPECT(brightness_parse_conf("garbage") == -1 && brightness_parse_conf("") == -1, "parse invalid -> -1");
    {
        EXPECT(system("rm -rf /tmp/hb25_br && mkdir -p /tmp/hb25_br/data/linux /tmp/hb25_br/sd/linux") == 0, "mk test dirs");
        setenv("LANIX_BRIGHTNESS_PRIMARY", "/tmp/hb25_br/data/linux/boot_brightness.conf", 1);
        setenv("LANIX_BRIGHTNESS_FALLBACK", "/tmp/hb25_br/sd/linux/boot_brightness.conf", 1);
        EXPECT(brightness_load_saved() == -1, "no saved config -> -1 (default used)");
        EXPECT(brightness_save_persistent(72), "save brightness 72 to primary");
        EXPECT(brightness_load_file("/tmp/hb25_br/data/linux/boot_brightness.conf") == 72, "primary file reads back 72");
        EXPECT(access("/tmp/hb25_br/data/linux/boot_brightness.conf.tmp", F_OK) != 0, "no leftover .tmp after atomic rename");
        EXPECT(brightness_load_saved() == 72, "load saved 72");
        EXPECT(brightness_save_persistent(300) && brightness_load_saved() == 128, "save clamps to 128");
        EXPECT(system("rm -f /tmp/hb25_br/data/linux/boot_brightness.conf && chmod 555 /tmp/hb25_br/data/linux") == 0, "make primary read-only");
        if (access("/tmp/hb25_br/data/linux", W_OK) != 0) {
            EXPECT(brightness_save_persistent(40), "primary unwritable -> fallback to microSD path");
            EXPECT(brightness_load_file("/tmp/hb25_br/sd/linux/boot_brightness.conf") == 40, "fallback file has 40");
            EXPECT(brightness_load_saved() == 40, "load falls back to microSD config");
        } else {
            printf("SKIP: fallback test (running as root, read-only dir still writable)\n");
        }
        EXPECT(system("chmod 755 /tmp/hb25_br/data/linux") == 0, "restore perms");
        unsetenv("LANIX_BRIGHTNESS_PRIMARY");
        unsetenv("LANIX_BRIGHTNESS_FALLBACK");

        MenuLayout lb = compute_layout(1024, 600);
        MenuConfig cb; memset(&cb, 0, sizeof(cb));
        MenuUiState sb; ui_state_init(&sb, &cb);
        int mx = lb.btn_bright_up.x + lb.btn_bright_up.w / 2, my = lb.btn_bright_up.y + lb.btn_bright_up.h / 2;
        g_bright_delta_req = 0;
        ui_step_touch(&sb, &lb, true, mx, my, 400);
        EXPECT(sb.timer_paused, "brightness + press pauses countdown");
        EXPECT(ui_step_touch(&sb, &lb, false, mx, my, 500) == 0 && g_bright_delta_req == 1, "brightness + release requests +1 step");
        int dx = lb.btn_bright_down.x + lb.btn_bright_down.w / 2;
        g_bright_delta_req = 0;
        ui_step_touch(&sb, &lb, true, dx, my, 600);
        EXPECT(ui_step_touch(&sb, &lb, false, dx, my, 700) == 0 && g_bright_delta_req == -1, "brightness - release requests -1 step");
        sb.screen = SCREEN_POWER_SUBMENU;
        g_bright_delta_req = 0;
        ui_step_touch(&sb, &lb, true, mx, my, 800);
        EXPECT(ui_step_touch(&sb, &lb, false, mx, my, 900) == 0 && g_bright_delta_req == 0, "brightness control not active in power submenu");
    }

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
#ifndef HOST_PREVIEW
    /* Syscall reboot/poweroff helpers for rd/init */
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--reboot-recovery") == 0) return do_reboot_cmd("recovery", 0);
        if (strcmp(argv[i], "--reboot-loader") == 0)   return do_reboot_cmd("loader", 0);
        if (strcmp(argv[i], "--reboot-normal") == 0)   return do_reboot_cmd(NULL, LINUX_REBOOT_CMD_RESTART);
        if (strcmp(argv[i], "--poweroff") == 0)        return do_reboot_cmd(NULL, LINUX_REBOOT_CMD_POWER_OFF);
    }
#endif

    MenuConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.timeout_sec = -1;

#ifdef HOST_PREVIEW
    const char *render_png_path = NULL;
    bool render_power_sub = false;
    int preview_bat_pct = 75;
    bool do_tests = false;
    bool preview_charging = false;
    int preview_bright = -1;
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
        else if (strcmp(argv[i], "--power-submenu") == 0) {
            render_power_sub = true;
        } else if (strcmp(argv[i], "--battery") == 0 && i + 1 < argc) {
            preview_bat_pct = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--render-png") == 0 && i + 1 < argc) {
            render_png_path = argv[++i];
        } else if (strcmp(argv[i], "--run-tests") == 0) {
            do_tests = true;
        } else if (strcmp(argv[i], "--charging") == 0) {
            preview_charging = true;
        } else if (strcmp(argv[i], "--brightness") == 0 && i + 1 < argc) {
            preview_bright = atoi(argv[++i]);
        }
#endif
    }

    if (cfg.timeout_sec <= 0) {
        cfg.timeout_sec = cfg.error_mode ? 3 : 5;
    }

#ifdef HOST_PREVIEW
    if (do_tests) return run_unit_tests();
    if (render_png_path) {
        Canvas c;
        memset(&c, 0, sizeof(c));
        c.width = 1024; c.height = 600;
        c.rgb_buf = calloc((size_t)c.width * (size_t)c.height, sizeof(uint32_t));
        if (!c.rgb_buf) return 1;
        MenuLayout l = compute_layout(c.width, c.height);
        const char *sample_touch = "Touch: gslX680-d708 (0..800x0..480) ev=0";
        const char *env_chg = getenv("BOOTMENU_PREVIEW_CHARGING");
        if (env_chg && env_chg[0] && strcmp(env_chg, "0") != 0) preview_charging = true;
        if (preview_bright >= 0) g_brightness = brightness_clamp(preview_bright);
        BatteryInfo sample_bat = { .valid = true, .pct = preview_bat_pct, .charging = preview_charging };
        if (render_power_sub) {
            render_power_submenu(&c, &l, BTN_NONE, BTN_NONE, &sample_bat, sample_touch);
        } else if (cfg.error_mode) {
            render_error_screen(&c, &l, 2400, cfg.timeout_sec * 1000, BTN_NONE, sample_touch);
        } else {
            render_main_menu(&c, &cfg, &l, 4200, cfg.timeout_sec * 1000, false, BTN_NONE, BTN_NONE, &sample_bat, sample_touch);
        }
        bool ok = save_png(render_png_path, &c);
        free(c.rgb_buf);
        if (!ok) { fprintf(stderr, "Failed to save PNG: %s\n", render_png_path); return 1; }
        printf("Rendered %s (1024x600)\n", render_png_path);
        return 0;
    }
    fprintf(stderr, "Host preview build: pass --run-tests or --render-png <file>\n");
    return 1;
#else
    return run_live_menu(&cfg);
#endif
}
