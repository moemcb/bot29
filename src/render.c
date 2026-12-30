/*
 * render.c - ANSI HUD drawing for the BOT-29 Telemetry Kit (0.2.0 redesign).
 *
 * Implements design/SPEC.md:
 *   - 4 responsive layouts: S (80x22), M (100x28), L (120x36), XL (160x40, 3-col)
 *   - Eighth-block horizontal bars on a thin '─' track, spaced so full-height
 *     bars never fuse into staircases; lower-half bars when rows must be adjacent;
 *     vertical core meters at S (80x22).
 *   - CPU, RAM and Network RX/TX history graphs (600-sample ring buffer).
 *   - 17-role colour palette with truecolor, 256-colour, 16-colour and ASCII
 *     fallbacks. Red (ROLE_CRIT) is reserved for real alerts at every depth.
 *
 * Only plain ANSI/VT100 escape sequences are used. No curses.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "render.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int g_depth = DEPTH_TRUECOLOR;

/* Default lite theme: blueprint palette (SPEC section 4). */
const Theme THEME_LITE = {
    "blueprint",
    {
        "",                    /* ROLE_BG     #03060b */
        "38;2;31;95;191",      /* ROLE_FRAME  #1f5fbf */
        "38;2;57;217;255",     /* ROLE_CORNER #39d9ff */
        "38;2;57;217;255",     /* ROLE_HEADER #39d9ff */
        "38;2;138;163;187",    /* ROLE_LABEL  #8aa3bb */
        "38;2;237;246;255",    /* ROLE_VALUE  #edf6ff */
        "38;2;95;122;148",     /* ROLE_MUTED  #5f7a94 */
        "38;2;57;217;255",     /* ROLE_BAR    #39d9ff */
        "38;2;8;124;255",      /* ROLE_BAR2   #087cff */
        "38;2;29;58;92",       /* ROLE_TRACK  #1d3a5c */
        "38;2;255;176;32",     /* ROLE_WARN   #ffb020 */
        "38;2;255;51;68",      /* ROLE_CRIT   #ff3344 */
        "38;2;0;255;145",      /* ROLE_OK     #00ff91 */
        "38;2;47;180;230",     /* ROLE_SPARK  #2fb4e6 */
        "38;2;8;124;255",      /* ROLE_SPARK2 #087cff */
        "38;2;255;255;255",    /* ROLE_HI     #ffffff */
        "38;2;159;238;255"     /* ROLE_PEAK   #9feeff */
    },
    "48;2;3;6;11",
    0,
    /* 256 colours (SPEC section 4, blueprint) */
    {
        "",
        "38;5;25",    /* frame  */
        "38;5;81",    /* corner */
        "38;5;81",    /* header */
        "38;5;109",   /* label  */
        "38;5;255",   /* value  */
        "38;5;66",    /* muted  */
        "38;5;81",    /* bar    */
        "38;5;33",    /* bar2   */
        "38;5;237",   /* track  */
        "38;5;214",   /* warn   */
        "38;5;203",   /* crit   */
        "38;5;48",    /* ok     */
        "38;5;38",    /* spark  */
        "38;5;33",    /* spark2 */
        "38;5;231",   /* hi     */
        "38;5;159"    /* peak   */
    },
    "48;5;232",
    /* 16 colours (SPEC section 4, blueprint; red 91 ONLY for crit) */
    {
        "",
        "34",   /* frame  */
        "96",   /* corner */
        "96",   /* header */
        "37",   /* label  */
        "97",   /* value  */
        "90",   /* muted  */
        "36",   /* bar    */
        "94",   /* bar2   */
        "90",   /* track  */
        "93",   /* warn   */
        "91",   /* crit   */
        "92",   /* ok     */
        "36",   /* spark  */
        "94",   /* spark2 */
        "97",   /* hi     */
        "96"    /* peak   */
    },
    "40"
};

/* ------------------------------------------------------------ glyphs (UTF-8) */

#define G_TL    "\xe2\x94\x8f"  /* ┏ U+250F */
#define G_TR    "\xe2\x94\x93"  /* ┓ U+2513 */
#define G_BL    "\xe2\x94\x97"  /* ┗ U+2517 */
#define G_BR    "\xe2\x94\x9b"  /* ┛ U+251B */
#define G_H     "\xe2\x94\x81"  /* ━ U+2501 */
#define G_V     "\xe2\x94\x83"  /* ┃ U+2503 */
#define G_THIN  "\xe2\x94\x80"  /* ─ U+2500 */
#define G_DOT   "\xe2\x97\x8f"  /* ● U+25CF */
#define G_RX    "\xe2\x96\xbc"  /* ▼ U+25BC */
#define G_TX    "\xe2\x96\xb2"  /* ▲ U+25B2 */
#define G_WARN  "\xe2\x96\xb2"  /* ▲ U+25B2 */
#define G_SEP   "\xc2\xb7"      /* · U+00B7 */
#define G_DEG   "\xc2\xb0"      /* ° U+00B0 */
#define G_SUM   "\xce\xa3"      /* Σ U+03A3 */
#define G_NDASH "\xe2\x80\x93"  /* – U+2013 */
#define G_LOW   "\xe2\x96\x84"  /* ▄ U+2584 */
#define G_QUAD  "\xe2\x96\x96"  /* ▖ U+2596 */

static const char *const E8[9] = {
    " ",
    "\xe2\x96\x8f", "\xe2\x96\x8e", "\xe2\x96\x8d", "\xe2\x96\x8c",
    "\xe2\x96\x8b", "\xe2\x96\x8a", "\xe2\x96\x89", "\xe2\x96\x88"
};

static const char *const SP8[8] = {
    "\xe2\x96\x81", "\xe2\x96\x82", "\xe2\x96\x83", "\xe2\x96\x84",
    "\xe2\x96\x85", "\xe2\x96\x86", "\xe2\x96\x87", "\xe2\x96\x88"
};

/* ------------------------------------------------------------ helpers */

static double clamp01(double v)
{
    return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
}

/* Count UTF-8 codepoints (display columns for our BMP single-width glyph set). */
static int utf8_cols(const char *s)
{
    int n = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        if (*p < 0x80) p += 1;
        else if ((*p & 0xe0) == 0xc0 && p[1]) p += 2;
        else if ((*p & 0xf0) == 0xe0 && p[1] && p[2]) p += 3;
        else p += 1;
        n++;
    }
    return n;
}

enum { KIND_CPU = 0, KIND_MEM, KIND_SWAP, KIND_DISK, KIND_TEMP };
enum { LV_NORMAL = 0, LV_WARN, LV_CRIT };

static int metric_level(int kind, double v)
{
    double warn = 75.0, crit = 90.0;
    switch (kind) {
    case KIND_CPU:  warn = WARN_CPU_PCT;  crit = ALERT_CPU_PCT;  break;
    case KIND_MEM:  warn = WARN_MEM_PCT;  crit = ALERT_MEM_PCT;  break;
    case KIND_SWAP: warn = WARN_SWAP_PCT; crit = ALERT_SWAP_PCT; break;
    case KIND_DISK: warn = WARN_DISK_PCT; crit = ALERT_DISK_PCT; break;
    case KIND_TEMP: warn = WARN_TEMP_C;   crit = ALERT_TEMP_C;   break;
    default: break;
    }
    if (v >= crit) return LV_CRIT;
    if (v >= warn) return LV_WARN;
    return LV_NORMAL;
}

static int level_role(int lv, int normal_role)
{
    if (lv == LV_CRIT) return ROLE_CRIT;
    if (lv == LV_WARN) return ROLE_WARN;
    return normal_role;
}

/* ------------------------------------------------------------ history */

void history_init(History *H)
{
    memset(H, 0, sizeof *H);
}

void history_push(History *H, const Snapshot *s)
{
    int idx = H->head;
    H->cpu[idx]  = s->cpu_total_pct;
    H->mem[idx]  = s->mem_pct;
    H->rx[idx]   = s->rx_rate_total;
    H->tx[idx]   = s->tx_rate_total;
    H->temp[idx] = s->ntemps > 0 ? s->temps[0].celsius : 0.0;
    H->head = (H->head + 1) % HIST_N;
    if (H->count < HIST_N)
        H->count++;
}

void history_seed_demo(History *H, double t, double step)
{
    int k;
    history_init(H);
    if (step <= 0.0) step = 1.0;
    for (k = 0; k < HIST_N; k++) {
        double u = t - (double)(HIST_N - 1 - k) * step;
        H->cpu[k]  = demo_cpu_total(u);
        H->mem[k]  = demo_mem_pct(u);
        H->rx[k]   = demo_net_rx_total(u);
        H->tx[k]   = demo_net_tx_total(u);
        H->temp[k] = demo_temp0(u);
    }
    H->count = HIST_N;
    H->head = 0;
}

/* Extract the most recent 'want' samples (oldest first) from ring 'ring' into 'dst'.
 * Returns number of samples written (0..want). */
static int hist_tail(const History *H, const double *ring, int want, double *dst)
{
    int n, i, start;
    if (H == NULL || H->count <= 0 || want <= 0)
        return 0;
    n = H->count < want ? H->count : want;
    start = (H->head - n + HIST_N) % HIST_N;
    for (i = 0; i < n; i++)
        dst[i] = ring[(start + i) % HIST_N];
    return n;
}

static void resample(const double *vals, int n, double *out, int w, int use_max)
{
    int i;
    if (w <= 0) return;
    if (n <= 0) {
        for (i = 0; i < w; i++) out[i] = 0.0;
        return;
    }
    if (n == w) {
        for (i = 0; i < w; i++) out[i] = vals[i];
        return;
    }
    if (n < w) {
        for (i = 0; i < w; i++) {
            int idx = (i * n) / w;
            if (idx >= n) idx = n - 1;
            out[i] = vals[idx];
        }
        return;
    }
    for (i = 0; i < w; i++) {
        int a = (i * n) / w;
        int b = ((i + 1) * n) / w;
        int j;
        if (b <= a) b = a + 1;
        if (b > n) b = n;
        if (use_max) {
            double mx = vals[a];
            for (j = a + 1; j < b; j++)
                if (vals[j] > mx) mx = vals[j];
            out[i] = mx;
        } else {
            double sum = 0.0;
            for (j = a; j < b; j++) sum += vals[j];
            out[i] = sum / (double)(b - a);
        }
    }
}

static int cpu_graph_max(const double *vals, int n)
{
    double peak = 0.0;
    int i, m = 50;
    for (i = 0; i < n; i++)
        if (vals[i] > peak) peak = vals[i];
    while (m < 100 && peak * 1.15 > (double)m)
        m += 10;
    return m;
}

static double nice_rate_max(double v)
{
    static const double steps[] = { 1, 2, 5, 10, 20, 50, 100, 200, 500, 1000 };
    double mib = v / 1048576.0;
    size_t i;
    for (i = 0; i < sizeof steps / sizeof steps[0]; i++) {
        if (mib <= steps[i])
            return steps[i] * 1048576.0;
    }
    return mib * 1048576.0;
}

/* ------------------------------------------------------------ grid */

static void cell_set(Cell *c, const char *utf8, size_t n, int role, int bold)
{
    size_t i;
    for (i = 0; i < 3; i++)
        c->ch[i] = (i < n) ? utf8[i] : '\0';
    c->ch[3] = '\0';
    c->fg = (unsigned char)role;
    c->bold = (unsigned char)(bold ? 1 : 0);
}

void grid_init(Grid *g, int w, int h, int role)
{
    int x, y;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (w > GRID_MAX_W) w = GRID_MAX_W;
    if (h > GRID_MAX_H) h = GRID_MAX_H;
    g->w = w;
    g->h = h;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++)
            cell_set(&g->cells[y][x], " ", 1, role, 0);
}

/* Write a UTF-8 string into the grid at (x, y). Returns columns written. */
int grid_puts_n(Grid *g, int x, int y, const char *utf8, int role, int bold, int maxw)
{
    const unsigned char *p = (const unsigned char *)utf8;
    int col = 0;
    if (y < 0 || y >= g->h || utf8 == NULL)
        return 0;
    while (*p != '\0') {
        size_t n = 1;
        if (*p < 0x80) n = 1;
        else if ((*p & 0xe0) == 0xc0 && p[1] != '\0') n = 2;
        else if ((*p & 0xf0) == 0xe0 && p[1] != '\0' && p[2] != '\0') n = 3;
        else { p++; continue; }
        if (maxw > 0 && col >= maxw)
            break;
        if (x + col >= 0 && x + col < g->w)
            cell_set(&g->cells[y][x + col], (const char *)p, n, role, bold);
        p += n;
        col++;
    }
    return col;
}

void grid_puts(Grid *g, int x, int y, const char *utf8, int role, int bold, int maxw)
{
    (void)grid_puts_n(g, x, y, utf8, role, bold, maxw);
}

/* HUD panel frame: heavy corners (corner token), heavy top/sides, thin bottom. */
void grid_frame(Grid *g, int x, int y, int w, int h, const char *title, const char *meta)
{
    int i, j;
    if (w < 2 || h < 2)
        return;
    grid_puts(g, x, y, G_TL, ROLE_CORNER, 0, 1);
    grid_puts(g, x + w - 1, y, G_TR, ROLE_CORNER, 0, 1);
    grid_puts(g, x, y + h - 1, G_BL, ROLE_CORNER, 0, 1);
    grid_puts(g, x + w - 1, y + h - 1, G_BR, ROLE_CORNER, 0, 1);
    for (i = 1; i < w - 1; i++) {
        grid_puts(g, x + i, y, G_H, ROLE_FRAME, 0, 1);
        grid_puts(g, x + i, y + h - 1, G_THIN, ROLE_FRAME, 0, 1);
    }
    for (j = 1; j < h - 1; j++) {
        grid_puts(g, x, y + j, G_V, ROLE_FRAME, 0, 1);
        grid_puts(g, x + w - 1, y + j, G_V, ROLE_FRAME, 0, 1);
    }
    if (title != NULL && title[0] != '\0' && w > 6) {
        char buf[64];
        snprintf(buf, sizeof buf, " %s ", title);
        grid_puts(g, x + 2, y, G_H, ROLE_FRAME, 0, 1);
        grid_puts(g, x + 3, y, buf, ROLE_HEADER, 1, w - 6);
    }
    if (meta != NULL && meta[0] != '\0' && w > 12) {
        char buf[64];
        int mlen, mx;
        snprintf(buf, sizeof buf, " %s ", meta);
        mlen = utf8_cols(buf);
        mx = x + w - 3 - mlen;
        if (mx > x + 4) {
            grid_puts(g, mx, y, G_H, ROLE_FRAME, 0, 1);
            grid_puts(g, mx + 1, y, buf, ROLE_LABEL, 0, mlen);
        }
    }
}

/* ------------------------------------------------------------ formatting */

void fmt_bytes(char *buf, size_t cap, double bytes)
{
    static const char *const unit[6] = { "B", "KiB", "MiB", "GiB", "TiB", "PiB" };
    int u = 0;
    if (bytes < 0.0) bytes = 0.0;
    while (bytes >= 1024.0 && u < 5) {
        bytes /= 1024.0;
        u++;
    }
    if (u == 0)
        snprintf(buf, cap, "%.0f %s", bytes, unit[u]);
    else if (bytes < 10.0)
        snprintf(buf, cap, "%.2f %s", bytes, unit[u]);
    else if (bytes < 100.0)
        snprintf(buf, cap, "%.1f %s", bytes, unit[u]);
    else
        snprintf(buf, cap, "%.0f %s", bytes, unit[u]);
}

static void fmt_bytes_nospace(char *buf, size_t cap, double bytes)
{
    char tmp[32];
    size_t i = 0, o = 0;
    fmt_bytes(tmp, sizeof tmp, bytes);
    while (tmp[i] != '\0' && o + 1 < cap) {
        if (tmp[i] != ' ')
            buf[o++] = tmp[i];
        i++;
    }
    buf[o] = '\0';
}

void fmt_rate(char *buf, size_t cap, double bps)
{
    char tmp[32];
    fmt_bytes(tmp, sizeof tmp, bps);
    snprintf(buf, cap, "%.28s/s", tmp);
}

static void fmt_rate_nospace(char *buf, size_t cap, double bps)
{
    char tmp[32];
    fmt_bytes_nospace(tmp, sizeof tmp, bps);
    snprintf(buf, cap, "%.28s/s", tmp);
}

void fmt_uptime(char *buf, size_t cap, double secs)
{
    unsigned long long s = secs > 0.0 ? (unsigned long long)secs : 0ULL;
    unsigned long long d = s / 86400ULL;
    unsigned int h = (unsigned int)((s % 86400ULL) / 3600ULL);
    unsigned int m = (unsigned int)((s % 3600ULL) / 60ULL);
    snprintf(buf, cap, "%llud %02u:%02u", d, h, m);
}

/* ------------------------------------------------------------ widgets */

void grid_draw_bar(Grid *g, int x, int y, int width, double frac, int role_fill)
{
    int i, e, full, part;
    if (width <= 0) return;
    frac = clamp01(frac);
    e = (int)(frac * (double)width * 8.0 + 0.5);
    full = e / 8;
    part = e % 8;
    for (i = 0; i < width; i++) {
        if (i < full)
            grid_puts(g, x + i, y, E8[8], role_fill, 0, 1);
        else if (i == full && part > 0)
            grid_puts(g, x + i, y, E8[part], role_fill, 0, 1);
        else
            grid_puts(g, x + i, y, G_THIN, ROLE_TRACK, 0, 1);
    }
}

/* Lower-half bar (adjacent rows only): ▄ fill, ▖ half partial, ─ track. */
static void draw_thin_bar(Grid *g, int x, int y, int width, double frac, int role_fill)
{
    int i, halves, full, part;
    if (width <= 0) return;
    frac = clamp01(frac);
    halves = (int)(frac * (double)width * 2.0 + 0.5);
    full = halves / 2;
    part = halves % 2;
    for (i = 0; i < width; i++) {
        if (i < full)
            grid_puts(g, x + i, y, G_LOW, role_fill, 0, 1);
        else if (i == full && part > 0)
            grid_puts(g, x + i, y, G_QUAD, role_fill, 0, 1);
        else
            grid_puts(g, x + i, y, G_THIN, ROLE_TRACK, 0, 1);
    }
}

static void draw_flag(Grid *g, int x, int y, int lv)
{
    if (lv == LV_WARN)
        grid_puts(g, x, y, G_WARN, ROLE_WARN, 1, 1);
    else if (lv == LV_CRIT)
        grid_puts(g, x, y, G_WARN G_WARN, ROLE_CRIT, 1, 2);
}

/* Standard horizontal meter: <label> <bar> <value> <flag>. */
static int draw_hmeter(Grid *g, int x, int y, const char *label, int lw, int bw,
                       const char *val_s, double frac, int kind, double metric,
                       int vw, int label_role, int bar_role)
{
    int lv = metric_level(kind, metric);
    int b_role = level_role(lv, bar_role);
    int l_role = (lv != LV_NORMAL && label_role == ROLE_VALUE) ? level_role(lv, label_role) : label_role;
    int v_role = level_role(lv, ROLE_VALUE);
    int vx, vlen;

    grid_puts(g, x, y, label, l_role, label_role == ROLE_VALUE ? 1 : 0, lw);
    if (bw > 0)
        grid_draw_bar(g, x + lw + 1, y, bw, frac, b_role);
    vx = x + lw + 1 + (bw > 0 ? bw : 0) + 1;
    vlen = utf8_cols(val_s);
    grid_puts(g, vx + (vw > vlen ? vw - vlen : 0), y, val_s, v_role, lv != LV_NORMAL ? 1 : 0, vw);
    draw_flag(g, vx + vw + 1, y, lv);
    return lv;
}

/* One-row sparkline. */
static void draw_spark(Grid *g, int x, int y, const double *vals, int n,
                       double vmin, double vmax, int role)
{
    double rng = (vmax - vmin);
    int i;
    if (rng <= 0.0) rng = 1.0;
    for (i = 0; i < n; i++) {
        double f = clamp01((vals[i] - vmin) / rng);
        int k = (int)(f * 7.0 + 0.5);
        if (k < 0) k = 0;
        if (k > 7) k = 7;
        grid_puts(g, x + i, y, SP8[k], role, 0, 1);
    }
}

/* Multi-row column graph with baseline and bright crest. kind < 0 disables alert colouring. */
static void draw_graph(Grid *g, int x, int y, int w, int rows, const double *vals,
                       double vmin, double vmax, int role, int kind)
{
    double rng = (vmax - vmin);
    int i, rr;
    if (w <= 0 || rows <= 0) return;
    if (rng <= 0.0) rng = 1.0;
    for (i = 0; i < w; i++) {
        double f = clamp01((vals[i] - vmin) / rng);
        int e = (int)(f * (double)(rows * 8) + 0.5);
        int top, role_i = role;
        if (e == 0 && f > 0.0) e = 1;
        top = e > 0 ? (e - 1) / 8 : -1;
        if (kind >= 0) {
            int lv = metric_level(kind, vals[i]);
            if (lv != LV_NORMAL)
                role_i = level_role(lv, role);
        }
        for (rr = 0; rr < rows; rr++) {
            int yy = y + rows - 1 - rr;
            int ce = e - rr * 8;
            int col = role_i;
            if (ce < 0) ce = 0;
            if (ce > 8) ce = 8;
            if (rr == 0 && ce == 0) {
                grid_puts(g, x + i, yy, SP8[0], ROLE_TRACK, 0, 1);
                continue;
            }
            if (ce == 0)
                continue;
            if (rr == top && ce < 8 && role_i == role)
                col = ROLE_PEAK;
            grid_puts(g, x + i, yy, ce == 8 ? E8[8] : SP8[ce - 1], col, 0, 1);
        }
    }
}

/* Vertical core meters (layout S, 80x22). */
static void draw_vbars(Grid *g, int x, int y, int rows, const double *vals,
                       int n, int colw, int gap)
{
    int i, rr, k;
    for (i = 0; i < n; i++) {
        int cx = x + i * (colw + gap);
        double v = vals[i];
        int lv = metric_level(KIND_CPU, v);
        int role = level_role(lv, ROLE_BAR2);
        int e = (int)(clamp01(v / 100.0) * (double)(rows * 8) + 0.5);
        char lab[16], vs[20];
        int lx, vx, lcols, vcols;

        for (rr = 0; rr < rows; rr++) {
            int yy = y + rows - 1 - rr;
            int ce = e - rr * 8;
            if (ce < 0) ce = 0;
            if (ce > 8) ce = 8;
            if (ce == 0) continue;
            for (k = 0; k < colw; k++)
                grid_puts(g, cx + k, yy, ce == 8 ? E8[8] : SP8[ce - 1], role, 0, 1);
        }
        snprintf(lab, sizeof lab, "C%d", i);
        lcols = utf8_cols(lab);
        lx = cx + (colw - lcols) / 2;
        grid_puts(g, lx, y + rows, lab, ROLE_LABEL, 0, colw + 1);

        if (lv == LV_WARN)
            snprintf(vs, sizeof vs, "%d" G_WARN, (int)(v + 0.5));
        else if (lv == LV_CRIT)
            snprintf(vs, sizeof vs, "%d!", (int)(v + 0.5));
        else
            snprintf(vs, sizeof vs, "%d", (int)(v + 0.5));
        vcols = utf8_cols(vs);
        vx = cx + (colw - vcols) / 2;
        grid_puts(g, vx, y + rows + 1, vs, level_role(lv, ROLE_VALUE), 0, colw + 2);
    }
}

/* ------------------------------------------------------------ banner & footer */

static void upper_copy(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    if (cap == 0) return;
    if (src != NULL) {
        for (; src[i] != '\0' && i + 1 < cap; i++)
            dst[i] = (char)toupper((unsigned char)src[i]);
    }
    dst[i] = '\0';
}

static void draw_banner(Grid *g, const Snapshot *s, const RenderOpts *opts)
{
    int w = g->w;
    int x, cx, bx, bw, badge_start;
    char up[32], load_s[48], clk[32];
    char theme_u[32], mode_s[32];
    time_t tt = (time_t)s->clock_s;
    struct tm tmv;

    struct { const char *lab; const char *val; int bold_val; } items[4];
    int nitems = 0, i;
    struct { const char *txt; int role; } badges[4];
    int nbadges = 0;

    grid_puts(g, 0, 0, G_TL, ROLE_CORNER, 0, 1);
    grid_puts(g, w - 1, 0, G_TR, ROLE_CORNER, 0, 1);
    grid_puts(g, 0, 1, G_BL, ROLE_CORNER, 0, 1);
    grid_puts(g, w - 1, 1, G_BR, ROLE_CORNER, 0, 1);
    for (x = 1; x < w - 1; x++) {
        grid_puts(g, x, 0, G_H, ROLE_FRAME, 0, 1);
        grid_puts(g, x, 1, G_THIN, ROLE_FRAME, 0, 1);
    }

    /* Brand block */
    grid_puts(g, 2, 0, G_H " ", ROLE_FRAME, 0, 2);
    grid_puts(g, 4, 0, "BOT-29", ROLE_HI, 1, 6);
    grid_puts(g, 10, 0, " ", ROLE_FRAME, 0, 1);
    grid_puts(g, 11, 0, "TELEMETRY", ROLE_HEADER, 1, 9);
    grid_puts(g, 20, 0, " ", ROLE_FRAME, 0, 1);
    cx = 21;

    /* Items */
    fmt_uptime(up, sizeof up, s->uptime_s);
    items[nitems].lab = "HOST "; items[nitems].val = s->host; items[nitems].bold_val = 1; nitems++;
    items[nitems].lab = "UP ";   items[nitems].val = up;      items[nitems].bold_val = 0; nitems++;
    if (w >= 100) {
        snprintf(load_s, sizeof load_s, "%.2f %.2f %.2f", s->load[0], s->load[1], s->load[2]);
        items[nitems].lab = "LOAD "; items[nitems].val = load_s; items[nitems].bold_val = 0; nitems++;
    }
    if (gmtime_r(&tt, &tmv) != NULL) {
        if (w >= 90)
            strftime(clk, sizeof clk, "%H:%M:%S UTC", &tmv);
        else
            strftime(clk, sizeof clk, "%H:%M:%S", &tmv);
        items[nitems].lab = ""; items[nitems].val = clk; items[nitems].bold_val = 0; nitems++;
    }

    /* Badges */
    upper_copy(theme_u, sizeof theme_u, (opts && opts->theme_name) ? opts->theme_name : "blueprint");
    badges[nbadges].txt = theme_u; badges[nbadges].role = ROLE_HEADER; nbadges++;
    if (w >= 100) {
        double iv = opts ? opts->interval : 1.0;
        if (opts && opts->low_power)
            snprintf(mode_s, sizeof mode_s, "LOW POWER %.1fs", iv);
        else
            snprintf(mode_s, sizeof mode_s, "LIVE %.1fs", iv);
        badges[nbadges].txt = mode_s; badges[nbadges].role = ROLE_LABEL; nbadges++;
    }
    if (g_depth == DEPTH_256) {
        badges[nbadges].txt = "256 COL"; badges[nbadges].role = ROLE_LABEL; nbadges++;
    } else if (g_depth == DEPTH_16) {
        badges[nbadges].txt = "16 COL"; badges[nbadges].role = ROLE_LABEL; nbadges++;
    }
    if (s->demo) {
        badges[nbadges].txt = "DEMO"; badges[nbadges].role = ROLE_PEAK; nbadges++;
    }

    bw = 2;
    for (i = 0; i < nbadges; i++)
        bw += utf8_cols(badges[i].txt) + (i > 0 ? 3 : 0);
    badge_start = w - 2 - bw;
    if (badge_start < cx + 1) badge_start = cx + 1;

    for (i = 0; i < nitems; i++) {
        int need = 4 + utf8_cols(items[i].lab) + utf8_cols(items[i].val);
        if (cx + need > badge_start - 1)
            break;
        grid_puts(g, cx, 0, " " G_H G_H " ", ROLE_FRAME, 0, 4);
        cx += 4;
        if (items[i].lab[0] != '\0')
            cx += grid_puts_n(g, cx, 0, items[i].lab, ROLE_LABEL, 0, badge_start - cx);
        cx += grid_puts_n(g, cx, 0, items[i].val, ROLE_VALUE, items[i].bold_val, badge_start - cx);
    }
    for (x = cx; x < badge_start; x++)
        grid_puts(g, x, 0, G_H, ROLE_FRAME, 0, 1);

    bx = badge_start;
    grid_puts(g, bx++, 0, " ", ROLE_FRAME, 0, 1);
    for (i = 0; i < nbadges; i++) {
        if (i > 0) {
            grid_puts(g, bx, 0, " " G_SEP " ", ROLE_MUTED, 0, 3);
            bx += 3;
        }
        bx += grid_puts_n(g, bx, 0, badges[i].txt, badges[i].role, 1, w - 2 - bx);
    }
    if (bx < w - 1)
        grid_puts(g, bx, 0, " ", ROLE_FRAME, 0, 1);
}

static void status_counts(const Snapshot *s, int *warn_out, int *crit_out)
{
    int warn = 0, crit = 0, i, lv;
    lv = metric_level(KIND_CPU, s->cpu_total_pct);
    if (lv == LV_WARN) warn++; else if (lv == LV_CRIT) crit++;
    lv = metric_level(KIND_MEM, s->mem_pct);
    if (lv == LV_WARN) warn++; else if (lv == LV_CRIT) crit++;
    if (s->swap_total > 0) {
        lv = metric_level(KIND_SWAP, s->swap_pct);
        if (lv == LV_WARN) warn++; else if (lv == LV_CRIT) crit++;
    }
    for (i = 0; i < s->ndisks; i++) {
        lv = metric_level(KIND_DISK, s->disks[i].used_pct);
        if (lv == LV_WARN) warn++; else if (lv == LV_CRIT) crit++;
    }
    for (i = 0; i < s->ntemps; i++) {
        lv = metric_level(KIND_TEMP, s->temps[i].celsius);
        if (lv == LV_WARN) warn++; else if (lv == LV_CRIT) crit++;
    }
    *warn_out = warn;
    *crit_out = crit;
}

static void draw_footer(Grid *g, const Snapshot *s, const RenderOpts *opts)
{
    int w = g->w, y = g->h - 1;
    int x = 2, rx = w - 2, xx;
    int warn = 0, crit = 0;
    char st[48];
    struct { const char *k; const char *lab; } hints[5];
    int nh = 0, i;

    hints[nh].k = "q"; hints[nh].lab = "quit"; nh++;
    if (opts && opts->has_theme_key) {
        hints[nh].k = "t"; hints[nh].lab = "theme"; nh++;
    }
    hints[nh].k = "p";   hints[nh].lab = "low power"; nh++;
    hints[nh].k = "+ -"; hints[nh].lab = "refresh"; nh++;
    if (w >= 100) {
        hints[nh].k = "a"; hints[nh].lab = "ascii"; nh++;
    }

    for (i = 0; i < nh; i++) {
        int kl = utf8_cols(hints[i].k);
        int ll = utf8_cols(hints[i].lab);
        if (x + kl + 1 + ll >= w - 16) break;
        grid_puts(g, x, y, hints[i].k, ROLE_HEADER, 1, kl);
        x += kl + 1;
        grid_puts(g, x, y, hints[i].lab, ROLE_LABEL, 0, ll);
        x += ll + 3;
    }

    status_counts(s, &warn, &crit);
    if (s->demo && w >= 100) {
        const char *dt = "DEMO " G_SEP " invented data";
        int dlen = utf8_cols(dt);
        rx -= dlen;
        grid_puts(g, rx, y, dt, ROLE_MUTED, 0, dlen);
        rx -= 4;
    }
    if (crit > 0) {
        int slen;
        snprintf(st, sizeof st, G_WARN G_WARN " %d CRIT", crit);
        slen = utf8_cols(st);
        rx -= slen;
        grid_puts(g, rx, y, st, ROLE_CRIT, 1, slen);
    } else if (warn > 0) {
        int slen;
        snprintf(st, sizeof st, G_WARN " %d WARN", warn);
        slen = utf8_cols(st);
        rx -= slen;
        grid_puts(g, rx, y, st, ROLE_WARN, 1, slen);
    } else {
        const char *ok = G_DOT " ALL OK";
        int slen = utf8_cols(ok);
        rx -= slen;
        grid_puts(g, rx, y, ok, ROLE_OK, 1, slen);
    }
    for (xx = x; xx < rx - 2; xx++)
        grid_puts(g, xx, y, G_THIN, ROLE_FRAME, 0, 1);
}

/* ------------------------------------------------------------ panels */

enum { CPU_HBARS = 0, CPU_VBARS, CPU_THINCORES };

static void panel_cpu(Grid *g, int x, int y, int w, int h, const Snapshot *s,
                      const History *H, int style, int graph_rows)
{
    char meta[48], pct[16];
    int ix = x + 2, iw = w - 4;
    int r = y + 1, bottom = y + h - 1;
    int lw = 5, spark_w, bw;
    int n = s->ncores;
    int shown = n;
    double raw[HIST_N], res[GRID_MAX_W];

    if (shown > 16) {
        snprintf(meta, sizeof meta, "%d cores (+%d more)", n, n - 16);
        shown = 16;
    } else {
        snprintf(meta, sizeof meta, "%d %s", n, n == 1 ? "core" : "cores");
    }
    grid_frame(g, x, y, w, h, "CPU", meta);
    if (iw < 16 || h < 4) return;

    if (shown > 8 && style != CPU_VBARS)
        style = CPU_THINCORES;

    spark_w = (iw >= 50) ? (iw - 42 < 24 ? iw - 42 : 24) : 0;
    bw = iw - lw - 1 - 1 - 6 - 2 - (spark_w > 3 ? spark_w + 2 : 0);
    if (bw < 4) { spark_w = 0; bw = iw - lw - 1 - 1 - 6 - 2; }
    snprintf(pct, sizeof pct, "%.1f%%", s->cpu_total_pct);
    draw_hmeter(g, ix, r, "TOTAL", lw, bw, pct, s->cpu_total_pct / 100.0,
                KIND_CPU, s->cpu_total_pct, 6, ROLE_VALUE, ROLE_BAR);
    if (spark_w > 3 && H != NULL && H->count > 0) {
        int hn = hist_tail(H, H->cpu, spark_w * 2, raw);
        resample(raw, hn, res, spark_w, 0);
        draw_spark(g, ix + iw - spark_w, r, res, spark_w, 0.0, 100.0, ROLE_SPARK);
    }

    r += 2; /* blank row after TOTAL so its bar never touches cores */
    if (shown > 0) {
        if (style == CPU_VBARS) {
            int vrows = 4, gap = 1;
            int vshown = shown > 8 ? 8 : shown;
            int colw = (iw - gap * (vshown - 1)) / vshown;
            int total_w, sx;
            if (colw < 2) colw = 2;
            total_w = colw * vshown + gap * (vshown - 1);
            sx = ix + (iw - total_w) / 2;
            if (sx < ix) sx = ix;
            if (r + vrows + 1 < bottom)
                draw_vbars(g, sx, r, vrows, s->cpu_core_pct, vshown, colw, gap);
            r += vrows + 2;
        } else if (style == CPU_THINCORES) {
            int cols = 2, per = (shown + 1) / 2, gap = 3;
            int colw = (iw - gap) / cols;
            int i;
            for (i = 0; i < shown; i++) {
                int c = i / per, rr = i % per;
                int cx = ix + c * (colw + gap);
                int yy = r - 1 + rr;
                double v = s->cpu_core_pct[i];
                int lv = metric_level(KIND_CPU, v);
                int clw = 3, cbw = colw - clw - 1 - 1 - 5 - 1;
                char clab[16], cv[16];
                if (yy >= bottom) continue;
                snprintf(clab, sizeof clab, "C%d", i);
                snprintf(cv, sizeof cv, "%5.1f%%", v);
                grid_puts(g, cx, yy, clab, ROLE_LABEL, 0, clw);
                if (cbw > 0)
                    draw_thin_bar(g, cx + clw + 1, yy, cbw, v / 100.0, level_role(lv, ROLE_BAR2));
                grid_puts(g, cx + clw + 1 + (cbw > 0 ? cbw : 0) + 1, yy, cv,
                          level_role(lv, ROLE_VALUE), 0, 6);
                if (lv != LV_NORMAL)
                    grid_puts(g, cx + clw + 1 + (cbw > 0 ? cbw : 0) + 7, yy, G_WARN,
                              level_role(lv, ROLE_WARN), 1, 1);
            }
            r += per - 1;
        } else {
            int cols = 2, per = (shown + 1) / 2, gap = 3;
            int colw = (iw - gap) / cols;
            int cstep = 2, i;
            if (h >= 30 && per > 1) {
                int spare = bottom - r - 12;
                cstep = 2 + spare / (per - 1);
                if (cstep < 2) cstep = 2;
                if (cstep > 3) cstep = 3;
            }
            for (i = 0; i < shown; i++) {
                int c = i / per, rr = i % per;
                int cx = ix + c * (colw + gap);
                int clw = 3, cbw = colw - clw - 1 - 1 - 6 - 2;
                int yy = r + rr * cstep;
                double v = s->cpu_core_pct[i];
                char clab[16], cv[16];
                if (yy >= bottom) continue;
                snprintf(clab, sizeof clab, "C%d", i);
                snprintf(cv, sizeof cv, "%.1f%%", v);
                draw_hmeter(g, cx, yy, clab, clw, cbw, cv, v / 100.0,
                            KIND_CPU, v, 6, ROLE_LABEL, ROLE_BAR2);
            }
            r += (per - 1) * cstep + 1;
        }
    }

    /* History graph or compact LOAD sparkline */
    if (graph_rows > 0 && bottom - r >= 3) {
        char lmeta[48], sc_txt[32];
        int rows, gmax = 80, lmlen, sclen;
        r += 1;
        rows = bottom - (r + 1);
        if (rows >= 1 && iw > 0 && iw <= GRID_MAX_W) {
            int hn = hist_tail(H, H->cpu, iw * 2, raw);
            resample(raw, hn, res, iw, 0);
            gmax = cpu_graph_max(res, iw);
            grid_puts(g, ix, r, "HISTORY", ROLE_LABEL, 0, 7);
            snprintf(lmeta, sizeof lmeta, "%.2f  %.2f  %.2f", s->load[0], s->load[1], s->load[2]);
            lmlen = utf8_cols(lmeta);
            grid_puts(g, ix + iw - lmlen, r, lmeta, ROLE_VALUE, 0, lmlen);
            grid_puts(g, ix + iw - lmlen - 5, r, "load", ROLE_LABEL, 0, 4);
            snprintf(sc_txt, sizeof sc_txt, "scale 0" G_NDASH "%d%%", gmax);
            sclen = utf8_cols(sc_txt);
            if (ix + iw - lmlen - 5 - 3 - sclen > ix + 8)
                grid_puts(g, ix + iw - lmlen - 5 - 3 - sclen, r, sc_txt, ROLE_MUTED, 0, sclen);
            draw_graph(g, ix, r + 1, iw, rows, res, 0.0, (double)gmax, ROLE_SPARK, KIND_CPU);
        }
    } else {
        r += 1;
        if (r < bottom) {
            char ltxt[48];
            int ltl, sw;
            grid_puts(g, ix, r, "LOAD", ROLE_LABEL, 0, 4);
            snprintf(ltxt, sizeof ltxt, "%.2f  %.2f  %.2f", s->load[0], s->load[1], s->load[2]);
            ltl = utf8_cols(ltxt);
            sw = iw - 6 - ltl - 2;
            if (sw > 4 && sw <= GRID_MAX_W && H != NULL && H->count > 0) {
                int hn = hist_tail(H, H->cpu, sw * 2, raw);
                resample(raw, hn, res, sw, 0);
                draw_spark(g, ix + 6, r, res, sw, 0.0, 100.0, ROLE_SPARK);
            }
            grid_puts(g, ix + iw - ltl, r, ltxt, ROLE_VALUE, 0, ltl);
        }
    }
}

static void panel_mem(Grid *g, int x, int y, int w, int h, const Snapshot *s,
                      const History *H, int graph_rows)
{
    char mtot[32], pct[16], a[32], b[32], line[96];
    int ix = x + 2, iw = w - 4;
    int r = y + 1, bottom = y + h - 1;
    int lw = 5, bw = iw - lw - 1 - 1 - 6 - 2;

    fmt_bytes(mtot, sizeof mtot, (double)s->mem_total);
    grid_frame(g, x, y, w, h, "MEMORY", mtot);
    if (iw < 16 || h < 4) return;

    snprintf(pct, sizeof pct, "%.1f%%", s->mem_pct);
    draw_hmeter(g, ix, r, "RAM", lw, bw, pct, s->mem_pct / 100.0,
                KIND_MEM, s->mem_pct, 6, ROLE_VALUE, ROLE_BAR);
    r += 1;
    if (r < bottom) {
        int alen;
        fmt_bytes(a, sizeof a, (double)s->mem_used);
        fmt_bytes(b, sizeof b, (double)(s->mem_total >= s->mem_used ? s->mem_total - s->mem_used : 0ULL));
        snprintf(line, sizeof line, "used %s", a);
        grid_puts(g, ix + lw + 1, r, line, ROLE_LABEL, 0, iw - lw - 1);
        snprintf(line, sizeof line, "free %s", b);
        alen = utf8_cols(line);
        if (ix + iw - alen > ix + lw + 1 + 12)
            grid_puts(g, ix + iw - alen, r, line, ROLE_LABEL, 0, alen);
    }

    r += 2;
    if (r < bottom) {
        if (s->swap_total > 0) {
            snprintf(pct, sizeof pct, "%.1f%%", s->swap_pct);
            draw_hmeter(g, ix, r, "SWAP", lw, bw, pct, s->swap_pct / 100.0,
                        KIND_SWAP, s->swap_pct, 6, ROLE_VALUE, ROLE_BAR2);
            r += 1;
            if (r < bottom) {
                double sw_used = (double)s->swap_total * s->swap_pct / 100.0;
                fmt_bytes(a, sizeof a, sw_used);
                fmt_bytes(b, sizeof b, (double)s->swap_total);
                snprintf(line, sizeof line, "used %s of %s", a, b);
                grid_puts(g, ix + lw + 1, r, line, ROLE_MUTED, 0, iw - lw - 1);
                r += 1;
            }
        } else {
            grid_puts(g, ix, r, "SWAP", ROLE_VALUE, 1, lw);
            grid_puts(g, ix + lw + 1, r, "no swap", ROLE_MUTED, 0, iw - lw - 1);
            r += 2;
        }
    }

    if (graph_rows > 0 && bottom - r >= 3 && iw > 0 && iw <= GRID_MAX_W) {
        double raw[HIST_N], res[GRID_MAX_W];
        int rows, hn, mins, slen;
        double vmin = 56.0, vmax = 64.0;
        char span[64];

        r += 1;
        rows = bottom - (r + 1);
        if (rows >= 1) {
            grid_puts(g, ix, r, "RAM HISTORY", ROLE_LABEL, 0, 11);
            hn = hist_tail(H, H->mem, iw * 3, raw);
            resample(raw, hn, res, iw, 0);
            /* Auto-fit scale in live mode if memory is outside 56..64% */
            if (!s->demo && hn > 0) {
                int i;
                double lo = res[0], hi = res[0];
                for (i = 1; i < iw; i++) {
                    if (res[i] < lo) lo = res[i];
                    if (res[i] > hi) hi = res[i];
                }
                vmin = floor(lo / 5.0) * 5.0;
                vmax = ceil((hi + 1.0) / 5.0) * 5.0;
                if (vmax - vmin < 10.0) {
                    vmin = floor((lo - 5.0) / 5.0) * 5.0;
                    if (vmin < 0.0) vmin = 0.0;
                    vmax = vmin + 10.0;
                }
                if (vmax > 100.0) vmax = 100.0;
            }
            mins = (int)((double)(iw * 3 < HIST_N ? iw * 3 : HIST_N) / 60.0 + 0.5);
            if (mins < 1) mins = 1;
            snprintf(span, sizeof span, "last %d min " G_SEP " scale %.0f" G_NDASH "%.0f%%",
                     mins, vmin, vmax);
            slen = utf8_cols(span);
            if (iw - 11 - 2 >= slen)
                grid_puts(g, ix + iw - slen, r, span, ROLE_MUTED, 0, slen);
            draw_graph(g, ix, r + 1, iw, rows, res, vmin, vmax, ROLE_SPARK2, -1);
        }
    }
}

static void panel_disk(Grid *g, int x, int y, int w, int h, const Snapshot *s, int max_demo_disks)
{
    int nd = s->ndisks;
    int ix = x + 2, iw = w - 4;
    int rows_av = h - 2;
    int shown, step, slack, top_pad, i;
    int order[BOT29_MAX_DISKS];
    char meta[48];

    if (s->demo && max_demo_disks > 0 && nd > max_demo_disks)
        nd = max_demo_disks;

    for (i = 0; i < nd; i++) order[i] = i;
    shown = nd;
    if (rows_av < nd && rows_av > 0) {
        /* Sort by used_pct descending so fullest mounts appear first. */
        int a, b;
        for (a = 0; a < nd; a++)
            for (b = a + 1; b < nd; b++)
                if (s->disks[order[b]].used_pct > s->disks[order[a]].used_pct) {
                    int tmp = order[a]; order[a] = order[b]; order[b] = tmp;
                }
        shown = rows_av;
        snprintf(meta, sizeof meta, "%d mounts (+%d more)", nd, nd - shown);
    } else {
        snprintf(meta, sizeof meta, "%d %s", nd, nd == 1 ? "mount" : "mounts");
    }
    grid_frame(g, x, y, w, h, "DISK", meta);
    if (iw < 16 || rows_av < 1) return;
    if (shown == 0) {
        grid_puts(g, ix, y + 1, "no filesystems", ROLE_MUTED, 0, iw);
        return;
    }

    step = (rows_av >= 2 * shown - 1) ? 2 : 1;
    if (step == 2 && shown > 1) {
        step = (rows_av - 1) / (shown - 1);
        if (step < 2) step = 2;
        if (step > 4) step = 4;
    }
    slack = rows_av - (step * (shown - 1) + 1);
    top_pad = slack > 0 ? slack / 2 : 0;

    for (i = 0; i < shown; i++) {
        const DiskInfo *d = &s->disks[order[i]];
        int r = y + 1 + top_pad + i * step;
        int lw = 12, bw, tlen = 0;
        char tail[72], a[32], b[32], pct[16];
        tail[0] = '\0';
        if (r >= y + h - 1) break;

        if (iw >= 58) {
            fmt_bytes(a, sizeof a, (double)d->used_bytes);
            fmt_bytes(b, sizeof b, (double)d->total_bytes);
            snprintf(tail, sizeof tail, "%s / %s", a, b);
        } else if (iw >= 46) {
            fmt_bytes_nospace(a, sizeof a, (double)d->used_bytes);
            fmt_bytes_nospace(b, sizeof b, (double)d->total_bytes);
            snprintf(tail, sizeof tail, "%s/%s", a, b);
        }
        tlen = utf8_cols(tail);
        bw = iw - lw - 1 - 1 - 6 - 2 - (tlen > 0 ? tlen + 2 : 0);
        if (tlen > 0 && bw < 12) {
            tail[0] = '\0';
            tlen = 0;
            bw = iw - lw - 1 - 1 - 6 - 2;
        }
        snprintf(pct, sizeof pct, "%.1f%%", d->used_pct);
        if (step == 1) {
            /* Adjacent rows: use lower-half bars so rows never fuse. */
            int lv = metric_level(KIND_DISK, d->used_pct);
            int vx = ix + lw + 1 + (bw > 0 ? bw : 0) + 1;
            int vlen = utf8_cols(pct);
            grid_puts(g, ix, r, d->mount, level_role(lv, ROLE_VALUE), 1, lw);
            if (bw > 0) draw_thin_bar(g, ix + lw + 1, r, bw, d->used_pct / 100.0, level_role(lv, ROLE_BAR));
            grid_puts(g, vx + (6 > vlen ? 6 - vlen : 0), r, pct, level_role(lv, ROLE_VALUE), lv != LV_NORMAL, 6);
            draw_flag(g, vx + 7, r, lv);
        } else {
            draw_hmeter(g, ix, r, d->mount, lw, bw, pct, d->used_pct / 100.0,
                        KIND_DISK, d->used_pct, 6, ROLE_VALUE, ROLE_BAR);
        }
        if (tlen > 0)
            grid_puts(g, ix + iw - tlen, r, tail, ROLE_LABEL, 0, tlen);
    }
}

static void panel_net(Grid *g, int x, int y, int w, int h, const Snapshot *s,
                      const History *H)
{
    char meta[32], rx_s[32], tx_s[32], sc_s[48], pk_s[48];
    int ix = x + 2, iw = w - 4;
    int r = y + 1, bottom = y + h - 1;
    int inner = bottom - r;
    int win = iw * 2;
    double raw_rx[HIST_N], raw_tx[HIST_N], res[GRID_MAX_W];
    int hrx, htx, i;
    double max_rate = 1.0, scale;

    snprintf(meta, sizeof meta, "%d %s", s->nnets, s->nnets == 1 ? "link" : "links");
    grid_frame(g, x, y, w, h, "NETWORK", meta);
    if (iw < 16 || inner < 1) return;

    if (win > HIST_N) win = HIST_N;
    hrx = hist_tail(H, H->rx, win, raw_rx);
    htx = hist_tail(H, H->tx, win, raw_tx);
    for (i = 0; i < hrx; i++) if (raw_rx[i] > max_rate) max_rate = raw_rx[i];
    for (i = 0; i < htx; i++) if (raw_tx[i] > max_rate) max_rate = raw_tx[i];
    if (s->rx_rate_total > max_rate) max_rate = s->rx_rate_total;
    if (s->tx_rate_total > max_rate) max_rate = s->tx_rate_total;
    scale = nice_rate_max(max_rate * 1.1);

    /* Top totals line */
    fmt_rate(rx_s, sizeof rx_s, s->rx_rate_total);
    fmt_rate(tx_s, sizeof tx_s, s->tx_rate_total);
    grid_puts(g, ix, r, G_RX, ROLE_BAR, 1, 1);
    grid_puts(g, ix + 2, r, "RX", ROLE_LABEL, 0, 2);
    grid_puts(g, ix + 5, r, rx_s, ROLE_VALUE, 1, iw - 5);
    {
        int txl = utf8_cols(tx_s);
        if (ix + iw - txl - 5 > ix + 5 + utf8_cols(rx_s)) {
            grid_puts(g, ix + iw - txl, r, tx_s, ROLE_VALUE, 1, txl);
            grid_puts(g, ix + iw - txl - 3, r, "TX", ROLE_LABEL, 0, 2);
            grid_puts(g, ix + iw - txl - 5, r, G_TX, ROLE_PEAK, 1, 1);
        }
    }
    r += 1;

    if (inner <= 5) {
        /* Compact S layout: 1-row RX sparkline, 1-row TX sparkline, 1-row links */
        int gw = iw - 2;
        if (gw > 0 && gw <= GRID_MAX_W && r < bottom) {
            int grx = hist_tail(H, H->rx, gw, raw_rx);
            grid_puts(g, ix, r, G_RX, ROLE_SPARK, 0, 1);
            resample(raw_rx, grx, res, gw, 1);
            draw_spark(g, ix + 2, r, res, gw, 0.0, scale, ROLE_SPARK);
            r += 1;
        }
        if (gw > 0 && gw <= GRID_MAX_W && r < bottom) {
            int gtx = hist_tail(H, H->tx, gw, raw_tx);
            grid_puts(g, ix, r, G_TX, ROLE_PEAK, 0, 1);
            resample(raw_tx, gtx, res, gw, 1);
            draw_spark(g, ix + 2, r, res, gw, 0.0, scale, ROLE_SPARK2);
            r += 1;
        }
        if (r < bottom) {
            int cx = ix;
            for (i = 0; i < s->nnets && cx + 12 < ix + iw; i++) {
                char rs[32], disp[40];
                fmt_rate_nospace(rs, sizeof rs, s->nets[i].rx_rate);
                snprintf(disp, sizeof disp, G_RX "%s", rs);
                grid_puts(g, cx, r, G_DOT, ROLE_OK, 0, 1);
                grid_puts(g, cx + 2, r, s->nets[i].name, ROLE_VALUE, 0, 5);
                grid_puts(g, cx + 7, r, disp, ROLE_SPARK, 0, ix + iw - (cx + 7));
                cx += 18;
            }
        }
        return;
    }

    /* Full M/L/XL layout: RX graph, TX graph, per-link rows with totals */
    {
        int table = s->nnets;
        int avail = bottom - r - table;
        int rows_each = (avail - 2) / 2;
        double peak_tx = 0.0;
        if (rows_each < 1) rows_each = 1;
        for (i = 0; i < htx; i++) if (raw_tx[i] > peak_tx) peak_tx = raw_tx[i];

        /* RX graph */
        if (r < bottom) {
            int scl;
            grid_puts(g, ix, r, G_RX " RX", ROLE_SPARK, 0, 4);
            fmt_rate(rx_s, sizeof rx_s, scale);
            snprintf(sc_s, sizeof sc_s, "scale 0" G_NDASH "%s", rx_s);
            scl = utf8_cols(sc_s);
            grid_puts(g, ix + iw - scl, r, sc_s, ROLE_MUTED, 0, scl);
            r += 1;
            if (r + rows_each <= bottom && iw <= GRID_MAX_W) {
                resample(raw_rx, hrx, res, iw, 1);
                draw_graph(g, ix, r, iw, rows_each, res, 0.0, scale, ROLE_SPARK, -1);
                r += rows_each;
            }
        }
        /* TX graph */
        if (r < bottom) {
            int pkl;
            grid_puts(g, ix, r, G_TX " TX", ROLE_PEAK, 0, 4);
            fmt_rate(tx_s, sizeof tx_s, peak_tx);
            snprintf(pk_s, sizeof pk_s, "peak %s", tx_s);
            pkl = utf8_cols(pk_s);
            grid_puts(g, ix + iw - pkl, r, pk_s, ROLE_MUTED, 0, pkl);
            r += 1;
            if (r + rows_each <= bottom && iw <= GRID_MAX_W) {
                resample(raw_tx, htx, res, iw, 1);
                draw_graph(g, ix, r, iw, rows_each, res, 0.0, scale, ROLE_SPARK2, -1);
                r += rows_each;
            }
        }
        /* Per-link table */
        for (i = 0; i < s->nnets && r < bottom; i++) {
            char rb[32], tb[32], tot[40], rdisp[40], tdisp[40];
            int col_rx = ix + 10;
            fmt_rate(rb, sizeof rb, s->nets[i].rx_rate);
            fmt_rate(tb, sizeof tb, s->nets[i].tx_rate);
            snprintf(rdisp, sizeof rdisp, G_RX " %s", rb);
            snprintf(tdisp, sizeof tdisp, G_TX " %s", tb);
            grid_puts(g, ix, r, G_DOT, ROLE_OK, 0, 1);
            grid_puts(g, ix + 2, r, s->nets[i].name, ROLE_VALUE, 0, 7);
            grid_puts(g, col_rx, r, rdisp, ROLE_SPARK, 0, 15);
            if (col_rx + 16 < ix + iw)
                grid_puts(g, col_rx + 16, r, tdisp, ROLE_SPARK2, 0, ix + iw - (col_rx + 16));
            if (iw >= 50) {
                char sb[32];
                int tlen;
                fmt_bytes(sb, sizeof sb, (double)s->nets[i].rx_bytes + (double)s->nets[i].tx_bytes);
                snprintf(tot, sizeof tot, G_SUM " %s", sb);
                tlen = utf8_cols(tot);
                grid_puts(g, ix + iw - tlen, r, tot, ROLE_LABEL, 0, tlen);
            }
            r += 1;
        }
    }
}

static void panel_temp(Grid *g, int x, int y, int w, int h, const Snapshot *s, int thin)
{
    int n = s->ntemps;
    int ix = x + 2, iw = w - 4;
    int rows_av = h - 2;
    int shown, step, slack, top_pad, i;
    int order[BOT29_MAX_TEMPS];
    char meta[48];

    for (i = 0; i < n; i++) order[i] = i;
    shown = n;
    if (rows_av < n && rows_av > 0) {
        int a, b;
        for (a = 0; a < n; a++)
            for (b = a + 1; b < n; b++)
                if (s->temps[order[b]].celsius > s->temps[order[a]].celsius) {
                    int tmp = order[a]; order[a] = order[b]; order[b] = tmp;
                }
        shown = rows_av;
        snprintf(meta, sizeof meta, "%d sensors (+%d more)", n, n - shown);
    } else {
        snprintf(meta, sizeof meta, "%d %s", n, n == 1 ? "sensor" : "sensors");
    }
    grid_frame(g, x, y, w, h, "TEMPERATURES", meta);
    if (iw < 16 || rows_av < 1) return;
    if (shown == 0) {
        grid_puts(g, ix, y + 1, "no sensors found", ROLE_MUTED, 0, iw);
        return;
    }

    step = (rows_av >= 2 * shown - 1 && !thin) ? 2 : 1;
    if (step == 2 && shown > 1) {
        step = (rows_av - 1) / (shown - 1);
        if (step < 2) step = 2;
        if (step > 4) step = 4;
    }
    if (step == 1) thin = 1;
    slack = rows_av - (step * (shown - 1) + 1);
    top_pad = slack > 0 ? slack / 2 : 0;

    for (i = 0; i < shown; i++) {
        const TempInfo *t = &s->temps[order[i]];
        int r = y + 1 + top_pad + i * step;
        int lw = 12, bw = iw - lw - 1 - 1 - 7 - 2;
        char vs[24];
        double frac = (t->celsius - 20.0) / 80.0;
        if (r >= y + h - 1) break;
        snprintf(vs, sizeof vs, "%.1f" G_DEG "C", t->celsius);
        if (thin) {
            int lv = metric_level(KIND_TEMP, t->celsius);
            int vx = ix + lw + 1 + (bw > 0 ? bw : 0) + 1;
            int vlen = utf8_cols(vs);
            grid_puts(g, ix, r, t->label, ROLE_LABEL, 0, lw);
            if (bw > 0)
                draw_thin_bar(g, ix + lw + 1, r, bw, frac, level_role(lv, ROLE_BAR));
            grid_puts(g, vx + (7 > vlen ? 7 - vlen : 0), r, vs,
                      level_role(lv, ROLE_VALUE), lv != LV_NORMAL, 7);
            draw_flag(g, vx + 8, r, lv);
        } else {
            draw_hmeter(g, ix, r, t->label, lw, bw, vs, frac,
                        KIND_TEMP, t->celsius, 7, ROLE_LABEL, ROLE_BAR);
        }
    }
}

/* ------------------------------------------------------------ layouts */

void render_hud(Grid *g, const Snapshot *s, const History *H, const RenderOpts *opts)
{
    int w = g->w, h = g->h;
    int top = 2, bot = h - 2, bh = bot - top + 1;

    if (w < 80 || h < 22) {
        const char *msg = "terminal too small (need 80x22)";
        int len = (int)strlen(msg);
        int mx = (w - len) / 2;
        if (mx < 0) mx = 0;
        grid_puts(g, mx, h / 2, msg, ROLE_HEADER, 1, w - mx);
        return;
    }

    draw_banner(g, s, opts);
    draw_footer(g, s, opts);

    if (w >= 160 && h >= 40) {
        /* XL: 3 columns */
        int c1 = (w * 36) / 100;
        int c2 = (w * 32) / 100;
        int c3 = w - c1 - c2;
        int mem_h = bh / 2;
        int net_h = (bh * 60) / 100;
        panel_cpu(g, 0, top, c1, bh, s, H, CPU_HBARS, 10);
        panel_mem(g, c1, top, c2, mem_h, s, H, 4);
        panel_disk(g, c1, top + mem_h, c2, bh - mem_h, s, 4);
        panel_net(g, c1 + c2, top, c3, net_h, s, H);
        panel_temp(g, c1 + c2, top + net_h, c3, bh - net_h, s, 0);
    } else if (w >= 120 && h >= 36) {
        /* L: 2 columns */
        int lw = (w * 46) / 100;
        int rw = w - lw;
        int cpu_h = (bh * 56) / 100;
        int disk_h = 10, temp_h = 10;
        panel_cpu(g, 0, top, lw, cpu_h, s, H, CPU_HBARS, 6);
        panel_mem(g, 0, top + cpu_h, lw, bh - cpu_h, s, H, 4);
        panel_disk(g, lw, top, rw, disk_h, s, 4);
        panel_net(g, lw, top + disk_h, rw, bh - disk_h - temp_h, s, H);
        panel_temp(g, lw, bot - temp_h + 1, rw, temp_h, s, 0);
    } else if (w >= 100 && h >= 28) {
        /* M: 2 columns */
        int lw = (w * 46) / 100;
        int rw = w - lw;
        int cpu_h = (bh * 58) / 100;
        int disk_h = 8, temp_h = 6;
        panel_cpu(g, 0, top, lw, cpu_h, s, H, CPU_HBARS, 3);
        panel_mem(g, 0, top + cpu_h, lw, bh - cpu_h, s, H, 2);
        panel_disk(g, lw, top, rw, disk_h, s, 3);
        panel_net(g, lw, top + disk_h, rw, bh - disk_h - temp_h, s, H);
        panel_temp(g, lw, bot - temp_h + 1, rw, temp_h, s, 1);
    } else {
        /* S: compact 80x22 */
        int lw = (w < 90) ? 40 : (w / 2);
        int rw = w - lw;
        int cpu_h = 12, disk_h = 7, temp_h = 6;
        panel_cpu(g, 0, top, lw, cpu_h, s, H, CPU_VBARS, 2);
        panel_mem(g, 0, top + cpu_h, lw, bh - cpu_h, s, H, 0);
        panel_disk(g, lw, top, rw, disk_h, s, 3);
        panel_net(g, lw, top + disk_h, rw, bh - disk_h - temp_h, s, H);
        panel_temp(g, lw, bot - temp_h + 1, rw, temp_h, s, 1);
    }
}

void render_single_panel(Grid *g, const Snapshot *s, const History *H, const char *panel)
{
    int w = g->w, h = g->h;
    if (strcmp(panel, "cpu") == 0)
        panel_cpu(g, 0, 0, w, h, s, H, w < 46 ? CPU_VBARS : CPU_HBARS, h >= 14 ? 4 : 0);
    else if (strcmp(panel, "mem") == 0)
        panel_mem(g, 0, 0, w, h, s, H, h >= 12 ? 3 : 0);
    else if (strcmp(panel, "disk") == 0)
        panel_disk(g, 0, 0, w, h, s, 4);
    else if (strcmp(panel, "net") == 0)
        panel_net(g, 0, 0, w, h, s, H);
    else
        panel_temp(g, 0, 0, w, h, s, h < 10 ? 1 : 0);
}

/* ------------------------------------------------------------ ANSI output */

static const char *ascii_fallback(const char *ch)
{
    if (strcmp(ch, G_TL) == 0 || strcmp(ch, G_TR) == 0 ||
        strcmp(ch, G_BL) == 0 || strcmp(ch, G_BR) == 0) return "+";
    if (strcmp(ch, G_H) == 0 || strcmp(ch, G_THIN) == 0 ||
        strcmp(ch, G_NDASH) == 0) return "-";
    if (strcmp(ch, G_V) == 0) return "|";
    if (strcmp(ch, E8[8]) == 0 || strcmp(ch, E8[7]) == 0 || strcmp(ch, E8[6]) == 0) return "#";
    if (strcmp(ch, E8[5]) == 0 || strcmp(ch, E8[4]) == 0) return "=";
    if (strcmp(ch, E8[3]) == 0 || strcmp(ch, E8[2]) == 0 || strcmp(ch, E8[1]) == 0) return "-";
    if (strcmp(ch, SP8[0]) == 0 || strcmp(ch, SP8[1]) == 0) return ".";
    if (strcmp(ch, SP8[2]) == 0) return ":";
    if (strcmp(ch, SP8[3]) == 0 || strcmp(ch, SP8[4]) == 0) return "=";
    if (strcmp(ch, SP8[5]) == 0 || strcmp(ch, SP8[6]) == 0) return "#";
    if (strcmp(ch, G_QUAD) == 0) return "-";
    if (strcmp(ch, G_DOT) == 0) return "*";
    if (strcmp(ch, G_RX) == 0) return "v";
    if (strcmp(ch, G_TX) == 0) return "^";
    if (strcmp(ch, G_SEP) == 0) return ".";
    if (strcmp(ch, G_DEG) == 0) return " ";
    if (strcmp(ch, G_SUM) == 0) return "S";
    return NULL;
}

static void emit(char *out, size_t cap, size_t *pos, const char *s)
{
    size_t n = strlen(s);
    if (*pos + n >= cap)
        return;
    memcpy(out + *pos, s, n);
    *pos += n;
    out[*pos] = '\0';
}

size_t grid_to_ansi(const Grid *g, const Theme *th, int ascii, char *out, size_t cap)
{
    size_t pos = 0;
    int x, y;
    if (cap == 0)
        return 0;
    out[0] = '\0';
    emit(out, cap, &pos, "\x1b[H");
    for (y = 0; y < g->h; y++) {
        int last_role = -1, last_bold = -1;
        char seq[64];
        for (x = 0; x < g->w; x++) {
            const Cell *c = &g->cells[y][x];
            if ((int)c->fg != last_role || (int)c->bold != last_bold) {
                int role = c->fg < ROLE_COUNT ? c->fg : ROLE_VALUE;
                const char *fg = th->fg[role];
                const char *bg = th->bg;
                if (g_depth == DEPTH_256 && th->fg256[role][0] != '\0') {
                    fg = th->fg256[role];
                    bg = th->bg256;
                } else if (g_depth == DEPTH_16 && th->fg16[role][0] != '\0') {
                    fg = th->fg16[role];
                    bg = th->bg16;
                }
                if (th->mono) {
                    snprintf(seq, sizeof seq, "\x1b[0m%s", c->bold ? "\x1b[1m" : "");
                } else if (bg[0] != '\0') {
                    snprintf(seq, sizeof seq, "\x1b[0;%s;%s%sm", bg, fg,
                             c->bold ? ";1" : "");
                } else {
                    snprintf(seq, sizeof seq, "\x1b[0;%s%sm", fg, c->bold ? ";1" : "");
                }
                emit(out, cap, &pos, seq);
                last_role = c->fg;
                last_bold = c->bold;
            }
            if (ascii) {
                const char *a = ascii_fallback(c->ch);
                if (a != NULL) {
                    emit(out, cap, &pos, a);
                    continue;
                }
                if ((unsigned char)c->ch[0] >= 0x80) {
                    emit(out, cap, &pos, "?");
                    continue;
                }
            }
            emit(out, cap, &pos, c->ch);
        }
        emit(out, cap, &pos, "\x1b[0m");
        if (y + 1 < g->h)
            emit(out, cap, &pos, "\r\n");
    }
    return pos;
}

/* ------------------------------------------------------------ colour depth */

void color_set_depth(int depth)
{
    if (depth == DEPTH_TRUECOLOR || depth == DEPTH_256 || depth == DEPTH_16)
        g_depth = depth;
}

int color_get_depth(void)
{
    return g_depth;
}

int color_detect_depth(void)
{
    const char *ct = getenv("COLORTERM");
    const char *term = getenv("TERM");
    if (ct != NULL && (strcmp(ct, "truecolor") == 0 || strcmp(ct, "24bit") == 0))
        return DEPTH_TRUECOLOR;
    if (term != NULL && strstr(term, "256color") != NULL)
        return DEPTH_256;
    return DEPTH_16;
}

int color_parse_depth(const char *s)
{
    if (s == NULL)
        return -1;
    if (strcmp(s, "16") == 0)
        return DEPTH_16;
    if (strcmp(s, "256") == 0)
        return DEPTH_256;
    if (strcmp(s, "truecolor") == 0)
        return DEPTH_TRUECOLOR;
    return -1;
}
