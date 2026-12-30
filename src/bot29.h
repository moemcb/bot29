/*
 * bot29.h - shared types for the BOT-29 Telemetry Kit (lite).
 *
 * Plain English: one "snapshot" holds everything the HUD shows for one
 * moment in time. The collector fills it from /proc and /sys (live mode)
 * or the demo generator fills it with invented data (demo mode). The
 * renderer only ever reads a snapshot, so it never touches the host.
 *
 * Pure C99 + POSIX.1-2008. No external libraries.
 */
#ifndef BOT29_H
#define BOT29_H

#include <stddef.h>
#include <stdint.h>

#define BOT29_VERSION   "0.2.1-lite"
#define BOT29_MAX_CORES 128
#define BOT29_MAX_DISKS 16
#define BOT29_MAX_NETS  16
#define BOT29_MAX_TEMPS 16
#define BOT29_NAME_LEN  64

/* Raw CPU tick counters from one line of /proc/stat. */
typedef struct {
    unsigned long long busy;   /* everything except idle and iowait */
    unsigned long long total;  /* all fields */
} CpuTicks;

typedef struct {
    char   mount[BOT29_NAME_LEN];
    char   fstype[32];
    unsigned long long total_bytes;
    unsigned long long used_bytes;   /* counted like df: total - free */
    unsigned long long avail_bytes;  /* available to non-root users */
    double used_pct;                 /* 0..100, like df's Use% */
} DiskInfo;

typedef struct {
    char   name[32];
    unsigned long long rx_bytes;     /* counters since boot */
    unsigned long long tx_bytes;
    double rx_rate;                  /* bytes per second */
    double tx_rate;
} NetInfo;

typedef struct {
    char   label[BOT29_NAME_LEN];
    double celsius;
} TempInfo;

typedef struct {
    char   host[BOT29_NAME_LEN];
    double uptime_s;
    double load[3];

    int    ncores;
    double cpu_total_pct;                 /* 0..100 */
    double cpu_core_pct[BOT29_MAX_CORES]; /* 0..100 */

    unsigned long long mem_total, mem_avail, mem_used;
    unsigned long long swap_total, swap_free;
    double mem_pct, swap_pct;

    int      ndisks;
    DiskInfo disks[BOT29_MAX_DISKS];

    int     nnets;
    NetInfo nets[BOT29_MAX_NETS];
    double  rx_rate_total, tx_rate_total;

    int      ntemps;
    TempInfo temps[BOT29_MAX_TEMPS];

    int    demo;          /* 1 = invented data */
    double clock_s;       /* seconds shown in the header (demo: fixed epoch) */
} Snapshot;

/* Collector state: remembers the previous counters so we can compute deltas. */
typedef struct {
    int      have_prev;
    int      nprev_cores;
    CpuTicks prev_total;
    CpuTicks prev_core[BOT29_MAX_CORES];
    int      nprev_nets;
    char     prev_net_name[BOT29_MAX_NETS][32];
    unsigned long long prev_rx[BOT29_MAX_NETS];
    unsigned long long prev_tx[BOT29_MAX_NETS];
    double   prev_time;   /* monotonic seconds */
} Collector;

void collector_init(Collector *c);
/* Fill 's' from the live system. Safe to call repeatedly. */
void collect_live(Collector *c, Snapshot *s);

/* Demo generator: invented data only, deterministic for a given time. */
void demo_fill(Snapshot *s, double t);
/* Individual demo curves used to seed history buffers. */
double demo_cpu_total(double t);
double demo_mem_pct(double t);
double demo_net_rx_total(double t);
double demo_net_tx_total(double t);
double demo_temp0(double t);

/* Small helpers shared by the modules. */
double mono_now(void);
/* Copy src into dst (size dstsz), replacing control bytes with '?'. */
void safe_copy(char *dst, size_t dstsz, const char *src);

#endif /* BOT29_H */
