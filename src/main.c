/*
 * main.c - Entry point, flags, terminal setup and main loop for BOT-29 lite.
 *
 * Terminal safety is the top priority here:
 *   - We remember the original termios before switching to non-canonical
 *     mode, and put it back on normal exit, on 'q', and on SIGINT/SIGTERM/
 *     SIGHUP.
 *   - Signal handlers only set a volatile sig_atomic_t flag; no stdio or
 *     malloc inside a signal handler.
 *   - --once never switches to the alternate screen and never touches
 *     termios, so output can be piped or captured cleanly.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE 1
#endif

#include "bot29.h"
#include "render.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define BOT29_NAME "BOT-29 Telemetry Kit lite"

static volatile sig_atomic_t g_stop = 0;
static volatile sig_atomic_t g_resize = 0;

static int g_term_saved = 0;
static int g_alt_screen = 0;
static struct termios g_orig_term;

static void on_stop(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void on_resize(int sig)
{
    (void)sig;
    g_resize = 1;
}

/* Write all bytes, handling short writes and EINTR. */
static void write_all(int fd, const char *buf, size_t len)
{
    while (len > 0) {
        ssize_t n = write(fd, buf, len);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return;
        }
        buf += n;
        len -= (size_t)n;
    }
}

static void term_restore(void)
{
    if (g_alt_screen) {
        /* Reset attributes, show cursor, leave alternate screen. */
        static const char restore[] = "\x1b[0m\x1b[?25h\x1b[?1049l";
        write_all(STDOUT_FILENO, restore, sizeof restore - 1);
        g_alt_screen = 0;
    }
    if (g_term_saved) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_orig_term);
        g_term_saved = 0;
    }
}

static void term_enter(void)
{
    static const char setup[] = "\x1b[?1049h\x1b[?25l\x1b[2J";
    if (isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &g_orig_term) == 0) {
        struct termios raw = g_orig_term;
        raw.c_lflag &= (tcflag_t)~(ICANON | ECHO);
        raw.c_cc[VMIN] = 0;
        raw.c_cc[VTIME] = 0;
        if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) == 0)
            g_term_saved = 1;
    }
    write_all(STDOUT_FILENO, setup, sizeof setup - 1);
    g_alt_screen = 1;
}

static void get_size(int *w, int *h)
{
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        *w = ws.ws_col;
        *h = ws.ws_row;
    } else {
        const char *c = getenv("COLUMNS");
        const char *l = getenv("LINES");
        *w = (c && atoi(c) > 0) ? atoi(c) : 100;
        *h = (l && atoi(l) > 0) ? atoi(l) : 30;
    }
    if (*w > GRID_MAX_W) *w = GRID_MAX_W;
    if (*h > GRID_MAX_H) *h = GRID_MAX_H;
}

static void usage(FILE *out)
{
    fprintf(out,
        BOT29_NAME " " BOT29_VERSION "\n"
        "A dependency-free terminal HUD: CPU, memory, disks, network, temperatures.\n"
        "\n"
        "Usage: bot29 [options]\n"
        "\n"
        "  -i, --interval SEC   refresh interval in seconds, 0.1 to 60 (default 1)\n"
        "      --demo           show invented demo data only (never reads this host)\n"
        "      --host ALIAS     display alias for the host (default: localhost)\n"
        "      --show-hostname  show the real system hostname in live mode\n"
        "                       (--host wins if both are given)\n"
        "      --once           print one frame and exit (no alternate screen)\n"
        "      --ascii          use plain ASCII instead of box-drawing characters\n"
        "      --color MODE     auto (default), always or never\n"
        "      --colors DEPTH   16, 256 or truecolor (default: detect from\n"
        "                       COLORTERM and TERM)\n"
        "  -h, --help           show this help\n"
        "  -V, --version        show version\n"
        "\n"
        "Keys while running: q/Ctrl-C quit, p low power (5s), +/- refresh, a ascii.\n");
}

/* Sanitise a user-supplied host alias: printable ASCII only, capped at 32 chars. */
static void apply_host_label(Snapshot *s, int demo, const char *alias, int show_hostname)
{
    if (alias != NULL) {
        char clean[33];
        size_t i = 0, o = 0;
        for (; alias[i] != '\0' && o < sizeof clean - 1; i++) {
            unsigned char c = (unsigned char)alias[i];
            if (c >= 0x20 && c <= 0x7e)
                clean[o++] = (char)c;
        }
        clean[o] = '\0';
        safe_copy(s->host, sizeof s->host, o > 0 ? clean : "localhost");
    } else if (!demo && !show_hostname) {
        safe_copy(s->host, sizeof s->host, "localhost");
    }
}

static int parse_interval(const char *s, double *out)
{
    char *end = NULL;
    double v;
    if (s == NULL || *s == '\0')
        return 0;
    errno = 0;
    v = strtod(s, &end);
    if (errno != 0 || end == s || *end != '\0')
        return 0;
    if (v < 0.1 || v > 60.0)
        return 0;
    *out = v;
    return 1;
}

/* Step refresh interval: dir < 0 speeds up (shorter), dir > 0 slows down (longer). */
static double step_interval(double cur, int dir)
{
    static const double steps[] = { 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 30.0 };
    int n = (int)(sizeof steps / sizeof steps[0]);
    int i;
    if (dir < 0) {
        for (i = n - 1; i >= 0; i--)
            if (steps[i] < cur - 1e-6)
                return steps[i];
        return 0.1;
    }
    for (i = 0; i < n; i++)
        if (steps[i] > cur + 1e-6)
            return steps[i];
    return 60.0;
}

static Grid g_grid;
static History g_hist;
static char g_out[GRID_MAX_W * GRID_MAX_H * 32 + 64];

static void draw_frame(const Snapshot *s, const History *H, const RenderOpts *opts,
                       const Theme *th, int ascii, int color)
{
    int w, h;
    size_t n;
    get_size(&w, &h);
    grid_init(&g_grid, w, h, ROLE_VALUE);
    render_hud(&g_grid, s, H, opts);
    if (!color) {
        static Theme plain;
        plain = *th;
        plain.mono = 1;
        plain.bg = "";
        n = grid_to_ansi(&g_grid, &plain, ascii, g_out, sizeof g_out);
    } else {
        n = grid_to_ansi(&g_grid, th, ascii, g_out, sizeof g_out);
    }
    write_all(STDOUT_FILENO, g_out, n);
}

/* Wait up to 'secs' seconds, waking early on keypress, resize or signal.
 * Returns the key byte pressed, or 0. */
static int wait_step(double secs, int watch_stdin)
{
    double end = mono_now() + secs;
    while (!g_stop && !g_resize) {
        double left = end - mono_now();
        int timeout;
        struct pollfd pfd;
        if (left <= 0.0)
            return 0;
        timeout = (int)(left * 1000.0);
        if (timeout < 10) timeout = 10;
        if (timeout > 250) timeout = 250;

        if (!watch_stdin) {
            struct timespec ts;
            ts.tv_sec = timeout / 1000;
            ts.tv_nsec = (long)(timeout % 1000) * 1000000L;
            nanosleep(&ts, NULL);
            continue;
        }
        pfd.fd = STDIN_FILENO;
        pfd.events = POLLIN;
        pfd.revents = 0;
        if (poll(&pfd, 1, timeout) > 0 && (pfd.revents & POLLIN)) {
            unsigned char ch = 0;
            if (read(STDIN_FILENO, &ch, 1) == 1)
                return (int)ch;
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    double interval = 1.0, saved_interval = 1.0;
    int low_power = 0;
    int demo = 0, once = 0, ascii = 0;
    int color_mode = 0;   /* 0 auto, 1 always, 2 never */
    int color;
    int depth = DEPTH_TRUECOLOR, depth_set = 0;
    const char *host_alias = NULL;
    int show_hostname = 0;
    int i;
    Collector col;
    Snapshot snap;
    RenderOpts ropts;
    struct sigaction sa;
    double demo_t = 36.0;
    int interactive;

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            usage(stdout);
            return 0;
        } else if (strcmp(a, "-V") == 0 || strcmp(a, "--version") == 0) {
            printf("%s %s\n", BOT29_NAME, BOT29_VERSION);
            return 0;
        } else if (strcmp(a, "--demo") == 0) {
            demo = 1;
        } else if (strcmp(a, "--once") == 0) {
            once = 1;
        } else if (strcmp(a, "--ascii") == 0) {
            ascii = 1;
        } else if (strcmp(a, "--host") == 0 && i + 1 < argc) {
            host_alias = argv[++i];
        } else if (strncmp(a, "--host=", 7) == 0) {
            host_alias = a + 7;
        } else if (strcmp(a, "--show-hostname") == 0) {
            show_hostname = 1;
        } else if (strcmp(a, "-i") == 0 || strcmp(a, "--interval") == 0) {
            if (i + 1 >= argc || !parse_interval(argv[i + 1], &interval)) {
                fprintf(stderr, "bot29: --interval needs a number from 0.1 to 60\n");
                return 2;
            }
            i++;
        } else if (strncmp(a, "--interval=", 11) == 0) {
            if (!parse_interval(a + 11, &interval)) {
                fprintf(stderr, "bot29: --interval needs a number from 0.1 to 60\n");
                return 2;
            }
        } else if ((strcmp(a, "--color") == 0 && i + 1 < argc) || strncmp(a, "--color=", 8) == 0) {
            const char *m = (a[7] == '=') ? a + 8 : argv[++i];
            if (strcmp(m, "auto") == 0) color_mode = 0;
            else if (strcmp(m, "always") == 0) color_mode = 1;
            else if (strcmp(m, "never") == 0) color_mode = 2;
            else {
                fprintf(stderr, "bot29: --color must be auto, always or never\n");
                return 2;
            }
        } else if ((strcmp(a, "--colors") == 0 && i + 1 < argc) || strncmp(a, "--colors=", 9) == 0) {
            const char *m = (a[8] == '=') ? a + 9 : argv[++i];
            int d = color_parse_depth(m);
            if (d < 0) {
                fprintf(stderr, "bot29: --colors must be 16, 256 or truecolor\n");
                return 2;
            }
            depth = d;
            depth_set = 1;
        } else if (strcmp(a, "--colors") == 0) {
            fprintf(stderr, "bot29: --colors needs a value: 16, 256 or truecolor\n");
            return 2;
        } else {
            fprintf(stderr, "bot29: unknown option '%s' (try --help)\n", a);
            return 2;
        }
    }

    if (color_mode == 1)
        color = 1;
    else if (color_mode == 2)
        color = 0;
    else
        color = isatty(STDOUT_FILENO) && getenv("NO_COLOR") == NULL;

    color_set_depth(depth_set ? depth : color_detect_depth());
    collector_init(&col);
    history_init(&g_hist);
    saved_interval = interval;

    ropts.theme_name = THEME_LITE.name;
    ropts.interval = interval;
    ropts.low_power = low_power;
    ropts.has_theme_key = 0;

    if (once) {
        if (demo) {
            demo_fill(&snap, demo_t);
            history_seed_demo(&g_hist, demo_t, 1.0);
        } else {
            struct timespec ts;
            collect_live(&col, &snap);
            ts.tv_sec = 0;
            ts.tv_nsec = 250 * 1000 * 1000;
            while (nanosleep(&ts, &ts) != 0 && errno == EINTR)
                ;
            collect_live(&col, &snap);
            history_push(&g_hist, &snap);
        }
        apply_host_label(&snap, demo, host_alias, show_hostname);
        draw_frame(&snap, &g_hist, &ropts, &THEME_LITE, ascii, color);
        write_all(STDOUT_FILENO, "\n", 1);
        return 0;
    }

    memset(&sa, 0, sizeof sa);
    sigemptyset(&sa.sa_mask);
    sa.sa_handler = on_stop;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    sa.sa_handler = on_resize;
    sigaction(SIGWINCH, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    interactive = isatty(STDOUT_FILENO);
    if (interactive) {
        atexit(term_restore);
        term_enter();
    }

    if (demo)
        history_seed_demo(&g_hist, demo_t - interval, 1.0);

    while (!g_stop) {
        int key;
        if (g_resize) {
            g_resize = 0;
            if (interactive)
                write_all(STDOUT_FILENO, "\x1b[2J", 4);
        }
        if (demo) {
            demo_fill(&snap, demo_t);
            demo_t += interval;
        } else {
            collect_live(&col, &snap);
        }
        apply_host_label(&snap, demo, host_alias, show_hostname);
        history_push(&g_hist, &snap);

        ropts.interval = interval;
        ropts.low_power = low_power;
        draw_frame(&snap, &g_hist, &ropts, &THEME_LITE, ascii, color);
        if (!interactive)
            write_all(STDOUT_FILENO, "\n", 1);

        key = wait_step(interval, interactive && isatty(STDIN_FILENO));
        if (key == 'q' || key == 'Q' || key == 3) {
            break;
        } else if (key == 'p' || key == 'P') {
            if (!low_power) {
                saved_interval = interval;
                interval = 5.0;
                low_power = 1;
            } else {
                interval = saved_interval;
                low_power = 0;
            }
        } else if (key == '+' || key == '=') {
            low_power = 0;
            interval = step_interval(interval, -1);
            saved_interval = interval;
        } else if (key == '-' || key == '_') {
            low_power = 0;
            interval = step_interval(interval, +1);
            saved_interval = interval;
        } else if (key == 'a' || key == 'A') {
            ascii = !ascii;
        }
    }

    term_restore();
    return 0;
}
