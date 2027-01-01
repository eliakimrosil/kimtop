#include "kimtop.h"
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---- Curated KimSystem Color Themes ---- */
const theme_t KIMTOP_THEMES[] = {
    {
        .id = "cyber", .name = "KimSystem Cyber",
        .bg = {10, 14, 24}, .bg_panel = {14, 22, 38}, .bg_sel = {22, 56, 94},
        .border = {36, 78, 122}, .border_focus = {0, 235, 245},
        .fg = {226, 238, 250}, .fg_dim = {120, 148, 178},
        .accent = {0, 235, 245}, .accent2 = {23, 147, 209},
        .ok = {61, 220, 132}, .warn = {255, 202, 40}, .crit = {255, 82, 102},
        .grad_lo = {23, 147, 209}, .grad_mid = {0, 235, 245}, .grad_hi = {118, 255, 3},
        .mono = false
    },
    {
        .id = "catppuccin", .name = "Catppuccin Mocha",
        .bg = {24, 24, 37}, .bg_panel = {30, 30, 46}, .bg_sel = {69, 71, 90},
        .border = {88, 91, 112}, .border_focus = {137, 180, 250},
        .fg = {205, 214, 244}, .fg_dim = {147, 153, 178},
        .accent = {137, 180, 250}, .accent2 = {203, 166, 247},
        .ok = {166, 227, 161}, .warn = {249, 226, 175}, .crit = {243, 139, 168},
        .grad_lo = {137, 220, 235}, .grad_mid = {166, 227, 161}, .grad_hi = {243, 139, 168},
        .mono = false
    },
    {
        .id = "dracula", .name = "Dracula",
        .bg = {30, 31, 41}, .bg_panel = {40, 42, 54}, .bg_sel = {68, 71, 90},
        .border = {98, 114, 164}, .border_focus = {189, 147, 249},
        .fg = {248, 248, 242}, .fg_dim = {148, 160, 200},
        .accent = {189, 147, 249}, .accent2 = {139, 233, 253},
        .ok = {80, 250, 123}, .warn = {241, 250, 140}, .crit = {255, 85, 85},
        .grad_lo = {139, 233, 253}, .grad_mid = {189, 147, 249}, .grad_hi = {255, 121, 198},
        .mono = false
    },
    {
        .id = "nord", .name = "Nord Frost",
        .bg = {36, 41, 51}, .bg_panel = {46, 52, 64}, .bg_sel = {67, 76, 94},
        .border = {76, 86, 106}, .border_focus = {136, 192, 208},
        .fg = {236, 239, 244}, .fg_dim = {152, 164, 184},
        .accent = {136, 192, 208}, .accent2 = {129, 161, 193},
        .ok = {163, 190, 140}, .warn = {235, 203, 139}, .crit = {191, 97, 106},
        .grad_lo = {129, 161, 193}, .grad_mid = {136, 192, 208}, .grad_hi = {163, 190, 140},
        .mono = false
    },
    {
        .id = "mono", .name = "High-Contrast Mono",
        .bg = {0, 0, 0}, .bg_panel = {0, 0, 0}, .bg_sel = {55, 55, 55},
        .border = {120, 120, 120}, .border_focus = {255, 255, 255},
        .fg = {240, 240, 240}, .fg_dim = {145, 145, 145},
        .accent = {255, 255, 255}, .accent2 = {200, 200, 200},
        .ok = {235, 235, 235}, .warn = {215, 215, 215}, .crit = {255, 255, 255},
        .grad_lo = {140, 140, 140}, .grad_mid = {200, 200, 200}, .grad_hi = {255, 255, 255},
        .mono = true
    }
};

const int KIMTOP_THEME_COUNT = (int)(sizeof(KIMTOP_THEMES) / sizeof(KIMTOP_THEMES[0]));

/* ---- Dynamic Output Framebuffer ---- */
typedef struct {
    char  *data;
    size_t len;
    size_t cap;
} sbuf_t;

static void sb_init(sbuf_t *b, size_t cap) {
    b->data = malloc(cap);
    b->len = 0;
    b->cap = b->data ? cap : 0;
}

static void sb_free(sbuf_t *b) {
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}

static void sb_reserve(sbuf_t *b, size_t extra) {
    if (b->len + extra + 1 <= b->cap) return;
    size_t nc = b->cap ? b->cap * 2 : 32768;
    while (nc < b->len + extra + 1) nc *= 2;
    char *nd = realloc(b->data, nc);
    if (!nd) return;
    b->data = nd;
    b->cap = nc;
}

static void sb_puts(sbuf_t *b, const char *s) {
    size_t n = strlen(s);
    sb_reserve(b, n);
    if (b->len + n < b->cap) {
        memcpy(b->data + b->len, s, n);
        b->len += n;
        b->data[b->len] = '\0';
    }
}

static void sb_putn(sbuf_t *b, const char *s, size_t n) {
    sb_reserve(b, n);
    if (b->len + n < b->cap) {
        memcpy(b->data + b->len, s, n);
        b->len += n;
        b->data[b->len] = '\0';
    }
}

static void sb_printf(sbuf_t *b, const char *fmt, ...) {
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n > 0) {
        if ((size_t)n >= sizeof(tmp)) n = (int)sizeof(tmp) - 1;
        sb_putn(b, tmp, (size_t)n);
    }
}

static void sb_goto(sbuf_t *b, int row, int col) {
    sb_printf(b, "\x1b[%d;%dH", row, col);
}

static void sb_fg(sbuf_t *b, rgb_t c) {
    sb_printf(b, "\x1b[38;2;%u;%u;%um", c.r, c.g, c.b);
}

static void sb_bg(sbuf_t *b, rgb_t c) {
    sb_printf(b, "\x1b[48;2;%u;%u;%um", c.r, c.g, c.b);
}

static void sb_reset(sbuf_t *b) {
    sb_puts(b, "\x1b[0m");
}

static rgb_t rgb_lerp(rgb_t a, rgb_t b, float t) {
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    rgb_t r;
    r.r = (uint8_t)(a.r + (b.r - a.r) * t);
    r.g = (uint8_t)(a.g + (b.g - a.g) * t);
    r.b = (uint8_t)(a.b + (b.b - a.b) * t);
    return r;
}

static rgb_t theme_heat(const theme_t *th, float pct) {
    float t = pct / 100.0f;
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    if (t < 0.5f) return rgb_lerp(th->grad_lo, th->grad_mid, t * 2.0f);
    return rgb_lerp(th->grad_mid, th->grad_hi, (t - 0.5f) * 2.0f);
}

static rgb_t theme_temp_color(const theme_t *th, float temp_c) {
    if (temp_c >= 70.0f) return th->crit;
    if (temp_c >= 52.0f) return th->warn;
    return th->ok;
}

static rgb_t theme_load_color(const theme_t *th, float pct) {
    if (pct >= 85.0f) return th->crit;
    if (pct >= 60.0f) return th->warn;
    return th->ok;
}

/* ---- UTF-8 Display Width Helpers ---- */
static uint32_t utf8_decode(const unsigned char *s, int *bytes) {
    if (s[0] < 0x80) { *bytes = 1; return s[0]; }
    if ((s[0] & 0xE0) == 0xC0 && s[1]) {
        *bytes = 2;
        return ((uint32_t)(s[0] & 0x1F) << 6) | (s[1] & 0x3F);
    }
    if ((s[0] & 0xF0) == 0xE0 && s[1] && s[2]) {
        *bytes = 3;
        return ((uint32_t)(s[0] & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
    }
    if ((s[0] & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
        *bytes = 4;
        return ((uint32_t)(s[0] & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) |
               ((uint32_t)(s[2] & 0x3F) << 6) | (s[3] & 0x3F);
    }
    *bytes = 1;
    return '?';
}

static int cp_width(uint32_t cp) {
    if (cp == 0 || cp < 0x20 || cp == 0x7F) return 0;
    /* Combining diacritics & variation selectors */
    if ((cp >= 0x0300 && cp <= 0x036F) ||
        (cp >= 0xFE00 && cp <= 0xFE0F) ||
        cp == 0x200D || cp == 0x200C || cp == 0x200B) {
        return 0;
    }
    /* Emojis & CJK double-width ranges */
    if ((cp >= 0x1100 && cp <= 0x115F) ||
        (cp >= 0x231A && cp <= 0x231B) ||
        (cp >= 0x23E9 && cp <= 0x23F3) ||
        (cp >= 0x2600 && cp <= 0x27BF) ||
        (cp >= 0x2E80 && cp <= 0xA4CF) ||
        (cp >= 0xAC00 && cp <= 0xD7A3) ||
        (cp >= 0xF900 && cp <= 0xFAFF) ||
        (cp >= 0xFE10 && cp <= 0xFE6F) ||
        (cp >= 0xFF00 && cp <= 0xFF60) ||
        (cp >= 0x1F000 && cp <= 0x1FAFF)) {
        return 2;
    }
    return 1;
}

static int utf8_str_width(const char *s) {
    int total_w = 0;
    const unsigned char *q = (const unsigned char *)s;
    while (*q) {
        int nb = 1;
        uint32_t cp = utf8_decode(q, &nb);
        if (cp == '\n' || cp == '\r' || cp == '\t') total_w += 1;
        else total_w += cp_width(cp);
        q += nb;
    }
    return total_w;
}

/* Append UTF-8 string truncated to max_cols display columns, padded with spaces if pad=true */
static void sb_put_fit(sbuf_t *b, const char *s, int max_cols, bool pad) {
    if (max_cols <= 0) return;
    int used = 0;
    const unsigned char *p = (const unsigned char *)s;
    int total_w = utf8_str_width(s);

    int limit = (total_w > max_cols && max_cols >= 2) ? (max_cols - 1) : max_cols;
    while (*p) {
        int nb = 1;
        uint32_t cp = utf8_decode(p, &nb);
        if (cp == '\n' || cp == '\r' || cp == '\t') {
            if (used + 1 > limit) break;
            sb_putn(b, " ", 1);
            used += 1;
            p += nb;
            continue;
        }
        int w = cp_width(cp);
        if (w == 0) {
            p += nb;
            continue;
        }
        if (used + w > limit) break;
        sb_putn(b, (const char *)p, (size_t)nb);
        used += w;
        p += nb;
    }
    if (total_w > max_cols && max_cols >= 2 && used < max_cols) {
        sb_puts(b, "…");
        used += 1;
    }
    if (pad) {
        while (used < max_cols) {
            sb_putn(b, " ", 1);
            used++;
        }
    }
}

/* ---- Formatting Helpers ---- */
static void fmt_bytes(uint64_t bytes, char *out, size_t sz) {
    double v = (double)bytes;
    if (v >= 1024.0 * 1024.0 * 1024.0 * 1024.0)
        snprintf(out, sz, "%.1fT", v / (1024.0 * 1024.0 * 1024.0 * 1024.0));
    else if (v >= 1024.0 * 1024.0 * 1024.0)
        snprintf(out, sz, "%.1fG", v / (1024.0 * 1024.0 * 1024.0));
    else if (v >= 1024.0 * 1024.0)
        snprintf(out, sz, "%.1fM", v / (1024.0 * 1024.0));
    else if (v >= 1024.0)
        snprintf(out, sz, "%.0fK", v / 1024.0);
    else
        snprintf(out, sz, "%lluB", (unsigned long long)bytes);
}

static void fmt_kb(uint64_t kb, char *out, size_t sz) {
    fmt_bytes(kb * 1024ULL, out, sz);
}

static void fmt_rate(double bps, char *out, size_t sz) {
    if (bps < 1.0) snprintf(out, sz, "0B/s");
    else if (bps >= 1024.0 * 1024.0) snprintf(out, sz, "%.1fM/s", bps / (1024.0 * 1024.0));
    else if (bps >= 1024.0) snprintf(out, sz, "%.0fK/s", bps / 1024.0);
    else snprintf(out, sz, "%.0fB/s", bps);
}

static void fmt_uptime(double sec, char *out, size_t sz) {
    int64_t s = (int64_t)sec;
    int64_t d = s / 86400; s %= 86400;
    int64_t h = s / 3600;  s %= 3600;
    int64_t m = s / 60;    s %= 60;
    if (d > 0) snprintf(out, sz, "%lldd %02lldh%02lldm", (long long)d, (long long)h, (long long)m);
    else snprintf(out, sz, "%02lld:%02lld:%02lld", (long long)h, (long long)m, (long long)s);
}

/* ---- Drawing Primitives ---- */
static void draw_box(sbuf_t *b, const theme_t *th, int x, int y, int w, int h,
                     const char *title, bool focused) {
    if (w < 4 || h < 2) return;
    rgb_t bc = focused ? th->border_focus : th->border;

    /* Top border */
    sb_goto(b, y, x);
    sb_bg(b, th->bg_panel);
    sb_fg(b, bc);
    sb_puts(b, "╭");
    int inner = w - 2;
    if (title && *title && inner > 4) {
        sb_puts(b, "─ ");
        sb_fg(b, focused ? th->accent : th->fg);
        sb_puts(b, "\x1b[1m");
        int tw = utf8_str_width(title);
        if (tw > inner - 4) tw = inner - 4;
        sb_put_fit(b, title, tw, false);
        sb_puts(b, "\x1b[22m");
        sb_fg(b, bc);
        sb_puts(b, " ");
        int rem = inner - tw - 3;
        for (int i = 0; i < rem; i++) sb_puts(b, "─");
    } else {
        for (int i = 0; i < inner; i++) sb_puts(b, "─");
    }
    sb_puts(b, "╮");

    /* Sides + interior clear */
    for (int r = 1; r < h - 1; r++) {
        sb_goto(b, y + r, x);
        sb_bg(b, th->bg_panel);
        sb_fg(b, bc);
        sb_puts(b, "│");
        for (int i = 0; i < inner; i++) sb_putn(b, " ", 1);
        sb_puts(b, "│");
    }

    /* Bottom border */
    sb_goto(b, y + h - 1, x);
    sb_bg(b, th->bg_panel);
    sb_fg(b, bc);
    sb_puts(b, "╰");
    for (int i = 0; i < inner; i++) sb_puts(b, "─");
    sb_puts(b, "╯");
}

static void draw_bar(sbuf_t *b, const theme_t *th, int width, float pct, bool heat) {
    if (width <= 0) return;
    if (pct < 0.0f) pct = 0.0f;
    if (pct > 100.0f) pct = 100.0f;

    static const char *SUB[8] = { " ", "▏", "▎", "▍", "▌", "▋", "▊", "▉" };
    float exact = (pct / 100.0f) * (float)width;
    int full = (int)exact;
    int frac = (int)((exact - (float)full) * 8.0f);
    if (full > width) full = width;

    for (int i = 0; i < width; i++) {
        float pos_pct = ((float)(i + 1) / (float)width) * 100.0f;
        rgb_t col = heat ? theme_heat(th, pos_pct) : theme_load_color(th, pct);
        if (i < full) {
            sb_fg(b, col);
            sb_puts(b, "█");
        } else if (i == full && frac > 0) {
            sb_fg(b, col);
            sb_puts(b, SUB[frac]);
        } else {
            sb_fg(b, th->border);
            sb_puts(b, "░");
        }
    }
}

static void draw_sparkline(sbuf_t *b, const theme_t *th, const hist_t *h, int width, float max_v) {
    if (width <= 0) return;
    static const char *BLK[9] = { " ", "▁", "▂", "▃", "▄", "▅", "▆", "▇", "█" };
    if (max_v <= 0.0f) max_v = 100.0f;

    int pad = (h->count < width) ? (width - h->count) : 0;
    for (int i = 0; i < pad; i++) {
        sb_fg(b, th->border);
        sb_puts(b, "▁");
    }
    int start = (h->count > width) ? (h->count - width) : 0;
    for (int i = start; i < h->count; i++) {
        float v = hist_get(h, i);
        float pct = v * 100.0f / max_v;
        if (pct < 0.0f) pct = 0.0f;
        if (pct > 100.0f) pct = 100.0f;
        int lvl = (int)roundf(pct * 8.0f / 100.0f);
        if (lvl < 0) lvl = 0;
        if (lvl > 8) lvl = 8;
        sb_fg(b, theme_heat(th, pct));
        sb_puts(b, BLK[lvl]);
    }
}

/* Unified battery view: KimSystem bridge first, fallback to Linux sysfs BAT* */
static sys_batt_t effective_battery(const app_t *app, const bridge_status_t *bs) {
    sys_batt_t out;
    memset(&out, 0, sizeof(out));
    if (bs->batt_valid) {
        out.valid = true;
        out.pct = bs->batt_pct;
        snprintf(out.status, sizeof(out.status), "%s", bs->batt_status);
        snprintf(out.plugged, sizeof(out.plugged), "%s", bs->batt_plugged);
        snprintf(out.health, sizeof(out.health), "%s", bs->batt_health);
        out.temp_c = bs->batt_temp_c;
        out.from_sysfs = false;
        return out;
    }
    return app->hw.sys_batt;
}

/* ---- Header Bar (Row 1) ---- */
static void render_header(sbuf_t *b, const app_t *app, const theme_t *th, const bridge_status_t *bs) {
    sb_goto(b, 1, 1);
    sb_bg(b, th->bg);
    sb_fg(b, th->fg);
    for (int i = 0; i < app->cols; i++) sb_putn(b, " ", 1);

    sb_goto(b, 1, 1);
    sb_bg(b, th->accent2);
    sb_fg(b, th->bg);
    sb_puts(b, "\x1b[1m kimtop \x1b[22m");

    sb_bg(b, th->bg);
    sb_puts(b, " ");

    const char *tabs[VIEW_COUNT] = {
        "1:Tasks", "2:Jobs", "3:Hardware", bs->online ? "4:Bridge" : "4:System"
    };
    const char *short_tabs[VIEW_COUNT] = {
        "1:Tsk", "2:Job", "3:HW", bs->online ? "4:Brg" : "4:Sys"
    };
    bool narrow = (app->cols < 72);

    for (int i = 0; i < VIEW_COUNT; i++) {
        bool active = ((int)app->view == i);
        if (active) {
            sb_bg(b, th->accent);
            sb_fg(b, th->bg);
            sb_puts(b, "\x1b[1m ");
            sb_puts(b, narrow ? short_tabs[i] : tabs[i]);
            sb_puts(b, " \x1b[22m");
        } else {
            sb_bg(b, th->bg_panel);
            sb_fg(b, th->fg_dim);
            sb_puts(b, " ");
            sb_puts(b, narrow ? short_tabs[i] : tabs[i]);
            sb_puts(b, " ");
        }
        sb_bg(b, th->bg);
        sb_puts(b, " ");
    }

    /* Right-side live status pills (auto-adapts KimSystem vs standard Linux) */
    sys_batt_t bat = effective_battery(app, bs);
    char up[32];
    fmt_uptime(app->hw.boottime_sec, up, sizeof(up));
    char right[160];
    bool polled = (app->bridge.last_poll_mono > 0.0);

    if (bs->online) {
        if (app->cols >= 95) {
            snprintf(right, sizeof(right), "%s%s | Batt %d%% %.1f°C | API:ON | Up %s ",
                     app->paused ? "[PAUSED] " : "",
                     bs->wakelock ? "WL:ON" : "WL:off",
                     bat.valid ? bat.pct : 0, bat.valid ? bat.temp_c : 0.0f, up);
        } else if (app->cols >= 66) {
            snprintf(right, sizeof(right), "%s%d%% %s %s ",
                     app->paused ? "[P] " : "",
                     bat.valid ? bat.pct : 0, bs->wakelock ? "WL+" : "", up);
        } else {
            snprintf(right, sizeof(right), "%d%% ", bat.valid ? bat.pct : 0);
        }
    } else if (app->cols >= 95) {
        char bat_part[64] = "";
        if (bat.valid) snprintf(bat_part, sizeof(bat_part), "Batt %d%% %.12s | ", bat.pct, bat.plugged);
        if (app->hw.proc_stat_live) {
            snprintf(right, sizeof(right), "%sLoad %.2f %.2f | %sUp %s ",
                     app->paused ? "[PAUSED] " : "",
                     app->hw.loadavg[0], app->hw.loadavg[1], bat_part, up);
        } else {
            snprintf(right, sizeof(right), "%s%sUp %s ",
                     app->paused ? "[PAUSED] " : "", bat_part, up);
        }
    } else if (app->cols >= 66) {
        if (bat.valid) snprintf(right, sizeof(right), "%s%d%% %s ", app->paused ? "[P] " : "", bat.pct, up);
        else snprintf(right, sizeof(right), "%sUp %s ", app->paused ? "[P] " : "", up);
    } else {
        if (bat.valid) snprintf(right, sizeof(right), "%d%% ", bat.pct);
        else snprintf(right, sizeof(right), "%.0f%% ",
                      app->hw.proc_stat_live ? app->hw.sys_cpu_pct : app->hw.proc_cpu_norm_pct);
    }

    int rlen = utf8_str_width(right);
    int rx = app->cols - rlen + 1;
    if (rx > (narrow ? 34 : 48)) {
        sb_goto(b, 1, rx);
        sb_bg(b, th->bg);
        sb_fg(b, app->paused ? th->warn : (!polled ? th->fg_dim : th->ok));
        sb_put_fit(b, right, app->cols - rx + 1, false);
    }
}

/* ---- Footer Bar (Last Row) ---- */
static void render_footer(sbuf_t *b, const app_t *app, const theme_t *th) {
    int y = app->rows;
    sb_goto(b, y, 1);
    sb_bg(b, th->bg);
    for (int i = 0; i < app->cols; i++) sb_putn(b, " ", 1);
    sb_goto(b, y, 1);

    /* Priority 1: Confirm signal prompt */
    if (app->modal == MODAL_CONFIRM_SIG) {
        sb_bg(b, th->crit);
        sb_fg(b, th->bg);
        sb_puts(b, "\x1b[1m");
        char msg[180];
        snprintf(msg, sizeof(msg), " Confirm %s -> PID %d (%s)? [y/N] ",
                 app->pending_sig == 9 ? "SIGKILL" : "SIGTERM",
                 (int)app->pending_sig_pid, app->pending_sig_name);
        sb_put_fit(b, msg, app->cols, true);
        sb_puts(b, "\x1b[22m");
        return;
    }

    /* Priority 2: Filter input bar */
    if (app->filter_editing) {
        sb_bg(b, th->bg_sel);
        sb_fg(b, th->accent);
        sb_puts(b, " Filter (/): ");
        sb_fg(b, th->fg);
        char fbuf[96];
        snprintf(fbuf, sizeof(fbuf), "%s█  (Enter=apply, Esc=clear)", app->filter);
        sb_put_fit(b, fbuf, app->cols - 13, true);
        return;
    }

    /* Priority 3: Active toast message */
    if (app->toast[0] && now_mono() < app->toast_expire_mono) {
        sb_bg(b, app->toast_is_err ? th->crit : th->ok);
        sb_fg(b, th->bg);
        sb_puts(b, "\x1b[1m ");
        sb_put_fit(b, app->toast, app->cols - 1, true);
        sb_puts(b, "\x1b[22m");
        return;
    }

    /* Default contextual key hints */
    const char *hints = "";
    if (app->view == VIEW_TASKS) {
        hints = (app->cols >= 94)
            ? " /Filter  s:Sort  t:Tree  Enter:Inspect  x:Term  X:Kill  z/Z:Stop/Cont  w:WakeLock  c:Theme  ?:Help  q:Quit"
            : " /Flt s:Srt t:Tr Ent:Inf x:Kil w:WL c:Thm q:Quit";
    } else if (app->view == VIEW_JOBS) {
        hints = (app->cols >= 84)
            ? " p:Pause  r:Resume  x:ForceRun  l/Enter:TailLog  w:WakeLock  c:Theme  ?:Help  q:Quit"
            : " p:Pause r:Res x:Run l:Log w:WL c:Thm q:Quit";
    } else if (app->view == VIEW_HARDWARE) {
        hints = " ↑/↓:ScrollThermals  Space:Freeze  w:WakeLock  c:Theme  ?:Help  q:Quit";
    } else {
        hints = " Enter:ReadNotif  w:WakeLock  R:RefreshNow  c:Theme  ?:Help  q:Quit";
    }

    sb_bg(b, th->bg_panel);
    sb_fg(b, th->fg_dim);
    sb_put_fit(b, hints, app->cols, true);
}

/* ---- View 1: Tasks & System Overview ---- */
static const char *sort_name(sort_col_t s) {
    switch (s) {
        case SORT_CPU:     return "CPU%";
        case SORT_MEM:     return "MEM";
        case SORT_IO:      return "I/O";
        case SORT_PID:     return "PID";
        case SORT_THREADS: return "THR";
        case SORT_NAME:    return "NAME";
        default:           return "CPU%";
    }
}

static void render_tasks_view(sbuf_t *b, app_t *app, const theme_t *th, const bridge_status_t *bs) {
    int cols = app->cols;
    int rows = app->rows;
    int top_y = 2;
    int deck_h = 0;

    sys_batt_t bat = effective_battery(app, bs);
    float disp_cpu = app->hw.proc_stat_live ? app->hw.sys_cpu_pct : app->hw.proc_cpu_sum_pct;

    if (cols < 78) {
        /* Compact portrait layout: 5-row unified telemetry box */
        deck_h = 5;
        if (rows < 12) deck_h = 3;
        draw_box(b, th, 1, top_y, cols, deck_h,
                 bs->online ? "KimSystem Telemetry" : "System Telemetry", false);

        int iw = cols - 4;
        char mem_u[16], mem_t[16], sw_u[16], sw_t[16];
        fmt_kb(app->hw.mem.used_kb, mem_u, sizeof(mem_u));
        fmt_kb(app->hw.mem.total_kb, mem_t, sizeof(mem_t));
        fmt_kb(app->hw.mem.swap_used_kb, sw_u, sizeof(sw_u));
        fmt_kb(app->hw.mem.swap_total_kb, sw_t, sizeof(sw_t));

        /* Row 1: CPU + GPU (or Net on headless Linux) */
        sb_goto(b, top_y + 1, 3);
        sb_bg(b, th->bg_panel);
        char l1[160];
        if (app->hw.gpu.available) {
            snprintf(l1, sizeof(l1), "CPU %4.1f%% %dMHz %.0f°C | GPU %3.0f%% %dMHz %.0f°C",
                     disp_cpu, app->hw.avg_freq_mhz, app->hw.cpu_max_temp,
                     app->hw.gpu.busy_pct, app->hw.gpu.clock_mhz, app->hw.gpu.temp_c);
        } else if (app->hw.net_available) {
            char rx_s[16], tx_s[16];
            fmt_rate(app->hw.net_rx_bps, rx_s, sizeof(rx_s));
            fmt_rate(app->hw.net_tx_bps, tx_s, sizeof(tx_s));
            snprintf(l1, sizeof(l1), "CPU %4.1f%% %dMHz %.0f°C | NET ↓%s ↑%s",
                     disp_cpu, app->hw.avg_freq_mhz, app->hw.cpu_max_temp, rx_s, tx_s);
        } else {
            snprintf(l1, sizeof(l1), "CPU %4.1f%% (%d cores) %dMHz %.0f°C",
                     disp_cpu, app->hw.core_count, app->hw.avg_freq_mhz, app->hw.cpu_max_temp);
        }
        sb_fg(b, th->accent);
        sb_put_fit(b, l1, iw, true);

        if (deck_h >= 5) {
            /* Row 2: RAM + Swap */
            sb_goto(b, top_y + 2, 3);
            char l2[160];
            snprintf(l2, sizeof(l2), "RAM %s/%s (%.0f%%) | SWP %s/%s",
                     mem_u, mem_t, app->hw.mem.used_pct, sw_u, sw_t);
            sb_fg(b, theme_load_color(th, app->hw.mem.used_pct));
            sb_put_fit(b, l2, iw, true);

            /* Row 3: Sparklines */
            sb_goto(b, top_y + 3, 3);
            sb_fg(b, th->fg_dim);
            sb_puts(b, "CPU ");
            int sw = (iw - 11) / 2;
            if (sw > 4) {
                draw_sparkline(b, th, &app->hw.cpu_hist, sw, 100.0f);
                sb_fg(b, th->fg_dim);
                if (app->hw.gpu.available) {
                    sb_puts(b, "  GPU ");
                    draw_sparkline(b, th, &app->hw.gpu.busy_hist, sw, 100.0f);
                } else {
                    sb_puts(b, "  MEM ");
                    draw_sparkline(b, th, &app->hw.mem.mem_hist, sw, 100.0f);
                }
            }
        }
    } else if (cols < 118) {
        /* Medium 2-column top deck */
        deck_h = 7;
        int lw = cols / 2;
        int rw = cols - lw;
        draw_box(b, th, 1, top_y, lw, deck_h,
                 app->hw.gpu.available ? "CPU & GPU" : "CPU & Network", false);
        draw_box(b, th, lw + 1, top_y, rw, deck_h,
                 bs->online ? "Memory, Disk & Android" : "Memory, Disk & Host", false);

        int liw = lw - 4;
        sb_goto(b, top_y + 1, 3);
        sb_bg(b, th->bg_panel);
        sb_fg(b, th->fg);
        char s[128];
        if (app->hw.proc_stat_live) {
            snprintf(s, sizeof(s), "CPU %5.1f%%  Avg %dMHz  Load %.2f  %.0f°C",
                     app->hw.sys_cpu_pct, app->hw.avg_freq_mhz, app->hw.loadavg[0], app->hw.cpu_max_temp);
        } else {
            snprintf(s, sizeof(s), "CPU %5.1f%%  Avg %dMHz  Max %.1f°C",
                     app->hw.proc_cpu_sum_pct, app->hw.avg_freq_mhz, app->hw.cpu_max_temp);
        }
        sb_put_fit(b, s, liw, true);

        sb_goto(b, top_y + 2, 3);
        sb_fg(b, th->fg_dim);
        sb_puts(b, "CPU ");
        draw_sparkline(b, th, &app->hw.cpu_hist, liw - 4, 100.0f);

        if (app->hw.gpu.available) {
            sb_goto(b, top_y + 3, 3);
            sb_fg(b, th->fg);
            snprintf(s, sizeof(s), "GPU %5.1f%%  %d/%dMHz  %.1f°C",
                     app->hw.gpu.busy_pct, app->hw.gpu.clock_mhz,
                     app->hw.gpu.max_clock_mhz, app->hw.gpu.temp_c);
            sb_put_fit(b, s, liw, true);

            sb_goto(b, top_y + 4, 3);
            sb_fg(b, th->fg_dim);
            sb_puts(b, "GPU ");
            draw_sparkline(b, th, &app->hw.gpu.busy_hist, liw - 4, 100.0f);
        } else if (app->hw.net_available) {
            char rx_s[16], tx_s[16];
            fmt_rate(app->hw.net_rx_bps, rx_s, sizeof(rx_s));
            fmt_rate(app->hw.net_tx_bps, tx_s, sizeof(tx_s));
            sb_goto(b, top_y + 3, 3);
            sb_fg(b, th->fg);
            snprintf(s, sizeof(s), "NET ↓%s  ↑%s  (%d ifaces)", rx_s, tx_s, app->hw.net_iface_count);
            sb_put_fit(b, s, liw, true);

            sb_goto(b, top_y + 4, 3);
            sb_fg(b, th->fg_dim);
            sb_puts(b, "NET ");
            draw_sparkline(b, th, &app->hw.net_hist, liw - 4, 100.0f);
        } else {
            sb_goto(b, top_y + 3, 3);
            sb_fg(b, th->fg_dim);
            snprintf(s, sizeof(s), "MEM %5.1f%%  Peak %.1f°C (%d sensors)",
                     app->hw.mem.used_pct, app->hw.soc_max_temp, app->hw.thermal_count);
            sb_put_fit(b, s, liw, true);

            sb_goto(b, top_y + 4, 3);
            sb_fg(b, th->fg_dim);
            sb_puts(b, "MEM ");
            draw_sparkline(b, th, &app->hw.mem.mem_hist, liw - 4, 100.0f);
        }

        /* Core strip */
        sb_goto(b, top_y + 5, 3);
        sb_fg(b, th->fg_dim);
        char cstrip[160] = "";
        int pos = 0;
        for (int i = 0; i < app->hw.core_count && i < 8 && pos < 135; i++) {
            if (app->hw.proc_stat_live) {
                pos += snprintf(cstrip + pos, sizeof(cstrip) - (size_t)pos,
                                "C%d:%.0f%% ", app->hw.cores[i].id, app->hw.cores[i].usage_pct);
            } else {
                pos += snprintf(cstrip + pos, sizeof(cstrip) - (size_t)pos,
                                "C%d:%.1f ", app->hw.cores[i].id,
                                (float)app->hw.cores[i].cur_khz / 1000000.0f);
            }
        }
        if (app->hw.core_count > 8) {
            snprintf(cstrip + pos, sizeof(cstrip) - (size_t)pos, "+%d", app->hw.core_count - 8);
        }
        sb_put_fit(b, cstrip, liw, true);

        /* Right panel: Mem / Swap / Disk / Battery or Net+IO */
        int riw = rw - 4;
        int rx = lw + 3;
        char mu[16], mt[16], su[16], st[16], du[16], dt[16];
        fmt_kb(app->hw.mem.used_kb, mu, sizeof(mu));
        fmt_kb(app->hw.mem.total_kb, mt, sizeof(mt));
        fmt_kb(app->hw.mem.swap_used_kb, su, sizeof(su));
        fmt_kb(app->hw.mem.swap_total_kb, st, sizeof(st));
        fmt_bytes(app->hw.disk_root.used_bytes, du, sizeof(du));
        fmt_bytes(app->hw.disk_root.total_bytes, dt, sizeof(dt));

        int bw = riw - 22;
        if (bw < 6) bw = 6;

        sb_goto(b, top_y + 1, rx);
        sb_fg(b, th->fg);
        sb_printf(b, "RAM ");
        draw_bar(b, th, bw, app->hw.mem.used_pct, false);
        sb_fg(b, th->fg);
        snprintf(s, sizeof(s), " %s/%s %.0f%%", mu, mt, app->hw.mem.used_pct);
        sb_put_fit(b, s, 18, true);

        sb_goto(b, top_y + 2, rx);
        sb_fg(b, th->fg);
        sb_printf(b, "SWP ");
        draw_bar(b, th, bw, app->hw.mem.swap_pct, false);
        sb_fg(b, th->fg_dim);
        snprintf(s, sizeof(s), " %s/%s %.0f%%", su, st, app->hw.mem.swap_pct);
        sb_put_fit(b, s, 18, true);

        sb_goto(b, top_y + 3, rx);
        sb_fg(b, th->fg);
        sb_printf(b, "DSK ");
        draw_bar(b, th, bw, app->hw.disk_root.used_pct, false);
        sb_fg(b, th->fg_dim);
        snprintf(s, sizeof(s), " %s/%s %.0f%%", du, dt, app->hw.disk_root.used_pct);
        sb_put_fit(b, s, 18, true);

        sb_goto(b, top_y + 4, rx);
        if (bat.valid) {
            sb_fg(b, bat.pct < 20 ? th->crit : th->ok);
            if (bat.temp_c > 0.1f) {
                snprintf(s, sizeof(s), "BAT %d%% (%s) %.1f°C | %s",
                         bat.pct, bat.plugged, bat.temp_c, bat.health);
            } else {
                snprintf(s, sizeof(s), "BAT %d%% (%s / %s)", bat.pct, bat.status, bat.plugged);
            }
        } else if (app->hw.diskio_available) {
            char dr[16], dw[16];
            fmt_rate(app->hw.disk_read_bps, dr, sizeof(dr));
            fmt_rate(app->hw.disk_write_bps, dw, sizeof(dw));
            sb_fg(b, th->ok);
            snprintf(s, sizeof(s), "Disk I/O  R:%s  W:%s", dr, dw);
        } else {
            sb_fg(b, th->fg_dim);
            snprintf(s, sizeof(s), "%.63s (%.55s)", app->hw.distro, app->hw.hostname);
        }
        sb_put_fit(b, s, riw, true);

        sb_goto(b, top_y + 5, rx);
        sb_fg(b, th->fg_dim);
        if (bs->online) {
            snprintf(s, sizeof(s), "Jobs:%d Unread:%d Audio:%d Mic:%d Cam:%d",
                     bs->jobs_count, bs->unread_notifs, bs->audio_pcm_streams,
                     bs->audio_mic_streams, bs->camera_streams);
        } else if (app->hw.net_available) {
            char rx_s[16], tx_s[16];
            fmt_rate(app->hw.net_rx_bps, rx_s, sizeof(rx_s));
            fmt_rate(app->hw.net_tx_bps, tx_s, sizeof(tx_s));
            snprintf(s, sizeof(s), "Net ↓%s ↑%s | Tasks %d (%d thr)",
                     rx_s, tx_s, app->procs.count, app->procs.total_threads);
        } else {
            snprintf(s, sizeof(s), "Tasks %d (%d threads, %d running)",
                     app->procs.count, app->procs.total_threads, app->procs.running_count);
        }
        sb_put_fit(b, s, riw, true);
    } else {
        /* Wide btop-style 3-column dashboard */
        deck_h = 8;
        int w1 = cols * 40 / 100;
        int w2 = cols * 28 / 100;
        int w3 = cols - w1 - w2;

        const char *cpu_title = app->hw.proc_stat_live
            ? "CPU (/proc/stat + cpufreq)"
            : "CPU (big.LITTLE cpufreq + PID load)";
        const char *mid_title = app->hw.gpu.available
            ? app->hw.gpu.name
            : (app->hw.net_available ? "Network & Disk I/O" : "Thermal & Memory Graph");
        const char *r_title = bs->online
            ? "Memory, Storage & Bridge"
            : "Memory, Storage & System";

        draw_box(b, th, 1, top_y, w1, deck_h, cpu_title, false);
        draw_box(b, th, w1 + 1, top_y, w2, deck_h, mid_title, false);
        draw_box(b, th, w1 + w2 + 1, top_y, w3, deck_h, r_title, false);

        /* Panel 1: CPU sparkline + 8 core bars (2 columns of 4 cores) */
        int i1 = w1 - 4;
        sb_goto(b, top_y + 1, 3);
        sb_bg(b, th->bg_panel);
        sb_fg(b, th->accent);
        char s[160];
        if (app->hw.proc_stat_live) {
            snprintf(s, sizeof(s), "CPU %5.1f%%  Load %.2f %.2f  %dMHz  %.0f°C",
                     app->hw.sys_cpu_pct, app->hw.loadavg[0], app->hw.loadavg[1],
                     app->hw.avg_freq_mhz, app->hw.cpu_max_temp);
        } else {
            snprintf(s, sizeof(s), "Active %5.1f%%  Avg %4d MHz  Temp %.1f°C",
                     app->hw.proc_cpu_sum_pct, app->hw.avg_freq_mhz, app->hw.cpu_max_temp);
        }
        sb_put_fit(b, s, i1, true);

        sb_goto(b, top_y + 2, 3);
        draw_sparkline(b, th, &app->hw.cpu_hist, i1, 100.0f);

        int half = (i1 - 2) / 2;
        int barw = half - 11;
        if (barw < 3) barw = 3;
        for (int r = 0; r < 4; r++) {
            int y = top_y + 3 + r;
            int cL = r;
            int cR = r + 4;
            if (cL < app->hw.core_count) {
                const cpu_core_t *c = &app->hw.cores[cL];
                sb_goto(b, y, 3);
                sb_fg(b, th->fg_dim);
                sb_printf(b, "C%d ", c->id);
                draw_bar(b, th, barw, app->hw.proc_stat_live ? c->usage_pct : c->freq_pct, true);
                sb_fg(b, th->fg);
                if (app->hw.proc_stat_live) sb_printf(b, " %4.0f%%", c->usage_pct);
                else sb_printf(b, " %4dM", c->cur_khz / 1000);
            }
            if (cR < app->hw.core_count) {
                const cpu_core_t *c = &app->hw.cores[cR];
                sb_goto(b, y, 3 + half + 2);
                sb_fg(b, (!app->hw.proc_stat_live && c->max_khz >= 4000000) ? th->accent : th->fg_dim);
                sb_printf(b, "C%d ", c->id);
                draw_bar(b, th, barw, app->hw.proc_stat_live ? c->usage_pct : c->freq_pct, true);
                sb_fg(b, th->fg);
                if (app->hw.proc_stat_live) sb_printf(b, " %4.0f%%", c->usage_pct);
                else sb_printf(b, " %4dM", c->cur_khz / 1000);
            }
        }

        /* Panel 2: GPU (KGSL / amdgpu / Intel / NVIDIA) OR Network+DiskIO on headless Linux */
        int i2 = w2 - 4;
        int x2 = w1 + 3;
        sb_goto(b, top_y + 1, x2);
        sb_bg(b, th->bg_panel);
        if (app->hw.gpu.available) {
            sb_fg(b, th->accent);
            snprintf(s, sizeof(s), "Busy %5.1f%%   Temp %.1f°C",
                     app->hw.gpu.busy_pct, app->hw.gpu.temp_c);
            sb_put_fit(b, s, i2, true);

            sb_goto(b, top_y + 2, x2);
            sb_fg(b, th->fg_dim);
            sb_puts(b, "Busy ");
            draw_bar(b, th, i2 - 5, app->hw.gpu.busy_pct, true);

            sb_goto(b, top_y + 3, x2);
            sb_fg(b, th->fg_dim);
            if (app->hw.gpu.has_vram) {
                float vpct = (float)app->hw.gpu.vram_used_bytes * 100.0f / (float)app->hw.gpu.vram_total_bytes;
                sb_puts(b, "VRAM ");
                draw_bar(b, th, i2 - 5, vpct, false);
            } else {
                sb_puts(b, "Clk  ");
                float clk_pct = app->hw.gpu.max_clock_mhz > 0
                                ? (float)app->hw.gpu.clock_mhz * 100.0f / (float)app->hw.gpu.max_clock_mhz
                                : 0.0f;
                draw_bar(b, th, i2 - 5, clk_pct, false);
            }

            sb_goto(b, top_y + 4, x2);
            sb_fg(b, th->fg);
            if (app->hw.gpu.has_vram) {
                char vu[16], vt[16];
                fmt_bytes(app->hw.gpu.vram_used_bytes, vu, sizeof(vu));
                fmt_bytes(app->hw.gpu.vram_total_bytes, vt, sizeof(vt));
                snprintf(s, sizeof(s), "%dMHz | VRAM %s/%s", app->hw.gpu.clock_mhz, vu, vt);
            } else {
                snprintf(s, sizeof(s), "%d / %d MHz", app->hw.gpu.clock_mhz, app->hw.gpu.max_clock_mhz);
            }
            sb_put_fit(b, s, i2, true);

            sb_goto(b, top_y + 5, x2);
            draw_sparkline(b, th, &app->hw.gpu.busy_hist, i2, 100.0f);

            sb_goto(b, top_y + 6, x2);
            sb_fg(b, th->fg_dim);
            snprintf(s, sizeof(s), "Peak %.1f°C (%d sensors)",
                     app->hw.soc_max_temp, app->hw.thermal_count);
            sb_put_fit(b, s, i2, true);
        } else if (app->hw.net_available) {
            char rx_s[16], tx_s[16], dr[16], dw[16];
            fmt_rate(app->hw.net_rx_bps, rx_s, sizeof(rx_s));
            fmt_rate(app->hw.net_tx_bps, tx_s, sizeof(tx_s));
            fmt_rate(app->hw.disk_read_bps, dr, sizeof(dr));
            fmt_rate(app->hw.disk_write_bps, dw, sizeof(dw));

            sb_fg(b, th->accent);
            snprintf(s, sizeof(s), "Net ↓ %-9s ↑ %-9s", rx_s, tx_s);
            sb_put_fit(b, s, i2, true);

            sb_goto(b, top_y + 2, x2);
            draw_sparkline(b, th, &app->hw.net_hist, i2, 100.0f);

            sb_goto(b, top_y + 3, x2);
            sb_fg(b, th->ok);
            snprintf(s, sizeof(s), "Disk R:%-8s W:%-8s", dr, dw);
            sb_put_fit(b, s, i2, true);

            sb_goto(b, top_y + 4, x2);
            sb_fg(b, th->fg_dim);
            snprintf(s, sizeof(s), "Ifaces: %d  |  Cores: %d",
                     app->hw.net_iface_count, app->hw.core_count);
            sb_put_fit(b, s, i2, true);

            sb_goto(b, top_y + 5, x2);
            draw_sparkline(b, th, &app->hw.mem.mem_hist, i2, 100.0f);

            sb_goto(b, top_y + 6, x2);
            sb_fg(b, th->fg_dim);
            snprintf(s, sizeof(s), "Thermal Peak %.1f°C (%d)",
                     app->hw.soc_max_temp, app->hw.thermal_count);
            sb_put_fit(b, s, i2, true);
        } else {
            sb_fg(b, th->fg_dim);
            sb_put_fit(b, "GPU telemetry N/A", i2, true);
            sb_goto(b, top_y + 3, x2);
            draw_sparkline(b, th, &app->hw.mem.mem_hist, i2, 100.0f);
            sb_goto(b, top_y + 6, x2);
            snprintf(s, sizeof(s), "Peak %.1f°C (%d sensors)",
                     app->hw.soc_max_temp, app->hw.thermal_count);
            sb_put_fit(b, s, i2, true);
        }

        /* Panel 3: Memory + Swap + Storage + Battery/Net + Bridge/System */
        int i3 = w3 - 4;
        int x3 = w1 + w2 + 3;
        char mu[16], mt[16], mc[16], su[16], st[16], du[16], dt[16];
        fmt_kb(app->hw.mem.used_kb, mu, sizeof(mu));
        fmt_kb(app->hw.mem.total_kb, mt, sizeof(mt));
        fmt_kb(app->hw.mem.cached_kb, mc, sizeof(mc));
        fmt_kb(app->hw.mem.swap_used_kb, su, sizeof(su));
        fmt_kb(app->hw.mem.swap_total_kb, st, sizeof(st));
        fmt_bytes(app->hw.disk_root.used_bytes, du, sizeof(du));
        fmt_bytes(app->hw.disk_root.total_bytes, dt, sizeof(dt));

        int bw3 = i3 - 22;
        if (bw3 < 5) bw3 = 5;

        sb_goto(b, top_y + 1, x3);
        sb_bg(b, th->bg_panel);
        sb_fg(b, th->fg);
        sb_puts(b, "RAM ");
        draw_bar(b, th, bw3, app->hw.mem.used_pct, false);
        sb_fg(b, th->fg);
        snprintf(s, sizeof(s), " %s/%s %.0f%%", mu, mt, app->hw.mem.used_pct);
        sb_put_fit(b, s, 18, true);

        sb_goto(b, top_y + 2, x3);
        sb_fg(b, th->fg);
        sb_puts(b, "SWP ");
        draw_bar(b, th, bw3, app->hw.mem.swap_pct, false);
        sb_fg(b, th->fg_dim);
        snprintf(s, sizeof(s), " %s/%s %.0f%%", su, st, app->hw.mem.swap_pct);
        sb_put_fit(b, s, 18, true);

        sb_goto(b, top_y + 3, x3);
        sb_fg(b, th->fg);
        sb_puts(b, "DSK ");
        draw_bar(b, th, bw3, app->hw.disk_root.used_pct, false);
        sb_fg(b, th->fg_dim);
        snprintf(s, sizeof(s), " %s/%s %.0f%%", du, dt, app->hw.disk_root.used_pct);
        sb_put_fit(b, s, 18, true);

        sb_goto(b, top_y + 4, x3);
        sb_fg(b, th->fg_dim);
        snprintf(s, sizeof(s), "Cache %s | Tasks %d (%d thr)",
                 mc, app->procs.count, app->procs.total_threads);
        sb_put_fit(b, s, i3, true);

        sb_goto(b, top_y + 5, x3);
        if (bat.valid) {
            sb_fg(b, bat.pct < 20 ? th->crit : th->ok);
            if (bat.temp_c > 0.1f) {
                snprintf(s, sizeof(s), "Batt %d%% %s %.1f°C (%s)",
                         bat.pct, bat.plugged, bat.temp_c, bat.health);
            } else {
                snprintf(s, sizeof(s), "Batt %d%% (%s / %s)",
                         bat.pct, bat.status, bat.plugged);
            }
        } else if (app->hw.net_available) {
            char rx_s[16], tx_s[16];
            fmt_rate(app->hw.net_rx_bps, rx_s, sizeof(rx_s));
            fmt_rate(app->hw.net_tx_bps, tx_s, sizeof(tx_s));
            sb_fg(b, th->ok);
            snprintf(s, sizeof(s), "Net ↓%s  ↑%s", rx_s, tx_s);
        } else {
            sb_fg(b, th->fg_dim);
            snprintf(s, sizeof(s), "%s", app->hw.distro);
        }
        sb_put_fit(b, s, i3, true);

        sb_goto(b, top_y + 6, x3);
        sb_fg(b, th->accent);
        if (bs->online) {
            snprintf(s, sizeof(s), "Jobs:%d Notifs:%d Aud:%d Mic:%d Cam:%d",
                     bs->jobs_count, bs->unread_notifs, bs->audio_pcm_streams,
                     bs->audio_mic_streams, bs->camera_streams);
        } else if (app->hw.diskio_available) {
            char dr[16], dw[16];
            fmt_rate(app->hw.disk_read_bps, dr, sizeof(dr));
            fmt_rate(app->hw.disk_write_bps, dw, sizeof(dw));
            snprintf(s, sizeof(s), "Disk R:%s W:%s | %d cores", dr, dw, app->hw.core_count);
        } else {
            snprintf(s, sizeof(s), "%s (%d cores)", app->hw.hostname, app->hw.core_count);
        }
        sb_put_fit(b, s, i3, true);
    }

    /* Process Manager Box */
    int py = top_y + deck_h;
    int ph = rows - py;
    if (ph < 4) return;

    char ptitle[160];
    snprintf(ptitle, sizeof(ptitle), "Processes (%d/%d) | Sort: %s %s%s%s%s",
             app->procs.view_count, app->procs.count,
             sort_name(app->sort_col), app->sort_desc ? "▼" : "▲",
             app->tree_mode ? " | TREE" : "",
             app->filter[0] ? " | Filter: " : "",
             app->filter[0] ? app->filter : "");
    draw_box(b, th, 1, py, cols, ph, ptitle, true);

    int iw = cols - 2;
    /* Column header */
    sb_goto(b, py + 1, 2);
    sb_bg(b, th->bg);
    sb_fg(b, th->accent);
    sb_puts(b, "\x1b[1m");
    char hdr[256];
    bool show_io = (cols >= 92);
    bool show_thr = (cols >= 74);
    bool show_tag = (cols >= 62);
    if (show_io) {
        snprintf(hdr, sizeof(hdr), " %6s %-6s %1s %5s %7s %4s %8s  %s",
                 "PID", "TAG", "S", "CPU%", "RSS", "THR", "I/O", "COMMAND");
    } else if (show_thr) {
        snprintf(hdr, sizeof(hdr), " %6s %-6s %1s %5s %7s %3s %s",
                 "PID", "TAG", "S", "CPU%", "RSS", "THR", "COMMAND");
    } else if (show_tag) {
        snprintf(hdr, sizeof(hdr), " %5s %-4s %5s %6s %s",
                 "PID", "TAG", "CPU%", "RSS", "COMMAND");
    } else {
        snprintf(hdr, sizeof(hdr), " %5s %5s %6s %s", "PID", "CPU%", "RSS", "CMD");
    }
    sb_put_fit(b, hdr, iw, true);
    sb_puts(b, "\x1b[22m");

    int list_y = py + 2;
    int list_h = ph - 3;
    app->proc_list_y = list_y;
    app->proc_list_h = list_h;
    if (list_h <= 0) return;

    /* Clamp selection and scroll */
    if (app->procs.view_count == 0) {
        app->proc_sel = 0;
        app->proc_scroll = 0;
        sb_goto(b, list_y, 3);
        sb_bg(b, th->bg_panel);
        sb_fg(b, th->fg_dim);
        sb_put_fit(b, "(no matching processes)", iw - 2, true);
        return;
    }
    if (app->proc_sel >= app->procs.view_count) app->proc_sel = app->procs.view_count - 1;
    if (app->proc_sel < 0) app->proc_sel = 0;
    if (app->proc_sel < app->proc_scroll) app->proc_scroll = app->proc_sel;
    if (app->proc_sel >= app->proc_scroll + list_h) app->proc_scroll = app->proc_sel - list_h + 1;
    app->selected_pid = app->procs.procs[app->procs.view_idx[app->proc_sel]].pid;

    for (int r = 0; r < list_h; r++) {
        int vi = app->proc_scroll + r;
        if (vi >= app->procs.view_count) break;
        const proc_entry_t *pe = &app->procs.procs[app->procs.view_idx[vi]];
        bool sel = (vi == app->proc_sel);

        char rss_s[16], io_s[16];
        fmt_kb(pe->rss_kb, rss_s, sizeof(rss_s));
        fmt_rate(pe->io_rate_bps, io_s, sizeof(io_s));

        const char *tag = (pe->cat == CAT_PROTECTED) ? "[CORE]" :
                          (pe->cat == CAT_AUTO)      ? "[AUTO]" :
                          (pe->cat == CAT_SYS)       ? "[SYS]"  : "[APP]";
        const char *stag = (pe->cat == CAT_PROTECTED) ? "CORE" :
                           (pe->cat == CAT_AUTO)      ? "AUTO" :
                           (pe->cat == CAT_SYS)       ? "SYS"  : "APP";

        char cmd_disp[320];
        if (app->tree_mode && pe->tree_prefix[0]) {
            snprintf(cmd_disp, sizeof(cmd_disp), "%s%s", pe->tree_prefix, pe->cmdline);
        } else {
            snprintf(cmd_disp, sizeof(cmd_disp), "%s", pe->cmdline);
        }

        sb_goto(b, list_y + r, 2);
        sb_bg(b, sel ? th->bg_sel : th->bg_panel);

        rgb_t row_fg = th->fg;
        if (pe->cpu_pct >= 50.0f) row_fg = th->crit;
        else if (pe->cpu_pct >= 15.0f) row_fg = th->warn;
        else if (pe->cat == CAT_AUTO) row_fg = th->ok;
        else if (pe->cat == CAT_PROTECTED) row_fg = th->accent;
        else if (pe->cat == CAT_SYS) row_fg = th->accent2;

        if (sel) sb_puts(b, "\x1b[1m");
        sb_fg(b, row_fg);

        char line[384];
        if (show_io) {
            snprintf(line, sizeof(line), " %6d %-6s %c %5.1f %7s %4d %8s  %s",
                     (int)pe->pid, tag, pe->state, pe->cpu_pct, rss_s,
                     pe->threads, io_s, cmd_disp);
        } else if (show_thr) {
            snprintf(line, sizeof(line), " %6d %-6s %c %5.1f %7s %3d %s",
                     (int)pe->pid, tag, pe->state, pe->cpu_pct, rss_s,
                     pe->threads, cmd_disp);
        } else if (show_tag) {
            snprintf(line, sizeof(line), " %5d %-4s %5.1f %6s %s",
                     (int)pe->pid, stag, pe->cpu_pct, rss_s, cmd_disp);
        } else {
            snprintf(line, sizeof(line), " %5d %5.1f %6s %s",
                     (int)pe->pid, pe->cpu_pct, rss_s, cmd_disp);
        }
        sb_put_fit(b, line, iw, true);
        if (sel) sb_puts(b, "\x1b[22m");
    }
}

/* ---- View 2: KimSystem Automations & JobScheduler ---- */
static void render_jobs_view(sbuf_t *b, app_t *app, const theme_t *th,
                             const bridge_status_t *bs,
                             const job_entry_t *jobs, int job_count) {
    int cols = app->cols;
    int rows = app->rows;

    int active_cnt = 0, running_cnt = 0, paused_cnt = 0;
    for (int i = 0; i < job_count; i++) {
        if (jobs[i].scheduled) active_cnt++;
        else paused_cnt++;
        if (jobs[i].running_now) running_cnt++;
    }

    int sum_h = 3;
    draw_box(b, th, 1, 2, cols, sum_h, "KimSystem Android JobScheduler & Automations", false);
    sb_goto(b, 3, 3);
    sb_bg(b, th->bg_panel);
    char s[200];
    snprintf(s, sizeof(s), "Total: %d  |  Scheduled: %d  |  Paused: %d  |  Live Daemons: %d  |  WakeLock: %s",
             job_count, active_cnt, paused_cnt, running_cnt,
             bs->wakelock ? "ACQUIRED" : "RELEASED");
    sb_fg(b, th->accent);
    sb_put_fit(b, s, cols - 4, true);

    int ly = 2 + sum_h;
    int lh = rows - ly;
    if (lh < 4) return;
    draw_box(b, th, 1, ly, cols, lh, "Automation Registry (~/Automation + /api/jobs)", true);

    int iw = cols - 2;
    sb_goto(b, ly + 1, 2);
    sb_bg(b, th->bg);
    sb_fg(b, th->accent);
    sb_puts(b, "\x1b[1m");
    char hdr[200];
    if (cols >= 96) {
        snprintf(hdr, sizeof(hdr), " %5s %-9s %-8s %-24s %-22s %-11s %s",
                 "JOBID", "STATE", "DAEMON", "NAME", "SCHEDULE", "LAST LOG", "SCRIPT");
    } else if (cols >= 66) {
        snprintf(hdr, sizeof(hdr), " %5s %-8s %-22s %-16s %s",
                 "ID", "STATE", "NAME", "SCHEDULE", "LOG");
    } else {
        snprintf(hdr, sizeof(hdr), " %4s %-6s %s", "ID", "STATE", "NAME");
    }
    sb_put_fit(b, hdr, iw, true);
    sb_puts(b, "\x1b[22m");

    int list_y = ly + 2;
    int list_h = lh - 3;
    app->job_list_y = list_y;
    app->job_list_h = list_h;
    if (list_h <= 0) return;

    if (job_count == 0) {
        sb_goto(b, list_y, 3);
        sb_bg(b, th->bg_panel);
        sb_fg(b, th->fg_dim);
        sb_put_fit(b, "No automations found in ~/Automation or /api/jobs.", iw - 2, true);
        return;
    }

    if (app->job_sel >= job_count) app->job_sel = job_count - 1;
    if (app->job_sel < 0) app->job_sel = 0;
    if (app->job_sel < app->job_scroll) app->job_scroll = app->job_sel;
    if (app->job_sel >= app->job_scroll + list_h) app->job_scroll = app->job_sel - list_h + 1;

    for (int r = 0; r < list_h; r++) {
        int idx = app->job_scroll + r;
        if (idx >= job_count) break;
        const job_entry_t *je = &jobs[idx];
        bool sel = (idx == app->job_sel);

        const char *st_str = je->scheduled ? "ACTIVE" : (je->enabled ? "UNREG" : "PAUSED");
        char d_str[16];
        if (je->running_now) snprintf(d_str, sizeof(d_str), "PID:%d", (int)je->running_pid);
        else snprintf(d_str, sizeof(d_str), "-");

        sb_goto(b, list_y + r, 2);
        sb_bg(b, sel ? th->bg_sel : th->bg_panel);
        rgb_t col = je->running_now ? th->accent : (je->scheduled ? th->ok : th->fg_dim);
        if (!je->scheduled && je->enabled) col = th->warn;
        if (sel) sb_puts(b, "\x1b[1m");
        sb_fg(b, col);

        char line[320];
        if (cols >= 96) {
            snprintf(line, sizeof(line), " %5d %-9s %-8s %-24.24s %-22.22s %-11s %.180s",
                     je->job_id, st_str, d_str, je->name,
                     je->schedule[0] ? je->schedule : "-",
                     je->last_log_mtime[0] ? je->last_log_mtime : "-",
                     je->script[0] ? je->script : je->full_script);
        } else if (cols >= 66) {
            snprintf(line, sizeof(line), " %5d %-8s %-22.22s %-16.16s %s",
                     je->job_id, st_str, je->name,
                     je->schedule[0] ? je->schedule : "-",
                     je->last_log_mtime[0] ? je->last_log_mtime : "-");
        } else {
            snprintf(line, sizeof(line), " %4d %-6s %s", je->job_id, st_str, je->name);
        }
        sb_put_fit(b, line, iw, true);
        if (sel) sb_puts(b, "\x1b[22m");
    }
}

/* ---- View 3: Hardware & Thermals ---- */
static void render_hardware_view(sbuf_t *b, app_t *app, const theme_t *th, const bridge_status_t *bs) {
    int cols = app->cols;
    int rows = app->rows;
    int top_y = 2;
    sys_batt_t bat = effective_battery(app, bs);

    /* Multi-column core grid for high core-count x86 CPUs (>8 cores) */
    int core_cols = (app->hw.core_count > 8 && cols >= 90) ? 2 : 1;
    int core_rows = (app->hw.core_count + core_cols - 1) / core_cols;
    int cpu_h = core_rows + 3;
    if (cpu_h > rows - 8) cpu_h = rows - 8;
    if (cpu_h < 6) cpu_h = 6;

    int lw = (cols >= 86) ? (cols * 58 / 100) : cols;
    int rw = cols - lw;

    draw_box(b, th, 1, top_y, lw, cpu_h,
             app->hw.proc_stat_live ? "CPU Cores (/proc/stat + cpufreq)" : "CPU Cores (cpufreq + time_in_state)",
             false);
    int liw = lw - 4;
    int max_rows_show = cpu_h - 2;
    int col_w = liw / core_cols;

    for (int r = 0; r < max_rows_show; r++) {
        for (int gc = 0; gc < core_cols; gc++) {
            int idx = r + gc * max_rows_show;
            if (idx >= app->hw.core_count) continue;
            const cpu_core_t *c = &app->hw.cores[idx];
            int cx = 3 + gc * col_w;
            int cw = col_w - (gc == 0 && core_cols > 1 ? 2 : 0);

            sb_goto(b, top_y + 1 + r, cx);
            sb_bg(b, th->bg_panel);
            sb_fg(b, (!app->hw.proc_stat_live && c->max_khz >= 4000000) ? th->accent : th->fg);
            sb_printf(b, "C%-2d ", c->id);

            char info[48];
            int info_w = 18;
            if (app->hw.proc_stat_live) {
                if (c->has_cpufreq) {
                    snprintf(info, sizeof(info), " %4.0f%% %4dMHz", c->usage_pct, c->cur_khz / 1000);
                    info_w = 14;
                } else {
                    snprintf(info, sizeof(info), " %5.1f%%", c->usage_pct);
                    info_w = 8;
                }
            } else if (cw >= 46) {
                snprintf(info, sizeof(info), " %4d/%4dMHz (eff %4dM)",
                         c->cur_khz / 1000, c->max_khz / 1000, c->eff_khz / 1000);
                info_w = 24;
            } else {
                snprintf(info, sizeof(info), " %4d/%4dM", c->cur_khz / 1000, c->max_khz / 1000);
                info_w = 12;
            }
            int barw = cw - 4 - info_w;
            if (barw < 4) barw = 4;
            draw_bar(b, th, barw, app->hw.proc_stat_live ? c->usage_pct : c->freq_pct, true);
            sb_fg(b, th->fg);
            sb_put_fit(b, info, cw - 4 - barw, true);
        }
    }

    if (rw >= 28) {
        draw_box(b, th, lw + 1, top_y, rw, cpu_h, "GPU, Power & Storage", false);
        int rx = lw + 3;
        int riw = rw - 4;
        char s[160];

        int r = 1;
        if (r < cpu_h - 1 && app->hw.gpu.available) {
            sb_goto(b, top_y + r++, rx);
            sb_bg(b, th->bg_panel);
            sb_fg(b, th->accent);
            snprintf(s, sizeof(s), "%s: %.0f%% %dMHz %.1f°C",
                     app->hw.gpu.name, app->hw.gpu.busy_pct, app->hw.gpu.clock_mhz, app->hw.gpu.temp_c);
            sb_put_fit(b, s, riw, true);
        }
        if (r < cpu_h - 1 && app->hw.gpu.available) {
            sb_goto(b, top_y + r++, rx);
            draw_sparkline(b, th, &app->hw.gpu.busy_hist, riw, 100.0f);
        }
        if (r < cpu_h - 1 && app->hw.cpu_model[0]) {
            sb_goto(b, top_y + r++, rx);
            sb_fg(b, th->fg);
            snprintf(s, sizeof(s), "CPU: %s", app->hw.cpu_model);
            sb_put_fit(b, s, riw, true);
        }
        if (r < cpu_h - 1 && bat.valid) {
            sb_goto(b, top_y + r++, rx);
            sb_fg(b, th->ok);
            if (bat.temp_c > 0.1f) {
                snprintf(s, sizeof(s), "Batt: %d%% %s %.1f°C (%s)",
                         bat.pct, bat.plugged, bat.temp_c, bat.health);
            } else {
                snprintf(s, sizeof(s), "Batt: %d%% (%s / %s)", bat.pct, bat.status, bat.plugged);
            }
            sb_put_fit(b, s, riw, true);
        }
        if (r < cpu_h - 1) {
            char du[16], dt[16], da[16];
            fmt_bytes(app->hw.disk_root.used_bytes, du, sizeof(du));
            fmt_bytes(app->hw.disk_root.total_bytes, dt, sizeof(dt));
            fmt_bytes(app->hw.disk_root.avail_bytes, da, sizeof(da));
            sb_goto(b, top_y + r++, rx);
            sb_fg(b, th->fg);
            snprintf(s, sizeof(s), "Root /: %s/%s (%.0f%%, %s free)",
                     du, dt, app->hw.disk_root.used_pct, da);
            sb_put_fit(b, s, riw, true);
        }
        if (r < cpu_h - 1 && app->hw.disk_sdcard.valid) {
            char su[16], st[16];
            fmt_bytes(app->hw.disk_sdcard.used_bytes, su, sizeof(su));
            fmt_bytes(app->hw.disk_sdcard.total_bytes, st, sizeof(st));
            sb_goto(b, top_y + r++, rx);
            sb_fg(b, th->fg_dim);
            snprintf(s, sizeof(s), "SDCard: %s/%s (%.0f%%)",
                     su, st, app->hw.disk_sdcard.used_pct);
            sb_put_fit(b, s, riw, true);
        }
        if (r < cpu_h - 1) {
            sb_goto(b, top_y + r++, rx);
            sb_fg(b, th->fg_dim);
            snprintf(s, sizeof(s), "OS: %s | %s", app->hw.distro, app->hw.kernel);
            sb_put_fit(b, s, riw, true);
        }
    }

    /* Bottom section: Live Thermal Sensors (thermal_zone* + hwmon*) */
    int ty = top_y + cpu_h;
    int th_h = rows - ty;
    if (th_h < 4) return;

    char ttitle[96];
    snprintf(ttitle, sizeof(ttitle), "Thermal Sensors — thermal_zone & hwmon (%d zones, hottest-first)",
             app->hw.thermal_count);
    draw_box(b, th, 1, ty, cols, th_h, ttitle, true);

    int vis = th_h - 2;
    int grid_cols = (cols >= 90) ? 2 : 1;
    int max_rows = (app->hw.thermal_count + grid_cols - 1) / grid_cols;
    if (app->therm_scroll > max_rows - vis) app->therm_scroll = max_rows - vis;
    if (app->therm_scroll < 0) app->therm_scroll = 0;

    int tcol_w = (cols - 4) / grid_cols;
    for (int r = 0; r < vis; r++) {
        for (int gc = 0; gc < grid_cols; gc++) {
            int idx = (app->therm_scroll + r) * grid_cols + gc;
            if (idx >= app->hw.thermal_count) continue;
            const thermal_zone_t *tz = &app->hw.thermals[idx];
            int x = 3 + gc * tcol_w;
            int cw = tcol_w - (gc == 0 && grid_cols > 1 ? 2 : 0);

            sb_goto(b, ty + 1 + r, x);
            sb_bg(b, th->bg_panel);
            sb_fg(b, th->fg_dim);
            sb_put_fit(b, tz->name, 20, true);
            sb_fg(b, theme_temp_color(th, tz->temp_c));
            sb_printf(b, " %5.1f°C ", tz->temp_c);
            int bw = cw - 29;
            if (bw >= 4) {
                float pct = (tz->temp_c - 20.0f) * 100.0f / 70.0f;
                draw_bar(b, th, bw, pct, true);
            }
        }
    }
}

/* ---- View 4: KimSystem Bridge (Android) OR Linux System & Network (x86/Desktop) ---- */
static void render_bridge_view(sbuf_t *b, app_t *app, const theme_t *th,
                               const bridge_status_t *bs,
                               const notif_entry_t *notifs, int notif_count,
                               bool push_enabled) {
    int cols = app->cols;
    int rows = app->rows;

    if (!bs->online) {
        /* Standard Arch Linux / Desktop view: System Info + Live Network Interfaces */
        int bh = 7;
        draw_box(b, th, 1, 2, cols, bh, "Linux System Overview (Native Mode)", false);
        int iw = cols - 4;
        char s[256], up[32], dr[16], dw[16];
        fmt_uptime(app->hw.boottime_sec, up, sizeof(up));
        fmt_rate(app->hw.disk_read_bps, dr, sizeof(dr));
        fmt_rate(app->hw.disk_write_bps, dw, sizeof(dw));
        sys_batt_t bat = effective_battery(app, bs);

        sb_goto(b, 3, 3); sb_bg(b, th->bg_panel); sb_fg(b, th->accent);
        snprintf(s, sizeof(s), "OS: %s  |  Host: %s  |  Kernel: %s",
                 app->hw.distro, app->hw.hostname, app->hw.kernel);
        sb_put_fit(b, s, iw, true);

        sb_goto(b, 4, 3); sb_fg(b, th->fg);
        snprintf(s, sizeof(s), "CPU: %s (%d cores, avg %d MHz, peak %.1f°C)",
                 app->hw.cpu_model[0] ? app->hw.cpu_model : "Generic CPU",
                 app->hw.core_count, app->hw.avg_freq_mhz, app->hw.cpu_max_temp);
        sb_put_fit(b, s, iw, true);

        sb_goto(b, 5, 3); sb_fg(b, th->fg);
        snprintf(s, sizeof(s), "Load Avg: %.2f  %.2f  %.2f  |  Uptime: %s  |  /proc/stat: %s",
                 app->hw.loadavg[0], app->hw.loadavg[1], app->hw.loadavg[2], up,
                 app->hw.proc_stat_live ? "LIVE" : "PRoot/Static");
        sb_put_fit(b, s, iw, true);

        sb_goto(b, 6, 3); sb_fg(b, th->ok);
        if (app->hw.gpu.available) {
            snprintf(s, sizeof(s), "GPU: %s (%.0f%% @ %d MHz, %.1f°C)  |  Disk I/O: R %s / W %s",
                     app->hw.gpu.name, app->hw.gpu.busy_pct, app->hw.gpu.clock_mhz, app->hw.gpu.temp_c, dr, dw);
        } else {
            snprintf(s, sizeof(s), "GPU: none detected  |  Disk I/O: R %s / W %s", dr, dw);
        }
        sb_put_fit(b, s, iw, true);

        sb_goto(b, 7, 3); sb_fg(b, th->fg_dim);
        if (bat.valid) {
            snprintf(s, sizeof(s), "Power: Battery %d%% (%s, %.1fW)  |  KimSystem Bridge (:48292): Not Present",
                     bat.pct, bat.status, bat.power_w);
        } else {
            snprintf(s, sizeof(s), "Power: AC / Desktop  |  KimSystem Bridge (:48292): Not Present (Linux Native Mode)");
        }
        sb_put_fit(b, s, iw, true);

        int ny = 2 + bh;
        int nh = rows - ny;
        if (nh < 4) return;
        draw_box(b, th, 1, ny, cols, nh, "Network Interfaces (/proc/net/dev)", true);

        int list_y = ny + 1;
        int list_h = nh - 2;
        if (!app->hw.net_available || app->hw.net_iface_count == 0) {
            sb_goto(b, list_y, 3);
            sb_bg(b, th->bg_panel);
            sb_fg(b, th->fg_dim);
            sb_put_fit(b, "No readable network interfaces in /proc/net/dev.", iw, true);
            return;
        }
        sb_goto(b, list_y, 2);
        sb_bg(b, th->bg);
        sb_fg(b, th->accent);
        sb_puts(b, "\x1b[1m");
        char nhdr[160];
        snprintf(nhdr, sizeof(nhdr), " %-16s %12s %12s %12s %12s",
                 "INTERFACE", "RX RATE", "TX RATE", "RX TOTAL", "TX TOTAL");
        sb_put_fit(b, nhdr, cols - 2, true);
        sb_puts(b, "\x1b[22m");

        for (int i = 0; i < app->hw.net_iface_count && i < list_h - 1; i++) {
            const net_iface_t *ni = &app->hw.net_ifaces[i];
            char rr[16], tr[16], rt[16], tt[16];
            fmt_rate(ni->rx_bps, rr, sizeof(rr));
            fmt_rate(ni->tx_bps, tr, sizeof(tr));
            fmt_bytes(ni->rx_bytes, rt, sizeof(rt));
            fmt_bytes(ni->tx_bytes, tt, sizeof(tt));
            sb_goto(b, list_y + 1 + i, 2);
            sb_bg(b, th->bg_panel);
            sb_fg(b, (ni->rx_bps + ni->tx_bps > 1024.0) ? th->ok : th->fg);
            char nline[160];
            snprintf(nline, sizeof(nline), " %-16s %12s %12s %12s %12s",
                     ni->name, rr, tr, rt, tt);
            sb_put_fit(b, nline, cols - 2, true);
        }
        return;
    }

    int bh = 7;
    draw_box(b, th, 1, 2, cols, bh, "KimSystem Host Bridge (127.0.0.1:48292)", false);
    int iw = cols - 4;
    char s[256];

    sb_goto(b, 3, 3);
    sb_bg(b, th->bg_panel);
    sb_fg(b, bs->online ? th->ok : th->crit);
    snprintf(s, sizeof(s), "API Bridge: %s  |  KimSystem v%s  |  WakeLock: %s  |  Android Push: %s",
             bs->online ? "ONLINE" : "OFFLINE",
             bs->version[0] ? bs->version : "?",
             bs->wakelock ? "ACTIVE (press w to release)" : "OFF (press w to acquire)",
             push_enabled ? "ON" : "OFF");
    sb_put_fit(b, s, iw, true);

    sb_goto(b, 4, 3);
    sb_fg(b, th->fg);
    snprintf(s, sizeof(s), "Audio PCM :%d  streams=%d   |   Mic :%d  streams=%d  perm=%s  muted=%s",
             bs->audio_pcm_port, bs->audio_pcm_streams,
             bs->audio_mic_port, bs->audio_mic_streams,
             bs->audio_mic_perm ? "YES" : "NO",
             bs->audio_mic_muted ? "YES" : "NO");
    sb_put_fit(b, s, iw, true);

    sb_goto(b, 5, 3);
    sb_fg(b, th->fg);
    snprintf(s, sizeof(s), "Camera    :%d  streams=%d  perm=%s  facing=%s",
             bs->camera_port, bs->camera_streams,
             bs->camera_perm ? "YES" : "NO", bs->camera_facing);
    sb_put_fit(b, s, iw, true);

    sb_goto(b, 6, 3);
    sb_fg(b, th->fg);
    snprintf(s, sizeof(s), "SMS Bridge: read=%s  send_perm=%s  send_enabled=%s  unread=%d",
             bs->sms_read_perm ? "YES" : "NO",
             bs->sms_send_perm ? "YES" : "NO",
             bs->sms_send_enabled ? "YES" : "NO",
             bs->sms_unread);
    sb_put_fit(b, s, iw, true);

    sb_goto(b, 7, 3);
    sb_fg(b, th->accent);
    snprintf(s, sizeof(s), "Battery: %d%% (%s / %s / %s / %.1f°C)  |  Jobs: %d  |  Unread Alerts: %d",
             bs->batt_pct, bs->batt_status, bs->batt_plugged, bs->batt_health,
             bs->batt_temp_c, bs->jobs_count, bs->unread_notifs);
    sb_put_fit(b, s, iw, true);

    /* Notifications Inbox */
    int ny = 2 + bh;
    int nh = rows - ny;
    if (nh < 4) return;
    char ntitle[96];
    snprintf(ntitle, sizeof(ntitle), "In-App Notification Center (%d shown, %d unread)",
             notif_count, bs->unread_notifs);
    draw_box(b, th, 1, ny, cols, nh, ntitle, true);

    int list_y = ny + 1;
    int list_h = nh - 2;
    app->notif_list_y = list_y;
    app->notif_list_h = list_h;
    if (list_h <= 0) return;

    if (notif_count == 0) {
        sb_goto(b, list_y, 3);
        sb_bg(b, th->bg_panel);
        sb_fg(b, th->fg_dim);
        sb_put_fit(b, "No notifications received from KimSystem bridge.", cols - 4, true);
        return;
    }

    if (app->notif_sel >= notif_count) app->notif_sel = notif_count - 1;
    if (app->notif_sel < 0) app->notif_sel = 0;
    if (app->notif_sel < app->notif_scroll) app->notif_scroll = app->notif_sel;
    if (app->notif_sel >= app->notif_scroll + list_h) app->notif_scroll = app->notif_sel - list_h + 1;

    for (int r = 0; r < list_h; r++) {
        int idx = app->notif_scroll + r;
        if (idx >= notif_count) break;
        const notif_entry_t *ne = &notifs[idx];
        bool sel = (idx == app->notif_sel);

        sb_goto(b, list_y + r, 2);
        sb_bg(b, sel ? th->bg_sel : th->bg_panel);
        rgb_t col = !ne->is_read ? th->fg : th->fg_dim;
        if (strcmp(ne->priority, "high") == 0) col = th->crit;
        else if (strcmp(ne->category, "warning") == 0) col = th->warn;
        if (sel) sb_puts(b, "\x1b[1m");
        sb_fg(b, col);

        char line[320];
        if (cols >= 84) {
            snprintf(line, sizeof(line), " %s %-16.16s %-22.22s %s",
                     ne->is_read ? " " : "●", ne->timestamp, ne->source, ne->title);
        } else {
            snprintf(line, sizeof(line), " %s %-14.14s %s",
                     ne->is_read ? " " : "●", ne->source, ne->title);
        }
        sb_put_fit(b, line, cols - 2, true);
        if (sel) sb_puts(b, "\x1b[22m");
    }
}

/* ---- Modal Overlays ---- */
static void render_modal(sbuf_t *b, const app_t *app, const theme_t *th) {
    if (app->modal == MODAL_NONE || app->modal == MODAL_CONFIRM_SIG) return;

    int mw = app->cols - 6;
    if (mw > 96) mw = 96;
    if (mw < 32) mw = app->cols - 2;
    int mh = app->rows - 6;
    if (mh > 22) mh = 22;
    if (mh < 8) mh = app->rows - 2;
    int mx = (app->cols - mw) / 2 + 1;
    int my = (app->rows - mh) / 2 + 1;
    int iw = mw - 4;

    if (app->modal == MODAL_PROC_DETAIL && app->detail.valid) {
        const proc_detail_t *d = &app->detail;
        const proc_entry_t *p = &d->proc;
        char title[96];
        snprintf(title, sizeof(title), "Process Inspector — PID %d (%s)", (int)p->pid, p->comm);
        draw_box(b, th, mx, my, mw, mh, title, true);

        char rss[16], vsz[16], rch[16], wch[16], ior[16];
        fmt_kb(p->rss_kb, rss, sizeof(rss));
        fmt_kb(p->vsize_kb, vsz, sizeof(vsz));
        fmt_bytes(p->io_rchar, rch, sizeof(rch));
        fmt_bytes(p->io_wchar, wch, sizeof(wch));
        fmt_rate(p->io_rate_bps, ior, sizeof(ior));

        int y = my + 1;
        char line[320];
        sb_bg(b, th->bg_panel);

        if (y < my + mh - 1) {
            sb_goto(b, y++, mx + 2); sb_fg(b, th->accent);
            snprintf(line, sizeof(line), "PID: %d   PPID: %d   UID: %u   State: %c   Nice: %d   Threads: %d   FDs: %d",
                     (int)p->pid, (int)p->ppid, (unsigned)p->uid, p->state, p->nice, p->threads, d->fd_count);
            sb_put_fit(b, line, iw, true);
        }
        if (y < my + mh - 1) {
            sb_goto(b, y++, mx + 2); sb_fg(b, th->fg);
            snprintf(line, sizeof(line), "CPU: %.1f%%   RSS: %s (%.2f%%)   VmSize: %s   I/O Rate: %s",
                     p->cpu_pct, rss, p->mem_pct, vsz, ior);
            sb_put_fit(b, line, iw, true);
        }
        if (y < my + mh - 1) {
            sb_goto(b, y++, mx + 2); sb_fg(b, th->fg_dim);
            snprintf(line, sizeof(line), "Cumulative I/O: read=%s  write=%s   Category: %s",
                     rch, wch,
                     p->cat == CAT_PROTECTED ? "CORE (protected)" :
                     p->cat == CAT_AUTO ? "AUTOMATION" :
                     p->cat == CAT_SYS ? "SYSTEM" : "APP");
            sb_put_fit(b, line, iw, true);
        }
        if (y < my + mh - 1) {
            sb_goto(b, y++, mx + 2); sb_fg(b, th->fg);
            snprintf(line, sizeof(line), "CWD: %s", d->cwd);
            sb_put_fit(b, line, iw, true);
        }
        if (y < my + mh - 1) {
            sb_goto(b, y++, mx + 2); sb_fg(b, th->fg);
            snprintf(line, sizeof(line), "EXE: %s", d->exe);
            sb_put_fit(b, line, iw, true);
        }
        if (y < my + mh - 1) {
            sb_goto(b, y++, mx + 2); sb_fg(b, th->accent2);
            sb_put_fit(b, "Command Line:", iw, true);
        }
        /* Wrap full_cmd across remaining lines */
        const char *cp = d->full_cmd;
        while (*cp && y < my + mh - 2) {
            sb_goto(b, y++, mx + 2);
            sb_fg(b, th->fg);
            int chunk = (int)strlen(cp);
            if (chunk > iw) chunk = iw;
            char seg[256];
            if (chunk >= (int)sizeof(seg)) chunk = (int)sizeof(seg) - 1;
            memcpy(seg, cp, (size_t)chunk);
            seg[chunk] = '\0';
            sb_put_fit(b, seg, iw, true);
            cp += chunk;
        }
        sb_goto(b, my + mh - 2, mx + 2);
        sb_fg(b, th->fg_dim);
        sb_put_fit(b, "[x] SIGTERM  [X] SIGKILL  [z/Z] Stop/Cont  [+/-] Nice  [Esc/Enter] Close", iw, true);
    } else if (app->modal == MODAL_LOG_VIEW) {
        draw_box(b, th, mx, my, mw, mh, app->log_title, true);
        int vis = mh - 3;
        int start = app->log_scroll;
        if (start > app->log_line_count - vis) start = app->log_line_count - vis;
        if (start < 0) start = 0;

        sb_bg(b, th->bg_panel);
        if (app->log_line_count == 0) {
            sb_goto(b, my + 1, mx + 2);
            sb_fg(b, th->fg_dim);
            sb_put_fit(b, "(no log file or empty log)", iw, true);
        } else {
            for (int i = 0; i < vis && start + i < app->log_line_count; i++) {
                const char *ln = app->log_lines[start + i];
                sb_goto(b, my + 1 + i, mx + 2);
                if (strcasestr(ln, "error") || strcasestr(ln, "fail") || strcasestr(ln, "exception"))
                    sb_fg(b, th->crit);
                else if (strcasestr(ln, "warn"))
                    sb_fg(b, th->warn);
                else
                    sb_fg(b, th->fg);
                sb_put_fit(b, ln, iw, true);
            }
        }
        sb_goto(b, my + mh - 2, mx + 2);
        sb_fg(b, th->fg_dim);
        sb_put_fit(b, "[↑/↓/j/k] Scroll   [r] Reload   [Esc/q] Close", iw, true);
    } else if (app->modal == MODAL_NOTIF_VIEW) {
        draw_box(b, th, mx, my, mw, mh, app->active_notif.source, true);
        int y = my + 1;
        sb_bg(b, th->bg_panel);
        sb_goto(b, y++, mx + 2); sb_fg(b, th->accent);
        sb_put_fit(b, app->active_notif.title, iw, true);

        char meta[128];
        snprintf(meta, sizeof(meta), "%s  |  priority=%s  category=%s",
                 app->active_notif.timestamp, app->active_notif.priority, app->active_notif.category);
        sb_goto(b, y++, mx + 2); sb_fg(b, th->fg_dim);
        sb_put_fit(b, meta, iw, true);
        y++;

        const char *p = app->active_notif.content;
        while (*p && y < my + mh - 2) {
            const char *nl = strchr(p, '\n');
            int len = nl ? (int)(nl - p) : (int)strlen(p);
            if (len > iw) len = iw;
            char seg[256];
            if (len >= (int)sizeof(seg)) len = (int)sizeof(seg) - 1;
            memcpy(seg, p, (size_t)len);
            seg[len] = '\0';
            sb_goto(b, y++, mx + 2);
            sb_fg(b, th->fg);
            sb_put_fit(b, seg, iw, true);
            if (nl && (nl - p) <= len) p = nl + 1;
            else p += len;
        }
        sb_goto(b, my + mh - 2, mx + 2);
        sb_fg(b, th->fg_dim);
        sb_put_fit(b, "[Esc / Enter / q] Close", iw, true);
    } else if (app->modal == MODAL_HELP) {
        draw_box(b, th, mx, my, mw, mh, "kimtop Keybindings & Controls", true);
        static const char *HELP[] = {
            "Navigation:   1-4 / Tab / Click Tab    Switch view (Tasks / Jobs / HW / Bridge)",
            "              ↑/↓, j/k, PgUp/PgDn, g/G Move cursor / Mouse wheel scrolls",
            "Tasks View:   /                        Live filter by name, cmdline, PID, or tag",
            "              s / S                    Cycle sort column / Reverse sort direction",
            "              t                        Toggle process tree view",
            "              Enter                    Open Process Inspector modal",
            "              x / X / F9               Send SIGTERM / SIGKILL (with confirm)",
            "              z / Z                    Send SIGSTOP (pause) / SIGCONT (resume)",
            "              + / -                    Renice (+1 lower prio / -1 higher prio)",
            "Jobs View:    p / r / x                Pause / Resume / Force-run automation",
            "              l / Enter                Tail latest automation log file",
            "Global:       w                        Toggle Android WakeLock (:48292)",
            "              c                        Cycle color theme (5 built-in themes)",
            "              Space                    Freeze/unfreeze live sampling",
            "              ? / F1   |   q / F10     Toggle Help   |   Quit kimtop"
        };
        int nhelp = (int)(sizeof(HELP) / sizeof(HELP[0]));
        sb_bg(b, th->bg_panel);
        for (int i = 0; i < nhelp && i < mh - 3; i++) {
            sb_goto(b, my + 1 + i, mx + 2);
            sb_fg(b, i % 2 == 0 ? th->fg : th->accent);
            sb_put_fit(b, HELP[i], iw, true);
        }
        sb_goto(b, my + mh - 2, mx + 2);
        sb_fg(b, th->fg_dim);
        sb_put_fit(b, "Press any key (Esc / ? / Enter) to close", iw, true);
    }
}

/* ---- Full Frame Render ---- */
void ui_render(app_t *app) {
    const theme_t *th = &KIMTOP_THEMES[app->theme_idx % KIMTOP_THEME_COUNT];

    /* Snapshot bridge state safely under mutex */
    bridge_status_t bs;
    job_entry_t     jobs[MAX_JOBS];
    int             job_count = 0;
    notif_entry_t   notifs[MAX_NOTIFS];
    int             notif_count = 0;
    bool            push_enabled = false;

    pthread_mutex_lock(&app->bridge.lock);
    bs = app->bridge.status;
    job_count = app->bridge.job_count;
    memcpy(jobs, app->bridge.jobs, (size_t)job_count * sizeof(job_entry_t));
    notif_count = app->bridge.notif_count;
    memcpy(notifs, app->bridge.notifs, (size_t)notif_count * sizeof(notif_entry_t));
    push_enabled = app->bridge.android_push_enabled;
    pthread_mutex_unlock(&app->bridge.lock);

    proc_match_jobs(&app->procs, jobs, job_count);

    sbuf_t b;
    sb_init(&b, 65536);

    /* Synchronized update begin + cursor home */
    sb_puts(&b, "\x1b[?2026h\x1b[H");
    render_header(&b, app, th, &bs);

    switch (app->view) {
        case VIEW_TASKS:
            render_tasks_view(&b, app, th, &bs);
            break;
        case VIEW_JOBS:
            render_jobs_view(&b, app, th, &bs, jobs, job_count);
            break;
        case VIEW_HARDWARE:
            render_hardware_view(&b, app, th, &bs);
            break;
        case VIEW_BRIDGE:
            render_bridge_view(&b, app, th, &bs, notifs, notif_count, push_enabled);
            break;
        default:
            break;
    }

    render_modal(&b, app, th);
    render_footer(&b, app, th);
    sb_reset(&b);
    sb_puts(&b, "\x1b[?2026l");

    /* Single flush write for zero flicker */
    size_t written = 0;
    while (written < b.len) {
        ssize_t n = write(STDOUT_FILENO, b.data + written, b.len - written);
        if (n <= 0) break;
        written += (size_t)n;
    }
    sb_free(&b);
}

/* ---- One-Shot CLI Snapshot (--once) ---- */
void ui_print_once(app_t *app) {
    const theme_t *th = &KIMTOP_THEMES[app->theme_idx % KIMTOP_THEME_COUNT];
    bridge_status_t bs;
    pthread_mutex_lock(&app->bridge.lock);
    bs = app->bridge.status;
    pthread_mutex_unlock(&app->bridge.lock);
    sys_batt_t bat = effective_battery(app, &bs);

    char mu[16], mt[16], su[16], st[16], du[16], dt[16], up[32];
    fmt_kb(app->hw.mem.used_kb, mu, sizeof(mu));
    fmt_kb(app->hw.mem.total_kb, mt, sizeof(mt));
    fmt_kb(app->hw.mem.swap_used_kb, su, sizeof(su));
    fmt_kb(app->hw.mem.swap_total_kb, st, sizeof(st));
    fmt_bytes(app->hw.disk_root.used_bytes, du, sizeof(du));
    fmt_bytes(app->hw.disk_root.total_bytes, dt, sizeof(dt));
    fmt_uptime(app->hw.boottime_sec, up, sizeof(up));

    printf("\x1b[1m\x1b[38;2;%u;%u;%umkimtop v%s\x1b[0m — %s (%s) | %s | Uptime %s\n",
           th->accent.r, th->accent.g, th->accent.b,
           KIMTOP_VERSION, app->hw.hostname, app->hw.kernel,
           bs.online ? "KimSystem" : app->hw.distro, up);
    if (app->hw.proc_stat_live) {
        printf("  CPU   : %.1f%% | %d cores | avg %d MHz | load %.2f %.2f %.2f | peak %.1f°C\n",
               app->hw.sys_cpu_pct, app->hw.core_count, app->hw.avg_freq_mhz,
               app->hw.loadavg[0], app->hw.loadavg[1], app->hw.loadavg[2], app->hw.cpu_max_temp);
    } else {
        printf("  CPU   : %.1f%% active | %d cores | avg %d MHz (max %d MHz) | peak %.1f°C\n",
               app->hw.proc_cpu_sum_pct, app->hw.core_count,
               app->hw.avg_freq_mhz, app->hw.max_freq_mhz, app->hw.cpu_max_temp);
    }
    if (app->hw.gpu.available) {
        printf("  GPU   : %s %.1f%% busy | %d/%d MHz | %.1f°C\n",
               app->hw.gpu.name, app->hw.gpu.busy_pct, app->hw.gpu.clock_mhz,
               app->hw.gpu.max_clock_mhz, app->hw.gpu.temp_c);
    }
    printf("  MEM   : %s / %s (%.1f%%) | Swap %s / %s (%.1f%%)\n",
           mu, mt, app->hw.mem.used_pct, su, st, app->hw.mem.swap_pct);
    printf("  DISK  : / %s / %s (%.1f%%)", du, dt, app->hw.disk_root.used_pct);
    if (app->hw.diskio_available) {
        char dr[16], dw[16];
        fmt_rate(app->hw.disk_read_bps, dr, sizeof(dr));
        fmt_rate(app->hw.disk_write_bps, dw, sizeof(dw));
        printf(" | I/O R:%s W:%s", dr, dw);
    }
    printf("\n");
    if (app->hw.net_available) {
        char rx_s[16], tx_s[16];
        fmt_rate(app->hw.net_rx_bps, rx_s, sizeof(rx_s));
        fmt_rate(app->hw.net_tx_bps, tx_s, sizeof(tx_s));
        printf("  NET   : ↓%s ↑%s (%d interfaces)\n", rx_s, tx_s, app->hw.net_iface_count);
    }
    if (bs.online) {
        printf("  HOST  : API ONLINE (v%s) | Batt %d%% (%s, %.1f°C) | WakeLock %s | Jobs %d | Unread %d\n",
               bs.version[0] ? bs.version : "?",
               bat.pct, bat.plugged, bat.temp_c,
               bs.wakelock ? "ON" : "OFF", bs.jobs_count, bs.unread_notifs);
    } else if (bat.valid) {
        printf("  POWER : Battery %d%% (%s / %s)\n", bat.pct, bat.status, bat.plugged);
    }
    printf("\n  Top Processes (%d total, %d threads):\n", app->procs.count, app->procs.total_threads);
    printf("  %6s %-6s %5s %7s %4s  %s\n", "PID", "TAG", "CPU%", "RSS", "THR", "COMMAND");
    int top = app->procs.view_count < 10 ? app->procs.view_count : 10;
    for (int i = 0; i < top; i++) {
        const proc_entry_t *pe = &app->procs.procs[app->procs.view_idx[i]];
        char rss[16];
        fmt_kb(pe->rss_kb, rss, sizeof(rss));
        const char *tag = (pe->cat == CAT_PROTECTED) ? "[CORE]" :
                          (pe->cat == CAT_AUTO) ? "[AUTO]" :
                          (pe->cat == CAT_SYS) ? "[SYS]" : "[APP]";
        printf("  %6d %-6s %5.1f %7s %4d  %.64s\n",
               (int)pe->pid, tag, pe->cpu_pct, rss, pe->threads, pe->cmdline);
    }
}

/* ---- Machine-Readable JSON Snapshot (--json) ---- */
static void print_json_str(const char *s) {
    putchar('"');
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"') fputs("\\\"", stdout);
        else if (c == '\\') fputs("\\\\", stdout);
        else if (c == '\n') fputs("\\n", stdout);
        else if (c == '\r') fputs("\\r", stdout);
        else if (c == '\t') fputs("\\t", stdout);
        else if (c < 0x20) printf("\\u%04x", c);
        else putchar((int)c);
    }
    putchar('"');
}

void ui_print_json(app_t *app) {
    bridge_status_t bs;
    pthread_mutex_lock(&app->bridge.lock);
    bs = app->bridge.status;
    pthread_mutex_unlock(&app->bridge.lock);
    sys_batt_t bat = effective_battery(app, &bs);

    printf("{\n");
    printf("  \"version\": \"%s\",\n", KIMTOP_VERSION);
    printf("  \"platform\": \"%s\",\n", bs.online ? "kimsystem-proot" : "linux-native");
    printf("  \"distro\": "); print_json_str(app->hw.distro); printf(",\n");
    printf("  \"kernel\": "); print_json_str(app->hw.kernel); printf(",\n");
    printf("  \"boottime_sec\": %.2f,\n", app->hw.boottime_sec);
    printf("  \"cpu\": {\n");
    printf("    \"model\": "); print_json_str(app->hw.cpu_model); printf(",\n");
    printf("    \"cores\": %d,\n", app->hw.core_count);
    printf("    \"proc_stat_live\": %s,\n", app->hw.proc_stat_live ? "true" : "false");
    printf("    \"sys_pct\": %.2f,\n", app->hw.sys_cpu_pct);
    printf("    \"active_pct\": %.2f,\n", app->hw.proc_cpu_sum_pct);
    printf("    \"loadavg\": [%.2f, %.2f, %.2f],\n",
           app->hw.loadavg[0], app->hw.loadavg[1], app->hw.loadavg[2]);
    printf("    \"avg_mhz\": %d,\n", app->hw.avg_freq_mhz);
    printf("    \"max_temp_c\": %.1f,\n", app->hw.cpu_max_temp);
    printf("    \"core_mhz\": [");
    for (int i = 0; i < app->hw.core_count; i++) {
        printf("%s%d", i ? ", " : "", app->hw.cores[i].cur_khz / 1000);
    }
    printf("]\n  },\n");
    printf("  \"gpu\": {\n");
    printf("    \"available\": %s,\n", app->hw.gpu.available ? "true" : "false");
    printf("    \"name\": "); print_json_str(app->hw.gpu.name); printf(",\n");
    printf("    \"busy_pct\": %.1f,\n", app->hw.gpu.busy_pct);
    printf("    \"clock_mhz\": %d,\n", app->hw.gpu.clock_mhz);
    printf("    \"max_clock_mhz\": %d,\n", app->hw.gpu.max_clock_mhz);
    printf("    \"temp_c\": %.1f\n", app->hw.gpu.temp_c);
    printf("  },\n");
    printf("  \"memory\": {\n");
    printf("    \"total_kb\": %llu,\n", (unsigned long long)app->hw.mem.total_kb);
    printf("    \"used_kb\": %llu,\n", (unsigned long long)app->hw.mem.used_kb);
    printf("    \"avail_kb\": %llu,\n", (unsigned long long)app->hw.mem.avail_kb);
    printf("    \"used_pct\": %.1f,\n", app->hw.mem.used_pct);
    printf("    \"swap_total_kb\": %llu,\n", (unsigned long long)app->hw.mem.swap_total_kb);
    printf("    \"swap_used_kb\": %llu\n", (unsigned long long)app->hw.mem.swap_used_kb);
    printf("  },\n");
    printf("  \"storage\": {\n");
    printf("    \"root_used_bytes\": %llu,\n", (unsigned long long)app->hw.disk_root.used_bytes);
    printf("    \"root_total_bytes\": %llu,\n", (unsigned long long)app->hw.disk_root.total_bytes);
    printf("    \"root_used_pct\": %.1f,\n", app->hw.disk_root.used_pct);
    printf("    \"diskio_available\": %s,\n", app->hw.diskio_available ? "true" : "false");
    printf("    \"read_bps\": %.1f,\n", app->hw.disk_read_bps);
    printf("    \"write_bps\": %.1f\n", app->hw.disk_write_bps);
    printf("  },\n");
    printf("  \"network\": {\n");
    printf("    \"available\": %s,\n", app->hw.net_available ? "true" : "false");
    printf("    \"rx_bps\": %.1f,\n", app->hw.net_rx_bps);
    printf("    \"tx_bps\": %.1f,\n", app->hw.net_tx_bps);
    printf("    \"interfaces\": %d\n", app->hw.net_iface_count);
    printf("  },\n");
    printf("  \"battery\": {\n");
    printf("    \"available\": %s,\n", bat.valid ? "true" : "false");
    printf("    \"pct\": %d,\n", bat.pct);
    printf("    \"temp_c\": %.1f,\n", bat.temp_c);
    printf("    \"status\": "); print_json_str(bat.status); printf(",\n");
    printf("    \"source\": \"%s\"\n", !bat.valid ? "none" : (bat.from_sysfs ? "sysfs" : "kimsystem"));
    printf("  },\n");
    printf("  \"bridge\": {\n");
    printf("    \"online\": %s,\n", bs.online ? "true" : "false");
    printf("    \"version\": "); print_json_str(bs.version); printf(",\n");
    printf("    \"wakelock\": %s,\n", bs.wakelock ? "true" : "false");
    printf("    \"jobs_count\": %d,\n", bs.jobs_count);
    printf("    \"unread_notifications\": %d\n", bs.unread_notifs);
    printf("  },\n");
    printf("  \"processes_total\": %d,\n", app->procs.count);
    printf("  \"top_processes\": [\n");
    int top = app->procs.view_count < 15 ? app->procs.view_count : 15;
    for (int i = 0; i < top; i++) {
        const proc_entry_t *pe = &app->procs.procs[app->procs.view_idx[i]];
        printf("    {\"pid\": %d, \"comm\": ", (int)pe->pid);
        print_json_str(pe->comm);
        printf(", \"cpu_pct\": %.1f, \"rss_kb\": %llu, \"threads\": %d, \"cmdline\": ",
               pe->cpu_pct, (unsigned long long)pe->rss_kb, pe->threads);
        print_json_str(pe->cmdline);
        printf("}%s\n", (i + 1 < top) ? "," : "");
    }
    printf("  ]\n}\n");
}
