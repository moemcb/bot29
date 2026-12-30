/*
 * render.h - Draws a Snapshot as an ANSI terminal HUD (0.2.0 redesign).
 *
 * The renderer writes into a memory grid of cells first, then turns the
 * grid into one ANSI string. That keeps drawing simple (no cursor maths
 * while laying out panels).
 */
#ifndef RENDER_H
#define RENDER_H

#include "bot29.h"

#define GRID_MAX_W 400
#define GRID_MAX_H 150
#define HIST_N     600

/* Colour roles (SPEC section 4). Themes map each role to an ANSI colour. */
enum {
    ROLE_BG = 0,    /* screen background (unused as fg) */
    ROLE_FRAME,     /* panel frames */
    ROLE_CORNER,    /* frame-accent / corner brackets */
    ROLE_HEADER,    /* panel titles, headings */
    ROLE_LABEL,     /* labels */
    ROLE_VALUE,     /* bright values */
    ROLE_MUTED,     /* captions, scale labels */
    ROLE_BAR,       /* bar-fill normal */
    ROLE_BAR2,      /* bar-fill secondary (cores, swap, TX) */
    ROLE_TRACK,     /* bar-track / graph baseline */
    ROLE_WARN,      /* warn */
    ROLE_CRIT,      /* crit / alert (red ONLY) */
    ROLE_OK,        /* status ok / link up */
    ROLE_SPARK,     /* sparkline / graph */
    ROLE_SPARK2,    /* sparkline secondary */
    ROLE_HI,        /* highlight (brand) */
    ROLE_PEAK,      /* peak / graph crest */
    ROLE_COUNT
};

typedef struct {
    const char *name;
    /* SGR parameters for each role, e.g. "38;2;57;217;255". Empty = default. */
    const char *fg[ROLE_COUNT];
    const char *bg;       /* background SGR for the whole screen, or "" */
    int         mono;     /* 1 = no colours at all (attributes only) */
    /* Fallbacks used at lower colour depths. Same role order as fg. */
    const char *fg256[ROLE_COUNT];   /* 256 colours, e.g. "38;5;81" */
    const char *bg256;
    const char *fg16[ROLE_COUNT];    /* 16 colours, e.g. "36" or "96" */
    const char *bg16;
} Theme;

/* Colour depth. */
enum { DEPTH_TRUECOLOR = 0, DEPTH_256, DEPTH_16 };

/* Set the depth used by grid_to_ansi (default DEPTH_TRUECOLOR). */
void color_set_depth(int depth);
int  color_get_depth(void);
/* Detect from COLORTERM and TERM: truecolor/24bit, else TERM has "256color",
 * else 16. */
int  color_detect_depth(void);
/* Parse "16", "256" or "truecolor". Returns the depth or -1. */
int  color_parse_depth(const char *s);

typedef struct {
    char ch[4];        /* UTF-8 bytes of one character, NUL padded */
    unsigned char fg;  /* role */
    unsigned char bold;
} Cell;

typedef struct {
    int w, h;
    Cell cells[GRID_MAX_H][GRID_MAX_W];
} Grid;

/* History ring buffer kept by the renderer (600 samples). */
typedef struct {
    int    count;
    int    head;
    double cpu[HIST_N];
    double mem[HIST_N];
    double rx[HIST_N];
    double tx[HIST_N];
    double temp[HIST_N];
} History;

/* Options affecting the banner and footer. */
typedef struct {
    const char *theme_name;    /* e.g. "blueprint" */
    double      interval;      /* refresh interval in seconds */
    int         low_power;     /* 1 if low-power mode is active */
    int         has_theme_key; /* 1 if 't' cycles themes, 0 in lite */
} RenderOpts;

/* Alert thresholds (percent, and degrees C). Red is used only past CRIT. */
#define WARN_CPU_PCT   75.0
#define ALERT_CPU_PCT  90.0
#define WARN_MEM_PCT   80.0
#define ALERT_MEM_PCT  90.0
#define WARN_SWAP_PCT  50.0
#define ALERT_SWAP_PCT 80.0
#define WARN_DISK_PCT  80.0
#define ALERT_DISK_PCT 90.0
#define WARN_TEMP_C    70.0
#define ALERT_TEMP_C   80.0

extern const Theme THEME_LITE;

void history_init(History *H);
void history_push(History *H, const Snapshot *s);
void history_seed_demo(History *H, double t, double step);

void grid_init(Grid *g, int w, int h, int role);
void grid_puts(Grid *g, int x, int y, const char *utf8, int role, int bold, int maxw);
int  grid_puts_n(Grid *g, int x, int y, const char *utf8, int role, int bold, int maxw);
void grid_frame(Grid *g, int x, int y, int w, int h, const char *title, const char *meta);
void grid_draw_bar(Grid *g, int x, int y, int width, double frac, int role_fill);

/* Draw the single-host HUD into the grid. */
void render_hud(Grid *g, const Snapshot *s, const History *H, const RenderOpts *opts);

/* Draw a single panel filling the whole grid. */
void render_single_panel(Grid *g, const Snapshot *s, const History *H, const char *panel);

/* Turn the grid into ANSI text appended to out (size cap). ascii=1 replaces
 * box-drawing and block characters with plain ASCII. Returns bytes written. */
size_t grid_to_ansi(const Grid *g, const Theme *th, int ascii, char *out, size_t cap);

/* Formatting helpers. */
void fmt_bytes(char *buf, size_t cap, double bytes);     /* 1.5 GiB */
void fmt_rate(char *buf, size_t cap, double bps);        /* 1.5 MiB/s */
void fmt_uptime(char *buf, size_t cap, double secs);

#endif /* RENDER_H */
