/*
 * demo.c - Invented telemetry data for --demo mode.
 *
 * Port of design/demo_model.py (SPEC section 6). Deterministic in t
 * (seconds since demo start). Nothing here reads the host. The host
 * alias is "demo-node-01" and the clock starts at a made-up epoch.
 */
#include "bot29.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

/* Fixed demo clock: 2026-01-01 12:00:00 UTC (made up, not the real time). */
#define DEMO_EPOCH 1767268800.0
#define DEMO_PI    3.14159265358979323846
#define DEMO_TAU   (2.0 * DEMO_PI)

static double clampd(double v, double lo, double hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Deterministic 32-bit hash -> [0, 1). */
static double h1(uint32_t n)
{
    n ^= n >> 16;
    n *= 0x7FEB352Du;
    n ^= n >> 15;
    n *= 0x846CA68Bu;
    n ^= n >> 16;
    return (double)n / 4294967296.0;
}

/* Smooth value noise in [-1, 1]: hashed points 'rate' per second. */
static double noise(double t, int seed, double rate)
{
    double x = t * rate;
    double fl = floor(x);
    double f = x - fl;
    int64_t i = (int64_t)fl;
    uint32_t a_in, b_in;
    double a, b;

    f = f * f * (3.0 - 2.0 * f);
    a_in = (uint32_t)i * 7919u + (uint32_t)seed * 104729u;
    b_in = (uint32_t)(i + 1) * 7919u + (uint32_t)seed * 104729u;
    a = h1(a_in);
    b = h1(b_in);
    return (a + (b - a) * f) * 2.0 - 1.0;
}

static double bump(double u)
{
    double s;
    if (u <= 0.0 || u >= 1.0)
        return 0.0;
    s = sin(DEMO_PI * u);
    return s * s;
}

static double spike(double t, double period, double offset, double width)
{
    double ph = fmod(t + offset, period) / width;
    return bump(ph);
}

/* ---------------------------------------------------------------- CPU */

static const int core_bias[8] = { 4, -3, 7, -6, 2, -8, 5, -1 };

double demo_cpu_total(double t)
{
    double v = 30.0
        + 7.0 * sin(DEMO_TAU * t / 47.0)
        + 4.0 * sin(DEMO_TAU * t / 19.0 + 1.3)
        + 3.0 * noise(t, 1, 0.5)
        + 26.0 * spike(t, 90.0, 20.0, 7.0)     /* occasional spike to ~60% */
        + 34.0 * spike(t, 600.0, 300.0, 12.0); /* rare bigger spike, < 90% */
    return clampd(v, 6.0, 86.0);
}

static double demo_cpu_core(double t, int i)
{
    double v = demo_cpu_total(t) + (double)core_bias[i]
        + 9.0 * sin(DEMO_TAU * t / (11.0 + 1.7 * (double)i) + (double)i * 0.8)
        + 5.0 * noise(t, 10 + i, 0.8);
    return clampd(v, 2.0, 97.0);
}

/* ---------------------------------------------------------------- memory */

double demo_mem_pct(double t)
{
    return clampd(60.0 + 1.8 * sin(DEMO_TAU * t / 300.0)
                  + 0.9 * noise(t, 2, 0.05), 55.0, 66.0);
}

static double demo_swap_pct(double t)
{
    return clampd(8.0 + 0.6 * sin(DEMO_TAU * t / 420.0 + 2.0)
                  + 0.3 * noise(t, 3, 0.03), 5.0, 11.0);
}

/* ---------------------------------------------------------------- disks */

static const char *const disk_mounts[4] = { "/", "/data", "/var", "/home" };
static const char *const disk_fstypes[4] = { "ext4", "ext4", "ext4", "ext4" };
static const unsigned long long disk_sizes[4] = {
    500ULL * 1024 * 1024 * 1024,
    2ULL   * 1024 * 1024 * 1024 * 1024,
    120ULL * 1024 * 1024 * 1024,
    1ULL   * 1024 * 1024 * 1024 * 1024
};
static const double disk_base[4] = { 41.0, 83.5, 56.0, 64.0 };

static double demo_disk_pct(double t, int i)
{
    double amp = (i == 1) ? 1.2 : 0.8;
    double v = disk_base[i]
        + amp * sin(DEMO_TAU * t / 900.0 + (double)i * 1.7)
        + 0.3 * noise(t, 20 + i, 0.02);
    return clampd(v, 1.0, 99.0);
}

/* ---------------------------------------------------------------- network */

static double bursts(double t, int seed, double period, double width)
{
    int64_t k = (int64_t)floor(t / period);
    double total = 0.0;
    int64_t j;
    for (j = k - 1; j <= k; j++) {
        uint32_t ju = (uint32_t)j;
        uint32_t su = (uint32_t)seed;
        double start = (double)j * period + h1(ju * 31u + su) * (period - width);
        double hgt = 0.35 + 0.65 * h1(ju * 17u + su * 7u + 3u);
        total += hgt * bump((t - start) / width);
    }
    return total;
}

static double demo_net_rx(double t, int i)
{
    if (i == 0) {
        return 1.2e6 + 1.5e6 * (0.5 + 0.5 * noise(t, 30, 0.7))
            + 34.0e6 * bursts(t, 1, 23.0, 6.0)
            + 12.0e6 * bursts(t, 2, 7.0, 2.0);
    }
    return 0.25e6 + 0.3e6 * (0.5 + 0.5 * noise(t, 31, 0.6))
        + 5.0e6 * bursts(t, 3, 31.0, 8.0);
}

static double demo_net_tx(double t, int i)
{
    if (i == 0) {
        return 0.35e6 + 0.4e6 * (0.5 + 0.5 * noise(t, 32, 0.7))
            + 9.0e6 * bursts(t, 4, 29.0, 5.0)
            + 3.0e6 * bursts(t, 5, 9.0, 2.0);
    }
    return 0.12e6 + 0.15e6 * (0.5 + 0.5 * noise(t, 33, 0.6))
        + 2.2e6 * bursts(t, 6, 37.0, 7.0);
}

double demo_net_rx_total(double t)
{
    return demo_net_rx(t, 0) + demo_net_rx(t, 1);
}

double demo_net_tx_total(double t)
{
    return demo_net_tx(t, 0) + demo_net_tx(t, 1);
}

/* ---------------------------------------------------------------- temperatures */

static const char *const temp_labels[4] = { "cpu-package", "core-avg", "nvme", "board" };
static const double temp_base[4] = { 50.0, 46.0, 44.0, 46.0 };
static const double temp_k[4]    = { 0.22, 0.18, 0.04, 0.05 };

static double demo_temp_c(double t, int i)
{
    double k = temp_k[i];
    double lag = (k > 0.1) ? 6.0 : 2.0;
    double v = temp_base[i]
        + k * (demo_cpu_total(t - lag) - 30.0)
        + 1.2 * sin(DEMO_TAU * t / 130.0 + (double)i)
        + 0.5 * noise(t, 40 + i, 0.1);
    return clampd(v, 30.0, 78.0);
}

double demo_temp0(double t)
{
    return demo_temp_c(t, 0);
}

/* ---------------------------------------------------------------- snapshot */

void demo_fill(Snapshot *s, double t)
{
    static const char *const ifaces[2] = { "eth0", "eth1" };
    static const double net_rx_start[2] = {
        10.0 * 1024.0 * 1024.0 * 1024.0,
        5.0   * 1024.0 * 1024.0 * 1024.0
    };
    static const double net_tx_start[2] = {
        4.0 * 1024.0 * 1024.0 * 1024.0,
        2.0   * 1024.0 * 1024.0 * 1024.0
    };
    int i;

    memset(s, 0, sizeof *s);
    s->demo = 1;
    safe_copy(s->host, sizeof s->host, "demo-node-01");
    s->clock_s = DEMO_EPOCH + t;
    s->uptime_s = 3.0 * 86400.0 + 4.0 * 3600.0 + 12.0 * 60.0 + t;

    /* CPU */
    s->ncores = 8;
    s->cpu_total_pct = demo_cpu_total(t);
    for (i = 0; i < s->ncores; i++)
        s->cpu_core_pct[i] = demo_cpu_core(t, i);
    s->load[0] = s->cpu_total_pct / 100.0 * 8.0 * 0.92 + 0.25;
    s->load[1] = demo_cpu_total(t - 20.0) / 100.0 * 8.0 * 0.85 + 0.35;
    s->load[2] = demo_cpu_total(t - 60.0) / 100.0 * 8.0 * 0.78 + 0.40;

    /* Memory */
    s->mem_total = 16ULL * 1024 * 1024 * 1024;
    s->mem_pct = demo_mem_pct(t);
    s->mem_used = (unsigned long long)((double)s->mem_total * s->mem_pct / 100.0);
    s->mem_avail = s->mem_total - s->mem_used;
    s->swap_total = 4ULL * 1024 * 1024 * 1024;
    s->swap_pct = demo_swap_pct(t);
    s->swap_free = s->swap_total - (unsigned long long)((double)s->swap_total * s->swap_pct / 100.0);

    /* Disks (4 mounts; renderer shows 3 at S/M and 4 at L/XL in demo mode) */
    s->ndisks = 4;
    for (i = 0; i < s->ndisks; i++) {
        DiskInfo *d = &s->disks[i];
        safe_copy(d->mount, sizeof d->mount, disk_mounts[i]);
        safe_copy(d->fstype, sizeof d->fstype, disk_fstypes[i]);
        d->total_bytes = disk_sizes[i];
        d->used_pct = demo_disk_pct(t, i);
        d->used_bytes = (unsigned long long)((double)d->total_bytes * d->used_pct / 100.0);
        d->avail_bytes = d->total_bytes - d->used_bytes;
    }

    /* Network */
    s->nnets = 2;
    for (i = 0; i < s->nnets; i++) {
        NetInfo *n = &s->nets[i];
        double rxb = net_rx_start[i];
        double txb = net_tx_start[i];
        double tt = 0.0;
        /* Integrate totals coarsely from t=0 (1 s steps), bounded for safety. */
        double limit = t > 3600.0 ? 3600.0 : t;
        while (tt < limit) {
            rxb += demo_net_rx(tt, i);
            txb += demo_net_tx(tt, i);
            tt += 1.0;
        }
        safe_copy(n->name, sizeof n->name, ifaces[i]);
        n->rx_rate = demo_net_rx(t, i);
        n->tx_rate = demo_net_tx(t, i);
        n->rx_bytes = (unsigned long long)rxb;
        n->tx_bytes = (unsigned long long)txb;
        s->rx_rate_total += n->rx_rate;
        s->tx_rate_total += n->tx_rate;
    }

    /* Temperatures */
    s->ntemps = 4;
    for (i = 0; i < s->ntemps; i++) {
        safe_copy(s->temps[i].label, sizeof s->temps[i].label, temp_labels[i]);
        s->temps[i].celsius = demo_temp_c(t, i);
    }
}
